#pragma once

#include "core/backend.h"

namespace kconvert {
QList<Format> imageFormats(const QString &source, const QString &targetId = {});
Plan imagePlan(const QString &source, const Format &format,
               const Options &options, const QString &workDir);
}
