// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_picker.cpp
/// @brief The provider picker's and model list's data (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 5,
///        4.5): the vendors in order with their set-up state, every model with the reason it is
///        grayed (a vendor's own refusal in its words), the list's and the technician's facts
///        reaching the record and ModelClient, hosted web search only where the vendor has it, a
///        local model's tool calling confirmed by the technician, and the kept list's entries and
///        refusals.

#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_picker.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai/ai_model_vendor.h"

#include "../support/loopback_model_vendor.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using sak::ai::CapabilitySource;
using sak::ai::CapabilityState;
using sak::ai::ModelChoice;
using sak::ai::ModelCredentialPlace;
using sak::ai::ModelPriceBook;
using sak::ai::ModelVendorChoice;
using sak::ai::ModelVendorPreset;

namespace {

const ModelVendorPreset& vendor(const char* id) {
    static const ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const ModelVendorPreset* found = registry ? registry->vendor(QString::fromLatin1(id)) : nullptr;
    return found != nullptr ? *found : kNone;
}

const ModelVendorChoice* choiceOf(const QVector<ModelVendorChoice>& choices, const char* id) {
    for (const ModelVendorChoice& choice : choices) {
        if (choice.vendor_id == QLatin1String(id)) {
            return &choice;
        }
    }
    return nullptr;
}

qsizetype positionOf(const QVector<ModelVendorChoice>& choices, const char* id) {
    for (qsizetype index = 0; index < choices.size(); ++index) {
        if (choices.at(index).vendor_id == QLatin1String(id)) {
            return index;
        }
    }
    return -1;
}

const ModelChoice* modelOf(const QVector<ModelChoice>& choices, const char* id) {
    for (const ModelChoice& choice : choices) {
        if (choice.model_id == QLatin1String(id)) {
            return &choice;
        }
    }
    return nullptr;
}

/// Google's words when it refused gemini-2.5-flash-lite to a new key in live run 2
/// (tests/fixtures/ai_vendors/gemini/live-03-streamed-answer.json).
const QString kGeminiRefusal =
    QStringLiteral("This model models/gemini-2.5-flash-lite is no longer available to new users.");

}  // namespace

class AiModelPickerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void vendorsComeOfferedAndSetUpFirstWithTheirState();
    void everyGreyedModelSaysWhy();
    void aVendorsRefusalIsShownInItsOwnWords();
    void listFactsReachTheRecordAtTheirRank();
    void hostedWebSearchOnlyWhereTheVendorHasIt();
    void onlyALocalModelsToolCallingIsTheTechniciansToConfirm();
    void modelClientRunsAConfirmedLocalModelsToolTurn();
    void modelClientRecordsAVendorsRefusal();
    void theKeptListCarriesItsEntriesAndRefusals();
};

void AiModelPickerTests::vendorsComeOfferedAndSetUpFirstWithTheirState() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY(registry);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<sak::ai::ModelCredentialSource>();
    sak::ai::ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("anthropic"),
                             QStringLiteral("test-key-") + QString(32, u'a'),
                             ModelCredentialPlace::Session));
    QVERIFY(store.saveApiKey(vendor("gemini"),
                             QStringLiteral("test-key-") + QString(32, u'g'),
                             ModelCredentialPlace::Vault));
    const QVector<ModelVendorChoice> choices = sak::ai::modelVendorChoices(*registry, store);
    QCOMPARE(choices.size(), registry->vendors().size());
    const ModelVendorChoice* anthropic = choiceOf(choices, "anthropic");
    QVERIFY(anthropic && anthropic->offered && anthropic->set_up);
    QCOMPARE(anthropic->state, QStringLiteral("API key saved (session)"));
    QCOMPARE(choiceOf(choices, "gemini")->state, QStringLiteral("API key saved (vault)"));
    const ModelVendorChoice* ollama = choiceOf(choices, "ollama");
    QVERIFY(ollama && ollama->set_up);
    QCOMPARE(ollama->state, QStringLiteral("Local server at http://127.0.0.1:11434"));
    const ModelVendorChoice* openai = choiceOf(choices, "openai");
    QVERIFY(openai && openai->offered && !openai->set_up);
    QCOMPARE(openai->state, QStringLiteral("Not set up"));
    // A custom server with no address is not set up; Azure and Bedrock are not offered at all.
    QCOMPARE(choiceOf(choices, "custom")->state, QStringLiteral("Not set up"));
    QVERIFY(!choiceOf(choices, "azure")->offered);
    QVERIFY(!choiceOf(choices, "azure")->not_offered_reason.isEmpty());
    QVERIFY(!choiceOf(choices, "bedrock")->offered);
    // Order: offered and set up, offered and not set up, not offered.
    QVERIFY(positionOf(choices, "anthropic") < positionOf(choices, "openai"));
    QVERIFY(positionOf(choices, "gemini") < positionOf(choices, "openai"));
    QVERIFY(positionOf(choices, "openai") < positionOf(choices, "azure"));
    QVERIFY(positionOf(choices, "openai") < positionOf(choices, "bedrock"));
}

void AiModelPickerTests::everyGreyedModelSaysWhy() {
    const ModelPriceBook book;
    const QVector<ModelChoice> meta =
        sak::ai::modelChoices(vendor("meta"),
                              {QStringLiteral("muse-spark-1.3"),
                               QStringLiteral("muse-spark-1.3-contributor"),
                               QStringLiteral("muse-spark-1.3"),
                               QStringLiteral(" "),
                               QStringLiteral("muse-unknown-9")},
                              book);
    QCOMPARE(meta.size(), qsizetype{3});  // blank and repeated ids dropped
    QVERIFY(modelOf(meta, "muse-spark-1.3")->offered);
    QVERIFY(modelOf(meta, "muse-spark-1.3")->reason.isEmpty());
    QVERIFY(modelOf(meta, "muse-spark-1.3")->tooltip().startsWith(QStringLiteral("Context ")));
    QVERIFY(modelOf(meta, "muse-spark-1.3")->tooltip().contains(QStringLiteral("$1.25 in")));
    const ModelChoice* contributor = modelOf(meta, "muse-spark-1.3-contributor");
    QVERIFY(!contributor->offered);
    QVERIFY(contributor->reason.contains(QStringLiteral("Meta terms 6.2")));
    const ModelChoice* unknown = modelOf(meta, "muse-unknown-9");
    QVERIFY(!unknown->offered);
    QCOMPARE(unknown->reason, QStringLiteral("Tool calling not confirmed"));
    QVERIFY(unknown->tooltip().contains(QStringLiteral("price unknown")));
    // The catalog says an embedding model does not call tools.
    const QVector<ModelChoice> openai =
        sak::ai::modelChoices(vendor("openai"), {QStringLiteral("gpt-5.6-sol")}, book);
    QVERIFY(modelOf(openai, "gpt-5.6-sol")->offered);
    // A local server's unknown model is the technician's to confirm.
    const QVector<ModelChoice> ollama =
        sak::ai::modelChoices(vendor("ollama"), {QStringLiteral("llama9:70b")}, book);
    QVERIFY(modelOf(ollama, "llama9:70b")->reason.contains(QStringLiteral("confirm it")));
    QCOMPARE(modelOf(ollama, "llama9:70b")->price.label(), QStringLiteral("no charge (local)"));
}

// Live run 2: Google's own list held gemini-2.5-flash-lite and the catalog says it calls tools,
// yet Google refused it to a new key. Nothing in the list or the facts tells; the refusal does.
void AiModelPickerTests::aVendorsRefusalIsShownInItsOwnWords() {
    ModelPriceBook book;
    const QStringList listed{QStringLiteral("gemini-2.5-flash-lite"),
                             QStringLiteral("gemini-3.1-flash-lite")};
    QVERIFY(modelOf(sak::ai::modelChoices(vendor("gemini"), listed, book), "gemini-2.5-flash-lite")
                ->offered);
    book.recordRefusal(QStringLiteral("gemini"),
                       QStringLiteral("gemini-2.5-flash-lite"),
                       kGeminiRefusal);
    const QVector<ModelChoice> choices = sak::ai::modelChoices(vendor("gemini"), listed, book);
    const ModelChoice* refused = modelOf(choices, "gemini-2.5-flash-lite");
    QVERIFY(!refused->offered);
    QCOMPARE(refused->reason, QStringLiteral("Google Gemini refused it: ") + kGeminiRefusal);
    QVERIFY(modelOf(choices, "gemini-3.1-flash-lite")->offered);
    QVERIFY(book.refusal(QStringLiteral("gemini"), QStringLiteral("GEMINI-2.5-flash-lite"))
                .contains(QStringLiteral("no longer available")));
}

// A list entry's facts rank above the catalog and the preset; the technician's above all.
void AiModelPickerTests::listFactsReachTheRecordAtTheirRank() {
    ModelPriceBook book;
    const QJsonObject entry{
        {QStringLiteral("id"), QStringLiteral("claude-new-9")},
        {QStringLiteral("max_input_tokens"), 300'000},
        {QStringLiteral("max_tokens"), 32'000},
        {QStringLiteral("capabilities"),
         QJsonObject{{QStringLiteral("image_input"),
                      QJsonObject{{QStringLiteral("supported"), true}}},
                     {QStringLiteral("effort"),
                      QJsonObject{{QStringLiteral("supported"), true},
                                  {QStringLiteral("low"),
                                   QJsonObject{{QStringLiteral("supported"), true}}}}}}}};
    book.setListPrices(vendor("anthropic"), {entry}, QDateTime::currentDateTimeUtc());
    const QVector<ModelChoice> choices =
        sak::ai::modelChoices(vendor("anthropic"), {QStringLiteral("claude-new-9")}, book);
    const ModelChoice* listed = modelOf(choices, "claude-new-9");
    QVERIFY(listed->record.context_window.value == std::optional<qint64>(300'000));
    QCOMPARE(listed->record.context_window.source, CapabilitySource::ModelsList);
    QCOMPARE(listed->record.image_input.state, CapabilityState::Yes);
    QVERIFY(listed->record.effort_levels.value ==
            std::optional<QStringList>({QStringLiteral("low")}));
    QCOMPARE(listed->reason,
             QStringLiteral("Tool calling not confirmed"));  // the list says nothing
    // The row a request is sent with carries them; the built-in row does not change.
    const ModelVendorPreset known = book.withKnownFacts(vendor("anthropic"));
    QVERIFY(sak::ai::ModelCapabilityRecord::fromVendorRow(known, QStringLiteral("claude-new-9"))
                .max_output_tokens.value == std::optional<qint64>(32'000));
    QVERIFY(!sak::ai::ModelCapabilityRecord::fromVendorRow(vendor("anthropic"),
                                                           QStringLiteral("claude-new-9"))
                 .max_output_tokens.value.has_value());
}

void AiModelPickerTests::hostedWebSearchOnlyWhereTheVendorHasIt() {
    QVERIFY(sak::ai::vendorHasHostedWebSearch(vendor("openai"), QStringLiteral("gpt-5.6-sol")));
    QVERIFY(sak::ai::vendorHasHostedWebSearch(vendor("openai"), QString()));
    for (const char* id : {"anthropic", "gemini", "meta", "openrouter", "zai", "ollama", "xai"}) {
        QVERIFY2(!sak::ai::vendorHasHostedWebSearch(vendor(id), QStringLiteral("any-model")), id);
    }
}

void AiModelPickerTests::onlyALocalModelsToolCallingIsTheTechniciansToConfirm() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("ai_model_user_facts.json"));
    ModelPriceBook book;
    QVERIFY(!sak::ai::confirmLocalModelToolCalling(
        &book, path, vendor("openai"), QStringLiteral("gpt-4o"), true));
    QVERIFY(!sak::ai::confirmLocalModelToolCalling(&book, path, vendor("ollama"), QString(), true));
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(sak::ai::confirmLocalModelToolCalling(
        &book, path, vendor("ollama"), QStringLiteral("llama9:70b"), true));
    QVERIFY(sak::ai::setLocalModelContextWindow(
        &book, path, vendor("ollama"), QStringLiteral("llama9:70b"), 65'536));
    QVERIFY(!sak::ai::setLocalModelContextWindow(
        &book, path, vendor("ollama"), QStringLiteral("llama9:70b"), 0));
    const QVector<ModelChoice> choices =
        sak::ai::modelChoices(vendor("ollama"), {QStringLiteral("llama9:70b")}, book);
    const ModelChoice* confirmed = modelOf(choices, "llama9:70b");
    QVERIFY(confirmed->offered);
    QCOMPARE(confirmed->record.tool_calling.source, CapabilitySource::User);
    QVERIFY(confirmed->record.context_window.value == std::optional<qint64>(65'536));
    // Kept in data/config for the next start, both facts in one entry.
    const auto saved = sak::ai::loadModelUserFacts(path);
    QVERIFY(saved);
    const auto facts = saved->facts(QStringLiteral("ollama"), QStringLiteral("llama9:70b"));
    QVERIFY(facts && facts->tool_calling == std::optional<bool>(true) &&
            facts->context_window == std::optional<qint64>(65'536));
}

// ModelClient refuses an unconfirmed local model a tool turn, and sends it once the technician
// has confirmed it.
void AiModelPickerTests::modelClientRunsAConfirmedLocalModelsToolTurn() {
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({sak::test::completedEvent("done")})});
    QVERIFY(server.listening());
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    auto book = std::make_shared<ModelPriceBook>();
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    client.setPriceBook(book);
    QStringList failed;
    int ready = 0;
    QObject::connect(&client,
                     &sak::ai::ModelClient::requestFailed,
                     [&failed](const QString& error) { failed.append(error); });
    QObject::connect(&client,
                     &sak::ai::ModelClient::responseReady,
                     [&ready](const sak::ai::OpenAIResponseResult&) { ++ready; });
    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = sak::test::kLoopVendor;
    request.model = QStringLiteral("local-model");
    request.input = QStringLiteral("hello");
    request.enable_local_tools = true;
    client.createResponse(request);
    QCOMPARE(failed.size(), qsizetype{1});
    QVERIFY(failed.first().contains(QStringLiteral("not known to call tools")));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(sak::ai::confirmLocalModelToolCalling(
        book.get(),
        QDir(dir.path()).filePath(QStringLiteral("facts.json")),
        *vendors->vendor(sak::test::kLoopVendor),
        QStringLiteral("local-model"),
        true));
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QCOMPARE(failed.size(), qsizetype{1});
    QCOMPARE(ready, 1);
    QCOMPARE(server.requests().size(), size_t{1});
}

void AiModelPickerTests::modelClientRecordsAVendorsRefusal() {
    const std::string refusal =
        R"({"error":{"code":404,"message":"This model models/gemini-2.5-flash-lite is no )"
        R"(longer available to new users.","status":"NOT_FOUND"}})";
    sak::test::ScriptedLoopbackHttpServer server({sak::test::jsonReply(404, refusal)});
    QVERIFY(server.listening());
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    auto book = std::make_shared<ModelPriceBook>();
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    client.setPriceBook(book);
    QStringList refused;
    QObject::connect(&client,
                     &sak::ai::ModelClient::modelRefused,
                     [&refused](const QString& vendor_id, const QString& model, const QString&) {
                         refused.append(vendor_id + QLatin1Char('/') + model);
                     });
    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = sak::test::kLoopVendor;
    request.model = sak::test::kLoopToolModel;
    request.input = QStringLiteral("hello");
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QCOMPARE(refused,
             QStringList{sak::test::kLoopVendor + QLatin1Char('/') + sak::test::kLoopToolModel});
    QVERIFY(book->refusal(sak::test::kLoopVendor, sak::test::kLoopToolModel)
                .contains(QStringLiteral("no longer available to new users")));
}

void AiModelPickerTests::theKeptListCarriesItsEntriesAndRefusals() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QJsonObject full{
        {QStringLiteral("id"), QStringLiteral("openai/gpt-5-nano")},
        {QStringLiteral("description"), QString(2000, u'x')},
        {QStringLiteral("context_length"), 400'000},
        {QStringLiteral("pricing"),
         QJsonObject{{QStringLiteral("prompt"), QStringLiteral("0.00000005")},
                     {QStringLiteral("completion"), QStringLiteral("0.0000004")}}}};
    const QJsonObject kept = sak::ai::modelsListEntryFacts(vendor("openrouter"), full);
    QVERIFY(!kept.contains(QStringLiteral("description")));
    QCOMPARE(kept.value(QStringLiteral("context_length")).toInt(), 400'000);
    const QString path = QDir(dir.path()).filePath(QStringLiteral("ai_models_openrouter.json"));
    sak::ai::CachedModelList list{.vendor_id = QStringLiteral("openrouter"),
                                  .fetched_at = QDateTime::currentDateTimeUtc(),
                                  .models = {QStringLiteral("openai/gpt-5-nano")},
                                  .entries = {kept},
                                  .refused = {}};
    list.refused.insert(QStringLiteral("openai/gpt-5-nano"), QStringLiteral("not for you"));
    QVERIFY(sak::ai::saveModelListCache(path, list));
    const auto loaded = sak::ai::loadModelListCache(path, QStringLiteral("openrouter"));
    QVERIFY(loaded && loaded->has_value());
    QCOMPARE((*loaded)->entries.size(), qsizetype{1});
    QCOMPARE((*loaded)->refused.value(QStringLiteral("openai/gpt-5-nano")),
             QStringLiteral("not for you"));
    ModelPriceBook book;
    book.setListPrices(vendor("openrouter"), (*loaded)->entries, (*loaded)->fetched_at);
    QCOMPARE(book.quote(vendor("openrouter"), QStringLiteral("openai/gpt-5-nano")).source,
             sak::ai::ModelPriceSource::VendorList);
}

QTEST_GUILESS_MAIN(AiModelPickerTests)
#include "test_ai_model_picker.moc"
