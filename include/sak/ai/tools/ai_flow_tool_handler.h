// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_subagent_child_calls.h"
#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/flow/flow_chat_runs.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <memory>

/// @file ai_flow_tool_handler.h
/// @brief run_workflow and flow_step, headless: the chat's tool family over the Workflows
/// engine's chat runs (@ref sak::flow::IFlowChatRuns). run_workflow starts a workflow by id with
/// the model's input values; flow_step gives the AI's answer to the step a run waits on.
///
/// Each call is one call of the chat-runs contract. execute() (on a worker) hands it to the runs
/// on their own thread, the tool runner's, and waits on a condition (never an event loop) for the
/// call's one callFinished(): Finished returns the run's output, WaitingForAi returns it with the
/// open step for the model to answer with flow_step, Stopped returns a failure with the run's
/// reason. A refused call returns a tool error carrying the refusal's code and message.
///
/// INTENT: the request's user_message is the call context's (the user's own request for the
/// turn), never anything the model wrote in the arguments. The run's mode is the context's access
/// mode (Unattended or Assisted), never the model's; a chat whose access mode runs nothing on the
/// PC is refused. The call ids the runs see and the run's transcript item id are the family's own
/// (a NEW item id, never the tool call row's).
///
/// Abandon: when the harness settles an open call itself (the call's cancel check fires: Stop, a
/// spend cap, an incomplete response, a failed turn), the family calls callAbandoned() for that
/// call EXACTLY ONCE, on the runs' thread, and the call returns at once as interrupted: no
/// callFinished() follows (one that does anyway is dropped and counted), the run stops on its own
/// side, and the chat closes the run's item. A call whose finish won the race keeps that finish.
///
/// Events: every event a run posts reaches the chat through @ref AiToolServices::chat_runs
/// (IAiChatRunEvents::postRunEvent), unchanged and in order, on the runs' thread, with the run's
/// chat id and the run_workflow or flow_step call open on the run. Each run has its own sink, so
/// its events are always matched to its open call. An event when no call is open on the run, or
/// after its call was abandoned, is dropped, logged and counted; with no chat_runs every event is
/// dropped and logged, never fatal to the run.
///
/// Exactly once: a second callFinished() of one call, one for a call the family never opened, or
/// one for an abandoned call, is a contract violation of the engine: logged, counted
/// (contractViolations()) and dropped.

namespace sak::ai {

class IAiChatRunEvents;

/// How long a call whose cancel check fired waits for the runs' thread to take the abandon (or
/// for the finish that raced it). callAbandoned() returns at once; this bounds only a runs' thread
/// that never runs the posted work.
inline constexpr int kAiFlowStopGraceMs = 30'000;
/// The runs one family keeps a sink for at once; a new run past it is refused, so a family that
/// is never torn down cannot grow without bound.
inline constexpr int kAiFlowRunSinksMax = 256;

/// The tool output of one finished workflow call: the run's own output, with success, state,
/// run_id and (WaitingForAi) open_step; a Stopped call is a failure carrying the run's reason. A
/// WaitingForAi result that names no open step breaks the contract and is a failure.
[[nodiscard]] QJsonObject aiFlowCallResultJson(const flow::FlowChatCallResult& result);
/// The tool error of a refused workflow call: success false, the refusal's message as
/// error_message (its code's own sentence when the message is blank) and refusal_code.
[[nodiscard]] QJsonObject aiFlowRefusalJson(const flow::FlowChatRefusal& refusal);
/// The wire name of @p code ("unknown_flow", "call_already_open", ...).
[[nodiscard]] QString aiFlowRefusalCodeName(flow::FlowChatRefusalCode code);
/// run_workflow and flow_step as strict function tools, for a session whose runner has this
/// family. Neither names a workflow: the ids come from the catalog shown in the model's context
/// (@ref sak::flow::IFlowChatRuns::catalog), never from the schema.
[[nodiscard]] QJsonArray aiFlowToolDefinitions();

/// The open calls and the per-run sinks of one family, on the runner's thread.
class AiFlowChatHub;
/// One workflow call between the waiting worker and the runner's thread.
struct AiFlowCallState;

class AiFlowToolHandler final : public IAiToolFamilyHandler {
public:
    struct Services {
        /// The Workflows engine's chat runs. Not owned: it lives on @c runner's thread and must
        /// outlive the family. Null refuses every call.
        flow::IFlowChatRuns* runs{nullptr};
        /// The tool runner this family is added to. The runs are called on its thread (every
        /// action a run takes is run() there), through it; a destroyed runner refuses every call.
        /// Not owned. Null refuses every call.
        IAiToolRunner* runner{nullptr};
        /// Where every run's events go (H5's chat routes). Not owned; outlives the family. Null:
        /// each event is dropped and logged, and calls still run.
        IAiChatRunEvents* chat_runs{nullptr};
        int stop_grace_ms{kAiFlowStopGraceMs};
        int run_sinks_max{kAiFlowRunSinksMax};
    };

    /// Built on the runner's thread.
    explicit AiFlowToolHandler(Services services);
    /// On the runner's thread: abandons every open call and cancels every chat that still has a
    /// live run, so the runs never keep a sink that is gone. The runs must still be alive.
    ~AiFlowToolHandler() override;
    AiFlowToolHandler(const AiFlowToolHandler&) = delete;
    AiFlowToolHandler& operator=(const AiFlowToolHandler&) = delete;
    AiFlowToolHandler(AiFlowToolHandler&&) = delete;
    AiFlowToolHandler& operator=(AiFlowToolHandler&&) = delete;

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    /// Refuses a call with missing or malformed arguments, a call with no chat, a call in an
    /// access mode that runs nothing on the PC, and every call while the family has no runs or no
    /// runner.
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    /// Starts the call on the runs and waits (blocking; on a worker) for its one finish, or
    /// abandons it when its cancel check fires.
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

    /// Finishes and events the engine delivered that did not fit an open call, or broke the
    /// contract; zero for an engine that keeps it.
    [[nodiscard]] qsizetype contractViolations() const;

private:
    [[nodiscard]] QString refusalFor(const QString& tool_name,
                                     const QJsonObject& arguments,
                                     const AiToolCallContext& context) const;
    [[nodiscard]] QJsonObject awaitFinish(const std::shared_ptr<AiFlowCallState>& call,
                                          const QString& call_id,
                                          const AiToolCallContext& context) const;

    Services m_services;
    std::shared_ptr<const AiToolRunnerLink> m_link;
    std::shared_ptr<AiFlowChatHub> m_hub;
};

}  // namespace sak::ai
