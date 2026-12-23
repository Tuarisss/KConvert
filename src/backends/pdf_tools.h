#pragma once
#include "core/backend.h"
namespace kconvert {
QList<Format> pdfToolFormats(const QString &source, const QString &targetId = {});
Plan pdfToolPlan(const QString &source, const Format &format, const Options &options, const QString &workDir);
QList<Format> pdfAggregateFormats(const QStringList &sources, const QString &targetId = {});
Plan pdfAggregatePlan(const QStringList &sources, const Format &format, const Options &options, const QString &workDir);
}
