// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_context_stage.h"
#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/agent/ai_steering_queue.h"
#include "sak/ai/agent/ai_turn_error.h"
#include "sak/ai/agent/ai_turn_seams.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

/// @file ai_turn_loop.h
/// @brief One turn of the AI chat, as a state machine (docs/AI_HARNESS_PORT_PLAN.md 4.1):
///
///   Requesting -> AwaitingModel -> Judging -> AwaitingApproval -> RunningTools -> Continuing
///   -> (Requesting ...) -> Finalizing -> Finished
///
/// Requesting opens the key vault natively on the turn's first request only (never mid-turn),
/// admits waiting steering, and composes the request; AwaitingModel streams the reply; a
/// response with tool calls goes to the tool stage (Judging, AwaitingApproval and RunningTools
/// are its phases); Continuing holds the settled outputs until the next request goes out, one
/// event-loop turn later, so a Stop pressed in between is seen (the old panel's continuation gap,
/// plan 1.3) and the call stack stays one round deep.
///
/// Every exit goes through ONE finalize, which promotes the steering no request admitted to
/// turns of their own, emits exactly one turnCompleted{terminal, reason, errorKind} and one
/// sessionStatus idle, and then reports finished(). The turn stays busy until then: there is no
/// state in which Stop finds nothing to stop while work is still under way. Limits: at most
/// kAiMaxToolRoundsPerTurn tool rounds, and one continuation of a reply cut short at its output
/// limit (the engine alone opts in to such a reply; its tool calls are dropped by the wire and
/// never run here; a second cut fails the turn). Every tool call ends with exactly one output, also
/// when the stage misses one (it is settled here, and logged).
///
/// GUI thread only; never blocks; owns no thread.

namespace sak::ai {

enum class AiTurnState : std::uint8_t {
    Idle,
    Requesting,
    AwaitingModel,
    Judging,
    AwaitingApproval,
    RunningTools,
    Continuing,
    Finalizing,
    Finished,
};

/// What the conversation carries from one turn to the next.
struct AiTurnCursor {
    /// The last response the vendor answered with.
    QString previous_response_id;
    /// Outputs settled after it that no request carried yet (a turn stopped or failed after its
    /// tools): the next request sends them first (D1).
    QVector<OpenAIFunctionOutput> unsent_outputs;
};

/// The session's token totals so far (tokenUsage carries them).
struct AiTokenTotals {
    qint64 input_tokens{0};
    qint64 output_tokens{0};
    qint64 cached_tokens{0};
    qint64 reasoning_tokens{0};
    /// H7: the tokens observation packing left out of the requests sent (an estimate).
    qint64 packed_tokens_avoided{0};
};

/// How a turn ended, reported once by finished().
struct AiTurnOutcome {
    QString turn_id;
    QString terminal;
    std::optional<AiTurnErrorKind> error_kind;
    QString reason;
    AiTurnSettings settings;
    /// FunctionOutput pre-round calls that never entered the tool stage (the turn ended before
    /// its pre-round began): not settled, so the session keeps them waiting to be resumed.
    QVector<AiHostCall> unrun_pre_round;
};

/// What a turn starts with.
struct AiTurnStart {
    QString turn_id;
    /// The turn's own message (the first message of a run, or a queued or promoted one).
    AiQueuedMessage message;
    /// The message waited in the queue.
    bool was_queued{false};
    /// The host's calls to run before the first request (ai_host_call.h).
    QVector<AiHostCall> pre_round;
};

struct AiTurnLoopDeps {
    AiModelRequester* model{nullptr};
    IAiRequestComposer* composer{nullptr};
    /// Null: a response with tool calls fails the turn (no tool can run).
    IAiToolStage* tools{nullptr};
    /// Null: the vault is never asked about (no passphrase support in this host).
    IAiVaultGate* vault{nullptr};
    AiSteeringQueue* steering{nullptr};
    AiTurnCursor* cursor{nullptr};
    /// H7: the context stage (the meter, the packing ledger, automatic compaction at the
    /// settled boundary after a tool round and after an overflow); null: none.
    IAiContextStage* context{nullptr};
    AiTokenTotals* tokens{nullptr};
    /// The settings a starting turn runs with, or why it cannot run (it then fails at once).
    /// Called once per turn, when it starts: never again while it runs (D-C20).
    std::function<std::expected<AiTurnSettings, QString>()> take_turn_settings;
    std::function<QString()> new_id;
    std::function<void(const AiAgentEvent&)> emit_event;
};

class AiTurnLoop : public QObject {
    Q_OBJECT

public:
    /// Every pointer in @p deps must outlive the loop; take_turn_settings, new_id and emit_event
    /// are required.
    explicit AiTurnLoop(AiTurnLoopDeps deps, QObject* parent = nullptr);
    ~AiTurnLoop() override;
    AiTurnLoop(const AiTurnLoop&) = delete;
    AiTurnLoop& operator=(const AiTurnLoop&) = delete;
    AiTurnLoop(AiTurnLoop&&) = delete;
    AiTurnLoop& operator=(AiTurnLoop&&) = delete;

    /// Starts @p start's turn: turnStarted and sessionStatus running now, the first request one
    /// event-loop turn later. Only while no turn runs (state Idle or Finished).
    void start(AiTurnStart start);
    /// Stop: ends the turn cancelled from any state. Partial text stays; a running tool is
    /// interrupted by the stage and the turn ends when it has settled. Nothing when no turn runs.
    void stop();

    [[nodiscard]] AiTurnState state() const noexcept { return m_state; }
    /// True from start() until finalize: a message sent now steers this turn.
    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] const QString& turnId() const noexcept { return m_turn_id; }
    /// The settings the running turn took when it started.
    [[nodiscard]] const AiTurnSettings& settings() const noexcept { return m_settings; }

Q_SIGNALS:
    /// Exactly once per started turn, after its turnCompleted.
    void finished(const sak::ai::AiTurnOutcome& outcome);

private:
    void emitEvent(const AiAgentEvent& event) const;
    /// Runs @p step one event-loop turn later, for this turn only.
    void post(void (AiTurnLoop::*step)());
    void beginRound();
    void beginPreRound();
    [[nodiscard]] QVector<AiHostCall> preRoundToRun() const;
    void onPreRoundDone(quint64 generation,
                        const QVector<AiHostCall>& calls,
                        const AiToolRoundResult& result);
    void takePreRoundOutputs(const QVector<AiHostCall>& calls,
                             const QVector<OpenAIFunctionOutput>& outputs);
    void endPreRound();
    void handBackPreRound(const QVector<AiHostCall>& calls);
    void sendRound();
    void onVaultAnswered(bool unlocked, const QString& reason);
    void onDelta(const QString& text);
    void onRetrying(int attempt, int max_attempts, qint64 delay_ms, const QString& reason);
    void onCompleted(const sak::ai::OpenAIResponseResult& received);
    void onFailed(const sak::ai::ModelRequestFailure& failure);
    void runTools(const QVector<OpenAIFunctionCall>& calls);
    void onToolPhase(quint64 generation, AiToolPhase phase);
    void onToolsDone(quint64 generation,
                     const QVector<OpenAIFunctionCall>& calls,
                     const AiToolRoundResult& result);
    void continueOrFinish();
    // H7: the context stage at the settled boundary, and what it decided.
    void continueAfterTools();
    void noteRequestSent(const OpenAIResponseRequest& sent) const;
    void stopContextStage() const;
    void onContextDone(quint64 generation, AiContextVerdict verdict, bool overflow);
    void continueOutput();
    void openReply();
    void closeReply(const OpenAIResponseResult* result);
    void addUsage(const TokenUsage& usage);
    [[nodiscard]] bool inToolRound() const noexcept;
    void stopTools();
    void finalize(const QString& terminal, const AiTurnFailure& failure = {});
    void promoteSteering();

    AiTurnLoopDeps m_deps;
    AiTurnState m_state{AiTurnState::Idle};
    quint64 m_generation{0};
    QString m_turn_id;
    AiQueuedMessage m_message;
    bool m_was_queued{false};
    AiTurnSettings m_settings;
    QString m_settings_refusal;
    int m_round{0};
    int m_tool_rounds{0};
    int m_output_continuations{0};
    /// The next request continues a reply cut short at its output limit.
    bool m_continuing_output{false};
    bool m_stop_requested{false};
    // H7: one compaction per turn after an overflow, and the round it re-sends from history.
    bool m_overflow_compacted{false};
    bool m_resend_from_history{false};
    AiTurnFailure m_overflow_failure;
    bool m_waiting_for_vault{false};
    /// The running request carried the user's words (the turn's message or steering).
    bool m_request_had_user_input{false};
    bool m_finalized{false};
    /// The host's pre-round: posted, not started yet; running in the tool stage.
    QVector<AiHostCall> m_pre_round;
    bool m_pre_round_pending{false};
    bool m_pre_round_running{false};
    QVector<AiHostNote> m_host_notes;
    /// FunctionOutput pre-round calls handed back at the end (never entered the stage).
    QVector<AiHostCall> m_unrun_pre_round;
    QString m_reply_item_id;
    QString m_reply_text;
    QElapsedTimer m_clock;
};

/// @p pico_usd as the canonical non-negative decimal dollar string the agentMessage item's
/// costUsd carries ("0", "12", "0.5"; never "01" or "1.50").
[[nodiscard]] QString aiCanonicalUsd(qint64 pico_usd);

}  // namespace sak::ai
