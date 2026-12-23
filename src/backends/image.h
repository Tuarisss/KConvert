#pragma once

#include "core/backend.h"

namespace kconvert {
QList<Format> imageFormats(const QString &source, const QString &targetId = {});
QList<Format> imageAggregateFormats(const QStringList &sources, const QString &targetId = {});
Plan imageAggregatePlan(const QStringList &sources, const Format &format,
                        const Options &options, const QString &workDir);
Plan imagePlan(const QString &source, const Format &format,
               const Options &options, const QString &workDir);
}
