#include "backends/image.h"
#include "backends/image_pdf_limits.h"

#include <QCoreApplication>
#include <QStorageInfo>

#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QHash>
#include <QMimeDatabase>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cmath>

namespace kconvert {
namespace {

struct SourceType {
    QString coder;
    QString extension;
    bool raw = false;
    bool frames = false;
};

// Only known image decoders are accepted, rather than ImageMagick's special file
// syntaxes or arbitrary format delegates. All input paths are separately staged.
const QHash<QString, SourceType> &extensions()
{
    static const QHash<QString, SourceType> map{
        {"jpg", {"JPEG", "jpg"}}, {"jpeg", {"JPEG", "jpg"}}, {"jpe", {"JPEG", "jpg"}},
        {"png", {"PNG", "png", false, true}},
        {"webp", {"WEBP", "webp", false, true}},
        {"avif", {"AVIF", "avif", false, true}},
        {"heic", {"HEIC", "heic", false, true}},
        {"heif", {"HEIF", "heif", false, true}},
        {"tiff", {"TIFF", "tiff", false, true}}, {"tif", {"TIFF", "tiff", false, true}},
        {"bmp", {"BMP", "bmp"}},
        {"gif", {"GIF", "gif", false, true}},
        {"jxl", {"JXL", "jxl", false, true}},
        {"ico", {"ICO", "ico", false, true}},
        {"jp2", {"JP2", "jp2"}}, {"j2k", {"J2K", "j2k"}},
        {"ppm", {"PPM", "ppm"}}, {"pgm", {"PGM", "pgm"}}, {"pbm", {"PBM", "pbm"}},
        {"psd", {"PSD", "psd", false, true}},
        {"xcf", {"XCF", "xcf", false, true}},
        {"dng", {"DNG", "dng", true}},
        {"cr2", {"CR2", "cr2", true}}, {"cr3", {"CR3", "cr3", true}}, {"crw", {"CRW", "crw", true}},
        {"arw", {"ARW", "arw", true}}, {"sr2", {"SR2", "sr2", true}}, {"srf", {"SRF", "srf", true}},
        {"nef", {"NEF", "nef", true}}, {"nrw", {"NRW", "nrw", true}},
        {"raf", {"RAF", "raf", true}}, {"orf", {"ORF", "orf", true}}, {"rw2", {"RW2", "rw2", true}},
        {"rwl", {"RWL", "rwl", true}}, {"raw", {"RAW", "raw", true}}, {"pef", {"PEF", "pef", true}},
        {"3fr", {"3FR", "3fr", true}}, {"fff", {"FFF", "fff", true}}, {"iiq", {"IIQ", "iiq", true}},
        {"dcr", {"DCR", "dcr", true}}, {"kdc", {"KDC", "kdc", true}}, {"erf", {"ERF", "erf", true}},
        {"mrw", {"MRW", "mrw", true}}, {"mef", {"MEF", "mef", true}}, {"srw", {"SRW", "srw", true}},
        {"x3f", {"X3F", "x3f", true}}, {"mos", {"MOS", "mos", true}},
    };
    return map;
}

SourceType sourceType(const QString &source)
{
    const auto &types = extensions();
    const QString suffix = QFileInfo(source).suffix().toLower();
    if (types.contains(suffix))
        return types.value(suffix);
    // Without a known suffix, use Qt's content sniffing for common raster types.
    static const QHash<QString, QString> mimes{
        {"image/jpeg", "jpg"}, {"image/png", "png"}, {"image/webp", "webp"},
        {"image/avif", "avif"}, {"image/heic", "heic"}, {"image/heif", "heif"},
        {"image/tiff", "tif"}, {"image/bmp", "bmp"}, {"image/gif", "gif"},
        {"image/jxl", "jxl"}, {"image/x-icon", "ico"}, {"image/vnd.microsoft.icon", "ico"},
        {"image/jp2", "jp2"}, {"image/x-photoshop", "psd"}, {"image/vnd.adobe.photoshop", "psd"},
        {"image/x-adobe-dng", "dng"}, {"image/x-canon-cr2", "cr2"}, {"image/x-canon-cr3", "cr3"},
        {"image/x-sony-arw", "arw"}, {"image/x-nikon-nef", "nef"}, {"image/x-fuji-raf", "raf"},
        {"image/x-olympus-orf", "orf"}, {"image/x-panasonic-rw2", "rw2"},
    };
    if (!QFileInfo(source).isFile())
        return {};
    return types.value(mimes.value(QMimeDatabase().mimeTypeForFile(source, QMimeDatabase::MatchContent).name()));
}

struct OutputType {
    QString id, label, extension, coder;
    bool quality;
};
const QList<OutputType> &outputs()
{
    static const QList<OutputType> result{
        {"image:jpeg", "JPEG / JPG", "jpg", "JPEG", true},
        {"image:png", "PNG (lossless)", "png", "PNG", false},
        {"image:webp", "WebP", "webp", "WEBP", true},
        {"image:avif", "AVIF", "avif", "AVIF", true},
        {"image:heic", "HEIC", "heic", "HEIC", true},
        {"image:tiff", "TIFF (lossless)", "tiff", "TIFF", false},
        {"image:bmp", "BMP", "bmp", "BMP", false},
        {"image:gif", "GIF (still image)", "gif", "GIF", false},
        {"image:jxl", "JPEG XL", "jxl", "JXL", true},
        {"image:ico", "ICO (256 × 256 icon)", "ico", "ICO", false},
    };
    return result;
}

struct Probe {
    bool ok = false;
    QByteArray output;
};

Probe runShort(const QString &program, const QStringList &arguments,
               const QString &workDir = {}, int timeoutMs = 4000)
{
    QProcess p;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("LC_ALL", "C");
    p.setProcessEnvironment(environment);
    p.setProcessChannelMode(QProcess::MergedChannels);
    if (!workDir.isEmpty())
        p.setWorkingDirectory(workDir);
    p.start(program, arguments, QIODevice::ReadOnly);
    if (!p.waitForStarted(1000))
        return {};
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(1000);
        return {};
    }
    return {p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0, p.readAll()};
}

struct ImageTools {
    QString magick;
    QString cp;
    QString env;
    QHash<QString, QString> modes;
    QString unavailable;
};

// Discover installed coders once. A one-click action only probes its selected
// encoder; the custom dialog still discovers all available outputs.
ImageTools probeTools()
{
    ImageTools tools;
    tools.cp = QStandardPaths::findExecutable("cp");
    tools.env = QStandardPaths::findExecutable("env");
    for (const QString &candidate : {QStringLiteral("magick"), QStringLiteral("convert")}) {
        const QString path = QStandardPaths::findExecutable(candidate);
        if (path.isEmpty())
            continue;
        const Probe version = runShort(path, {"-version"});
        if (version.ok && version.output.contains("ImageMagick")) {
            tools.magick = path;
            break;
        }
    }
    if (tools.magick.isEmpty()) {
        tools.unavailable = "ImageMagick is not installed. Install the imagemagick package.";
        return tools;
    }
    if (tools.cp.isEmpty()) {
        tools.unavailable = "The coreutils cp program is missing.";
        return tools;
    }
    const Probe formats = runShort(tools.magick, {"-list", "format"});
    if (!formats.ok) {
        tools.unavailable = "ImageMagick could not list its available formats.";
        return tools;
    }
    static const QRegularExpression row(QStringLiteral("^\\s*([A-Z0-9]+)\\*?\\s+\\S+\\s+([r-][w-][+-])\\s"));
    for (const QByteArray &line : formats.output.split('\n')) {
        const auto m = row.match(QString::fromUtf8(line));
        if (m.hasMatch())
            tools.modes.insert(m.captured(1), m.captured(2));
    }
    if (tools.modes.isEmpty()) {
        tools.unavailable = "ImageMagick reported no recognizable image format capabilities.";
        return tools;
    }

    return tools;
}

const ImageTools &imageTools()
{
    static const ImageTools tools = probeTools();
    return tools;
}

// Verify both encoding and decoding of a tiny synthetic image in a single
// process. Checking -list format alone is not sufficient for optional runtime
// delegates such as HEIC/AVIF. Results are lazy and process-local.
bool verifyEncoder(const ImageTools &tools, const OutputType &out,
                   const QStringList &extraArgs = {}, const QString &preset = {})
{
    static QMutex mutex;
    static QHash<QString, bool> verified;
    const QMutexLocker lock(&mutex);
    const QString key = out.coder + ":" + preset;
    if (verified.contains(key))
        return verified.value(key);
    const QString mode = tools.modes.value(out.coder);
    bool ok = false;
    if (mode.size() >= 2 && mode.at(1) == QLatin1Char('w')) {
        const QTemporaryDir probeDir;
        if (probeDir.isValid()) {
            const QString file = "test." + out.extension;
            const QString codedFile = out.coder + ":" + file;
            QStringList args{"-limit", "thread", "2", "-size", "16x16", "xc:#496b9d"};
            if (out.quality)
                args << "-quality" << "85";
            // Verify the actual 256px ICO configuration, not just a tiny
            // icon that might succeed on an encoder with a smaller limit.
            if (out.coder == "ICO")
                args << "-resize" << "256x256" << "-background" << "none"
                     << "-gravity" << "center" << "-extent" << "256x256";
            args << extraArgs;
            if (mode.startsWith('r'))
                args << "-write" << codedFile << "+delete" << codedFile + "[0]"
                     << "-format" << "%wx%h" << "info:";
            else
                args << codedFile;
            const Probe check = runShort(tools.magick, args, probeDir.path());
            const QFileInfo result(QDir(probeDir.path()).filePath(file));
            ok = check.ok && result.isFile() && result.size() > 0
                && (!mode.startsWith('r') || check.output.contains(out.coder == "ICO" ? "256x256" : "16x16"));
        }
    }
    verified.insert(key, ok);
    return ok;
}

bool sizeCapable(const OutputType &out)
{
    // Do not promise arbitrary byte targets for lossless formats; an image
    // must not be silently quantized or converted to a different format.
    return out.coder == "JPEG" || out.coder == "WEBP" || out.coder == "AVIF" || out.coder == "HEIC";
}

bool speedCapable(const OutputType &out)
{
    // The local HEIC delegate rejects explicit speed parameters; unlike AVIF,
    // a generic libheif HEIC encoder may not expose that setting at all.
    return out.coder == "PNG" || out.coder == "WEBP" || out.coder == "AVIF" || out.coder == "JXL";
}

QStringList speedArguments(const OutputType &selected, const QString &preset)
{
    QStringList args;
    // Lossless PNG compression is a speed/encoded-size trade-off, not an
    // image-quality or metadata change. Other lossy presets keep the
    // requested quality parameter and adjust encoder effort only.
    if (selected.coder == "PNG") {
        const QString level = preset == "fast" ? "3" : preset == "quality" ? "7" : "4";
        args << "-define" << "png:compression-level=" + level;
    } else if (selected.coder == "WEBP") {
        if (preset == "fast")
            args << "-define" << "webp:method=2";
        else if (preset == "quality")
            args << "-define" << "webp:method=6";
    } else if (selected.coder == "AVIF") {
        if (preset == "fast")
            args << "-define" << "heic:speed=8";
        else if (preset == "quality")
            args << "-define" << "heic:speed=3";
    } else if (selected.coder == "JXL") {
        if (preset == "fast")
            args << "-define" << "jxl:effort=3";
        else if (preset == "quality")
            args << "-define" << "jxl:effort=9";
    }
    return args;
}

QString sourceProblem(const SourceType &source, const ImageTools &tools)
{
    if (!tools.unavailable.isEmpty())
        return tools.unavailable;
    if (source.raw && tools.env.isEmpty())
        return "The coreutils env program is required for safe camera RAW decoding.";
    if (!tools.modes.value(source.coder).startsWith('r')) {
        if (source.raw)
            return "This ImageMagick build cannot decode " + source.coder + " camera RAW files. Install a build with LibRaw support.";
        return "This ImageMagick build cannot read " + source.coder + " images.";
    }
    return {};
}

struct ImageJob {
    QString program;
    QString workDir;
    QString stagedInput;
    QString inputCoder;
    OutputType out;
    Options options;
    int threads = 2;
    QString rawEnv;
};

constexpr int maxImageAttempts = 7;
constexpr int minimumPhotoSide = 64;
const QString dimensionsFile = QStringLiteral("dimensions.txt");

// Read the post-orientation, post-requested-resize dimensions recorded in
// the first encoding process. No additional image decoding or blocking
// subprocess is necessary in the callback.
int baseLongestSide(const ImageJob &job)
{
    QFile file(QDir(job.workDir).filePath(dimensionsFile));
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    static const QRegularExpression dimensions(QStringLiteral("^(\\d+) (\\d+)$"));
    const auto match = dimensions.match(QString::fromLatin1(file.read(128)).trimmed());
    if (!match.hasMatch())
        return 0;
    bool wOk = false, hOk = false;
    const int width = match.captured(1).toInt(&wOk);
    const int height = match.captured(2).toInt(&hOk);
    if (!wOk || !hOk || width <= 0 || height <= 0 || width > 32768 || height > 32768)
        return 0;
    return std::max(width, height);
}

Plan targetFailure(const ImageJob &job, qint64 actual)
{
    Plan plan;
    plan.error = QStringLiteral("Could not reach the requested file size (%1 bytes). Last attempt: %2 bytes.")
        .arg(job.options.targetBytes).arg(actual);
    if (!job.options.allowDownscale)
        plan.error += " Try allowing image downsizing or selecting a larger size.";
    else
        plan.error += QStringLiteral(" Select a larger size; automatic downsizing stops at a %1-pixel longest side.").arg(minimumPhotoSide);
    if (job.options.keepMetadata)
        plan.error += " Metadata is preserved where supported; disabling metadata preservation may reduce the size.";
    return plan;
}

QStringList encodeArguments(const ImageJob &job, int quality, double scale,
                            bool nativeJpegExtent, bool minimumGeometry)
{
    const Options &options = job.options;
    const OutputType &selected = job.out;
    QStringList args{
        "-limit", "thread", QString::number(job.threads),
        "-limit", "memory", "512MiB",
        "-limit", "map", "1GiB",
        "-limit", "disk", "4GiB",
        "-limit", "time", "600",
        "-limit", "width", "32768",
        "-limit", "height", "32768",
        job.inputCoder + ":" + job.stagedInput + "[0]",
        "-auto-orient",
    };
    if (options.width > 0 || options.height > 0) {
        QString geometry = options.width > 0 ? QString::number(options.width) : QString();
        geometry += 'x';
        if (options.height > 0)
            geometry += QString::number(options.height);
        args << "-resize" << geometry;
    }
    // Always downsize from the original staged file (or the explicitly
    // requested output dimensions), never from an already lossy attempt.
    if (minimumGeometry)
        args << "-resize" << QStringLiteral("%1x%1>").arg(minimumPhotoSide);
    else if (scale < 100.0)
        args << "-resize" << QString::number(scale, 'f', 3) + "%";
    if (selected.coder == "ICO")
        args << "-resize" << "256x256" << "-background" << "none" << "-gravity" << "center"
             << "-extent" << "256x256" << "-strip";
    if (selected.coder == "JPEG")
        args << "-background" << "white" << "-alpha" << "remove" << "-alpha" << "off";
    if (selected.coder == "TIFF")
        args << "-compress" << "Zip";
    if (selected.quality)
        args << "-quality" << QString::number(quality);

    args << speedArguments(selected, options.speedPreset);
    if (!options.keepMetadata)
        args << "-strip";
    // Only use the native JPEG search after the requested quality has already
    // exceeded the limit. The real output size is still checked by the core.
    if (nativeJpegExtent)
        args << "-define" << "jpeg:extent=" + QString::number(options.targetBytes);
    return args;
}

Plan imageAttempt(const ImageJob &job, int attempt, int quality, double scale,
                  bool nativeJpegExtent = false, bool minimumGeometry = false)
{
    Plan plan;
    const QString output = attempt == 0 ? "converted." + job.out.extension
        : QStringLiteral("converted-attempt-%1.%2").arg(attempt + 1).arg(job.out.extension);
    const QDir dir(job.workDir);
    const QFileInfo existing(dir.filePath(output));
    if (existing.exists() || existing.isSymLink()) {
        plan.error = "The temporary conversion destination is not empty.";
        return plan;
    }
    QStringList args = encodeArguments(job, quality, scale, nativeJpegExtent, minimumGeometry);
    const QString codedFile = job.out.coder + ":" + output;
    if (attempt == 0 && job.options.targetBytes > 0 && job.options.allowDownscale) {
        const QFileInfo sidecar(dir.filePath(dimensionsFile));
        if (sidecar.exists() || sidecar.isSymLink()) {
            plan.error = "The temporary conversion destination is not empty.";
            return plan;
        }
        args << "-write" << codedFile << "-format" << "%w %h" << "info:" + dimensionsFile;
    } else {
        args << codedFile;
    }
    if (!job.rawEnv.isEmpty()) {
        // Some LibRaw/OpenMP combinations abort during teardown when more
        // than one OpenMP thread is active, even after writing valid output.
        // Set the per-process environment before Magick/LibRaw initializes;
        // ImageMagick's own thread limit alone is not sufficient. No shell is
        // involved, and all retries use the same staged input and environment.
        QStringList rawArgs{QStringLiteral("OMP_NUM_THREADS=1"), job.program};
        rawArgs += args;
        plan.commands.append({job.rawEnv, rawArgs, job.workDir});
    } else {
        plan.commands.append({job.program, args, job.workDir});
    }
    plan.output = dir.filePath(output);
    if (attempt > 0) {
        QString message = QStringLiteral("Size target: attempt %1 of %2, quality at most %3.")
            .arg(attempt + 1).arg(maxImageAttempts).arg(quality);
        if (minimumGeometry)
            message += QStringLiteral(" Dimensions reduced no further than a %1-pixel longest side (smaller sources are not enlarged).").arg(minimumPhotoSide);
        else if (scale < 100.0)
            message += QStringLiteral(" Dimensions reduced to %1% of the requested size.").arg(scale, 0, 'f', 1);
        plan.warnings << message;
    }
    if (job.options.targetBytes > 0) {
        plan.retry = [job, attempt, quality, scale, nativeJpegExtent, minimumGeometry](qint64 actual) -> Plan {
            if (actual <= job.options.targetBytes || actual <= 0) {
                Plan error;
                error.error = "The encoder returned an invalid size-target retry request.";
                return error;
            }
            if (attempt + 1 >= maxImageAttempts)
                return targetFailure(job, actual);
            if (minimumGeometry) {
                if (quality > 1)
                    return imageAttempt(job, attempt + 1, 1, scale, false, true);
                return targetFailure(job, actual);
            }

            // Without explicit permission, dimensions stay untouched.
            // JPEG's own bounded-quality search is faster than repeatedly
            // decoding the original, but it can miss a very small byte limit,
            // so try quality 1 before reporting failure.
            if (!job.options.allowDownscale && job.out.coder == "JPEG") {
                if (attempt == 0 && quality > 1)
                    return imageAttempt(job, attempt + 1, quality, scale, true);
                if (nativeJpegExtent && quality > 1)
                    return imageAttempt(job, attempt + 1, 1, scale);
            }

            // Estimate the next quality from measured compression ratio.
            // Lossy encoder size is not strictly monotonic; bounded attempts
            // and the independent final byte check avoid a false success.
            const double ratio = double(job.options.targetBytes) / double(actual);
            const int floorQuality = job.options.allowDownscale
                ? std::min(job.options.quality, 30) : 1;
            if (quality > floorQuality) {
                // WebP/AVIF quality scales react strongly at the high end;
                // use a more conservative first reduction to avoid leaving
                // much of a feasible byte budget unused.
                const double power = job.out.coder == "WEBP" ? 0.20
                    : job.out.coder == "AVIF" ? 0.30 : 0.50;
                const int estimate = int(std::floor(quality * std::pow(ratio, power))) - 1;
                const int nextQuality = attempt >= 2 ? floorQuality
                    : std::clamp(std::min(quality - 3, estimate), floorQuality, quality - 1);
                return imageAttempt(job, attempt + 1, nextQuality, scale);
            }
            if (!job.options.allowDownscale)
                return targetFailure(job, actual);

            // The user opted in: once moderate quality reduction has not
            // been sufficient, reduce pixel count using the measured ratio.
            // Never silently produce a useless single-pixel image. The
            // first-attempt dimensions sidecar makes the floor precise even
            // for rotated input, explicit resizing, and tiny source images.
            const int longest = baseLongestSide(job);
            if (longest <= 0) {
                Plan error;
                error.error = "Could not determine image dimensions safely for a size-target retry.";
                return error;
            }
            const double minimumPercent = std::min(100.0, 100.0 * minimumPhotoSide / longest);
            if (attempt + 2 >= maxImageAttempts || scale <= minimumPercent)
                return imageAttempt(job, attempt + 1, 1, scale, false, true);
            const double factor = std::clamp(std::sqrt(ratio) * 0.90, 0.10, 0.80);
            if (scale * factor <= minimumPercent)
                return imageAttempt(job, attempt + 1, quality, scale, false, true);
            const double nextScale = std::ceil(scale * factor * 1000.0) / 1000.0;
            return imageAttempt(job, attempt + 1, quality, nextScale);
        };
    }
    return plan;
}

QString pdfExecutable()
{
    const QFileInfo adjacent(QDir(QCoreApplication::applicationDirPath()).filePath("kconvert-image-pdf"));
    if (adjacent.isFile() && adjacent.isExecutable())
        return adjacent.absoluteFilePath();
    return QStandardPaths::findExecutable("kconvert-image-pdf");
}

const OutputType pdfPng{"image:png", "PNG", "png", "PNG", false};

QString pdfProblem(const SourceType &source, const ImageTools &tools)
{
    const QString problem = sourceProblem(source, tools);
    if (!problem.isEmpty())
        return problem;
    if (pdfExecutable().isEmpty())
        return "The KConvert image-to-PDF helper is not installed.";
    if (!verifyEncoder(tools, pdfPng))
        return "Image-to-PDF requires a working PNG encoder.";
    return {};
}

Format pdfFormat(const SourceType &source, const ImageTools &tools, bool aggregate)
{
    Format format;
    format.id = aggregate ? "image:pdf-merge" : "image:pdf";
    format.label = aggregate ? "PDF (merge images into one document)" : "PDF (one image per document)";
    format.extension = "pdf";
    format.backend = "image";
    format.aggregateOutput = aggregate;
    format.unavailableReason = pdfProblem(source, tools);
    format.available = format.unavailableReason.isEmpty();
    return format;
}

Plan pdfPlan(const QStringList &sources, const Options &options, const QString &workDir)
{
    const auto fail = [](const QString &message) {
        Plan plan;
        plan.error = message;
        return plan;
    };
    if (sources.isEmpty() || sources.size() > imagepdf::maxPages)
        return fail(QStringLiteral("Select 1–%1 images for a PDF.").arg(imagepdf::maxPages));
    if (options.width != 0 || options.height != 0 || options.targetBytes != 0 || options.allowDownscale
        || options.speedPreset != "balanced")
        return fail("PDF export uses automatic A4 page framing; custom dimensions, size targets and speed presets are not supported.");

    const QFileInfo work(workDir);
    if (!work.isAbsolute() || !work.isDir() || !work.isWritable() || work.isSymLink())
        return fail("The conversion needs a writable private temporary directory.");
    const QDir dir(work.absoluteFilePath());
    const auto absent = [&dir](const QString &name) {
        const QFileInfo file(dir.filePath(name));
        return !file.exists() && !file.isSymLink();
    };
    if (!absent("converted.pdf"))
        return fail("The temporary conversion destination is not empty.");

    const ImageTools &tools = imageTools();
    const QString program = pdfExecutable();
    if (program.isEmpty())
        return fail("The KConvert image-to-PDF helper is not installed.");
    // Bound disk use before any copying or decoding. The normalized pages are
    // PNG32, each at most 3508 square; reserve worst-case pixel storage plus
    // original inputs. Do not silently reduce resolution to fit a huge batch.
    qint64 budget = qint64(sources.size()) * imagepdf::maxPageBytes;
    if (budget > imagepdf::maxStagedBytes)
        return fail("This PDF selection exceeds the temporary storage safety limit. Split it into smaller groups.");
    Plan plan;
    QStringList pageFiles;
    bool raw = false, frames = false;
    for (qsizetype i = 0; i < sources.size(); ++i) {
        const QFileInfo input(sources[i]);
        if (!input.isAbsolute() || !input.isFile() || !input.isReadable() || input.size() <= 0)
            return fail("Every PDF page must be a nonempty readable local image file.");
        if (input.size() > imagepdf::maxStagedBytes - budget)
            return fail("This PDF selection exceeds the temporary storage safety limit. Split it into smaller groups.");
        budget += input.size();
        const SourceType type = sourceType(sources[i]);
        if (type.coder.isEmpty())
            return fail("Every PDF page must be a supported raster or camera RAW image.");
        const QString problem = pdfProblem(type, tools);
        if (!problem.isEmpty())
            return fail(problem);
        raw |= type.raw;
        frames |= type.frames;
        const QString suffix = QString::number(i + 1).rightJustified(4, '0');
        const QString stage = "pdf-input-" + suffix + "." + type.extension;
        const QString page = "pdf-page-" + suffix + ".png";
        if (!absent(stage) || !absent(page))
            return fail("The temporary conversion destination is not empty.");
        plan.commands.append({tools.cp, {"--reflink=auto", "--", input.absoluteFilePath(), stage}, dir.absolutePath()});
        const int threads = type.raw ? 1
            : std::clamp(QThread::idealThreadCount(), 1, input.size() >= 2 * 1024 * 1024 ? 6 : 4);
        QStringList args{"-limit", "thread", QString::number(threads), "-limit", "memory", "512MiB",
                         "-limit", "map", "1GiB", "-limit", "disk", "4GiB", "-limit", "time", "600",
                         "-limit", "width", "32768", "-limit", "height", "32768",
                         type.coder + ":" + stage + "[0]", "-auto-orient", "-colorspace", "sRGB",
                         "-resize", QStringLiteral("%1x%1>").arg(imagepdf::maxEdge),
                         "-strip", "-depth", "8", "-define", "png:compression-level=4", "PNG32:" + page};
        if (type.raw) {
            QStringList wrapped{"OMP_NUM_THREADS=1", tools.magick};
            wrapped += args;
            plan.commands.append({tools.env, wrapped, dir.absolutePath()});
        } else {
            plan.commands.append({tools.magick, args, dir.absolutePath()});
        }
        pageFiles << dir.filePath(page);
    }
    const QStorageInfo storage(dir.absolutePath());
    if (storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0
        && budget > storage.bytesAvailable())
        return fail("Not enough temporary disk space to safely assemble the PDF.");
    plan.output = dir.filePath("converted.pdf");
    QStringList args{"--output", plan.output, "--"};
    args += pageFiles;
    plan.commands.append({program, args, dir.absolutePath()});
    plan.warnings << "Images are fitted to A4 pages in selection order, with a white background and 10 mm margins. Source metadata is not copied.";
    plan.warnings << QStringLiteral("PDF raster images retain their aspect ratio; only images larger than %1 pixels on the longest side are reduced for printing.").arg(imagepdf::maxEdge);
    if (raw)
        plan.warnings << "Camera RAW files are decoded and developed using ImageMagick's RAW defaults; support depends on the exact camera model and compression.";
    if (frames)
        plan.warnings << "If a source contains multiple frames or pages, only its first frame is placed in the PDF.";
    return plan;
}

} // namespace

QList<Format> imageFormats(const QString &source, const QString &targetId)
{
    if (!targetId.isEmpty() && !targetId.startsWith("image:"))
        return {};
    const SourceType type = sourceType(source);
    if (type.coder.isEmpty())
        return {};

    const ImageTools &tools = imageTools();
    const QString inputProblem = sourceProblem(type, tools);
    QList<Format> result;
    for (const OutputType &out : outputs()) {
        if (!targetId.isEmpty() && targetId != out.id)
            continue;
        Format f;
        f.id = out.id;
        f.label = out.label;
        f.extension = out.extension;
        f.backend = "image";
        f.quality = out.quality;
        f.resize = out.coder != "ICO";
        f.metadata = out.coder != "ICO";
        f.sizeTarget = sizeCapable(out);
        f.sizeTargetDownscale = f.sizeTarget;
        f.speedControl = speedCapable(out);
        f.unavailableReason = inputProblem;
        if (f.unavailableReason.isEmpty() && !verifyEncoder(tools, out))
            f.unavailableReason = out.coder + " encoder is not available in this ImageMagick installation.";
        f.available = f.unavailableReason.isEmpty();
        result.append(f);
    }
    if (targetId.isEmpty() || targetId == "image:pdf")
        result.append(pdfFormat(type, tools, false));
    return result;
}

QList<Format> imageAggregateFormats(const QStringList &sources, const QString &targetId)
{
    if (sources.size() < 2 || (!targetId.isEmpty() && targetId != "image:pdf-merge"))
        return {};
    for (const QString &source : sources)
        if (sourceType(source).coder.isEmpty())
            return {};
    const ImageTools &tools = imageTools();
    Format result = pdfFormat(sourceType(sources.first()), tools, true);
    if (result.available) {
        if (sources.size() > imagepdf::maxPages)
            result.unavailableReason = QStringLiteral("A merged PDF supports up to %1 images.").arg(imagepdf::maxPages);
        for (const QString &source : sources) {
            if (!result.unavailableReason.isEmpty())
                break;
            result.unavailableReason = sourceProblem(sourceType(source), tools);
        }
        result.available = result.unavailableReason.isEmpty();
    }
    return {result};
}

Plan imageAggregatePlan(const QStringList &sources, const Format &format,
                        const Options &options, const QString &workDir)
{
    if (format.id != "image:pdf-merge" || sources.size() < 2) {
        Plan invalid;
        invalid.error = "Select at least two images to merge into a PDF.";
        return invalid;
    }
    return pdfPlan(sources, options, workDir);
}

Plan imagePlan(const QString &source, const Format &format,
               const Options &options, const QString &workDir)
{
    if (format.id == "image:pdf")
        return pdfPlan({source}, options, workDir);
    Plan plan;
    const auto fail = [&plan](const QString &message) {
        plan.error = message;
        return plan;
    };
    const QFileInfo input(source);
    const QFileInfo work(workDir);
    if (!input.isAbsolute() || !input.isFile() || !input.isReadable())
        return fail("The source must be a readable local image file.");
    if (!work.isAbsolute() || !work.isDir() || !work.isWritable())
        return fail("The conversion needs a writable temporary directory.");

    const SourceType type = sourceType(source);
    if (type.coder.isEmpty())
        return fail("This source is not a supported raster or camera RAW image.");
    const ImageTools &tools = imageTools();
    const QString inputProblem = sourceProblem(type, tools);
    if (!inputProblem.isEmpty())
        return fail(inputProblem);

    const OutputType *selected = nullptr;
    for (const OutputType &out : outputs())
        if (out.id == format.id)
            selected = &out;
    if (!selected)
        return fail("Unknown image output format.");
    if (!verifyEncoder(tools, *selected))
        return fail(selected->coder + " encoder is not available in this ImageMagick installation.");
    if (selected->coder == "ICO" && (options.width != 0 || options.height != 0))
        return fail("ICO output uses a fixed 256 × 256 canvas; custom resizing is not supported.");
    if (selected->quality && (options.quality < 1 || options.quality > 100))
        return fail("Image quality must be between 1 and 100.");
    if (options.width < 0 || options.height < 0 || options.width > 32768 || options.height > 32768
        || qint64(options.width) * options.height > 200000000)
        return fail("Image dimensions must be reasonable (up to 32,768 pixels per side and 200 megapixels).");

    const QDir dir(work.absoluteFilePath());
    const QString staged = "input." + type.extension;
    const QString output = "converted." + selected->extension;
    // The core allocates an isolated working directory for each job. Avoid
    // touching any pre-existing file should the caller pass an unsuitable path.
    if (QFileInfo::exists(dir.filePath(staged)) || QFileInfo::exists(dir.filePath(output))
        || QFileInfo(dir.filePath(staged)).isSymLink() || QFileInfo(dir.filePath(output)).isSymLink())
        return fail("The temporary conversion destination is not empty.");

    if (options.targetBytes < 0 || options.targetBytes > MaxTargetBytes)
        return fail("Target file size is outside the supported range.");
    if (options.allowDownscale && options.targetBytes <= 0)
        return fail("Automatic downsizing requires a positive target file size.");
    if (options.targetBytes > 0 && !sizeCapable(*selected))
        return fail("A target file size is not supported for this format. Choose JPEG, WebP, AVIF or HEIC.");
    if (options.speedPreset != "fast" && options.speedPreset != "balanced" && options.speedPreset != "quality")
        return fail("Unknown image encoder speed preset.");
    if (options.speedPreset != "balanced" && !speedCapable(*selected))
        return fail("A speed preset is not supported for this image format.");
    Options effective = options;
    bool presetFallback = false;
    // An installed delegate can reject optional speed/effort settings on
    // another distribution. Probe only the explicitly selected non-default
    // preset (once), and fall back to the installed encoder's default rather
    // than failing a conversion just because of that optional setting.
    if (options.speedPreset != "balanced" &&
        !verifyEncoder(tools, *selected, speedArguments(*selected, options.speedPreset), options.speedPreset)) {
        effective.speedPreset = "balanced";
        presetFallback = true;
    }

    // A filename such as "photo[1].jpg" or "%d.jpg" has special meaning to
    // ImageMagick even with correct argv quoting. Stage the *exact* local file
    // under an inert name first, preserving its actual source
    // extension/coder and allowing cancellation of this step like any other.
    // The core runs one job at a time; a bounded higher per-image thread
    // budget uses multicore resize/encoding without adding concurrent
    // whole-photo memory pressure.
    const int availableThreads = QThread::idealThreadCount();
    const int threads = type.raw ? 1
        : std::clamp(availableThreads, 1, input.size() >= 2 * 1024 * 1024 ? 6 : 4);
    const ImageJob job{tools.magick, dir.absolutePath(), staged, type.coder, *selected, effective,
                       threads, type.raw ? tools.env : QString{}};
    plan = imageAttempt(job, 0, options.quality, 100.0);
    if (!plan.error.isEmpty())
        return plan;
    plan.commands.prepend({tools.cp, {"--reflink=auto", "--", input.absoluteFilePath(), staged}, dir.absolutePath()});
    if (presetFallback)
        plan.warnings << "The installed image encoder rejected the requested speed preset; using Balanced instead.";
    if (selected->coder == "JPEG")
        plan.warnings << "JPEG does not support transparency; transparent areas are filled with white.";
    if (selected->coder == "ICO")
        plan.warnings << "ICO output fits the image onto a transparent 256 × 256 canvas; source metadata is not copied.";
    else if (options.keepMetadata)
        plan.warnings << "Metadata preservation depends on the source and output formats.";
    if (type.raw)
        plan.warnings << "Camera RAW files are decoded and developed using ImageMagick's RAW defaults; support depends on the exact camera model and compression.";
    if (type.frames)
        plan.warnings << "If the source contains multiple frames or pages, only the first is converted.";
    return plan;
}

} // namespace kconvert
