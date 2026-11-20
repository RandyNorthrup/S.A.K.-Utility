// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_question_registry.h"
#include "sak/ai/agent/ai_todo_state.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QHash>
#include <QSet>
#include <QString>

#include <expected>
#include <functional>

/// @file ai_session_run_items.h
/// @brief A chat's workflow runs and sub-agents as transcript items (phase H5), folded from what
/// the tool families report while their call is open:
///   - A workflow run (H3's run_workflow and flow_step calls) posts its own events through
///     IAiChatRunEvents: its item of kind "workflow" (started, updated, completed), its checklist
///     (todoChanged, through the chat's AiTodoState), notices, and questions (cards in the chat's
///     AiQuestionRegistry, answered back to the run). Only those kinds, only for a call this chat
///     has open, and only the run's own items are taken; anything else is refused, logged and
///     counted (refusedEvents()), never shown. A run may close its own open card (a questionSettled
///     with outcome "cancelled"); it never answers one.
///   - A sub-agent (H3's delegate_subagent call) is shown as an item of kind "subagent": started
///     when the call starts, updated with each progress note of the call, and completed with its
///     result (AiSubagentItemResult) when the call settles.
/// Every item that starts here completes exactly once: a sub-agent item when its call settles
/// (every accepted call settles, H3's contract), and a workflow item when the run completes it or,
/// if the run left it open, when the call it was last started or updated under settles as an
/// error, cancelled or interrupted. A run that waits for the model's next step ends its call with
/// an output, and its item stays open across calls until the run ends.
/// A run's question card belongs to the run's open workflow item and to the call it was asked
/// under: the call settling closes the card.
/// Thread: the GUI thread. The event sink is the chat session's, which folds every event first.

namespace sak::ai {

/// The sub-agent tool whose calls are shown as subagent items.
inline constexpr QLatin1StringView kAiDelegateSubagentToolName{"delegate_subagent"};

class AiSessionRunItems {
public:
    using EventSink = std::function<void(const AiAgentEvent& event)>;
    using IdGenerator = std::function<QString()>;
    /// Gives a card's answer back to the run that asked it (IFlowChatRuns::answerQuestion).
    using AnswerRoute =
        std::function<std::expected<void, QString>(const AiQuestionSettledEvent& settled)>;

    /// @p questions and @p todos are the chat's own and outlive this object.
    AiSessionRunItems(AiQuestionRegistry& questions, AiTodoState& todos, IdGenerator new_id);

    void setEventSink(EventSink sink);
    /// Where card answers for workflow runs go; empty: a run's question is refused.
    void setAnswerRoute(AnswerRoute route);

    /// A call of this chat began on the inner runner (the decorator calls this for every call).
    void callStarted(const AiToolRunRequest& request);
    /// A progress note of a running call (the runner's noteReported).
    void callNote(const QString& call_id, const QString& text);
    /// The call settled: its sub-agent item completes, its open cards close, and a workflow item
    /// last updated under it closes when the call did not end with an output.
    void callSettled(const AiToolSettlement& settlement);

    /// One event a workflow run posted while @p call_id is open. False when it was refused.
    bool postRunEvent(const QString& call_id, const AiAgentEvent& event);

    [[nodiscard]] qsizetype refusedEvents() const noexcept { return m_refused; }
    [[nodiscard]] qsizetype openItems() const noexcept {
        return m_subagents.size() + m_workflows.size();
    }

private:
    struct Subagent {
        AiTranscriptItem item;
        qint64 notes{0};
    };
    struct Workflow {
        AiTranscriptItem item;
        /// The call it was last started or updated under.
        QString call_id;
    };

    void emitEvent(const AiAgentEvent& event) const;
    [[nodiscard]] bool refuse(const QString& call_id, const QString& what);
    [[nodiscard]] bool startWorkflow(const QString& call_id, const AiTranscriptItem& item);
    [[nodiscard]] bool updateWorkflow(const QString& call_id, const AiTranscriptItem& item);
    [[nodiscard]] bool completeWorkflow(const QString& call_id, const AiTranscriptItem& item);
    [[nodiscard]] bool takeTodos(const QString& call_id, const AiTodoChangedEvent& changed);
    [[nodiscard]] bool takeNotice(const QString& call_id, const AiBackendNoticeEvent& notice);
    [[nodiscard]] bool askRunQuestion(const QString& call_id,
                                      const AiQuestionRequestedEvent& requested);
    [[nodiscard]] bool withdrawRunQuestion(const QString& call_id,
                                           const AiQuestionSettledEvent& settled);
    void completeSubagent(const AiToolSettlement& settlement);
    void closeWorkflowsOf(const AiToolSettlement& settlement);

    /// The chat's own; never null (the constructor takes references).
    AiQuestionRegistry* m_questions;
    AiTodoState* m_todos;
    IdGenerator m_new_id;
    EventSink m_sink;
    AnswerRoute m_answer;
    /// Calls of this chat in flight on the inner runner.
    QSet<QString> m_open_calls;
    /// Sub-agent items by their call id.
    QHash<QString, Subagent> m_subagents;
    /// Open workflow items by item id.
    QHash<QString, Workflow> m_workflows;
    /// Every workflow item id a run started here, open or closed: an id is never reused.
    QSet<QString> m_seen_workflow_items;
    qsizetype m_refused{0};
};

}  // namespace sak::ai
