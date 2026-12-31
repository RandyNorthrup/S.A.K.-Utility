// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_document.h"
#include "sak/flow/flow_legacy_converter.h"
#include "sak/flow/flow_legacy_reader.h"
#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_schema.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

#include <expected>

using namespace sak::flow;

namespace {

/// The golden conversions: what the converter wrote when it was last reviewed.
const QString kGoldenDir = QStringLiteral(SAK_FLOW_FIXTURE_DIR "/converted");

/// The old built-ins, read as the Workflows tab reads an old file (FlowLegacyReader). One that
/// cannot be read is left out, so the count check names it.
QVector<LegacyWorkflow> builtInWorkflows() {
    QVector<LegacyWorkflow> out;
    const QDir folder(QStringLiteral(":/ai/workflows"));
    for (const QString& name :
         folder.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(folder.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const std::expected<LegacyWorkflow, QString> read = FlowLegacyReader::read(file.readAll());
        if (read) {
            out.append(*read);
        }
    }
    return out;
}

/// The tool calls of a legacy workflow in the order its phases list them.
QStringList legacyCalls(const LegacyWorkflow& legacy) {
    QStringList calls;
    for (const LegacyWorkflowPhase& phase : legacy.phases) {
        if (!phase.tool.isEmpty()) {
            calls.append(
                phase.tool + u' ' + phase.operation + u' ' +
                QString::fromUtf8(QJsonDocument(phase.arguments).toJson(QJsonDocument::Compact)));
        }
    }
    return calls;
}

/// The actions of a converted workflow in node order (the main path's order).
QStringList convertedCalls(const QJsonObject& flow) {
    QStringList calls;
    for (const QJsonValue& item : flow.value(QStringLiteral("nodes")).toArray()) {
        const QJsonObject action = item.toObject().value(QStringLiteral("action")).toObject();
        if (!action.isEmpty()) {
            calls.append(
                action.value(QStringLiteral("tool")).toString() + u' ' +
                action.value(QStringLiteral("operation")).toString() + u' ' +
                QString::fromUtf8(QJsonDocument(action.value(QStringLiteral("args")).toObject())
                                      .toJson(QJsonDocument::Compact)));
        }
    }
    return calls;
}

LegacyWorkflowPhase phase(const QString& id, const QString& type) {
    LegacyWorkflowPhase out;
    out.id = id;
    out.type = type;
    out.prompt = QStringLiteral("Do ") + id + u'.';
    out.completion = id + QStringLiteral(" is done.");
    return out;
}

LegacyWorkflow sample() {
    LegacyWorkflow legacy;
    legacy.id = QStringLiteral("sample_repair");
    legacy.title = QStringLiteral("Sample Repair");
    legacy.role = QStringLiteral("Technician");
    legacy.category = QStringLiteral("Troubleshooting");
    legacy.description = QStringLiteral("A sample.");
    legacy.starter_prompt = QStringLiteral("Repair the sample.");
    LegacyWorkflowPhase scan = phase(QStringLiteral("scan"), QStringLiteral("tool_action"));
    scan.tool = QStringLiteral("run_powershell");
    scan.operation = QStringLiteral("diagnose");
    scan.arguments =
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Get-Service w32time")}};
    scan.risk = QStringLiteral("read_only");
    LegacyWorkflowPhase gate = phase(QStringLiteral("approval_gate"), QStringLiteral("overseer"));
    LegacyWorkflowPhase fix = phase(QStringLiteral("fix"), QStringLiteral("tool_action"));
    fix.tool = QStringLiteral("run_powershell");
    fix.operation = QStringLiteral("repair");
    fix.arguments =
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Restart-Service w32time")}};
    fix.risk = QStringLiteral("read_only");  // below the policy class: the converter raises it
    fix.condition = QStringLiteral("approval_gate_succeeded");
    LegacyWorkflowPhase extra = phase(QStringLiteral("research"), QStringLiteral("delegate"));
    extra.condition = QStringLiteral("never_set_flag");
    LegacyWorkflowPhase cleanup = phase(QStringLiteral("cleanup"), QStringLiteral("cleanup"));
    legacy.phases = {scan, gate, fix, extra, cleanup};
    legacy.acceptance_criteria = {QStringLiteral("The service runs.")};
    return legacy;
}

QJsonObject nodeById(const QJsonObject& flow, const QString& id) {
    for (const QJsonValue& item : flow.value(QStringLiteral("nodes")).toArray()) {
        if (item.toObject().value(QStringLiteral("id")).toString() == id) {
            return item.toObject();
        }
    }
    return {};
}

/// An old workflow file with the id "a" and the title "A": @p extra fields, then @p phases.
QByteArray oldFile(const QByteArray& phases, const QByteArray& extra = {}) {
    return R"({"schema_version":1,"id":"a","title":"A",)" + extra + R"("phases":)" + phases + "}";
}

/// Why FlowLegacyReader refuses @p bytes; empty when it reads them.
QString refusalOf(const QByteArray& bytes) {
    const std::expected<LegacyWorkflow, QString> read = FlowLegacyReader::read(bytes);
    return read ? QString() : read.error();
}

bool hasEdge(const QJsonObject& flow,
             const QString& from,
             const QString& to,
             const QString& label) {
    for (const QJsonValue& item : flow.value(QStringLiteral("edges")).toArray()) {
        const QJsonObject edge = item.toObject();
        if (edge.value(QStringLiteral("from")).toString() == from &&
            edge.value(QStringLiteral("to")).toString() == to &&
            edge.value(QStringLiteral("label")).toString() == label) {
            return true;
        }
    }
    return false;
}

}  // namespace

class FlowConverterTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void idsAndTitles();
    void readerReadsTheOldFormatAsTheOldLoaderDid();
    void readerRefusesWhatTheOldLoaderRefused();
    void mapsPhaseTypes();
    void conditionsBecomeGates();
    void riskIsRaisedToThePolicyClassAndNoted();
    void everyBuiltInConvertsCleanly();
    void everyBuiltInKeepsItsToolCallsByteForByte();
    void everyBuiltInMatchesItsGoldenConversion();
};

void FlowConverterTests::idsAndTitles() {
    QCOMPARE(FlowLegacyConverter::idFor(QStringLiteral("full_pc_health_check")),
             QStringLiteral("full-pc-health-check"));
    QCOMPARE(FlowLegacyConverter::titleFor(QStringLiteral("collect_evidence")),
             QStringLiteral("Collect evidence"));
}

void FlowConverterTests::readerReadsTheOldFormatAsTheOldLoaderDid() {
    const QByteArray phases = R"([
        {"id": " scan ", "type": "tool_action", "tool": "run_powershell", "operation": "diagnose",
         "arguments": {"command": "Get-ChildItem $env:TEMP"}, "prompt": "Scan."},
        {"id": "tidy_up", "type": "cleanup", "prompt": "Tidy."}])";
    const QByteArray extra = R"("instructions": ["instructions/evidence_policy.md", "", " "],
        "required_inputs": [{"id": "folder", "type": "path", "required": true}, "not an object"],
        "agents": [{"id": "writer"}], )";
    const std::expected<LegacyWorkflow, QString> read =
        FlowLegacyReader::read(oldFile(phases, extra));
    QVERIFY2(read.has_value(), qPrintable(read ? QString() : read.error()));
    QCOMPARE(read->id, QStringLiteral("a"));
    QCOMPARE(read->instructions, QStringList{QStringLiteral("instructions/evidence_policy.md")});
    QCOMPARE(read->required_inputs.size(), 1);
    QVERIFY(read->required_inputs.first().required);
    QCOMPARE(read->agents, QStringList{QStringLiteral("writer")});
    QCOMPARE(read->phases.size(), 2);
    QCOMPARE(read->phases.first().id, QStringLiteral("scan"));
    QCOMPARE(read->phases.first().arguments.value(QStringLiteral("command")).toString(),
             QStringLiteral("Get-ChildItem $env:TEMP"));
    // A cleanup phase always ran in the old runner, with or without its flag.
    QVERIFY(!read->phases.first().always_run);
    QVERIFY(read->phases.last().always_run);
}

void FlowConverterTests::readerRefusesWhatTheOldLoaderRefused() {
    const QByteArray one = R"([{"id": "s", "type": "delegate", "prompt": "Scan."}])";
    QVERIFY(refusalOf(oldFile(one)).isEmpty());
    QVERIFY(refusalOf("not json").contains(QStringLiteral("not a workflow file")));
    QVERIFY(refusalOf(oldFile(one).replace("\"schema_version\":1", "\"schema_version\":2"))
                .contains(QStringLiteral("schema_version is 2")));
    QVERIFY(refusalOf(oldFile(one).replace("\"id\":\"a\",", "")).contains(QStringLiteral("no id")));
    QVERIFY(refusalOf(oldFile("[]")).contains(QStringLiteral("no phases")));
    QVERIFY(
        refusalOf(oldFile(R"([{"id": "s", "type": "delegate"}, {"id": "s", "type": "delegate"}])"))
            .contains(QStringLiteral("two phases")));
    QVERIFY(refusalOf(oldFile(R"([{"id": "s", "type": "tool-action"}])"))
                .contains(QStringLiteral("did not know")));
    // A mistyped arguments block would read as none and run a step with no command.
    QVERIFY(
        refusalOf(oldFile(R"([{"id": "s", "type": "tool_action", "arguments": "Get-Service"}])"))
            .contains(QStringLiteral("not an object")));
    // A "required" that is not a bool would read as false and drop the input from the required set.
    QVERIFY(refusalOf(oldFile(one, R"("required_inputs": [{"id": "x", "required": "true"}], )"))
                .contains(QStringLiteral("not true or false")));
}

void FlowConverterTests::mapsPhaseTypes() {
    const FlowConversion converted = FlowLegacyConverter::convert(sample());
    QCOMPARE(converted.id, QStringLiteral("sample-repair"));
    const QJsonObject& flow = converted.flow;
    QCOMPARE(flow.value(QStringLiteral("group")).toString(), QStringLiteral("Repair"));
    QVERIFY(!flow.contains(QStringLiteral("role")));
    QCOMPARE(nodeById(flow, QStringLiteral("start")).value(QStringLiteral("body")).toString(),
             QStringLiteral("Repair the sample."));
    QCOMPARE(
        nodeById(flow, QStringLiteral("approval-gate")).value(QStringLiteral("kind")).toString(),
        QStringLiteral("check"));
    QVERIFY(nodeById(flow, QStringLiteral("cleanup")).value(QStringLiteral("always")).toBool());
    QVERIFY(!nodeById(flow, QStringLiteral("research")).contains(QStringLiteral("action")));
    QCOMPARE(nodeById(flow, QStringLiteral("finish"))
                 .value(QStringLiteral("checks"))
                 .toArray()
                 .first()
                 .toString(),
             QStringLiteral("The service runs."));
    QVERIFY(converted.notes.contains(QStringLiteral("role and agents dropped")));
    const auto findings = FlowSchema::validate(FlowCollection::Flows, converted.id, flow);
    QVERIFY2(findings.isEmpty(),
             qPrintable(findings.value(0).path + u' ' + findings.value(0).message));
}

void FlowConverterTests::conditionsBecomeGates() {
    const QJsonObject flow = FlowLegacyConverter::convert(sample()).flow;
    const QJsonObject gate = nodeById(flow, QStringLiteral("fix-gate"));
    QCOMPARE(gate.value(QStringLiteral("decide")).toString(),
             QStringLiteral("result:approval-gate"));
    QVERIFY(hasEdge(flow, QStringLiteral("approval-gate"), QStringLiteral("fix-gate"), {}));
    QVERIFY(hasEdge(
        flow, QStringLiteral("fix-gate"), QStringLiteral("fix"), QStringLiteral("succeeded")));
    // The gate's other way skips the step, landing where the step's own way out lands.
    QVERIFY(hasEdge(flow,
                    QStringLiteral("fix-gate"),
                    QStringLiteral("research-gate"),
                    QStringLiteral("otherwise")));
    QVERIFY(hasEdge(flow, QStringLiteral("fix"), QStringLiteral("research-gate"), {}));
    const QJsonObject asked = nodeById(flow, QStringLiteral("research-gate"));
    QCOMPARE(asked.value(QStringLiteral("decide")).toString(), QStringLiteral("technician"));
    QVERIFY(hasEdge(
        flow, QStringLiteral("research-gate"), QStringLiteral("research"), QStringLiteral("yes")));
    QVERIFY(hasEdge(
        flow, QStringLiteral("research-gate"), QStringLiteral("cleanup"), QStringLiteral("no")));
}

void FlowConverterTests::riskIsRaisedToThePolicyClassAndNoted() {
    const FlowConversion converted = FlowLegacyConverter::convert(sample());
    QCOMPARE(
        nodeById(converted.flow, QStringLiteral("scan")).value(QStringLiteral("risk")).toString(),
        QStringLiteral("read_only"));
    QCOMPARE(
        nodeById(converted.flow, QStringLiteral("fix")).value(QStringLiteral("risk")).toString(),
        QStringLiteral("system_change"));
    QVERIFY(converted.notes.join(u'|').contains(QStringLiteral("fix: risk raised from read_only")));
    QVERIFY(converted.flow.value(QStringLiteral("origin"))
                .toString()
                .contains(QStringLiteral("risk raised")));
}

void FlowConverterTests::everyBuiltInConvertsCleanly() {
    const QVector<LegacyWorkflow> legacy = builtInWorkflows();
    QCOMPARE(legacy.size(), 25);
    QHash<QString, QJsonObject> flows;
    for (const LegacyWorkflow& workflow : legacy) {
        const FlowConversion converted = FlowLegacyConverter::convert(workflow);
        flows.insert(converted.id, converted.flow);
        // Written beside the test's results so a reviewer (and a golden refresh) can read them.
        QDir().mkpath(QStringLiteral("flow-conversions"));
        QFile out(QStringLiteral("flow-conversions/%1.json").arg(converted.id));
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(FlowSchema::canonicalBytes(FlowCollection::Flows, converted.flow));
    }
    const FlowLintReport report = FlowLint::run({flows, {}, {}}, {});
    // Two old built-ins ran a step with a 5400-second timeout, which the command family refuses
    // (5 to 3600). Converted byte for byte, they keep it and the check says so; the shipped
    // built-ins (resources/flows/store) carry 3600. Exactly those two findings are expected.
    const QSet<QString> expected_timeouts{
        FlowSchema::fileOf(FlowCollection::Flows, QStringLiteral("malware-virus-removal")) +
            QStringLiteral(" nodes/defender-quick-scan/action/args/timeout_seconds"),
        FlowSchema::fileOf(FlowCollection::Flows, QStringLiteral("windows-update-repair")) +
            QStringLiteral(" nodes/execute-repair/action/args/timeout_seconds"),
    };
    QSet<QString> timeouts;
    QStringList errors;
    for (const FlowLintFinding& finding : report.of(QString::fromLatin1(FlowLint::kError))) {
        if (finding.message.contains(QStringLiteral("outside 5 to 3600"))) {
            timeouts.insert(finding.file + u' ' + finding.path);
            continue;
        }
        errors.append(finding.file + u' ' + finding.rule + u' ' + finding.path + u' ' +
                      finding.message);
    }
    QVERIFY2(errors.isEmpty(), qPrintable(errors.join(u'\n')));
    QCOMPARE(timeouts, expected_timeouts);
}

void FlowConverterTests::everyBuiltInKeepsItsToolCallsByteForByte() {
    for (const LegacyWorkflow& workflow : builtInWorkflows()) {
        const FlowConversion converted = FlowLegacyConverter::convert(workflow);
        QCOMPARE(convertedCalls(converted.flow), legacyCalls(workflow));
    }
}

void FlowConverterTests::everyBuiltInMatchesItsGoldenConversion() {
    QStringList differ;
    for (const LegacyWorkflow& workflow : builtInWorkflows()) {
        const FlowConversion converted = FlowLegacyConverter::convert(workflow);
        QFile golden(kGoldenDir + u'/' + converted.id + QStringLiteral(".json"));
        const QByteArray expected = golden.open(QIODevice::ReadOnly) ? golden.readAll()
                                                                     : QByteArray();
        QByteArray actual = FlowSchema::canonicalBytes(FlowCollection::Flows, converted.flow);
        if (expected.isEmpty() || QByteArray(expected).replace("\r\n", "\n") != actual) {
            differ.append(converted.id);
        }
    }
    QVERIFY2(differ.isEmpty(),
             qPrintable(
                 QStringLiteral("conversion differs from the golden (see flow-conversions/): ") +
                 differ.join(QStringLiteral(", "))));
}

QTEST_GUILESS_MAIN(FlowConverterTests)
#include "test_flow_converter.moc"
