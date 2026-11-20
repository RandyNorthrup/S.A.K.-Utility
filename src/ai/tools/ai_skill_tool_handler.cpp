// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_skill_tool_handler.h"

#include "sak/ai/ai_skill_store.h"
#include "sak/ai/ai_tool_error.h"

#include <QJsonArray>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kSkillToolName{"sak_skill"};
constexpr QLatin1StringView kListOperation{"list"};
constexpr QLatin1StringView kLoadOperation{"load"};

/// The call's operation, trimmed and lower-cased; an omitted one is "list".
QString operationOf(const QJsonObject& arguments) {
    const QString operation =
        arguments.value(QStringLiteral("operation")).toString().trimmed().toLower();
    return operation.isEmpty() ? QString(kListOperation) : operation;
}

QJsonObject storeUnavailableResult() {
    return toolError(QStringLiteral("Skill store is not available"));
}

QJsonObject unknownOperationResult(const QString& operation) {
    QJsonObject result =
        toolError(QStringLiteral("Unknown sak_skill operation: %1").arg(operation));
    result.insert(QStringLiteral("failure_class"), QStringLiteral("invalid_operation"));
    return result;
}

}  // namespace

AiSkillToolHandler::AiSkillToolHandler(const SkillStore* skills) : m_skills(skills) {}

QStringList AiSkillToolHandler::toolNames() const {
    return {QString(kSkillToolName)};
}

AiToolCallRequest AiSkillToolHandler::policyRequest(const QString& tool_name,
                                                    const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = operationOf(arguments);
    return request;
}

void AiSkillToolHandler::prepare(const QString& /*tool_name*/,
                                 const QJsonObject& arguments,
                                 const AiToolCallContext& /*context*/,
                                 AiToolPreparation* preparation) const {
    if (m_skills == nullptr) {
        preparation->refusal =
            storeUnavailableResult().value(QStringLiteral("error_message")).toString();
        return;
    }
    const QString operation = operationOf(arguments);
    if (operation != kListOperation && operation != kLoadOperation) {
        preparation->refusal =
            unknownOperationResult(operation).value(QStringLiteral("error_message")).toString();
    }
}

QJsonObject AiSkillToolHandler::execute(const QString& /*tool_name*/,
                                        const AiToolCallContext& /*context*/,
                                        const QJsonObject& arguments,
                                        const AiToolPolicyDecision& /*decision*/) const {
    // The skill catalog is the app's, loaded once; a call reads nothing session-scoped.
    return run(arguments);
}

QJsonObject AiSkillToolHandler::run(const QJsonObject& arguments) const {
    if (m_skills == nullptr) {
        return storeUnavailableResult();
    }
    const QString operation = operationOf(arguments);
    if (operation == kListOperation) {
        return listResult();
    }
    if (operation == kLoadOperation) {
        return loadResult(arguments);
    }
    return unknownOperationResult(operation);
}

QJsonObject AiSkillToolHandler::listResult() const {
    QJsonArray catalog;
    for (const auto& skill : m_skills->skills()) {
        catalog.append(skill.toCatalogJson());
    }
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), QStringLiteral("list"));
    result.insert(QStringLiteral("skill_count"), catalog.size());
    result.insert(QStringLiteral("skills"), catalog);
    return result;
}

QJsonObject AiSkillToolHandler::loadResult(const QJsonObject& arguments) const {
    const QString id = arguments.value(QStringLiteral("skill_id")).toString().trimmed();
    const Skill* skill = m_skills->skillById(id);
    if (skill == nullptr) {
        QJsonObject result = toolError(QStringLiteral("Unknown skill id: %1").arg(id));
        result.insert(QStringLiteral("failure_class"), QStringLiteral("skill_not_found"));
        return result;
    }
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), QStringLiteral("load"));
    result.insert(QStringLiteral("id"), skill->id);
    result.insert(QStringLiteral("title"), skill->title);
    result.insert(QStringLiteral("description"), skill->description);
    result.insert(QStringLiteral("body"), skill->body);
    return result;
}

}  // namespace sak::ai
