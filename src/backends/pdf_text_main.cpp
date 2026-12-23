// SPDX-License-Identifier: GPL-3.0-or-later
// Private document worker; the parent queue publishes only a successful output.
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringConverter>
#include <QTextStream>
#include <QUrl>
#include <algorithm>
#include <stdexcept>
#include <sys/resource.h>
#include <unistd.h>

namespace {
constexpr qint64 maxTextBytes = 16 * 1024 * 1024;
constexpr qsizetype maxDiagnostics = 1024 * 1024;
constexpr int maxPdfPages = 1000;

[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }

bool lowerLimit(int resource, rlim_t wanted) {
    struct rlimit limits{};
    if (::getrlimit(resource, &limits) != 0) return false;
    if (limits.rlim_cur == RLIM_INFINITY || limits.rlim_cur > wanted) {
        limits.rlim_cur = wanted;
        if (::setrlimit(resource, &limits) != 0) return false;
    }
    return true;
}

QByteArray execute(const QString &program, const QStringList &args, bool poppler, int timeout) {
    if (program.isEmpty()) fail(QStringLiteral("The required conversion tool is not installed."));
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    if (poppler) environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    else {
        // Force headless backend even when invoked from an active desktop.
        environment.insert(QStringLiteral("SAL_USE_VCLPLUGIN"), QStringLiteral("svp"));
    }
    process.setProcessEnvironment(environment);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setChildProcessModifier([poppler] {
        if ((poppler && !lowerLimit(RLIMIT_AS, 1024ULL * 1024 * 1024)) ||
            !lowerLimit(RLIMIT_CPU, poppler ? 60 : 120) ||
            !lowerLimit(RLIMIT_FSIZE, poppler ? maxTextBytes : 1024ULL * 1024 * 1024)) ::_exit(125);
    });
    // Do not create a new process group: cancellation by the parent also kills
    // Poppler and the isolated LibreOffice instance.
    process.start(program, args, QIODevice::ReadOnly);
    if (!process.waitForStarted(3000)) fail(QStringLiteral("Could not start %1.").arg(QFileInfo(program).fileName()));
    QElapsedTimer timer;
    timer.start();
    QByteArray output, error;
    const auto stop = [&] { process.kill(); process.waitForFinished(2000); };
    for (;;) {
        output += process.readAllStandardOutput();
        error += process.readAllStandardError();
        if (output.size() > maxDiagnostics || error.size() > maxDiagnostics) {
            stop(); fail(QStringLiteral("Document conversion diagnostics exceeded the safety limit."));
        }
        if (process.state() == QProcess::NotRunning) break;
        if (timer.elapsed() >= timeout) {
            stop(); fail(QStringLiteral("Document conversion timed out. No output was published."));
        }
        process.waitForReadyRead(50);
    }
    const auto diagnostics = error.toLower();
    // Poppler sometimes returns zero while recovering a malformed PDF. Do
    // not publish recovered/partial content after an actual parse error.
    const bool parseError = diagnostics.contains("syntax error") || diagnostics.contains("syntax warning") ||
                            diagnostics.contains("command line error") || diagnostics.contains("i/o error") ||
                            diagnostics.contains("internal error");
    const auto hasOfficeError = [](const QByteArray &v) {
        for (const auto &line : v.split('\n'))
            if (line.trimmed().toLower().startsWith("error:")) return true;
        return false;
    };
    const bool officeError = hasOfficeError(error) || hasOfficeError(output);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
        (poppler ? parseError : officeError)) {
        fail(poppler ? QStringLiteral("PDF inspection or extraction failed. The PDF may be malformed, encrypted, or too large.")
                     : QStringLiteral("LibreOffice could not convert the document. Check the file, password protection and installed office components."));
    }
    return output;
}

bool regularOutput(const QString &path) {
    const QFileInfo target(path);
    return target.isFile() && !target.isSymLink() && target.size() > 0 &&
           target.canonicalPath() == QFileInfo(target.absolutePath()).canonicalFilePath();
}

QString checkedText(const QString &path, bool requireVisibleText) {
    const QFileInfo info(path);
    if (!regularOutput(path) || info.size() > maxTextBytes)
        fail(QStringLiteral("Text output is empty or exceeds the 16 MiB safety limit."));
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) fail(QStringLiteral("Could not read converted text."));
    QStringDecoder decode(QStringDecoder::Utf8);
    const QString text = decode(f.read(maxTextBytes + 1));
    if (decode.hasError() || text.contains(QChar::Null)) fail(QStringLiteral("Text output is not valid UTF-8."));
    if (requireVisibleText && !std::any_of(text.cbegin(), text.cend(), [](QChar c) {
            return c.isPrint() && !c.isSpace() && c != QChar::ByteOrderMark;
        }))
        fail(QStringLiteral("The PDF has no extractable text. Scanned or image-only PDFs require OCR, which is not supported."));
    return text;
}

void extractPdf(const QString &source, const QString &target) {
    const auto info = QString::fromUtf8(execute(QStandardPaths::findExecutable(QStringLiteral("pdfinfo")),
                                               {source}, true, 15000));
    auto pages = QRegularExpression(QStringLiteral(R"(^Pages:\s*(\d+)\s*$)"), QRegularExpression::MultilineOption).globalMatch(info);
    auto encryption = QRegularExpression(QStringLiteral(R"(^Encrypted:\s*(yes|no)\b)"), QRegularExpression::MultilineOption).globalMatch(info);
    if (!pages.hasNext() || !encryption.hasNext()) fail(QStringLiteral("Invalid PDF inspection result."));
    bool ok = false;
    const int count = pages.next().captured(1).toInt(&ok);
    const QString encrypted = encryption.next().captured(1);
    if (pages.hasNext() || encryption.hasNext() || !ok || count < 1 || count > maxPdfPages)
        fail(QStringLiteral("Invalid PDF page count or more than 1000 pages. No text was exported."));
    if (encrypted != QStringLiteral("no")) fail(QStringLiteral("Encrypted PDFs are not supported."));
    execute(QStandardPaths::findExecutable(QStringLiteral("pdftotext")),
            {QStringLiteral("-layout"), QStringLiteral("-enc"), QStringLiteral("UTF-8"),
             QStringLiteral("-eol"), QStringLiteral("unix"), QStringLiteral("-nopgbrk"), source, target}, true, 120000);
    checkedText(target, true);
}

QString family(const QString &suffix) {
    if (QStringList{QStringLiteral("doc"),QStringLiteral("docx"),QStringLiteral("odt"),QStringLiteral("rtf"),QStringLiteral("txt"),QStringLiteral("ott")}.contains(suffix)) return QStringLiteral("writer");
    if (QStringList{QStringLiteral("xls"),QStringLiteral("xlsx"),QStringLiteral("ods"),QStringLiteral("ots"),QStringLiteral("csv")}.contains(suffix)) return QStringLiteral("calc");
    if (QStringList{QStringLiteral("ppt"),QStringLiteral("pptx"),QStringLiteral("odp"),QStringLiteral("otp")}.contains(suffix)) return QStringLiteral("impress");
    return suffix == QStringLiteral("odg") ? QStringLiteral("draw") : QString();
}

// LibreOffice's documented CSV options: comma, double quote, UTF-8,
// English-US for deterministic numeric interpretation, quoted fields text,
// no special-number/date conversion, values (not formula export), first sheet,
// no evaluation of formula-like strings on import.
const QString csvOptions = QStringLiteral("44,34,76,1,,1033,true,false,true,false,false,0,false");
const QString csvFilter = QStringLiteral("Text - txt - csv (StarCalc):") + csvOptions;

QString outFilter(const QString &from, const QString &to) {
    const QString kind = family(from);
    if (kind.isEmpty() || from == to) return {};
    if (to == QStringLiteral("pdf")) return QStringLiteral("pdf:") + kind + QStringLiteral("_pdf_Export");
    if (kind == QStringLiteral("writer")) {
        if (to == QStringLiteral("docx")) return QStringLiteral("docx:Office Open XML Text");
        if (to == QStringLiteral("odt")) return QStringLiteral("odt:writer8");
        if (to == QStringLiteral("txt")) return QStringLiteral("txt:Text (encoded):UTF8");
    } else if (kind == QStringLiteral("calc")) {
        if (to == QStringLiteral("xlsx")) return QStringLiteral("xlsx:Calc MS Excel 2007 XML");
        if (to == QStringLiteral("ods")) return QStringLiteral("ods:calc8");
        if (to == QStringLiteral("csv")) return QStringLiteral("csv:") + csvFilter;
    } else if (kind == QStringLiteral("impress")) {
        if (to == QStringLiteral("pptx")) return QStringLiteral("pptx:Impress MS PowerPoint 2007 XML");
        if (to == QStringLiteral("odp")) return QStringLiteral("odp:impress8");
    }
    return {};
}

// A short ZIP structure check catches truncated outputs and wrong document
// types without requiring a second parser or invoking another executable.
// This is not a full CRC test; native reimport tests verify actual content.
bool officeZip(QFile &f, const QString &suffix) {
    auto u16 = [](const QByteArray &v, qsizetype i) -> quint16 {
        return quint16(quint8(v[i])) | (quint16(quint8(v[i+1])) << 8);
    };
    auto u32 = [&](const QByteArray &v, qsizetype i) -> quint32 {
        return quint32(u16(v,i)) | (quint32(u16(v,i+2)) << 16);
    };
    const qint64 tailStart = std::max<qint64>(0, f.size()-65557);
    if (!f.seek(tailStart)) return false;
    const auto tail = f.readAll();
    const auto eocd = tail.lastIndexOf(QByteArray("PK\x05\x06",4));
    if (eocd < 0 || eocd+22 > tail.size() || eocd+22+u16(tail,eocd+20) != tail.size() ||
        u16(tail,eocd+4) != 0 || u16(tail,eocd+6) != 0 || u16(tail,eocd+8) != u16(tail,eocd+10)) return false;
    const int entries = u16(tail,eocd+10);
    const qint64 length = u32(tail,eocd+12), offset = u32(tail,eocd+16);
    if (entries <= 0 || entries == 65535 || length <= 0 || offset <= 0 ||
        offset+length != tailStart+eocd || !f.seek(offset)) return false;
    const QByteArray wanted = suffix == QStringLiteral("docx") ? "word/document.xml" :
        suffix == QStringLiteral("xlsx") ? "xl/workbook.xml" :
        suffix == QStringLiteral("pptx") ? "ppt/presentation.xml" : "content.xml";
    const QByteArray marker = wanted == "content.xml" ? "mimetype" : "[Content_Types].xml";
    bool found = false, foundMarker = false;
    for (int i=0; i<entries; ++i) {
        if (f.pos()+46 > offset+length) return false;
        const auto h = f.read(46);
        if (h.size()!=46 || !h.startsWith(QByteArray("PK\x01\x02",4))) return false;
        const int nameLength = u16(h,28), extra = u16(h,30), comment = u16(h,32);
        if (nameLength<=0 || f.pos()+nameLength+extra+comment > offset+length ||
            u32(h,42)>=offset) return false;
        const auto name=f.read(nameLength);
        if (name==wanted) found=true;
        if (name==marker) foundMarker=true;
        if (!f.seek(f.pos()+extra+comment)) return false;
    }
    return found && foundMarker && f.pos()==offset+length;
}

void validateOffice(const QString &target, const QString &suffix) {
    if (!regularOutput(target)) fail(QStringLiteral("LibreOffice did not create the expected nonempty document."));
    if (suffix == QStringLiteral("txt") || suffix == QStringLiteral("csv")) {
        checkedText(target, false);
        return;
    }
    QFile f(target);
    if (!f.open(QIODevice::ReadOnly)) fail(QStringLiteral("Could not inspect converted document."));
    const QByteArray header = f.read(5);
    if (suffix == QStringLiteral("pdf")) {
        if (!header.startsWith("%PDF-") || !f.seek(std::max<qint64>(0, f.size()-1024)) || !f.readAll().contains("%%EOF"))
            fail(QStringLiteral("LibreOffice produced an invalid PDF."));
    } else {
        // All supported editable office outputs are ZIP-based. Require the
        // expected document entry and package marker, with bounded directory parsing.
        if (!header.startsWith(QByteArray("PK\x03\x04",4)) || !officeZip(f,suffix))
            fail(QStringLiteral("LibreOffice produced an invalid office document archive."));
    }
}

void convertOffice(const QString &source, const QString &target, const QString &profile) {
    const QString from = QFileInfo(source).suffix().toLower(), to = QFileInfo(target).suffix().toLower();
    const QString filter = outFilter(from, to);
    if (filter.isEmpty()) fail(QStringLiteral("Unsupported office conversion."));
    auto executable = QStandardPaths::findExecutable(QStringLiteral("libreoffice"));
    if (executable.isEmpty()) executable = QStandardPaths::findExecutable(QStringLiteral("soffice"));
    if (from == QStringLiteral("txt") || from == QStringLiteral("csv")) {
        QFile input(source);
        if (!input.open(QIODevice::ReadOnly) || input.size() > maxTextBytes)
            fail(QStringLiteral("Could not read the UTF-8 input or it exceeds the 16 MiB text limit."));
        QStringDecoder decoder(QStringDecoder::Utf8);
        const QString content = decoder(input.read(maxTextBytes + 1));
        if (decoder.hasError() || content.contains(QChar::Null))
            fail(QStringLiteral("Text and CSV input must be UTF-8. Re-encode the input before conversion."));
        if (from == QStringLiteral("csv")) {
            QString first = content.section(QLatin1Char('\n'), 0, 0).trimmed();
            if (first.startsWith(QChar::ByteOrderMark)) first.remove(0, 1);
            if (first.startsWith(QStringLiteral("sep="), Qt::CaseInsensitive) && first != QStringLiteral("sep=,"))
                fail(QStringLiteral("Only comma-delimited CSV is supported. Convert the delimiter before importing."));
        }
    }
    if (QFileInfo(source).completeBaseName() != QFileInfo(target).completeBaseName())
        fail(QStringLiteral("Invalid private office output name."));
    const QFileInfo settings(QDir(profile).filePath(QStringLiteral("user/registrymodifications.xcu")));
    if (!settings.isFile() || settings.isSymLink()) fail(QStringLiteral("The isolated LibreOffice security profile is missing."));
    const QString profileUrl = QUrl::fromLocalFile(profile).toString(QUrl::FullyEncoded);
    QStringList args{QStringLiteral("-env:UserInstallation=") + profileUrl,
                     QStringLiteral("--headless"), QStringLiteral("--nologo"),
                     QStringLiteral("--nodefault"), QStringLiteral("--norestore")};
    if (from == QStringLiteral("csv")) args << (QStringLiteral("--infilter=") + csvFilter);
    if (from == QStringLiteral("txt")) args << QStringLiteral("--infilter=Text (encoded):UTF8,LF,Liberation Mono,en-US");
    args << QStringLiteral("--convert-to") << filter << QStringLiteral("--outdir") << QFileInfo(target).absolutePath() << source;
    execute(executable, args, false, 120000);
    validateOffice(target, to);
}
} // namespace

int main(int argc, char **argv) {
    const QCoreApplication app(argc, argv);
    try {
        const auto args = app.arguments();
        if (args.size() != 5) fail(QStringLiteral("Invalid document worker arguments."));
        const QString mode = args[1], source = args[2], target = args[3], profile = args[4];
        const QFileInfo in(source), out(target), directory(out.absolutePath());
        const QString root = QDir::current().canonicalPath();
        if (!in.isAbsolute() || !in.isFile() || !out.isAbsolute() || out.exists() || out.isSymLink() ||
            !directory.isDir() || directory.isSymLink() || directory.canonicalFilePath() != QDir(root).filePath(QStringLiteral("lo-output")) ||
            profile != QDir(root).filePath(QStringLiteral("lo-profile")))
            fail(QStringLiteral("Invalid private document worker paths."));
        if (mode == QStringLiteral("office")) convertOffice(source, target, profile);
        else if (mode == QStringLiteral("pdf-text") && in.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0 && out.suffix() == QStringLiteral("txt")) extractPdf(source,target);
        else if (mode == QStringLiteral("pdf-docx") && in.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0 && out.suffix() == QStringLiteral("docx")) {
            const QString intermediate = QDir(root).filePath(QStringLiteral("extracted.txt"));
            if (QFileInfo::exists(intermediate) || QFileInfo(intermediate).isSymLink()) fail(QStringLiteral("Private text already exists."));
            extractPdf(source, intermediate);
            convertOffice(intermediate, target, profile);
        } else fail(QStringLiteral("Unsupported document worker mode."));
        return 0;
    } catch (const std::exception &error) {
        QTextStream stream(stderr);
        stream << QString::fromUtf8(error.what()) << Qt::endl;
        return 1;
    }
}
