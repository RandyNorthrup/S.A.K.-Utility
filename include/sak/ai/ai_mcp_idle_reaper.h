// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_mcp_session_pool.h"

#include <QFutureWatcher>
#include <QObject>

#include <chrono>
#include <functional>
#include <memory>

class QTimer;

/// @file ai_mcp_idle_reaper.h
/// @brief The idle reap of an MCP session pool (AiMcpSessionPool::reapIdleSessions), for every
/// owner of a pool: the AI panel's own and the chat's tool services. A pooled MCP server (the
/// full-access win32 MCP child included) otherwise lives until the app exits.
///
///   - arm() (re)starts ONE single-shot, precise timer of the idle period; a provider-gateway call
///     arms it when it returns (armer() for a worker thread).
///   - When it fires, the reap runs off the reaper's thread (closing can take the pool's cleanup
///     deadline), never on top of one still running, and the reaper re-arms while sessions remain
///     open. The reap never waits on, or closes, a session a call is using (the pool's rule).
///   - The reap task holds the pool by shared ownership and never touches the reaper, so a reaper
///     destroyed meanwhile leaves it finishing safely on its own.
/// Thread: the reaper's own (the GUI thread), but for armer().

namespace sak::ai {

class AiMcpIdleReaper final : public QObject {
    Q_OBJECT

public:
    /// @p pool is shared with the calls that use it; @p idle_for is how long a session may sit
    /// unused before it is closed (kAiMcpSessionIdleReap in the product).
    explicit AiMcpIdleReaper(std::shared_ptr<AiMcpSessionPool> pool,
                             std::chrono::milliseconds idle_for = kAiMcpSessionIdleReap,
                             QObject* parent = nullptr);
    ~AiMcpIdleReaper() override;
    AiMcpIdleReaper(const AiMcpIdleReaper&) = delete;
    AiMcpIdleReaper& operator=(const AiMcpIdleReaper&) = delete;
    AiMcpIdleReaper(AiMcpIdleReaper&&) = delete;
    AiMcpIdleReaper& operator=(AiMcpIdleReaper&&) = delete;

    /// (Re)arms the single-shot reap (its timer, made on the first arm, is a child named
    /// "mcpIdleReapTimer"). While a reap is under way the arm is kept and honored when that reap's
    /// result is handled, so it is never lost to a reap that ran before its session was opened.
    void arm();
    /// Whether the reap is armed: its timer runs, or a reap is under way.
    [[nodiscard]] bool isArmed() const;
    /// A callback any thread may call to arm @p reaper on its own thread (a gateway call's
    /// worker, AiToolServices::mcp_call_finished); nothing once the reaper is gone.
    [[nodiscard]] static std::function<void()> armer(AiMcpIdleReaper* reaper);

Q_SIGNALS:
    /// A reap finished with @p still_open sessions left open (it re-armed when non-zero, or when
    /// armed while it ran).
    void reaped(int still_open);

private:
    void reapNow();

    std::shared_ptr<AiMcpSessionPool> m_pool;
    std::chrono::milliseconds m_idle_for;
    QTimer* m_timer{nullptr};
    QFutureWatcher<int>* m_watcher{nullptr};
    /// From a reap's start until its result is handled (re-armed or not): the watcher's future
    /// can be finished before its finished() is delivered, and the reap is still under way then.
    bool m_reap_in_flight{false};
    /// An arm() that came while a reap was in flight: honored when that reap is handled, even when
    /// it found nothing open (it may have run before the session the arm is for was opened).
    bool m_arm_after_reap{false};
};

}  // namespace sak::ai
