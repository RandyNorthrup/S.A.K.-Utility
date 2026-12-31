// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_gateway_tool_handler.h"

#include "sak/ai/ai_mcp_session_pool.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/ai/approval/ai_permission_engine.h"

#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kGatewayToolName{"sak_provider_gateway"};
constexpr QLatin1StringView kWin32CallOperation{"win32_mcp_call"};
/// The provider every win32_mcp_call goes to (AiProviderGateway::planWin32McpCall).
constexpr QLatin1StringView kWin32ProviderId{"win32_mcp"};
/// The card subject's kind for every call of this family.
constexpr QLatin1StringView kSubjectKind{"mcp"};
/// A win32_mcp_call with no session pool wired: nothing could run it.
constexpr QLatin1StringView kNoSessionPoolRefusal{
    "The MCP tool family has no session pool, so it cannot run a Win32 MCP tool"};
/// An availability failure that named no reason of its own.
constexpr QLatin1StringView kUnexplainedUnavailable{
    "The provider gateway refused the call without saying why"};

/// The call's operation, trimmed and lower-cased, as the gateway's runner reads it.
QString operationOf(const QJsonObject& arguments) {
    return arguments.value(QStringLiteral("operation")).toString().trimmed().toLower();
}

QString errorMessageOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString().trimmed();
}

/// The questions of a judged and approved call, none of which asks anyone. The permission judge
/// and the approval card answered before the runner started the call, so the confirmation is that
/// approval. A call never offers a restore point of its own: the restore point is the session's.
/// The chat's Unattended session (AiChatSessionHost, through ai::UnattendedSession) asks for it
/// once, when Unattended starts, and creates it through AiRestorePointService before any call
/// runs; Assisted offers none per call. Unattended still refuses desktop control inside the
/// gateway, without a question.
AiProviderGatewayToolCallbacks approvedCallbacks() {
    return AiProviderGatewayToolCallbacks{
        .confirm = [](const QString& /*title*/,
                      const QString& /*preview*/,
                      bool /*risky*/) { return true; },
        .offer_restore_point = [](const QString& /*preview*/, bool /*risky*/) { return true; },
    };
}

/// What a session rule and the card name a Win32 MCP tool by: the server, then the tool.
QString win32Target(const QString& mcp_tool) {
    return QString(kWin32ProviderId) + QLatin1Char('/') + mcp_tool;
}

/// The gateway's availability check on @p gateway, with the error it reported folded into the
/// result when the result carries none (as the panel's dispatcher always read it).
QJsonObject availabilityOn(const AiProviderGateway& gateway, const QJsonObject& arguments) {
    QString error;
    QJsonObject result = gateway.checkAvailability(arguments, &error);
    if (!error.isEmpty() && errorMessageOf(result).isEmpty()) {
        result.insert(QStringLiteral("error_message"), error);
    }
    return result;
}

}  // namespace

AiGatewayToolHandler::AiGatewayToolHandler(Services services) : m_services(std::move(services)) {}

QStringList AiGatewayToolHandler::toolNames() const {
    return {QString(kGatewayToolName)};
}

AiProviderGateway AiGatewayToolHandler::makeGateway() const {
    return m_services.registry ? AiProviderGateway(*m_services.registry) : AiProviderGateway();
}

std::optional<AiProviderGatewayToolAccess> AiGatewayToolHandler::gatewayAccessFor(
    AiAccessMode mode) {
    switch (mode) {
    case AiAccessMode::ChatAndResearch:
        return AiProviderGatewayToolAccess::ChatAndResearch;
    case AiAccessMode::AssistedFullAccess:
        return AiProviderGatewayToolAccess::AssistedFullAccess;
    case AiAccessMode::UnattendedFullAccess:
        return AiProviderGatewayToolAccess::UnattendedFullAccess;
    case AiAccessMode::Invalid:
        break;
    }
    return std::nullopt;
}

AiToolCallRequest AiGatewayToolHandler::policyRequest(const QString& tool_name,
                                                      const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = operationOf(arguments);
    // What the policy has always judged this tool by. The gateway runs no command line and asks
    // for no administrator rights, so requires_admin stays false and no call leads to a UAC
    // prompt.
    request.command_preview = arguments.value(QStringLiteral("query")).toString();
    return request;
}

QJsonObject AiGatewayToolHandler::availability(const QJsonObject& arguments) const {
    return availabilityOn(makeGateway(), arguments);
}

void AiGatewayToolHandler::prepare(const QString& /*tool_name*/,
                                   const QJsonObject& arguments,
                                   const AiToolCallContext& /*context*/,
                                   AiToolPreparation* preparation) const {
    // The check the panel's dispatcher ran in front of the call: an operation the gateway does not
    // have, a malformed envelope, a provider or tool the catalog does not hold, a missing server.
    const AiProviderGateway gateway = makeGateway();
    const QJsonObject available = availabilityOn(gateway, arguments);
    if (!available.value(QStringLiteral("success")).toBool(false)) {
        const QString reason = errorMessageOf(available);
        preparation->refusal = reason.isEmpty() ? QString(kUnexplainedUnavailable) : reason;
        return;
    }
    preparation->subject.kind = QString(kSubjectKind);
    if (operationOf(arguments) != kWin32CallOperation) {
        prepareCatalogRead(arguments, preparation);
        return;
    }
    prepareWin32Call(gateway, arguments, preparation);
}

void AiGatewayToolHandler::prepareCatalogRead(const QJsonObject& arguments,
                                              AiToolPreparation* preparation) {
    // providers, provider_status and docs_query read the catalog (and a documentation provider):
    // the judge already reads them as reads. The card names the provider asked about.
    const QString provider_id =
        arguments.value(QStringLiteral("provider_id")).toString().trimmed().toLower();
    if (!provider_id.isEmpty()) {
        preparation->subject.target = provider_id;
    }
}

void AiGatewayToolHandler::prepareWin32Call(const AiProviderGateway& gateway,
                                            const QJsonObject& arguments,
                                            AiToolPreparation* preparation) const {
    if (!hasSessionPool()) {
        preparation->refusal = QString(kNoSessionPoolRefusal);
        return;
    }
    QString error;
    const AiProviderGateway::Win32McpCallPlan plan = gateway.planWin32McpCall(arguments, &error);
    if (!error.isEmpty()) {
        preparation->refusal = std::move(error);
        return;
    }
    AiPermissionQuery& query = preparation->query;
    // Typing, clicking, a clipboard write, an extension change and every tool the gateway does
    // not classify act as the user in another app: the gateway confirms them in every mode, and
    // Unattended refuses them without a question (unattendedWin32Refusal reads the same two).
    query.desktop_control = plan.requires_confirmation ||
                            AiProviderGateway::isWin32InputTool(plan.tool_name);
    if (plan.read_only && !query.desktop_control) {
        // On the server's read-only allowlist and run under its read_only profile: the gateway
        // never confirmed one, so it is judged as the read it is. The high-risk tool and every
        // other one stay an edit, which Assisted asks before.
        query.tool_class = AiToolClass::Read;
    }
    const QString target = win32Target(plan.tool_name);
    query.rule_key = target;
    preparation->subject.target = target;
    preparation->subject.command = plan.preview;
}

QJsonObject AiGatewayToolHandler::execute(const QString& /*tool_name*/,
                                          const AiToolCallContext& context,
                                          const QJsonObject& arguments,
                                          const AiToolPolicyDecision& /*decision*/) const {
    // Judged and approved before the runner started it: nothing here asks.
    return run(context, arguments, {});
}

QJsonObject AiGatewayToolHandler::run(const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const CallGate& gate) const {
    const std::optional<AiProviderGatewayToolAccess> access = gatewayAccessFor(context.access_mode);
    if (!access) {
        return toolError(QStringLiteral("Provider gateway is disabled: invalid access mode"));
    }
    AiProviderGateway gateway = makeGateway();
    // The pool is thread-safe, so this worker may use it; the family holds it by shared
    // ownership and a running call holds the family, so it outlives the call.
    gateway.setMcpSessionPool(m_services.mcp_pool.get());
    // Stop and teardown cancel the run token; an in-flight MCP call then kills its server and
    // returns at once instead of holding the run for its whole timeout.
    gateway.setCancelCheck(context.cancelCheck());
    const AiProviderGatewayToolCallbacks callbacks = gate ? gate(context) : approvedCallbacks();
    QJsonObject result = AiProviderGatewayToolRunner::run(arguments, &gateway, *access, callbacks);
    if (m_services.call_finished) {
        m_services.call_finished();
    }
    return result;
}

}  // namespace sak::ai
