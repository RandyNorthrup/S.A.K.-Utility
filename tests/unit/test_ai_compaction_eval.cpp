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
/// figure the plan quotes; a turn that fails keeps its reason in the result, the JSON and the
/// Markdown report; every run gets its own spend ledger, so a run's spend never counts against
/// the next run's chat cap while the pair's budget still sums them.

#include "../support/ai_compaction_eval.h"
#include "../support/ai_compaction_eval_fake_model.h"
#include "../support/loopback_model_vendor.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include <functional>
#include <memory>

using namespace sak::test::eval;

namespace {

constexpr int kTurnTimeoutMs = 20'000;
constexpr int kHttpBadRequest = 400;
constexpr qint64 kMicrosPerDollar = 1'000'000;
/// What each charged request costs: under the chat's $1 cap alone, over it after three requests.
constexpr sak::ai::PicoUsd kRequestCost = sak::ai::kPicoUsdPerUsd * 4 / 10;
constexpr int kShortTasks = 4;
constexpr char kVendorRefusal[] = "Invalid JSON payload received (dry run)";

/// A model whose every request ends as a vendor's 400 does, so each turn fails with that message.
class EvalFailingModel final : public sak::ai::AiModelRequester {
public:
    void start(const sak::ai::OpenAIResponseRequest& /*request*/) override {
        QTimer::singleShot(0, this, [this] {
            sak::ai::ModelRequestFailure failure;
            failure.stage = sak::ai::ModelRequestFailureStage::Transport;
            failure.outcome = sak::ai::ModelTransportOutcome::HttpError;
            failure.http_status = kHttpBadRequest;
            failure.message = QString::fromLatin1(kVendorRefusal);
            Q_EMIT failed(failure);
        });
    }
    void cancel() override {}
};

/// The scripted model behind a chat's spend ledger, as ModelClient uses one: each request is
/// reserved against the ledger's cap (refused with the cap's sentence when it does not fit) and
/// settles at kRequestCost, which its usage reports.
class EvalChargingModel final : public sak::ai::AiModelRequester {
public:
    explicit EvalChargingModel(std::shared_ptr<sak::ai::ChatSpendLedger> ledger)
        : m_ledger(std::move(ledger)), m_inner(EvalSummaryStyle::Faithful) {
        connect(&m_inner,
                &sak::ai::AiModelRequester::completed,
                this,
                [this](const sak::ai::OpenAIResponseResult& result) {
                    sak::ai::OpenAIResponseResult charged = result;
                    charged.usage.cost_pico_usd = kRequestCost;
                    m_ledger->settle(m_reservation, kRequestCost);
                    Q_EMIT completed(charged);
                });
    }
    void start(const sak::ai::OpenAIResponseRequest& request) override {
        const sak::ai::ModelPriceQuote quote{.kind = sak::ai::ModelPriceKind::Priced,
                                             .card =
                                                 sak::ai::ModelPriceCard{.input = kMicrosPerDollar,
                                                                         .cached_input = {},
                                                                         .cache_write = {},
                                                                         .output = kMicrosPerDollar,
                                                                         .long_cached_input = {},
                                                                         .long_cache_write = {}},
                                             .provenance = {}};
        const auto reserved = m_ledger->reserve(quote, QStringLiteral("eval-charged"), 1, 1);
        if (!reserved) {
            QTimer::singleShot(0, this, [this, why = reserved.error()] {
                sak::ai::ModelRequestFailure failure;
                failure.stage = sak::ai::ModelRequestFailureStage::SpendCap;
                failure.message = why;
                Q_EMIT failed(failure);
            });
            return;
        }
        m_reservation = *reserved;
        m_inner.start(request);
    }
    void cancel() override { m_inner.cancel(); }

private:
    std::shared_ptr<sak::ai::ChatSpendLedger> m_ledger;
    EvalScriptedModel m_inner;
    sak::ai::ChatSpendLedger::Reservation m_reservation;
};

QVector<EvalTask> shortTasks() {
    QVector<EvalTask> tasks;
    for (const EvalTask& task : aiCompactionEvalTasks()) {
        if (!task.long_context && !task.long_output && tasks.size() < kShortTasks) {
            tasks.append(task);
        }
    }
    return tasks;
}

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
    void aFailedTurnKeepsItsReasonInTheReport();
    void eachRunHasItsOwnLedgerAndThePairBudgetSumsThem();

private:
    using MakeModel =
        std::function<std::unique_ptr<sak::ai::AiModelRequester>(const EvalRunDeps::Ledger&)>;
    [[nodiscard]] EvalReport run(EvalSummaryStyle style, qint64 window_tokens) const;
    [[nodiscard]] EvalReport run(const MakeModel& make_model, qint64 window_tokens) const;
    [[nodiscard]] EvalRunDeps dryDeps(qint64 window_tokens) const;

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

EvalReport TestAiCompactionEval::run(EvalSummaryStyle style, qint64 window_tokens) const {
    return run(
        [style](
            const EvalRunDeps::Ledger& /*ledger*/) -> std::unique_ptr<sak::ai::AiModelRequester> {
            return std::make_unique<EvalScriptedModel>(style);
        },
        window_tokens);
}

EvalRunDeps TestAiCompactionEval::dryDeps(qint64 window_tokens) const {
    const sak::ai::ModelVendorRegistry* registry = m_vendors.get();
    EvalRunDeps deps;
    deps.vendor_for = [registry](const QString& id) {
        return registry->vendor(id);
    };
    deps.vendor_id = sak::test::kLoopVendor;
    deps.model_id = sak::test::kLoopToolModel;
    deps.root = m_dir->path();
    deps.window_tokens = window_tokens;
    deps.turn_timeout_ms = kTurnTimeoutMs;
    deps.generated_at = QStringLiteral("dry run");
    return deps;
}

EvalReport TestAiCompactionEval::run(const MakeModel& make_model, qint64 window_tokens) const {
    EvalRunDeps deps = dryDeps(window_tokens);
    deps.make_requester = make_model;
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

void TestAiCompactionEval::aFailedTurnKeepsItsReasonInTheReport() {
    const EvalReport report = run(
        [](const EvalRunDeps::Ledger& /*ledger*/) -> std::unique_ptr<sak::ai::AiModelRequester> {
            return std::make_unique<EvalFailingModel>();
        },
        kEvalWindowTokens);
    QCOMPARE(report.verdict, QStringLiteral("fail"));
    const QString refusal = QString::fromLatin1(kVendorRefusal);
    for (const EvalArmReport& arm : report.arms) {
        for (const EvalTaskResult& result : arm.results) {
            QCOMPARE(result.terminal, QString(sak::ai::kAiTurnTerminalFailed));
            QVERIFY2(result.error_reason.contains(refusal), qPrintable(result.error_reason));
            QVERIFY2(result.failures.join(QLatin1Char(';')).contains(refusal),
                     qPrintable(result.failures.join(QLatin1Char(';'))));
        }
    }
    const QJsonObject first = evalReportJson(report)
                                  .value(QStringLiteral("arms"))
                                  .toArray()
                                  .first()
                                  .toObject()
                                  .value(QStringLiteral("results"))
                                  .toArray()
                                  .first()
                                  .toObject();
    QVERIFY(first.value(QStringLiteral("errorReason")).toString().contains(refusal));
    const QString markdown = evalReportMarkdown(report);
    QVERIFY(markdown.contains(QStringLiteral("## Failed turns")));
    QVERIFY(markdown.contains(refusal));
}

// Live run 2 (2026-12-01): one ledger for a whole pair refused every long-context task once the
// pair passed $0.91 of the chat's $1 cap. Each run is its own chat; the pair's limit is the budget.
void TestAiCompactionEval::eachRunHasItsOwnLedgerAndThePairBudgetSumsThem() {
    EvalRunDeps deps = dryDeps(kEvalWindowTokens);
    QVector<EvalRunDeps::Ledger> ledgers;  // kept alive, so no two runs can share an address
    deps.make_ledger = [] {
        return std::make_shared<sak::ai::ChatSpendLedger>();
    };
    deps.make_requester =
        [&ledgers](
            const EvalRunDeps::Ledger& ledger) -> std::unique_ptr<sak::ai::AiModelRequester> {
        ledgers.append(ledger);
        return std::make_unique<EvalChargingModel>(ledger);
    };
    const QVector<EvalTask> tasks = shortTasks();
    const QVector<EvalArm> arms{evalManualOnlyArm(), evalAutoCompactionArm()};
    const EvalReport report = runPairedEval(tasks, arms, deps);
    const qsizetype runs = tasks.size() * arms.size();
    QCOMPARE(ledgers.size(), runs);
    QSet<const sak::ai::ChatSpendLedger*> distinct;
    for (const EvalRunDeps::Ledger& ledger : ledgers) {
        QVERIFY(ledger != nullptr);
        distinct.insert(ledger.get());
    }
    QCOMPARE(distinct.size(), runs);
    sak::ai::PicoUsd total = 0;
    int requests = 0;
    for (const EvalArmReport& arm : report.arms) {
        for (const EvalTaskResult& result : arm.results) {
            QVERIFY2(result.terminal == sak::ai::kAiTurnTerminalCompleted,
                     qPrintable(result.task_id + QStringLiteral(": ") +
                                result.failures.join(QLatin1Char(';'))));
            total += result.cost;
            requests += result.requests;
        }
    }
    QCOMPARE(total, kRequestCost * requests);
    QVERIFY(total > sak::ai::kDefaultChatCapPicoUsd);  // more than one chat's cap, never refused
    // The pair's budget still counts every run: a $1 budget stops the pair before a later task.
    ledgers.clear();
    deps.budget = sak::ai::kDefaultChatCapPicoUsd;
    const EvalReport capped = runPairedEval(tasks, arms, deps);
    QVERIFY2(capped.stop_reason.contains(QStringLiteral("budget")), qPrintable(capped.stop_reason));
    QCOMPARE(capped.arms.first().results.last().terminal, QStringLiteral("notRun"));
}

QTEST_GUILESS_MAIN(TestAiCompactionEval)
#include "test_ai_compaction_eval.moc"
