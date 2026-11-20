// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_subagent_runner.h"
#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QDeadlineTimer>
#include <QMetaObject>
#include <QSet>
#include <QString>

#include <functional>
#include <memory>
#include <mutex>

/// @file ai_subagent_child_calls.h
/// @brief A sub-agent's own tool calls, run through an @ref IAiToolRunner (phase H3). The
/// sub-agent's loop (@ref AiSubagentRunner) runs on a worker thread and asks for one call at a
/// time. Each call is refused structurally (a command tool, another sub-agent, a workflow, or a
/// tool off the sub-agent list, whatever any list says: docs/AGENT_CONTROL_FIELD_NOTES.md section
/// 8), or handed to the runner on the runner's own thread, where it is prepared and judged by
/// @ref AiPermissionEngine under the sub-agent's clamped policy. A call the judge would ask about
/// is refused, never run silently: a sub-agent's call has nobody to ask. An allowed call is run,
/// and the worker waits (on a condition, never an event loop) for its one settlement, whose output
/// is what the sub-agent's model gets.
///
/// Stop: the sub-agent's token is a child of the spawning call's token, so Stop of that call
/// reaches the child call's own token, and the waiting worker also asks the runner to cancel the
/// child call. It then keeps waiting for the child's settlement (Cancelled or Interrupted), so the
/// spawning call never ends while a call it started is still running. Only a runner that breaks
/// its own contract and never settles a stopped call is given up on, after the stop grace, logged;
/// and a runner destroyed with the call in flight, which can no longer settle it.

namespace sak::ai {

/// How long a stopped child call has to settle before the waiting worker gives up on it. A
/// command's process tree and a package operation are killed by the runner first, which takes
/// seconds; this bounds a runner that never settles at all.
inline constexpr int kAiSubagentChildStopGraceMs = 30'000;

/// The tools a sub-agent may call, lower case. Anything else is refused before the runner sees it.
[[nodiscard]] QSet<QString> aiSubagentChildToolNames();

/// Why a sub-agent may never call @p tool_name: a command tool, delegate_subagent or run_workflow
/// (refused by kind, independent of the list, so broadening the list can never expose them), or a
/// tool that is not on the list. Empty when the call may go on to be judged.
[[nodiscard]] QString aiSubagentStructuralRefusal(const QString& tool_name);

/// A handle on the runner a sub-agent's calls go through, usable from any thread. post() queues
/// work onto the runner's thread while the runner lives and refuses once it has been destroyed,
/// so a worker still waiting when the runner goes away never touches a dead object.
class AiToolRunnerLink {
public:
    /// @p runner may be null (every post() is then refused). Not owned.
    explicit AiToolRunnerLink(IAiToolRunner* runner);
    ~AiToolRunnerLink();
    AiToolRunnerLink(const AiToolRunnerLink&) = delete;
    AiToolRunnerLink& operator=(const AiToolRunnerLink&) = delete;
    AiToolRunnerLink(AiToolRunnerLink&&) = delete;
    AiToolRunnerLink& operator=(AiToolRunnerLink&&) = delete;

    /// Queues @p work to run with the runner on the runner's thread. False, and nothing queued,
    /// when there is no runner or it has been destroyed.
    bool post(std::function<void(IAiToolRunner& runner)> work) const;
    /// True while the runner lives.
    [[nodiscard]] bool isLinked() const;
    /// True when the calling thread is the runner's own: a wait there could never be answered.
    [[nodiscard]] bool onRunnerThread() const;

private:
    struct State {
        mutable std::mutex mutex;
        IAiToolRunner* runner{nullptr};
    };

    std::shared_ptr<State> m_state;
    QMetaObject::Connection m_destroyed;
};

/// What every child call of one sub-agent runs with.
struct AiSubagentChildScope {
    /// The spawning call's context with the sub-agent's clamped policy as its ceiling
    /// (session_policy); each child call runs with a copy, canceled through the sub-agent's own
    /// token.
    AiToolCallContext context;
    /// Prefixes each child call's runner id, so no id repeats on the runner.
    QString task_id;
    /// The spawning call's report sinks: each child call is one note there when it starts and
    /// one when it settles (the child calls themselves report nothing into the parent).
    AiToolCallReport parent_report;
    /// The judge's session fact the family knows: the child runner serializes mutations through a
    /// lease manager. Unattended's confirmation comes with the context.
    bool lease_manager_available{false};
    /// The sub-agent's wall clock: a child call still running when it runs out is stopped.
    QDeadlineTimer deadline{QDeadlineTimer::Forever};
    int stop_grace_ms{kAiSubagentChildStopGraceMs};
};

/// The shared state of one child call between the waiting worker and the runner's thread.
struct AiSubagentChildCallState;

/// Runs a sub-agent's tool calls through the linked runner, one at a time (not concurrent-safe:
/// the sub-agent's loop runs them in order).
class AiSubagentChildCallExecutor final : public IAiSubagentToolExecutor {
public:
    AiSubagentChildCallExecutor(std::shared_ptr<const AiToolRunnerLink> link,
                                AiSubagentChildScope scope);

    /// Runs @p call and returns its output: the runner's settlement output, or a refusal
    /// ({"error": ..., "tool": ...}) for a call that was never handed to the runner.
    [[nodiscard]] AiSubagentToolOutput executeToolCall(const AiSubagentTask& task,
                                                       const AiSubagentToolCall& call,
                                                       const CancellationToken& token) override;

    /// Child calls the runner accepted and settled.
    [[nodiscard]] int settledCalls() const { return m_settled_calls; }
    /// Child calls whose settlement did not come within the stop grace (logged); zero for a
    /// runner that keeps its contract.
    [[nodiscard]] int abandonedCalls() const { return m_abandoned_calls; }

private:
    [[nodiscard]] AiToolRunRequest requestFor(const AiSubagentToolCall& call,
                                              const CancellationToken& token);
    [[nodiscard]] bool stopRequested(const CancellationToken& token) const;
    [[nodiscard]] static QString stopReason(const CancellationToken& token);
    /// Asks the runner to stop the child call; false when the runner is gone.
    /// One progress note on the spawning call (AiSubagentChildScope::parent_report).
    void noteParent(const QString& text) const;
    [[nodiscard]] bool stopChild(const QString& runner_call_id, const QString& reason) const;
    [[nodiscard]] QString awaitChild(const std::shared_ptr<AiSubagentChildCallState>& child,
                                     const AiToolRunRequest& request,
                                     const CancellationToken& token);

    std::shared_ptr<const AiToolRunnerLink> m_link;
    AiSubagentChildScope m_scope;
    int m_sequence{0};
    int m_settled_calls{0};
    int m_abandoned_calls{0};
};

}  // namespace sak::ai
