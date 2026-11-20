// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_policy.h
/// @brief How a workflow step meets the AI harness's permission engine, so a workflow and a chat
/// request are judged by one rule set. The engine's query is the tool runner's own
/// (IAiToolRunner::prepare, ai_tool_runner.h), read from the real substituted command; this file
/// adds only what a workflow brings: the author's risk, which can only raise a gate, and the risk
/// class S.A.K. gives what a step runs.
///
/// The risk class is what the check (FlowLint's risk-too-low) and the run view show. It is read
/// from the same classification the engine judges by: the engine's tool class picks the band, and
/// within it the policy's catastrophic test and its risky-change test on the command, an S.A.K.
/// action's descriptor and a download's operation pick the class. Two engine inputs are not risk
/// classes and stay out of it: a command whose text hides what it does (obfuscated or indirected)
/// is asked about or refused by the engine's own inspection step, whatever its class; and the
/// policy's fail-closed rule that an unproven shell command needs a lease says when a lease is
/// taken, not what the command does.
///
/// The author's risk can only raise a gate: a step its author marked catastrophic is put to the
/// engine as a catastrophic call (its own confirmation in Assisted, refused in Unattended), even
/// when nothing in its command is, and a step its author marked as one that writes is a change for
/// the change log, even when the runner reads it as a read.

#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/flow/flow_document.h"
#include "sak/flow/flow_lint.h"

#include <QJsonObject>
#include <QString>

namespace sak::flow {

/// The tool policy a workflow run is judged under: the one the chat's Assisted and Unattended
/// modes use (mutating tools take a lease).
inline constexpr ai::AiToolPolicy kFlowToolPolicy = ai::AiToolPolicy::MutatingRequiresLease;

/// What the policy and the change log read as the command of @p action: a shell step's command,
/// an S.A.K. action's id and arguments, a package or download step's operation and arguments.
[[nodiscard]] QString flowCommandPreview(const FlowAction& action);

/// Raises @p query (the tool runner's, from prepare()) to the author's @p risk: a step marked
/// catastrophic gets the policy's own catastrophic treatment, a human confirmation required
/// unless @p human_confirmed. Only a decision the policy allowed (or already held for a human) is
/// raised: a refusal for another reason stays a refusal, never a question a person could answer
/// yes to. Nothing is ever lowered. A raised decision is never "catastrophic from indirection
/// only", so a pinned built-in step's provenance cannot lift the author's catastrophic.
void flowRaiseToAuthorRisk(ai::AiPermissionQuery* query, const QString& risk, bool human_confirmed);

/// The risk class (a name from FlowSchema::risks()) S.A.K. gives what @p action runs, read from
/// the engine's classification; @p lookup gives an S.A.K. action's descriptor. A tool the engine
/// does not know is never classed below a change.
[[nodiscard]] QString flowPolicyClass(const FlowAction& action, const FlowActionLookup& lookup);

}  // namespace sak::flow
