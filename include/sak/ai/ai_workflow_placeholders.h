// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_workflow_placeholders.h
/// @brief The old chat workflow path's names for the Workflows engine's placeholder grammar
/// (sak/flow/flow_placeholders.h), which now owns it. Only that path (the orchestrator, the
/// template loader and the AI panel's workflow run) uses these, and they go with it (phase F).
/// Forwarding only: every call is the sak::flow function, with the phase context's fields.

#include "sak/ai/ai_orchestrator.h"
#include "sak/flow/flow_placeholders.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace sak::ai {

using WorkflowPlaceholderMode = flow::FlowPlaceholderMode;
using flow::cmdCommandTemplateIsPlaceholderFree;
using flow::powerShellCommandTemplateIsSingleQuoteSafe;

/// What a placeholder in @p context can name, as the Workflows engine reads it.
[[nodiscard]] inline flow::FlowPlaceholderContext workflowPlaceholderContext(
    const AiWorkflowPhaseContext& context) {
    return flow::FlowPlaceholderContext{
        .run_id = context.run_id,
        .workflow_id = context.workflow_id,
        .user_message = context.user_message,
        .input_values = context.input_values,
        .phase_results = context.phase_results,
    };
}

/// flow::flowInputValue over @p context.
[[nodiscard]] inline QString workflowInputValue(const AiWorkflowPhaseContext& context,
                                                const QString& key,
                                                const QString& fallback = {}) {
    return flow::flowInputValue(workflowPlaceholderContext(context), key, fallback);
}

/// flow::substituteFlowPlaceholders over @p context.
[[nodiscard]] inline QString substituteWorkflowPlaceholders(
    const QString& text,
    const AiWorkflowPhaseContext& context,
    WorkflowPlaceholderMode mode = WorkflowPlaceholderMode::Raw) {
    return flow::substituteFlowPlaceholders(text, workflowPlaceholderContext(context), mode);
}

/// flow::substituteFlowPlaceholdersInObject over @p context.
[[nodiscard]] inline QJsonObject substituteWorkflowPlaceholdersInObject(
    const QJsonObject& object,
    const AiWorkflowPhaseContext& context,
    WorkflowPlaceholderMode mode = WorkflowPlaceholderMode::Raw) {
    return flow::substituteFlowPlaceholdersInObject(object,
                                                    workflowPlaceholderContext(context),
                                                    mode);
}

/// flow::substituteFlowPlaceholdersInValue over @p context.
[[nodiscard]] inline QJsonValue substituteWorkflowPlaceholdersInValue(
    const QJsonValue& value,
    const AiWorkflowPhaseContext& context,
    WorkflowPlaceholderMode mode = WorkflowPlaceholderMode::Raw) {
    return flow::substituteFlowPlaceholdersInValue(value,
                                                   workflowPlaceholderContext(context),
                                                   mode);
}

}  // namespace sak::ai
