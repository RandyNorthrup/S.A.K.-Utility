// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_compaction_history.h"
#include "sak/ai/agent/ai_compaction_policy.h"
#include "sak/ai/agent/ai_context_stage.h"
#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/agent/ai_observation_pack.h"
#include "sak/ai/agent/ai_turn_loop.h"
#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_turn_history.h"

#include <QObject>
#include <QString>

#include <expected>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_compaction.h
/// @brief One chat's context stage (docs/AI_HARNESS_PORT_PLAN.md H7): the user's compaction
/// (/compact, the meter), automatic compaction behind the latch (F1), the context meter's events,
/// and recall_output's reads, as the reference harness has them.
///
/// A compaction sends ONE summary request through the session's own model requester (so
/// ChatSpendLedger checks it like any request): the chat's instructions, its history as the next
/// request would send it (compacted and packed), the summary prompt as the input, no tools, and an
/// output cap of aiCompactionSummaryBudget(window). A reply with a tool call, or with no text,
/// leaves the conversation unchanged. A summary is committed as one turns.jsonl record
/// (aiCompactionRecord); the chain a vendor keeps (previous_response_id) is dropped, so the next
/// request starts again from the summary and the kept turns, and outputs not yet sent are already
/// in that history. The transcript shows a compaction row ("Context compacted"); the meter then
/// reads the estimate of the shorter request until a vendor counts it.
///
///   - The event a compaction finished with is its row's itemCompleted (kind "compaction", status
///     completed), emitted through the session once the chain is dropped and the totals are
///     counted: a session observer that keeps the cursor (H6's item log) snapshots it on that
///     event. For the user's compaction a sessionStatus idle follows it.
///   - The user's compaction runs like a turn: sessionStatus running, then idle; Stop ends it and
///     leaves the conversation as it was. It is refused while a turn runs and when nothing was said
///     since the last one.
///   - Automatic compaction runs only when aiAutoCompactionEvaluated() (or the evaluation's own
///     switch) says so, inside the running turn at its settled boundary or after an overflow,
///     when AiAutoCompactPolicy decides it pays (or the window is nearly full, or overflowed). It
///     leaves the follow-up note with the host's todo list after its record. A failure says so in a
///     notice and the turn goes on with the context it had.

namespace sak::ai {

class ConversationStore;

struct AiCompactionDeps {
    AiModelRequester* model{nullptr};
    /// The chat's store (turns.jsonl); null: nothing to compact, nothing to recall.
    std::shared_ptr<ConversationStore> store;
    /// The chat's request for @p settings with no conversation in it (route, effort, instructions,
    /// untrusted context, safety and cache keys): the composer's own, so both build it one way.
    std::function<std::expected<OpenAIResponseRequest, QString>(const AiTurnSettings& settings)>
        base_request;
    /// The model's context window in tokens; empty when unknown.
    std::function<std::optional<qint64>(const AiTurnSettings& settings)> window_tokens;
    /// The model's prices; empty for an unpriced model.
    std::function<std::optional<ModelPriceCard>(const AiTurnSettings& settings)> price_card;
    /// Whether automatic compaction runs; empty: aiAutoCompactionEvaluated() (the latch).
    std::function<bool()> auto_enabled;
    /// Ids for compaction rows; empty: UUIDs.
    std::function<QString()> new_id;
    /// The packing ledger's tokens left out since it was last asked (the composer's); empty: none.
    std::function<qint64()> take_packed_tokens;
};

/// What the session hands the stage when it is built: the chain and the totals a compaction
/// changes, and where the stage's events go (the session folds them like its own).
struct AiCompactionSession {
    AiTurnCursor* cursor{nullptr};
    AiTokenTotals* tokens{nullptr};
    std::function<void(const AiAgentEvent&)> emit_event;
};

class AiCompaction final
    : public QObject
    , public IAiContextStage {
    Q_OBJECT

public:
    /// Every pointer in @p deps must outlive this; model and base_request are required.
    /// The session binds itself (bindSession) before anything else is called.
    explicit AiCompaction(AiCompactionDeps deps, QObject* parent = nullptr);
    ~AiCompaction() override;
    AiCompaction(const AiCompaction&) = delete;
    AiCompaction& operator=(const AiCompaction&) = delete;
    AiCompaction(AiCompaction&&) = delete;
    AiCompaction& operator=(AiCompaction&&) = delete;

    /// The user's compaction under @p settings; @p done comes once (Compacted, Unchanged or
    /// Stopped). Refused at once, with the reason, while one runs or when there is nothing to
    /// compact.
    /// Called once, by the session that owns the chain and the totals.
    void bindSession(AiCompactionSession session);
    [[nodiscard]] std::expected<void, QString> compact(const AiTurnSettings& settings, Done done);
    [[nodiscard]] bool isRunning() const noexcept { return m_run.has_value(); }
    /// recall_output for @p arguments_json against the chat's history as compacted.
    [[nodiscard]] AiRecallOutcome recall(const QString& arguments_json) const;
    [[nodiscard]] const AiAutoCompactPolicy& policy() const noexcept { return m_policy; }

    void turnStarted(const QString& turn_id) override;
    void requestSent(const OpenAIResponseRequest& request) override;
    void responseCompleted(const OpenAIResponseResult& result,
                           const AiTurnSettings& settings) override;
    void beforeNextRound(const AiContextCheck& check, Done done) override;
    void stop() override;
    void observe(const AiAgentEvent& event) override;

private:
    struct Run {
        bool automatic{false};
        AiTurnSettings settings;
        QString turn_id;
        QString item_id;
        /// The history as turns.jsonl held it when the compaction began.
        QVector<TurnItem> items;
        AiCompactionPlan plan;
        std::optional<AiAutoCompactDecision> decision;
        Done done;
    };

    [[nodiscard]] std::optional<QVector<TurnItem>> loadItems(QString* error) const;
    [[nodiscard]] std::optional<AiAutoCompactDecision> decideAutomatic(
        const AiContextCheck& check, const AiCompactionPlan& plan);
    void begin(Run run);
    [[nodiscard]] std::expected<OpenAIResponseRequest, QString> summaryRequest(
        const Run& run) const;
    void onCompleted(const sak::ai::OpenAIResponseResult& result);
    void onFailed(const sak::ai::ModelRequestFailure& failure);
    [[nodiscard]] std::expected<void, QString> commit(const Run& run, const QString& summary);
    void succeed(const Run& run, const OpenAIResponseResult& result);
    void fail(const QString& reason);
    void finish(const QString& status, const QString& failure, AiContextVerdict verdict);
    void addUsage(const TokenUsage& usage, const QString& model_id);
    void emitContext(qint64 used_tokens, const AiTurnSettings& settings);
    [[nodiscard]] qint64 nextRequestEstimate(const AiTurnSettings& settings) const;

    [[nodiscard]] QString newId() const;
    void emitEvent(const AiAgentEvent& event) const;

    AiCompactionDeps m_deps;
    AiCompactionSession m_session;
    std::unique_ptr<TurnHistoryStore> m_history;
    AiAutoCompactPolicy m_policy;
    QList<AiCompactTodo> m_todos;
    qint64 m_last_request_tokens{0};
    qint64 m_last_context_tokens{0};
    std::optional<Run> m_run;
};

}  // namespace sak::ai
