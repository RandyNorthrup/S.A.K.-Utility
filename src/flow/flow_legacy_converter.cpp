// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_legacy_converter.h"

#include "sak/flow/flow_document.h"
#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_schema.h"

#include <QHash>
#include <QJsonArray>

#include <utility>

namespace sak::flow {

namespace {

constexpr int kRowHeight = 100;
constexpr int kOrderStep = 10;
QString kEllipsis() {
    return QStringLiteral("...");
}

/// The old categories that are not workflow groups, and the group each becomes.
QString groupFor(const QString& category, QStringList* notes) {
    if (FlowSchema::groups().contains(category)) {
        return category;
    }
    static const QHash<QString, QString> kRenamed{
        {QStringLiteral("Troubleshooting"), QStringLiteral("Repair")},
        {QStringLiteral("Research"), QStringLiteral("Security")},
    };
    const QString group = kRenamed.value(category, QStringLiteral("Diagnostics"));
    notes->append(QStringLiteral("category %1 became group %2").arg(category, group));
    return group;
}

QString iconFor(const QString& flow_id) {
    static const QHash<QString, QString> kIcons{
        {QStringLiteral("approved-bloatware-adware-removal"), QStringLiteral("uninstall")},
        {QStringLiteral("audio-device-troubleshooting"), QStringLiteral("audio")},
        {QStringLiteral("browser-issue-cleanup"), QStringLiteral("browser")},
        {QStringLiteral("bsod-investigation"), QStringLiteral("crash")},
        {QStringLiteral("build-offline-deployment-bundle"), QStringLiteral("package")},
        {QStringLiteral("clean-uninstall"), QStringLiteral("uninstall")},
        {QStringLiteral("disk-space-cleanup-triage"), QStringLiteral("cleanup")},
        {QStringLiteral("download-offline-installer"), QStringLiteral("download")},
        {QStringLiteral("drive-health-deep-check"), QStringLiteral("drive")},
        {QStringLiteral("driver-device-troubleshooting"), QStringLiteral("device")},
        {QStringLiteral("full-pc-health-check"), QStringLiteral("health")},
        {QStringLiteral("install-app-now"), QStringLiteral("install")},
        {QStringLiteral("laptop-battery-health"), QStringLiteral("battery")},
        {QStringLiteral("malware-virus-removal"), QStringLiteral("shield")},
        {QStringLiteral("network-connectivity-repair"), QStringLiteral("network")},
        {QStringLiteral("pc-cleanup-bloatware-adware"), QStringLiteral("cleanup")},
        {QStringLiteral("printer-troubleshooting"), QStringLiteral("printer")},
        {QStringLiteral("security-advisory-check"), QStringLiteral("alert")},
        {QStringLiteral("startup-performance-triage"), QStringLiteral("startup")},
        {QStringLiteral("technician-service-report"), QStringLiteral("report")},
        {QStringLiteral("technician-tool-assisted-task"), QStringLiteral("wrench")},
        {QStringLiteral("time-sync-repair"), QStringLiteral("clock")},
        {QStringLiteral("user-profile-login-repair"), QStringLiteral("user")},
        {QStringLiteral("windows-search-index-repair"), QStringLiteral("search")},
        {QStringLiteral("windows-update-repair"), QStringLiteral("update")},
    };
    return kIcons.value(flow_id, QStringLiteral("wrench"));
}

/// @p text cut to @p max characters (ending "..."), with a note when it was cut.
QString fitted(const QString& text, int max, const QString& what, QStringList* notes) {
    QString clean = text.trimmed();
    if (clean.size() <= max) {
        return clean;
    }
    notes->append(QStringLiteral("%1 was cut to %2 characters").arg(what).arg(max));
    return clean.left(max - kEllipsis().size()).trimmed() + kEllipsis();
}

QString oneLine(const QString& text) {
    return text.simplified();
}

/// "instructions/software_install_policy.md" -> "instruction:software_install_policy".
QString guidanceFor(const QString& reference, const QString& kind) {
    QString name = reference.section(u'/', -1);
    const QString markdown = QStringLiteral(".md");
    if (name.endsWith(markdown)) {
        name.chop(markdown.size());
    }
    return kind + u':' + name;
}

QJsonArray inputsFor(const LegacyWorkflow& legacy) {
    static const QHash<QString, QString> kTypes{
        {QStringLiteral("string"), QStringLiteral("text")},
        {QStringLiteral("list"), QStringLiteral("list")},
        {QStringLiteral("path"), QStringLiteral("path")},
    };
    QJsonArray inputs;
    for (const LegacyWorkflowInput& input : legacy.required_inputs) {
        inputs.append(QJsonObject{
            {QStringLiteral("id"), input.id},
            {QStringLiteral("label"), oneLine(input.label)},
            {QStringLiteral("type"), kTypes.value(input.type, QStringLiteral("text"))},
            {QStringLiteral("required"), input.required},
        });
    }
    return inputs;
}

QJsonArray requiresFor(const LegacyWorkflow& legacy, QStringList* notes) {
    QJsonArray out;
    for (const LegacyWorkflowRequirement& item : legacy.required_software) {
        if (!FlowSchema::requireKinds().contains(item.kind) ||
            !FlowSchema::requireInstalls().contains(item.install_policy)) {
            notes->append(QStringLiteral("requirement %1 (%2) dropped").arg(item.id, item.kind));
            continue;
        }
        out.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("kind"), item.kind},
            {QStringLiteral("required"), item.required},
            {QStringLiteral("install"), item.install_policy},
        });
    }
    return out;
}

QJsonArray guidanceList(const LegacyWorkflow& legacy) {
    QJsonArray out;
    for (const QString& reference : legacy.instructions) {
        out.append(guidanceFor(reference, QStringLiteral("instruction")));
    }
    for (const QString& reference : legacy.skills) {
        out.append(guidanceFor(reference, QStringLiteral("skill")));
    }
    return out;
}

/// The node kind each phase type becomes.
QString kindFor(const LegacyWorkflowPhase& phase) {
    if (phase.type == QLatin1String("overseer")) {
        return QStringLiteral("check");
    }
    return QStringLiteral("step");
}

/// The risk of a tool step: the phase's own when it has one, raised to the class S.A.K.'s
/// policy gives the command when the phase's is lower (a gate can only be raised).
QString riskFor(const LegacyWorkflowPhase& phase, const FlowAction& action, QStringList* notes) {
    QString policy = FlowLint::defaultRisk(action, {});
    QString own = phase.risk.trimmed();
    if (FlowSchema::riskRank(own) < 0) {
        notes->append(
            QStringLiteral("%1: risk set to %2 (the phase had none)").arg(phase.id, policy));
        return policy;
    }
    if (FlowSchema::riskRank(policy) > FlowSchema::riskRank(own)) {
        notes->append(QStringLiteral("%1: risk raised from %2 to %3 to match S.A.K.'s policy class")
                          .arg(phase.id, own, policy));
        return policy;
    }
    return own;
}

void addActionFields(const LegacyWorkflowPhase& phase, QJsonObject* node, QStringList* notes) {
    QJsonObject action{
        {QStringLiteral("tool"), phase.tool},
        {QStringLiteral("operation"), phase.operation},
    };
    if (!phase.arguments.isEmpty()) {
        action.insert(QStringLiteral("args"), phase.arguments);  // byte for byte
    }
    node->insert(QStringLiteral("action"), action);
    const FlowAction typed{
        .tool = phase.tool,
        .operation = phase.operation,
        .args = phase.arguments,
    };
    node->insert(QStringLiteral("risk"), riskFor(phase, typed, notes));
}

QJsonObject nodeFor(const LegacyWorkflowPhase& phase, QStringList* notes) {
    const QString id = FlowLegacyConverter::idFor(phase.id);
    const QString title = fitted(FlowLegacyConverter::titleFor(phase.id),
                                 FlowLimits::kTitle,
                                 phase.id + QStringLiteral(" title"),
                                 notes);
    const QString body =
        fitted(phase.prompt, FlowLimits::kBody, phase.id + QStringLiteral(" prompt"), notes);
    QJsonObject node{
        {QStringLiteral("id"), id},
        {QStringLiteral("kind"), kindFor(phase)},
        {QStringLiteral("title"), title},
        {QStringLiteral("body"), body},
    };
    QString evidence = oneLine(phase.completion);
    if (!phase.expected_output.trimmed().isEmpty()) {
        evidence += QStringLiteral(" Output: %1.").arg(phase.expected_output.trimmed());
    }
    if (!evidence.trimmed().isEmpty()) {
        node.insert(QStringLiteral("evidence"),
                    fitted(evidence.trimmed(),
                           FlowLimits::kEvidence,
                           phase.id + QStringLiteral(" evidence"),
                           notes));
    }
    if (!phase.tool.trimmed().isEmpty()) {
        addActionFields(phase, &node, notes);
    } else if (!phase.risk.trimmed().isEmpty() && phase.risk != QLatin1String("none")) {
        notes->append(QStringLiteral("%1: the %2 risk of a step that runs nothing was dropped")
                          .arg(phase.id, phase.risk));
    }
    const bool always = phase.always_run || phase.type == QLatin1String("cleanup");
    if (always && node.value(QStringLiteral("kind")).toString() == QLatin1String("step")) {
        node.insert(QStringLiteral("always"), true);
    }
    return node;
}

/// The main path being built: each node added is linked from the one before it, and a gate's
/// "otherwise" way joins the node that follows the step it gates.
class Chain {
public:
    void add(QJsonObject node, const QString& label = {}) {
        const QString id = node.value(QStringLiteral("id")).toString();
        node.insert(QStringLiteral("x"), 0);
        node.insert(QStringLiteral("y"), m_row++ * kRowHeight);
        if (!m_previous.isEmpty()) {
            link(m_previous, id, label);
        }
        for (const auto& [gate, skip_label] : std::as_const(m_open_gates)) {
            link(gate, id, skip_label);
        }
        m_open_gates.clear();
        m_nodes.append(node);
        m_previous = id;
    }

    /// Add @p gate, then @p step on its @p label way; the gate's @p skip_label way goes past the
    /// step, to whatever is added next.
    void addGated(const QJsonObject& gate,
                  const QJsonObject& step,
                  const QString& label,
                  const QString& skip_label) {
        add(gate);
        const QString gate_id = gate.value(QStringLiteral("id")).toString();
        add(step, label);
        m_open_gates.append({gate_id, skip_label});
    }

    [[nodiscard]] QJsonArray nodes() const { return m_nodes; }
    [[nodiscard]] QJsonArray edges() const { return m_edges; }

private:
    void link(const QString& from, const QString& to, const QString& label) {
        QJsonObject edge{
            {QStringLiteral("from"), from},
            {QStringLiteral("to"), to},
            {QStringLiteral("type"), QStringLiteral("flow")},
        };
        if (!label.isEmpty()) {
            edge.insert(QStringLiteral("label"), label);
        }
        m_edges.append(edge);
    }

    QJsonArray m_nodes;
    QJsonArray m_edges;
    QList<std::pair<QString, QString>> m_open_gates;
    QString m_previous;
    int m_row{0};
};

/// The gate a phase condition becomes. "<phase>_succeeded" / "<phase>_failed" decide on that
/// step's result; any other flag was never set by the old runner (so the step never ran) and
/// becomes a question for the technician instead.
QJsonObject gateFor(const LegacyWorkflowPhase& phase, QString* label, QStringList* notes) {
    const QString condition = phase.condition.trimmed();
    const QString gate_id = FlowLegacyConverter::idFor(phase.id) + QStringLiteral("-gate");
    QJsonObject gate{
        {QStringLiteral("id"), gate_id},
        {QStringLiteral("kind"), QStringLiteral("decision")},
    };
    for (const QString& outcome : {QStringLiteral("succeeded"), QStringLiteral("failed")}) {
        const QString suffix = u'_' + outcome;
        if (condition.endsWith(suffix)) {
            const QString target = condition.chopped(suffix.size());
            gate.insert(QStringLiteral("title"),
                        fitted(QStringLiteral("Did %1 %2?")
                                   .arg(FlowLegacyConverter::titleFor(target).toLower(),
                                        outcome == QLatin1String("succeeded")
                                            ? QStringLiteral("succeed")
                                            : QStringLiteral("fail")),
                               FlowLimits::kTitle,
                               gate_id,
                               notes));
            gate.insert(QStringLiteral("decide"),
                        QStringLiteral("result:") + FlowLegacyConverter::idFor(target));
            *label = outcome;
            return gate;
        }
    }
    notes->append(QStringLiteral("%1: the condition %2 was never set by the old runner, so the "
                                 "step never ran; it is now the technician's choice")
                      .arg(phase.id, condition));
    gate.insert(QStringLiteral("title"),
                fitted(FlowLegacyConverter::titleFor(condition) + u'?',
                       FlowLimits::kTitle,
                       gate_id,
                       notes));
    gate.insert(QStringLiteral("decide"), QStringLiteral("technician"));
    *label = QStringLiteral("yes");
    return gate;
}

QJsonObject startNode(const LegacyWorkflow& legacy, QStringList* notes) {
    QJsonObject start{
        {QStringLiteral("id"), QStringLiteral("start")},
        {QStringLiteral("kind"), QStringLiteral("start")},
        {QStringLiteral("title"), QStringLiteral("Start")},
    };
    if (!legacy.starter_prompt.trimmed().isEmpty()) {
        start.insert(QStringLiteral("body"),
                     fitted(legacy.starter_prompt,
                            FlowLimits::kBody,
                            QStringLiteral("starter prompt"),
                            notes));
    }
    return start;
}

QJsonObject finishNode(const LegacyWorkflow& legacy, QStringList* notes) {
    QJsonArray checks;
    for (const QString& criterion : legacy.acceptance_criteria) {
        if (checks.size() == FlowLimits::kChecks) {
            notes->append(QStringLiteral("acceptance criteria past %1 were dropped")
                              .arg(FlowLimits::kChecks));
            break;
        }
        checks.append(fitted(oneLine(criterion),
                             FlowLimits::kCheck,
                             QStringLiteral("an acceptance criterion"),
                             notes));
    }
    QJsonObject finish{
        {QStringLiteral("id"), QStringLiteral("finish")},
        {QStringLiteral("kind"), QStringLiteral("output")},
        {QStringLiteral("title"), QStringLiteral("Finish and report")},
    };
    if (!checks.isEmpty()) {
        finish.insert(QStringLiteral("checks"), checks);
    }
    return finish;
}

QJsonObject headerFor(const LegacyWorkflow& legacy, const QString& id, QStringList* notes) {
    const QString name =
        fitted(oneLine(legacy.title), FlowLimits::kName, QStringLiteral("title"), notes);
    const QString group = groupFor(legacy.category, notes);
    const QString summary = fitted(
        oneLine(legacy.description), FlowLimits::kSummary, QStringLiteral("description"), notes);
    QJsonObject flow{
        {QStringLiteral("schema"), FlowSchema::kVersion},
        {QStringLiteral("name"), name},
        {QStringLiteral("group"), group},
        {QStringLiteral("icon"), iconFor(id)},
        {QStringLiteral("summary"), summary},
        {QStringLiteral("order"), 0},
    };
    flow.insert(QStringLiteral("inputs"), inputsFor(legacy));
    flow.insert(QStringLiteral("requires"), requiresFor(legacy, notes));
    flow.insert(QStringLiteral("guidance"), guidanceList(legacy));
    if (!legacy.role.trimmed().isEmpty() || !legacy.agents.isEmpty()) {
        notes->append(QStringLiteral("role and agents dropped"));
    }
    return flow;
}

}  // namespace

QString FlowLegacyConverter::idFor(const QString& legacy_id) {
    QString id = legacy_id.trimmed().toLower();
    id.replace(u'_', u'-');
    return id;
}

QString FlowLegacyConverter::titleFor(const QString& legacy_id) {
    QString title = legacy_id.trimmed();
    title.replace(u'_', u' ');
    if (!title.isEmpty()) {
        title.front() = title.front().toUpper();
    }
    return title;
}

FlowConversion FlowLegacyConverter::convert(const LegacyWorkflow& legacy) {
    FlowConversion out;
    out.id = idFor(legacy.id);
    QJsonObject flow = headerFor(legacy, out.id, &out.notes);
    Chain chain;
    chain.add(startNode(legacy, &out.notes));
    for (const LegacyWorkflowPhase& phase : legacy.phases) {
        const QJsonObject node = nodeFor(phase, &out.notes);
        if (phase.condition.trimmed().isEmpty()) {
            chain.add(node);
            continue;
        }
        QString label;
        const QJsonObject gate = gateFor(phase, &label, &out.notes);
        const bool asks = gate.value(QStringLiteral("decide")) ==
                          QJsonValue(QStringLiteral("technician"));
        chain.addGated(
            gate, node, label, asks ? QStringLiteral("no") : QStringLiteral("otherwise"));
    }
    chain.add(finishNode(legacy, &out.notes));
    flow.insert(QStringLiteral("nodes"), chain.nodes());
    flow.insert(QStringLiteral("edges"), chain.edges());
    QString origin = QStringLiteral("Converted from the workflow \"%1\".").arg(legacy.id);
    if (!out.notes.isEmpty()) {
        origin += QStringLiteral(" Changes: ") + out.notes.join(QStringLiteral("; ")) + u'.';
    }
    flow.insert(QStringLiteral("origin"),
                fitted(origin, FlowLimits::kOrigin, QStringLiteral("origin"), &out.notes));
    out.flow = FlowSchema::canonical(FlowCollection::Flows, flow);
    return out;
}

}  // namespace sak::flow
