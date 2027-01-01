// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_host_call.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/openai_response_types.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>

/// @file ai_turn_seams.h
/// @brief What the turn engine (AiTurnLoop, AiAgentSession) asks of the rest of S.A.K., one
/// narrow seam each, so the engine owns the order of a turn and nothing else:
///   - IAiRequestComposer builds each model request (instructions, the history or the chain,
///     the tools the mode allows) and records what was said in the chat's turn history;
///   - IAiToolStage judges, asks about, runs and settles one response's tool calls (H3's runner
///     through the scheduler);
///   - IAiVaultGate opens a passphrase-protected key vault natively before a turn's first request.
/// Every call returns at once on the GUI thread; nothing waits for the model or the user.

namespace sak::ai {

/// The choice a turn runs with, taken once when the turn starts (D-C20: a change made while it
/// runs applies from the next turn, never to this one).
struct AiTurnSettings {
    ModelSelectionValue selection;
    AiAccessMode mode{AiAccessMode::Invalid};

    bool operator==(const AiTurnSettings&) const = default;
};

/// What one model request of a turn carries beyond the conversation so far.
struct AiRoundInput {
    QString turn_id;
    /// 0 for the turn's first request.
    int round{0};
    /// The turn's own message; set on its first request only.
    QString user_text;
    /// Steering this request admits, in the order sent, each to be sent as a user message after
    /// the tool outputs (a message between a call and its output is not valid replay).
    QStringList steered;
    /// The outputs of the calls the previous response made, one per call, in call order. On a
    /// turn's first request: the outputs an earlier turn settled but never sent (it was stopped
    /// or failed after its tools), so the chain never points at calls without outputs (D1).
    QVector<OpenAIFunctionOutput> outputs;
    /// The previous response of this conversation (a vendor that keeps the conversation chains
    /// on it); empty before the first.
    QString previous_response_id;
    /// This request continues a reply cut short at its output limit.
    bool output_continuation{false};
    /// The turn's settled HostNote pre-round calls; on its first request only. Rendered as
    /// framed untrusted data after the user's text, never as function outputs.
    QVector<AiHostNote> host_notes;
    /// The question cards the user dismissed, carried by the messages this request admits
    /// (the turn's own on its first request, and each steer); rendered framed, never as the
    /// user's words.
    QStringList dismissed_notes;
    /// The chat context items (AiChatContextStore ids) attached to the messages this request
    /// admits: the turn's own on its first request, and each steer's with the steer.
    QStringList attachment_ids;
};

class IAiRequestComposer {
public:
    IAiRequestComposer() = default;
    virtual ~IAiRequestComposer() = default;
    IAiRequestComposer(const IAiRequestComposer&) = delete;
    IAiRequestComposer& operator=(const IAiRequestComposer&) = delete;
    IAiRequestComposer(IAiRequestComposer&&) = delete;
    IAiRequestComposer& operator=(IAiRequestComposer&&) = delete;

    /// The request for @p input under @p settings, or why none can be sent. Records the user
    /// text and the admitted steering in the turn history as it composes.
    [[nodiscard]] virtual std::expected<OpenAIResponseRequest, QString> compose(
        const AiRoundInput& input, const AiTurnSettings& settings) = 0;
    /// Records what the model answered (its text, calls and reasoning items).
    virtual void recordResponse(const OpenAIResponseResult& result,
                                const AiTurnSettings& settings) = 0;
    /// Records the outputs a tool round settled, sent or not.
    virtual void recordOutputs(const QVector<OpenAIFunctionOutput>& outputs) = 0;
};

/// Where a tool round is (the turn's Judging, AwaitingApproval and RunningTools states).
enum class AiToolPhase : std::uint8_t {
    Judging,
    AwaitingApproval,
    Running,
};

struct AiToolRoundInput {
    QString turn_id;
    /// The response's calls, in the order the model made them.
    QVector<OpenAIFunctionCall> calls;
    AiAccessMode mode{AiAccessMode::Invalid};
    /// The request that produced these calls carried the user's own words (the turn's message
    /// or steering): the repeat guard starts over.
    bool user_input_admitted{false};
    /// The user's message the turn runs for (a tool call's context).
    QString user_message;
};

/// How a tool round ended: one output per call, in call order.
struct AiToolRoundResult {
    QVector<OpenAIFunctionOutput> outputs;
    /// False when the round was stopped (Stop): its unsettled calls were settled as cancelled or
    /// interrupted, and the turn ends cancelled.
    bool complete{true};
};

class IAiToolStage {
public:
    using PhaseSink = std::function<void(AiToolPhase phase)>;
    using Done = std::function<void(const AiToolRoundResult& result)>;

    IAiToolStage() = default;
    virtual ~IAiToolStage() = default;
    IAiToolStage(const IAiToolStage&) = delete;
    IAiToolStage& operator=(const IAiToolStage&) = delete;
    IAiToolStage(IAiToolStage&&) = delete;
    IAiToolStage& operator=(IAiToolStage&&) = delete;

    /// Runs @p round and returns at once. @p phase follows the round's progress; @p done comes
    /// exactly once, with every call settled (it may come before run() returns).
    virtual void run(const AiToolRoundInput& round, PhaseSink phase, Done done) = 0;
    /// Stops the running round: every call not settled yet is settled (cancelled, or interrupted
    /// when it was running) and done follows with complete false, now or once the runner settles.
    virtual void stop(const QString& reason) = 0;
};

class IAiVaultGate {
public:
    /// Whether the vault is open now (@p unlocked), and why not when it is not.
    using Done = std::function<void(bool unlocked, const QString& reason)>;

    IAiVaultGate() = default;
    virtual ~IAiVaultGate() = default;
    IAiVaultGate(const IAiVaultGate&) = delete;
    IAiVaultGate& operator=(const IAiVaultGate&) = delete;
    IAiVaultGate(IAiVaultGate&&) = delete;
    IAiVaultGate& operator=(IAiVaultGate&&) = delete;

    /// True while the key vault is passphrase-protected and still locked.
    [[nodiscard]] virtual bool needsUnlock() const = 0;
    /// Asks for the passphrase in a native dialog and returns at once; @p done comes once.
    virtual void requestUnlock(Done done) = 0;
    /// Closes the open question (Stop): its done comes at once, not unlocked.
    virtual void withdraw() = 0;
};

}  // namespace sak::ai
