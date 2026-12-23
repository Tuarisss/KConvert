#pragma once

#include "core/backend.h"

namespace kconvert {
QList<Format> mediaFormats(const QString &source, const QString &targetId = {});
Plan mediaPlan(const QString &source, const Format &format, const Options &options,
               const QString &workDir);
}
