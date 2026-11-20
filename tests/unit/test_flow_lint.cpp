// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_lint.h"

#include "flow_test_support.h"

#include <QJsonArray>
#include <QTest>

#include <utility>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kId = QStringLiteral("disk-check");

std::optional<sak::AppActionDescriptor> fakeAction(const QString& id) {
    sak::AppActionDescriptor descriptor;
    descriptor.id = id;
    if (id == QLatin1String("diagnostics.smart_scan")) {
        descriptor.read_only = true;
        return descriptor;
    }
    if (id == QLatin1String("disk.wipe")) {
        descriptor.mutating = true;
        descriptor.destructive = true;
        descriptor.catastrophic = true;
        return descriptor;
    }
    return std::nullopt;
}

FlowLintContext context() {
    FlowLintContext out;
    out.action_lookup = fakeAction;
    return out;
}

FlowLintReport lintOne(const QJsonObject& flow,
                       const QHash<QString, QJsonObject>& parts = {},
                       const FlowLintContext& with = context()) {
    return FlowLint::run({{{kId, flow}}, parts, {}}, with);
}

QString describe(const FlowLintReport& report) {
    QStringList lines;
    for (const FlowLintFinding& finding : report.findings) {
        lines.append(QStringLiteral("%1 %2 %3: %4")
                         .arg(finding.level, finding.rule, finding.path, finding.message));
    }
    return lines.join(u'\n');
}

bool has(const FlowLintReport& report, const QString& rule, const QString& path = {}) {
    for (const FlowLintFinding& finding : report.findings) {
        if (finding.rule == rule && (path.isEmpty() || finding.path == path)) {
            return true;
        }
    }
    return false;
}

/// The messages of @p report's findings under @p rule.
QStringList messagesOf(const FlowLintReport& report, const QString& rule) {
    QStringList messages;
    for (const FlowLintFinding& finding : report.findings) {
        if (finding.rule == rule) {
            messages.append(finding.message);
        }
    }
    return messages;
}

QJsonObject withScan(const QJsonObject& scan) {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(1, scan);
    flow.insert(QStringLiteral("nodes"), nodes);
    return flow;
}

QJsonObject appActionStep(const QString& action_id, const QString& risk) {
    QJsonObject step =
        node(QStringLiteral("scan"), QStringLiteral("step"), QStringLiteral("Scan"), 1);
    step.insert(QStringLiteral("action"),
                QJsonObject{{QStringLiteral("tool"), QStringLiteral("sak_app_action")},
                            {QStringLiteral("operation"), QStringLiteral("run")},
                            {QStringLiteral("args"),
                             QJsonObject{{QStringLiteral("id"), action_id}}}});
    step.insert(QStringLiteral("risk"), risk);
    return step;
}

/// begin -> scan -> gate (decision) -> fixed / failed outputs.
QJsonObject decisionFlow(const QString& decide,
                         const QString& first_label,
                         const QString& second_label) {
    QJsonObject gate = node(QStringLiteral("gate"),
                            QStringLiteral("decision"),
                            QStringLiteral("Did the scan pass?"),
                            2);
    gate.insert(QStringLiteral("decide"), decide);
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Get-Volume"),
                       QStringLiteral("read_only"),
                       1),
            gate,
            node(QStringLiteral("good"), QStringLiteral("output"), QStringLiteral("Healthy"), 3),
            node(QStringLiteral("bad"), QStringLiteral("output"), QStringLiteral("Failing"), 4)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                   edge(QStringLiteral("scan"), QStringLiteral("gate")),
                   edge(QStringLiteral("gate"),
                        QStringLiteral("good"),
                        QStringLiteral("flow"),
                        first_label),
                   edge(QStringLiteral("gate"),
                        QStringLiteral("bad"),
                        QStringLiteral("flow"),
                        second_label)});
}

}  // namespace

class FlowLintTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanFlowHasNoFindings();
    void riskBelowTheCommandsClassIsAnError();
    void catastrophicCommandNeedsCatastrophicRisk();
    void appActionRiskComesFromItsDescriptor();
    void startStepMustBeExactlyOne();
    void unreachableStepIsAnError();
    void danglingReferencesAreErrors();
    void gotoEndsThePath();
    void resultDecisionNeedsSucceededAndFailed();
    void technicianDecisionNeedsLabelledChoices();
    void decisionWithTooFewWaysOutSaysHowManyInWords();
    void resultDecisionMustNameAStepThatRuns();
    void unknownActionAndRawShellSwitch();
    void unsafeShellTemplatesAreErrors();
    void unknownPlaceholdersAreErrors();
    void listItemsExpandOverOneListInputOnly();
    void secretsInTextAreErrors();
    void readabilityWarnings();
    void schemaErrorStopsTheOtherChecks();
    void readErrorsAreReported();
};

void FlowLintTests::cleanFlowHasNoFindings() {
    const FlowLintReport report = lintOne(minimalFlow());
    QVERIFY2(!report.failed(true), qPrintable(describe(report)));
}

void FlowLintTests::riskBelowTheCommandsClassIsAnError() {
    const FlowLintReport report =
        lintOne(withScan(actionStep(QStringLiteral("scan"),
                                    QStringLiteral("Remove-Item C:\\Temp\\x"),
                                    QStringLiteral("read_only"),
                                    1)));
    QVERIFY2(has(report, QStringLiteral("risk-too-low"), QStringLiteral("nodes/scan/risk")),
             qPrintable(describe(report)));
    QVERIFY(report.failed(false));
    const FlowLintReport raised =
        lintOne(withScan(actionStep(QStringLiteral("scan"),
                                    QStringLiteral("Remove-Item C:\\Temp\\x"),
                                    QStringLiteral("system_change"),
                                    1)));
    QVERIFY2(!has(raised, QStringLiteral("risk-too-low")), qPrintable(describe(raised)));
}

void FlowLintTests::catastrophicCommandNeedsCatastrophicRisk() {
    const QString wipe = QStringLiteral("Clear-Disk -Number 3 -RemoveData");
    QVERIFY(has(lintOne(withScan(
                    actionStep(QStringLiteral("scan"), wipe, QStringLiteral("destructive"), 1))),
                QStringLiteral("risk-too-low")));
    QVERIFY(!has(lintOne(withScan(
                     actionStep(QStringLiteral("scan"), wipe, QStringLiteral("catastrophic"), 1))),
                 QStringLiteral("risk-too-low")));
}

void FlowLintTests::appActionRiskComesFromItsDescriptor() {
    QVERIFY(!lintOne(withScan(appActionStep(QStringLiteral("diagnostics.smart_scan"),
                                            QStringLiteral("read_only"))))
                 .failed(true));
    QVERIFY(has(lintOne(withScan(
                    appActionStep(QStringLiteral("disk.wipe"), QStringLiteral("system_change")))),
                QStringLiteral("risk-too-low")));
    const FlowAction wipe{QStringLiteral("sak_app_action"),
                          QStringLiteral("run"),
                          QJsonObject{{QStringLiteral("id"), QStringLiteral("disk.wipe")}}};
    QCOMPARE(FlowLint::defaultRisk(wipe, fakeAction), QStringLiteral("catastrophic"));
    const FlowAction install{QStringLiteral("sak_package_manager"), QStringLiteral("install"), {}};
    QCOMPARE(FlowLint::defaultRisk(install, fakeAction), QStringLiteral("system_change"));
    const FlowAction search{QStringLiteral("sak_package_manager"), QStringLiteral("search"), {}};
    QCOMPARE(FlowLint::defaultRisk(search, fakeAction), QStringLiteral("read_only"));
}

void FlowLintTests::startStepMustBeExactlyOne() {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.append(
        node(QStringLiteral("again"), QStringLiteral("start"), QStringLiteral("Again"), 3));
    flow.insert(QStringLiteral("nodes"), nodes);
    QVERIFY(has(lintOne(flow), QStringLiteral("start")));
    nodes.removeAt(0);
    nodes.removeLast();
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("scan"), QStringLiteral("report"))});
    QVERIFY(has(lintOne(flow), QStringLiteral("start")));
}

void FlowLintTests::unreachableStepIsAnError() {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan"))});
    QVERIFY(has(lintOne(flow), QStringLiteral("unreachable"), QStringLiteral("nodes/report")));
}

void FlowLintTests::danglingReferencesAreErrors() {
    QJsonObject jump = node(
        QStringLiteral("report"), QStringLiteral("goto"), QStringLiteral("Open the cleanup"), 2);
    jump.insert(QStringLiteral("goto"), QStringLiteral("no-such-flow"));
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(2, jump);
    QJsonObject uses{{QStringLiteral("id"), QStringLiteral("rp")},
                     {QStringLiteral("part"), QStringLiteral("part-gone")},
                     {QStringLiteral("x"), 0},
                     {QStringLiteral("y"), 300}};
    nodes.append(uses);
    flow.insert(QStringLiteral("nodes"), nodes);
    QJsonArray edges = flow.value(QStringLiteral("edges")).toArray();
    edges.append(edge(QStringLiteral("scan"), QStringLiteral("rp")));
    flow.insert(QStringLiteral("edges"), edges);
    const FlowLintReport report = lintOne(flow);
    QVERIFY(has(report, QStringLiteral("dangling-ref"), QStringLiteral("nodes/report")));
    QVERIFY(has(report, QStringLiteral("dangling-ref"), QStringLiteral("nodes/rp")));
}

void FlowLintTests::gotoEndsThePath() {
    QJsonObject jump =
        node(QStringLiteral("scan"), QStringLiteral("goto"), QStringLiteral("Go"), 1);
    jump.insert(QStringLiteral("goto"), QStringLiteral("other-flow"));
    QJsonObject flow = withScan(jump);
    const QJsonObject other = minimalFlow(QStringLiteral("Other"));
    const FlowLintReport report =
        FlowLint::run({{{kId, flow}, {QStringLiteral("other-flow"), other}}, {}, {}}, context());
    QVERIFY2(has(report, QStringLiteral("goto-outgoing"), QStringLiteral("edges/scan>report")),
             qPrintable(describe(report)));
}

void FlowLintTests::resultDecisionNeedsSucceededAndFailed() {
    const FlowLintReport good = lintOne(decisionFlow(
        QStringLiteral("result:scan"), QStringLiteral("succeeded"), QStringLiteral("failed")));
    QVERIFY2(!good.failed(true), qPrintable(describe(good)));
    const FlowLintReport gate = lintOne(decisionFlow(
        QStringLiteral("result:scan"), QStringLiteral("failed"), QStringLiteral("otherwise")));
    QVERIFY2(!gate.failed(true), qPrintable(describe(gate)));
    QVERIFY(has(lintOne(decisionFlow(QStringLiteral("result:scan"),
                                     QStringLiteral("yes"),
                                     QStringLiteral("failed"))),
                QStringLiteral("decision-edges")));
    QVERIFY(has(lintOne(decisionFlow(QStringLiteral("result:scan"),
                                     QStringLiteral("failed"),
                                     QStringLiteral("failed"))),
                QStringLiteral("decision-edges")));
}

void FlowLintTests::technicianDecisionNeedsLabelledChoices() {
    QVERIFY(!lintOne(decisionFlow(QStringLiteral("technician"),
                                  QStringLiteral("Healthy"),
                                  QStringLiteral("Failing")))
                 .failed(true));
    QVERIFY(has(
        lintOne(decisionFlow(QStringLiteral("technician"), QStringLiteral("Healthy"), QString())),
        QStringLiteral("decision-edges")));
}

void FlowLintTests::decisionWithTooFewWaysOutSaysHowManyInWords() {
    // A technician's decision with one way out, and a result decision with none: the count is
    // said in words, never as "way(s)" (test_plural_placeholders).
    QJsonObject one_way = decisionFlow(QStringLiteral("technician"),
                                       QStringLiteral("Healthy"),
                                       QStringLiteral("Failing"));
    QJsonArray edges = one_way.value(QStringLiteral("edges")).toArray();
    edges.removeLast();
    one_way.insert(QStringLiteral("edges"), edges);
    const FlowLintReport technician = lintOne(one_way);
    QVERIFY2(messagesOf(technician, QStringLiteral("decision-edges"))
                 .contains(QStringLiteral("a decision needs at least two ways out; it has one")),
             qPrintable(describe(technician)));

    QJsonObject no_way = decisionFlow(QStringLiteral("result:scan"),
                                      QStringLiteral("succeeded"),
                                      QStringLiteral("failed"));
    edges = no_way.value(QStringLiteral("edges")).toArray();
    edges.removeLast();
    edges.removeLast();
    no_way.insert(QStringLiteral("edges"), edges);
    const FlowLintReport result = lintOne(no_way);
    QVERIFY2(messagesOf(result, QStringLiteral("decision-edges"))
                 .contains(QStringLiteral("a decision needs at least one way out; it has none")),
             qPrintable(describe(result)));
}

void FlowLintTests::resultDecisionMustNameAStepThatRuns() {
    QVERIFY(has(lintOne(decisionFlow(QStringLiteral("result:begin"),
                                     QStringLiteral("succeeded"),
                                     QStringLiteral("failed"))),
                QStringLiteral("decide-target")));
    QVERIFY(has(lintOne(decisionFlow(QStringLiteral("result:ghost"),
                                     QStringLiteral("succeeded"),
                                     QStringLiteral("failed"))),
                QStringLiteral("decide-target")));
}

void FlowLintTests::unknownActionAndRawShellSwitch() {
    QVERIFY(has(lintOne(withScan(appActionStep(QStringLiteral("disk.not_real"),
                                               QStringLiteral("system_change")))),
                QStringLiteral("unknown-action")));
    FlowLintContext no_shell = context();
    no_shell.allow_raw_shell = false;
    QVERIFY(has(lintOne(minimalFlow(), {}, no_shell), QStringLiteral("raw-shell")));
    QVERIFY(!has(lintOne(minimalFlow()), QStringLiteral("raw-shell")));
}

void FlowLintTests::unsafeShellTemplatesAreErrors() {
    QJsonObject flow = withScan(actionStep(QStringLiteral("scan"),
                                           QStringLiteral("Get-Item ${user_message}"),
                                           QStringLiteral("read_only"),
                                           1));
    QVERIFY(has(lintOne(flow), QStringLiteral("unsafe-template")));
    flow = withScan(actionStep(QStringLiteral("scan"),
                               QStringLiteral("Get-Item '${user_message}'"),
                               QStringLiteral("read_only"),
                               1));
    QVERIFY2(!has(lintOne(flow), QStringLiteral("unsafe-template")),
             qPrintable(describe(lintOne(flow))));
    QJsonObject cmd =
        node(QStringLiteral("scan"), QStringLiteral("step"), QStringLiteral("Dir"), 1);
    cmd.insert(QStringLiteral("action"),
               shellAction(QStringLiteral("dir \"${user_message}\""), QStringLiteral("run_cmd")));
    cmd.insert(QStringLiteral("risk"), QStringLiteral("read_only"));
    QVERIFY(has(lintOne(withScan(cmd)), QStringLiteral("unsafe-template")));
}

void FlowLintTests::unknownPlaceholdersAreErrors() {
    QJsonObject flow = withScan(actionStep(QStringLiteral("scan"),
                                           QStringLiteral("Get-Item '${nobody}'"),
                                           QStringLiteral("read_only"),
                                           1));
    QVERIFY(has(lintOne(flow), QStringLiteral("unknown-placeholder")));
    flow.insert(QStringLiteral("inputs"),
                QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("nobody")},
                                       {QStringLiteral("label"), QStringLiteral("Who")},
                                       {QStringLiteral("type"), QStringLiteral("text")}}});
    QVERIFY(!has(lintOne(flow), QStringLiteral("unknown-placeholder")));
    QJsonObject second = actionStep(QStringLiteral("hash-file"),
                                    QStringLiteral("Get-FileHash '${result_scan_path}'"),
                                    QStringLiteral("read_only"),
                                    2);
    QJsonObject chained = minimalFlow();
    QJsonArray nodes = chained.value(QStringLiteral("nodes")).toArray();
    nodes.replace(2, second);
    chained.insert(QStringLiteral("nodes"), nodes);
    chained.insert(QStringLiteral("edges"),
                   QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                              edge(QStringLiteral("scan"), QStringLiteral("hash-file"))});
    const FlowLintReport report = lintOne(chained);
    QVERIFY2(!has(report, QStringLiteral("unknown-placeholder")), qPrintable(describe(report)));
    QVERIFY(FlowLint::placeholdersIn(second.value(QStringLiteral("action")))
                .contains(QStringLiteral("result_scan_path")));
}

// An item of a list in a step's arguments may be expanded over one list input, named as a whole
// value; a text input there, two list inputs, or a list input inside a longer value is an error.
void FlowLintTests::listItemsExpandOverOneListInputOnly() {
    const auto withItem = [](const QJsonObject& item) {
        QJsonObject step =
            node(QStringLiteral("scan"), QStringLiteral("step"), QStringLiteral("Bundle"), 1);
        step.insert(QStringLiteral("action"),
                    QJsonObject{
                        {QStringLiteral("tool"), QStringLiteral("sak_offline_downloader")},
                        {QStringLiteral("operation"), QStringLiteral("build_bundle")},
                        {QStringLiteral("args"),
                         QJsonObject{{QStringLiteral("packages"), QJsonArray{item}}}},
                    });
        step.insert(QStringLiteral("risk"), QStringLiteral("download_and_package"));
        QJsonObject flow = withScan(step);
        QJsonArray inputs;
        for (const auto& [id, type] :
             {std::pair{"ids", "list"}, std::pair{"more", "list"}, std::pair{"name", "text"}}) {
            inputs.append(QJsonObject{{QStringLiteral("id"), QString::fromLatin1(id)},
                                      {QStringLiteral("label"), QString::fromLatin1(id)},
                                      {QStringLiteral("type"), QString::fromLatin1(type)}});
        }
        flow.insert(QStringLiteral("inputs"), inputs);
        return lintOne(flow);
    };
    const auto item = [](const char* package, const char* version) {
        return QJsonObject{{QStringLiteral("package_id"), QString::fromLatin1(package)},
                           {QStringLiteral("version"), QString::fromLatin1(version)}};
    };
    const FlowLintReport list = withItem(item("${ids}", ""));
    QVERIFY2(!has(list, QStringLiteral("list-item")), qPrintable(describe(list)));
    QVERIFY(has(withItem(item("${name}", "")), QStringLiteral("list-item")));
    QVERIFY(has(withItem(item("${ids}", "${more}")), QStringLiteral("list-item")));
    QVERIFY(has(withItem(item("pre-${ids}", "")), QStringLiteral("list-item")));
}

void FlowLintTests::secretsInTextAreErrors() {
    QJsonObject scan = actionStep(
        QStringLiteral("scan"), QStringLiteral("Get-Volume"), QStringLiteral("read_only"), 1);
    scan.insert(QStringLiteral("body"), QStringLiteral("Mail the result to tech@example.com."));
    QVERIFY(has(lintOne(withScan(scan)), QStringLiteral("secret")));
    scan.insert(QStringLiteral("body"), QStringLiteral("Log in with password=hunter2hunter2."));
    QVERIFY(has(lintOne(withScan(scan)), QStringLiteral("secret")));
}

void FlowLintTests::readabilityWarnings() {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    QJsonObject report = nodes.at(2).toObject();
    report.insert(QStringLiteral("title"), QStringLiteral("New step"));
    nodes.replace(2, report);
    flow.insert(QStringLiteral("nodes"), nodes);
    QJsonArray edges = flow.value(QStringLiteral("edges")).toArray();
    edges.append(edge(QStringLiteral("report"), QStringLiteral("scan")));
    edges.append(edge(QStringLiteral("begin"), QStringLiteral("report"), QStringLiteral("attach")));
    flow.insert(QStringLiteral("edges"), edges);
    const FlowLintReport lint =
        FlowLint::run({{{kId, flow}, {QStringLiteral("disk-check-two"), minimalFlow()}},
                       {{QStringLiteral("part-restore-point"), minimalPart()}},
                       {}},
                      context());
    QVERIFY2(has(lint, QStringLiteral("placeholder")), qPrintable(describe(lint)));
    QVERIFY(has(lint, QStringLiteral("two-way")));
    QVERIFY(has(lint, QStringLiteral("attach-main")));
    QVERIFY(has(lint, QStringLiteral("unused-part")));
    QVERIFY(has(lint, QStringLiteral("duplicate-name")));
    QVERIFY2(!lint.failed(false), qPrintable(describe(lint)));
    QVERIFY(lint.failed(true));
}

void FlowLintTests::schemaErrorStopsTheOtherChecks() {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("nodes"), QJsonArray());
    const FlowLintReport report = lintOne(flow);
    QVERIFY(has(report, QStringLiteral("schema")));
    for (const FlowLintFinding& finding : report.findings) {
        QCOMPARE(finding.rule, QStringLiteral("schema"));
    }
}

void FlowLintTests::readErrorsAreReported() {
    const FlowLintReport report = FlowLint::run({{},
                                                 {},
                                                 {{QStringLiteral("store/flows/x.json"),
                                                   QStringLiteral("(document)"),
                                                   QStringLiteral("cannot be read")}}},
                                                context());
    QVERIFY(has(report, QStringLiteral("unreadable")));
    QCOMPARE(report.forFile(QStringLiteral("store/flows/x.json")).size(), 1);
}

QTEST_GUILESS_MAIN(FlowLintTests)
#include "test_flow_lint.moc"
