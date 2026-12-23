#include "media.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSize>
#include <QStandardPaths>
#include <QtMath>

namespace kconvert {
namespace {

enum class SourceKind { Other, Audio, Video };

struct ToolResult {
    bool ok = false;
    QByteArray output;
};

ToolResult runTool(const QString &program, const QStringList &arguments, int timeoutMs = 2500)
{
    if (program.isEmpty())
        return {};
    QProcess process;
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(program, arguments, QIODevice::ReadOnly);
    if (!process.waitForStarted(qMin(600, timeoutMs)))
        return {};
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(600);
        return {};
    }
    return {process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
            process.readAllStandardOutput()};
}

struct HardwareEncoder {
    QString encoder;
    QString device;
    bool available() const { return !encoder.isEmpty(); }
};

struct Tools {
    QString ffmpeg;
    QString ffprobe;
    QSet<QString> encoders;
    QSet<QString> muxers;

    Tools()
        : ffmpeg(QStandardPaths::findExecutable(QStringLiteral("ffmpeg"))),
          ffprobe(QStandardPaths::findExecutable(QStringLiteral("ffprobe")))
    {
        if (ffmpeg.isEmpty())
            return;
        QProcess encProcess, muxProcess;
        encProcess.start(ffmpeg, {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")}, QIODevice::ReadOnly);
        muxProcess.start(ffmpeg, {QStringLiteral("-hide_banner"), QStringLiteral("-muxers")}, QIODevice::ReadOnly);
        QElapsedTimer discovery;
        discovery.start();
        const bool encStarted = encProcess.waitForStarted(600);
        const bool muxStarted = muxProcess.waitForStarted(600);
        const auto collect = [&discovery](QProcess &process, bool started) -> ToolResult {
            if (!started)
                return {};
            if (process.state() != QProcess::NotRunning &&
                !process.waitForFinished(qMax(100, 2500 - int(discovery.elapsed())))) {
                process.kill();
                process.waitForFinished(600);
                return {};
            }
            return {process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
                    process.readAllStandardOutput()};
        };
        const auto enc = collect(encProcess, encStarted);
        const auto mux = collect(muxProcess, muxStarted);
        if (enc.ok) {
            const QRegularExpression pattern(QStringLiteral("^\\s*[VAS][A-Z.]{5}\\s+(\\S+)\\s"));
            for (const auto &line : QString::fromUtf8(enc.output).split(QLatin1Char('\n'))) {
                const auto match = pattern.match(line);
                if (match.hasMatch())
                    encoders.insert(match.captured(1));
            }
        }
        if (mux.ok) {
            const QRegularExpression pattern(QStringLiteral("^\\s*E[d.]?\\s+(\\S+)\\s"));
            for (const auto &line : QString::fromUtf8(mux.output).split(QLatin1Char('\n'))) {
                const auto match = pattern.match(line);
                if (match.hasMatch()) {
                    for (const auto &name : match.captured(1).split(QLatin1Char(',')))
                        muxers.insert(name);
                }
            }
        }
    }

    QStringList supported(const QStringList &choices) const
    {
        QStringList result;
        for (const auto &choice : choices) {
            if (encoders.contains(choice))
                result.append(choice);
        }
        return result;
    }

    QString first(const QStringList &choices) const
    {
        const auto matches = supported(choices);
        return matches.isEmpty() ? QString() : matches.first();
    }
};

const Tools &tools()
{
    static const Tools value;
    return value;
}

HardwareEncoder probeHardware()
{
#ifdef Q_OS_LINUX
    const auto &t = tools();
    // Being present in ffmpeg's encoder catalogue does not imply the GPU/driver
    // can actually encode. Perform a bounded one-frame test on accessible devices.
    const QStringList start{QStringLiteral("-hide_banner"), QStringLiteral("-v"),
                            QStringLiteral("error"), QStringLiteral("-nostdin")};
    const QStringList input{QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                            QStringLiteral("color=size=128x128:rate=1"),
                            QStringLiteral("-frames:v"), QStringLiteral("1")};
    const QStringList end{QStringLiteral("-f"), QStringLiteral("null"), QStringLiteral("-")};
    if (t.encoders.contains(QStringLiteral("h264_nvenc"))
        && QFileInfo::exists(QStringLiteral("/dev/nvidia0"))) {
        const auto result = runTool(t.ffmpeg, start + input
                                    + QStringList{QStringLiteral("-c:v"), QStringLiteral("h264_nvenc")}
                                    + end, 900);
        if (result.ok)
            return {QStringLiteral("h264_nvenc"), {}};
    }
    if (t.encoders.contains(QStringLiteral("h264_vaapi"))) {
        const auto devices = QDir(QStringLiteral("/dev/dri")).entryInfoList(
            {QStringLiteral("renderD*")}, QDir::Files | QDir::System | QDir::NoDotAndDotDot);
        int attempts = 0;
        for (const auto &device : devices) {
            if (!device.isReadable() || !device.isWritable())
                continue;
            const auto path = device.absoluteFilePath();
            const auto result = runTool(t.ffmpeg, start
                + QStringList{QStringLiteral("-vaapi_device"), path} + input
                + QStringList{QStringLiteral("-vf"), QStringLiteral("format=nv12,hwupload"),
                              QStringLiteral("-c:v"), QStringLiteral("h264_vaapi")} + end, 900);
            if (result.ok)
                return {QStringLiteral("h264_vaapi"), path};
            if (++attempts >= 1)
                break;
        }
    }
#endif
    return {};
}

const HardwareEncoder &hardware()
{
    static const auto value = probeHardware();
    return value;
}

SourceKind sourceKind(const QString &source)
{
    const auto suffix = QFileInfo(source).suffix().toLower();
    static const QSet<QString> audioExtensions{QStringLiteral("mp3"), QStringLiteral("flac"),
        QStringLiteral("wav"), QStringLiteral("ogg"), QStringLiteral("oga"), QStringLiteral("opus"),
        QStringLiteral("aac"), QStringLiteral("m4a"), QStringLiteral("aiff"), QStringLiteral("aif"),
        QStringLiteral("wma"), QStringLiteral("alac"), QStringLiteral("ac3"), QStringLiteral("mka"),
        QStringLiteral("amr"), QStringLiteral("ape")};
    static const QSet<QString> videoExtensions{QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("mkv"),
        QStringLiteral("mov"), QStringLiteral("webm"), QStringLiteral("avi"), QStringLiteral("mpg"),
        QStringLiteral("mpeg"), QStringLiteral("ts"), QStringLiteral("mts"), QStringLiteral("m2ts"),
        QStringLiteral("flv"), QStringLiteral("wmv"), QStringLiteral("3gp"), QStringLiteral("ogv"),
        QStringLiteral("vob"), QStringLiteral("gif"), QStringLiteral("asf")};
    if (audioExtensions.contains(suffix))
        return SourceKind::Audio;
    if (videoExtensions.contains(suffix))
        return SourceKind::Video;

    const auto mime = QMimeDatabase().mimeTypeForFile(source, QMimeDatabase::MatchExtension).name();
    if (mime.startsWith(QStringLiteral("audio/")))
        return SourceKind::Audio;
    if (mime.startsWith(QStringLiteral("video/")))
        return SourceKind::Video;
    return SourceKind::Other;
}

struct Definition {
    QString id, label, extension, muxer;
    QStringList codecs;
    QStringList companionAudio;
    bool video = false;
    bool gif = false;
    bool quality = false;
    bool resize = false;
    bool metadata = false;
    bool bitrate = false;
};

const QList<Definition> &definitions()
{
    static const QStringList mp4Video{QStringLiteral("libx264"), QStringLiteral("libx265"),
        QStringLiteral("libopenh264"), QStringLiteral("mpeg4")};
    static const QStringList mkvVideo = mp4Video
        + QStringList{QStringLiteral("libvpx-vp9"), QStringLiteral("libvpx"),
            QStringLiteral("libaom-av1"), QStringLiteral("libsvtav1")};
    static const QStringList webmVideo{QStringLiteral("libvpx-vp9"), QStringLiteral("libvpx"),
        QStringLiteral("libaom-av1"), QStringLiteral("libsvtav1")};
    static const QStringList aac{QStringLiteral("aac"), QStringLiteral("libfdk_aac")};
    static const QStringList opusVorbis{QStringLiteral("libopus"), QStringLiteral("libvorbis")};
    static const QList<Definition> values{
        {QStringLiteral("media:mp4"), QStringLiteral("MP4 video"), QStringLiteral("mp4"),
            QStringLiteral("mp4"), mp4Video, aac, true, false, true, true, true, true},
        {QStringLiteral("media:mkv"), QStringLiteral("Matroska video"), QStringLiteral("mkv"),
            QStringLiteral("matroska"), mkvVideo, aac + opusVorbis, true, false, true, true, true, true},
        {QStringLiteral("media:mov"), QStringLiteral("QuickTime video"), QStringLiteral("mov"),
            QStringLiteral("mov"), mp4Video, aac, true, false, true, true, true, true},
        {QStringLiteral("media:webm"), QStringLiteral("WebM video"), QStringLiteral("webm"),
            QStringLiteral("webm"), webmVideo, opusVorbis, true, false, true, true, true, true},
        {QStringLiteral("media:gif"), QStringLiteral("Animated GIF"), QStringLiteral("gif"),
            QStringLiteral("gif"), {QStringLiteral("gif")}, {}, true, true, true, true, false, false},
        {QStringLiteral("media:mp3"), QStringLiteral("MP3 audio"), QStringLiteral("mp3"),
            QStringLiteral("mp3"), {QStringLiteral("libmp3lame"), QStringLiteral("libshine")},
            {}, false, false, true, false, true, true},
        {QStringLiteral("media:flac"), QStringLiteral("FLAC audio"), QStringLiteral("flac"),
            QStringLiteral("flac"), {QStringLiteral("flac")},
            {}, false, false, false, false, true, false},
        {QStringLiteral("media:wav"), QStringLiteral("WAV audio"), QStringLiteral("wav"),
            QStringLiteral("wav"), {QStringLiteral("pcm_s16le"), QStringLiteral("pcm_s24le"),
                QStringLiteral("pcm_s32le"), QStringLiteral("pcm_f32le")},
            {}, false, false, false, false, true, false},
        {QStringLiteral("media:ogg"), QStringLiteral("Ogg audio"), QStringLiteral("ogg"),
            QStringLiteral("ogg"), opusVorbis, {}, false, false, true, false, true, true},
        {QStringLiteral("media:aac"), QStringLiteral("AAC audio (ADTS)"), QStringLiteral("aac"),
            QStringLiteral("adts"), aac, {}, false, false, true, false, false, true},
        {QStringLiteral("media:m4a"), QStringLiteral("M4A audio"), QStringLiteral("m4a"),
            QStringLiteral("ipod"), aac, {}, false, false, true, false, true, true},
    };
    return values;
}

bool isH264(const QString &codec)
{
    return codec == QStringLiteral("libx264") || codec == QStringLiteral("libopenh264");
}

Format makeFormat(const Definition &def, bool probeAcceleration)
{
    const auto &t = tools();
    Format format;
    format.id = def.id;
    format.label = def.label;
    format.extension = def.extension;
    format.backend = QStringLiteral("media");
    format.codecs = t.supported(def.codecs);
    format.codec = format.codecs.size() > 1;
    format.quality = def.quality;
    format.resize = def.resize;
    format.metadata = def.metadata;
    format.bitrate = def.bitrate;
    format.sizeTarget = def.bitrate && !t.ffprobe.isEmpty();
    format.sizeTargetDownscale = def.video && format.sizeTarget;
    for (const auto &codec : format.codecs) {
        if (codec == QStringLiteral("libx264") || codec == QStringLiteral("libx265")
            || codec.startsWith(QStringLiteral("libvpx"))
            || codec == QStringLiteral("libaom-av1") || codec == QStringLiteral("libsvtav1"))
            format.speedControl = true;
    }

    if (t.ffmpeg.isEmpty())
        format.unavailableReason = QStringLiteral("FFmpeg is not installed.");
    else if (!t.muxers.contains(def.muxer))
        format.unavailableReason = QStringLiteral("The installed FFmpeg does not support the %1 output container.")
            .arg(def.muxer);
    else if (format.codecs.isEmpty())
        format.unavailableReason = QStringLiteral("The installed FFmpeg lacks a compatible encoder for %1.")
            .arg(def.label);
    else if (!def.companionAudio.isEmpty() && t.first(def.companionAudio).isEmpty())
        format.unavailableReason = QStringLiteral("The installed FFmpeg lacks a compatible audio encoder for %1.")
            .arg(def.label);
    else if (def.gif && (!t.encoders.contains(QStringLiteral("png")) ||
                        !t.muxers.contains(QStringLiteral("image2"))))
        format.unavailableReason = QStringLiteral("The GIF conversion requires FFmpeg's PNG encoder and image2 muxer.");

    format.available = format.unavailableReason.isEmpty();
    if (format.available && probeAcceleration
        && (format.codecs.contains(QStringLiteral("libx264")) ||
            format.codecs.contains(QStringLiteral("libopenh264")))) {
        format.acceleration = hardware().available();
    }
    return format;
}

struct Probe {
    bool valid = false;
    int video = 0, audio = 0, subtitles = 0, others = 0, channels = 0;
    int width = 0, height = 0;
    double fps = 25.0;
    qint64 durationMs = 0;
    QStringList streamTypes, streamSignatures;
};

Probe probeSource(const QString &source)
{
    const auto result = runTool(tools().ffprobe,
        {QStringLiteral("-v"), QStringLiteral("error"),
         QStringLiteral("-protocol_whitelist"), QStringLiteral("file,pipe,crypto"),
         QStringLiteral("-show_entries"), QStringLiteral("format=duration:stream=codec_type,codec_name,channels,width,height,avg_frame_rate:stream_disposition=attached_pic:stream_side_data=rotation"),
         QStringLiteral("-of"), QStringLiteral("json"), QStringLiteral("-i"), source}, 2500);
    const auto json = QJsonDocument::fromJson(result.output);
    if (!result.ok || !json.isObject())
        return {};
    const auto root = json.object();
    const auto streams = root.value(QStringLiteral("streams")).toArray();
    Probe value;
    value.valid = true;
    bool durationOk = false;
    const auto duration = root.value(QStringLiteral("format")).toObject()
        .value(QStringLiteral("duration")).toString().toDouble(&durationOk);
    if (durationOk && qIsFinite(duration) && duration > 0 && duration < 31'536'000.0)
        value.durationMs = qRound64(duration * 1000.0);
    for (const auto &raw : streams) {
        const auto stream = raw.toObject();
        const auto type = stream.value(QStringLiteral("codec_type")).toString();
        const auto codec = stream.value(QStringLiteral("codec_name")).toString();
        value.streamTypes.append(type);
        value.streamSignatures.append(type + QLatin1Char(':') + codec);
        if (type == QStringLiteral("video")
            && stream.value(QStringLiteral("disposition")).toObject()
                .value(QStringLiteral("attached_pic")).toInt() == 0) {
            if (value.video++ == 0) {
                value.width = stream.value(QStringLiteral("width")).toInt();
                value.height = stream.value(QStringLiteral("height")).toInt();
                const auto rate = stream.value(QStringLiteral("avg_frame_rate")).toString().split(QLatin1Char('/'));
                if (rate.size() == 2) {
                    bool okNumerator = false, okDenominator = false;
                    const auto numerator = rate.first().toDouble(&okNumerator);
                    const auto denominator = rate.last().toDouble(&okDenominator);
                    if (okNumerator && okDenominator && denominator > 0) {
                        const auto fps = numerator / denominator;
                        if (qIsFinite(fps) && fps > 0.1 && fps <= 1000.0)
                            value.fps = fps;
                    }
                }
                for (const auto &sideData : stream.value(QStringLiteral("side_data_list")).toArray()) {
                    const auto rotation = sideData.toObject().value(QStringLiteral("rotation")).toInt();
                    if (qAbs(rotation % 180) == 90) {
                        qSwap(value.width, value.height);
                        break;
                    }
                }
            }
        } else if (type == QStringLiteral("audio")) {
            if (value.audio++ == 0)
                value.channels = stream.value(QStringLiteral("channels")).toInt();
        } else if (type == QStringLiteral("subtitle"))
            ++value.subtitles;
        else
            ++value.others;
    }
    return value;
}

QStringList commonStart()
{
    return {QStringLiteral("-hide_banner"), QStringLiteral("-nostdin"), QStringLiteral("-n"),
        QStringLiteral("-loglevel"), QStringLiteral("warning"), QStringLiteral("-nostats"),
        QStringLiteral("-progress"), QStringLiteral("pipe:1")};
}

QStringList localInput(const QString &path)
{
    return {QStringLiteral("-protocol_whitelist"), QStringLiteral("file,pipe,crypto"),
        QStringLiteral("-i"), path};
}

QStringList metadataArgs(bool keep)
{
    QStringList args{QStringLiteral("-map_metadata"), keep ? QStringLiteral("0") : QStringLiteral("-1"),
        QStringLiteral("-map_chapters"), keep ? QStringLiteral("0") : QStringLiteral("-1")};
    // A negative global mapping alone does not disable automatic stream metadata.
    if (!keep)
        args += {QStringLiteral("-map_metadata:s"), QStringLiteral("-1")};
    return args;
}

QString scaleFilter(const Options &options, bool even)
{
    const int width = even && options.width > 0 ? options.width / 2 * 2 : options.width;
    const int height = even && options.height > 0 ? options.height / 2 * 2 : options.height;
    if (width > 0 && height > 0)
        return QStringLiteral("scale=%1:%2:force_original_aspect_ratio=decrease%3:flags=lanczos")
            .arg(width).arg(height).arg(even ? QStringLiteral(":force_divisible_by=2") : QString());
    if (width > 0)
        return QStringLiteral("scale=%1:%2:flags=lanczos").arg(width).arg(even ? -2 : -1);
    if (height > 0)
        return QStringLiteral("scale=%1:%2:flags=lanczos").arg(even ? -2 : -1).arg(height);
    // Common delivery codecs use chroma subsampling and require even dimensions.
    return even ? QStringLiteral("scale=max(2\\,trunc(iw/2)*2):max(2\\,trunc(ih/2)*2)") : QString();
}

bool hardwareResolutionSafe(const Probe &probe, const Options &options)
{
    if (!probe.valid || probe.width <= 0 || probe.height <= 0)
        return false;
    const auto sourceWidth = static_cast<double>(probe.width);
    const auto sourceHeight = static_cast<double>(probe.height);
    const auto targetWidth = options.width / 2 * 2;
    const auto targetHeight = options.height / 2 * 2;
    double factor = 1.0;
    if (targetWidth > 0 && targetHeight > 0)
        factor = qMin(targetWidth / sourceWidth, targetHeight / sourceHeight);
    else if (targetWidth > 0)
        factor = targetWidth / sourceWidth;
    else if (targetHeight > 0)
        factor = targetHeight / sourceHeight;
    const auto width = static_cast<int>(sourceWidth * factor) / 2 * 2;
    const auto height = static_cast<int>(sourceHeight * factor) / 2 * 2;
    // The feature is enabled only after a real 128x128 encode. Keep conservative
    // limits for common H.264 hardware and fall back to software outside them.
    return width >= 128 && height >= 128 && width <= 4096 && height <= 4096;
}

QString rateValue(int value)
{
    return QString::number(value) + QLatin1Char('k');
}

QStringList videoEncoding(const QString &codec, const Options &options, bool strictTarget = false)
{
    QStringList args{QStringLiteral("-c:v"), codec};
    const int crf = qRound(40.0 - 0.25 * options.quality);
    const int vpxCrf = qRound(52.0 - 0.36 * options.quality);
    const bool targetRate = options.bitrateKbps > 0;

    const bool fast = options.speedPreset == QStringLiteral("fast");
    const bool quality = options.speedPreset == QStringLiteral("quality");
    if (codec == QStringLiteral("libx264") || codec == QStringLiteral("libx265"))
        args += {QStringLiteral("-preset"), fast ? QStringLiteral("veryfast")
                    : (quality ? QStringLiteral("slow") : QStringLiteral("medium"))};
    else if (codec == QStringLiteral("libvpx-vp9") || codec == QStringLiteral("libvpx")) {
        // Good/CPU-used keeps codec compatibility in the fast preset, without
        // forcing realtime mode's different rate control.
        args += {QStringLiteral("-deadline"), QStringLiteral("good"),
                 QStringLiteral("-cpu-used"), fast ? QStringLiteral("6")
                    : (quality ? QStringLiteral("2") : QStringLiteral("4"))};
    } else if (codec == QStringLiteral("libaom-av1"))
        args += {QStringLiteral("-cpu-used"), fast ? QStringLiteral("8")
                    : (quality ? QStringLiteral("3") : QStringLiteral("6"))};
    else if (codec == QStringLiteral("libsvtav1"))
        args += {QStringLiteral("-preset"), fast ? QStringLiteral("10")
                    : (quality ? QStringLiteral("5") : QStringLiteral("8"))};
    else if (codec == QStringLiteral("h264_nvenc"))
        args += {QStringLiteral("-preset"), fast ? QStringLiteral("p2")
                    : (quality ? QStringLiteral("p6") : QStringLiteral("p4"))};

    if (targetRate) {
        args += {QStringLiteral("-b:v"), rateValue(options.bitrateKbps)};
        // VBV reduces bitrate spikes for these encoders, but does not guarantee
        // a byte count. The retry/publish checks independently enforce the cap.
        if (strictTarget && (codec == QStringLiteral("libx264") || codec == QStringLiteral("libx265")
                              || codec == QStringLiteral("mpeg4")))
            args += {QStringLiteral("-maxrate"), rateValue(options.bitrateKbps),
                     QStringLiteral("-bufsize"), rateValue(options.bitrateKbps * 2)};
    } else if (codec == QStringLiteral("libx264") || codec == QStringLiteral("libx265"))
        args += {QStringLiteral("-crf"), QString::number(crf)};
    else if (codec == QStringLiteral("libvpx-vp9") || codec == QStringLiteral("libaom-av1")) {
        args += {QStringLiteral("-crf"), QString::number(vpxCrf),
                 QStringLiteral("-b:v"), QStringLiteral("0")};
    } else if (codec == QStringLiteral("libvpx")) {
        args += {QStringLiteral("-crf"), QString::number(vpxCrf),
                 QStringLiteral("-b:v"), QStringLiteral("2M")};
    } else if (codec == QStringLiteral("libsvtav1"))
        args += {QStringLiteral("-crf"), QString::number(vpxCrf)};
    else if (codec == QStringLiteral("mpeg4"))
        args += {QStringLiteral("-q:v"), QString::number(qRound(14.0 - 0.12 * options.quality))};
    else if (codec == QStringLiteral("h264_nvenc")) {
        args += {QStringLiteral("-rc"), QStringLiteral("vbr"), QStringLiteral("-cq"), QString::number(crf),
                 QStringLiteral("-b:v"), QStringLiteral("0")};
    } else if (codec == QStringLiteral("h264_vaapi"))
        args += {QStringLiteral("-qp"), QString::number(crf)};
    else
        args += {QStringLiteral("-b:v"), rateValue(400 + options.quality * 30)};

    if (codec != QStringLiteral("h264_vaapi"))
        args += {QStringLiteral("-pix_fmt"),
                 codec == QStringLiteral("h264_nvenc") ? QStringLiteral("nv12") : QStringLiteral("yuv420p")};
    return args;
}

int normalizeAudioRate(const QString &codec, int rate);

QStringList audioEncoding(const QString &codec, const Options &options, int channels)
{
    QStringList args{QStringLiteral("-c:a"), codec};
    if (codec == QStringLiteral("flac") || codec.startsWith(QStringLiteral("pcm_")))
        return args;

    if ((codec == QStringLiteral("libmp3lame") || codec == QStringLiteral("libshine"))
        && (channels > 2 || channels == 0))
        args += {QStringLiteral("-ac"), QStringLiteral("2")};
    if (codec == QStringLiteral("libmp3lame") && options.bitrateKbps == 0)
        args += {QStringLiteral("-q:a"), QString::number(qRound(9.0 * (100 - options.quality) / 100.0))};
    else if (codec == QStringLiteral("libvorbis") && options.bitrateKbps == 0)
        args += {QStringLiteral("-q:a"), QString::number(qRound(10.0 * options.quality / 100.0))};
    else {
        const int defaultRate = codec == QStringLiteral("libopus")
            ? 48 + options.quality : 64 + qRound(1.92 * options.quality);
        int rate = options.bitrateKbps > 0 ? options.bitrateKbps : defaultRate;
        // libshine requires one of the legal MPEG-1 Layer III CBR rates.
        // Unlike libmp3lame, it rejects arbitrary requests such as 227 kb/s.
        if (codec == QStringLiteral("libshine"))
            rate = normalizeAudioRate(codec, rate);
        args += {QStringLiteral("-b:a"), rateValue(rate)};
    }
    return args;
}

bool audioBitrateValid(const QString &codec, int bitrate)
{
    if (bitrate == 0)
        return true;
    if (codec == QStringLiteral("libmp3lame") || codec == QStringLiteral("libshine"))
        return bitrate >= 32 && bitrate <= 320;
    if (codec == QStringLiteral("libopus"))
        return bitrate >= 6 && bitrate <= 510;
    return bitrate >= 8 && bitrate <= 1000;
}

Plan failed(const QString &message)
{
    Plan plan;
    plan.error = message;
    return plan;
}

struct TargetRates {
    int videoKbps = 0;
    int audioKbps = 0;
    int total() const { return videoKbps + audioKbps; }
};

constexpr int MaxTargetAttempts = 4;
constexpr int MinVideoKbps = 64;

bool isMp3(const QString &codec)
{
    return codec == QStringLiteral("libmp3lame") || codec == QStringLiteral("libshine");
}

int minAudioKbps(const QString &codec, int channels)
{
    if (isMp3(codec))
        return 32;
    if (codec == QStringLiteral("libopus"))
        return qBound(16, 8 * qMax(1, channels), 64);
    if (codec == QStringLiteral("libvorbis"))
        return channels <= 1 ? 48 : 64;
    // AAC encoders: conservatively reserve enough bits for a complete stream.
    return qBound(24, 16 * qMax(1, channels), 96);
}

int normalizeAudioRate(const QString &codec, int rate)
{
    if (isMp3(codec)) {
        static constexpr int legal[] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160,
                                          192, 224, 256, 320};
        int selected = 0;
        for (const auto value : legal)
            if (value <= rate)
                selected = value;
        return selected;
    }
    if (codec == QStringLiteral("libopus"))
        return qMin(rate, 510);
    if (codec == QStringLiteral("libvorbis"))
        return qMin(rate, 500);
    return qMin(rate, 320);
}

TargetRates targetRates(const Definition &def, const QString &codec, const Options &options,
                        const Probe &probe, int budget)
{
    TargetRates rates;
    if (!def.video) {
        const auto minRate = minAudioKbps(codec, probe.channels);
        // A maximum file size must not force an unnecessarily high bitrate
        // (some encoders also reject extreme nominal rates at mono layouts).
        int preferredRate = 64 + qRound(1.92 * options.quality);
        if (isMp3(codec))
            preferredRate = 64 + qRound(2.56 * options.quality);
        else if (codec == QStringLiteral("libopus"))
            preferredRate = 48 + options.quality;
        else if (codec == QStringLiteral("libvorbis"))
            preferredRate = probe.channels <= 1 ? 48 + qRound(1.44 * options.quality)
                                               : 64 + qRound(2.56 * options.quality);
        const auto maxRate = options.bitrateKbps > 0 ? options.bitrateKbps : qMax(minRate, preferredRate);
        const auto rate = normalizeAudioRate(codec, qMin(budget, maxRate));
        if (rate >= minRate)
            rates.audioKbps = rate;
        return rates;
    }
    const auto audioCodec = tools().first(def.companionAudio);
    const auto minAudio = probe.audio > 0 ? minAudioKbps(audioCodec, probe.channels) : 0;
    if (budget < MinVideoKbps + minAudio)
        return rates;
    if (minAudio > 0) {
        const auto preferred = audioCodec == QStringLiteral("libopus")
            ? 48 + options.quality : 64 + qRound(1.92 * options.quality);
        rates.audioKbps = normalizeAudioRate(audioCodec,
            qBound(minAudio, budget / 5, qMax(minAudio, preferred)));
        rates.audioKbps = qMin(rates.audioKbps, budget - MinVideoKbps);
        if (rates.audioKbps < minAudio)
            return {};
    }
    // A very large size cap is a maximum, not a goal to waste disk/bandwidth.
    // Bound the video rate to a conservative ceiling for the input geometry.
    const auto pixels = double(qMax(128, probe.width)) * qMax(128, probe.height);
    const auto reasonableRate = qBound(256, qRound(qMin(100000.0,
        pixels * probe.fps * (0.10 + 0.0028 * options.quality) / 1000.0)), 100000);
    const auto explicitRate = options.bitrateKbps > 0 ? options.bitrateKbps : 100000;
    rates.videoKbps = qMin(budget - rates.audioKbps, qMin(reasonableRate, explicitRate));
    return rates.videoKbps >= MinVideoKbps ? rates : TargetRates{};
}

int initialBudget(qint64 cap, qint64 durationMs, bool video)
{
    // Allow room for muxer tables, framing and optional metadata. This is only
    // an estimate: each completed file is measured before it can be published.
    const qint64 overhead = qMax<qint64>(video ? 4096 : 1536, cap / 25);
    if (durationMs <= 0 || cap <= overhead)
        return 0;
    const auto budget = (static_cast<long double>(cap) - overhead) * 8.0L / durationMs;
    return static_cast<int>(qMin<long double>(1000000.0L, budget));
}

QSize requestedVideoSize(const Probe &probe, const Options &options)
{
    if (probe.width <= 0 || probe.height <= 0)
        return {};
    auto factor = 1.0;
    if (options.width > 0 && options.height > 0)
        factor = qMin(double(options.width) / probe.width, double(options.height) / probe.height);
    else if (options.width > 0)
        factor = double(options.width) / probe.width;
    else if (options.height > 0)
        factor = double(options.height) / probe.height;
    return {qMax(2, int(probe.width * factor) / 2 * 2),
            qMax(2, int(probe.height * factor) / 2 * 2)};
}

Options targetVideoOptions(const Probe &probe, const Options &original, int videoKbps,
                           QStringList &warnings)
{
    auto options = original;
    options.bitrateKbps = videoKbps;
    const auto requested = requestedVideoSize(probe, original);
    if (!requested.isValid())
        return options;
    const auto area = double(requested.width()) * requested.height();
    // This is a conservative quality heuristic; actual compressibility varies.
    const auto bpp = videoKbps * 1000.0 / (probe.fps * area);
    if (!original.allowDownscale) {
        if (bpp < 0.025)
            warnings.append(QStringLiteral("This size cap is very small for the current video resolution. "
                                           "Image quality may be reduced; enable downscaling or use a larger cap."));
        return options;
    }
    if (bpp < 0.06) {
        const auto scale = qMin(1.0, qMax(qSqrt(bpp / 0.06),
            qMin(1.0, 64.0 / qMin(requested.width(), requested.height()))));
        if (scale < 0.95) {
            options.width = qMax(2, int(requested.width() * scale) / 2 * 2);
            options.height = qMax(2, int(requested.height() * scale) / 2 * 2);
            warnings.append(QStringLiteral("Allowed downscaling: %1 × %2 pixels maximum.")
                            .arg(options.width).arg(options.height));
        }
    }
    return options;
}

Plan buildAttempt(const QString &inputPath, const Definition &def, const QString &codec,
                  const Options &original, const Probe &probe, const QString &workDir,
                  HardwareEncoder acceleration, const TargetRates &rates, int attempt)
{
    Plan plan;
    plan.durationMs = probe.durationMs;
    const bool target = original.targetBytes > 0;
    auto options = original;
    if (target) {
        acceleration = {};
        if (def.video)
            options = targetVideoOptions(probe, original, rates.videoKbps, plan.warnings);
        else
            options.bitrateKbps = rates.audioKbps;
        if (attempt == 0 && original.hardwareAcceleration)
            plan.warnings.append(QStringLiteral("Target size uses software encoding for more predictable bitrate control."));
        plan.warnings.append(QStringLiteral("Size target: attempt %1 of %2, planned bitrate %3 kb/s.")
                             .arg(attempt + 1).arg(MaxTargetAttempts).arg(rates.total()));
    } else if (original.hardwareAcceleration && !acceleration.available()) {
        plan.warnings.append(QStringLiteral("No tested H.264 hardware encoder is available for this codec. "
                                            "Using software encoding instead."));
    }
    if (acceleration.available() && !hardwareResolutionSafe(probe, options)) {
        plan.warnings.append(QStringLiteral("The requested output resolution is outside the safe tested "
                                            "hardware encoding range. Using software encoding instead."));
        acceleration = {};
    }
    const QDir outputDir(workDir);
    plan.output = outputDir.absoluteFilePath((target ? QStringLiteral("converted-%1.").arg(attempt)
                                                     : QStringLiteral("converted.")) + def.extension);
    if (QFileInfo::exists(plan.output) || QFileInfo(plan.output).isSymLink())
        return failed(QStringLiteral("The private conversion output already exists."));
    const bool keepMetadata = def.metadata && options.keepMetadata;
    if (def.video && !def.gif && options.speedPreset != QStringLiteral("balanced")
        && (codec == QStringLiteral("mpeg4") || codec == QStringLiteral("libopenh264")
            || acceleration.encoder == QStringLiteral("h264_vaapi")))
        plan.warnings.append(QStringLiteral("This encoder does not expose a compatible speed preset. "
                                            "Its default encoding speed is used."));

    if (probe.valid && (probe.video > 1 || probe.audio > 1 || probe.subtitles > 0 || probe.others > 0))
        plan.warnings.append(QStringLiteral("Only the first video and audio streams are used. "
                                            "Additional streams, subtitles and cover art are omitted."));
    if (!target && codec == QStringLiteral("libshine") && original.bitrateKbps > 0
        && normalizeAudioRate(codec, original.bitrateKbps) != original.bitrateKbps)
        plan.warnings.append(QStringLiteral("libshine uses discrete MP3 bitrates. Rounded down to %1 kb/s.")
                             .arg(normalizeAudioRate(codec, original.bitrateKbps)));
    if (!def.video && (codec == QStringLiteral("libmp3lame") || codec == QStringLiteral("libshine"))
        && probe.channels > 2)
        plan.warnings.append(QStringLiteral("Multichannel audio will be downmixed to stereo for MP3."));
    if (def.video && !def.gif && ((options.width % 2) != 0 || (options.height % 2) != 0))
        plan.warnings.append(QStringLiteral("Video dimensions are rounded down to even numbers for codec compatibility."));

    if (def.gif) {
        // Two passes avoid buffering a complete decoded video in a filter split.
        const auto palette = outputDir.absoluteFilePath(QStringLiteral("palette.png"));
        if (QFileInfo::exists(palette) || QFileInfo(palette).isSymLink())
            return failed(QStringLiteral("The private GIF palette already exists."));
        QString filter = QStringLiteral("fps=15");
        const auto resize = scaleFilter(options, false);
        if (!resize.isEmpty())
            filter += QLatin1Char(',') + resize;
        const auto colors = 64 + qRound(1.92 * options.quality);
        auto first = commonStart() + localInput(inputPath);
        first += {QStringLiteral("-map"), QStringLiteral("0:V:0"), QStringLiteral("-an"),
                  QStringLiteral("-sn"), QStringLiteral("-dn"), QStringLiteral("-vf"),
                  filter + QStringLiteral(",palettegen=max_colors=%1").arg(colors),
                  QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("-c:v"),
                  QStringLiteral("png"), QStringLiteral("-update"), QStringLiteral("1"),
                  QStringLiteral("-f"), QStringLiteral("image2"), palette};
        auto second = commonStart() + localInput(inputPath) + localInput(palette);
        second += {QStringLiteral("-filter_complex"),
                   QStringLiteral("[0:V:0]%1[v];[v][1:v:0]paletteuse=dither=sierra2_4a[out]").arg(filter),
                   QStringLiteral("-map"), QStringLiteral("[out]"), QStringLiteral("-an"),
                   QStringLiteral("-sn"), QStringLiteral("-dn"), QStringLiteral("-c:v"),
                   QStringLiteral("gif"), QStringLiteral("-loop"), QStringLiteral("0")};
        second += metadataArgs(false);
        second += {QStringLiteral("-f"), QStringLiteral("gif"), plan.output};
        plan.commands = {{tools().ffmpeg, first, workDir}, {tools().ffmpeg, second, workDir}};
        plan.warnings.append(QStringLiteral("GIF output has no audio and uses 15 frames per second."));
        return plan;
    }

    auto args = commonStart();
    if (acceleration.available() && !acceleration.device.isEmpty())
        args += {QStringLiteral("-vaapi_device"), acceleration.device};
    args += localInput(inputPath);
    if (def.video) {
        args += {QStringLiteral("-map"), QStringLiteral("0:V:0"),
                 QStringLiteral("-map"), QStringLiteral("0:a:0?"),
                 QStringLiteral("-sn"), QStringLiteral("-dn")};
        const bool alreadyEven = probe.valid && probe.width > 0 && probe.height > 0
            && probe.width % 2 == 0 && probe.height % 2 == 0 && options.width == 0 && options.height == 0;
        auto filter = alreadyEven ? QString() : scaleFilter(options, true);
        if (acceleration.encoder == QStringLiteral("h264_vaapi")) {
            if (!filter.isEmpty())
                filter += QLatin1Char(',');
            filter += QStringLiteral("format=nv12,hwupload");
        }
        if (!filter.isEmpty())
            args += {QStringLiteral("-vf"), filter};
        args += videoEncoding(acceleration.available() ? acceleration.encoder : codec, options, target);
        const auto audioCodec = tools().first(def.companionAudio);
        Options audioOptions;
        audioOptions.quality = options.quality;
        if (target)
            audioOptions.bitrateKbps = rates.audioKbps;
        args += audioEncoding(audioCodec, audioOptions, probe.channels);
        if (codec == QStringLiteral("libx265") && (def.muxer == QStringLiteral("mp4") ||
                                                   def.muxer == QStringLiteral("mov")))
            args += {QStringLiteral("-tag:v"), QStringLiteral("hvc1")};
        if (def.muxer == QStringLiteral("mp4") || def.muxer == QStringLiteral("mov"))
            args += {QStringLiteral("-movflags"), QStringLiteral("+faststart")};
    } else {
        args += {QStringLiteral("-map"), QStringLiteral("0:a:0"), QStringLiteral("-vn"),
                 QStringLiteral("-sn"), QStringLiteral("-dn")};
        args += audioEncoding(codec, options, probe.channels);
        if (def.muxer == QStringLiteral("ipod"))
            args += {QStringLiteral("-movflags"), QStringLiteral("+faststart")};
    }
    args += metadataArgs(keepMetadata);
    args += {QStringLiteral("-f"), def.muxer, plan.output};
    plan.commands = {{tools().ffmpeg, args, workDir}};
    if (target) {
        plan.retry = [inputPath, def, codec, original, probe, workDir, rates, attempt](qint64 actualBytes) -> Plan {
            if (actualBytes <= original.targetBytes || attempt + 1 >= MaxTargetAttempts)
                return failed(QStringLiteral("Could not reach the target size within the bounded encoding attempts. "
                                             "Choose a larger size or, for video, allow downscaling."));
            const auto factor = qMin(0.94L, 0.95L * original.targetBytes / actualBytes);
            auto lowerBudget = static_cast<int>(rates.total() * factor);
            lowerBudget = qMin(lowerBudget, rates.total() - 1);
            const auto nextRates = targetRates(def, codec, original, probe, lowerBudget);
            if (nextRates.total() <= 0 || nextRates.total() >= rates.total())
                return failed(QStringLiteral("The size cap could not be reached even with the minimum supported bitrates. "
                                             "Choose a larger size or strip optional metadata."));
            return buildAttempt(inputPath, def, codec, original, probe, workDir, {}, nextRates, attempt + 1);
        };
    }
    return plan;
}

// Explicit editing tools are separate from conversion presets. In particular,
// remuxing never falls back to re-encoding or quietly drops streams.
struct Container {
    QString extension, muxer;
    bool video = false;
};

const QList<Container> &copyContainers()
{
    static const QList<Container> containers{
        {QStringLiteral("mp4"), QStringLiteral("mp4"), true},
        {QStringLiteral("mkv"), QStringLiteral("matroska"), true},
        {QStringLiteral("webm"), QStringLiteral("webm"), true},
        {QStringLiteral("mov"), QStringLiteral("mov"), true},
        {QStringLiteral("m4v"), QStringLiteral("mp4"), true},
        {QStringLiteral("avi"), QStringLiteral("avi"), true},
        {QStringLiteral("ts"), QStringLiteral("mpegts"), true},
        {QStringLiteral("mts"), QStringLiteral("mpegts"), true},
        {QStringLiteral("m2ts"), QStringLiteral("mpegts"), true},
        {QStringLiteral("mp3"), QStringLiteral("mp3"), false},
        {QStringLiteral("m4a"), QStringLiteral("ipod"), false},
        {QStringLiteral("ogg"), QStringLiteral("ogg"), false},
        {QStringLiteral("wav"), QStringLiteral("wav"), false},
        {QStringLiteral("flac"), QStringLiteral("flac"), false},
        {QStringLiteral("aac"), QStringLiteral("adts"), false},
    };
    return containers;
}

Container containerFor(const QString &extension, SourceKind kind)
{
    for (const auto &container : copyContainers())
        if (container.extension == extension && container.video == (kind == SourceKind::Video))
            return container;
    return {};
}

const Definition *trimDefinition(const QString &extension, SourceKind kind)
{
    const Definition *preferred = nullptr, *fallback = nullptr;
    const bool video = kind == SourceKind::Video;
    for (const auto &def : definitions()) {
        if (def.video != video || def.gif)
            continue;
        if (def.extension == extension || (extension == QStringLiteral("m4v") && def.extension == QStringLiteral("mp4")))
            preferred = &def;
        if (def.extension == (video ? QStringLiteral("mp4") : QStringLiteral("wav")))
            fallback = &def;
    }
    if (preferred && makeFormat(*preferred, false).available)
        return preferred;
    return fallback;
}

Format toolFormat(const QString &id, const QString &label, const Container &container)
{
    Format format;
    format.id = id;
    format.label = label;
    format.extension = container.extension;
    format.backend = QStringLiteral("media");
    if (tools().ffmpeg.isEmpty())
        format.unavailableReason = QStringLiteral("FFmpeg is not installed.");
    else if (tools().ffprobe.isEmpty())
        format.unavailableReason = QStringLiteral("ffprobe is required to validate this media operation.");
    else if (container.extension.isEmpty())
        format.unavailableReason = QStringLiteral("This source container is not supported by this media tool.");
    else if (!tools().muxers.contains(container.muxer))
        format.unavailableReason = QStringLiteral("The installed FFmpeg does not support the %1 output container.").arg(container.muxer);
    format.available = format.unavailableReason.isEmpty();
    return format;
}

QList<Format> toolFormats(const QString &source, SourceKind kind, const QString &targetId)
{
    QList<Format> result;
    const auto extension = QFileInfo(source).suffix().toLower();
    const bool video = kind == SourceKind::Video;
    const auto sourceContainer = containerFor(extension, kind);
    // Probing real duration is necessary for the trim UI. Other exact-target
    // actions need only the muxer catalogue; probe the stream inventory at plan time.
    if (targetId.isEmpty() || targetId == QStringLiteral("media:trim")) {
        if (const auto def = trimDefinition(extension, kind)) {
            const Container output{def->extension, def->muxer, video};
            auto format = toolFormat(QStringLiteral("media:trim"),
                (video ? QStringLiteral("Trim video (%1)") : QStringLiteral("Trim audio (%1)"))
                    .arg(output.extension.toUpper()), output);
            format.singleInput = true;
            format.trimControl = true;
            format.streamCopyControl = !sourceContainer.extension.isEmpty() && sourceContainer.muxer == output.muxer
                && tools().muxers.contains(sourceContainer.muxer);
            if (format.available) {
                const auto encoding = makeFormat(*def, false);
                if (!encoding.available) {
                    format.available = false;
                    format.unavailableReason = encoding.unavailableReason;
                } else {
                    const auto probe = probeSource(source);
                    format.durationMs = probe.durationMs;
                    if (!probe.valid || probe.durationMs <= 0 || (video ? probe.video == 0 : probe.audio == 0)) {
                        format.available = false;
                        format.unavailableReason = QStringLiteral("Cannot determine a valid media duration for trimming.");
                    }
                }
            }
            result.append(format);
        }
    }
    if (video && (targetId.isEmpty() || targetId == QStringLiteral("media:remove-audio"))) {
        auto format = toolFormat(QStringLiteral("media:remove-audio"),
            sourceContainer.extension.isEmpty() ? QStringLiteral("Remove audio") :
                QStringLiteral("Remove audio (%1)").arg(sourceContainer.extension.toUpper()), sourceContainer);
        format.singleInput = true;
        result.append(format);
    }
    static const QStringList videoTargets{QStringLiteral("mp4"), QStringLiteral("mkv"),
        QStringLiteral("webm"), QStringLiteral("mov")};
    static const QStringList audioTargets{QStringLiteral("m4a"), QStringLiteral("ogg"),
        QStringLiteral("wav"), QStringLiteral("flac")};
    const auto &targets = video ? videoTargets : audioTargets;
    for (const auto &target : targets) {
        const auto id = QStringLiteral("media:remux-") + target;
        if (!targetId.isEmpty() && targetId != id)
            continue;
        result.append(toolFormat(id, QStringLiteral("Remux to %1 (no re-encode)").arg(target.toUpper()),
                                 containerFor(target, kind)));
    }
    return result;
}

QString seconds(qint64 milliseconds)
{
    // Locale independent and exact to milliseconds.
    return QStringLiteral("%1.%2").arg(milliseconds / 1000).arg(milliseconds % 1000, 3, 10, QLatin1Char('0'));
}

Plan toolPlan(const QString &source, const Format &requested, const Options &options, const QString &workDir)
{
    const auto sourceInfo = QFileInfo(source);
    const auto kind = sourceKind(source);
    if (!sourceInfo.isAbsolute() || !sourceInfo.isFile() || !sourceInfo.isReadable() || kind == SourceKind::Other)
        return failed(QStringLiteral("Select a readable local audio or video file."));
    const auto work = QFileInfo(workDir);
    if (!work.isAbsolute() || !work.isDir() || !work.isWritable())
        return failed(QStringLiteral("The private conversion directory is not available."));
    const auto formats = toolFormats(source, kind, requested.id);
    if (formats.size() != 1)
        return failed(QStringLiteral("This media tool is not available for the source file."));
    const auto format = formats.first();
    if (!format.available)
        return failed(format.unavailableReason);
    if (options.targetBytes != 0 || options.allowDownscale || options.width != 0 || options.height != 0
        || options.bitrateKbps != 0 || !options.codec.isEmpty() || options.hardwareAcceleration
        || options.speedPreset != QStringLiteral("balanced"))
        return failed(QStringLiteral("Size targets, custom encoders, resizing and bitrate controls are not supported by this media tool."));
    const bool trim = format.trimControl;
    const bool removeAudio = format.id == QStringLiteral("media:remove-audio");
    if (!trim && (options.trimStartMs != 0 || options.trimEndMs != -1 || options.streamCopy))
        return failed(QStringLiteral("Trim options may only be used with the Trim tool."));
    if (trim && options.streamCopy && !format.streamCopyControl)
        return failed(QStringLiteral("Fast stream-copy trimming is not supported for this source and output container."));

    const auto probe = probeSource(source);
    if (!probe.valid || (kind == SourceKind::Video ? probe.video == 0 : probe.audio == 0))
        return failed(QStringLiteral("Cannot read the source media stream information with ffprobe."));
    if (removeAudio && probe.audio == 0)
        return failed(QStringLiteral("The video contains no audio to remove."));
    const auto container = containerFor(format.extension, kind);
    if (container.muxer.isEmpty())
        return failed(QStringLiteral("Unknown media tool output container."));
    qint64 trimDuration = 0;
    if (trim) {
        const qint64 end = options.trimEndMs == -1 ? probe.durationMs : options.trimEndMs;
        if (probe.durationMs <= 0 || options.trimStartMs < 0 || options.trimStartMs >= probe.durationMs
            || end <= options.trimStartMs || end > probe.durationMs)
            return failed(QStringLiteral("Invalid trim range. Choose a start and end within the source duration."));
        trimDuration = end - options.trimStartMs;
    }
    Plan plan;
    plan.durationMs = trim ? trimDuration : probe.durationMs;
    const QString prefix = trim ? QStringLiteral("trimmed.") :
        (removeAudio ? QStringLiteral("without-audio.") : QStringLiteral("remuxed."));
    plan.output = QDir(workDir).absoluteFilePath(prefix + format.extension);
    if (QFileInfo::exists(plan.output) || QFileInfo(plan.output).isSymLink())
        return failed(QStringLiteral("The private conversion output already exists."));

    auto args = commonStart() + QStringList{QStringLiteral("-xerror")};
    if (trim)
        args += {QStringLiteral("-ss"), seconds(options.trimStartMs)};
    args += localInput(sourceInfo.absoluteFilePath());
    if (trim)
        args += {QStringLiteral("-t"), seconds(trimDuration)};
    const bool copy = !trim || options.streamCopy;
    QStringList expectedStreams;
    if (copy) {
        args += {QStringLiteral("-map"), QStringLiteral("0")};
        if (removeAudio)
            args += {QStringLiteral("-map"), QStringLiteral("-0:a")};
        args += {QStringLiteral("-c"), QStringLiteral("copy")};
        for (qsizetype i = 0; i < probe.streamSignatures.size(); ++i)
            if (!removeAudio || probe.streamTypes[i] != QStringLiteral("audio"))
                expectedStreams.append(probe.streamSignatures[i]);
        expectedStreams.sort();
        if (trim) {
            args += {QStringLiteral("-avoid_negative_ts"), QStringLiteral("make_zero")};
            plan.warnings.append(QStringLiteral("Fast stream-copy trim preserves encoded streams, but the start depends on keyframes and is not guaranteed exact. Use accurate trim for precise cuts."));
        } else {
            plan.warnings.append(QStringLiteral("Streams are copied without re-encoding. If the destination container cannot store every selected stream, the operation fails instead of dropping streams."));
        }
    } else {
        const auto def = trimDefinition(QFileInfo(source).suffix().toLower(), kind);
        if (!def || !makeFormat(*def, false).available)
            return failed(QStringLiteral("No compatible encoder is available for accurate trimming."));
        Options encode;
        encode.quality = 90;
        const auto codec = tools().first(def->codecs);
        if (def->video) {
            args += {QStringLiteral("-map"), QStringLiteral("0:V:0"), QStringLiteral("-map"), QStringLiteral("0:a:0?")};
            if ((probe.width % 2) != 0 || (probe.height % 2) != 0)
                args += {QStringLiteral("-vf"), scaleFilter(encode, true)};
            args += videoEncoding(codec, encode);
            if (probe.audio > 0)
                args += audioEncoding(tools().first(def->companionAudio), encode, probe.channels);
        } else {
            args += {QStringLiteral("-map"), QStringLiteral("0:a:0")};
            args += audioEncoding(codec, encode, probe.channels);
        }
        if (probe.video > 1 || probe.audio > 1 || probe.subtitles > 0 || probe.others > 0)
            plan.warnings.append(QStringLiteral("Accurate trim re-encodes the first main video and audio streams. Additional streams, subtitles and cover art are omitted."));
        else
            plan.warnings.append(QStringLiteral("Accurate trimming re-encodes the media; the cut is limited by the source frame/sample timing."));
    }
    if (trim) {
        args += {QStringLiteral("-map_metadata"), QStringLiteral("0"), QStringLiteral("-map_chapters"), QStringLiteral("-1")};
        plan.warnings.append(QStringLiteral("Original chapter timestamps are not retained in a trimmed clip."));
    } else {
        args += metadataArgs(true);
    }
    if (container.muxer == QStringLiteral("mp4") || container.muxer == QStringLiteral("mov") || container.muxer == QStringLiteral("ipod"))
        args += {QStringLiteral("-movflags"), QStringLiteral("+faststart")};
    args += {QStringLiteral("-f"), container.muxer, plan.output};
    plan.commands = {{tools().ffmpeg, args, workDir}};
    plan.verifyOutput = [expectedStreams, copy, trim, trimDuration, probe, kind](const QString &output) {
        const auto actual = probeSource(output);
        if (!actual.valid || (kind == SourceKind::Video ? actual.video == 0 : actual.audio == 0))
            return QStringLiteral("The output could not be verified as valid media.");
        if (copy) {
            auto actualStreams = actual.streamSignatures;
            actualStreams.sort();
            if (expectedStreams != actualStreams)
                return QStringLiteral("The output stream inventory does not match the requested lossless operation. No file was published.");
        } else if (kind == SourceKind::Video && probe.audio > 0 && actual.audio == 0) {
            return QStringLiteral("The trimmed output is missing the expected audio stream.");
        }
        if (trim) {
            // Container durations may include frame rounding, audio packet
            // padding, and timestamp shifts. Fast copy can begin at a previous
            // keyframe; reject large duration deviations rather than publishing
            // a clip with a wildly different length.
            const qint64 frameTolerance = kind == SourceKind::Video ? qCeil(2000.0 / probe.fps) : 0;
            const qint64 tolerance = copy ? qMax(frameTolerance, qBound(qint64(150), trimDuration / 3, qint64(1000)))
                                          : qMax(qint64(125), frameTolerance);
            if (actual.durationMs <= 0 || qAbs(actual.durationMs - trimDuration) > tolerance)
                return copy ? QStringLiteral("The stream-copy trim differs too much from the requested duration. Use accurate trimming instead.")
                    : QStringLiteral("The trimmed media duration does not match the requested range.");
        }
        return QString();
    };
    return plan;
}

} // namespace

QList<Format> mediaFormats(const QString &source, const QString &targetId)
{
    const auto kind = sourceKind(source);
    if (kind == SourceKind::Other)
        return {};
    QList<Format> result;
    for (const auto &def : definitions()) {
        if (def.video && kind != SourceKind::Video)
            continue;
        if (!targetId.isEmpty() && def.id != targetId)
            continue;
        // Exact-target actions do not need a hardware discovery until the user
        // explicitly enables acceleration. General format selection still shows
        // only hardware that successfully completed a real encoder probe.
        result.append(makeFormat(def, targetId.isEmpty()));
    }
    result += toolFormats(source, kind, targetId);
    return result;
}

Plan mediaPlan(const QString &source, const Format &format, const Options &options,
               const QString &workDir)
{
    if (format.id == QStringLiteral("media:trim") || format.id == QStringLiteral("media:remove-audio")
        || format.id.startsWith(QStringLiteral("media:remux-")))
        return toolPlan(source, format, options, workDir);
    const Definition *definition = nullptr;
    for (const auto &def : definitions()) {
        if (def.id == format.id) {
            definition = &def;
            break;
        }
    }
    if (!definition)
        return failed(QStringLiteral("Unknown media output format."));
    const auto &def = *definition;
    const auto capability = makeFormat(def, false);
    if (!capability.available)
        return failed(capability.unavailableReason);
    const auto sourceInfo = QFileInfo(source);
    if (!sourceInfo.isAbsolute() || !sourceInfo.isFile() || !sourceInfo.isReadable()
        || sourceKind(source) == SourceKind::Other)
        return failed(QStringLiteral("Select a readable local audio or video file."));
    const auto work = QFileInfo(workDir);
    if (!work.isAbsolute() || !work.isDir() || !work.isWritable())
        return failed(QStringLiteral("The private conversion directory is not available."));
    if (def.video && sourceKind(source) != SourceKind::Video)
        return failed(QStringLiteral("A video input is required for this format."));
    if (options.quality < 0 || options.quality > 100)
        return failed(QStringLiteral("Quality must be between 0 and 100."));
    if (def.resize && (options.width < 0 || options.height < 0 ||
                       options.width > 16384 || options.height > 16384 ||
                       (!def.gif && (options.width == 1 || options.height == 1))))
        return failed(QStringLiteral("Video dimensions must be 0 (unchanged) or a valid value up to 16384 pixels."));
    if (def.bitrate && (options.bitrateKbps < 0 || options.bitrateKbps > 1000000))
        return failed(QStringLiteral("Invalid target bitrate."));
    if (options.targetBytes < 0 || options.targetBytes > MaxTargetBytes)
        return failed(QStringLiteral("Invalid target file size."));
    if (options.targetBytes > 0 && !def.bitrate)
        return failed(QStringLiteral("A predictable size target is not supported for this format."));
    if (options.targetBytes > 0 && tools().ffprobe.isEmpty())
        return failed(QStringLiteral("Install ffprobe to determine the media duration for a size target."));
    if (options.speedPreset != QStringLiteral("fast") && options.speedPreset != QStringLiteral("balanced")
        && options.speedPreset != QStringLiteral("quality"))
        return failed(QStringLiteral("Unknown encoding speed preset."));

    const QString codec = options.codec.isEmpty() ? capability.codecs.first() : options.codec;
    if (!capability.codecs.contains(codec))
        return failed(QStringLiteral("The selected codec is not available for this format."));
    if (!def.video && def.bitrate && !audioBitrateValid(codec, options.bitrateKbps))
        return failed(QStringLiteral("The requested bitrate is outside the supported range for %1.")
                      .arg(codec));

    const auto inputPath = sourceInfo.absoluteFilePath();
    const auto probe = probeSource(inputPath);
    if (probe.valid && ((def.video && probe.video == 0) || (!def.video && probe.audio == 0)))
        return failed(def.video ? QStringLiteral("The input contains no video stream.")
                                : QStringLiteral("The input contains no audio stream."));

    HardwareEncoder acceleration;
    TargetRates rates;
    if (options.targetBytes > 0) {
        if (!probe.valid || probe.durationMs <= 0)
            return failed(QStringLiteral("Cannot determine the media duration with ffprobe. "
                                         "A duration is required for a size target."));
        rates = targetRates(def, codec, options, probe,
                            initialBudget(options.targetBytes, probe.durationMs, def.video));
        if (rates.total() <= 0)
            return failed(QStringLiteral("The target file size is too small for the media duration "
                                         "and minimum supported bitrates. Choose a larger size."));
    } else if (options.hardwareAcceleration && def.video && isH264(codec)) {
        acceleration = hardware();
    }
    return buildAttempt(inputPath, def, codec, options, probe, workDir, acceleration, rates, 0);
}
} // namespace kconvert
