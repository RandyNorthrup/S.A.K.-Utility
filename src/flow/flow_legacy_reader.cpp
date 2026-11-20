// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_legacy_reader.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSet>

#include <utility>

namespace sak::flow {

namespace {

QString cleanString(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString().trimmed();
}

QStringList stringList(const QJsonObject& object, const char* key) {
    QStringList out;
    for (const QJsonValue item : object.value(QLatin1String(key)).toArray()) {
        const QString text = item.toString().trimmed();
        if (!text.isEmpty()) {
            out.append(text);
        }
    }
    return out;
}

/// The objects of the array at @p key; the old loader passed over anything else in it.
QVector<QJsonObject> objectsAt(const QJsonObject& object, const char* key) {
    QVector<QJsonObject> out;
    for (const QJsonValue item : object.value(QLatin1String(key)).toArray()) {
        if (item.isObject()) {
            out.append(item.toObject());
        }
    }
    return out;
}

/// A "required" flag present but not a JSON bool (the string "true", say) would read as false
/// and drop the input from the required set: refused, as the old loader refused it.
std::expected<bool, QString> requiredFlag(const QJsonObject& object, const QString& what) {
    const QJsonValue flag = object.value(QStringLiteral("required"));
    if (flag.isUndefined()) {
        return false;
    }
    if (!flag.isBool()) {
        return std::unexpected(QStringLiteral("%1 \"%2\" has a \"required\" that is not true or "
                                              "false")
                                   .arg(what, cleanString(object, "id")));
    }
    return flag.toBool();
}

std::expected<QVector<LegacyWorkflowInput>, QString> inputsOf(const QJsonObject& root) {
    QVector<LegacyWorkflowInput> out;
    for (const QJsonObject& object : objectsAt(root, "required_inputs")) {
        const std::expected<bool, QString> required = requiredFlag(object,
                                                                   QStringLiteral("the input"));
        if (!required) {
            return std::unexpected(required.error());
        }
        out.append(LegacyWorkflowInput{
            .id = cleanString(object, "id"),
            .label = cleanString(object, "label"),
            .type = cleanString(object, "type"),
            .required = *required,
        });
    }
    return out;
}

std::expected<QVector<LegacyWorkflowRequirement>, QString> requirementsOf(const QJsonObject& root) {
    QVector<LegacyWorkflowRequirement> out;
    for (const QJsonObject& object : objectsAt(root, "required_software")) {
        const std::expected<bool, QString> required =
            requiredFlag(object, QStringLiteral("the required software"));
        if (!required) {
            return std::unexpected(required.error());
        }
        out.append(LegacyWorkflowRequirement{
            .id = cleanString(object, "id"),
            .kind = cleanString(object, "kind"),
            .required = *required,
            .install_policy = cleanString(object, "install_policy"),
        });
    }
    return out;
}

bool isKnownPhaseType(const QString& type) {
    static const QSet<QString> kTypes{
        QStringLiteral("delegate"),
        QStringLiteral("tool_action"),
        QStringLiteral("cleanup"),
        QStringLiteral("overseer"),
    };
    return kTypes.contains(type.toLower());
}

LegacyWorkflowPhase phaseOf(const QJsonObject& object) {
    LegacyWorkflowPhase phase{
        .id = cleanString(object, "id"),
        .type = cleanString(object, "type"),
        .agent = cleanString(object, "agent"),
        .tool = cleanString(object, "tool"),
        .operation = cleanString(object, "operation"),
        .arguments = object.value(QStringLiteral("arguments")).toObject(),
        .condition = cleanString(object, "condition"),
        .prompt = cleanString(object, "prompt"),
        .expected_output = cleanString(object, "expected_output"),
        .risk = cleanString(object, "risk"),
        .completion = cleanString(object, "completion"),
        .always_run = object.value(QStringLiteral("always_run")).toBool(false),
    };
    // A cleanup phase always ran in the old runner, whatever its flag said.
    phase.always_run = phase.always_run || phase.type.toLower() == QLatin1String("cleanup");
    return phase;
}

/// Why @p object cannot be read as a phase given the ids @p seen before it, or empty.
QString phaseProblem(const QJsonObject& object, const QSet<QString>& seen) {
    const QString id = cleanString(object, "id");
    const QJsonValue arguments = object.value(QStringLiteral("arguments"));
    if (id.isEmpty()) {
        return QStringLiteral("a phase has no id");
    }
    if (seen.contains(id)) {
        return QStringLiteral("two phases have the id \"%1\"").arg(id);
    }
    if (!isKnownPhaseType(cleanString(object, "type"))) {
        return QStringLiteral(
                   "the phase \"%1\" has the type \"%2\", which the old runner did not "
                   "know")
            .arg(id, cleanString(object, "type"));
    }
    // A mistyped arguments block would read as no arguments and run a step with no command.
    if (!arguments.isUndefined() && !arguments.isObject()) {
        return QStringLiteral("the phase \"%1\" has arguments that are not an object").arg(id);
    }
    return {};
}

std::expected<QVector<LegacyWorkflowPhase>, QString> phasesOf(const QJsonObject& root) {
    QVector<LegacyWorkflowPhase> out;
    QSet<QString> seen;
    for (const QJsonObject& object : objectsAt(root, "phases")) {
        if (const QString problem = phaseProblem(object, seen); !problem.isEmpty()) {
            return std::unexpected(problem);
        }
        out.append(phaseOf(object));
        seen.insert(out.last().id);
    }
    if (out.isEmpty()) {
        return std::unexpected(QStringLiteral("it has no phases"));
    }
    return out;
}

/// Why @p root is not an old workflow at all (its version, its id, its title), or empty.
QString headerProblem(const QJsonObject& root) {
    const int version = root.value(QStringLiteral("schema_version")).toInt(0);
    if (version != FlowLegacyReader::kSchemaVersion) {
        return QStringLiteral("its schema_version is %1, not the old format's %2")
            .arg(version)
            .arg(FlowLegacyReader::kSchemaVersion);
    }
    if (cleanString(root, "id").isEmpty()) {
        return QStringLiteral("it has no id");
    }
    if (cleanString(root, "title").isEmpty()) {
        return QStringLiteral("it has no title");
    }
    return {};
}

LegacyWorkflow headerOf(const QJsonObject& root) {
    QStringList agents;
    for (const QJsonObject& agent : objectsAt(root, "agents")) {
        agents.append(cleanString(agent, "id"));
    }
    return LegacyWorkflow{
        .id = cleanString(root, "id"),
        .title = cleanString(root, "title"),
        .role = cleanString(root, "role"),
        .category = cleanString(root, "category"),
        .description = cleanString(root, "description"),
        .starter_prompt = cleanString(root, "starter_prompt"),
        .required_inputs = {},
        .required_software = {},
        .instructions = stringList(root, "instructions"),
        .skills = stringList(root, "skills"),
        .agents = agents,
        .phases = {},
        .acceptance_criteria = stringList(root, "acceptance_criteria"),
    };
}

}  // namespace

std::expected<LegacyWorkflow, QString> FlowLegacyReader::read(const QByteArray& bytes) {
    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::unexpected(QStringLiteral("it is not a workflow file (%1)")
                                   .arg(parse_error.error != QJsonParseError::NoError
                                            ? parse_error.errorString()
                                            : QStringLiteral("no object")));
    }
    const QJsonObject root = document.object();
    if (const QString problem = headerProblem(root); !problem.isEmpty()) {
        return std::unexpected(problem);
    }
    LegacyWorkflow workflow = headerOf(root);
    auto inputs = inputsOf(root);
    if (!inputs) {
        return std::unexpected(inputs.error());
    }
    auto requirements = requirementsOf(root);
    if (!requirements) {
        return std::unexpected(requirements.error());
    }
    auto phases = phasesOf(root);
    if (!phases) {
        return std::unexpected(phases.error());
    }
    workflow.required_inputs = std::move(*inputs);
    workflow.required_software = std::move(*requirements);
    workflow.phases = std::move(*phases);
    return workflow;
}

}  // namespace sak::flow
