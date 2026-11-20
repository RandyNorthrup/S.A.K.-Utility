// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_unattended_session.h"

#include <memory>
#include <mutex>

class QString;

namespace sak {
class ElevationBroker;
}

/// @file ai_elevation_holds.h
/// @brief The elevated helper the AI chat and the Workflows engine hold, shared by reference
/// count. An Unattended session holds the helper for its whole run (D-C6: at most one UAC
/// prompt), and so may a flow run; a release used to shut the helper down at once, so one run
/// ending killed the helper under another run still using it, and with Partition Manager's
/// shared session broker (ElevationBroker::sessionBroker) it killed the helper under a running
/// Partition Manager operation. Here:
///   - the AI and flow side runs its own ElevationBroker (its own helper), never the session
///     broker, so nothing it does reaches Partition Manager's helper;
///     Known behavior of that choice: when S.A.K. itself runs without administrator rights,
///     the AI and flow side's helper asks UAC once for itself even if Partition Manager's helper
///     is already running (two helpers, two prompts in that session). When S.A.K. runs elevated,
///     as a technician normally starts it, neither helper shows a UAC prompt.
///   - every holder takes its own hold; only the last release shuts the helper down, and not
///     while an elevated task started through these holds is still running (the shutdown waits
///     for that task to end).

namespace sak::ai {

/// The helper the holds keep alive; ElevationBroker's adapter is aiBrokerElevationHelper.
class IAiElevationHelper {
public:
    IAiElevationHelper() = default;
    virtual ~IAiElevationHelper() = default;
    IAiElevationHelper(const IAiElevationHelper&) = delete;
    IAiElevationHelper& operator=(const IAiElevationHelper&) = delete;
    IAiElevationHelper(IAiElevationHelper&&) = delete;
    IAiElevationHelper& operator=(IAiElevationHelper&&) = delete;

    /// Starts the helper or reuses the running one (one UAC prompt at most). False if refused.
    [[nodiscard]] virtual bool start() = 0;
    /// Restarts the running helper's idle clock; never starts one.
    [[nodiscard]] virtual bool refresh() = 0;
    /// Retires the helper at once.
    virtual void shutdown() = 0;
};

/// @p broker (not owned; outlives the adapter) as a helper. It must be the AI and flow side's
/// own broker: handed ElevationBroker::sessionBroker(), a release would stop Partition Manager's.
[[nodiscard]] std::shared_ptr<IAiElevationHelper> aiBrokerElevationHelper(ElevationBroker& broker);

class AiElevationHolds final : public std::enable_shared_from_this<AiElevationHolds> {
public:
    /// While alive, an elevated task started through these holds is running: a last release
    /// meanwhile waits for it before the helper is shut down.
    class TaskScope {
    public:
        explicit TaskScope(std::shared_ptr<AiElevationHolds> holds);
        ~TaskScope();
        TaskScope(const TaskScope&) = delete;
        TaskScope& operator=(const TaskScope&) = delete;
        TaskScope(TaskScope&&) = delete;
        TaskScope& operator=(TaskScope&&) = delete;

    private:
        std::shared_ptr<AiElevationHolds> m_holds;
    };

    [[nodiscard]] static std::shared_ptr<AiElevationHolds> create(
        std::shared_ptr<IAiElevationHelper> helper);

    /// A new holder's hold (an Unattended session's, a flow run's). Released by release() or by
    /// its destruction; a second release does nothing.
    [[nodiscard]] std::unique_ptr<UnattendedElevationHold> newHold();
    /// Marks one elevated task through the shared helper for the scope's life.
    [[nodiscard]] std::unique_ptr<TaskScope> beginTask();

    [[nodiscard]] int holderCount() const;
    [[nodiscard]] bool helperShutdownPending() const;

private:
    class Hold;
    explicit AiElevationHolds(std::shared_ptr<IAiElevationHelper> helper);

    [[nodiscard]] bool acquireOne();
    [[nodiscard]] bool refresh();
    void releaseOne();
    void taskStarted();
    void taskEnded();

    std::shared_ptr<IAiElevationHelper> m_helper;
    mutable std::mutex m_mutex;
    int m_holders{0};
    int m_tasks{0};
    bool m_shutdown_pending{false};
};

}  // namespace sak::ai
