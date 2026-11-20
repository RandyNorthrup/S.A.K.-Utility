// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_report.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace sak::flow;

namespace {

FlowRun sampleRun() {
    FlowRun run;
    run.run_id = QStringLiteral("20261119-221400-0a1b2c3d");
    run.flow_id = QStringLiteral("clean-uninstall");
    run.flow_name = QStringLiteral("Clean Uninstall");
    run.created_at = QStringLiteral("2026-11-19T22:14:00-08:00");
    FlowRunItem start;
    start.node_id = QStringLiteral("start");
    start.kind = QStringLiteral("start");
    start.title = QStringLiteral("Start");
    start.status = FlowItemStatus::Done;
    FlowRunItem removal;
    removal.node_id = QStringLiteral("execute-uninstall");
    removal.kind = QStringLiteral("step");
    removal.title = QStringLiteral("Execute uninstall");
    removal.status = FlowItemStatus::Done;
    removal.evidence = QStringLiteral("exit code 0");
    FlowRunItem leftovers;
    leftovers.node_id = QStringLiteral("leftover-review");
    leftovers.kind = QStringLiteral("step");
    leftovers.title = QStringLiteral("Leftover review");
    leftovers.status = FlowItemStatus::Skipped;
    leftovers.reason = QStringLiteral("declined by the technician");
    FlowRunItem other_branch;
    other_branch.node_id = QStringLiteral("fallback");
    other_branch.kind = QStringLiteral("step");
    other_branch.title = QStringLiteral("Fallback research");
    other_branch.status = FlowItemStatus::Skipped;
    other_branch.reason = QStringLiteral("not on the path this run took");
    run.items = {start, removal, leftovers, other_branch};
    run.notices = {QStringLiteral("\"Wipe\" was refused in Unattended")};
    return run;
}

FlowChangeItem uninstallChange() {
    FlowChangeItem change;
    change.tool = QStringLiteral("sak_package_manager");
    change.operation = QStringLiteral("uninstall");
    change.target = QStringLiteral("Toolbar Helper");
    change.status = QStringLiteral("succeeded");
    return change;
}

}  // namespace

class FlowReportTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void draftListsStepsChangesAndWhatWasNotDone();
    void draftPassesTheBuiltInQc();
    void exportNeedsAReceiptForExactlyThatText();
    void saveWritesReportAndReceipt();
};

void FlowReportTests::draftListsStepsChangesAndWhatWasNotDone() {
    const QString text = FlowReportBuilder::draft(
        {sampleRun(), {uninstallChange()}, QStringLiteral("Reboot weekly.")});
    QVERIFY(text.startsWith(QStringLiteral("# Clean Uninstall")));
    QVERIFY(text.contains(QStringLiteral("## Changes made")));
    QVERIFY(text.contains(QStringLiteral("Toolbar Helper (sak_package_manager, succeeded)")));
    QVERIFY(text.contains(QStringLiteral("Leftover review: skipped (declined by the technician)")));
    QVERIFY(text.contains(QStringLiteral("refused in Unattended")));
    QVERIFY(!text.contains(QStringLiteral("Fallback research")));
    QVERIFY(text.contains(QStringLiteral("Reboot weekly.")));
}

void FlowReportTests::draftPassesTheBuiltInQc() {
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY(engine.has_value());
    const FlowRun run = sampleRun();
    const QVector<FlowChangeItem> changes{uninstallChange()};
    const QString text = FlowReportBuilder::draft({run, changes, {}});
    const auto receipt = engine->check({text, QStringLiteral("report"), {}},
                                       FlowReportBuilder::qcContext(run, changes));
    QVERIFY2(receipt.has_value(), qPrintable(receipt ? QString() : receipt.error()));
}

void FlowReportTests::exportNeedsAReceiptForExactlyThatText() {
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY(engine.has_value());
    const FlowRun run = sampleRun();
    const QString text = FlowReportBuilder::draft({run, {uninstallChange()}, {}});
    const auto receipt = engine->check({text, QStringLiteral("report"), {}},
                                       FlowReportBuilder::qcContext(run, {uninstallChange()}));
    QVERIFY(receipt.has_value());
    QVERIFY(FlowReportBuilder::exportText(text, *receipt, *engine).has_value());
    const auto edited = FlowReportBuilder::exportText(
        text + QStringLiteral("\nYour PC is now virus-free."), *receipt, *engine);
    QVERIFY(!edited.has_value());
    QVERIFY(edited.error().contains(QStringLiteral("no QC receipt")));
}

void FlowReportTests::saveWritesReportAndReceipt() {
    QTemporaryDir dir;
    auto folder = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    QVERIFY(folder.has_value());
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY(engine.has_value());
    const FlowRun run = sampleRun();
    const QString text = FlowReportBuilder::draft({run, {uninstallChange()}, {}});
    const auto receipt = engine->check({text, QStringLiteral("report"), {}},
                                       FlowReportBuilder::qcContext(run, {uninstallChange()}));
    QVERIFY(receipt.has_value());
    QVERIFY(FlowReportBuilder::save(*folder, text, *receipt, *engine).has_value());
    QVERIFY(QFile::exists(dir.filePath(QString::fromLatin1(FlowReportBuilder::kReportFile))));
    QVERIFY(QFile::exists(dir.filePath(QString::fromLatin1(FlowReportBuilder::kReceiptFile))));
}

QTEST_GUILESS_MAIN(FlowReportTests)
#include "test_flow_report.moc"
