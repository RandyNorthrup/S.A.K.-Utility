// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_chat_runs_service.h
/// @brief FlowChatRuns: the Workflows side of a workflow run started in the chat (IFlowChatRuns;
/// the comment of flow_chat_runs.h is the contract). A chat run is a FlowHarnessHost run the AI
/// drives (FlowRunDriver::Ai): the same judge, the same tool runner, the same change log and the
/// same run record as a run from the Workflows tab, so nothing here runs, judges or records a
/// step itself. What it adds is the chat's side of the run:
///  - The calls. run_flow opens the first, each accepted flow_step the next, and every accepted
///    call finishes once, later, from the event loop (reconcile()): WaitingForAi when the run waits
///    on a step that runs nothing (a plain step, a check or a decision: the AI's to answer),
///    Finished or Stopped when the run closed. cancelChat() is the one finish before returning.
///  - The person. A workflow input the request left out is asked with questionRequested on the
///    run's workflow item and answered through answerQuestion(); an approval is a card of the
///    program's one approval service (FlowHarnessSeams::approvals), shown as for any tool call.
///    The run posts questionSettled only to withdraw its own open question.
///  - The item. itemStarted when the run starts, itemUpdated under each later call, itemCompleted
///    before the call that saw the run finish or stop; the checklist as todoChanged, whole.
///  - Nobody watching. After callAbandoned() or cancelChat() the run is stopped unwatched
///    (FlowHarnessHost::stopUnwatched) and goes on alone: its always-run steps judged, never asked,
///    each recorded in the run record and, when it changes the PC, in the change log. Nothing more
///    reaches the chat.
///  - The intent a package step's guard reads is the request's user_message: the user's words.

#include "sak/flow/flow_chat_runs.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/flow/flow_library.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>

class FlowChatRunsTests;

namespace sak::flow {

/// The workflows a chat may start: every workflow of @p library that passes its checks and is
/// ready to run (FlowLibrary::runnable), with the inputs its document declares.
[[nodiscard]] QList<FlowChatCatalogEntry> flowChatCatalog(const FlowLibrary& library);

/// The input values of a run_flow request checked against the workflow's @p declared inputs: each
/// named input must be declared and take its value (flowInputValueProblem); a value is text or a
/// whole number, or for a list input an array of texts. An empty value counts as left out (the
/// run asks for it).
[[nodiscard]] std::expected<QJsonObject, QString> flowChatInputs(const QVector<FlowInput>& declared,
                                                                 const QJsonObject& given);

/// The status of the chat's workflow item when a run stopped for @p stop_reason: canceled when
/// someone canceled it (FlowRunner::cancel() writes "canceled: <why>", and a reason written as
/// "cancelled" before the US English sweep reads the same), failed for any other stop.
[[nodiscard]] QString flowStoppedItemStatus(const QString& stop_reason);

/// Makes the program seams of one chat run in @p mode: the run store, the change log, the disk
/// reader, the Unattended session and the lease manager, as a run from the Workflows tab gets.
using FlowChatHarnessSeams = std::function<FlowHarnessSeams(FlowRunMode mode)>;

/// Why a run stops when the person gave none of the inputs it asked for.
inline constexpr QLatin1StringView kFlowChatInputsNotGiven{
    "the person did not give the workflow's inputs"};
/// Why a run stops when it can take no further step on its own; its last notice follows.
inline constexpr QLatin1StringView kFlowChatRunStalled{"the workflow run cannot go on"};
/// Why the runs of every chat stop when the Workflows side closes.
inline constexpr QLatin1StringView kFlowChatClosing{"S.A.K. is closing"};
/// What may refuse a run before it is accepted, beyond the request itself: given the mode the
/// run asks for and the chat asking, why it may not start, or nothing. The program's one rule
/// here is one Unattended execution at a time across the Workflows tab, every chat's turns and
/// every chat's workflow runs (FlowsPanel::unattendedHeldBy).
using FlowChatStartGate =
    std::function<std::optional<QString>(FlowRunMode mode, const QString& chat_id)>;

/// One holder of Unattended: the chat it belongs to (empty for the Workflows tab's own run) and
/// the words a refusal names it with ("the chat \"<title>\"", "the chat's run of ...").
struct FlowUnattendedHolder {
    QString chat_id;
    QString name;
};

/// Why a chat's run stops when the chat gave no reason.
inline constexpr QLatin1StringView kFlowChatStopped{"the chat stopped the workflow run"};

class FlowChatRuns final
    : public QObject
    , public IFlowChatRuns {
    Q_OBJECT
    friend class ::FlowChatRunsTests;

public:
    /// @p library lists the workflows and makes them ready to run (not owned; must outlive this).
    /// @p tool_runner is the AI harness's tool runner every step runs through (not owned; null:
    /// every step is refused, as in a Workflows-tab run without one). @p approvals is the
    /// program's one approval service (not owned; must outlive this). @p harness_seams makes each
    /// run's program seams; empty: no run can be kept, so none starts.
    FlowChatRuns(const FlowLibrary& library,
                 ai::IAiToolRunner* tool_runner,
                 ai::AiApprovalService& approvals,
                 FlowChatHarnessSeams harness_seams,
                 QObject* parent = nullptr);
    /// The runs of every chat stop as cancelChat() stops them (kFlowChatClosing).
    ~FlowChatRuns() override;
    FlowChatRuns(const FlowChatRuns&) = delete;
    FlowChatRuns& operator=(const FlowChatRuns&) = delete;
    FlowChatRuns(FlowChatRuns&&) = delete;
    FlowChatRuns& operator=(FlowChatRuns&&) = delete;

    [[nodiscard]] QList<FlowChatCatalogEntry> catalog() const override;
    [[nodiscard]] std::expected<void, FlowChatRefusal> runFlow(const FlowChatRunRequest& request,
                                                               IFlowChatSink* sink) override;
    [[nodiscard]] std::expected<void, FlowChatRefusal> flowStep(
        const FlowChatStepRequest& request) override;
    [[nodiscard]] std::expected<void, FlowChatRefusal> answerQuestion(
        const QString& chat_id, const ai::AiQuestionSettledEvent& settled) override;
    void callAbandoned(const QString& chat_id,
                       const QString& call_id,
                       const QString& reason) override;
    void cancelChat(const QString& chat_id, const QString& reason) override;

    /// Checked by runFlow() before a run is accepted: a refusal is FlowNotRunnable with the
    /// gate's words. Empty (the default): nothing more is checked.
    void setStartGate(FlowChatStartGate gate) { m_start_gate = std::move(gate); }
    /// The runs of any chat that hold Unattended (accepted in Unattended and not yet closed), each
    /// with its chat's id and the words that name it: "the chat's run of \"<workflow>\" (<run
    /// id>)".
    [[nodiscard]] QList<FlowUnattendedHolder> unattendedRunHolders() const;

private:
    /// The call a run has open.
    struct OpenCall {
        QString call_id;
        QString turn_id;
        /// The steps already closed, and the notices there were, when the call opened: what the
        /// call reports is what came after.
        QSet<QString> closed_before;
        QStringList notices_before;
        /// The step card this call answered (flow_step): while it is open the answer is on its
        /// way to the runner (held for a disk read), unless the answer was not given to it.
        QString answered_card;
        /// Why the AI's answer was not given to the runner; the call reports it.
        QString answer_error;
    };

    /// The question a run has open with the person: the input cards it asks.
    struct OpenQuestion {
        QString user_input_id;
        QStringList card_ids;
    };

    struct ChatRun {
        QString chat_id;
        QString run_id;
        QString item_id;
        QString flow_id;
        QString flow_name;
        QString user_message;
        /// The turn of the latest call: what the item and an approval card are shown under.
        QString turn_id;
        FlowRunMode mode{FlowRunMode::Assisted};
        QJsonObject inputs;
        QVector<FlowInput> declared_inputs;
        /// The workflow made ready to run, until the run starts.
        std::optional<FlowRunnable> ready;
        /// Null once nobody watches the run (callAbandoned, cancelChat).
        IFlowChatSink* sink{nullptr};
        std::unique_ptr<FlowHarnessHost> host;
        std::optional<OpenCall> call;
        std::optional<OpenQuestion> question;
        /// Input cards answered with a value the run takes, and why the last value given for an
        /// input card was not (it is asked again, saying why).
        QSet<QString> answered_inputs;
        QHash<QString, QString> input_errors;
        /// The step the run waits on for the AI (between calls), its card and the card's kind.
        std::optional<FlowChatOpenStep> open_step;
        QString open_card;
        FlowQuestion::Kind open_kind{FlowQuestion::Kind::Evidence};
        QList<ai::AiTodoItem> todos;
        bool item_started{false};
        bool item_update_due{false};
        bool reconcile_queued{false};
        /// Inside FlowHarnessHost::start (an Unattended start waits on native questions): the
        /// run is not forgotten meanwhile.
        bool starting{false};
        int questions_asked{0};
    };

    /// Where a run with an open call stands.
    enum class Phase : std::uint8_t {
        Working,       ///< a step runs, a person is asked, or an answer is on its way
        NeedsInputs,   ///< an input card nobody was asked yet
        WaitingForAi,  ///< a step that runs nothing waits for flow_step
        Closed,        ///< the run finished or stopped
        Stalled,       ///< open, yet nothing runs and nothing waits
    };

    /// How a call finishes.
    struct CallEnd {
        FlowChatRunState state{FlowChatRunState::Stopped};
        QString reason;
        std::optional<FlowChatOpenStep> open_step;
        /// The item's status when the call completes it (Finished, Stopped).
        QString item_status;
    };

    [[nodiscard]] ChatRun* runById(const QString& run_id) const;
    /// The watched run @p run_id of @p chat_id; null when there is none.
    [[nodiscard]] ChatRun* openRun(const QString& chat_id, const QString& run_id) const;
    [[nodiscard]] ChatRun* runOfCall(const QString& chat_id, const QString& call_id) const;
    [[nodiscard]] ChatRun* runOfQuestion(const QString& chat_id,
                                         const QString& user_input_id) const;
    [[nodiscard]] QStringList watchedRunsOf(const QString& chat_id) const;
    [[nodiscard]] bool itemInUse(const QString& chat_id, const QString& item_id) const;

    /// Why @p request cannot open a run at all (before its workflow is looked at), or nothing.
    [[nodiscard]] std::optional<FlowChatRefusal> requestProblem(const FlowChatRunRequest& request,
                                                                const IFlowChatSink* sink) const;
    [[nodiscard]] std::expected<FlowRunnable, FlowChatRefusal> readyFlow(
        const QString& flow_id) const;
    void startRun(const QString& run_id);
    /// Follows @p run's host: its view changes, and an Unattended start it refuses later.
    void watchHost(const ChatRun& run);
    [[nodiscard]] FlowHarnessSeams seamsFor(const ChatRun& run) const;
    static void openCall(ChatRun& run, const QString& call_id, const QString& turn_id);
    /// Gives @p run's open step card the AI's answer, or records why it was not given.
    static void answerStep(ChatRun& run, const FlowChatStepRequest& request);

    void scheduleReconcile(const QString& run_id);
    void reconcile(const QString& run_id);
    /// A run nobody watches is forgotten once it closed.
    void reconcileAlone(const QString& run_id);
    /// What @p run's open call does now: nothing yet, ask the person, or finish.
    void advanceCall(ChatRun& run);
    [[nodiscard]] static Phase phaseOf(const ChatRun& run);
    /// What @p card of @p run (which has a call open) says about where the run stands.
    [[nodiscard]] static Phase phaseOfCard(const ChatRun& run, const FlowRunCard& card);
    [[nodiscard]] static const FlowRunCard* stepCardOf(const ChatRun& run);
    static void finishWaiting(ChatRun& run);
    void finishClosed(ChatRun& run);
    void finishStalled(ChatRun& run);
    /// The one finish of @p run's open call: its question withdrawn, its item completed when the
    /// run closed, then callFinished().
    static void finishCall(ChatRun& run, const CallEnd& end);
    /// What the model reads of @p run's open @p call as it ends with @p end.
    [[nodiscard]] static QJsonObject callOutput(const ChatRun& run,
                                                const OpenCall& call,
                                                const CallEnd& end);

    static void raiseQuestion(ChatRun& run);
    /// questionSettled "cancelled" for @p run's own open question: the one questionSettled a run
    /// posts.
    static void withdrawQuestion(ChatRun& run);
    /// Gives the input card @p card_id the person's @p value. A value the run does not take is
    /// not given: the reason is kept and the input is asked again, saying why.
    static void answerInput(ChatRun& run, const QString& card_id, const QString& value);
    static void postTodos(ChatRun& run);
    static void postItem(ChatRun& run, const QString& status, const QString& message = {});
    static void postEvent(const ChatRun& run, const ai::AiAgentEvent& event);
    /// Nobody watches @p run from now on: its sink, its call and its question go, and its host
    /// goes on alone (stopUnwatched). It is forgotten from the event loop once it closed.
    void stopWatching(ChatRun& run, const QString& reason);
    void forget(const QString& run_id);

    /// Not owned: each outlives this.
    const FlowLibrary* m_library;
    ai::IAiToolRunner* m_tool_runner;
    ai::AiApprovalService* m_approvals;
    FlowChatHarnessSeams m_harness_seams;
    FlowChatStartGate m_start_gate;
    /// Every run, watched or going on alone, by run id.
    std::map<QString, std::unique_ptr<ChatRun>> m_runs;
    /// The chats cancelChat() was called for: they start nothing more.
    QSet<QString> m_closed_chats;
};

}  // namespace sak::flow
