// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_turn_loop.h"

#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/ai_model_cost.h"
#include "sak/ai/tools/ai_tool_runner.h"
#include "sak/logger.h"

#include <QSet>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

/// Decimal digits of a pico-dollar amount below one dollar.
constexpr int kPicoDigits = 12;
constexpr int kDecimalBase = 10;

constexpr QLatin1StringView kSessionRunning{"running"};
constexpr QLatin1StringView kSessionIdle{"idle"};

/// What the model is told for a call the stage never settled; the engine settles it instead.
constexpr QLatin1StringView kUnsettledOutput{
    "error: S.A.K. lost this call's result before it settled; it may or may not have run"};

/// The notices of the output-limit continuation (the reference harness's words).
constexpr QLatin1StringView kContinuingNotice{"The output limit was reached. Continuing once..."};
constexpr QLatin1StringView kContinuationLimitReason{
    "The output limit was reached again. Send a message to continue."};

QString toolRoundCapReason() {
    return QStringLiteral("The turn stopped after %1 tool rounds. Send a message to go on.")
        .arg(kAiMaxToolRoundsPerTurn);
}

/// One output per call, in call order: the stage's output where it gave one, else an error
/// output, so no call is ever left without one (D1).
QVector<OpenAIFunctionOutput> settledInCallOrder(const QVector<OpenAIFunctionCall>& calls,
                                                 const QVector<OpenAIFunctionOutput>& outputs) {
    QVector<OpenAIFunctionOutput> ordered;
    ordered.reserve(calls.size());
    QSet<QString> used;
    for (const OpenAIFunctionCall& call : calls) {
        const auto found = std::ranges::find_if(outputs, [&call](const auto& output) {
            return output.call_id == call.call_id;
        });
        if (found == outputs.cend() || used.contains(call.call_id)) {
            sak::logError("AI turn engine: tool call {} had no output; settled as lost",
                          call.call_id.toStdString());
            ordered.append({.call_id = call.call_id, .output = QString(kUnsettledOutput)});
            continue;
        }
        used.insert(call.call_id);
        ordered.append(*found);
    }
    return ordered;
}

AiTranscriptItem replyItem(const QString& item_id, const QString& turn_id) {
    AiTranscriptItem item;
    item.item_id = item_id;
    item.kind = QString(kAiItemKindAgentMessage);
    item.status = QString(kAiItemStatusInProgress);
    item.turn_id = turn_id;
    return item;
}

}  // namespace

QString aiCanonicalUsd(qint64 pico_usd) {
    if (pico_usd <= 0) {
        return QStringLiteral("0");
    }
    const QString whole = QString::number(pico_usd / kPicoUsdPerUsd);
    QString fraction = QStringLiteral("%1").arg(
        pico_usd % kPicoUsdPerUsd, kPicoDigits, kDecimalBase, QLatin1Char('0'));
    while (fraction.endsWith(QLatin1Char('0'))) {
        fraction.chop(1);
    }
    return fraction.isEmpty() ? whole : whole + QLatin1Char('.') + fraction;
}

AiTurnLoop::AiTurnLoop(AiTurnLoopDeps deps, QObject* parent)
    : QObject(parent), m_deps(std::move(deps)) {
    Q_ASSERT(m_deps.model != nullptr && m_deps.composer != nullptr);
    Q_ASSERT(m_deps.steering != nullptr && m_deps.cursor != nullptr && m_deps.tokens != nullptr);
    Q_ASSERT(m_deps.take_turn_settings && m_deps.new_id && m_deps.emit_event);
    connect(m_deps.model, &AiModelRequester::textDelta, this, &AiTurnLoop::onDelta);
    connect(m_deps.model, &AiModelRequester::retrying, this, &AiTurnLoop::onRetrying);
    connect(m_deps.model, &AiModelRequester::completed, this, &AiTurnLoop::onCompleted);
    connect(m_deps.model, &AiModelRequester::failed, this, &AiTurnLoop::onFailed);
}

AiTurnLoop::~AiTurnLoop() {
    if (isRunning()) {
        // The host is going away: nothing more of this turn may run or be reported.
        ++m_generation;
        m_deps.model->cancel();
    }
}

bool AiTurnLoop::isRunning() const noexcept {
    return m_state != AiTurnState::Idle && m_state != AiTurnState::Finalizing &&
           m_state != AiTurnState::Finished;
}

void AiTurnLoop::emitEvent(const AiAgentEvent& event) const {
    m_deps.emit_event(event);
}

void AiTurnLoop::post(void (AiTurnLoop::*step)()) {
    const quint64 generation = m_generation;
    QTimer::singleShot(0, this, [this, generation, step] {
        if (generation == m_generation) {
            (this->*step)();
        }
    });
}

// ======================================================================
// Start and Stop
// ======================================================================

void AiTurnLoop::start(AiTurnStart start) {
    Q_ASSERT(!isRunning());
    ++m_generation;
    m_turn_id = start.turn_id;
    m_message = std::move(start.message);
    m_was_queued = start.was_queued;
    m_pre_round = std::move(start.pre_round);
    m_pre_round_pending = !m_pre_round.isEmpty();
    m_pre_round_running = false;
    m_host_notes.clear();
    m_unrun_pre_round.clear();
    // Taken once, here: a change the user makes while the turn runs applies from the next turn.
    const std::expected<AiTurnSettings, QString> settings = m_deps.take_turn_settings();
    m_settings = settings ? *settings : AiTurnSettings{};
    m_settings_refusal = settings ? QString() : settings.error();
    if (!settings && m_settings_refusal.isEmpty()) {
        m_settings_refusal = QStringLiteral("This chat has no model to send to.");
    }
    m_round = 0;
    m_tool_rounds = 0;
    m_output_continuations = 0;
    m_continuing_output = false;
    m_stop_requested = false;
    m_overflow_compacted = false;   // H7
    m_resend_from_history = false;  // H7
    m_waiting_for_vault = false;
    m_finalized = false;
    m_reply_item_id.clear();
    m_reply_text.clear();
    m_clock.start();
    m_state = AiTurnState::Requesting;
    emitEvent(AiTurnStartedEvent{.turn_id = m_turn_id});
    emitEvent(AiSessionStatusEvent{.status = QString(kSessionRunning)});
    if (m_deps.context != nullptr) {
        m_deps.context->turnStarted(m_turn_id);  // H7: a new task for the cost model
    }
    post(m_pre_round_pending ? &AiTurnLoop::beginPreRound : &AiTurnLoop::beginRound);
}

void AiTurnLoop::stop() {
    // A second Stop while the first still settles (a stopped command's grace can take seconds)
    // changes nothing: the stage is stopped once, and the turn ends once.
    if (!isRunning() || m_stop_requested) {
        return;
    }
    m_stop_requested = true;
    stopContextStage();  // H7
    if (m_pre_round_pending && m_state == AiTurnState::Requesting) {
        // Never started: its calls never entered the stage, so nothing settles them; the
        // waiting model calls are handed back to stay pending.
        m_pre_round_pending = false;
        handBackPreRound(preRoundToRun());
    }
    if (inToolRound()) {
        stopTools();  // the turn ends once the stage has settled every call
        return;
    }
    if (m_state == AiTurnState::AwaitingModel) {
        m_deps.model->cancel();
    } else if (m_state == AiTurnState::Requesting && m_waiting_for_vault &&
               m_deps.vault != nullptr) {
        m_deps.vault->withdraw();  // answers at once, not unlocked
    }
    // Requesting, AwaitingModel, or Continuing: a continuation's outputs are settled and
    // recorded, and its request never goes out.
    finalize(QString(kAiTurnTerminalCancelled));
}

bool AiTurnLoop::inToolRound() const noexcept {
    return m_state == AiTurnState::Judging || m_state == AiTurnState::AwaitingApproval ||
           m_state == AiTurnState::RunningTools;
}

void AiTurnLoop::stopTools() {
    if (m_deps.tools == nullptr) {
        finalize(QString(kAiTurnTerminalCancelled));
        return;
    }
    // The stage settles every call and reports the round; the turn ends from onToolsDone().
    m_deps.tools->stop(QString(kAiToolCancelledByStop));
}

// ======================================================================
// The host's pre-round (ai_host_call.h)
// ======================================================================

/// The host's own calls before the first request: judged and run by the tool stage like the
/// model's, each settled exactly once. A HostNote's output becomes a framed note in the first
/// request; a FunctionOutput's joins the outputs the next request carries.
void AiTurnLoop::beginPreRound() {
    if (m_state != AiTurnState::Requesting || !m_pre_round_pending) {
        return;
    }
    m_pre_round_pending = false;
    const QVector<AiHostCall> calls = preRoundToRun();
    if (!m_settings_refusal.isEmpty()) {
        // Never run, so never settled: the waiting model calls go back to stay pending.
        handBackPreRound(calls);
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{.kind = {}, .reason = m_settings_refusal});
        return;
    }
    QVector<OpenAIFunctionCall> model_calls;
    for (const AiHostCall& host : calls) {
        model_calls.append(host.call);
    }
    if (calls.isEmpty() || m_deps.tools == nullptr) {
        QVector<OpenAIFunctionOutput> refused;
        for (const OpenAIFunctionCall& call : model_calls) {
            refused.append({
                .call_id = call.call_id,
                .output = QStringLiteral("error: no tool can run in this chat"),
            });
        }
        takePreRoundOutputs(calls, refused);
        endPreRound();
        return;
    }
    m_pre_round_running = true;
    m_state = AiTurnState::Judging;
    const quint64 generation = m_generation;
    m_deps.tools->run(
        AiToolRoundInput{
            .turn_id = m_turn_id,
            .calls = model_calls,
            .mode = m_settings.mode,
            .user_input_admitted = true,
            .user_message = m_message.text,
        },
        [this, generation](AiToolPhase phase) { onToolPhase(generation, phase); },
        [this, generation, calls](const AiToolRoundResult& result) {
            onPreRoundDone(generation, calls, result);
        });
}

/// The pre-round minus any FunctionOutput call whose output the cursor already holds: a call is
/// settled once, never twice (a resumed chat should never send one; this is the safety net).
QVector<AiHostCall> AiTurnLoop::preRoundToRun() const {
    QSet<QString> settled;
    for (const OpenAIFunctionOutput& output : m_deps.cursor->unsent_outputs) {
        settled.insert(output.call_id);
    }
    QVector<AiHostCall> to_run;
    for (const AiHostCall& host : m_pre_round) {
        if (host.delivery == AiHostCallDelivery::FunctionOutput &&
            settled.contains(host.call.call_id)) {
            sak::logWarning("AI turn engine: pre-round call {} is already settled; not run again",
                            host.call.call_id.toStdString());
            continue;
        }
        to_run.append(host);
    }
    return to_run;
}

void AiTurnLoop::onPreRoundDone(quint64 generation,
                                const QVector<AiHostCall>& calls,
                                const AiToolRoundResult& result) {
    if (generation != m_generation || !m_pre_round_running) {
        sak::logWarning("AI turn engine: a pre-round reported after its turn moved on");
        return;
    }
    m_pre_round_running = false;
    QVector<OpenAIFunctionCall> model_calls;
    for (const AiHostCall& host : calls) {
        model_calls.append(host.call);
    }
    takePreRoundOutputs(calls, settledInCallOrder(model_calls, result.outputs));
    if (!result.complete) {
        finalize(QString(kAiTurnTerminalCancelled));
        return;
    }
    endPreRound();
}

/// Each settled output where its delivery says: the chain (and turns.jsonl) for FunctionOutput,
/// the first request's framed notes for HostNote. @p outputs is one per call, in call order.
void AiTurnLoop::takePreRoundOutputs(const QVector<AiHostCall>& calls,
                                     const QVector<OpenAIFunctionOutput>& outputs) {
    QVector<OpenAIFunctionOutput> chained;
    for (qsizetype index = 0; index < calls.size() && index < outputs.size(); ++index) {
        const AiHostCall& host = calls.at(index);
        if (host.delivery == AiHostCallDelivery::FunctionOutput) {
            chained.append(outputs.at(index));
            continue;
        }
        m_host_notes.append(AiHostNote{
            .lead_in = host.lead_in,
            .tool = host.call.name,
            .call_id = host.call.call_id,
            .output = outputs.at(index).output,
        });
    }
    if (!chained.isEmpty()) {
        m_deps.cursor->unsent_outputs += chained;
        m_deps.composer->recordOutputs(chained);
    }
}

/// Keeps @p calls' FunctionOutput calls for the outcome (HostNote calls end with the turn).
void AiTurnLoop::handBackPreRound(const QVector<AiHostCall>& calls) {
    for (const AiHostCall& host : calls) {
        if (host.delivery == AiHostCallDelivery::FunctionOutput) {
            m_unrun_pre_round.append(host);
        }
    }
}

/// A finished pre-round: on to the first request, or the end of a stopped turn.
void AiTurnLoop::endPreRound() {
    if (m_stop_requested) {
        finalize(QString(kAiTurnTerminalCancelled));
        return;
    }
    m_state = AiTurnState::Requesting;
    post(&AiTurnLoop::beginRound);
}

// ======================================================================
// Requesting and AwaitingModel
// ======================================================================

void AiTurnLoop::beginRound() {
    if (m_state != AiTurnState::Requesting && m_state != AiTurnState::Continuing) {
        return;
    }
    m_state = AiTurnState::Requesting;
    if (!m_settings_refusal.isEmpty()) {
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{.kind = {}, .reason = m_settings_refusal});
        return;
    }
    // The vault is opened before the first request of a turn, never in the middle of one.
    if (m_round == 0 && m_deps.vault != nullptr && m_deps.vault->needsUnlock()) {
        m_waiting_for_vault = true;
        const quint64 generation = m_generation;
        m_deps.vault->requestUnlock([this, generation](bool unlocked, const QString& reason) {
            if (generation == m_generation) {
                onVaultAnswered(unlocked, reason);
            }
        });
        return;
    }
    sendRound();
}

void AiTurnLoop::onVaultAnswered(bool unlocked, const QString& reason) {
    if (!m_waiting_for_vault || m_state != AiTurnState::Requesting) {
        return;
    }
    m_waiting_for_vault = false;
    if (m_stop_requested) {
        finalize(QString(kAiTurnTerminalCancelled));
        return;
    }
    if (!unlocked) {
        const QString sentence = aiTurnErrorSentence(AiTurnErrorKind::Auth);
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{
                     .kind = AiTurnErrorKind::Auth,
                     .reason = reason.isEmpty() ? sentence : sentence + QLatin1Char(' ') + reason,
                 });
        return;
    }
    sendRound();
}

void AiTurnLoop::sendRound() {
    AiRoundInput input;
    input.turn_id = m_turn_id;
    input.round = m_round;
    // H7: a round re-sent after an overflow compaction carries its words in the history already.
    const bool first_words = m_round == 0 && !m_resend_from_history;
    input.user_text = first_words ? m_message.text : QString();
    input.previous_response_id = m_deps.cursor->previous_response_id;
    input.outputs = m_deps.cursor->unsent_outputs;
    input.output_continuation = m_continuing_output;
    if (first_words) {  // H7: never sent twice by an overflow re-send
        input.host_notes = m_host_notes;
        input.dismissed_notes = m_message.host_notes;
        input.attachment_ids = m_message.attachment_ids;
    }
    QList<AiQueuedMessage> steering = m_deps.steering->admitSteering();
    for (const AiQueuedMessage& steer : steering) {
        input.steered.append(steer.text);
        input.dismissed_notes.append(steer.host_notes);
        input.attachment_ids.append(steer.attachment_ids);
    }
    const auto request = m_deps.composer->compose(input, m_settings);
    if (!request) {
        // Nothing was sent: the steering waits for the turn after this one.
        m_deps.steering->returnSteering(std::move(steering));
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{.kind = {}, .reason = request.error()});
        return;
    }
    // Every turn's own message is admitted by its first request (the page matches the id to the
    // acceptance); a resume turn has no message, and nothing is admitted for it. H7: a round
    // re-sent after an overflow compaction admits nothing again.
    if (first_words && !m_message.user_message_id.isEmpty()) {
        emitEvent(AiMessageAdmittedEvent{.user_message_id = m_message.user_message_id});
    }
    for (const AiQueuedMessage& steer : steering) {
        emitEvent(AiMessageAdmittedEvent{.user_message_id = steer.user_message_id});
    }
    m_request_had_user_input = m_round == 0 || !steering.isEmpty();
    m_continuing_output = false;
    m_state = AiTurnState::AwaitingModel;
    OpenAIResponseRequest sent = *request;
    // The engine alone takes a reply cut short at its output limit, and continues it once.
    sent.accept_output_limited = true;
    m_resend_from_history = false;  // H7
    noteRequestSent(sent);          // H7: the meter and the cost model
    m_deps.model->start(sent);
}

void AiTurnLoop::onDelta(const QString& text) {
    if (m_state != AiTurnState::AwaitingModel || text.isEmpty()) {
        return;
    }
    openReply();
    m_reply_text += text;
    emitEvent(AiTextDeltaEvent{
        .item_id = m_reply_item_id,
        .field = QString(kAiDeltaFieldText),
        .delta = text,
    });
}

void AiTurnLoop::onRetrying(int attempt, int max_attempts, qint64 delay_ms, const QString& reason) {
    if (m_state != AiTurnState::AwaitingModel) {
        return;
    }
    emitEvent(AiTurnRetryEvent{
        .turn_id = m_turn_id,
        .attempt = attempt,
        .max_attempts = max_attempts,
        .retry_delay_ms = delay_ms,
        .reason = CredentialStore::redactSecrets(reason),
    });
}

void AiTurnLoop::onFailed(const ModelRequestFailure& failure) {
    if (m_state != AiTurnState::AwaitingModel) {
        return;
    }
    closeReply(nullptr);
    const AiTurnFailure turn_failure = aiTurnFailureFor(failure);
    // H7: an overflow gets one compaction (when automatic compaction runs), then the round again.
    if (turn_failure.kind == AiTurnErrorKind::ContextOverflow && m_deps.context != nullptr &&
        !m_overflow_compacted) {
        m_overflow_compacted = true;
        m_overflow_failure = turn_failure;
        m_state = AiTurnState::Continuing;
        const quint64 generation = m_generation;
        m_deps.context->beforeNextRound(
            AiContextCheck{.turn_id = m_turn_id, .settings = m_settings, .overflow = true},
            [this, generation](AiContextVerdict verdict) {
                onContextDone(generation, verdict, true);
            });
        return;
    }
    finalize(QString(kAiTurnTerminalFailed), turn_failure);
}

void AiTurnLoop::onCompleted(const OpenAIResponseResult& received) {
    if (m_state != AiTurnState::AwaitingModel) {
        return;
    }
    OpenAIResponseResult result = received;
    if (result.output_limited) {
        result.function_calls.clear();  // a call in a cut reply is never run, nor recorded
    }
    m_deps.composer->recordResponse(result, m_settings);
    m_deps.cursor->previous_response_id = result.id;
    m_deps.cursor->unsent_outputs.clear();
    closeReply(&result);
    addUsage(result.usage);
    if (m_deps.context != nullptr) {
        m_deps.context->responseCompleted(result, m_settings);  // H7: the meter
    }
    ++m_round;
    if (result.output_limited) {
        continueOutput();  // its tool calls, if a wire left any, never run
        return;
    }
    if (result.function_calls.isEmpty()) {
        continueOrFinish();
        return;
    }
    runTools(result.function_calls);
}

/// A reply cut short at its output limit: one continuation per turn (plan 0.3), then the turn
/// fails with its own reason.
void AiTurnLoop::continueOutput() {
    if (m_output_continuations >= kAiMaxOutputContinuationsPerTurn) {
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{.kind = {}, .reason = QString(kContinuationLimitReason)});
        return;
    }
    ++m_output_continuations;
    m_continuing_output = true;
    emitEvent(AiBackendNoticeEvent{
        .level = QString(kAiNoticeLevelInfo),
        .text = QString(kContinuingNotice),
    });
    m_state = AiTurnState::Continuing;
    post(&AiTurnLoop::beginRound);
}

/// A final answer ends the turn, unless steering arrived while it streamed: that steering gets a
/// request of its own in this turn instead of being accepted and dropped (D4).
void AiTurnLoop::continueOrFinish() {
    if (!m_deps.steering->hasSteering()) {
        finalize(QString(kAiTurnTerminalCompleted));
        return;
    }
    m_state = AiTurnState::Continuing;
    post(&AiTurnLoop::beginRound);
}

// ======================================================================
// The reply row and usage
// ======================================================================

void AiTurnLoop::openReply() {
    if (!m_reply_item_id.isEmpty()) {
        return;
    }
    m_reply_item_id = m_deps.new_id();
    m_reply_text.clear();
    emitEvent(AiItemStartedEvent{.item = replyItem(m_reply_item_id, m_turn_id)});
}

/// Completes the open reply with @p result's whole text, usage and cost; with no result (a
/// failure, a Stop) it keeps what was shown. A response with text and no deltas gets its row now.
void AiTurnLoop::closeReply(const OpenAIResponseResult* result) {
    if (result != nullptr && m_reply_item_id.isEmpty() && !result->output_text.isEmpty()) {
        openReply();
    }
    if (m_reply_item_id.isEmpty()) {
        return;
    }
    AiTranscriptItem item = replyItem(m_reply_item_id, m_turn_id);
    item.status = QString(kAiItemStatusCompleted);
    item.text = result != nullptr ? result->output_text : m_reply_text;
    if (result != nullptr) {
        item.usage = AiTokenUsage{
            .input_tokens = result->usage.input_tokens,
            .output_tokens = result->usage.output_tokens,
            .cached_tokens = result->usage.cached_input_tokens,
            .reasoning_tokens = result->usage.reasoning_tokens,
        };
        if (result->usage.cost_pico_usd.has_value()) {
            item.cost_usd = aiCanonicalUsd(*result->usage.cost_pico_usd);
        }
    }
    m_reply_item_id.clear();
    m_reply_text.clear();
    emitEvent(AiItemCompletedEvent{.item = std::move(item)});
}

void AiTurnLoop::addUsage(const TokenUsage& usage) {
    AiTokenTotals& totals = *m_deps.tokens;
    totals.input_tokens += usage.input_tokens;
    totals.output_tokens += usage.output_tokens;
    totals.cached_tokens += usage.cached_input_tokens;
    totals.reasoning_tokens += usage.reasoning_tokens;
    emitEvent(AiTokenUsageEvent{
        .input_tokens = totals.input_tokens,
        .output_tokens = totals.output_tokens,
        .cached_tokens = totals.cached_tokens,
        .reasoning_tokens = totals.reasoning_tokens,
        .model_id = m_settings.selection.model_id,
        // H7: the packing ledger, once anything was left out.
        .packed_tokens_avoided = totals.packed_tokens_avoided > 0
                                     ? std::optional<qint64>(totals.packed_tokens_avoided)
                                     : std::nullopt,
    });
}

// ======================================================================
// The tool round
// ======================================================================

void AiTurnLoop::runTools(const QVector<OpenAIFunctionCall>& calls) {
    if (m_deps.tools == nullptr) {
        QVector<OpenAIFunctionOutput> refused;
        for (const OpenAIFunctionCall& call : calls) {
            refused.append({
                .call_id = call.call_id,
                .output = QStringLiteral("error: no tool can run in this chat"),
            });
        }
        m_deps.cursor->unsent_outputs = refused;
        m_deps.composer->recordOutputs(refused);
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{
                     .kind = {},
                     .reason = QStringLiteral("The model asked for tools, and no tool "
                                              "can run in this chat."),
                 });
        return;
    }
    m_state = AiTurnState::Judging;
    const quint64 generation = m_generation;
    m_deps.tools->run(
        AiToolRoundInput{
            .turn_id = m_turn_id,
            .calls = calls,
            .mode = m_settings.mode,
            .user_input_admitted = m_request_had_user_input,
            .user_message = m_message.text,
        },
        [this, generation](AiToolPhase phase) { onToolPhase(generation, phase); },
        [this, generation, calls](const AiToolRoundResult& result) {
            onToolsDone(generation, calls, result);
        });
}

void AiTurnLoop::onToolPhase(quint64 generation, AiToolPhase phase) {
    if (generation != m_generation || !inToolRound()) {
        return;
    }
    switch (phase) {
    case AiToolPhase::Judging:
        m_state = AiTurnState::Judging;
        return;
    case AiToolPhase::AwaitingApproval:
        m_state = AiTurnState::AwaitingApproval;
        return;
    case AiToolPhase::Running:
        m_state = AiTurnState::RunningTools;
        return;
    }
}

void AiTurnLoop::onToolsDone(quint64 generation,
                             const QVector<OpenAIFunctionCall>& calls,
                             const AiToolRoundResult& result) {
    if (generation != m_generation || !inToolRound()) {
        sak::logWarning("AI turn engine: a tool round reported after its turn moved on");
        return;
    }
    const QVector<OpenAIFunctionOutput> outputs = settledInCallOrder(calls, result.outputs);
    // Settled outputs are history now, sent or not; the next request carries them (D1).
    m_deps.cursor->unsent_outputs = outputs;
    m_deps.composer->recordOutputs(outputs);
    if (!result.complete || m_stop_requested) {
        finalize(QString(kAiTurnTerminalCancelled));
        return;
    }
    if (++m_tool_rounds >= kAiMaxToolRoundsPerTurn) {
        finalize(QString(kAiTurnTerminalFailed),
                 AiTurnFailure{.kind = {}, .reason = toolRoundCapReason()});
        return;
    }
    continueAfterTools();  // H7
}

// ======================================================================
// H7: the context stage at the settled boundary
// ======================================================================

/// After a tool round the context stage may compact before the next request; without one the
/// next request goes out one event-loop turn later, as before.
void AiTurnLoop::continueAfterTools() {
    m_state = AiTurnState::Continuing;
    if (m_deps.context == nullptr) {
        post(&AiTurnLoop::beginRound);
        return;
    }
    const quint64 generation = m_generation;
    m_deps.context->beforeNextRound(
        AiContextCheck{.turn_id = m_turn_id, .settings = m_settings, .overflow = false},
        [this, generation](AiContextVerdict verdict) {
            onContextDone(generation, verdict, false);
        });
}

/// A compaction running for this turn ends first; its verdict then comes for a turn that is ending.
void AiTurnLoop::stopContextStage() const {
    if (m_deps.context != nullptr) {
        m_deps.context->stop();
    }
}

/// The meter and the cost model see each request as it goes out.
void AiTurnLoop::noteRequestSent(const OpenAIResponseRequest& sent) const {
    if (m_deps.context != nullptr) {
        m_deps.context->requestSent(sent);
    }
}

/// What the context stage decided: go on (re-sending the overflowed round from the compacted
/// history), end cancelled on Stop, or fail as the overflow would have when nothing was
/// compacted. A verdict for a turn that already ended is dropped.
void AiTurnLoop::onContextDone(quint64 generation, AiContextVerdict verdict, bool overflow) {
    if (generation != m_generation || m_state != AiTurnState::Continuing) {
        return;
    }
    if (verdict == AiContextVerdict::Stopped || m_stop_requested) {
        finalize(QString(kAiTurnTerminalCancelled));
        return;
    }
    if (overflow && verdict != AiContextVerdict::Compacted) {
        finalize(QString(kAiTurnTerminalFailed), m_overflow_failure);
        return;
    }
    m_resend_from_history = overflow;
    post(&AiTurnLoop::beginRound);
}

// ======================================================================
// Finalize: the one exit
// ======================================================================

void AiTurnLoop::finalize(const QString& terminal, const AiTurnFailure& failure) {
    if (m_finalized) {
        return;
    }
    m_finalized = true;
    m_state = AiTurnState::Finalizing;
    ++m_generation;  // nothing posted for this turn runs after this
    closeReply(nullptr);
    promoteSteering();
    const bool failed = terminal == kAiTurnTerminalFailed;
    AiTurnCompletedEvent completed{
        .turn_id = m_turn_id,
        .terminal = terminal,
        .reason = {},
        .error_kind = {},
        .duration_ms = m_clock.elapsed(),
    };
    if (failed && !failure.reason.isEmpty()) {
        completed.reason = failure.reason;
    }
    if (failed && failure.kind.has_value()) {
        completed.error_kind = QString(aiTurnErrorKindName(*failure.kind));
    }
    emitEvent(completed);
    emitEvent(AiSessionStatusEvent{.status = QString(kSessionIdle)});
    m_state = AiTurnState::Finished;
    Q_EMIT finished(AiTurnOutcome{
        .turn_id = m_turn_id,
        .terminal = terminal,
        .error_kind = failed ? failure.kind : std::nullopt,
        .reason = failure.reason,
        .settings = m_settings,
        .unrun_pre_round = std::exchange(m_unrun_pre_round, {}),
    });
}

/// Steering no request admitted becomes turns of their own, ahead of the queue (every exit).
void AiTurnLoop::promoteSteering() {
    const QList<AiQueuedMessage> promoted = m_deps.steering->promoteSteering(m_deps.new_id);
    for (const AiQueuedMessage& message : promoted) {
        emitEvent(AiUserMessageTurnChangedEvent{
            .user_message_id = message.user_message_id,
            .turn_id = message.turn_id,
        });
    }
}

}  // namespace sak::ai
