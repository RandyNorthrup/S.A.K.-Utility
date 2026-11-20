// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_qc.h"

#include <QJsonArray>
#include <QTest>

using namespace sak::flow;

namespace {

QJsonObject filter(const QString& id,
                   const QString& type,
                   const QString& severity,
                   const QJsonArray& bad,
                   const QJsonArray& good = {}) {
    return QJsonObject{{QStringLiteral("id"), id},
                       {QStringLiteral("type"), type},
                       {QStringLiteral("severity"), severity},
                       {QStringLiteral("message"), QStringLiteral("message of ") + id},
                       {QStringLiteral("examples"),
                        QJsonObject{{QStringLiteral("bad"), bad}, {QStringLiteral("good"), good}}}};
}

QJsonObject example(const QString& text) {
    return QJsonObject{{QStringLiteral("text"), text}};
}

FlowQcEngine engineOf(const QJsonArray& filters) {
    const auto engine = FlowQcEngine::fromJson(QJsonObject{{QStringLiteral("filters"), filters}});
    if (!engine) {
        qFatal("test filters do not load: %s", qPrintable(engine.error()));
    }
    return *engine;
}

const QString kGoodReport = QStringLiteral(
    "# Disk check\n\nThe drive was checked with SMART and a surface scan; both passed.\n\n"
    "## Changes made\n\nNo changes were made to this PC.\n\n## Recommendations\n\nNone.\n");

}  // namespace

class FlowQcTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void builtInFiltersLoadAndProveThemselves();
    void builtInBadExamplesAreCaught();
    void filterWhoseExampleFailsCannotBeLoaded();
    void filterWithoutABadExampleIsRefused();
    void askBlocksUntilAnswered();
    void waivableBlockTakesAReason();
    void receiptCoversExactlyItsText();
    void unloggedClaimNeedsASuccessfulChange();
};

void FlowQcTests::builtInFiltersLoadAndProveThemselves() {
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY2(engine.has_value(), qPrintable(engine ? QString() : engine.error()));
    QVERIFY(engine->selfTest().isEmpty());
    QVERIFY(engine->filterCount() >= 6);
    const auto receipt = engine->check({kGoodReport, QStringLiteral("report"), {}}, {});
    QVERIFY2(receipt.has_value(), qPrintable(receipt ? QString() : receipt.error()));
}

void FlowQcTests::builtInBadExamplesAreCaught() {
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY(engine.has_value());
    const QString bad = kGoodReport + QStringLiteral("\nYour PC is now virus-free.\n");
    const auto refused = engine->check({bad, QStringLiteral("report"), {}}, {});
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QStringLiteral("virus-free")));
}

void FlowQcTests::filterWhoseExampleFailsCannotBeLoaded() {
    QJsonObject never = filter(QStringLiteral("no-promises"),
                               QStringLiteral("never-say"),
                               QStringLiteral("block"),
                               {example(QStringLiteral("It is fine."))});
    never.insert(QStringLiteral("words"), QJsonArray{QStringLiteral("guaranteed")});
    const auto engine =
        FlowQcEngine::fromJson(QJsonObject{{QStringLiteral("filters"), QJsonArray{never}}});
    QVERIFY(!engine.has_value());
    QVERIFY2(engine.error().contains(QStringLiteral("bad example 1 is not caught")),
             qPrintable(engine.error()));
}

void FlowQcTests::filterWithoutABadExampleIsRefused() {
    const auto engine = FlowQcEngine::fromJson(QJsonObject{
        {QStringLiteral("filters"),
         QJsonArray{
             filter(QStringLiteral("empty"), QStringLiteral("ask"), QStringLiteral("ask"), {})}}});
    QVERIFY(!engine.has_value());
    QVERIFY(engine.error().contains(QStringLiteral("no bad example")));
}

void FlowQcTests::askBlocksUntilAnswered() {
    const FlowQcEngine engine = engineOf(QJsonArray{filter(QStringLiteral("customer-saw-it"),
                                                           QStringLiteral("ask"),
                                                           QStringLiteral("ask"),
                                                           {example(QStringLiteral("anything"))})});
    FlowQcDraft draft{QStringLiteral("text"), QStringLiteral("report"), {}};
    QVERIFY(!engine.check(draft, {}).has_value());
    draft.answers.insert(QStringLiteral("customer-saw-it"),
                         QStringLiteral("shown on screen at pickup"));
    const auto receipt = engine.check(draft, {});
    QVERIFY(receipt.has_value());
    QCOMPARE(receipt->findings.first().answer, QStringLiteral("shown on screen at pickup"));
}

void FlowQcTests::waivableBlockTakesAReason() {
    QJsonObject pattern = filter(QStringLiteral("no-links"),
                                 QStringLiteral("pattern"),
                                 QStringLiteral("block"),
                                 {example(QStringLiteral("see https://x.example"))},
                                 {example(QStringLiteral("no link here"))});
    pattern.insert(QStringLiteral("patterns"), QJsonArray{QStringLiteral("https?://")});
    FlowQcDraft draft{QStringLiteral("Driver from https://vendor.example/driver"),
                      QStringLiteral("report"),
                      {{QStringLiteral("no-links"),
                        QStringLiteral("the customer asked for the link")}}};
    QVERIFY(!engineOf(QJsonArray{pattern}).check(draft, {}).has_value());
    pattern.insert(QStringLiteral("waivable"), true);
    QVERIFY(engineOf(QJsonArray{pattern}).check(draft, {}).has_value());
}

void FlowQcTests::receiptCoversExactlyItsText() {
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY(engine.has_value());
    const auto receipt = engine->check({kGoodReport, QStringLiteral("report"), {}}, {});
    QVERIFY(receipt.has_value());
    QVERIFY(engine->receiptCovers(*receipt, kGoodReport));
    QVERIFY(engine->receiptCovers(*receipt,
                                  QString(kGoodReport).replace(u'\n', QStringLiteral("\n\n"))));
    QVERIFY(
        !engine->receiptCovers(*receipt, kGoodReport + QStringLiteral("Your PC is virus-free.")));
    const auto back = FlowQcReceipt::fromJson(receipt->toJson());
    QVERIFY(back.has_value());
    QVERIFY(engine->receiptCovers(*back, kGoodReport));
}

void FlowQcTests::unloggedClaimNeedsASuccessfulChange() {
    const auto engine = FlowQcEngine::builtIn();
    QVERIFY(engine.has_value());
    const QString claim = kGoodReport + QStringLiteral("\nWe uninstalled Toolbar Helper.\n");
    FlowQcContext context;
    context.changes.append(
        {QStringLiteral("Toolbar Helper"), QStringLiteral("uninstall"), QStringLiteral("failed")});
    QVERIFY(!engine->check({claim, QStringLiteral("report"), {}}, context).has_value());
    context.changes.first().status = QStringLiteral("succeeded");
    QVERIFY(engine->check({claim, QStringLiteral("report"), {}}, context).has_value());
}

QTEST_GUILESS_MAIN(FlowQcTests)
#include "test_flow_qc.moc"
