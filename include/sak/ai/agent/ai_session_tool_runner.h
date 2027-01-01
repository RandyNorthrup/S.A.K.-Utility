// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_observation_pack.h"
#include "sak/ai/agent/ai_question_registry.h"
#include "sak/ai/agent/ai_session_run_items.h"
#include "sak/ai/agent/ai_todo_state.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

/// @file ai_session_tool_runner.h
/// @brief One chat's tool runner (phase H5): the product runner (H3's makeProductToolRunner)
/// with the session's own tools in front of it. The turn engine's scheduler judges and settles
/// every call through this runner exactly as through any other (H3's contract, which this class
/// keeps through its base): ask_user and todo_write are answered here, everything else is handed
/// to the inner runner unchanged.
///
///   - ask_user shows a question card through the chat's AiQuestionRegistry and settles when the
///     card does: answered, explained or declined by the user (an Output the model reads), or
///     closed by Stop (Interrupted, after its questionSettled). Nothing waits; the call stays in
///     flight while the card is open.
///   - todo_write replaces the chat's task list (AiTodoState) and emits todoChanged before the call
///     settles, so the list the user sees always matches what the model was told.
/// Both run nothing on the PC: they are read-class, never mutating, never hold a lease, never
/// reach the inner runner, and are allowed in every access mode. Each runs alone (not beside other
/// reads), as an approval card stops the calls after it.
///
/// Thread: the GUI thread, like every IAiToolRunner. The owner clears the event sink before the
/// session it feeds goes away, and calls cancelAll() and waits for idle() before destroying this.

namespace sak::ai {

struct AiSessionToolRunnerDeps {
    /// The product runner every other tool goes to. Not owned; it must outlive this runner. Null:
    /// every other tool is refused at prepare().
    IAiToolRunner* inner{nullptr};
    /// Ids for question cards; empty: UUIDs.
    std::function<QString()> new_id;
    /// The question cards' clock (their deadlines); empty: the real one.
    AiQuestionClock question_clock;
    /// H7's recall_output (the chat's AiCompaction::recall), given the call's arguments. Its output
    /// is already framed as untrusted tool data and goes to the model verbatim. Empty:
    /// recall_output is refused.
    std::function<AiRecallOutcome(const QString& arguments_json)> recall;
};

class AiSessionToolRunner final : public IAiToolRunner {
    Q_OBJECT

public:
    using EventSink = std::function<void(const AiAgentEvent& event)>;

    explicit AiSessionToolRunner(AiSessionToolRunnerDeps deps, QObject* parent = nullptr);
    ~AiSessionToolRunner() override;
    AiSessionToolRunner(const AiSessionToolRunner&) = delete;
    AiSessionToolRunner& operator=(const AiSessionToolRunner&) = delete;
    AiSessionToolRunner(AiSessionToolRunner&&) = delete;
    AiSessionToolRunner& operator=(AiSessionToolRunner&&) = delete;

    /// Where the session's own events go (questionRequested, questionSettled, todoChanged): the
    /// session, which folds them first. Empty: nowhere.
    void setEventSink(EventSink sink);

    /// The chat's question cards: the session answers them here.
    [[nodiscard]] AiQuestionRegistry& questions() noexcept { return m_questions; }
    [[nodiscard]] const AiQuestionRegistry& questions() const noexcept { return m_questions; }
    [[nodiscard]] const AiTodoState& todos() const noexcept { return m_todos; }
    /// The chat's workflow and sub-agent items (the app's AiChatRunRoutes posts runs here).
    [[nodiscard]] AiSessionRunItems& runItems() noexcept { return m_items; }

    /// True for the tools this runner answers itself (ask_user, todo_write, recall_output).
    [[nodiscard]] static bool isSessionTool(const QString& tool_name);

    [[nodiscard]] AiToolPreparation prepare(const OpenAIFunctionCall& call,
                                            const AiToolCallContext& context) const override;
    bool cancel(const QString& call_id, const QString& reason) override;
    qsizetype cancelAll(const QString& reason) override;

protected:
    void start(const AiToolRunRequest& request) override;

private:
    /// An ask_user call waiting on its card (the card may be shared with another call asking the
    /// same thing).
    struct Asking {
        QElapsedTimer timer;
    };

    void emitEvent(const AiAgentEvent& event) const;
    void startAskUser(const AiToolRunRequest& request);
    void startTodoWrite(const AiToolRunRequest& request);
    void startRecall(const AiToolRunRequest& request);
    void startInner(const AiToolRunRequest& request);
    void onQuestionSettled(const AiToolRunRequest& request, const AiQuestionOutcome& outcome);
    void onInnerSettled(const sak::ai::AiToolSettlement& settlement);
    void onInnerOutput(const QString& call_id, const QString& text);
    void onInnerNote(const QString& call_id, const QString& text);

    AiSessionToolRunnerDeps m_deps;
    EventSink m_sink;
    AiQuestionRegistry m_questions;
    AiTodoState m_todos;
    AiSessionRunItems m_items;
    /// ask_user calls in flight, by call id.
    QHash<QString, Asking> m_asking;
    /// Calls handed to the inner runner and not yet settled there.
    QSet<QString> m_inner_calls;
};

}  // namespace sak::ai
