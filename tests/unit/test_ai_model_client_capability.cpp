// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_client_capability.cpp
/// @brief ModelClient::capabilityFor (H7, additive): the row's capability record with the price
/// book's known facts laid in, as a request's capability check sees it. A local Ollama model's
/// context window comes from the technician's facts; without a price book only the row speaks; an
/// unknown vendor knows nothing; the preset's tool-calling rule is kept.

#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_user_facts.h"

#include "../support/loopback_model_vendor.h"

#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;

namespace {

const QString kLocalVendor = QStringLiteral("local");
const QString kLocalModel = QStringLiteral("qwen3:8b");
constexpr qint64 kUserWindow = 32'768;

}  // namespace

class TestAiModelClientCapability : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void anOllamaModelsWindowComesFromTheTechniciansFacts();
    void withoutAPriceBookOnlyTheRowSpeaks();
    void anUnknownVendorKnowsNothing();
    void thePresetsToolRuleIsKept();
};

void TestAiModelClientCapability::anOllamaModelsWindowComesFromTheTechniciansFacts() {
    auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"),
                                              false,
                                              kLocalVendor,
                                              QJsonObject{{QStringLiteral("family"),
                                                           QStringLiteral("ollama")}});
    QVERIFY(vendors);
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    ModelUserFactBook facts;
    facts.set(kLocalVendor,
              kLocalModel,
              ModelUserFacts{.tool_calling = {}, .context_window = kUserWindow, .price = {}});
    auto book = std::make_shared<ModelPriceBook>();
    book->setUserFacts(facts);
    client.setPriceBook(book);
    const ModelCapabilityRecord record = client.capabilityFor(kLocalVendor, kLocalModel);
    QCOMPARE(record.context_window.value, std::optional<qint64>(kUserWindow));
    QCOMPARE(record.context_window.source, CapabilitySource::User);
}

void TestAiModelClientCapability::withoutAPriceBookOnlyTheRowSpeaks() {
    auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"),
                                              false,
                                              kLocalVendor,
                                              QJsonObject{{QStringLiteral("family"),
                                                           QStringLiteral("ollama")}});
    QVERIFY(vendors);
    const ModelClient client(sak::test::loopCredentials(), &*vendors);
    QVERIFY(!client.capabilityFor(kLocalVendor, kLocalModel).context_window.value.has_value());
}

void TestAiModelClientCapability::anUnknownVendorKnowsNothing() {
    auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"));
    QVERIFY(vendors);
    const ModelClient client(sak::test::loopCredentials(), &*vendors);
    const ModelCapabilityRecord record = client.capabilityFor(QStringLiteral("nobody"),
                                                              kLocalModel);
    QVERIFY(!record.context_window.value.has_value());
    QCOMPARE(record.tool_calling.state, CapabilityState::Unknown);
    QCOMPARE(record.vendor_id, QStringLiteral("nobody"));
}

void TestAiModelClientCapability::thePresetsToolRuleIsKept() {
    auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"));
    QVERIFY(vendors);
    const ModelClient client(sak::test::loopCredentials(), &*vendors);
    QVERIFY(
        client.capabilityFor(sak::test::kLoopVendor, sak::test::kLoopToolModel).canRunToolTurns());
    QVERIFY(
        !client.capabilityFor(sak::test::kLoopVendor, QStringLiteral("other")).canRunToolTurns());
}

QTEST_GUILESS_MAIN(TestAiModelClientCapability)
#include "test_ai_model_client_capability.moc"
