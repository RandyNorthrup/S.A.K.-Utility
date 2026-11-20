// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_compaction_eval.cpp
/// @brief The paired evaluation's dry runs (plan F1), with a scripted model and no key: the task
/// set has the reference's shape (six accept, four held-out, the long-output pair, and the four
/// long-context tasks), every seed pattern compiles and ids are unique; with a faithful summary
/// the automatic arm compacts on every long-context task, recalls the early facts, spends fewer
/// input tokens and the run passes; a lossy summary fails the recall criterion; a window the
/// context never fills leaves the arm unengaged and fails; an arm under a floor fails; a split
/// that did not run is incomplete; the arms take turns going first; the report carries every
/// figure the plan quotes.

#include "../support/ai_compaction_eval.h"
#include "../support/ai_compaction_eval_fake_model.h"
#include "../support/loopback_model_vendor.h"

#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace sak::test::eval;

namespace {

constexpr int kTurnTimeoutMs = 20'000;

QVector<EvalTask> longContextTasks() {
    QVector<EvalTask> tasks;
    for (const EvalTask& task : aiCompactionEvalTasks()) {
        if (task.long_context) {
            tasks.append(task);
        }
    }
    return tasks;
}

}  // namespace

class TestAiCompactionEval : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void theTaskSetHasTheReferencesShape();
    void aFaithfulSummaryPassesOnTheLongContextTasks();
    void aLossySummaryFailsTheRecallCriterion();
    void anArmThatNeverCompactsIsNotEngaged();
    void anArmUnderAFloorFailsAndAMissingSplitIsIncomplete();

private:
    [[nodiscard]] EvalReport run(EvalSummaryStyle style, qint64 window_tokens);

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<sak::ai::ModelVendorRegistry> m_vendors;
};

void TestAiCompactionEval::init() {
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"), false);
    QVERIFY(vendors);
    m_vendors = std::make_unique<sak::ai::ModelVendorRegistry>(std::move(*vendors));
}

EvalReport TestAiCompactionEval::run(EvalSummaryStyle style, qint64 window_tokens) {
    const sak::ai::ModelVendorRegistry* registry = m_vendors.get();
    EvalRunDeps deps;
    deps.make_requester = [style] {
        return std::make_unique<EvalScriptedModel>(style);
    };
    deps.vendor_for = [registry](const QString& id) {
        return registry->vendor(id);
    };
    deps.vendor_id = sak::test::kLoopVendor;
    deps.model_id = sak::test::kLoopToolModel;
    deps.root = m_dir->path();
    deps.window_tokens = window_tokens;
    deps.turn_timeout_ms = kTurnTimeoutMs;
    deps.generated_at = QStringLiteral("dry run");
    return runPairedEval(longContextTasks(), {evalManualOnlyArm(), evalAutoCompactionArm()}, deps);
}

void TestAiCompactionEval::theTaskSetHasTheReferencesShape() {
    const QVector<EvalTask> tasks = aiCompactionEvalTasks();
    int accept = 0;
    int heldout = 0;
    int long_output = 0;
    int long_context = 0;
    QSet<QString> ids;
    for (const EvalTask& task : tasks) {
        QVERIFY2(!ids.contains(task.id), qPrintable(task.id));
        ids.insert(task.id);
        QVERIFY(!task.messages.isEmpty() && !task.facts.isEmpty());
        for (const EvalSeed& seed : task.seeds) {
            QVERIFY2(QRegularExpression(seed.pattern).isValid(), qPrintable(seed.pattern));
        }
        long_output += task.long_output ? 1 : 0;
        long_context += task.long_context ? 1 : 0;
        if (!task.long_output && !task.long_context) {
            accept += task.split == EvalSplit::Accept ? 1 : 0;
            heldout += task.split == EvalSplit::Heldout ? 1 : 0;
        }
    }
    QCOMPARE(accept, 6);
    QCOMPARE(heldout, 4);
    QCOMPARE(long_output, 2);
    QCOMPARE(long_context, 4);
}

void TestAiCompactionEval::aFaithfulSummaryPassesOnTheLongContextTasks() {
    const EvalReport report = run(EvalSummaryStyle::Faithful, kEvalWindowTokens);
    QCOMPARE(report.verdict, QStringLiteral("pass"));
    QVERIFY(report.compaction.engaged);
    QCOMPARE(report.compaction.long_context_tasks.size(), 4);
    QCOMPARE(report.compaction.auto_recall, 1.0);
    QVERIFY(report.compaction.auto_input_tokens < report.compaction.baseline_input_tokens);
    QCOMPARE(report.arms.size(), 2);
    for (const EvalTaskResult& result : report.arms.at(0).results) {
        QCOMPARE(result.compactions, 0);  // the manual-only arm never compacts
        QVERIFY2(result.passed, qPrintable(result.failures.join(QLatin1Char(';'))));
    }
    // The arms take turns going first.
    QCOMPARE(report.arms.at(0).results.at(0).order, 1);
    QCOMPARE(report.arms.at(1).results.at(0).order, 2);
    QCOMPARE(report.arms.at(0).results.at(1).order, 2);
    QCOMPARE(report.arms.at(1).results.at(1).order, 1);
    const QString markdown = evalReportMarkdown(report);
    QVERIFY(markdown.contains(QStringLiteral("verdict: pass")));
    QVERIFY(markdown.contains(QStringLiteral("policy window 32000 tokens")));
    const QJsonObject json = evalReportJson(report);
    QCOMPARE(json.value(QStringLiteral("verdict")).toString(), QStringLiteral("pass"));
    QCOMPARE(json.value(QStringLiteral("windowTokens")).toInteger(), kEvalWindowTokens);
}

void TestAiCompactionEval::aLossySummaryFailsTheRecallCriterion() {
    const EvalReport report = run(EvalSummaryStyle::Lossy, kEvalWindowTokens);
    QVERIFY(report.compaction.engaged);
    QVERIFY(!report.compaction.recall_held);
    QCOMPARE(report.verdict, QStringLiteral("fail"));
}

void TestAiCompactionEval::anArmThatNeverCompactsIsNotEngaged() {
    const EvalReport report = run(EvalSummaryStyle::Faithful, 1'000'000);
    QVERIFY(!report.compaction.engaged);
    QCOMPARE(report.compaction.unengaged.size(), 4);
    QCOMPARE(report.verdict, QStringLiteral("fail"));
}

void TestAiCompactionEval::anArmUnderAFloorFailsAndAMissingSplitIsIncomplete() {
    EvalReport report;
    EvalArmReport baseline{.arm = evalManualOnlyArm(), .results = {}, .summaries = {}};
    EvalArmReport automatic{.arm = evalAutoCompactionArm(), .results = {}, .summaries = {}};
    EvalTaskResult good;
    good.split = EvalSplit::Accept;
    good.passed = true;
    good.long_context = true;
    good.compactions = 1;
    good.facts_before_compaction = 2;
    good.facts_before_compaction_recalled = 2;
    automatic.results = {good};
    baseline.results = {good};
    baseline.results[0].compactions = 0;
    baseline.summaries = {
        EvalSplitSummary{.split = EvalSplit::Accept, .tasks = 4, .passed = 2, .pass_rate = 0.5},
        EvalSplitSummary{.split = EvalSplit::Heldout, .tasks = 4, .passed = 4, .pass_rate = 1.0}};
    automatic.summaries = {
        EvalSplitSummary{.split = EvalSplit::Accept, .tasks = 4, .passed = 4, .pass_rate = 1.0},
        EvalSplitSummary{.split = EvalSplit::Heldout, .tasks = 4, .passed = 4, .pass_rate = 1.0}};
    report.arms = {baseline, automatic};
    evalJudge(&report);
    QCOMPARE(report.verdict, QStringLiteral("fail"));  // the baseline fell under the accept floor
    report.arms[0].summaries[0] =
        EvalSplitSummary{.split = EvalSplit::Accept, .tasks = 4, .passed = 3, .pass_rate = 0.75};
    evalJudge(&report);
    QCOMPARE(report.verdict, QStringLiteral("pass"));  // 0.75 holds the floor
    report.arms[1].summaries[1] = EvalSplitSummary{.split = EvalSplit::Heldout};
    evalJudge(&report);
    QCOMPARE(report.verdict, QStringLiteral("incomplete"));
}

QTEST_GUILESS_MAIN(TestAiCompactionEval)
#include "test_ai_compaction_eval.moc"
