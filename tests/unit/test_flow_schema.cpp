// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_document.h"
#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_json.h"
#include "sak/flow/flow_schema.h"

#include "flow_test_support.h"

#include <QJsonArray>
#include <QTest>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

QString describe(const QVector<FlowFinding>& findings) {
    QStringList lines;
    for (const FlowFinding& finding : findings) {
        lines.append(finding.path + QStringLiteral(": ") + finding.message);
    }
    return lines.join(QStringLiteral("\n"));
}

bool hasFinding(const QVector<FlowFinding>& findings, const QString& path, const QString& text) {
    for (const FlowFinding& finding : findings) {
        if (finding.path == path && finding.message.contains(text)) {
            return true;
        }
    }
    return false;
}

QJsonObject withNode(QJsonObject flow, int index, const QJsonObject& node) {
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(index, node);
    flow.insert(QStringLiteral("nodes"), nodes);
    return flow;
}

QJsonObject scanNode() {
    return minimalFlow().value(QStringLiteral("nodes")).toArray().at(1).toObject();
}

}  // namespace

class FlowSchemaTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void minimalFlowIsValid();
    void unknownKeyIsRefused();
    void unknownNodeKeyIsRefused();
    void idRules();
    void schemaVersionMustMatch();
    void actionOnlyOnAStepAndNeedsRisk();
    void shellArgsAreChecked();
    void shellTimeoutIsTheCommandFamilysRange();
    void appActionAndDownloadArgsAreChecked();
    void decideRules();
    void inputsAreChecked();
    void edgesAreChecked();
    void textRules();
    void partRules();
    void canonicalDropsWhatSaysNothing();
    void canonicalBytesOrderKeysBySchema();
    void resolveNodeTakesThePart();
    void documentViewReadsTheFlow();
    void realStampRejectsImpossibleTimes();
    void pinNeedsAnActionAndAllItsFields();
};

void FlowSchemaTests::minimalFlowIsValid() {
    const auto findings =
        FlowSchema::validate(FlowCollection::Flows, QStringLiteral("disk-check"), minimalFlow());
    QVERIFY2(findings.isEmpty(), qPrintable(describe(findings)));
}

void FlowSchemaTests::unknownKeyIsRefused() {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("condtion"), QStringLiteral("x"));
    const auto findings =
        FlowSchema::validate(FlowCollection::Flows, QStringLiteral("disk-check"), flow);
    QVERIFY2(hasFinding(findings,
                        QStringLiteral("(document)"),
                        QStringLiteral("unknown key \"condtion\"")),
             qPrintable(describe(findings)));
}

void FlowSchemaTests::unknownNodeKeyIsRefused() {
    QJsonObject scan = scanNode();
    scan.insert(QStringLiteral("condition"), QStringLiteral("scan_succeeded"));
    const auto findings = FlowSchema::validate(FlowCollection::Flows,
                                               QStringLiteral("disk-check"),
                                               withNode(minimalFlow(), 1, scan));
    QVERIFY(hasFinding(
        findings, QStringLiteral("nodes/scan"), QStringLiteral("unknown key \"condition\"")));
}

void FlowSchemaTests::idRules() {
    QVERIFY(FlowIds::valid(QStringLiteral("disk-check")));
    QVERIFY(!FlowIds::valid(QStringLiteral("Disk-Check")));
    QVERIFY(!FlowIds::valid(QStringLiteral("disk--check")));
    QVERIFY(!FlowIds::valid(QStringLiteral("../x")));
    QVERIFY(!FlowIds::valid(QStringLiteral("con")));
    QVERIFY(!FlowIds::valid(QString(FlowIds::kMaxLength + 1, u'a')));
    QVERIFY(!FlowIds::valid(QStringLiteral("runs"), FlowCollection::Flows));
    QVERIFY(!FlowIds::valid(QStringLiteral("restore-point"), FlowCollection::Parts));
    QVERIFY(FlowIds::valid(QStringLiteral("part-restore-point"), FlowCollection::Parts));
    QVERIFY(FlowIds::validVersionName(QStringLiteral("20261119-211400-123456-0a1b2c3d")));
    QVERIFY(!FlowIds::validVersionName(QStringLiteral("20261119-211400-0a1b2c3d")));
    const auto findings =
        FlowSchema::validate(FlowCollection::Flows, QStringLiteral("Bad Id"), minimalFlow());
    QVERIFY(hasFinding(findings, QStringLiteral("(file name)"), QStringLiteral("lower-case")));
}

void FlowSchemaTests::schemaVersionMustMatch() {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("schema"), 2);
    QVERIFY(hasFinding(FlowSchema::validate(FlowCollection::Flows, QStringLiteral("a"), flow),
                       QStringLiteral("schema"),
                       QStringLiteral("not supported")));
    flow.remove(QStringLiteral("schema"));
    QVERIFY(hasFinding(FlowSchema::validate(FlowCollection::Flows, QStringLiteral("a"), flow),
                       QStringLiteral("(document)"),
                       QStringLiteral("missing \"schema\"")));
}

void FlowSchemaTests::actionOnlyOnAStepAndNeedsRisk() {
    QJsonObject scan = scanNode();
    scan.remove(QStringLiteral("risk"));
    auto findings = FlowSchema::validate(FlowCollection::Flows,
                                         QStringLiteral("a"),
                                         withNode(minimalFlow(), 1, scan));
    QVERIFY(hasFinding(findings, QStringLiteral("nodes/scan"), QStringLiteral("missing \"risk\"")));

    QJsonObject report = minimalFlow().value(QStringLiteral("nodes")).toArray().at(2).toObject();
    report.insert(QStringLiteral("action"), shellAction(QStringLiteral("Get-Date")));
    report.insert(QStringLiteral("risk"), QStringLiteral("read_only"));
    findings = FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 2, report));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/report/action"),
                       QStringLiteral("only a step can run an action")));

    QJsonObject plain =
        node(QStringLiteral("scan"), QStringLiteral("step"), QStringLiteral("Look"), 1);
    plain.insert(QStringLiteral("risk"), QStringLiteral("read_only"));
    findings = FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 1, plain));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/scan/risk"),
                       QStringLiteral("only a step that runs an action")));

    scan = scanNode();
    scan.insert(QStringLiteral("risk"), QStringLiteral("harmless"));
    findings = FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 1, scan));
    QVERIFY(hasFinding(findings, QStringLiteral("nodes/scan/risk"), QStringLiteral("not one of")));
    QVERIFY(FlowSchema::riskRank(QStringLiteral("catastrophic")) >
            FlowSchema::riskRank(QStringLiteral("destructive")));
}

void FlowSchemaTests::shellArgsAreChecked() {
    QJsonObject scan = scanNode();
    QJsonObject action = shellAction(QString(FlowLimits::kCommand + 1, u'x'));
    QJsonObject args = action.value(QStringLiteral("args")).toObject();
    args.insert(QStringLiteral("timeout_seconds"), 0);
    args.insert(QStringLiteral("shell"), QStringLiteral("bash"));
    action.insert(QStringLiteral("args"), args);
    action.insert(QStringLiteral("operation"), QStringLiteral("format"));
    scan.insert(QStringLiteral("action"), action);
    const auto findings = FlowSchema::validate(FlowCollection::Flows,
                                               QStringLiteral("a"),
                                               withNode(minimalFlow(), 1, scan));
    QVERIFY2(hasFinding(findings,
                        QStringLiteral("nodes/scan/action/args/command"),
                        QStringLiteral("the limit is 8000")),
             qPrintable(describe(findings)));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/scan/action/args/timeout_seconds"),
                       QStringLiteral("outside 5 to 3600")));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/scan/action/args"),
                       QStringLiteral("unknown argument \"shell\"")));
    QVERIFY(hasFinding(
        findings, QStringLiteral("nodes/scan/action/operation"), QStringLiteral("not one of")));
}

// A shell step's timeout is exactly the range the command family accepts when the step runs
// (5 to 3600 seconds): one outside it is refused when the workflow is saved, not when it runs.
void FlowSchemaTests::shellTimeoutIsTheCommandFamilysRange() {
    const auto findingsFor = [](int timeout_seconds) {
        QJsonObject scan = scanNode();
        QJsonObject action = shellAction(QStringLiteral("Get-Date"));
        QJsonObject args = action.value(QStringLiteral("args")).toObject();
        args.insert(QStringLiteral("timeout_seconds"), timeout_seconds);
        action.insert(QStringLiteral("args"), args);
        scan.insert(QStringLiteral("action"), action);
        return FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 1, scan));
    };
    const QString path = QStringLiteral("nodes/scan/action/args/timeout_seconds");
    for (const int fits : {FlowLimits::kTimeoutSecondsMin, FlowLimits::kTimeoutSecondsMax}) {
        QVERIFY2(!hasFinding(findingsFor(fits), path, QStringLiteral("outside")),
                 qPrintable(describe(findingsFor(fits))));
    }
    for (const int refused :
         {FlowLimits::kTimeoutSecondsMin - 1, FlowLimits::kTimeoutSecondsMax + 1, 5400}) {
        QVERIFY2(hasFinding(findingsFor(refused), path, QStringLiteral("outside 5 to 3600")),
                 qPrintable(describe(findingsFor(refused))));
    }
}

void FlowSchemaTests::appActionAndDownloadArgsAreChecked() {
    QJsonObject scan = scanNode();
    scan.insert(QStringLiteral("action"),
                QJsonObject{{QStringLiteral("tool"), QStringLiteral("sak_app_action")},
                            {QStringLiteral("operation"), QStringLiteral("run")},
                            {QStringLiteral("args"),
                             QJsonObject{{QStringLiteral("id"), QStringLiteral("NoDots")}}}});
    auto findings = FlowSchema::validate(FlowCollection::Flows,
                                         QStringLiteral("a"),
                                         withNode(minimalFlow(), 1, scan));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/scan/action/args/id"),
                       QStringLiteral("not an S.A.K. action id")));

    scan.insert(
        QStringLiteral("action"),
        QJsonObject{{QStringLiteral("tool"), QStringLiteral("download_file")},
                    {QStringLiteral("operation"), QStringLiteral("download")},
                    {QStringLiteral("args"),
                     QJsonObject{{QStringLiteral("url"), QStringLiteral("ftp://x")},
                                 {QStringLiteral("filename"), QStringLiteral("..\\x.exe")}}}});
    findings = FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 1, scan));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/scan/action/args/url"),
                       QStringLiteral("not an http(s) link")));
    QVERIFY(hasFinding(
        findings, QStringLiteral("nodes/scan/action/args/filename"), QStringLiteral("not a path")));
}

void FlowSchemaTests::decideRules() {
    QJsonObject decision =
        node(QStringLiteral("scan"), QStringLiteral("decision"), QStringLiteral("Did it work?"), 1);
    auto findings = FlowSchema::validate(FlowCollection::Flows,
                                         QStringLiteral("a"),
                                         withNode(minimalFlow(), 1, decision));
    QVERIFY(
        hasFinding(findings, QStringLiteral("nodes/scan"), QStringLiteral("missing \"decide\"")));
    for (const QString& good :
         {QStringLiteral("technician"), QStringLiteral("ai"), QStringLiteral("result:begin")}) {
        QVERIFY2(FlowSchema::validDecide(good), qPrintable(good));
    }
    for (const QString& bad :
         {QStringLiteral("model"), QStringLiteral("result:"), QStringLiteral("result:Bad Id")}) {
        QVERIFY2(!FlowSchema::validDecide(bad), qPrintable(bad));
    }
    QCOMPARE(FlowSchema::decideResultNode(QStringLiteral("result:scan")), QStringLiteral("scan"));
    QJsonObject step = scanNode();
    step.insert(QStringLiteral("decide"), QStringLiteral("technician"));
    findings = FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 1, step));
    QVERIFY(hasFinding(
        findings, QStringLiteral("nodes/scan/decide"), QStringLiteral("only a decision decides")));
}

void FlowSchemaTests::inputsAreChecked() {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("inputs"),
                QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("app_name")},
                                       {QStringLiteral("label"), QStringLiteral("App")},
                                       {QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("required"), true}},
                           QJsonObject{{QStringLiteral("id"), QStringLiteral("app_name")},
                                       {QStringLiteral("label"), QStringLiteral("Again")},
                                       {QStringLiteral("type"), QStringLiteral("choice")}},
                           QJsonObject{{QStringLiteral("id"), QStringLiteral("result_x")},
                                       {QStringLiteral("label"), QStringLiteral("Taken")},
                                       {QStringLiteral("type"), QStringLiteral("text")}}});
    const auto findings = FlowSchema::validate(FlowCollection::Flows, QStringLiteral("a"), flow);
    QVERIFY(hasFinding(findings, QStringLiteral("inputs[1]/id"), QStringLiteral("used by two")));
    QVERIFY(
        hasFinding(findings, QStringLiteral("inputs[1]"), QStringLiteral("missing \"choices\"")));
    QVERIFY(hasFinding(findings, QStringLiteral("inputs[2]/id"), QStringLiteral("fills itself")));
}

void FlowSchemaTests::edgesAreChecked() {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                           edge(QStringLiteral("begin"), QStringLiteral("scan")),
                           edge(QStringLiteral("scan"), QStringLiteral("scan")),
                           edge(QStringLiteral("scan"), QStringLiteral("ghost")),
                           edge(QStringLiteral("scan"),
                                QStringLiteral("report"),
                                QStringLiteral("sideways"))});
    const auto findings = FlowSchema::validate(FlowCollection::Flows, QStringLiteral("a"), flow);
    QVERIFY(
        hasFinding(findings, QStringLiteral("edges/begin>scan"), QStringLiteral("listed twice")));
    QVERIFY(hasFinding(findings, QStringLiteral("edges/scan>scan"), QStringLiteral("to itself")));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("edges/scan>ghost"),
                       QStringLiteral("not a step in this workflow")));
    QVERIFY(hasFinding(
        findings, QStringLiteral("edges/scan>report/type"), QStringLiteral("not one of")));
}

void FlowSchemaTests::textRules() {
    QJsonObject scan = scanNode();
    scan.insert(QStringLiteral("title"), QStringLiteral(" padded"));
    scan.insert(QStringLiteral("sub"), QStringLiteral("two\nlines"));
    scan.insert(QStringLiteral("body"), QStringLiteral("bell\x07"));
    const auto findings = FlowSchema::validate(FlowCollection::Flows,
                                               QStringLiteral("a"),
                                               withNode(minimalFlow(), 1, scan));
    QVERIFY(
        hasFinding(findings, QStringLiteral("nodes/scan/title"), QStringLiteral("starts or ends")));
    QVERIFY(hasFinding(findings, QStringLiteral("nodes/scan/sub"), QStringLiteral("single line")));
    QVERIFY(hasFinding(
        findings, QStringLiteral("nodes/scan/body"), QStringLiteral("control character")));
}

void FlowSchemaTests::partRules() {
    QVERIFY(FlowSchema::validate(
                FlowCollection::Parts, QStringLiteral("part-restore-point"), minimalPart())
                .isEmpty());
    QJsonObject part = minimalPart();
    part.insert(QStringLiteral("kind"), QStringLiteral("decision"));
    part.insert(QStringLiteral("decide"), QStringLiteral("result:scan"));
    QVERIFY(hasFinding(FlowSchema::validate(FlowCollection::Parts, QStringLiteral("part-x"), part),
                       QStringLiteral("decide"),
                       QStringLiteral("a part cannot name a step")));
    QJsonObject uses = node(QStringLiteral("scan"), QStringLiteral("step"), QStringLiteral("T"), 1);
    uses.insert(QStringLiteral("part"), QStringLiteral("part-restore-point"));
    QVERIFY(hasFinding(FlowSchema::validate(FlowCollection::Flows,
                                            QStringLiteral("a"),
                                            withNode(minimalFlow(), 1, uses)),
                       QStringLiteral("nodes/scan/kind"),
                       QStringLiteral("comes from the part")));
}

void FlowSchemaTests::canonicalDropsWhatSaysNothing() {
    QJsonObject scan = scanNode();
    scan.insert(QStringLiteral("checks"), QJsonArray());
    scan.insert(QStringLiteral("body"), QString());
    scan.insert(QStringLiteral("always"), false);
    QJsonObject flow = withNode(minimalFlow(), 1, scan);
    QJsonArray edges = flow.value(QStringLiteral("edges")).toArray();
    QJsonObject first = edges.at(0).toObject();
    first.insert(QStringLiteral("id"), QStringLiteral("begin>scan"));
    first.insert(QStringLiteral("label"), QString());
    edges.replace(0, first);
    flow.insert(QStringLiteral("edges"), edges);
    flow.insert(QStringLiteral("inputs"), QJsonArray());
    const QJsonObject canonical = FlowSchema::canonical(FlowCollection::Flows, flow);
    const QJsonObject tidy = canonical.value(QStringLiteral("nodes")).toArray().at(1).toObject();
    QVERIFY(!tidy.contains(QStringLiteral("checks")));
    QVERIFY(!tidy.contains(QStringLiteral("body")));
    QVERIFY(!tidy.contains(QStringLiteral("always")));
    QVERIFY(!canonical.contains(QStringLiteral("inputs")));
    const QJsonObject tidy_edge =
        canonical.value(QStringLiteral("edges")).toArray().at(0).toObject();
    QVERIFY(!tidy_edge.contains(QStringLiteral("id")));
    QVERIFY(!tidy_edge.contains(QStringLiteral("label")));
    QCOMPARE(FlowSchema::revision(FlowCollection::Flows, flow),
             FlowSchema::revision(FlowCollection::Flows, minimalFlow()));
}

void FlowSchemaTests::canonicalBytesOrderKeysBySchema() {
    const QByteArray bytes = FlowSchema::canonicalBytes(FlowCollection::Flows, minimalFlow());
    QVERIFY(bytes.startsWith("{\n \"schema\": 1,\n \"name\": "));
    QVERIFY(bytes.indexOf("\"nodes\"") < bytes.indexOf("\"edges\""));
    QVERIFY(bytes.indexOf("\"id\": \"scan\"") < bytes.indexOf("\"action\""));
    QVERIFY(bytes.indexOf("\"tool\"") < bytes.indexOf("\"operation\""));
    QVERIFY(bytes.endsWith("}\n"));
    const auto reread = FlowJson::parseObject(bytes);
    QVERIFY(reread.has_value());
    QCOMPARE(FlowSchema::canonicalBytes(FlowCollection::Flows, *reread), bytes);
}

void FlowSchemaTests::resolveNodeTakesThePart() {
    QJsonObject uses{{QStringLiteral("id"), QStringLiteral("rp")},
                     {QStringLiteral("part"), QStringLiteral("part-restore-point")},
                     {QStringLiteral("x"), 0},
                     {QStringLiteral("y"), 0}};
    const QHash<QString, QJsonObject> parts{{QStringLiteral("part-restore-point"), minimalPart()}};
    const QJsonObject resolved = FlowSchema::resolveNode(uses, parts);
    QCOMPARE(resolved.value(QStringLiteral("title")).toString(),
             QStringLiteral("Make a restore point"));
    QString missing;
    uses.insert(QStringLiteral("part"), QStringLiteral("part-gone"));
    const QJsonObject dangling = FlowSchema::resolveNode(uses, parts, &missing);
    QCOMPARE(missing, QStringLiteral("part-gone"));
    QCOMPARE(dangling.value(QStringLiteral("kind")).toString(), QStringLiteral("step"));
}

void FlowSchemaTests::documentViewReadsTheFlow() {
    const FlowDoc doc = FlowDoc::fromJson(QStringLiteral("disk-check"), minimalFlow(), {});
    QCOMPARE(doc.nodes.size(), 3);
    QVERIFY(doc.startNode() != nullptr);
    QCOMPARE(doc.startNode()->id, QStringLiteral("begin"));
    const FlowNode* scan = doc.node(QStringLiteral("scan"));
    QVERIFY(scan != nullptr && scan->action.has_value());
    QCOMPARE(scan->action->commandText(), QStringLiteral("Get-Volume"));
    QCOMPARE(doc.mainPathFrom(QStringLiteral("scan")).size(), 1);
    QCOMPARE(doc.mainPathFrom(QStringLiteral("scan")).first().to, QStringLiteral("report"));
}

void FlowSchemaTests::realStampRejectsImpossibleTimes() {
    QVERIFY(FlowSchema::realStamp(QStringLiteral("2026-11-09T14:02:00Z")));
    QVERIFY(FlowSchema::realStamp(QStringLiteral("2026-11-09T14:02-08:00")));
    QVERIFY(!FlowSchema::realStamp(QStringLiteral("2026-13-09T14:02:00Z")));
    QVERIFY(!FlowSchema::realStamp(QStringLiteral("2026-02-30T14:02:00Z")));
    QVERIFY(!FlowSchema::realStamp(QStringLiteral("2026-11-09T25:02:00Z")));
    QVERIFY(!FlowSchema::realStamp(QStringLiteral("2026-11-09 14:02:00Z")));
}

void FlowSchemaTests::pinNeedsAnActionAndAllItsFields() {
    QJsonObject scan = scanNode();
    scan.insert(QStringLiteral("pin"),
                QJsonObject{{QStringLiteral("disk_number"), QStringLiteral("${disk}")},
                            {QStringLiteral("model"), QStringLiteral("${model}")}});
    auto findings = FlowSchema::validate(FlowCollection::Flows,
                                         QStringLiteral("a"),
                                         withNode(minimalFlow(), 1, scan));
    QVERIFY(hasFinding(
        findings, QStringLiteral("nodes/scan/pin"), QStringLiteral("missing \"size_bytes\"")));
    QJsonObject plain =
        node(QStringLiteral("scan"), QStringLiteral("step"), QStringLiteral("Look"), 1);
    plain.insert(QStringLiteral("pin"), scan.value(QStringLiteral("pin")));
    findings = FlowSchema::validate(FlowCollection::Flows,
                                    QStringLiteral("a"),
                                    withNode(minimalFlow(), 1, plain));
    QVERIFY(hasFinding(findings,
                       QStringLiteral("nodes/scan/pin"),
                       QStringLiteral("only a step that runs an action")));
    QVERIFY(FlowSchema::inputTypes().contains(QStringLiteral("number")));
}

QTEST_GUILESS_MAIN(FlowSchemaTests)
#include "test_flow_schema.moc"
