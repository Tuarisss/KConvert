// SPDX-License-Identifier: GPL-3.0-or-later
// Private worker for all-page PDF rendering. The main conversion queue owns
// cancellation and publication; this worker validates the complete page set.
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <sys/resource.h>
#include <unistd.h>

namespace {

constexpr int maxPages = 500;
constexpr int maxEdge = 8192;
constexpr qint64 maxPagePixels = 32000000;
constexpr qint64 maxTotalPixels = 1000000000;
constexpr qsizetype maxInfoBytes = 1024 * 1024;
constexpr qsizetype maxDiagnosticBytes = 2 * 1024 * 1024;
constexpr int dpi = 150;
constexpr int preflightTimeoutMs = 10000;
constexpr int renderIdleTimeoutMs = 120000;
constexpr int renderTotalTimeoutMs = 30 * 60 * 1000;

[[noreturn]] void fail(const QString &message)
{
    throw std::runtime_error(message.toStdString());
}

void protocol(const QString &line)
{
    QTextStream stream(stdout);
    stream << line << Qt::endl;
}

bool lowerLimit(int resource, rlim_t wanted)
{
    struct rlimit limits{};
    if (::getrlimit(resource, &limits) != 0)
        return false;
    if (limits.rlim_cur == RLIM_INFINITY || limits.rlim_cur > wanted) {
        limits.rlim_cur = wanted;
        if (::setrlimit(resource, &limits) != 0)
            return false;
    }
    return true;
}

void prepare(QProcess &process, const QString &program, const QStringList &arguments,
             bool render)
{
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    environment.insert(QStringLiteral("LANG"), QStringLiteral("C"));
    environment.insert(QStringLiteral("LANGUAGE"), QStringLiteral("C"));
    process.setProcessEnvironment(environment);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setProcessChannelMode(QProcess::SeparateChannels);
    // Keep the worker's existing process group so the main queue can cancel
    // both this helper and all Poppler processes together. Limit Poppler's
    // address space, CPU, and individual output files for malformed PDFs.
    process.setChildProcessModifier([render] {
        const rlim_t memory = render ? 2ULL * 1024 * 1024 * 1024 : 1024ULL * 1024 * 1024;
        const rlim_t cpu = render ? 1200 : 15;
        if (!lowerLimit(RLIMIT_AS, memory) || !lowerLimit(RLIMIT_CPU, cpu) ||
            !lowerLimit(RLIMIT_FSIZE, 192ULL * 1024 * 1024))
            ::_exit(125);
    });
    process.setProgram(program);
    process.setArguments(arguments);
    process.start(QIODevice::ReadOnly);
    if (!process.waitForStarted(2000))
        fail(QStringLiteral("Could not start %1: %2").arg(QFileInfo(program).fileName(), process.errorString()));
}

void stop(QProcess &process)
{
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(2000);
    }
}

bool severePopplerDiagnostic(const QByteArray &text)
{
    const auto lower = text.toLower();
    return lower.contains("syntax error") || lower.contains("command line error") ||
           lower.contains("i/o error") || lower.contains("internal error");
}

QString inspectPdf(const QString &pdfinfo, const QString &source)
{
    QProcess process;
    prepare(process, pdfinfo,
            { QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"),
              QString::number(maxPages), source }, false);
    const auto cleanup = qScopeGuard([&] { stop(process); });
    QElapsedTimer timer;
    timer.start();
    QByteArray output, diagnostics;
    for (;;) {
        output += process.readAllStandardOutput();
        diagnostics += process.readAllStandardError();
        if (output.size() > maxInfoBytes || diagnostics.size() > maxInfoBytes)
            fail(QStringLiteral("The PDF inspection output exceeds the safety limit."));
        if (process.state() == QProcess::NotRunning)
            break;
        if (timer.elapsed() >= preflightTimeoutMs)
            fail(QStringLiteral("PDF inspection took too long; the conversion was stopped."));
        process.waitForReadyRead(50);
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
        severePopplerDiagnostic(diagnostics))
        fail(QStringLiteral("The PDF could not be inspected. It may be malformed, encrypted, or exceed the resource limits."));
    return QString::fromUtf8(output);
}

int pageCount(const QString &info)
{
    // PDF metadata can contain line breaks. Never trust a spoofed count or
    // encryption field inserted by a document title: the genuine field must
    // occur exactly once in pdfinfo's structured plain-text output.
    auto pageFields = QRegularExpression(QStringLiteral(R"(^Pages:\s*(\d+)\s*$)"),
                    QRegularExpression::MultilineOption).globalMatch(info);
    auto encryptionFields = QRegularExpression(QStringLiteral(R"(^Encrypted:\s*(yes|no)\b)"),
                        QRegularExpression::MultilineOption).globalMatch(info);
    if (!pageFields.hasNext() || !encryptionFields.hasNext())
        fail(QStringLiteral("The PDF inspection result is incomplete."));
    const auto pages = pageFields.next();
    const auto encrypted = encryptionFields.next();
    if (pageFields.hasNext() || encryptionFields.hasNext())
        fail(QStringLiteral("Ambiguous PDF inspection metadata."));
    bool ok = false;
    const int count = pages.captured(1).toInt(&ok);
    if (!ok || count < 1)
        fail(QStringLiteral("The PDF does not contain a valid page count."));
    if (!encrypted.hasMatch() || encrypted.captured(1) != QStringLiteral("no"))
        fail(QStringLiteral("Encrypted or password-protected PDFs are unsupported."));
    if (count > maxPages)
        fail(QStringLiteral("The PDF has %1 pages; the all-pages safety limit is %2. No pages were exported.")
                 .arg(count).arg(maxPages));
    return count;
}

qint64 validatePageSizes(const QString &info, int count, int width, int height)
{
    const QRegularExpression sizes(QStringLiteral(
        R"(^Page\s+(\d+)\s+size:\s*([-+0-9.eE]+)\s*x\s*([-+0-9.eE]+)\s+pts\b)"),
        QRegularExpression::MultilineOption);
    const QRegularExpression rotations(QStringLiteral(R"(^Page\s+(\d+)\s+rot:\s*(-?\d+)\s*$)"),
        QRegularExpression::MultilineOption);
    QMap<int, QSizeF> dimensions;
    QMap<int, int> rotationByPage;
    auto sizeMatches = sizes.globalMatch(info);
    while (sizeMatches.hasNext()) {
        const auto match = sizeMatches.next();
        bool idOk = false, wOk = false, hOk = false;
        const int id = match.captured(1).toInt(&idOk);
        const double w = match.captured(2).toDouble(&wOk);
        const double h = match.captured(3).toDouble(&hOk);
        if (!idOk || !wOk || !hOk || id < 1 || id > count || dimensions.contains(id) ||
            !std::isfinite(w) || !std::isfinite(h) || w <= 0.0 || h <= 0.0)
            fail(QStringLiteral("The PDF has an invalid page size."));
        dimensions.insert(id, QSizeF(w, h));
    }
    auto rotationMatches = rotations.globalMatch(info);
    while (rotationMatches.hasNext()) {
        const auto match = rotationMatches.next();
        bool idOk = false, rotOk = false;
        const int id = match.captured(1).toInt(&idOk);
        const int rotation = match.captured(2).toInt(&rotOk);
        if (!idOk || !rotOk || id < 1 || id > count || rotationByPage.contains(id) ||
            rotation % 90 != 0)
            fail(QStringLiteral("The PDF has an invalid page rotation."));
        rotationByPage.insert(id, ((rotation % 360) + 360) % 360);
    }
    // Older Poppler builds sometimes use unnumbered labels for a single
    // requested page, even with -f/-l. Accept only the unambiguous single-page
    // form; never invent dimensions or rotation for a multi-page document.
    if (count == 1 && dimensions.isEmpty() && rotationByPage.isEmpty()) {
        auto simpleSizes = QRegularExpression(QStringLiteral(
            R"(^Page size:\s*([-+0-9.eE]+)\s*x\s*([-+0-9.eE]+)\s+pts\b)"),
            QRegularExpression::MultilineOption).globalMatch(info);
        auto simpleRotations = QRegularExpression(QStringLiteral(R"(^Page rot:\s*(-?\d+)\s*$)"),
            QRegularExpression::MultilineOption).globalMatch(info);
        if (simpleSizes.hasNext() && simpleRotations.hasNext()) {
            const auto oneSize = simpleSizes.next();
            const auto oneRotation = simpleRotations.next();
            bool wOk = false, hOk = false, rOk = false;
            const double w = oneSize.captured(1).toDouble(&wOk);
            const double h = oneSize.captured(2).toDouble(&hOk);
            const int rotation = oneRotation.captured(1).toInt(&rOk);
            if (!simpleSizes.hasNext() && !simpleRotations.hasNext() && wOk && hOk && rOk &&
                std::isfinite(w) && std::isfinite(h) && w > 0.0 && h > 0.0 && rotation % 90 == 0) {
                dimensions.insert(1, QSizeF(w, h));
                rotationByPage.insert(1, ((rotation % 360) + 360) % 360);
            }
        }
    }
    if (dimensions.size() != count || rotationByPage.size() != count)
        fail(QStringLiteral("Could not verify the dimensions of every PDF page. No pages were exported."));

    qint64 total = 0;
    for (int page = 1; page <= count; ++page) {
        QSizeF size = dimensions.value(page);
        if (rotationByPage.value(page) % 180 != 0)
            size.transpose();
        const double w = size.width(), h = size.height();
        double outWidth = std::ceil(w * dpi / 72.0);
        double outHeight = std::ceil(h * dpi / 72.0);
        // Poppler scales after rotation unless requested otherwise. Its
        // displayed dimensions may be rounded, so estimate conservatively.
        if (width > 0) {
            outWidth = width;
            outHeight = height > 0 ? height : std::ceil(width * (h + 0.01) / std::max(0.001, w - 0.01));
        } else if (height > 0) {
            outHeight = height;
            outWidth = std::ceil(height * (w + 0.01) / std::max(0.001, h - 0.01));
        }
        if (!std::isfinite(outWidth) || !std::isfinite(outHeight) ||
            outWidth < 1 || outHeight < 1 || outWidth > maxEdge || outHeight > maxEdge)
            fail(QStringLiteral("Page %1 would exceed the %2-pixel edge limit. Resize explicitly or split the PDF.")
                     .arg(page).arg(maxEdge));
        const auto pixels = static_cast<qint64>(outWidth) * static_cast<qint64>(outHeight);
        if (pixels > maxPagePixels || total > maxTotalPixels - pixels)
            fail(QStringLiteral("The requested PDF export exceeds the raster size budget. Resize explicitly or split the PDF."));
        total += pixels;
    }
    return total;
}

void renderPages(const QString &pdftoppm, const QString &source, const QDir &output,
                 int count, bool jpeg, int quality, int width, int height)
{
    QStringList args = { QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"), QString::number(count),
                         QStringLiteral("-r"), QString::number(dpi), QStringLiteral("-forcenum"),
                         QStringLiteral("-progress"), jpeg ? QStringLiteral("-jpeg") : QStringLiteral("-png") };
    if (jpeg)
        args << QStringLiteral("-jpegopt") << QStringLiteral("quality=%1").arg(quality);
    if (width > 0 || height > 0)
        args << QStringLiteral("-scale-to-x") << QString::number(width > 0 ? width : -1)
             << QStringLiteral("-scale-to-y") << QString::number(height > 0 ? height : -1);
    args << source << output.filePath(QStringLiteral("page"));
    QProcess process;
    prepare(process, pdftoppm, args, true);
    const auto cleanup = qScopeGuard([&] { stop(process); });
    QElapsedTimer totalTime, sinceProgress;
    totalTime.start();
    sinceProgress.start();
    QByteArray partial;
    qsizetype diagnosticsSize = 0;
    int previous = 0;
    bool severe = false;
    const QRegularExpression progressLine(QStringLiteral(R"(^\s*(\d+)\s+(\d+)\s+)"));
    auto readDiagnostics = [&] {
        // The helper emits only our own numeric protocol. Never forward PDF
        // metadata, paths, or arbitrary diagnostics as progress.
        const QByteArray stderr = process.readAllStandardError();
        const QByteArray unexpectedStdout = process.readAllStandardOutput();
        diagnosticsSize += stderr.size() + unexpectedStdout.size();
        if (diagnosticsSize > maxDiagnosticBytes)
            fail(QStringLiteral("The PDF renderer produced excessive diagnostics."));
        partial += stderr;
        qsizetype end = 0;
        while ((end = partial.indexOf('\n')) >= 0) {
            const QByteArray line = partial.left(end);
            partial.remove(0, end + 1);
            severe |= severePopplerDiagnostic(line);
            const auto match = progressLine.match(QString::fromUtf8(line));
            if (!match.hasMatch())
                continue;
            bool pageOk = false, countOk = false;
            const int page = match.captured(1).toInt(&pageOk);
            const int reportedCount = match.captured(2).toInt(&countOk);
            if (pageOk && countOk && page > previous && page <= count && reportedCount == count) {
                previous = page;
                if (page < count)
                    protocol(QStringLiteral("page_progress=%1/%2").arg(page).arg(count));
                sinceProgress.restart();
            }
        }
        if (partial.size() > maxInfoBytes)
            fail(QStringLiteral("The PDF renderer produced an oversized diagnostic line."));
    };
    for (;;) {
        readDiagnostics();
        if (process.state() == QProcess::NotRunning)
            break;
        if (totalTime.elapsed() >= renderTotalTimeoutMs || sinceProgress.elapsed() >= renderIdleTimeoutMs)
            fail(QStringLiteral("PDF rendering timed out. No incomplete page set will be published."));
        process.waitForReadyRead(100);
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
        severe || severePopplerDiagnostic(partial))
        fail(QStringLiteral("PDF page rendering failed (malformed PDF, converter error, or resource limit)."));
}

void validateAndNormalize(const QDir &output, int count, bool jpeg)
{
    const auto entries = output.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                               QDir::NoDotAndDotDot, QDir::Name);
    if (entries.size() != count)
        fail(QStringLiteral("Expected %1 PDF pages, but the renderer produced %2 entries.")
                 .arg(count).arg(entries.size()));
    const QString extension = jpeg ? QStringLiteral("jpg") : QStringLiteral("png");
    const QRegularExpression namePattern(QStringLiteral(R"(^page-(\d+)\.%1$)").arg(extension));
    QMap<int, QString> paths;
    const QString canonical = QFileInfo(output.absolutePath()).canonicalFilePath();
    if (canonical.isEmpty())
        fail(QStringLiteral("The page output directory is invalid."));
    qint64 totalPixels = 0;
    QImageReader::setAllocationLimit(160);
    for (const QFileInfo &entry : entries) {
        if (!entry.isFile() || entry.isSymLink() || entry.size() <= 0 ||
            !entry.canonicalFilePath().startsWith(canonical + QLatin1Char('/')))
            fail(QStringLiteral("A PDF output page is missing or unsafe."));
        auto match = namePattern.match(entry.fileName());
        bool ok = false;
        const int page = match.captured(1).toInt(&ok);
        if (!match.hasMatch() || !ok || page < 1 || page > count || paths.contains(page))
            fail(QStringLiteral("Unexpected, duplicate, or nonsequential PDF output page."));
        QImageReader reader(entry.filePath(), jpeg ? QByteArray("jpeg") : QByteArray("png"));
        if (!reader.canRead())
            fail(QStringLiteral("Cannot decode PDF output page %1.").arg(page));
        const QSize size = reader.size();
        const qint64 pixels = static_cast<qint64>(size.width()) * size.height();
        if (size.width() < 1 || size.height() < 1 || size.width() > maxEdge ||
            size.height() > maxEdge || pixels > maxPagePixels || totalPixels > maxTotalPixels - pixels)
            fail(QStringLiteral("Rendered page %1 exceeds the raster size budget.").arg(page));
        const QImage decoded = reader.read();
        if (decoded.isNull() || decoded.size() != size || reader.error() != QImageReader::UnknownError)
            fail(QStringLiteral("PDF output page %1 is incomplete or unreadable.").arg(page));
        paths.insert(page, entry.filePath());
        totalPixels += pixels;
    }
    for (int page = 1; page <= count; ++page) {
        const auto current = paths.value(page);
        if (current.isEmpty())
            fail(QStringLiteral("PDF output page %1 is missing.").arg(page));
        const auto target = output.filePath(QStringLiteral("page-%1.%2").arg(page, 3, 10, QLatin1Char('0')).arg(extension));
        if (current != target && !QFile::rename(current, target))
            fail(QStringLiteral("Could not normalize PDF output page %1 without replacing a file.").arg(page));
    }
}

} // namespace

int main(int argc, char **argv)
{
    const QCoreApplication app(argc, argv);
    try {
        const auto args = app.arguments();
        if (args.size() != 7)
            fail(QStringLiteral("Usage: kconvert-pdf-pages <absolute.pdf> <new-absolute-directory> <png|jpg> <quality> <width> <height>"));
        const QString source = args.at(1);
        const QString target = args.at(2);
        const bool jpeg = args.at(3) == QStringLiteral("jpg");
        bool qualityOk = false, widthOk = false, heightOk = false;
        const int quality = args.at(4).toInt(&qualityOk);
        const int width = args.at(5).toInt(&widthOk);
        const int height = args.at(6).toInt(&heightOk);
        if ((!jpeg && args.at(3) != QStringLiteral("png")) ||
            !qualityOk || quality < 1 || quality > 100 || !widthOk || !heightOk ||
            width < 0 || height < 0 || width > maxEdge || height > maxEdge)
            fail(QStringLiteral("Invalid PDF page export settings."));
        QFileInfo input(source);
        const QFileInfo targetInfo(target), parent(targetInfo.absolutePath());
        if (!input.isAbsolute() || !input.isFile() || !input.isReadable() ||
            input.size() <= 0 || !targetInfo.isAbsolute() || targetInfo.exists() ||
            targetInfo.isSymLink() || !parent.isDir() || parent.isSymLink())
            fail(QStringLiteral("PDF input or private output directory is invalid."));
        const auto parentPermissions = parent.permissions();
        constexpr auto forbidden = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                                   QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        if (parent.ownerId() != ::geteuid() || (parentPermissions & forbidden))
            fail(QStringLiteral("The PDF worker requires a private, owner-only staging directory."));
        const auto originalSize = input.size();
        const auto originalModified = input.lastModified();
        const auto pdfinfo = QStandardPaths::findExecutable(QStringLiteral("pdfinfo"));
        const auto pdftoppm = QStandardPaths::findExecutable(QStringLiteral("pdftoppm"));
        if (pdfinfo.isEmpty() || pdftoppm.isEmpty())
            fail(QStringLiteral("Install Poppler utilities (pdfinfo and pdftoppm) to export all PDF pages."));

        const QString info = inspectPdf(pdfinfo, source);
        const int count = pageCount(info);
        const auto pixels = validatePageSizes(info, count, width, height);
        const QStorageInfo storage(parent.absoluteFilePath());
        if (storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
            storage.bytesAvailable() < pixels * 4 + 64LL * 1024 * 1024)
            fail(QStringLiteral("Insufficient free space for a safely bounded PDF page export."));
        if (!QDir(parent.absoluteFilePath()).mkdir(targetInfo.fileName()))
            fail(QStringLiteral("Could not create a private page output directory."));
        bool success = false;
        const auto cleanup = qScopeGuard([&] {
            if (!success)
                QDir(target).removeRecursively();
        });
        if (!QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
            fail(QStringLiteral("Could not set private page output directory permissions."));
        protocol(QStringLiteral("page_count=%1").arg(count));
        const QDir output(target);
        renderPages(pdftoppm, source, output, count, jpeg, quality, width, height);
        validateAndNormalize(output, count, jpeg);
        input.refresh();
        if (input.size() != originalSize || input.lastModified() != originalModified)
            fail(QStringLiteral("The source PDF changed during conversion; rerun the export."));
        protocol(QStringLiteral("page_progress=%1/%1").arg(count));
        success = true;
        return 0;
    } catch (const std::exception &error) {
        QTextStream(stderr) << QString::fromLocal8Bit(error.what()) << Qt::endl;
        return 1;
    }
}
