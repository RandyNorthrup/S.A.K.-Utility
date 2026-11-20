// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_provider_gateway_authorization.h"

#include "sak/ai/ai_tool_error.h"
#include "sak/ai/ai_unattended_session.h"

namespace sak::ai {

namespace {

// Tools carrying requires_confirmation span browser/desktop input, clipboard writes,
// extension changes, and unclassified operations. They demand explicit human confirmation in
// every non-chat access mode, including Unattended. Use a neutral identity: the exact tool and
// arguments remain in plan.preview, while the trusted dialog title must never mislabel a desktop
// or extension action as browser input. Returns empty on approval, a tool error on refusal.
QJsonObject requireHardConfirmation(const AiProviderGateway::Win32McpCallPlan& plan,
                                    const AiProviderGatewayToolCallbacks& callbacks) {
    if (!callbacks.confirm) {
        return toolError(QStringLiteral("Win32 MCP confirmation callback is not configured"));
    }
    if (!callbacks.confirm(QStringLiteral("Win32 MCP action"), plan.preview, /*risky=*/true)) {
        return toolError(QStringLiteral("User declined Win32 MCP action"));
    }
    return {};
}

// Unattended refuses desktop input, clipboard writes and every tool it would otherwise have to
// confirm, with no prompt: nobody is there to answer one (owner ruling 2026-11-19, U1). Empty in
// any other mode, and when Unattended may go on to its other checks.
QJsonObject unattendedRefusal(const AiProviderGateway::Win32McpCallPlan& plan,
                              AiProviderGatewayToolAccess access) {
    if (!providerGatewayAccessIsUnattended(access)) {
        return {};
    }
    const auto refused = unattendedWin32Refusal(plan.tool_name,
                                                AiProviderGateway::isWin32InputTool(plan.tool_name),
                                                plan.requires_confirmation);
    return refused ? toolError(refused->tool_error) : QJsonObject{};
}

// Unattended + high risk: the offered restore point. A missing callback fails closed and a
// cancelled offer refuses the call. Returns empty when the call may go on.
QJsonObject requireRestorePoint(const AiProviderGateway::Win32McpCallPlan& plan,
                                const AiProviderGatewayToolCallbacks& callbacks) {
    if (!callbacks.offer_restore_point) {
        return toolError(QStringLiteral("Win32 MCP restore-point callback is not configured"));
    }
    if (!callbacks.offer_restore_point(plan.preview, true)) {
        return toolError(
            QStringLiteral("Restore point handling cancelled Win32 MCP high-risk automation"));
    }
    return {};
}

}  // namespace

QJsonObject authorizeWin32McpCall(const AiProviderGateway::Win32McpCallPlan& plan,
                                  AiProviderGatewayToolAccess access,
                                  const AiProviderGatewayToolCallbacks& callbacks) {
    if (QJsonObject refused = unattendedRefusal(plan, access); !refused.isEmpty()) {
        return refused;
    }
    if (plan.requires_confirmation) {
        return requireHardConfirmation(plan, callbacks);
    }
    if (providerGatewayAccessIsAssisted(access) && !plan.read_only) {
        if (!callbacks.confirm) {
            return toolError(QStringLiteral("Win32 MCP confirmation callback is not configured"));
        }
        if (!callbacks.confirm(
                QStringLiteral("Win32 MCP automation"), plan.preview, plan.high_risk)) {
            return toolError(QStringLiteral("User declined Win32 MCP automation"));
        }
    }
    if (providerGatewayAccessIsUnattended(access) && plan.high_risk) {
        return requireRestorePoint(plan, callbacks);
    }
    return {};
}

}  // namespace sak::ai
