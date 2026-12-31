// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_compaction.h"

#include "sak/ai/agent/ai_context_meter.h"
#include "sak/ai/agent/ai_turn_error.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/logger.h"

#include <QUuid>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kSessionRunning{"running"};
constexpr QLatin1StringView kSessionIdle{"idle"};

/// The words of the reference harness, for S.A.K.'s chat.
constexpr QLatin1StringView kCompactionDone{"Context compacted"};
constexpr QLatin1StringView kCompactionEmpty{
    "The summary was empty; the conversation is unchanged."};
constexpr QLatin1StringView kCompactionToolCall{
    "The summary requested a tool; the conversation is unchanged."};
constexpr QLatin1StringView kCompactionStopped{
    "Compaction stopped; the conversation is as it was."};
constexpr QLatin1StringView kAutoCompactionFailed{
    "Automatic compaction failed; continuing with the original context."};
constexpr QLatin1StringView kCompactionBusy{"A compaction is already running."};
constexpr QLatin1StringView kNoChatToCompact{"This chat has nothing to compact yet."};

QList<AiCompactTodo> compactTodos(const QList<AiTodoItem>& items) {
    QList<AiCompactTodo> todos;
    todos.reserve(items.size());
    for (const AiTodoItem& item : items) {
        todos.append(AiCompactTodo{.text = item.text, .status = item.status});
    }
    return todos;
}

}  // namespace

AiCompaction::AiCompaction(AiCompactionDeps deps, QObject* parent)
    : QObject(parent)
    , m_deps(std::move(deps))
    , m_history(m_deps.store ? std::make_unique<TurnHistoryStore>(m_deps.store) : nullptr) {
    Q_ASSERT(m_deps.model != nullptr && m_deps.base_request);
    connect(m_deps.model, &AiModelRequester::completed, this, &AiCompaction::onCompleted);
    connect(m_deps.model, &AiModelRequester::failed, this, &AiCompaction::onFailed);
}

AiCompaction::~AiCompaction() {
    if (m_run.has_value()) {
        // The host is going away: nothing more of this compaction runs or is reported.
        m_run.reset();
        m_deps.model->cancel();
    }
}

void AiCompaction::bindSession(AiCompactionSession session) {
    Q_ASSERT(session.cursor != nullptr && session.tokens != nullptr && session.emit_event);
    m_session = std::move(session);
}

QString AiCompaction::newId() const {
    return m_deps.new_id ? m_deps.new_id() : QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void AiCompaction::emitEvent(const AiAgentEvent& event) const {
    if (m_session.emit_event) {
        m_session.emit_event(event);
    }
}

// ======================================================================
// What the engine tells the stage
// ======================================================================

void AiCompaction::turnStarted(const QString& /*turn_id*/) {
    m_policy.newUserTask();
}

void AiCompaction::requestSent(const OpenAIResponseRequest& request) {
    m_last_request_tokens = aiEstimateRequestTokens(request);
    m_policy.noteRequest();
    if (m_deps.take_packed_tokens && m_session.tokens != nullptr) {
        m_session.tokens->packed_tokens_avoided += m_deps.take_packed_tokens();
    }
}

void AiCompaction::responseCompleted(const OpenAIResponseResult& result,
                                     const AiTurnSettings& settings) {
    m_last_context_tokens = aiContextTokensAfter(result.usage);
    emitContext(m_last_context_tokens, settings);
}

void AiCompaction::observe(const AiAgentEvent& event) {
    if (const auto* todos = std::get_if<AiTodoChangedEvent>(&event)) {
        m_todos = compactTodos(todos->items);
        m_policy.noteTodos(m_todos);
    }
}

void AiCompaction::beforeNextRound(const AiContextCheck& check, Done done) {
    Q_ASSERT(done);
    if (!check.overflow) {
        m_policy.noteToolWork();
    }
    const bool enabled = m_deps.auto_enabled ? m_deps.auto_enabled() : aiAutoCompactionEvaluated();
    QString error;
    const std::optional<QVector<TurnItem>> items = enabled && !isRunning() ? loadItems(&error)
                                                                           : std::nullopt;
    const std::optional<qint64> window = m_deps.window_tokens ? m_deps.window_tokens(check.settings)
                                                              : std::nullopt;
    if (!items.has_value() || !window.has_value()) {
        done(AiContextVerdict::Unchanged);
        return;
    }
    auto plan = aiPlanCompaction(*items, *window, m_todos);
    const auto decision = plan ? decideAutomatic(check, *plan) : std::nullopt;
    if (!decision.has_value()) {
        done(AiContextVerdict::Unchanged);
        return;
    }
    begin(Run{
        .automatic = true,
        .settings = check.settings,
        .turn_id = check.turn_id,
        .item_id = newId(),
        .items = *items,
        .plan = std::move(*plan),
        .decision = decision,
        .done = std::move(done),
    });
}

std::optional<AiAutoCompactDecision> AiCompaction::decideAutomatic(const AiContextCheck& check,
                                                                   const AiCompactionPlan& plan) {
    const qint64 window = m_deps.window_tokens(check.settings).value_or(0);
    // The previous summary's size, else the cap: what the next one is expected to cost.
    const qint64 previous = plan.is_update && !plan.history.isEmpty()
                                ? aiTurnItemTokens(plan.history.first())
                                : plan.summary_budget_tokens;
    const qint64 summary = m_policy.summaryTokens().value_or(previous);
    const qint64 context = std::max(m_last_request_tokens, m_last_context_tokens);
    return m_policy.decide(
        AiAutoCompactInput{
            .context_tokens = context,
            .window_tokens = window,
            .removable_tokens = plan.removable_tokens,
            .summary_tokens = summary,
            .summary_input_tokens = context,
            .summary_output_tokens = std::min(plan.summary_budget_tokens, summary),
            .summary_requests = kAiAutoCompactionSummaryRequests,
            .cached_tokens = 0,
            .price = m_deps.price_card ? m_deps.price_card(check.settings) : std::nullopt,
        },
        check.overflow);
}

// ======================================================================
// The user's compaction and recall
// ======================================================================

std::expected<void, QString> AiCompaction::compact(const AiTurnSettings& settings, Done done) {
    Q_ASSERT(done);
    if (isRunning()) {
        return std::unexpected(QString(kCompactionBusy));
    }
    QString error;
    const std::optional<QVector<TurnItem>> items = loadItems(&error);
    if (!items.has_value()) {
        return std::unexpected(error);
    }
    const std::optional<qint64> window = m_deps.window_tokens ? m_deps.window_tokens(settings)
                                                              : std::nullopt;
    auto plan = aiPlanCompaction(*items, window.value_or(0), m_todos);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    emitEvent(AiSessionStatusEvent{.status = QString(kSessionRunning)});
    begin(Run{
        .automatic = false,
        .settings = settings,
        .turn_id = QString(),
        .item_id = newId(),
        .items = *items,
        .plan = std::move(*plan),
        .decision = std::nullopt,
        .done = std::move(done),
    });
    return {};
}

AiRecallOutcome AiCompaction::recall(const QString& arguments_json) const {
    QString error;
    const std::optional<QVector<TurnItem>> items = loadItems(&error);
    return aiRecallOutput(aiCompactedTurnItems(items.value_or(QVector<TurnItem>{})),
                          arguments_json);
}

std::optional<QVector<TurnItem>> AiCompaction::loadItems(QString* error) const {
    const QString session = m_deps.store ? m_deps.store->currentSessionId().trimmed() : QString();
    if (!m_history || session.isEmpty()) {
        *error = QString(kNoChatToCompact);
        return std::nullopt;
    }
    return m_history->load(session, error);
}

// ======================================================================
// One compaction
// ======================================================================

void AiCompaction::begin(Run run) {
    m_run = std::move(run);
    AiTranscriptItem item;
    item.item_id = m_run->item_id;
    item.kind = QString(kAiItemKindCompaction);
    item.status = QString(kAiItemStatusInProgress);
    if (!m_run->turn_id.isEmpty()) {
        item.turn_id = m_run->turn_id;
    }
    emitEvent(AiItemStartedEvent{.item = item});
    const auto request = summaryRequest(*m_run);
    if (!request) {
        fail(request.error());
        return;
    }
    m_deps.model->start(*request);
}

std::expected<OpenAIResponseRequest, QString> AiCompaction::summaryRequest(const Run& run) const {
    std::expected<OpenAIResponseRequest, QString> request = m_deps.base_request(run.settings);
    if (!request) {
        return request;
    }
    // The history exactly as the next request would carry it (compacted, packed), never a chain.
    request->history = aiProjectHistory(run.items, request->vendor_id, request->model).history;
    request->previous_response_id.clear();
    request->function_outputs.clear();
    request->input = run.plan.prompt;
    request->enable_local_tools = false;
    request->enable_web_search = false;
    request->max_output_tokens = static_cast<int>(run.plan.summary_budget_tokens);
    request->accept_output_limited = false;
    return request;
}

void AiCompaction::onCompleted(const OpenAIResponseResult& result) {
    if (!m_run.has_value()) {
        return;
    }
    const Run& run = *m_run;
    if (!result.function_calls.isEmpty()) {
        fail(QString(kCompactionToolCall));
        return;
    }
    if (result.output_text.trimmed().isEmpty()) {
        fail(QString(kCompactionEmpty));
        return;
    }
    if (const auto committed = commit(run, result.output_text); !committed) {
        fail(committed.error());
        return;
    }
    succeed(run, result);
}

void AiCompaction::onFailed(const ModelRequestFailure& failure) {
    if (!m_run.has_value()) {
        return;
    }
    fail(aiTurnFailureFor(failure).reason);
}

std::expected<void, QString> AiCompaction::commit(const Run& run, const QString& summary) {
    QVector<TurnItem> records{aiCompactionRecord(run.plan, summary)};
    if (run.automatic) {
        records.append(aiAutoCompactionFollowupItem(run.turn_id, m_todos));
    }
    QString error;
    if (!m_history || !m_history->append(records, &error)) {
        return std::unexpected(
            QStringLiteral("The summary could not be saved, so the conversation is unchanged: %1")
                .arg(error));
    }
    return {};
}

/// @p run is the running compaction's; finish() ends it, so nothing reads @p run after that.
void AiCompaction::succeed(const Run& run, const OpenAIResponseResult& result) {
    const qint64 summary_tokens =
        aiTurnItemTokens(aiCompactionRecord(run.plan, result.output_text));
    if (run.decision.has_value()) {
        m_policy.succeeded(*run.decision, summary_tokens);
    } else {
        m_policy.noteSummary(summary_tokens);
    }
    // The summary stands for the chain a vendor kept; outputs not yet sent are in the history.
    m_session.cursor->previous_response_id.clear();
    m_session.cursor->unsent_outputs.clear();
    addUsage(result.usage, run.settings.selection.model_id);
    const AiTurnSettings settings = run.settings;
    finish(QString(kAiItemStatusCompleted), QString(), AiContextVerdict::Compacted);
    m_last_request_tokens = nextRequestEstimate(settings);
    m_last_context_tokens = 0;
    emitContext(m_last_request_tokens, settings);
}

void AiCompaction::fail(const QString& reason) {
    const bool automatic = m_run.has_value() && m_run->automatic;
    if (automatic) {
        m_policy.failed();
    }
    sak::logWarning("AI chat compaction failed: {}", reason.toStdString());
    finish(QString(kAiItemStatusFailed), reason, AiContextVerdict::Unchanged);
    if (automatic) {
        emitEvent(AiBackendNoticeEvent{
            .level = QString(kAiNoticeLevelWarning),
            .text = QString(kAutoCompactionFailed),
        });
    }
}

void AiCompaction::stop() {
    if (!m_run.has_value()) {
        return;
    }
    m_deps.model->cancel();
    if (m_run->automatic) {
        m_policy.failed();
    }
    finish(QString(kAiItemStatusCancelled), QString(kCompactionStopped), AiContextVerdict::Stopped);
}

/// Closes the run's row, ends the user's compaction's status, and reports @p verdict once.
void AiCompaction::finish(const QString& status, const QString& failure, AiContextVerdict verdict) {
    if (!m_run.has_value()) {
        return;
    }
    const Run run = std::move(*m_run);
    m_run.reset();
    AiTranscriptItem item;
    item.item_id = run.item_id;
    item.kind = QString(kAiItemKindCompaction);
    item.status = status;
    if (!run.turn_id.isEmpty()) {
        item.turn_id = run.turn_id;
    }
    if (status == kAiItemStatusCompleted) {
        item.fallback_text = QString(kCompactionDone);
    } else {
        item.failure_reason = failure;
    }
    emitEvent(AiItemCompletedEvent{.item = item});
    if (!run.automatic) {
        emitEvent(AiSessionStatusEvent{.status = QString(kSessionIdle)});
    }
    run.done(verdict);
}

void AiCompaction::addUsage(const TokenUsage& usage, const QString& model_id) {
    AiTokenTotals& totals = *m_session.tokens;
    totals.input_tokens += usage.input_tokens;
    totals.output_tokens += usage.output_tokens;
    totals.cached_tokens += usage.cached_input_tokens;
    totals.reasoning_tokens += usage.reasoning_tokens;
    emitEvent(AiTokenUsageEvent{
        .input_tokens = totals.input_tokens,
        .output_tokens = totals.output_tokens,
        .cached_tokens = totals.cached_tokens,
        .reasoning_tokens = totals.reasoning_tokens,
        .model_id = model_id,
        .packed_tokens_avoided = {},
    });
}

void AiCompaction::emitContext(qint64 used_tokens, const AiTurnSettings& settings) {
    const std::optional<qint64> window = m_deps.window_tokens ? m_deps.window_tokens(settings)
                                                              : std::nullopt;
    if (const auto event = aiContextUsage(used_tokens, window); event.has_value()) {
        emitEvent(*event);
    }
}

qint64 AiCompaction::nextRequestEstimate(const AiTurnSettings& settings) const {
    std::expected<OpenAIResponseRequest, QString> request = m_deps.base_request(settings);
    QString error;
    const std::optional<QVector<TurnItem>> items = loadItems(&error);
    if (!request || !items.has_value()) {
        return 0;
    }
    request->history = aiProjectHistory(*items, request->vendor_id, request->model).history;
    return aiEstimateRequestTokens(*request);
}

}  // namespace sak::ai
