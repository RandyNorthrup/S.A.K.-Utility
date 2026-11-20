// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

/// @file ai_tool_family_handler.h
/// @brief One family of S.A.K. tools (packages, the offline downloader, downloads, commands, app
/// actions, the MCP gateway, skills, ...) as @ref AiFamilyToolRunner runs it. A handler is
/// headless: it holds the services it needs (not owned, app-owned), never a panel, never a
/// widget, and it never asks anyone. Everything a call must be judged on is read in prepare(),
/// before the permission judge and the approval card; execute() then does the work.
///
/// The runner calls a handler through @ref AiToolDispatcher, so the existing gates still run in
/// front of execute(): the tool policy (with the human confirmation of a catastrophic step), the
/// mutating lease, tool health and availability.

namespace sak::ai {

class IAiToolFamilyHandler {
public:
    IAiToolFamilyHandler() = default;
    virtual ~IAiToolFamilyHandler() = default;
    IAiToolFamilyHandler(const IAiToolFamilyHandler&) = delete;
    IAiToolFamilyHandler& operator=(const IAiToolFamilyHandler&) = delete;
    IAiToolFamilyHandler(IAiToolFamilyHandler&&) = delete;
    IAiToolFamilyHandler& operator=(IAiToolFamilyHandler&&) = delete;

    /// The tool names this family answers to, as the model calls them.
    [[nodiscard]] virtual QStringList toolNames() const = 0;

    /// What the tool policy judges @p tool_name with @p arguments by: the operation, the preview
    /// the policy classifies and the model's administrator claim. The runner adds the user's
    /// request, whether S.A.K. is elevated and the human confirmation.
    [[nodiscard]] virtual AiToolCallRequest policyRequest(const QString& tool_name,
                                                          const QJsonObject& arguments) const = 0;

    /// Completes @p preparation, which the runner filled from the policy (the query's tool name,
    /// class and policy decision, needs_elevation, mutating and parallel_read): the card's subject
    /// and anything only this family can read (a guard's reasons, an action's descriptor). Sets
    /// preparation->refusal when the call cannot run at all. Quick, changes nothing, runs on the
    /// caller's thread.
    virtual void prepare(const QString& tool_name,
                         const QJsonObject& arguments,
                         const AiToolCallContext& context,
                         AiToolPreparation* preparation) const = 0;

    /// Runs one judged and approved call on a worker thread and returns its JSON result
    /// ({"success": bool, ...}; a failure carries error_message). Blocking is fine here; asking
    /// is not. It polls @p context's cancel check, reports through @p context.report, and may run
    /// alongside other calls of the same family.
    [[nodiscard]] virtual QJsonObject execute(const QString& tool_name,
                                              const AiToolCallContext& context,
                                              const QJsonObject& arguments,
                                              const AiToolPolicyDecision& decision) const = 0;
};

}  // namespace sak::ai
