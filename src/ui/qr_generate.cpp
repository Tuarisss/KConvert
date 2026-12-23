// SPDX-License-Identifier: GPL-3.0-or-later
#include "qr_generate.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMetaType>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QUuid>
#include <QVariantMap>

#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace kconvert {
namespace {
constexpr qsizetype maxTextBytes = 2000;
constexpr qsizetype maxPngBytes = 2 * 1024 * 1024;
constexpr int maxQrEdge = (177 + 8) * 6; // Version 40, quiet zone, module size 6.
constexpr int minQrEdge = (21 + 8) * 6;
constexpr int timeoutMs = 10000;

bool headless()
{
    const QString platform = QApplication::platformName();
    return platform == "offscreen" || platform == "minimal";
}

QString validDirectory(const QString &directory)
{
    const QFileInfo info(directory);
    if (!info.isAbsolute() || !info.isDir() || !info.isWritable() || info.isSymLink())
        return {};
    return info.canonicalFilePath();
}

QString validateText(const QString &text, QByteArray &payload)
{
    if (text.isEmpty())
        return QStringLiteral("The clipboard does not contain text.");
    if (text.size() > maxTextBytes)
        return QStringLiteral("The clipboard text exceeds the 2,000 UTF-8 byte limit. Copy a shorter text.");
    if (!text.isValidUtf16())
        return QStringLiteral("The clipboard does not contain valid Unicode text.");
    for (const QChar ch : text) {
        const ushort code = ch.unicode();
        // Preserve spaces and all ordinary Unicode, including line endings
        // and tabs. Reject binary control characters and NUL, never truncate.
        if ((code < 32 && code != 9 && code != 10 && code != 13) || (code >= 127 && code <= 159))
            return QStringLiteral("The clipboard contains binary or unsupported control data. Copy plain text instead.");
    }
    payload = text.toUtf8();
    if (payload.size() > maxTextBytes)
        return QStringLiteral("The clipboard text exceeds the 2,000 UTF-8 byte limit. Copy a shorter text.");
    return {};
}

QString readClipboard()
{
    // Klipper can provide current text on Wayland even when a service-menu
    // action's newly started window is not the active clipboard client.
    const auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        const auto message = QDBusMessage::createMethodCall(
            QStringLiteral("org.kde.klipper"), QStringLiteral("/klipper"),
            QStringLiteral("org.kde.klipper.klipper"), QStringLiteral("getClipboardContents"));
        const auto reply = bus.call(message, QDBus::Block, 1000);
        if (reply.type() == QDBusMessage::ReplyMessage && reply.arguments().size() == 1
            && reply.arguments().first().metaType().id() == QMetaType::QString)
            return reply.arguments().first().toString();
    }
    // Do not access any clipboard data on headless Qt platform plugins.
    if (!headless() && QApplication::clipboard())
        return QApplication::clipboard()->text(QClipboard::Clipboard);
    return {};
}

void notify(const QString &title, const QString &body, bool error)
{
    // Only fixed generic messages are supplied here; neither a clipboard
    // preview, payload, encoder diagnostic nor destination path is exposed.
    const auto connection = QDBusConnection::sessionBus();
    if (connection.isConnected()) {
        auto message = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
            QStringLiteral("/org/freedesktop/Notifications"), QStringLiteral("org.freedesktop.Notifications"),
            QStringLiteral("Notify"));
        QVariantMap hints;
        hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("org.kconvert.KConvert"));
        hints.insert(QStringLiteral("urgency"), QVariant::fromValue(static_cast<uchar>(error ? 2 : 1)));
        message << QStringLiteral("KConvert") << uint(0) << QStringLiteral("org.kconvert.KConvert")
                << title << body << QStringList{} << hints << int(error ? 10000 : 5000);
        if (connection.call(message, QDBus::Block, 1000).type() == QDBusMessage::ReplyMessage)
            return;
    }
    if (!headless()) {
        if (error)
            QMessageBox::critical(nullptr, title, body);
        else
            QMessageBox::information(nullptr, title, body);
    } else {
        QTextStream stream(error ? stderr : stdout);
        stream << title << ": " << body << Qt::endl;
    }
}

QString encodePng(const QByteArray &payload, QByteArray &png)
{
    const QString program = QStandardPaths::findExecutable(QStringLiteral("qrencode"));
    if (program.isEmpty())
        return QStringLiteral("QR generation requires the optional qrencode package. Install it and try again.");
    QProcess process;
    process.setStandardErrorFile(QProcess::nullDevice());
    // The user's text is sent only through stdin. In particular it must
    // never appear in argv, the environment, file names or diagnostics.
    process.start(program, {"-8", "-l", "M", "-m", "4", "-s", "6", "-t", "PNG", "-o", "-"}, QIODevice::ReadWrite);
    if (!process.waitForStarted(2000))
        return QStringLiteral("The QR encoder could not be started.");
    const auto stop = [&] {
        process.kill();
        process.waitForFinished(1000);
    };
    if (process.write(payload) != payload.size()) {
        stop();
        return QStringLiteral("Could not send text to the local QR encoder.");
    }
    process.closeWriteChannel();
    QElapsedTimer timer;
    timer.start();
    do {
        png += process.readAllStandardOutput();
        if (png.size() > maxPngBytes) {
            stop();
            png.clear();
            return QStringLiteral("The QR encoder returned an oversized image.");
        }
        if (process.state() == QProcess::NotRunning)
            break;
        if (timer.elapsed() >= timeoutMs) {
            stop();
            png.clear();
            return QStringLiteral("The local QR encoder timed out.");
        }
        process.waitForReadyRead(50);
    } while (true);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return QStringLiteral("The local QR encoder failed to create an image.");

    if (!png.startsWith(QByteArray::fromHex("89504e470d0a1a0a")))
        return QStringLiteral("The QR encoder did not return a valid PNG image.");
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::ReadOnly))
        return QStringLiteral("Could not validate the encoded image.");
    QImageReader reader(&buffer, "png");
    reader.setAutoDetectImageFormat(false);
    const QSize size = reader.size();
    if (!reader.canRead() || !size.isValid() || size.width() != size.height()
        || size.width() < minQrEdge || size.width() > maxQrEdge || size.width() % 6 != 0)
        return QStringLiteral("The QR encoder returned invalid PNG dimensions.");
    const QImage image = reader.read();
    if (image.isNull() || image.size() != size)
        return QStringLiteral("The QR encoder returned an unreadable PNG image.");
    return {};
}

class PrivateStage {
public:
    explicit PrivateStage(const QString &directory)
    {
        destFd_ = ::open(QFile::encodeName(directory).constData(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
        if (destFd_ < 0)
            return;
        for (int attempt = 0; attempt < 8; ++attempt) {
            const QByteArray candidate = ".kconvert-qr-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
            if (::mkdirat(destFd_, candidate.constData(), 0700) == 0) {
                stageName_ = candidate;
                break;
            }
            if (errno != EEXIST)
                return;
        }
        if (stageName_.isEmpty())
            return;
        stageFd_ = ::openat(destFd_, stageName_.constData(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
        if (stageFd_ < 0)
            return;
        struct stat info{};
        if (::fstat(stageFd_, &info) == 0 && info.st_uid == ::geteuid() && (info.st_mode & 0077) == 0)
            ready_ = true;
    }

    PrivateStage(const PrivateStage &) = delete;
    PrivateStage &operator=(const PrivateStage &) = delete;

    ~PrivateStage()
    {
        if (stageFd_ >= 0) {
            ::unlinkat(stageFd_, "qr.png", 0);
            ::close(stageFd_);
        }
        if (destFd_ >= 0) {
            if (!stageName_.isEmpty())
                ::unlinkat(destFd_, stageName_.constData(), AT_REMOVEDIR);
            ::close(destFd_);
        }
    }

    bool ready() const { return ready_; }

    bool write(const QByteArray &png)
    {
        if (!ready_)
            return false;
        const int file = ::openat(stageFd_, "qr.png", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (file < 0)
            return false;
        struct stat info{};
        bool ok = ::fstat(file, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == ::geteuid()
            && (info.st_mode & 0777) == 0600;
        qsizetype written = 0;
        while (ok && written < png.size()) {
            const ssize_t count = ::write(file, png.constData() + written, size_t(png.size() - written));
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0) {
                ok = false;
                break;
            }
            written += count;
        }
        if (ok)
            ok = ::fsync(file) == 0;
        if (::close(file) != 0)
            ok = false;
        return ok;
    }

    enum class PublishResult { Saved, Exists, Failed };
    PublishResult publish(const QByteArray &name)
    {
        // The destination is anchored to the directory we opened: even if
        // another process creates a same-name file/symlink between attempts,
        // the kernel performs no-replace publication atomically.
#if defined(SYS_renameat2)
        if (::syscall(SYS_renameat2, stageFd_, "qr.png", destFd_, name.constData(), RENAME_NOREPLACE) == 0)
            return PublishResult::Saved;
        if (errno == EEXIST)
            return PublishResult::Exists;
        if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
            return PublishResult::Failed;
#endif
        // Same filesystem, private regular file. A hard-link operation is
        // also atomic and refuses an existing target; cleanup removes only
        // our staging link. Never fall back to copy or overwrite.
        if (::linkat(stageFd_, "qr.png", destFd_, name.constData(), 0) == 0)
            return PublishResult::Saved;
        return errno == EEXIST ? PublishResult::Exists : PublishResult::Failed;
    }

private:
    int destFd_ = -1;
    int stageFd_ = -1;
    QByteArray stageName_;
    bool ready_ = false;
};
} // namespace

QrGenerateResult generateQrFromText(const QString &text, const QString &destinationDirectory)
{
    QByteArray payload;
    const QString inputError = validateText(text, payload);
    if (!inputError.isEmpty())
        return {{}, inputError};
    const QString directory = validDirectory(destinationDirectory);
    if (directory.isEmpty())
        return {{}, QStringLiteral("Select a writable local folder to save the QR code.")};
    PrivateStage stage(directory);
    if (!stage.ready())
        return {{}, QStringLiteral("Could not create a private temporary QR image in this folder.")};
    QByteArray png;
    const QString encodingError = encodePng(payload, png);
    if (!encodingError.isEmpty())
        return {{}, encodingError};
    if (!stage.write(png))
        return {{}, QStringLiteral("Could not safely write a private temporary QR image in this folder.")};
    for (int suffix = 1; suffix <= 10000; ++suffix) {
        const QString fileName = suffix == 1 ? QStringLiteral("QR-code.png") : QStringLiteral("QR-code-%1.png").arg(suffix);
        switch (stage.publish(fileName.toLatin1())) {
        case PrivateStage::PublishResult::Saved:
            return {QDir(directory).filePath(fileName), {}};
        case PrivateStage::PublishResult::Exists:
            continue;
        case PrivateStage::PublishResult::Failed:
            return {{}, QStringLiteral("This folder does not support safe no-overwrite publication, or the file could not be saved.")};
        }
    }
    return {{}, QStringLiteral("No unused QR-code filename is available in this folder.")};
}

int runGenerateQr(const QString &destinationDirectory)
{
    QString directory = destinationDirectory;
    if (directory.isEmpty()) {
        if (headless()) {
            notify(QStringLiteral("QR generation failed"), QStringLiteral("Select a local destination folder."), true);
            return 1;
        }
        directory = QFileDialog::getExistingDirectory(nullptr, QStringLiteral("Save QR code in folder"),
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation), QFileDialog::ShowDirsOnly);
        if (directory.isEmpty())
            return 0;
        if (QMessageBox::question(nullptr, QStringLiteral("Generate QR code"),
                QStringLiteral("Encode the current clipboard text into a QR image in the selected folder? The image contains the exact text. Existing files are never replaced."),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return 0;
    }
    if (validDirectory(directory).isEmpty()) {
        notify(QStringLiteral("QR generation failed"), QStringLiteral("Select a writable local folder to save the QR code."), true);
        return 1;
    }
    if (QStandardPaths::findExecutable(QStringLiteral("qrencode")).isEmpty()) {
        notify(QStringLiteral("QR generation failed"), QStringLiteral("Install the optional qrencode package and try again."), true);
        return 1;
    }
    const auto result = generateQrFromText(readClipboard(), directory);
    if (!result.error.isEmpty()) {
        notify(QStringLiteral("QR generation failed"), result.error, true);
        return 1;
    }
    notify(QStringLiteral("QR code generated"), QStringLiteral("QR image saved in the selected folder."), false);
    return 0;
}
} // namespace kconvert
