// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_subagent_tool_handler.h"

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_multi_vendor_model_client.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/ai/ai_tool_policy.h"

#include <QDeadlineTimer>
#include <QUuid>

#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kSubagentToolName{"delegate_subagent"};
/// The policy operation a delegation is judged as (the policy allows it under every mode; the
/// sub-agent's own calls are judged each).
constexpr QLatin1StringView kDelegateOperation{"delegate"};
/// The one fixed id every sub-agent carries: there are no roles (D-C19).
constexpr QLatin1StringView kSubagentAgentId{"delegate"};

constexpr QLatin1StringView kObjectiveRequired{
    "delegate_subagent requires a non-empty 'objective'"};
constexpr QLatin1StringView kNoChildRunner{
    "delegate_subagent has no tool runner for the sub-agent's own calls"};
constexpr QLatin1StringView kNoClientMaker{
    "delegate_subagent has no model client to run the sub-agent with"};
constexpr QLatin1StringView kNoSpendLedger{
    "delegate_subagent has no spend ledger for its chat, so the sub-agent's cost could not count "
    "against the chat's cap"};

constexpr QLatin1StringView kSubagentInstructions{
    "You are a focused S.A.K. Utility sub-agent spawned by the overseer to complete ONE scoped "
    "objective. You do NOT see the chat history; rely only on the objective and whatever tools "
    "you are permitted to use. Return only the requested structured JSON result."};

QString objectiveOf(const QJsonObject& arguments) {
    return arguments.value(QStringLiteral("objective")).toString().trimmed();
}

AiToolPolicy effectivePolicyFor(const QJsonObject& arguments, const AiToolCallContext& context) {
    const AiToolPolicy requested =
        toolPolicyFromString(arguments.value(QStringLiteral("tool_policy")).toString());
    return clampToolPolicy(requested, context.session_policy);
}

AiSubagentTask taskFor(const QJsonObject& arguments,
                       const AiToolCallContext& context,
                       AiToolPolicy effective) {
    AiSubagentTask task;
    task.task_id =
        QStringLiteral("delegate_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    task.run_id = task.task_id;
    task.agent_id = QString(kSubagentAgentId);
    task.objective = objectiveOf(arguments);
    task.user_message = context.user_message;
    task.tool_policy = effective;
    task.expected_output_schema = arguments.value(QStringLiteral("expected_output")).toString();
    task.vendor_id = context.model_vendor_id;
    task.model = context.model;
    task.system_instructions = QString(kSubagentInstructions);
    return task;
}

/// The spawning call's context as each child call runs with it: the sub-agent's clamped policy
/// is the ceiling, and the lease and report sinks are the child call's own (the runner's).
AiSubagentChildScope childScopeFor(const AiSubagentTask& task,
                                   const AiToolCallContext& context,
                                   const AiSubagentToolHandler::Services& services) {
    AiSubagentChildScope scope;
    scope.context = context;
    scope.context.session_policy = task.tool_policy;
    scope.context.lease_id.clear();
    scope.parent_report = context.report;
    scope.context.report = {};
    scope.task_id = task.task_id;
    scope.lease_manager_available = services.lease_manager_available;
    // No bound (0) is the sub-agent runner's "no wall clock", never one already run out.
    scope.deadline = services.wall_clock_timeout_ms > 0
                         ? QDeadlineTimer(services.wall_clock_timeout_ms)
                         : QDeadlineTimer(QDeadlineTimer::Forever);
    scope.stop_grace_ms = services.child_stop_grace_ms;
    return scope;
}

QJsonObject resultJsonFor(const AiSubagentResult& result,
                          const AiSubagentTask& task,
                          const AiSubagentChildCallExecutor& children) {
    QJsonObject out = result.toJson();
    out.insert(QStringLiteral("success"),
               result.status == AiSubagentStatus::Complete ||
                   result.status == AiSubagentStatus::Degraded);
    out.insert(QStringLiteral("delegated_objective"), task.objective);
    out.insert(QStringLiteral("effective_tool_policy"), toolPolicyToString(task.tool_policy));
    out.insert(QStringLiteral("settled_tool_calls"), children.settledCalls());
    return out;
}

}  // namespace

AiSubagentClientMaker aiSubagentModelClientMaker(
    std::shared_ptr<const ModelCredentialSource> credentials,
    std::shared_ptr<ModelPriceBook> prices,
    const ModelVendorRegistry* vendors) {
    if (!credentials) {
        return {};
    }
    return [credentials = std::move(credentials), prices = std::move(prices), vendors](
               const AiSubagentClientRoute& route) -> std::unique_ptr<IAiModelClient> {
        auto client = std::make_unique<MultiVendorModelClient>(credentials, vendors);
        client->setEnableWebSearch(route.hosted_web_search);
        client->setPriceBook(prices);
        client->setSpendLedger(route.spend);
        return client;
    };
}

AiSubagentToolHandler::AiSubagentToolHandler(Services services)
    : m_services(std::move(services))
    , m_link(std::make_shared<const AiToolRunnerLink>(m_services.child_runner)) {}

QStringList AiSubagentToolHandler::toolNames() const {
    return {QString(kSubagentToolName)};
}

AiToolCallRequest AiSubagentToolHandler::policyRequest(const QString& tool_name,
                                                       const QJsonObject& /*arguments*/) const {
    // No command preview: the objective is the model's prose, not a command the classifiers read.
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = QString(kDelegateOperation);
    return request;
}

QString AiSubagentToolHandler::refusalFor(const QJsonObject& arguments,
                                          const AiToolCallContext& context) const {
    if (objectiveOf(arguments).isEmpty()) {
        return {kObjectiveRequired};
    }
    if (!m_link->isLinked()) {
        return {kNoChildRunner};
    }
    if (!m_services.make_client) {
        return {kNoClientMaker};
    }
    if (!context.chat_spend) {
        return {kNoSpendLedger};
    }
    return {};
}

void AiSubagentToolHandler::prepare(const QString& /*tool_name*/,
                                    const QJsonObject& arguments,
                                    const AiToolCallContext& context,
                                    AiToolPreparation* preparation) const {
    preparation->refusal = refusalFor(arguments, context);
}

QJsonObject AiSubagentToolHandler::execute(const QString& /*tool_name*/,
                                           const AiToolCallContext& context,
                                           const QJsonObject& arguments,
                                           const AiToolPolicyDecision& /*decision*/) const {
    // Checked again: a caller may run a family without its runner's prepare().
    if (const QString refusal = refusalFor(arguments, context); !refusal.isEmpty()) {
        return toolError(refusal);
    }
    const AiSubagentTask task = taskFor(arguments, context, effectivePolicyFor(arguments, context));
    AiSubagentRunner runner(nullptr);
    const AiSubagentClientRoute route{
        .spend = context.chat_spend,
        .hosted_web_search = context.hosted_web_search,
    };
    runner.setModelClientFactory([maker = m_services.make_client, route] { return maker(route); });
    AiSubagentRunnerOptions options;
    options.wall_clock_timeout_ms = m_services.wall_clock_timeout_ms;
    runner.setOptions(options);
    AiSubagentChildCallExecutor children(m_link, childScopeFor(task, context, m_services));
    runner.setToolExecutor(&children);
    const AiSubagentResult result = runner.run(task, context.cancel_token);
    return resultJsonFor(result, task, children);
}

}  // namespace sak::ai
