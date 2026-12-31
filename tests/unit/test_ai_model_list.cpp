// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_list.cpp
/// @brief The model list the AI Assistant offers (owner decision D1) and its cache.
///
/// Replaces test_ai_model_catalog, which pinned the GPT-5.6-only rule of 2026-07-30 that D1
/// retired: a vendor's live list is joined with each model's capability record and only the models
/// that call tools are offered; the rest are left out and counted. OpenAI's tool-calling facts
/// come from the vendored models.dev snapshot (catalog source) and the preset rules. The list is
/// kept in data/config/ai_models_<vendor>.json, written without following a link (junction canary).
/// Reads the vendor rows from resources/ai.qrc.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_vendor.h"

#include "../support/junction_fixture.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

using sak::ai::CachedModelList;
using sak::ai::CapabilitySource;
using sak::ai::CapabilityState;
using sak::ai::ModelCapabilityRecord;
using sak::ai::ModelListSelection;

namespace {

const sak::ai::ModelVendorPreset* builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

CachedModelList sampleList() {
    return {.vendor_id = QStringLiteral("openai"),
            .fetched_at = QDateTime(QDate(2026, 11, 18), QTime(5, 30), QTimeZone(QTimeZone::UTC)),
            .models = {QStringLiteral("gpt-5.6-sol"), QStringLiteral("gpt-4o")},
            .entries = {},
            .refused = {}};
}

bool writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

}  // namespace

class AiModelListTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void openAiToolFactsComeFromTheCatalogueAndThePreset();
    void offersOnlyModelsThatCallTools();
    void excludedModelsAreLeftOutWithTheRowsReason();
    void blankAndRepeatedIdsAreDropped();
    void cacheRoundTrips();
    void missingCacheIsNoList();
    void cacheThatIsNotAModelListIsRefused();
    void cacheIsNeverWrittenThroughAJunction();
};

// Catalog facts are exact ids from the snapshot (source Catalogue); the preset's gpt-5.6 rule
// outranks them; an id neither names stays unknown, and its tool turns are refused.
void AiModelListTests::openAiToolFactsComeFromTheCatalogueAndThePreset() {
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    // The row names its models.dev provider; the built-in catalog lays the vendored snapshot's
    // facts into it (test_ai_model_price pins the snapshot itself).
    QCOMPARE(openai->catalogue, QStringLiteral("openai"));
    QCOMPARE(openai->row.value(QStringLiteral("catalogue_fetched")).toString(),
             QStringLiteral("2026-11-19"));

    const ModelCapabilityRecord gpt4o =
        ModelCapabilityRecord::fromVendorRow(*openai, QStringLiteral("gpt-4o"));
    QCOMPARE(gpt4o.tool_calling.state, CapabilityState::Yes);
    QCOMPARE(gpt4o.tool_calling.source, CapabilitySource::Catalogue);
    QVERIFY(gpt4o.canRunToolTurns());
    const ModelCapabilityRecord sol =
        ModelCapabilityRecord::fromVendorRow(*openai, QStringLiteral("gpt-5.6-sol"));
    QCOMPARE(sol.tool_calling.source, CapabilitySource::Preset);
    QVERIFY(sol.canRunToolTurns());
    // A prefix of a cataloged id is not that id.
    const ModelCapabilityRecord dated =
        ModelCapabilityRecord::fromVendorRow(*openai, QStringLiteral("gpt-4o-2099-01-01"));
    QCOMPARE(dated.tool_calling.state, CapabilityState::Unknown);
    QVERIFY(!dated.canRunToolTurns());
    // An audio model is not taken from the catalog: the Responses chat wire carries text.
    QVERIFY(!ModelCapabilityRecord::fromVendorRow(*openai, QStringLiteral("gpt-realtime-2.1"))
                 .canRunToolTurns());
}

void AiModelListTests::offersOnlyModelsThatCallTools() {
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    const ModelListSelection selection =
        sak::ai::selectToolCallingModels(*openai,
                                         {QStringLiteral("gpt-4o"),
                                          QStringLiteral("text-embedding-3-small"),
                                          QStringLiteral("gpt-5.6-sol"),
                                          QStringLiteral("gpt-5.4"),
                                          QStringLiteral("whisper-1")});
    // GPT-5.6 is no longer the only line offered (D1 retired the 2026-07-30 rule).
    QCOMPARE(selection.offered,
             (QStringList{QStringLiteral("gpt-4o"),
                          QStringLiteral("gpt-5.6-sol"),
                          QStringLiteral("gpt-5.4")}));
    QCOMPARE(selection.without_tools,
             (QStringList{QStringLiteral("text-embedding-3-small"), QStringLiteral("whisper-1")}));
    QVERIFY(selection.excluded.isEmpty());
    QCOMPARE(selection.summary(),
             QStringLiteral("models that call tools offered: 3; left out, tool calling not "
                            "confirmed: 2"));
}

void AiModelListTests::excludedModelsAreLeftOutWithTheRowsReason() {
    auto vendor = *builtinVendor(QStringLiteral("meta"));
    // Even a model whose tool calling is confirmed is left out when the row excludes it.
    vendor.row.insert(QStringLiteral("model_facts"),
                      QJsonArray{QJsonObject{{QStringLiteral("starts_with"),
                                              QJsonArray{QStringLiteral("muse-spark")}},
                                             {QStringLiteral("tool_calling"), true}}});
    const ModelListSelection selection = sak::ai::selectToolCallingModels(
        vendor, {QStringLiteral("muse-spark-1.3"), QStringLiteral("muse-spark-1.3-contributor")});
    QCOMPARE(selection.offered, QStringList{QStringLiteral("muse-spark-1.3")});
    QCOMPARE(selection.excluded, QStringList{QStringLiteral("muse-spark-1.3-contributor")});
    QVERIFY(selection.summary().contains(vendor.exclude_reason));
    QVERIFY(!vendor.exclude_reason.isEmpty());
}

void AiModelListTests::blankAndRepeatedIdsAreDropped() {
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    const ModelListSelection selection = sak::ai::selectToolCallingModels(
        *openai,
        {QStringLiteral(" gpt-4o "), QStringLiteral("gpt-4o"), QStringLiteral("  "), QString()});
    QCOMPARE(selection.offered, QStringList{QStringLiteral("gpt-4o")});
    QVERIFY(selection.without_tools.isEmpty());
}

void AiModelListTests::cacheRoundTrips() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("config/ai_models_openai.json"));
    const auto saved = sak::ai::saveModelListCache(path, sampleList());
    QVERIFY2(saved, qPrintable(saved ? QString() : saved.error()));
    const auto loaded = sak::ai::loadModelListCache(path, QStringLiteral("openai"));
    QVERIFY2(loaded, qPrintable(loaded ? QString() : loaded.error()));
    QVERIFY(loaded->has_value());
    QCOMPARE((*loaded)->models, sampleList().models);
    QCOMPARE((*loaded)->fetched_at, sampleList().fetched_at);
    QVERIFY(sak::ai::modelListCachePath(QStringLiteral("openai"))
                .endsWith(QStringLiteral("/ai_models_openai.json")));
}

void AiModelListTests::missingCacheIsNoList() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto loaded = sak::ai::loadModelListCache(
        QDir(dir.path()).filePath(QStringLiteral("ai_models_openai.json")),
        QStringLiteral("openai"));
    QVERIFY(loaded);
    QVERIFY(!loaded->has_value());
}

// Never a guessed list: another vendor's file, a wrong version, a bad id, or an oversized file
// is refused with the reason.
void AiModelListTests::cacheThatIsNotAModelListIsRefused() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("ai_models_openai.json"));
    QVERIFY(sak::ai::saveModelListCache(path, sampleList()));
    QVERIFY(!sak::ai::loadModelListCache(path, QStringLiteral("meta")));

    const QByteArray bad_version =
        R"({"format_version":2,"vendor":"openai","fetched_at":"2026-11-18T05:30:00Z","models":[]})";
    QVERIFY(writeBytes(path, bad_version));
    QVERIFY(!sak::ai::loadModelListCache(path, QStringLiteral("openai")));
    const QByteArray bad_id =
        R"({"format_version":1,"vendor":"openai","fetched_at":"2026-11-18T05:30:00Z","models":["gpt 4"]})";
    QVERIFY(writeBytes(path, bad_id));
    QVERIFY(!sak::ai::loadModelListCache(path, QStringLiteral("openai")));
    QVERIFY(writeBytes(path, QByteArray(sak::ai::kModelListCacheMaxBytes + 1, ' ')));
    const auto oversized = sak::ai::loadModelListCache(path, QStringLiteral("openai"));
    QVERIFY(!oversized);
    QVERIFY2(oversized.error().contains(QStringLiteral("larger than")),
             qPrintable(oversized.error()));

    CachedModelList unsafe = sampleList();
    unsafe.models.append(QStringLiteral("bad\nid"));
    QVERIFY(!sak::ai::saveModelListCache(path, unsafe));
}

void AiModelListTests::cacheIsNeverWrittenThroughAJunction() {
    QTemporaryDir dir;
    QTemporaryDir outside;
    QVERIFY(dir.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    const QString config = QDir(dir.path()).filePath(QStringLiteral("config"));
    QVERIFY(sak::test::createJunction(config, outside.path()));

    const auto saved = sak::ai::saveModelListCache(
        QDir(config).filePath(QStringLiteral("ai_models_openai.json")), sampleList());
    QVERIFY(!saved);
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

QTEST_GUILESS_MAIN(AiModelListTests)
#include "test_ai_model_list.moc"
