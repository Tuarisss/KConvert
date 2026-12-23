#pragma once

#include <QString>
#include <QStringList>

namespace kconvert {

// Run a native modal conversion window. QApplication must already exist.
int runDialog(const QStringList &sources, const QString &presetId = {}, bool targetSizeOnly = false);

} // namespace kconvert
