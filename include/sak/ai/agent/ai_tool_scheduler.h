// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_repeat_guard.h"
#include "sak/ai/agent/ai_turn_seams.h"
#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <functional>
#include <optional>

/// @file ai_tool_scheduler.h
/// @brief One response's tool calls, from judging to settlement (docs/AI_HARNESS_PORT_PLAN.md 2:
/// "reads in parallel up to 4; preparation and settlement in call order").
///
/// For each call, in the order the model made them: the transcript row starts, the runner
/// prepares the call (quick, changes nothing), the repeat guard may refuse it, the approval
/// service judges it (and asks, through a card or the native dialog, where the verdict is ask),
/// and an allowed call goes to the runner. Read-class calls that hold no lease and appear once in
/// the response overlap, up to kAiMaxParallelReadCalls at a time; anything else runs alone. Only
/// execution overlaps: rows complete, outputs reach the model and the repeat guard learns, all
/// in call order.
///
/// Every call settles exactly once and gets exactly one output. A call that never reaches the
/// runner (refused by preparation, by the guard or by the judge, rejected on its card, or skipped
/// by Stop) is settled here with the contract's own aiToolRefusedSettlement or
/// aiToolCancelledSettlement; a call the runner accepted settles through the runner, which on Stop
/// interrupts it and settles it only once its work has stopped. No thread ever waits on a user.

namespace sak::ai {

struct AiToolSchedulerDeps {
    IAiToolRunner* runner{nullptr};
    AiApprovalService* approvals{nullptr};
    /// What each call of a round runs with (the chat, its store, the mode's policy ceiling, the
    /// cancel route, the user's request).
    std::function<AiToolCallContext(const AiToolRoundInput& round)> context_for;
    std::function<QString()> new_id;
    std::function<void(const AiAgentEvent&)> emit_event;
};

class AiToolScheduler final
    : public QObject
    , public IAiToolStage {
    Q_OBJECT

public:
    /// @p deps' runner and approvals must outlive the scheduler; new_id and emit_event are
    /// required.
    explicit AiToolScheduler(AiToolSchedulerDeps deps, QObject* parent = nullptr);
    ~AiToolScheduler() override;
    AiToolScheduler(const AiToolScheduler&) = delete;
    AiToolScheduler& operator=(const AiToolScheduler&) = delete;
    AiToolScheduler(AiToolScheduler&&) = delete;
    AiToolScheduler& operator=(AiToolScheduler&&) = delete;

    void run(const AiToolRoundInput& round, PhaseSink phase, Done done) override;
    void stop(const QString& reason) override;

    /// True while a round is under way.
    [[nodiscard]] bool isBusy() const noexcept { return m_busy; }

private:
    enum class EntryState : std::uint8_t {
        Unprepared,
        Prepared,
        AwaitingApproval,
        Allowed,
        Running,
        Settled,
    };

    struct Entry {
        AiToolRunRequest request;
        AiToolPreparation preparation;
        EntryState state{EntryState::Unprepared};
        QString approval_id;
        /// Appears once in the response, so it may overlap other reads.
        bool overlappable{false};
        /// Its transcript row was started.
        bool row_started{false};
        /// Settled locally: refused by the repeat guard (the guard does not learn from it).
        bool guard_refused{false};
        /// The user rejected the call on its card.
        bool rejected{false};
        std::optional<AiToolSettlement> settlement;
    };

    /// Where admit() left a call.
    enum class Admit : std::uint8_t {
        Skip,          ///< settled already (refused, or by the guard)
        Stop,          ///< waits: for its card, or for the reads before it
        Join,          ///< runs with the reads beside it
        JoinAndClose,  ///< runs alone
    };

    void step();
    /// Starts the next group of calls; false when nothing asynchronous was started.
    bool launchNext();
    [[nodiscard]] Admit admit(Entry& entry, bool group_open);
    void prepare(Entry& entry);
    void judge(Entry& entry);
    void runEntry(Entry& entry);
    void settleLocally(Entry& entry, const AiToolSettlement& settlement);
    void stopEntry(Entry& entry, const QString& reason);
    void flushInOrder();
    void finish(bool complete);
    void onRunnerSettled(const sak::ai::AiToolSettlement& settlement);
    void onRunnerOutput(const QString& call_id, const QString& text);
    void onApprovalSettled(const sak::ai::AiApprovalOutcome& outcome);
    void applyApproval(const sak::ai::AiApprovalOutcome& outcome);
    [[nodiscard]] Entry* entryForCall(const QString& call_id);
    [[nodiscard]] bool hasWork() const;
    void notifyPhase(AiToolPhase phase) const;

    AiToolSchedulerDeps m_deps;
    AiRepeatGuard m_guard;
    QString m_guard_turn;
    AiToolRoundInput m_round;
    AiToolCallContext m_context;
    PhaseSink m_phase;
    Done m_done;
    QList<Entry> m_entries;
    qsizetype m_next{0};
    qsizetype m_flushed{0};
    bool m_busy{false};
    bool m_stopping{false};
    bool m_in_step{false};
    QString m_stop_reason;
};

}  // namespace sak::ai
