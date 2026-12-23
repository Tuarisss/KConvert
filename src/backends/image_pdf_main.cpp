// SPDX-License-Identifier: GPL-3.0-or-later
// Private worker: normalized local raster pages are streamed into a single
// atomic PDF, with one decoded image resident in memory at a time.
#include "image_pdf_limits.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSaveFile>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <sys/resource.h>

namespace {
using namespace kconvert::imagepdf;
constexpr int dpi = 300;
constexpr int marginMm = 10;

int fail(const QString &message)
{
    QTextStream(stderr) << message << Qt::endl;
    return 1;
}

bool lowerLimit(int resource, rlim_t wanted)
{
    struct rlimit limits{};
    if (::getrlimit(resource, &limits) != 0)
        return false;
    if (limits.rlim_cur == RLIM_INFINITY || limits.rlim_cur > wanted) {
        limits.rlim_cur = wanted;
        return ::setrlimit(resource, &limits) == 0;
    }
    return true;
}

bool safeDimensions(const QSize &size)
{
    return size.isValid() && size.width() <= maxEdge && size.height() <= maxEdge;
}

QPageLayout pageLayout(const QSize &size)
{
    const auto orientation = size.width() > size.height() ? QPageLayout::Landscape : QPageLayout::Portrait;
    return QPageLayout(QPageSize(QPageSize::A4), orientation,
                       QMarginsF(marginMm, marginMm, marginMm, marginMm), QPageLayout::Millimeter);
}
}

int main(int argc, char **argv)
{
    // The helper has no UI, session-bus or display requirement. Prefer the
    // platform's Qt offscreen plugin even when started from a desktop session.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    if (!lowerLimit(RLIMIT_AS, 2ULL * 1024 * 1024 * 1024)
        || !lowerLimit(RLIMIT_CPU, 1200)
        || !lowerLimit(RLIMIT_FSIZE, static_cast<rlim_t>(maxStagedBytes)))
        return fail("Could not apply PDF assembly resource limits.");
    QGuiApplication app(argc, argv);
    QImageReader::setAllocationLimit(128);
    const QStringList args = app.arguments();
    if (args.size() < 5 || args[1] != "--output" || args[3] != "--" || args.size() - 4 > maxPages)
        return fail(QStringLiteral("Expected --output <private PDF path> -- <1–%1 private PNG pages>.").arg(maxPages));

    const QFileInfo target(args[2]);
    const QFileInfo work(target.absolutePath());
    const QString expectedDir = work.canonicalFilePath();
    if (!target.isAbsolute() || target.suffix().compare("pdf", Qt::CaseInsensitive) != 0
        || target.exists() || target.isSymLink() || !work.isDir() || !work.isWritable() || work.isSymLink()
        || expectedDir.isEmpty() || QDir::current().canonicalPath() != expectedDir)
        return fail("The PDF destination must be a new local file in the private working directory.");

    QStringList pages;
    QList<QSize> dimensions;
    QSet<QString> seen;
    qint64 totalBytes = 0;
    for (qsizetype i = 4; i < args.size(); ++i) {
        const QFileInfo page(args[i]);
        const QString path = page.canonicalFilePath();
        if (!page.isAbsolute() || !page.isFile() || !page.isReadable() || page.isSymLink()
            || path.isEmpty() || page.absoluteDir().canonicalPath() != expectedDir
            || seen.contains(path) || page.suffix().compare("png", Qt::CaseInsensitive) != 0
            || page.size() <= 0 || page.size() > maxPageBytes || page.size() > maxStagedBytes - totalBytes)
            return fail(QStringLiteral("Invalid or oversized private PNG page %1.").arg(i - 3));
        QFile signature(path);
        if (!signature.open(QIODevice::ReadOnly) || signature.read(8) != QByteArray::fromHex("89504e470d0a1a0a"))
            return fail(QStringLiteral("Page %1 is not a PNG image.").arg(i - 3));
        QImageReader reader(path, "png");
        reader.setAutoDetectImageFormat(false);
        reader.setAutoTransform(false);
        const QSize size = reader.size();
        if (!reader.canRead() || !safeDimensions(size))
            return fail(QStringLiteral("Page %1 has invalid or oversized image dimensions.").arg(i - 3));
        seen.insert(path);
        totalBytes += page.size();
        pages << path;
        dimensions << size;
    }

    QSaveFile output(target.absoluteFilePath());
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly))
        return fail("Could not create the temporary PDF.");
    {
        QPdfWriter pdf(&output);
        pdf.setResolution(dpi);
        pdf.setCreator("KConvert");
        if (!pdf.setPageLayout(pageLayout(dimensions.first())))
            return fail("Could not initialize the PDF page layout.");
        QPainter painter;
        if (!painter.begin(&pdf))
            return fail("Could not start writing the PDF.");
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (qsizetype i = 0; i < pages.size(); ++i) {
            QImageReader reader(pages[i], "png");
            reader.setAutoDetectImageFormat(false);
            reader.setAutoTransform(false);
            const QImage image = reader.read();
            if (image.isNull() || image.size() != dimensions[i] || !safeDimensions(image.size()))
                return fail(QStringLiteral("Could not fully decode PNG page %1: %2").arg(i + 1).arg(reader.errorString()));
            if (i > 0) {
                // Qt's next-page layout must be selected before newPage().
                if (!pdf.setPageLayout(pageLayout(image.size())) || !pdf.newPage())
                    return fail(QStringLiteral("Could not create PDF page %1.").arg(i + 1));
            }
            const QRect paintRect = pdf.pageLayout().paintRectPixels(dpi);
            const QSizeF content = QSizeF(image.size()).scaled(QSizeF(paintRect.size()), Qt::KeepAspectRatio);
            // QPdfWriter's painter origin is the top-left printable margin.
            // Keep the entire source visible; center letterboxing on white.
            const QRectF box(QPointF(0, 0), QSizeF(paintRect.size()));
            const QRectF fit((box.width() - content.width()) / 2.0,
                             (box.height() - content.height()) / 2.0,
                             content.width(), content.height());
            painter.fillRect(box, Qt::white);
            painter.drawImage(fit, image);
            if (output.error() != QFileDevice::NoError)
                return fail(QStringLiteral("Writing PDF page %1 failed.").arg(i + 1));
        }
        if (!painter.end())
            return fail("Could not finish the PDF document.");
    }
    if (output.error() != QFileDevice::NoError || output.size() < 100 || !output.commit())
        return fail("Could not save the complete PDF document.");
    return 0;
}
