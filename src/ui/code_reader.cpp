#include "code_reader.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QTextStream>
#include <QTimer>
#include <QVariantMap>
#include <QVBoxLayout>

#if defined(KCONVERT_HAS_ZXING) && KCONVERT_HAS_ZXING
#include <ZXing/ReadBarcode.h>
#if __has_include(<ZXing/ReaderOptions.h>)
#include <ZXing/ReaderOptions.h>
using CodeReaderOptions = ZXing::ReaderOptions;
#else
// The same API was named DecodeHints in ZXing 2.0 and 2.1.
#include <ZXing/DecodeHints.h>
using CodeReaderOptions = ZXing::DecodeHints;
#endif
#include <exception>
#include <string>
#endif

namespace kconvert {
namespace {

constexpr int maxImages = 32;
constexpr int maxSymbolsPerImage = 32;
constexpr int maxUniqueCodes = 64;
constexpr qint64 maxFileBytes = 128LL * 1024 * 1024;
constexpr qint64 maxPixels = 32LL * 1024 * 1024;
constexpr int maxEdge = 16384;
constexpr int maxTextBytes = 65536;

bool headless()
{
    return QApplication::platformName() == QStringLiteral("offscreen") ||
           QApplication::platformName() == QStringLiteral("minimal");
}

// Only generic status is sent to notifications. Never expose decoded content
// (which may contain private credentials) to a notification service or log.
bool notify(const QString &title, const QString &body, bool error = false)
{
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return false;
    auto message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
    QVariantMap hints;
    hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("org.kconvert.KConvert"));
    hints.insert(QStringLiteral("transient"), true);
    message << QStringLiteral("KConvert") << uint(0) << QStringLiteral("org.kconvert.KConvert")
            << title << body.toHtmlEscaped() << QStringList() << hints << (error ? 8000 : 3500);
    return bus.call(message, QDBus::Block, 1000).type() == QDBusMessage::ReplyMessage;
}

void showError(const QString &message)
{
    if (notify(QStringLiteral("Could not copy code"), message, true))
        return;
    if (headless()) {
        QTextStream(stderr) << message << Qt::endl;
        return;
    }
    QMessageBox box(QMessageBox::Warning, QStringLiteral("KConvert"), message, QMessageBox::Ok);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

#if defined(KCONVERT_HAS_ZXING) && KCONVERT_HAS_ZXING
bool boundedSize(const QSize &size)
{
    return size.isValid() && size.width() <= maxEdge && size.height() <= maxEdge &&
           qint64(size.width()) * size.height() <= maxPixels;
}

QImage readRaster(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable() || info.size() <= 0 || info.size() > maxFileBytes)
        return {};
    QImageReader reader(info.absoluteFilePath());
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    // Raster only: no SVG/XML or external-resource references.
    static const QSet<QByteArray> rasterFormats{
        "png", "jpg", "jpeg", "webp", "bmp", "gif", "tiff", "tif",
        "heif", "heic", "avif", "jxl", "ico", "pbm", "pgm", "ppm", "xbm", "xpm"
    };
    if (!rasterFormats.contains(reader.format().toLower()) || !boundedSize(reader.size()))
        return {};
    auto image = reader.read();
    if (image.isNull() || !boundedSize(image.size()))
        return {};
    if (image.hasAlphaChannel()) {
        // Transparent QR backgrounds should be read as they appear on white.
        QImage opaque(image.size(), QImage::Format_RGB32);
        if (opaque.isNull())
            return {};
        opaque.fill(Qt::white);
        QPainter painter(&opaque);
        painter.drawImage(0, 0, image);
        painter.end();
        image = std::move(opaque);
    }
    return image.convertToFormat(QImage::Format_Grayscale8);
}

// ZXing 2 and 3 supply UTF-8 text. The wide-string overload also keeps the
// optional decoder build compatible with headers using a wide text ABI.
QString plainText(const std::string &text)
{
    return QString::fromUtf8(text.data(), qsizetype(text.size()));
}
[[maybe_unused]] QString plainText(const std::wstring &text)
{
    return QString::fromStdWString(text);
}
#endif

bool selectCode(const QStringList &texts, QString &selected)
{
    if (texts.size() == 1) {
        selected = texts.first();
        return true;
    }
    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Copy QR or barcode text"));
    dialog.resize(510, 340);
    auto *layout = new QVBoxLayout(&dialog);
    auto *heading = new QLabel(QStringLiteral("%1 distinct codes found. Select the code to copy.").arg(texts.size()));
    heading->setTextFormat(Qt::PlainText);
    heading->setWordWrap(true);
    layout->addWidget(heading);
    auto *choice = new QComboBox;
    choice->setObjectName(QStringLiteral("codeChoice"));
    choice->setAccessibleName(QStringLiteral("Decoded code"));
    for (qsizetype i = 0; i < texts.size(); ++i)
        choice->addItem(QStringLiteral("Code %1").arg(i + 1));
    layout->addWidget(choice);

    auto *preview = new QPlainTextEdit;
    preview->setObjectName(QStringLiteral("codePreview"));
    preview->setAccessibleName(QStringLiteral("Code text, read only"));
    preview->setReadOnly(true);
    preview->setPlainText(texts.first());
    layout->addWidget(preview, 1);
    QObject::connect(choice, &QComboBox::currentIndexChanged, &dialog, [choice, preview, &texts] {
        preview->setPlainText(texts.at(choice->currentIndex()));
    });
    auto *hint = new QLabel(QStringLiteral("Only text is copied. Links and commands are never opened or run."));
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *copy = buttons->addButton(QStringLiteral("Copy"), QDialogButtonBox::AcceptRole);
    copy->setObjectName(QStringLiteral("copySelectedCode"));
    copy->setDefault(true);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    // Use the original decoded string, never the displayed editor contents:
    // QPlainTextEdit can normalize paragraph separators and line endings.
    selected = texts.at(choice->currentIndex());
    return true;
}

bool copyWithKlipper(const QString &text)
{
    // D-Bus strings cannot contain NUL; use the clipboard owner fallback for
    // such payloads instead of silently truncating them.
    if (text.contains(QChar(0)))
        return false;
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return false;
    auto message = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.klipper"), QStringLiteral("/klipper"),
        QStringLiteral("org.kde.klipper.klipper"), QStringLiteral("setClipboardContents"));
    message << text;
    return bus.call(message, QDBus::Block, 1000).type() == QDBusMessage::ReplyMessage;
}

bool copyAndKeepOwnership(const QString &text, const QString &notice)
{
    // No X11/Wayland clipboard exists in a headless invocation.
    if (headless())
        return false;
    auto *clipboard = QApplication::clipboard();
    if (!clipboard)
        return false;
    clipboard->setText(text, QClipboard::Clipboard);
    QApplication::processEvents();
    if (!clipboard->ownsClipboard())
        return false;

    QEventLoop owner;
    QTimer ownershipCheck;
    ownershipCheck.setInterval(1000);
    auto ownershipChanged = [&] {
        // Keep the process (and its data offer) alive until another application
        // replaces this selection. Do not read the user's clipboard contents.
        if (!clipboard->ownsClipboard())
            owner.quit();
    };
    QObject::connect(clipboard, &QClipboard::changed, &owner, [&](QClipboard::Mode mode) {
        if (mode == QClipboard::Clipboard)
            ownershipChanged();
    });
    QObject::connect(&ownershipCheck, &QTimer::timeout, &owner, ownershipChanged);
    notify(QStringLiteral("Code copied"), notice);
    ownershipCheck.start();
    if (clipboard->ownsClipboard())
        owner.exec();
    return true;
}

} // namespace

CodeReadResult readImageCodes(const QStringList &sources)
{
    CodeReadResult result;
#if !defined(KCONVERT_HAS_ZXING) || !KCONVERT_HAS_ZXING
    Q_UNUSED(sources);
    result.error = QStringLiteral("QR and barcode reading is unavailable in this build. Install a KConvert package with ZXing support.");
#else
    if (sources.isEmpty() || sources.size() > maxImages) {
        result.error = QStringLiteral("Select between 1 and %1 local raster images.").arg(maxImages);
        return result;
    }
    // Preserve a bounded process-wide Qt image decoder limit for this action.
    const int oldLimit = QImageReader::allocationLimit();
    if (oldLimit == 0 || oldLimit > 192)
        QImageReader::setAllocationLimit(192);
    struct ResetAllocationLimit {
        int value;
        ~ResetAllocationLimit() { QImageReader::setAllocationLimit(value); }
    } reset{oldLimit};
    CodeReaderOptions options;
    options.setTextMode(ZXing::TextMode::Plain);
    options.setMaxNumberOfSymbols(maxSymbolsPerImage);
    QSet<QString> seen;
    for (const auto &path : sources) {
        auto image = readRaster(path);
        if (image.isNull()) {
            ++result.unreadableImages;
            continue;
        }
        try {
            const ZXing::ImageView view(image.constBits(), image.width(), image.height(),
                                       ZXing::ImageFormat::Lum, int(image.bytesPerLine()));
            const auto barcodes = ZXing::ReadBarcodes(view, options);
            if (barcodes.size() >= maxSymbolsPerImage) {
                result.texts.clear();
                result.error = QStringLiteral("Too many codes in one image. Crop it and try again.");
                return result;
            }
            for (const auto &barcode : barcodes) {
                if (!barcode.isValid())
                    continue;
                const auto raw = barcode.text();
                if (raw.size() > maxTextBytes) {
                    result.texts.clear();
                    result.error = QStringLiteral("A code contains more text than can be safely copied.");
                    return result;
                }
                const QString text = plainText(raw);
                if (text.isEmpty() || seen.contains(text))
                    continue;
                if (seen.size() >= maxUniqueCodes) {
                    result.texts.clear();
                    result.error = QStringLiteral("Too many distinct codes. Select fewer images and try again.");
                    return result;
                }
                seen.insert(text);
                result.texts.append(text);
            }
        } catch (const std::exception &) {
            ++result.unreadableImages;
        }
    }
    if (result.texts.isEmpty()) {
        result.error = result.unreadableImages == sources.size()
            ? QStringLiteral("The selected images could not be read. Use supported raster images up to 32 megapixels and 128 MiB.")
            : QStringLiteral("No readable QR code or barcode text was found.");
    }
#endif
    return result;
}

int runCopyCode(const QStringList &sources)
{
    const auto decoded = readImageCodes(sources);
    if (!decoded.error.isEmpty()) {
        showError(decoded.error);
        return 1;
    }
    QString selected;
    if (!selectCode(decoded.texts, selected))
        return 0;
    QString notice = QStringLiteral("Code text copied to the clipboard.");
    if (decoded.unreadableImages > 0)
        notice += QStringLiteral(" %1 image(s) could not be read.").arg(decoded.unreadableImages);
    if (copyWithKlipper(selected)) {
        notify(QStringLiteral("Code copied"), notice);
        return 0;
    }
    if (copyAndKeepOwnership(selected, notice))
        return 0;
    showError(QStringLiteral("The desktop clipboard was unavailable. Check that Klipper is running, then try again."));
    return 1;
}

} // namespace kconvert
