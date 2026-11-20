// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"

#include <QString>

/// @file ai_chat_run_events.h
/// @brief Where a workflow run's events reach its chat (phase H5): the seam between the tool
/// family that starts and drives runs in a chat (H3's run_workflow and flow_step handlers, the
/// chat side of FLOWS2's IFlowChatSink) and the chat session that shows them. The family is
/// shared by every chat, so it names the chat and the open call; the chat's session folds the
/// events into the run's transcript item of kind "workflow", its task list and its question
/// cards. The app owns one implementation (AiChatRunRoutes) and hands it to the family through
/// AiToolServices.
///
/// The contract, for the family:
///   - Forward EVERY event the run posts (IFlowChatSink::postEvent), unchanged and in order, with
///     the chat (FlowChatRunRequest::chat_id) and the run_workflow or flow_step call that is open
///     on the run. Nothing is filtered or answered on the family's side.
///   - Call it on the GUI thread (the thread IFlowChatRuns delivers on), never from a worker.
/// What the chat does with them (the family relies on none of it): the run's workflow item
/// (itemStarted, itemUpdated, itemCompleted), todoChanged and backendNotice are folded and shown;
/// questionRequested becomes a question card, whose answer goes back to the run through
/// IFlowChatRuns::answerQuestion; a questionSettled is taken only as the run withdrawing its own
/// open card (outcome "cancelled"). Anything else, or an event for a chat or call it does not
/// know, is refused, logged and counted, never shown.

namespace sak::ai {

class IAiChatRunEvents {
public:
    IAiChatRunEvents() = default;
    virtual ~IAiChatRunEvents() = default;
    IAiChatRunEvents(const IAiChatRunEvents&) = delete;
    IAiChatRunEvents& operator=(const IAiChatRunEvents&) = delete;
    IAiChatRunEvents(IAiChatRunEvents&&) = delete;
    IAiChatRunEvents& operator=(IAiChatRunEvents&&) = delete;

    /// One event a workflow run of chat @p chat_id posted while the call @p call_id is open.
    virtual void postRunEvent(const QString& chat_id,
                              const QString& call_id,
                              const AiAgentEvent& event) = 0;
};

}  // namespace sak::ai
