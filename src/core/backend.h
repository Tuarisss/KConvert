#pragma once
#include <QString>
#include <QStringList>
#include <QList>
#include <functional>
namespace kconvert {
struct Format {
    QString id, label, extension, backend;
    bool available = true;
    QString unavailableReason;
    bool quality = false, resize = false, metadata = false, bitrate = false, codec = false, acceleration = false;
    QStringList codecs;
    bool sizeTarget = false, sizeTargetDownscale = false, speedControl = false;
    bool folderOutput = false;
    // Aggregate formats deliberately produce one file from the ordered selection.
    // A standard format always retains one independent job per source.
    bool aggregateOutput = false;
    bool pageSelection = false;
    bool trimControl = false, streamCopyControl = false, singleInput = false;
    qint64 durationMs = 0;
};
struct Options {
    int quality = 85;
    int width = 0, height = 0;
    bool keepMetadata = true;
    int bitrateKbps = 0;
    QString codec;
    bool hardwareAcceleration = false;
    qint64 targetBytes = 0;
    bool allowDownscale = false;
    QString speedPreset = QStringLiteral("balanced");
    QString pageRange;
    qint64 trimStartMs = 0, trimEndMs = -1;
    bool streamCopy = false;
};
struct Command { QString program; QStringList arguments; QString workingDirectory; };
struct Plan { QList<Command> commands; QString output; QString error; QStringList warnings; qint64 durationMs = 0; std::function<Plan(qint64 actualBytes)> retry; bool directoryOutput = false; int expectedFiles = 0; std::function<QString(const QString &)> verifyOutput; };
inline constexpr qint64 MaxTargetBytes = 1000000000000LL;
QList<Format> formatsFor(const QString &source,const QString &targetId={});
QList<Format> commonFormats(const QStringList &sources,const QString &targetId={});
QString normalizedPresetId(const QString &presetId, const QList<Format> &formats);
Plan makePlan(const QString &source, const Format &format, const Options &options, const QString &workDir);
Plan makeAggregatePlan(const QStringList &sources, const Format &format, const Options &options, const QString &workDir);
}
