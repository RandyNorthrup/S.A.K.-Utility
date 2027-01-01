// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_mcp_idle_reaper.h"

#include "sak/logger.h"

#include <QMetaObject>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <QTimer>

#include <utility>

namespace sak::ai {

AiMcpIdleReaper::AiMcpIdleReaper(std::shared_ptr<AiMcpSessionPool> pool,
                                 std::chrono::milliseconds idle_for,
                                 QObject* parent)
    : QObject(parent), m_pool(std::move(pool)), m_idle_for(idle_for) {}

AiMcpIdleReaper::~AiMcpIdleReaper() = default;

void AiMcpIdleReaper::arm() {
    if (m_reap_in_flight) {
        // The reap under way may have passed the session this arm is for already (a call that
        // opened it after the reap's pass): re-arm once that reap is handled, whatever it found.
        m_arm_after_reap = true;
        return;
    }
    if (m_timer == nullptr) {
        m_timer = new QTimer(this);
        m_timer->setObjectName(QStringLiteral("mcpIdleReapTimer"));
        m_timer->setSingleShot(true);
        // Precise: a coarse timer may fire up to 5% early, before the sessions it is for have
        // been idle the full period, and the reap would then skip them for another period.
        m_timer->setTimerType(Qt::PreciseTimer);
        connect(m_timer, &QTimer::timeout, this, &AiMcpIdleReaper::reapNow);
    }
    m_timer->start(m_idle_for);
}

bool AiMcpIdleReaper::isArmed() const {
    return (m_timer != nullptr && m_timer->isActive()) || m_reap_in_flight;
}

std::function<void()> AiMcpIdleReaper::armer(AiMcpIdleReaper* reaper) {
    const QPointer<AiMcpIdleReaper> target(reaper);
    return [target] {
        if (target.isNull()) {
            return;
        }
        const bool queued =
            QMetaObject::invokeMethod(target.data(), &AiMcpIdleReaper::arm, Qt::QueuedConnection);
        if (!queued) {
            logWarning("AI tools: the MCP idle reap could not be armed");
        }
    };
}

void AiMcpIdleReaper::reapNow() {
    if (!m_pool || m_reap_in_flight) {
        return;  // A reap already in flight re-arms when it finishes.
    }
    if (m_watcher == nullptr) {
        m_watcher = new QFutureWatcher<int>(this);
        connect(m_watcher, &QFutureWatcher<int>::finished, this, [this] {
            m_reap_in_flight = false;
            const int still_open = m_watcher->result();
            const bool armed_during_reap = std::exchange(m_arm_after_reap, false);
            if (still_open > 0 || armed_during_reap) {
                arm();
            }
            Q_EMIT reaped(still_open);
        });
    }
    // The task holds the pool by shared ownership and never touches this reaper.
    m_reap_in_flight = true;
    m_watcher->setFuture(QtConcurrent::run(
        [pool = m_pool, idle_for = m_idle_for] { return pool->reapIdleSessions(idle_for); }));
}

}  // namespace sak::ai
