// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_compaction_eval_live.cpp
/// @brief The paired evaluation of automatic compaction against real vendors (plan F1, H7).
///
/// CTest label live-ai: never in T2, the nightly or any other label filter. Run only on a test PC
/// with the coordinator's capped TEST keys (never a work key), each in a file the variable
/// SAK_LIVE_<VENDOR>_KEY_FILE names, and SAK_LIVE_RUN_DIR naming the folder for the reports.
/// SAK_LIVE_EVAL_RUNS lists what to run as "vendor:model" pairs separated by commas (the cheapest
/// suitable model of at least two vendors); SAK_LIVE_EVAL_BUDGET_USD caps each vendor's spend
/// (default 3.00). With SAK_LIVE_EVAL_RUNS unset nothing is sent and the test says so.
///
/// Each pair runs the whole task set on both arms (ai_compaction_eval.h) through the product's
/// own ModelClient, its key loaded through a temporary vault (LiveKeyVault) that is retired after
/// the pair, with the chat's spend ledger at its default cap. The JSON and Markdown report of each
/// pair are scanned for the key before they are written to the run folder. The test fails when a
/// pair could not run or a report could not be written; the verdict itself is the evaluation's
/// outcome, recorded in the report, not this test's.

#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_price.h"

#include "../support/ai_compaction_eval.h"
#include "../support/ai_live_run.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace sak::test::eval;
using sak::test::live::LiveKeyVault;
using sak::test::live::LiveRun;
using sak::test::live::LiveRunOptions;

namespace {

constexpr char kRunsVariable[] = "SAK_LIVE_EVAL_RUNS";
constexpr char kBudgetVariable[] = "SAK_LIVE_EVAL_BUDGET_USD";
constexpr char kDefaultBudget[] = "3.00";
/// One turn may take a long reply and a few tool rounds; the transport's own deadlines are less.
constexpr int kTurnTimeoutMs = 900'000;
/// Micro-dollars in a dollar (parseUsdPerMillion's unit, read as a plain dollar amount).
constexpr sak::ai::PicoUsd kMicrosPerDollar = 1'000'000;

QString environment(const QString& name) {
    return QProcessEnvironment::systemEnvironment().value(name);
}

QString keyVariable(const QString& vendor) {
    return QStringLiteral("SAK_LIVE_%1_KEY_FILE").arg(vendor.toUpper());
}

}  // namespace

class TestAiCompactionEvalLive : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void pairedEvaluation();

private:
    void runPair(LiveRun& run, const QString& vendor_id, const QString& model_id);
};

void TestAiCompactionEvalLive::pairedEvaluation() {
    const QStringList pairs =
        environment(QLatin1String(kRunsVariable)).split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (pairs.isEmpty()) {
        QSKIP("SAK_LIVE_EVAL_RUNS is not set: nothing is sent (run on a test PC with test keys)");
    }
    LiveRun run(LiveRunOptions{.environment = environment,
                               .vendors = nullptr,
                               .run_id = QStringLiteral("compaction-eval")});
    QVERIFY2(!run.runDirectory().isEmpty(), "SAK_LIVE_RUN_DIR names no folder for the reports");
    for (const QString& pair : pairs) {
        const QStringList parts = pair.trimmed().split(QLatin1Char(':'));
        QVERIFY2(parts.size() == 2, qPrintable(QStringLiteral("not vendor:model: ") + pair));
        runPair(run, parts.at(0).trimmed(), parts.at(1).trimmed());
    }
}

void TestAiCompactionEvalLive::runPair(LiveRun& run,
                                       const QString& vendor_id,
                                       const QString& model_id) {
    const auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
    sak::ai::ModelClient client(credentials, nullptr);
    const sak::ai::ModelVendorPreset* vendor = client.vendorFor(vendor_id);
    QVERIFY2(vendor != nullptr, qPrintable(QStringLiteral("unknown vendor ") + vendor_id));
    LiveKeyVault keys(run, vendor_id, credentials);
    const auto refused = keys.load(keyVariable(vendor_id), *vendor);
    QVERIFY2(!refused.has_value(), qPrintable(refused ? refused->reason : QString()));
    client.setPriceBook(std::make_shared<sak::ai::ModelPriceBook>());
    const QString budget_text = environment(QLatin1String(kBudgetVariable));
    const auto budget = sak::ai::parseUsdPerMillion(
        budget_text.isEmpty() ? QLatin1String(kDefaultBudget) : budget_text);
    QVERIFY2(budget.has_value(), "SAK_LIVE_EVAL_BUDGET_USD is not a dollar amount");
    const QTemporaryDir chats;
    QVERIFY(chats.isValid());
    EvalRunDeps deps;
    // Each run is a fresh chat at the chat's default cap (one shared ledger once refused every
    // long-context task after the first $0.91 of a pair); the pair's limit is deps.budget.
    deps.make_ledger = [] {
        return std::make_shared<sak::ai::ChatSpendLedger>();
    };
    deps.make_requester = [&client](const EvalRunDeps::Ledger& ledger) {
        client.setSpendLedger(ledger);
        return std::make_unique<sak::ai::AiModelClientRequester>(&client);
    };
    deps.vendor_for = [&client](const QString& id) {
        return client.vendorFor(id);
    };
    deps.vendor_id = vendor_id;
    deps.model_id = model_id;
    deps.price = client.priceQuote(*vendor, model_id).card;
    deps.root = chats.path();
    deps.turn_timeout_ms = kTurnTimeoutMs;
    // parseUsdPerMillion reads dollars as micro-dollars (its unit is per million tokens).
    deps.budget = *budget * (sak::ai::kPicoUsdPerUsd / kMicrosPerDollar);
    deps.generated_at = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const EvalReport report = runPairedEval(aiCompactionEvalTasks(),
                                            {evalManualOnlyArm(), evalAutoCompactionArm()},
                                            deps);
    const QByteArray json = QJsonDocument(evalReportJson(report)).toJson();
    const QByteArray markdown = evalReportMarkdown(report).toUtf8();
    const QString stem = QStringLiteral("compaction-eval-%1").arg(vendor_id);
    const QString json_refused = run.writeScanned(
        stem + QStringLiteral(".json"),
        json,
        sak::test::live::liveTextHoldsASecret(QString::fromUtf8(json), run.keys()));
    const QString md_refused = run.writeScanned(
        stem + QStringLiteral(".md"),
        markdown,
        sak::test::live::liveTextHoldsASecret(QString::fromUtf8(markdown), run.keys()));
    const std::optional<bool> retired = keys.retire();
    QVERIFY2(json_refused.isEmpty(), qPrintable(json_refused));
    QVERIFY2(md_refused.isEmpty(), qPrintable(md_refused));
    QVERIFY2(retired.value_or(false), "the temporary key vault was not deleted");
    qInfo().noquote() << vendor_id << model_id << "verdict" << report.verdict;
}

QTEST_GUILESS_MAIN(TestAiCompactionEvalLive)
#include "test_ai_compaction_eval_live.moc"
