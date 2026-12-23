#pragma once

#include <QString>

namespace kconvert {

struct QrGenerateResult {
    QString output;
    QString error;
};

// Local, literal UTF-8 conversion. This helper never reads or changes a
// clipboard; the explicit action below supplies the text.
QrGenerateResult generateQrFromText(const QString &text, const QString &destinationDirectory);

// QApplication must already exist. Read current clipboard text only in this
// explicitly requested action. Return 0 on success or cancellation.
int runGenerateQr(const QString &destinationDirectory = {});

} // namespace kconvert
