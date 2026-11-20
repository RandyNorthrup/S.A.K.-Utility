// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_flood_policy.cpp
/// @brief The bridge's flood limits (W-D14): a per-second cap and a cap on repeats of one
///        message, counted and summarised once per window, never logged per message.

#include "sak/web_host_policy.h"

#include <QCryptographicHash>

namespace sak::web_host {

MessageFloodGuard::MessageFloodGuard(FloodLimits limits) : m_limits(limits) {}

FloodVerdict MessageFloodGuard::admit(qint64 now_ms, const QString& text) {
    rollWindow(now_ms);
    if (m_passed >= m_limits.per_second) {
        ++m_over_rate;
        return FloodVerdict::DroppedOverRate;
    }
    // One key per exact message (its type and payload together): an error the page repeats in
    // a loop is the usual flood, and it is caught here first.
    const QByteArray key = QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
    const int seen = m_repeats.value(key);
    if (seen >= m_limits.identical_per_second) {
        ++m_repeated;
        return FloodVerdict::DroppedRepeated;
    }
    m_repeats.insert(key, seen + 1);
    ++m_passed;
    return FloodVerdict::Passed;
}

std::optional<QString> MessageFloodGuard::takeSummary(qint64 now_ms) {
    rollWindow(now_ms);
    std::optional<QString> summary;
    summary.swap(m_summary);  // taken once: the guard holds none afterwards
    return summary;
}

void MessageFloodGuard::rollWindow(qint64 now_ms) {
    if (m_window_start >= 0 && now_ms - m_window_start < kFloodWindowMs) {
        return;
    }
    if (m_over_rate + m_repeated > 0) {
        m_summary = QStringLiteral(
                        "Bridge messages dropped in one second: %1 over the limit of "
                        "%2, %3 repeats of one message past %4.")
                        .arg(m_over_rate)
                        .arg(m_limits.per_second)
                        .arg(m_repeated)
                        .arg(m_limits.identical_per_second);
    }
    m_window_start = now_ms;
    m_passed = 0;
    m_over_rate = 0;
    m_repeated = 0;
    m_repeats.clear();
}

}  // namespace sak::web_host
