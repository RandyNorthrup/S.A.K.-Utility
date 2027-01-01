// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_tool_runner.h"

#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_question_rules.h"

#include <QJsonObject>

#include <utility>

namespace sak::ai {

namespace {

/// The card's subject kind on an approval card (never shown: these tools are always allowed).
constexpr QLatin1StringView kSessionToolSubject{"tool"};

/// recall_output without the chat's history to read from.
constexpr QLatin1StringView kRecallUnavailable{"Recall is not available."};

QString noInnerRunnerRefusal(const QString& tool_name) {
    return QStringLiteral("this chat has no tool runner for %1").arg(tool_name);
}

/// The reason a question's arguments, or a task list's, cannot be used, or that nothing can be
/// recalled; empty when they can. recall_output's arguments are read by the recall itself.
QString sessionToolRefusal(const OpenAIFunctionCall& call, bool can_recall) {
    if (call.name == kAiRecallOutputToolName) {
        return can_recall ? QString() : QString(kRecallUnavailable);
    }
    if (call.name == kAiAskUserToolName) {
        const auto questions = aiParseAskUserArguments(call.arguments_json);
        return questions ? QString() : questions.error();
    }
    const auto items = aiParseTodoWriteArguments(call.arguments_json);
    return items ? QString() : items.error();
}

AiToolSettlement baseSettlement(const AiToolRunRequest& request) {
    AiToolSettlement settlement;
    settlement.call = request.call;
    settlement.item_id = request.item_id;
    settlement.turn_id = request.turn_id;
    settlement.started = true;
    return settlement;
}

/// A clean Output: the model reads @p text, and the row shows it.
AiToolSettlement outputSettlement(const AiToolRunRequest& request, const QString& text) {
    AiToolSettlement settlement = baseSettlement(request);
    settlement.kind = AiToolSettlementKind::Output;
    settlement.output.call_id = request.call.call_id;
    settlement.output.output = text;
    settlement.visible_output = text;
    return settlement;
}

/// A card closed by its asker while the call ran (Stop): Interrupted, with the reason.
AiToolSettlement interruptedSettlement(const AiToolRunRequest& request, const QString& reason) {
    AiToolSettlement settlement = baseSettlement(request);
    settlement.kind = AiToolSettlementKind::Interrupted;
    settlement.output =
        aiToolErrorOutput(request.call, reason, QJsonObject{{QStringLiteral("interrupted"), true}});
    settlement.failure_reason = reason;
    return settlement;
}

/// What the model reads for a card the user settled.
QString questionResultText(const AiQuestionOutcome& outcome) {
    switch (outcome.end) {
    case AiQuestionEnd::Answered:
        return aiQuestionAnsweredText(outcome.answers);
    case AiQuestionEnd::Clarified:
        return aiQuestionClarifiedText(outcome.clarification);
    case AiQuestionEnd::Deferred:
        return aiQuestionDeferralText(outcome.user_input_id);
    case AiQuestionEnd::Declined:
    case AiQuestionEnd::Withdrawn:
        break;
    }
    return aiQuestionDeclinedText();
}

}  // namespace

AiSessionToolRunner::AiSessionToolRunner(AiSessionToolRunnerDeps deps, QObject* parent)
    : IAiToolRunner(parent)
    , m_deps(std::move(deps))
    , m_questions(m_deps.new_id, m_deps.question_clock)
    , m_items(m_questions, m_todos, m_deps.new_id) {
    m_questions.setEventSink([this](const AiAgentEvent& event) { emitEvent(event); });
    m_items.setEventSink([this](const AiAgentEvent& event) { emitEvent(event); });
    if (m_deps.inner != nullptr) {
        connect(m_deps.inner, &IAiToolRunner::settled, this, &AiSessionToolRunner::onInnerSettled);
        connect(
            m_deps.inner, &IAiToolRunner::outputDelta, this, &AiSessionToolRunner::onInnerOutput);
        connect(
            m_deps.inner, &IAiToolRunner::noteReported, this, &AiSessionToolRunner::onInnerNote);
    }
}

AiSessionToolRunner::~AiSessionToolRunner() {
    // The owner cancels every call and waits for idle() first (the runner contract); nothing is
    // reported from here.
    m_sink = {};
}

void AiSessionToolRunner::setEventSink(EventSink sink) {
    m_sink = std::move(sink);
}

void AiSessionToolRunner::emitEvent(const AiAgentEvent& event) const {
    if (m_sink) {
        m_sink(event);
    }
}

bool AiSessionToolRunner::isSessionTool(const QString& tool_name) {
    return tool_name == kAiAskUserToolName || tool_name == kAiTodoWriteToolName ||
           tool_name == kAiRecallOutputToolName;
}

// ======================================================================
// Preparing
// ======================================================================

AiToolPreparation AiSessionToolRunner::prepare(const OpenAIFunctionCall& call,
                                               const AiToolCallContext& context) const {
    if (!isSessionTool(call.name)) {
        if (m_deps.inner == nullptr) {
            AiToolPreparation refused;
            refused.refusal = noInnerRunnerRefusal(call.name);
            return refused;
        }
        return m_deps.inner->prepare(call, context);
    }
    // Read-class, allowed by policy, no lease, nothing to elevate: the judge allows it in every
    // mode (Unattended once its confirmation is given) and never shows a card for it.
    AiToolPreparation preparation;
    preparation.refusal = sessionToolRefusal(call, static_cast<bool>(m_deps.recall));
    preparation.query.tool_name = call.name;
    preparation.query.tool_class = AiToolClass::Read;
    preparation.query.policy_decision.allowed = true;
    preparation.subject.kind = QString(kSessionToolSubject);
    preparation.subject.tool_name = call.name;
    preparation.mutating = false;
    preparation.parallel_read = false;
    return preparation;
}

// ======================================================================
// Running
// ======================================================================

void AiSessionToolRunner::start(const AiToolRunRequest& request) {
    if (request.call.name == kAiAskUserToolName) {
        startAskUser(request);
        return;
    }
    if (request.call.name == kAiTodoWriteToolName) {
        startTodoWrite(request);
        return;
    }
    if (request.call.name == kAiRecallOutputToolName) {
        startRecall(request);
        return;
    }
    startInner(request);
}

void AiSessionToolRunner::startAskUser(const AiToolRunRequest& request) {
    const auto questions = aiParseAskUserArguments(request.call.arguments_json);
    if (!questions) {
        settle(aiToolRefusedSettlement(request, questions.error()));
        return;
    }
    const QString call_id = request.call.call_id;
    m_asking.insert(call_id, Asking{})->timer.start();
    const auto asked = m_questions.ask(
        AiQuestionAsk{
            .item_id = request.item_id,
            .turn_id = request.turn_id.value_or(QString()),
            .questions = *questions,
            .origin = call_id,
            .user_input_id = {},
            .deferrable = true,
        },
        [this, request](const AiQuestionOutcome& outcome) { onQuestionSettled(request, outcome); });
    if (!asked) {
        m_asking.remove(call_id);
        settle(aiToolRefusedSettlement(request, asked.error()));
    }
}

void AiSessionToolRunner::onQuestionSettled(const AiToolRunRequest& request,
                                            const AiQuestionOutcome& outcome) {
    const QString call_id = request.call.call_id;
    const Asking asking = m_asking.take(call_id);
    AiToolSettlement settlement = outcome.end == AiQuestionEnd::Withdrawn
                                      ? interruptedSettlement(request, outcome.reason)
                                      : outputSettlement(request, questionResultText(outcome));
    settlement.duration_ms = asking.timer.isValid() ? asking.timer.elapsed() : 0;
    settle(std::move(settlement));
}

void AiSessionToolRunner::startTodoWrite(const AiToolRunRequest& request) {
    const auto items = aiParseTodoWriteArguments(request.call.arguments_json);
    if (!items) {
        settle(aiToolRefusedSettlement(request, items.error()));
        return;
    }
    const auto changed = m_todos.replace(*items);
    if (!changed) {
        settle(aiToolRefusedSettlement(request, changed.error()));
        return;
    }
    // The list the user sees changes before the model is told it did.
    emitEvent(*changed);
    settle(outputSettlement(request, aiTodoWriteSummary(changed->items.size())));
}

void AiSessionToolRunner::startRecall(const AiToolRunRequest& request) {
    if (!m_deps.recall) {
        settle(aiToolRefusedSettlement(request, QString(kRecallUnavailable)));
        return;
    }
    QElapsedTimer timer;
    timer.start();
    const AiRecallOutcome outcome = m_deps.recall(request.call.arguments_json);
    // The recall already framed the page as untrusted tool data (a fresh marker each time): the
    // model gets it verbatim as this call's output, never as host text and never framed twice.
    AiToolSettlement settlement = baseSettlement(request);
    settlement.kind = AiToolSettlementKind::Output;
    settlement.output.call_id = request.call.call_id;
    settlement.output.output = outcome.output;
    settlement.visible_output = outcome.visible_output;
    settlement.failure_reason = outcome.failure_reason;
    settlement.tool_reported_failure = !outcome.ok();
    settlement.duration_ms = timer.elapsed();
    settle(std::move(settlement));
}

void AiSessionToolRunner::startInner(const AiToolRunRequest& request) {
    if (m_deps.inner == nullptr) {
        settle(aiToolRefusedSettlement(request, noInnerRunnerRefusal(request.call.name)));
        return;
    }
    const auto accepted = m_deps.inner->run(request);
    if (!accepted) {
        // Accepted here, refused there (the shared runner is full, or knows the id): settled here,
        // so the call still gets its one output.
        settle(aiToolRefusedSettlement(request, aiToolRunRefusalText(accepted.error())));
        return;
    }
    m_inner_calls.insert(request.call.call_id);
    m_items.callStarted(request);
}

void AiSessionToolRunner::onInnerSettled(const AiToolSettlement& settlement) {
    if (!m_inner_calls.remove(settlement.call.call_id)) {
        return;  // a call of another caller of the shared runner
    }
    // Its sub-agent or workflow item and its cards close first, then its row.
    m_items.callSettled(settlement);
    settle(settlement);
}

void AiSessionToolRunner::onInnerNote(const QString& call_id, const QString& text) {
    if (m_inner_calls.contains(call_id)) {
        m_items.callNote(call_id, text);
    }
}

void AiSessionToolRunner::onInnerOutput(const QString& call_id, const QString& text) {
    if (m_inner_calls.contains(call_id)) {
        Q_EMIT outputDelta(call_id, text);
    }
}

// ======================================================================
// Stopping
// ======================================================================

bool AiSessionToolRunner::cancel(const QString& call_id, const QString& reason) {
    const auto asking = m_asking.constFind(call_id);
    if (asking != m_asking.constEnd()) {
        // Its ask is withdrawn first (the card's questionSettled when it was the card's last ask),
        // then the call settles Interrupted. Another call waiting on the same card keeps it.
        return m_questions.withdrawOrigin(call_id, reason) > 0;
    }
    if (m_inner_calls.contains(call_id) && m_deps.inner != nullptr) {
        return m_deps.inner->cancel(call_id, reason);
    }
    return false;
}

qsizetype AiSessionToolRunner::cancelAll(const QString& reason) {
    // Only this chat's calls: the inner runner is shared, so its cancelAll() is never called.
    QList<QString> call_ids = m_asking.keys();
    call_ids.append(m_inner_calls.values());
    qsizetype stopped = 0;
    for (const QString& call_id : std::as_const(call_ids)) {
        stopped += cancel(call_id, reason) ? 1 : 0;
    }
    return stopped;
}

}  // namespace sak::ai
