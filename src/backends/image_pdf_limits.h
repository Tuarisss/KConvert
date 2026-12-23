#pragma once
#include <QtGlobal>

namespace kconvert::imagepdf {
inline constexpr int maxPages = 200;
inline constexpr int maxEdge = 3508;
inline constexpr qint64 maxStagedBytes = 4LL * 1024 * 1024 * 1024;
// A normalized PNG32 page cannot exceed this conservative raw pixel + overhead budget.
inline constexpr qint64 maxPageBytes = 4LL * maxEdge * maxEdge + 1024 * 1024;
}
