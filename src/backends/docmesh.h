#pragma once

#include "core/backend.h"

namespace kconvert {

QList<Format> docmeshFormats(const QString &source, const QString &targetId = {});
Plan docmeshPlan(const QString &source, const Format &format,
                 const Options &options, const QString &workDir);

} // namespace kconvert
