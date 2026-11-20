// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_host_call.h"
#include "sak/ai/openai_response_types.h"

#include <QString>

#include <optional>

/// @file ai_attached_workflow.h
/// @brief A workflow the technician attached to a message (D-C24, phase H5): S.A.K. starts it
/// itself, never the model. The turn's first step is one host call of the workflow tool family,
/// judged and settled like any call, whose output reaches the model as a framed host note before
/// the first request; the run's intent is the technician's own message, never model text.
///
/// The controller puts the call in AiSendRequest::pre_round (aiAttachedWorkflowHostCall); the
/// session refuses any AttachedWorkflow entry that is not exactly this call for a listed workflow
/// (aiAttachedWorkflowId and deps.flow_listed), so nothing the page sends can start another tool,
/// pass input values, or start a workflow the chat does not list.

namespace sak::ai {

/// The workflow tool family's start tool (H3's run_workflow handler, FLOWS2's run_flow).
inline constexpr QLatin1StringView kAiRunWorkflowToolName{"run_workflow"};

/// The host call that starts @p flow_id with no input values (a required input is asked as a
/// question card), under the host-issued @p call_id: run_workflow's own arguments,
/// {"workflow_id": flow_id, "input_values": "{}"}.
[[nodiscard]] OpenAIFunctionCall aiAttachedWorkflowCall(const QString& call_id,
                                                        const QString& flow_id);
/// That call as the turn's pre-round entry: a host note after the AttachedWorkflow lead-in.
[[nodiscard]] AiHostCall aiAttachedWorkflowHostCall(const QString& call_id, const QString& flow_id);
/// The workflow @p call starts when it is exactly an attached workflow's call: run_workflow, a
/// call id, and arguments of exactly {"workflow_id": a non-empty id, "input_values": "{}"}.
/// Anything else: none.
[[nodiscard]] std::optional<QString> aiAttachedWorkflowId(const OpenAIFunctionCall& call);

}  // namespace sak::ai
