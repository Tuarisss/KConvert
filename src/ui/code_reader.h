#pragma once

#include <QString>
#include <QStringList>

namespace kconvert {

// Decodes textual QR/barcode payloads locally. Text is preserved as returned
// by the decoder; no trimming, execution, URL interpretation or networking.
struct CodeReadResult {
    QStringList texts;
    QString error;
    int unreadableImages = 0;
};

CodeReadResult readImageCodes(const QStringList &sources);

// QApplication must exist. One result copies immediately; multiple distinct
// results allow the user to select one. The clipboard is left alone on errors
// or cancellation.
int runCopyCode(const QStringList &sources);

} // namespace kconvert
