// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/ai_provider_gateway.h"
#include "sak/ai/ai_provider_gateway_tool_runner.h"
#include "sak/ai/ai_provider_registry.h"
#include "sak/ai/tools/ai_tool_family_handler.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

/// @file ai_gateway_tool_handler.h
/// @brief sak_provider_gateway, headless: the provider catalog reads (providers, provider_status,
/// docs_query) and win32_mcp_call, which runs one tool of S.A.K.'s Win32 MCP server on the
/// app-owned MCP session pool. What the old in-call questions decided is read in prepare() from
/// the gateway's own plan of the call, for the permission judge and the card:
///   - a tool the gateway confirms in every mode (requires_confirmation: typing, clicking, a
///     clipboard write, an extension change, a tool on none of its lists) is desktop control, so
///     Assisted asks with its own note and Unattended refuses it (owner ruling F4);
///   - a tool on the server's read-only allowlist is judged as the read it is (the gateway never
///     confirmed one);
///   - the card shows the plan's preview, the line the old confirmation showed.
/// The gateway asks for no administrator rights (no UAC prompt) and classifies no tool as
/// catastrophic. The family never asks: execute() runs the judged and approved call. The one
/// caller that still asks inside the call (the old AI panel, until phase F) hands run() a
/// CallGate.

namespace sak::ai {

class AiMcpSessionPool;

class AiGatewayToolHandler final : public IAiToolFamilyHandler {
public:
    /// The old panel's in-call questions for one call: the confirmation and the restore-point
    /// offer that authorizeWin32McpCall asks. Asked once by each run() that is given one.
    using CallGate =
        std::function<AiProviderGatewayToolCallbacks(const AiToolCallContext& context)>;

    /// What the family runs with.
    struct Services {
        /// The persistent MCP session pool, shared with the owner that reaps its idle servers. The
        /// family holds it, and a running call holds the family, so the pool outlives every call.
        /// Null: every win32_mcp_call is refused.
        std::shared_ptr<AiMcpSessionPool> mcp_pool;
        /// Called on the call's thread when a call returns, if set: the pool's owner (re)arms its
        /// idle reap from here, through a queued call to its own thread.
        std::function<void()> call_finished;
        /// The provider catalog. Unset: the catalog compiled into the program, read for each call
        /// as the gateway always has. A test sets a stand-in catalog.
        std::optional<AiProviderRegistry> registry;
    };

    explicit AiGatewayToolHandler(Services services);

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

    /// One sak_provider_gateway call; @p gate (may be empty) supplies the in-call questions.
    /// Without one, the call runs as judged and approved: nothing is asked.
    [[nodiscard]] QJsonObject run(const AiToolCallContext& context,
                                  const QJsonObject& arguments,
                                  const CallGate& gate) const;
    /// The gateway's availability check of @p arguments: {"success": true, ...}, or a failure
    /// that carries error_message. prepare() refuses on it; the panel's dispatcher checks it.
    [[nodiscard]] QJsonObject availability(const QJsonObject& arguments) const;
    /// True when a session pool is wired, so a win32_mcp_call can run.
    [[nodiscard]] bool hasSessionPool() const { return m_services.mcp_pool != nullptr; }

    /// How the gateway runs a call made in @p mode; nullopt for an invalid mode (refused).
    [[nodiscard]] static std::optional<AiProviderGatewayToolAccess> gatewayAccessFor(
        AiAccessMode mode);

private:
    [[nodiscard]] AiProviderGateway makeGateway() const;
    void prepareWin32Call(const AiProviderGateway& gateway,
                          const QJsonObject& arguments,
                          AiToolPreparation* preparation) const;
    static void prepareCatalogRead(const QJsonObject& arguments, AiToolPreparation* preparation);

    Services m_services;
};

}  // namespace sak::ai
