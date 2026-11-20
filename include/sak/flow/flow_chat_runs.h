// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_chat_runs.h
/// @brief The contract between the chat's workflow tool family (H3's run_workflow family, bound
/// by the turn engine) and the Workflows engine: a chat starts a built-in or technician workflow
/// (run_flow), the AI does the steps that run nothing (flow_step), and the run's progress is
/// shown in the chat as the harness's own events. Header only: the Workflows side implements
/// IFlowChatRuns (B6a), the chat side implements IFlowChatSink.
///
/// The contract:
///   - Every call runFlow() or flowStep() ACCEPTS is finished EXACTLY ONCE, later, from the event
///     loop, through the sink's callFinished() with that call's id: when the run waits for the
///     AI (a step that runs nothing, in a run the AI drives), when it finishes, or when it stops
///     (failed, cancelled, abandoned, or the chat went away). A REFUSED call gets nothing
///     afterwards; the caller settles it with the refusal's text. Neither ever blocks or asks
///     anyone anything before returning.
///   - At most one call per run is open at a time: runFlow() opens the first, and each flowStep()
///     the next, only after the previous one finished with FlowChatRunState::WaitingForAi.
///   - While a call is open the run may need a person: a workflow input or a choice is asked with
///     questionRequested (answered through answerQuestion()); a step that needs approval is asked
///     through the program's one approval service (AiApprovalService), exactly as a chat tool
///     call is, so the chat shows its usual card and a high-stakes step its native dialog. The
///     call stays open while either waits.
///   - A run's questions are always routine: a workflow input, a step's evidence, a check's
///     result or a decision's choice, never a permission. A catastrophic step and a step that
///     leads to a UAC prompt are confirmed natively through the approval service, never asked as
///     a question.
///   - The Workflows side posts questionSettled ONLY to withdraw a question of its own that is
///     still open (outcome "cancelled": the run stopped, or its step was settled another way),
///     and never as an answer. Anything else a run might post as questionSettled is refused
///     (and counted) by the chat's route. A person's answer reaches a run only through
///     answerQuestion(); an answer for a question no run of that chat has open is refused
///     (UnknownQuestion).
///   - A run's questionRequested names the run's open workflow item (its item_id). A card a run
///     raises under a call closes when that call finishes: the run withdraws it first.
///   - Every action a run takes goes through the AI harness's tool runner (IAiToolRunner), judged
///     by the same engine as a chat tool call. Nothing here runs anything itself.
///   - The run is the chat's transcript item of kind "workflow" (kAiItemKindWorkflow) whose id is
///     the request's item_id: a NEW id the caller makes for it, never the run_workflow tool call
///     row's id. The sink is given its itemStarted / itemUpdated / itemCompleted events, the
///     run's checklist as todoChanged, and its questions as questionRequested.
///   - A call that finishes WaitingForAi leaves the item open across calls (the next flowStep()
///     goes on with it). Finished and Stopped complete the item before callFinished(). When the
///     harness settles an open call itself (error, cancelled, interrupted: the turn stopped or
///     failed), the chat closes the item the run last started or updated under that call, and
///     calls callAbandoned(): the run stops and nothing more reaches the sink for that call.
///   - After callAbandoned() or cancelChat() nobody watches the run, so its always-run steps still
///     go through the same judge: a step that needs no ask (read-only, or allowed by policy) may
///     run; a step whose verdict needs an approval or a question is skipped, never approved on
///     anyone's behalf, and recorded "skipped: the run was stopped before it could ask". Unseen
///     is never unrecorded: each of those steps has its row in the run's record and, when it
///     changes the PC, in the change log (the settlement observer, as for every call), and the
///     Workflows tab's run view shows them.
///   - The sink outlives every run started with it, or the chat calls cancelChat() first.
///     cancelChat() is the one place a call finishes synchronously: each open call of that chat
///     finishes as Stopped before it returns, and after it returns nothing more reaches the sink.
///   - Everything is called and delivered on the object's (the event loop's) thread.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/flow/flow_run_host.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <optional>

namespace sak::flow {

/// One workflow a chat may start, as the tool family describes it to the model.
struct FlowChatCatalogEntry {
    QString flow_id;
    QString name;
    QString summary;
    bool built_in{false};
    /// The workflow's inputs as its document declares them (id, label, type, required, ...).
    QJsonArray inputs;
};

/// run_flow: start @c flow_id in the chat.
struct FlowChatRunRequest {
    QString chat_id;
    QString turn_id;
    /// The run_flow tool call this request is; callFinished() carries it back.
    QString call_id;
    /// The chat transcript item (kind "workflow") the run is shown as: a new id the caller makes,
    /// never the run_workflow tool call row's id.
    QString item_id;
    QString flow_id;
    /// Input values the model gave, by input id; a required input left out is asked for.
    QJsonObject inputs;
    FlowRunMode mode{FlowRunMode::Assisted};
    /// The user's own request that led to the call: what the package guard reads as intent.
    /// Never the model's text.
    QString user_message;
};

/// flow_step: the AI's answer to the step its run waits on.
struct FlowChatStepRequest {
    QString chat_id;
    QString turn_id;
    /// The flow_step tool call this request is; callFinished() carries it back.
    QString call_id;
    QString run_id;
    /// The step the run waits on (FlowChatOpenStep::node_id); another step is refused.
    QString node_id;
    /// "done" or "skip" for a plain step, "pass" or "fail" for a check, one of the step's
    /// choices for a decision.
    QString choice;
    /// The evidence, the reason, or the value.
    QString text;
};

/// How a run stands when a call finishes.
enum class FlowChatRunState : std::uint8_t {
    WaitingForAi,  ///< it waits for flow_step on open_step
    Finished,      ///< it reached its end
    Stopped,       ///< it failed, was cancelled or abandoned, or its chat went away
};

/// The step a run waits on for the AI.
struct FlowChatOpenStep {
    QString node_id;
    /// "evidence" (a plain step or a finish), "check" or "choice".
    QString kind;
    QString title;
    QString text;
    /// The answers flow_step may give (FlowChatStepRequest::choice).
    QStringList choices;
};

/// What one accepted call finished with.
struct FlowChatCallResult {
    QString chat_id;
    QString call_id;
    QString run_id;
    FlowChatRunState state{FlowChatRunState::Stopped};
    /// Set exactly when state is WaitingForAi.
    std::optional<FlowChatOpenStep> open_step;
    /// The tool output the model reads: the run's state, the steps done since the call
    /// started and what they found (redacted), the open step, and the notices.
    QJsonObject output;
    /// Why the run stopped, when it did.
    QString reason;
};

/// Why a call was refused.
enum class FlowChatRefusalCode : std::uint8_t {
    UnknownFlow,       ///< no workflow has that id
    FlowNotRunnable,   ///< it fails its checks, or an input value is not one it accepts
    UnknownRun,        ///< no open run of this chat has that id
    CallAlreadyOpen,   ///< the run already has an open call
    NotWaitingForAi,   ///< the run does not wait for the AI, or waits on another step
    AnswerNotOffered,  ///< the choice is not one the open step offers
    UnknownQuestion,   ///< no open question of this chat has that id
    ChatClosed,        ///< cancelChat() was called for this chat
};

struct FlowChatRefusal {
    FlowChatRefusalCode code{FlowChatRefusalCode::UnknownFlow};
    /// One plain sentence for the model's tool output.
    QString message;
};

/// The chat's side: where a chat run's events and finished calls go.
class IFlowChatSink {
public:
    IFlowChatSink() = default;
    virtual ~IFlowChatSink() = default;
    IFlowChatSink(const IFlowChatSink&) = delete;
    IFlowChatSink& operator=(const IFlowChatSink&) = delete;
    IFlowChatSink(IFlowChatSink&&) = delete;
    IFlowChatSink& operator=(IFlowChatSink&&) = delete;

    /// One event for the chat's stream: the workflow item's started / updated / completed,
    /// todoChanged, questionRequested, questionSettled (a withdrawal only), backendNotice.
    virtual void postEvent(const ai::AiAgentEvent& event) = 0;
    /// An accepted call finished (exactly once per accepted call).
    virtual void callFinished(const FlowChatCallResult& result) = 0;
};

/// The Workflows side: what the chat's workflow tool family calls.
class IFlowChatRuns {
public:
    IFlowChatRuns() = default;
    virtual ~IFlowChatRuns() = default;
    IFlowChatRuns(const IFlowChatRuns&) = delete;
    IFlowChatRuns& operator=(const IFlowChatRuns&) = delete;
    IFlowChatRuns(IFlowChatRuns&&) = delete;
    IFlowChatRuns& operator=(IFlowChatRuns&&) = delete;

    /// The workflows a chat may start now: every one that passes its checks.
    [[nodiscard]] virtual QList<FlowChatCatalogEntry> catalog() const = 0;
    /// run_flow. Accepted: the run starts with @p sink as its chat, and the sink's
    /// callFinished() follows exactly once for request.call_id.
    [[nodiscard]] virtual std::expected<void, FlowChatRefusal> runFlow(
        const FlowChatRunRequest& request, IFlowChatSink* sink) = 0;
    /// flow_step. Accepted: the answer is given to the run, and the run's sink's
    /// callFinished() follows exactly once for request.call_id.
    [[nodiscard]] virtual std::expected<void, FlowChatRefusal> flowStep(
        const FlowChatStepRequest& request) = 0;
    /// A person's answer to a question a run of @p chat_id asked (questionRequested).
    [[nodiscard]] virtual std::expected<void, FlowChatRefusal> answerQuestion(
        const QString& chat_id, const ai::AiQuestionSettledEvent& settled) = 0;
    /// The harness settled the open call @p call_id of @p chat_id itself (error, cancelled or
    /// interrupted): no callFinished() follows for it. Its run is cancelled (its always-run steps
    /// still run as the contract says: judged, never asked, each recorded), its open questions
    /// are withdrawn, and the chat closes its item.
    virtual void callAbandoned(const QString& chat_id,
                               const QString& call_id,
                               const QString& reason) = 0;
    /// The chat stops or goes away: its runs are cancelled (their always-run steps still run as
    /// the contract says: judged, never asked, each recorded), each open call finishes as Stopped
    /// with @p reason before this returns, and nothing more reaches the chat's sink.
    virtual void cancelChat(const QString& chat_id, const QString& reason) = 0;
};

}  // namespace sak::flow
