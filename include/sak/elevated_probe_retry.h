// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file elevated_probe_retry.h
/// @brief Whether an elevated raw-probe failure ends the storage scan's elevated probes.
///
/// Lifted out of storage_inventory_worker.cpp's anonymous namespace, unchanged, so the predicate
/// can be tested on its own, without the elevation broker or the elevated helper. The texts it
/// reads come from the helper ("Task canceled", "Raw probe canceled") and from the broker's
/// error codes ("Elevation failed: ..."). The helper's texts became US English in 0.10.0; the
/// British "cancelled" is still accepted, so a text from an older helper or another source keeps
/// stopping the retries.

#pragma once

#include <QString>

namespace sak::detail {

/// True when @p error_text says a retry cannot succeed during this scan: access denied, the
/// elevation or the helper's task canceled, the helper not found, or the elevation itself failed.
[[nodiscard]] inline bool elevatedProbeErrorDisablesRetry(const QString& error_text) {
    return error_text.contains(QStringLiteral("denied"), Qt::CaseInsensitive) ||
           error_text.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive) ||
           error_text.contains(QStringLiteral("canceled"), Qt::CaseInsensitive) ||
           error_text.contains(QStringLiteral("not found"), Qt::CaseInsensitive) ||
           error_text.contains(QStringLiteral("Elevation failed"), Qt::CaseInsensitive);
}

}  // namespace sak::detail
