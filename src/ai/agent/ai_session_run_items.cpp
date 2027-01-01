// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_run_items.h"

#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/ai_subagent_runner.h"
#include "sak/logger.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

#include <utility>

namespace sak::ai {

namespace {

/// The sub-agent item's control states (the reference's words).
constexpr QLatin1StringView kSubagentRunning{"running"};
constexpr QLatin1StringView kSubagentClosed{"closed"};
/// The depth of every sub-agent: one level below the chat, never deeper (D-C19).
constexpr qint64 kSubagentDepth = 1;
constexpr QLatin1StringView kRunQuestionClosed{"the workflow step that asked it ended"};
constexpr QLatin1StringView kRunWithdrewQuestion{"the workflow closed this question"};

QJsonObject jsonObjectOf(const QString& text) {
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

AiTokenUsage itemUsage(const TokenUsage& usage) {
    return AiTokenUsage{
        .input_tokens = usage.input_tokens,
        .output_tokens = usage.output_tokens,
        .cached_tokens = usage.cached_input_tokens,
        .reasoning_tokens = usage.reasoning_tokens,
    };
}

/// What the transcript shows of a sub-agent's end: its summary, and an error kind unless it
/// finished (complete or degraded).
AiSubagentItemResult itemResult(const AiToolSettlement& settlement,
                                const AiSubagentResult& result) {
    const bool finished = settlement.kind == AiToolSettlementKind::Output &&
                          (result.status == AiSubagentStatus::Complete ||
                           result.status == AiSubagentStatus::Degraded);
    AiSubagentItemResult shown;
    shown.summary = result.summary.isEmpty() ? settlement.failure_reason : result.summary;
    if (!result.error_message.isEmpty()) {
        shown.text = result.error_message;
    }
    if (!finished) {
        shown.error_kind = settlement.kind == AiToolSettlementKind::Output
                               ? subagentStatusToString(result.status)
                               : aiToolSettlementItemStatus(settlement);
    }
    return shown;
}

}  // namespace

AiSessionRunItems::AiSessionRunItems(AiQuestionRegistry& questions,
                                     AiTodoState& todos,
                                     IdGenerator new_id)
    : m_questions(&questions), m_todos(&todos), m_new_id(std::move(new_id)) {}

void AiSessionRunItems::setEventSink(EventSink sink) {
    m_sink = std::move(sink);
}

void AiSessionRunItems::setAnswerRoute(AnswerRoute route) {
    m_answer = std::move(route);
}

void AiSessionRunItems::emitEvent(const AiAgentEvent& event) const {
    if (m_sink) {
        m_sink(event);
    }
}

bool AiSessionRunItems::refuse(const QString& call_id, const QString& what) {
    ++m_refused;
    sak::logWarning("AI chat refused a workflow run event for call '{}': {}",
                    call_id.toStdString(),
                    what.toStdString());
    return false;
}

// ======================================================================
// Calls: sub-agent items
// ======================================================================

void AiSessionRunItems::callStarted(const AiToolRunRequest& request) {
    const QString& call_id = request.call.call_id;
    m_open_calls.insert(call_id);
    if (request.call.name != kAiDelegateSubagentToolName) {
        return;
    }
    AiTranscriptItem item;
    item.item_id = m_new_id ? m_new_id() : QUuid::createUuid().toString(QUuid::WithoutBraces);
    item.kind = QString(kAiItemKindSubagent);
    item.status = QString(kAiItemStatusInProgress);
    item.turn_id = request.turn_id;
    item.objective =
        jsonObjectOf(request.call.arguments_json).value(QLatin1StringView("objective")).toString();
    item.subagent_id = call_id;
    item.depth = kSubagentDepth;
    item.control_status = QString(kSubagentRunning);
    m_subagents.insert(call_id, Subagent{.item = item});
    emitEvent(AiItemStartedEvent{.item = std::move(item)});
}

void AiSessionRunItems::callNote(const QString& call_id, const QString& text) {
    const auto found = m_subagents.find(call_id);
    if (found == m_subagents.end() || text.trimmed().isEmpty()) {
        return;
    }
    ++found->notes;
    found->item.fallback_text = text.trimmed();
    emitEvent(AiItemUpdatedEvent{.item = found->item});
}

void AiSessionRunItems::callSettled(const AiToolSettlement& settlement) {
    const QString& call_id = settlement.call.call_id;
    if (!m_open_calls.remove(call_id)) {
        return;
    }
    completeSubagent(settlement);
    (void)m_questions->withdrawOrigin(call_id, QString(kRunQuestionClosed));
    closeWorkflowsOf(settlement);
}

void AiSessionRunItems::completeSubagent(const AiToolSettlement& settlement) {
    const auto found = m_subagents.constFind(settlement.call.call_id);
    if (found == m_subagents.constEnd()) {
        return;
    }
    AiTranscriptItem item = found->item;
    m_subagents.erase(found);
    // An output is the sub-agent's result envelope; anything else carries only its reason.
    const AiSubagentResult result =
        AiSubagentResult::fromJson(jsonObjectOf(settlement.output.output));
    item.status = aiToolSettlementItemStatus(settlement);
    item.control_status = QString(kSubagentClosed);
    item.result = itemResult(settlement, result);
    item.usage = itemUsage(result.usage);
    if (settlement.duration_ms > 0) {
        item.duration_ms = settlement.duration_ms;
    }
    emitEvent(AiItemCompletedEvent{.item = std::move(item)});
}

void AiSessionRunItems::closeWorkflowsOf(const AiToolSettlement& settlement) {
    // A run waiting for the model's next step ends its call with an output: its item stays open.
    if (settlement.kind == AiToolSettlementKind::Output) {
        return;
    }
    QList<QString> closing;
    for (auto it = m_workflows.cbegin(); it != m_workflows.cend(); ++it) {
        if (it->call_id == settlement.call.call_id) {
            closing.append(it.key());
        }
    }
    for (const QString& item_id : std::as_const(closing)) {
        AiTranscriptItem item = m_workflows.take(item_id).item;
        item.status = aiToolSettlementItemStatus(settlement);
        if (!settlement.failure_reason.isEmpty()) {
            item.fallback_text = settlement.failure_reason;
        }
        emitEvent(AiItemCompletedEvent{.item = std::move(item)});
    }
}

// ======================================================================
// A workflow run's own events
// ======================================================================

bool AiSessionRunItems::postRunEvent(const QString& call_id, const AiAgentEvent& event) {
    if (!m_open_calls.contains(call_id)) {
        return refuse(call_id, QStringLiteral("no call with this id is open in this chat"));
    }
    if (const auto* started = std::get_if<AiItemStartedEvent>(&event)) {
        return startWorkflow(call_id, started->item);
    }
    if (const auto* updated = std::get_if<AiItemUpdatedEvent>(&event)) {
        return updateWorkflow(call_id, updated->item);
    }
    if (const auto* completed = std::get_if<AiItemCompletedEvent>(&event)) {
        return completeWorkflow(call_id, completed->item);
    }
    if (const auto* todos = std::get_if<AiTodoChangedEvent>(&event)) {
        return takeTodos(call_id, *todos);
    }
    if (const auto* notice = std::get_if<AiBackendNoticeEvent>(&event)) {
        return takeNotice(call_id, *notice);
    }
    if (const auto* requested = std::get_if<AiQuestionRequestedEvent>(&event)) {
        return askRunQuestion(call_id, *requested);
    }
    if (const auto* settled = std::get_if<AiQuestionSettledEvent>(&event)) {
        return withdrawRunQuestion(call_id, *settled);
    }
    return refuse(call_id,
                  QStringLiteral("a workflow run may not post %1").arg(aiAgentEventType(event)));
}

bool AiSessionRunItems::startWorkflow(const QString& call_id, const AiTranscriptItem& item) {
    if (item.kind != kAiItemKindWorkflow || !aiItemIsOpen(item) ||
        m_seen_workflow_items.contains(item.item_id) || item.item_id.isEmpty()) {
        return refuse(call_id,
                      QStringLiteral(
                          "a run's new item must be an open workflow item with a new id"));
    }
    m_seen_workflow_items.insert(item.item_id);
    m_workflows.insert(item.item_id, Workflow{.item = item, .call_id = call_id});
    emitEvent(AiItemStartedEvent{.item = item});
    return true;
}

bool AiSessionRunItems::updateWorkflow(const QString& call_id, const AiTranscriptItem& item) {
    const auto found = m_workflows.find(item.item_id);
    if (item.kind != kAiItemKindWorkflow || found == m_workflows.end()) {
        return refuse(call_id, QStringLiteral("a run may update only its own open workflow item"));
    }
    found->item = item;
    found->call_id = call_id;
    emitEvent(AiItemUpdatedEvent{.item = item});
    return true;
}

bool AiSessionRunItems::completeWorkflow(const QString& call_id, const AiTranscriptItem& item) {
    if (item.kind != kAiItemKindWorkflow || !m_workflows.contains(item.item_id) ||
        aiItemIsOpen(item)) {
        return refuse(call_id,
                      QStringLiteral("a run may complete only its own open workflow item, once"));
    }
    m_workflows.remove(item.item_id);
    emitEvent(AiItemCompletedEvent{.item = item});
    return true;
}

bool AiSessionRunItems::takeTodos(const QString& call_id, const AiTodoChangedEvent& changed) {
    const auto replaced = m_todos->replace(changed.items);
    if (!replaced) {
        return refuse(call_id, replaced.error());
    }
    emitEvent(*replaced);
    return true;
}

bool AiSessionRunItems::takeNotice(const QString& call_id, const AiBackendNoticeEvent& notice) {
    if (!aiIsKnownNoticeLevel(notice.level) || notice.text.trimmed().isEmpty()) {
        return refuse(call_id, QStringLiteral("a run's notice needs a known level and a text"));
    }
    emitEvent(notice);
    return true;
}

bool AiSessionRunItems::askRunQuestion(const QString& call_id,
                                       const AiQuestionRequestedEvent& requested) {
    if (!m_answer || !m_workflows.contains(requested.item_id)) {
        return refuse(call_id,
                      QStringLiteral("a run's question needs its open workflow item and a route "
                                     "back to the run"));
    }
    const auto asked = m_questions->ask(
        AiQuestionAsk{
            .item_id = requested.item_id,
            .turn_id = {},
            .questions = requested.questions,
            .origin = call_id,
            .user_input_id = requested.user_input_id,
        },
        [route = m_answer](const AiQuestionOutcome& outcome) {
            // A card the run or its call closed is not answered back; the run knows.
            if (outcome.end == AiQuestionEnd::Withdrawn) {
                return;
            }
            if (const auto given = route(outcome.settled); !given) {
                sak::logWarning("AI chat could not give a workflow run its answer to '{}': {}",
                                outcome.user_input_id.toStdString(),
                                given.error().toStdString());
            }
        });
    if (!asked) {
        return refuse(call_id, asked.error());
    }
    return true;
}

bool AiSessionRunItems::withdrawRunQuestion(const QString& call_id,
                                            const AiQuestionSettledEvent& settled) {
    // A run never answers a card: it may only close its own open one.
    if (settled.outcome != kAiQuestionOutcomeCancelled ||
        m_questions->openOrigin(settled.user_input_id) != call_id) {
        return refuse(call_id,
                      QStringLiteral("a run may only close its own open question, never answer "
                                     "one"));
    }
    return m_questions->withdraw(settled.user_input_id, QString(kRunWithdrewQuestion));
}

}  // namespace sak::ai
