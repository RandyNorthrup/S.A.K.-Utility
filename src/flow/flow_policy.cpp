// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// What a workflow adds to the tool runner's permission query (the author's risk, which only
// raises), and the risk class read from the engine's own classification (see flow_policy.h).

#include "sak/flow/flow_policy.h"

#include "sak/flow/flow_schema.h"

#include <QJsonDocument>

#include <optional>

namespace sak::flow {

namespace {

QString compactJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString appActionRisk(const FlowAction& action, const FlowActionLookup& lookup) {
    const std::optional<AppActionDescriptor> descriptor =
        lookup ? lookup(action.args.value(QStringLiteral("id")).toString()) : std::nullopt;
    if (!descriptor) {
        return QStringLiteral("system_change");  // unknown: never classed below a change
    }
    if (descriptor->catastrophic) {
        return QStringLiteral("catastrophic");
    }
    if (descriptor->destructive) {
        return QStringLiteral("destructive");
    }
    if (descriptor->mutating || !descriptor->read_only) {
        return QStringLiteral("system_change");
    }
    return QStringLiteral("read_only");
}

QString downloaderRisk(const QString& operation) {
    if (operation == QLatin1String("search")) {
        return QStringLiteral("web_read_only");
    }
    if (operation == QLatin1String("direct_download")) {
        return QStringLiteral("download_only");
    }
    if (operation == QLatin1String("build_bundle")) {
        return QStringLiteral("download_and_package");
    }
    return QStringLiteral("system_change");
}

/// A shell command by the policy's own tests of its text: catastrophic, a risky change, or
/// reading. Obfuscation is the engine's inspection step, not a class (see flow_policy.h).
QString shellRisk(const QString& command) {
    if (ai::commandLooksCatastrophic(command)) {
        return QStringLiteral("catastrophic");
    }
    return ai::commandLooksRiskyChange(command) ? QStringLiteral("system_change")
                                                : QStringLiteral("read_only");
}

QString classRisk(ai::AiToolClass tool_class) {
    switch (tool_class) {
    case ai::AiToolClass::Read:
        return QStringLiteral("read_only");
    case ai::AiToolClass::Network:
        return QStringLiteral("download_only");
    case ai::AiToolClass::Edit:
    case ai::AiToolClass::Shell:
    case ai::AiToolClass::Spawn:
        break;
    }
    return QStringLiteral("system_change");
}

}  // namespace

QString flowCommandPreview(const FlowAction& action) {
    if (FlowSchema::isShellTool(action.tool)) {
        return action.args.value(QStringLiteral("command")).toString();
    }
    if (action.tool == QLatin1String("sak_app_action")) {
        const QString id = action.args.value(QStringLiteral("id")).toString();
        const QJsonObject args = action.args.value(QStringLiteral("args")).toObject();
        return args.isEmpty() ? id : id + QLatin1Char(' ') + compactJson(args);
    }
    return action.operation + QLatin1Char(' ') + compactJson(action.args);
}

void flowRaiseToAuthorRisk(ai::AiPermissionQuery* query,
                           const QString& risk,
                           bool human_confirmed) {
    if (FlowSchema::riskRank(risk) < FlowSchema::riskRank(QStringLiteral("catastrophic"))) {
        return;
    }
    ai::AiToolPolicyDecision* decision = &query->policy_decision;
    if (!decision->allowed && !decision->catastrophic_change) {
        return;
    }
    decision->catastrophic_change = true;
    // The author's catastrophic is never the indirection classifier's alone, so a pinned
    // built-in step's provenance can never lift it (AiPermissionEngine's withPinnedProvenance).
    decision->catastrophic_from_indirection_only = false;
    decision->risky_change = true;
    decision->requires_lease = true;
    decision->restore_point_recommended = true;
    if (!human_confirmed) {
        decision->allowed = false;
        decision->reason = QStringLiteral(
            "Catastrophic operation blocked: an explicit human confirmation is required");
    }
}

QString flowPolicyClass(const FlowAction& action, const FlowActionLookup& lookup) {
    const std::optional<ai::AiToolClass> tool_class =
        ai::AiPermissionEngine::toolClassFor(action.tool, action.operation);
    if (!tool_class) {
        return QStringLiteral("system_change");  // the engine refuses it; never below a change
    }
    if (FlowSchema::isShellTool(action.tool)) {
        return shellRisk(action.commandText());
    }
    // The engine classes running an S.A.K. action as a change (Edit) without reading which
    // action; its descriptor says how much of one, as the action's own run handler does.
    if (action.tool == QLatin1String("sak_app_action") && *tool_class == ai::AiToolClass::Edit) {
        return appActionRisk(action, lookup);
    }
    if (action.tool == QLatin1String("sak_offline_downloader")) {
        return downloaderRisk(action.operation);
    }
    return classRisk(*tool_class);
}

}  // namespace sak::flow
