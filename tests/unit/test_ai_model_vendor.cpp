// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_vendor.cpp
/// @brief The model vendor catalogue (resources/ai/model_vendors.json) and its reader.
///
/// The catalogue decides which vendors the assistant may offer, how each is signed in to, and
/// which models are never offered. A reader that guessed (an unknown family read as the default,
/// a missing field left empty) would offer a vendor the design never approved, so every refusal
/// below is a fail-closed rule, and the built-in rows are checked against the owner's decisions
/// in docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md.

#include "sak/ai/ai_model_vendor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

namespace {

QJsonObject familyRow() {
    return QJsonObject{{QStringLiteral("output_cap_param"), QStringLiteral("max_tokens")},
                       {QStringLiteral("tool_choice"), QStringLiteral("auto")},
                       {QStringLiteral("supports_strict_tools"), false},
                       {QStringLiteral("retry_statuses"), QJsonArray{429}},
                       {QStringLiteral("max_retries"), QJsonValue::Null}};
}

QJsonObject allFamilies() {
    QJsonObject families;
    for (const char* name :
         {"responses", "chat", "anthropic", "gemini", "ollama", "bedrock-converse"}) {
        families.insert(QString::fromLatin1(name), familyRow());
    }
    return families;
}

QJsonObject vendorRow(const QString& id) {
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("label"), id.toUpper()},
        {QStringLiteral("family"), QStringLiteral("responses")},
        {QStringLiteral("origin"),
         QJsonObject{{QStringLiteral("kind"), QStringLiteral("fixed")},
                     {QStringLiteral("url"), QStringLiteral("https://api.example.test")}}},
        {QStringLiteral("auth"), QJsonArray{QStringLiteral("api_key")}},
        {QStringLiteral("auth_header"), QStringLiteral("bearer")},
        {QStringLiteral("models"),
         QJsonObject{{QStringLiteral("path"), QStringLiteral("/v1/models")}}},
        {QStringLiteral("quirks"), QJsonObject{{QStringLiteral("supports_strict_tools"), true}}}};
}

QByteArray catalogue(const QJsonArray& vendors, const QJsonObject& families = allFamilies()) {
    return QJsonDocument(QJsonObject{{QStringLiteral("format_version"), 1},
                                     {QStringLiteral("checked_on"), QStringLiteral("2026-11-16")},
                                     {QStringLiteral("families"), families},
                                     {QStringLiteral("vendors"), vendors}})
        .toJson();
}

}  // namespace

class AiModelVendorTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void builtinCatalogueLoads();
    void builtinRowsMatchTheOwnersDecisions();
    void metaContributorModelsAreNeverOffered();
    void vendorOverridesMergeOverTheFamilyDefaults();
    void unknownFamilyRefusesTheWholeCatalogue();
    void unknownAuthHeaderRefusesTheWholeCatalogue();
    void duplicateVendorRefusesTheWholeCatalogue();
    void plainHttpFixedOriginIsRefused();
    void missingFamilyTableIsRefused();
    void vendorWithoutSignInMethodIsRefused();
};

void AiModelVendorTests::builtinCatalogueLoads() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY2(registry, qPrintable(registry ? QString() : registry.error()));
    QVERIFY(!registry->vendors().isEmpty());
    QCOMPARE(registry->checkedOn(), QStringLiteral("2026-11-16"));
}

// D1-D13 of the plan, as they show in the rows: Claude and Gemini consumer plans are never a
// sign-in method; the ChatGPT plan only on its own OpenAI row (openai-plan: the plan's rules,
// plan usage, no API key), never on the API-key row; Meta is a full vendor; Azure offers device
// code; OpenRouter routes with zero data retention.
void AiModelVendorTests::builtinRowsMatchTheOwnersDecisions() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY(registry);
    for (const auto& vendor : registry->vendors()) {
        QVERIFY2(!vendor.auth_methods.contains(QStringLiteral("claude_plan")),
                 qPrintable(vendor.id));
        QVERIFY2(!vendor.auth_methods.contains(QStringLiteral("google_account")),
                 qPrintable(vendor.id));
        if (vendor.id != QLatin1String("openai-plan")) {
            QVERIFY2(!vendor.auth_methods.contains(QStringLiteral("chatgpt_plan")),
                     qPrintable(vendor.id));
        }
    }
    const auto* openai = registry->vendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    QCOMPARE(openai->auth_methods, QStringList{QStringLiteral("api_key")});
    QVERIFY(openai->server_side_state);
    const auto* plan = registry->vendor(QStringLiteral("openai-plan"));
    QVERIFY(plan != nullptr);
    QCOMPARE(plan->auth_methods, QStringList{QStringLiteral("chatgpt_plan")});
    QCOMPARE(plan->origin_url, QStringLiteral("https://api.openai.com"));
    QCOMPARE(plan->price_source, QStringLiteral("plan"));
    QVERIFY(plan->quirks.chatgpt_plan && plan->quirks.sends_store_false);
    QVERIFY(!plan->server_side_state);
    QVERIFY(!plan->quirks.retry_statuses.contains(429));
    QVERIFY(plan->quirks.quota_error_codes.contains(
        QStringLiteral("subscription_sharing_usage_limit_exceeded")));
    const auto* meta = registry->vendor(QStringLiteral("meta"));
    QVERIFY(meta != nullptr);
    QCOMPARE(meta->family, sak::ai::ModelWireFamily::Responses);
    QCOMPARE(meta->origin_url, QStringLiteral("https://api.meta.ai"));
    QVERIFY(!meta->server_side_state);
    // Owner ruling D16: no CLI token route anywhere (az, aws, gcloud); Vertex is an express-mode
    // API key, Bedrock its own key or IAM Identity Center's device code, Azure a key or Entra's.
    for (const sak::ai::ModelVendorPreset& vendor : registry->vendors()) {
        for (const QString& method : vendor.auth_methods) {
            QVERIFY2(!method.contains(QStringLiteral("cli")) &&
                         !method.contains(QStringLiteral("gcloud")),
                     qPrintable(vendor.id + QLatin1Char('/') + method));
        }
    }
    QCOMPARE(registry->vendor(QStringLiteral("vertex"))->auth_methods,
             QStringList{QStringLiteral("api_key")});
    QVERIFY(registry->vendor(QStringLiteral("bedrock"))
                ->auth_methods.contains(QStringLiteral("aws_sso_device_code")));
    QVERIFY(registry->vendor(QStringLiteral("azure"))
                ->auth_methods.contains(QStringLiteral("entra_device_code")));
    const auto* openrouter = registry->vendor(QStringLiteral("openrouter"));
    QVERIFY(openrouter != nullptr);
    QCOMPARE(openrouter->row.value(QStringLiteral("quirks"))
                 .toObject()
                 .value(QStringLiteral("default_routing"))
                 .toObject()
                 .value(QStringLiteral("provider"))
                 .toObject()
                 .value(QStringLiteral("zdr")),
             QJsonValue(true));
}

// Meta's terms 6.2 forbid confidential data in the Contributor Services; a technician's prompts
// carry a customer's logs and paths.
void AiModelVendorTests::metaContributorModelsAreNeverOffered() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY(registry);
    const auto* meta = registry->vendor(QStringLiteral("meta"));
    QVERIFY(meta != nullptr);
    QVERIFY(meta->excludesModel(QStringLiteral("muse-spark-1.3-contributor")));
    QVERIFY(meta->excludesModel(QStringLiteral("muse-spark-1.2-contributor")));
    QVERIFY(!meta->excludesModel(QStringLiteral("muse-spark-1.3")));
    QVERIFY(!meta->excludesModel(QStringLiteral("muse-wonder-1.0")));
    QVERIFY(!meta->exclude_reason.isEmpty());
}

void AiModelVendorTests::vendorOverridesMergeOverTheFamilyDefaults() {
    const auto registry = sak::ai::ModelVendorRegistry::fromJson(
        catalogue(QJsonArray{vendorRow(QStringLiteral("a"))}));
    QVERIFY2(registry, qPrintable(registry ? QString() : registry.error()));
    const auto* vendor = registry->vendor(QStringLiteral("a"));
    QVERIFY(vendor != nullptr);
    QVERIFY(vendor->quirks.supports_strict_tools);                            // the override
    QCOMPARE(vendor->quirks.output_cap_param, QStringLiteral("max_tokens"));  // the default
    QCOMPARE(vendor->quirks.retry_statuses, QList<int>{429});
    QVERIFY(!vendor->quirks.max_retries.has_value());
}

void AiModelVendorTests::unknownFamilyRefusesTheWholeCatalogue() {
    QJsonObject row = vendorRow(QStringLiteral("a"));
    row.insert(QStringLiteral("family"), QStringLiteral("telepathy"));
    const auto registry = sak::ai::ModelVendorRegistry::fromJson(
        catalogue(QJsonArray{vendorRow(QStringLiteral("b")), row}));
    QVERIFY(!registry);
    QVERIFY2(registry.error().contains(QStringLiteral("telepathy")), qPrintable(registry.error()));
}

void AiModelVendorTests::unknownAuthHeaderRefusesTheWholeCatalogue() {
    QJsonObject row = vendorRow(QStringLiteral("a"));
    row.insert(QStringLiteral("auth_header"), QStringLiteral("cookie"));
    QVERIFY(!sak::ai::ModelVendorRegistry::fromJson(catalogue(QJsonArray{row})));
}

void AiModelVendorTests::duplicateVendorRefusesTheWholeCatalogue() {
    QVERIFY(!sak::ai::ModelVendorRegistry::fromJson(
        catalogue(QJsonArray{vendorRow(QStringLiteral("a")), vendorRow(QStringLiteral("a"))})));
}

// A key is never sent over plain HTTP to a vendor's fixed origin (plan 4.6a).
void AiModelVendorTests::plainHttpFixedOriginIsRefused() {
    QJsonObject row = vendorRow(QStringLiteral("a"));
    row.insert(QStringLiteral("origin"),
               QJsonObject{{QStringLiteral("kind"), QStringLiteral("fixed")},
                           {QStringLiteral("url"), QStringLiteral("http://api.example.test")}});
    QVERIFY(!sak::ai::ModelVendorRegistry::fromJson(catalogue(QJsonArray{row})));
}

void AiModelVendorTests::missingFamilyTableIsRefused() {
    QJsonObject families = allFamilies();
    families.remove(QStringLiteral("gemini"));
    QVERIFY(!sak::ai::ModelVendorRegistry::fromJson(
        catalogue(QJsonArray{vendorRow(QStringLiteral("a"))}, families)));
}

void AiModelVendorTests::vendorWithoutSignInMethodIsRefused() {
    QJsonObject row = vendorRow(QStringLiteral("a"));
    row.insert(QStringLiteral("auth"), QJsonArray{});
    QVERIFY(!sak::ai::ModelVendorRegistry::fromJson(catalogue(QJsonArray{row})));
}

QTEST_GUILESS_MAIN(AiModelVendorTests)
#include "test_ai_model_vendor.moc"
