#include "presets.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>

namespace kconvert {
namespace {

const QString prefix = QStringLiteral("org.kconvert.KConvert-preset-");
const QString suffix = QStringLiteral(".desktop");
const QString marker = QStringLiteral("X-KConvert-ManagedPreset=");
const QSet<QString> imageFormats{
    QStringLiteral("image:jpeg"), QStringLiteral("image:png"), QStringLiteral("image:webp"),
    QStringLiteral("image:avif"), QStringLiteral("image:heic"), QStringLiteral("image:tiff"),
    QStringLiteral("image:bmp"), QStringLiteral("image:gif"), QStringLiteral("image:jxl"),
    QStringLiteral("image:ico"), QStringLiteral("image:pdf")
};
const QSet<QString> videoFormats{
    QStringLiteral("media:mp4"), QStringLiteral("media:mkv"), QStringLiteral("media:mov"),
    QStringLiteral("media:webm"), QStringLiteral("media:gif")
};
const QSet<QString> audioFormats{
    QStringLiteral("media:mp3"), QStringLiteral("media:flac"), QStringLiteral("media:wav"),
    QStringLiteral("media:ogg"), QStringLiteral("media:aac"), QStringLiteral("media:m4a")
};

bool validKey(const QString &key)
{
    static const QRegularExpression uuid(QStringLiteral("\\A[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\z"));
    return uuid.match(key).hasMatch() && !QUuid(key).isNull();
}

QString safeLabel(const QString &name)
{
    if (name.size() > 100)
        return {};
    QString result;
    result.reserve(name.size());
    for (const auto ch : name) {
        const auto category = ch.category();
        if (category == QChar::Other_Control || category == QChar::Other_Format ||
            category == QChar::Separator_Line || category == QChar::Separator_Paragraph)
            result += QLatin1Char(' ');
        else
            result += ch;
    }
    return result.simplified();
}

// Desktop Entry string values have their own escape pass, before Exec argv
// parsing. Keep the label entirely separate from the executable argument.
QString desktopValue(QString value)
{
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    return value;
}

QString desktopExec(QString path)
{
    // Current KDE KIO does not launch a literal-percent executable path
    // even when the Desktop Entry %% escape is used. Refuse it instead of
    // publishing a menu that appears valid but cannot run.
    if (!QFileInfo(path).isAbsolute() || path.isEmpty() || path.contains(QLatin1Char('%')))
        return {};
    QString quoted = QStringLiteral("\"");
    for (const auto c : path) {
        if (c.category() == QChar::Other_Control || c.category() == QChar::Separator_Line ||
            c.category() == QChar::Separator_Paragraph)
            return {};
        if (c == QLatin1Char('\\') || c == QLatin1Char('"') ||
            c == QLatin1Char('$') || c == QLatin1Char('`'))
            quoted += QLatin1Char('\\');
        quoted += c;
    }
    quoted += QLatin1Char('"');
    return desktopValue(quoted);
}

QString mimeFamily(const QString &format)
{
    if (imageFormats.contains(format))
        return QStringLiteral("image/*;");
    if (videoFormats.contains(format))
        return QStringLiteral("video/*;image/gif;");
    if (audioFormats.contains(format))
        return QStringLiteral("audio/*;video/*;image/gif;");
    return {};
}

bool boolValue(const QSettings &settings, const QString &key, bool fallback, bool &out)
{
    const QString value = settings.value(key, fallback).toString();
    if (value == QStringLiteral("true") || value == QStringLiteral("1")) {
        out = true;
        return true;
    }
    if (value == QStringLiteral("false") || value == QStringLiteral("0")) {
        out = false;
        return true;
    }
    return false;
}

bool boundedNumber(const QSettings &settings, const QString &key, qint64 fallback, qint64 minimum,
                   qint64 maximum, qint64 &out)
{
    bool parsed = false;
    const auto value = settings.value(key, fallback).toLongLong(&parsed);
    if (!parsed || value < minimum || value > maximum)
        return false;
    out = value;
    return true;
}

QString serviceDirectory()
{
    const auto base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return base.isEmpty() ? QString() : QDir(base).filePath(QStringLiteral("kio/servicemenus"));
}

QString fileNameFor(const QString &key)
{
    return prefix + key + suffix;
}

QString keyFromFile(const QString &name)
{
    if (!name.startsWith(prefix) || !name.endsWith(suffix))
        return {};
    const auto key = name.mid(prefix.size(), name.size() - prefix.size() - suffix.size());
    return validKey(key) ? key : QString();
}

bool managedFile(const QString &path, const QString &key)
{
    const QFileInfo info(path);
    if (info.isSymLink() || !info.isFile() || info.size() > 16384)
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray wanted = (marker + key).toUtf8();
    bool entry = false;
    while (!file.atEnd()) {
        const auto line = file.readLine().trimmed();
        if (line == "[Desktop Entry]") {
            entry = true;
            continue;
        }
        if (line.startsWith('['))
            entry = false;
        if (entry && line == wanted)
            return true;
    }
    return false;
}

bool writeMenu(const QDir &directory, const PinnedPreset &preset, const QString &app, QString &error)
{
    const auto path = directory.filePath(fileNameFor(preset.key));
    const QFileInfo old(path);
    if ((old.exists() || old.isSymLink()) && !managedFile(path, preset.key)) {
        error = QStringLiteral("A conflicting service menu was left unchanged.");
        return false;
    }
    // UUID and format family are validated; the stored name only appears in
    // the escaped Name field. Never interpolate shell commands or destinations.
    QString action = QStringLiteral("kconvertPinnedPreset") + preset.key;
    action.remove(QLatin1Char('-'));
    const QString text = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Service\nName=KConvert\nMimeType=%1\n"
        "X-KDE-Submenu=KConvert Presets\nX-KDE-Priority=TopLevel\n"
        "X-KDE-Protocols=file,desktop\nActions=%6;\n%2%3\n\n"
        "[Desktop Action %6]\nName=%4\n"
        "Icon=org.kconvert.KConvert\nExec=%5 --quick-preset %3 -- ")
        .arg(mimeFamily(preset.formatId), marker, preset.key,
             desktopValue(safeLabel(preset.name)), app, action);
    // Append the sole intentional desktop field code after substitution.
    const QString desktop = text + QStringLiteral("%U\n");
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    const auto bytes = desktop.toUtf8();
    if (!file.open(QIODevice::WriteOnly) ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner) ||
        file.write(bytes) != bytes.size() || !file.commit()) {
        error = QStringLiteral("Could not save your context menu preset.");
        return false;
    }
    return true;
}

bool removeStale(const QDir &directory, const QSet<QString> &keep, QString &error)
{
    bool ok = true;
    const auto files = directory.entryList({prefix + QStringLiteral("*") + suffix},
                                          QDir::Files | QDir::System | QDir::NoDotAndDotDot);
    for (const auto &name : files) {
        const QString key = keyFromFile(name);
        const auto path = directory.filePath(name);
        if (!key.isEmpty() && !keep.contains(key) && managedFile(path, key) && !QFile::remove(path)) {
            error = QStringLiteral("Could not remove a managed context menu preset.");
            ok = false;
        }
    }
    return ok;
}

} // namespace

bool canPinPresetFormat(const QString &formatId)
{
    return !mimeFamily(formatId).isEmpty();
}

bool loadPinnedPreset(const QString &key, PinnedPreset &preset, QString &error)
{
    error.clear();
    preset = {};
    if (!validKey(key)) {
        error = QStringLiteral("Invalid pinned preset identifier.");
        return false;
    }
    QSettings settings;
    settings.beginGroup(QStringLiteral("UserPresets"));
    settings.beginGroup(key);
    bool pinned = false;
    PinnedPreset value;
    value.key = key;
    value.name = settings.value(QStringLiteral("name")).toString();
    value.formatId = settings.value(QStringLiteral("format")).toString();
    if (!boolValue(settings, QStringLiteral("pinned"), false, pinned) || !pinned ||
        safeLabel(value.name).isEmpty() || !canPinPresetFormat(value.formatId)) {
        error = QStringLiteral("This preset is not pinned or cannot be used as a context menu conversion.");
        return false;
    }
    auto &options = value.options;
    qint64 quality, width, height, bitrate, bytes;
    if (!boundedNumber(settings, QStringLiteral("quality"), 85, 1, 100, quality) ||
        !boundedNumber(settings, QStringLiteral("width"), 0, 0, 32768, width) ||
        !boundedNumber(settings, QStringLiteral("height"), 0, 0, 32768, height) ||
        !boundedNumber(settings, QStringLiteral("bitrateKbps"), 0, 0, 100000, bitrate) ||
        !boundedNumber(settings, QStringLiteral("targetBytes"), 0, 0, MaxTargetBytes, bytes) ||
        !boolValue(settings, QStringLiteral("keepMetadata"), true, options.keepMetadata) ||
        !boolValue(settings, QStringLiteral("hardwareAcceleration"), false, options.hardwareAcceleration) ||
        !boolValue(settings, QStringLiteral("allowDownscale"), false, options.allowDownscale)) {
        error = QStringLiteral("The saved conversion options are invalid.");
        return false;
    }
    options.quality = int(quality);
    options.width = int(width);
    options.height = int(height);
    options.bitrateKbps = int(bitrate);
    options.targetBytes = bytes;
    options.codec = settings.value(QStringLiteral("codec")).toString();
    options.speedPreset = settings.value(QStringLiteral("speedPreset"), QStringLiteral("balanced")).toString();
    static const QRegularExpression codec(QStringLiteral("\\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,80}\\z"));
    if ((!options.codec.isEmpty() && !codec.match(options.codec).hasMatch()) ||
        (options.speedPreset != QStringLiteral("fast") && options.speedPreset != QStringLiteral("balanced") &&
         options.speedPreset != QStringLiteral("quality")) ||
        (options.allowDownscale && options.targetBytes <= 0) ||
        (options.targetBytes > 0 && options.hardwareAcceleration)) {
        error = QStringLiteral("The saved conversion options are incompatible.");
        return false;
    }
    // New tool-specific settings cannot leak into pinned normal conversions.
    qint64 trimStart, trimEnd;
    bool streamCopy = false;
    if (!settings.value(QStringLiteral("pageRange")).toString().isEmpty() ||
        !boundedNumber(settings, QStringLiteral("trimStartMs"), 0, 0, 0, trimStart) ||
        !boundedNumber(settings, QStringLiteral("trimEndMs"), -1, -1, -1, trimEnd) ||
        !boolValue(settings, QStringLiteral("streamCopy"), false, streamCopy) || streamCopy ||
        settings.status() != QSettings::NoError) {
        error = QStringLiteral("This preset contains unsupported tool settings.");
        return false;
    }
    preset = value;
    return true;
}

bool refreshPinnedPresetMenus(QString &error)
{
    error.clear();
    const QString path = serviceDirectory();
    if (path.isEmpty() || !QDir().mkpath(path)) {
        error = QStringLiteral("Could not create the user service menu directory.");
        return false;
    }
    QDir directory(path);
    QLockFile lock(directory.filePath(QStringLiteral(".kconvert-preset-menus.lock")));
    if (!lock.tryLock(1000)) {
        error = QStringLiteral("Another KConvert preset menu operation is running.");
        return false;
    }
    const QString pathToApp = QCoreApplication::applicationFilePath();
    if (pathToApp.contains(QLatin1Char('%'))) {
        error = QStringLiteral("KDE cannot launch pinned presets from an executable path containing %. Install KConvert in a path without %.");
        return false;
    }
    const QString app = desktopExec(pathToApp);
    if (app.isEmpty()) {
        error = QStringLiteral("Could not determine the KConvert executable path.");
        return false;
    }
    QSettings settings;
    settings.beginGroup(QStringLiteral("UserPresets"));
    QSet<QString> keep;
    bool ok = true;
    for (const auto &key : settings.childGroups()) {
        settings.beginGroup(key);
        bool pinned = false;
        const bool valid = boolValue(settings, QStringLiteral("pinned"), false, pinned);
        settings.endGroup();
        if (!valid) {
            error = QStringLiteral("A saved preset has invalid pin settings.");
            ok = false;
            continue;
        }
        if (!pinned)
            continue;
        PinnedPreset preset;
        QString problem;
        if (!loadPinnedPreset(key, preset, problem)) {
            error = problem;
            ok = false;
            continue;
        }
        keep.insert(key);
        if (!writeMenu(directory, preset, app, problem)) {
            error = problem;
            ok = false;
        }
    }
    if (settings.status() != QSettings::NoError) {
        error = QStringLiteral("Could not read the saved presets.");
        return false;
    }
    return removeStale(directory, keep, error) && ok;
}

bool removePinnedPresetMenus(QString &error)
{
    error.clear();
    const QString path = serviceDirectory();
    if (path.isEmpty()) {
        error = QStringLiteral("Could not determine the user service menu directory.");
        return false;
    }
    const QDir directory(path);
    if (!directory.exists())
        return true;
    QLockFile lock(directory.filePath(QStringLiteral(".kconvert-preset-menus.lock")));
    if (!lock.tryLock(1000)) {
        error = QStringLiteral("Another KConvert preset menu operation is running.");
        return false;
    }
    return removeStale(directory, {}, error);
}

} // namespace kconvert
