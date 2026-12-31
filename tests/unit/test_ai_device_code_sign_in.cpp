// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_device_code_sign_in.cpp
/// @brief "Sign in with a code" (RFC 8628, plan 4.4) and Azure OpenAI's Entra ID route (D4, D16,
///        plan 4.8) against a loopback fake of the device authorization and token endpoints: the
///        code and address shown, polling at the server's interval until the token, slow_down
///        growing the interval for good, a declined or expired code ending the sign-in, an
///        answer without an https address refused, Cancel silent; Azure's route hidden while no
///        client id is registered, both documented scopes kept as data with the v1 one sent plus
///        offline_access, the token kept in the vault bound to the Azure resource and sent as
///        Bearer only while no API key is loaded, and the refresh rotating the token or, on
///        invalid_grant, clearing it. Contract tests only: no Azure credential exists.

#include "sak/ai/ai_azure_entra_sign_in.h"
#include "sak/ai/ai_device_code_sign_in.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"

#include "../support/loopback_model_vendor.h"

#include <QDateTime>
#include <QDir>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QUrlQuery>

#include <memory>
#include <optional>
#include <string>

using sak::ai::DeviceCodeSignIn;
using sak::test::jsonReply;
using sak::test::LoopbackHttpReply;
using sak::test::ScriptedLoopbackHttpServer;

namespace {

constexpr int kWaitMs = 15'000;

std::string codeAnswer(int interval,
                       const char* verification = "https://microsoft.com/devicelogin") {
    return std::string(R"({"device_code":"dc-123","user_code":"ABCD-EFGH","verification_uri":")") +
           verification + R"(","expires_in":900,"interval":)" + std::to_string(interval) + "}";
}

std::string tokenAnswer(const char* access, const char* refresh) {
    return std::string(R"({"token_type":"Bearer","access_token":")") + access +
           R"(","refresh_token":")" + refresh +
           R"(","expires_in":3600,"scope":"https://ai.azure.com/.default"})";
}

QUrlQuery formOf(const std::string& request) {
    return QUrlQuery(QString::fromStdString(request.substr(request.find("\r\n\r\n") + 4)));
}

/// One device-code sign-in against @p server, its prompt and its outcome.
struct Run {
    explicit Run(const ScriptedLoopbackHttpServer& server) {
        QObject::connect(&flow,
                         &DeviceCodeSignIn::promptReady,
                         &flow,
                         [this](const sak::ai::DeviceCodePrompt& shown) { prompt = shown; });
        QObject::connect(
            &flow,
            &DeviceCodeSignIn::finished,
            &flow,
            [this](bool ok, const QString& message, const sak::ai::DeviceCodeToken& t) {
                outcome = std::pair{ok, message};
                token = t;
            });
        request = {.device_authorization_url = server.url(QStringLiteral("/devicecode")).toString(),
                   .token_url = server.url(QStringLiteral("/token")).toString(),
                   .client_id = QStringLiteral("client-1"),
                   .scope = QStringLiteral("https://ai.azure.com/.default offline_access"),
                   .dialect = sak::ai::DeviceCodeDialect::Rfc8628,
                   .client_secret = QString(),
                   .start_url = QString()};
    }
    DeviceCodeSignIn flow;
    sak::ai::DeviceCodeRequest request;
    std::optional<sak::ai::DeviceCodePrompt> prompt;
    std::optional<std::pair<bool, QString>> outcome;
    sak::ai::DeviceCodeToken token;
};

const sak::ai::ModelVendorPreset& azureRow() {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(QStringLiteral("azure")) : nullptr;
    return found != nullptr ? *found : kNone;
}

/// A vault in a temporary app folder with Azure's resource set.
struct AzureRig {
    AzureRig() {
        store = std::make_unique<sak::ai::ModelCredentialStore>(
            source, QDir(dir.path()).filePath(QStringLiteral("credentials")));
        opened = store->openVault().has_value();
        sak::ai::ModelEndpointSettings endpoints;
        opened = opened && endpoints
                               .setAzure(QStringLiteral("azure"),
                                         QStringLiteral("myres"),
                                         QStringLiteral("gpt-dep"))
                               .has_value();
        source->setEndpointSettings(endpoints);
    }
    QTemporaryDir dir;
    std::shared_ptr<sak::ai::ModelCredentialSource> source =
        std::make_shared<sak::ai::ModelCredentialSource>();
    std::unique_ptr<sak::ai::ModelCredentialStore> store;
    bool opened{false};
};

}  // namespace

class AiDeviceCodeSignInTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theCodeIsShownAndPolledUntilTheToken();
    void slowDownGrowsTheIntervalForGood();
    void aDeclinedOrExpiredCodeEndsTheSignIn();
    void anAnswerWithoutAnHttpsAddressIsRefused();
    void cancelIsSilent();
    void azureIsHiddenWithoutAClientIdAndKeepsBothScopesAsData();
    void azureKeepsTheTokenInTheVaultBoundToTheResource();
    void azureRefreshRotatesTheTokenOrClearsIt();
};

void AiDeviceCodeSignInTests::theCodeIsShownAndPolledUntilTheToken() {
    ScriptedLoopbackHttpServer server({jsonReply(200, codeAnswer(1)),
                                       jsonReply(400, R"({"error":"authorization_pending"})"),
                                       jsonReply(200, tokenAnswer("at-1", "rt-1"))});
    Run run(server);
    QVERIFY(run.flow.start(run.request).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(run.prompt.has_value(), kWaitMs);
    QCOMPARE(run.prompt->user_code, QStringLiteral("ABCD-EFGH"));
    QCOMPARE(run.prompt->verification_uri, QStringLiteral("https://microsoft.com/devicelogin"));
    QCOMPARE(run.prompt->interval_secs, 1);
    QTRY_VERIFY_WITH_TIMEOUT(run.outcome.has_value(), kWaitMs);
    QVERIFY2(run.outcome->first, qPrintable(run.outcome->second));
    QCOMPARE(run.token.access_token, QStringLiteral("at-1"));
    QCOMPARE(run.token.refresh_token, QStringLiteral("rt-1"));
    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{3});
    QCOMPARE(formOf(requests.at(0)).queryItemValue(QStringLiteral("client_id")),
             QStringLiteral("client-1"));
    QCOMPARE(formOf(requests.at(0)).queryItemValue(QStringLiteral("scope"), QUrl::FullyDecoded),
             QStringLiteral("https://ai.azure.com/.default offline_access"));
    for (size_t poll = 1; poll < 3; ++poll) {
        const QUrlQuery form = formOf(requests.at(poll));
        QCOMPARE(form.queryItemValue(QStringLiteral("grant_type"), QUrl::FullyDecoded),
                 QStringLiteral("urn:ietf:params:oauth:grant-type:device_code"));
        QCOMPARE(form.queryItemValue(QStringLiteral("device_code")), QStringLiteral("dc-123"));
    }
    QVERIFY(!run.flow.isRunning());
}

void AiDeviceCodeSignInTests::slowDownGrowsTheIntervalForGood() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(200, codeAnswer(1)), jsonReply(400, R"({"error":"slow_down"})")});
    Run run(server);
    QVERIFY(run.flow.start(run.request).has_value());
    QTRY_COMPARE_WITH_TIMEOUT(server.requests().size(), size_t{2}, kWaitMs);
    QTRY_COMPARE_WITH_TIMEOUT(run.flow.intervalSecs(),
                              1 + sak::ai::kDeviceCodeSlowDownSecs,
                              kWaitMs);
    QVERIFY(run.flow.isRunning());
    run.flow.cancel();
    QVERIFY(!run.outcome.has_value());
}

void AiDeviceCodeSignInTests::aDeclinedOrExpiredCodeEndsTheSignIn() {
    for (const auto& [error, message] :
         {std::pair{"authorization_declined", "The sign-in was declined"},
          std::pair{"access_denied", "The sign-in was declined"},
          std::pair{"expired_token", "The sign-in code expired before the sign-in finished"},
          std::pair{"bad_verification_code",
                    "The sign-in service refused the sign-in (bad_verification_code)"}}) {
        ScriptedLoopbackHttpServer server(
            {jsonReply(200, codeAnswer(1)),
             jsonReply(400, std::string(R"({"error":")") + error + R"("})")});
        Run run(server);
        QVERIFY(run.flow.start(run.request).has_value());
        QTRY_VERIFY_WITH_TIMEOUT(run.outcome.has_value(), kWaitMs);
        QVERIFY(!run.outcome->first);
        QCOMPARE(run.outcome->second, QString::fromLatin1(message));
    }
}

void AiDeviceCodeSignInTests::anAnswerWithoutAnHttpsAddressIsRefused() {
    ScriptedLoopbackHttpServer server({jsonReply(200, codeAnswer(1, "http://devicelogin.test/x"))});
    Run run(server);
    QVERIFY(run.flow.start(run.request).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(run.outcome.has_value(), kWaitMs);
    QVERIFY(!run.outcome->first);
    QCOMPARE(run.outcome->second, QStringLiteral("The sign-in code answer was not complete"));
    QVERIFY(!run.prompt.has_value());
}

void AiDeviceCodeSignInTests::cancelIsSilent() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(200, codeAnswer(1)), jsonReply(200, tokenAnswer("at-1", "rt-1"))});
    Run run(server);
    QVERIFY(run.flow.start(run.request).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(run.prompt.has_value(), kWaitMs);
    run.flow.cancel();
    QTest::qWait(1500);  // past the poll it had
    QVERIFY(!run.outcome.has_value());
    QCOMPARE(server.requests().size(), size_t{1});
}

void AiDeviceCodeSignInTests::azureIsHiddenWithoutAClientIdAndKeepsBothScopesAsData() {
    QVERIFY(!azureRow().id.isEmpty());
    QVERIFY(!sak::ai::azureEntraOffered(azureRow(), QString()));
    QVERIFY(!sak::ai::azureEntraOffered(azureRow(), QStringLiteral("  ")));
    QVERIFY(sak::ai::azureEntraOffered(azureRow(),
                                       QStringLiteral("00000000-0000-0000-0000-000000000001")));
    const auto settings = sak::ai::azureEntraSettings(azureRow());
    QVERIFY(settings.has_value());
    QCOMPARE(settings->authority,
             QStringLiteral("https://login.microsoftonline.com/organizations"));
    QCOMPARE(settings->scope, QStringLiteral("https://ai.azure.com/.default"));
    QCOMPARE(settings->scope_alternative,
             QStringLiteral("https://cognitiveservices.azure.com/.default"));
    const sak::ai::DeviceCodeRequest request =
        sak::ai::azureEntraRequest(*settings, QStringLiteral("client-1"));
    QCOMPARE(request.device_authorization_url,
             QStringLiteral(
                 "https://login.microsoftonline.com/organizations/oauth2/v2.0/devicecode"));
    QCOMPARE(request.token_url,
             QStringLiteral("https://login.microsoftonline.com/organizations/oauth2/v2.0/token"));
    QCOMPARE(request.scope, QStringLiteral("https://ai.azure.com/.default offline_access"));
    QCOMPARE(QString::fromLatin1(sak::ai::kAzureEntraClientIdKey),
             QStringLiteral("ai/azure_entra_client_id"));
}

void AiDeviceCodeSignInTests::azureKeepsTheTokenInTheVaultBoundToTheResource() {
    ScriptedLoopbackHttpServer server({jsonReply(200, codeAnswer(1)),
                                       jsonReply(200, tokenAnswer("at-azure-access", "rt-azure"))});
    AzureRig rig;
    QVERIFY(rig.opened);
    sak::ai::AzureEntraAccount account(
        rig.store.get(),
        rig.source.get(),
        &azureRow(),
        {.client_id = QStringLiteral("client-1"),
         .settings = {.authority = server.origin() + QStringLiteral("/organizations"),
                      .scope = QStringLiteral("https://ai.azure.com/.default"),
                      .scope_alternative = {}}});
    QSignalSpy finished(&account, &sak::ai::AzureEntraAccount::finished);
    QVERIFY(account.startSignIn().has_value());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, kWaitMs);
    QVERIFY2(finished.first().at(0).toBool(), qPrintable(finished.first().at(1).toString()));
    QVERIFY(server.requests().front().starts_with("POST /organizations/oauth2/v2.0/devicecode"));
    const auto record = rig.store->loadRecord(QStringLiteral("azure"),
                                              sak::ai::ModelCredentialKind::OAuth);
    QVERIFY(record.has_value() && record->has_value());
    QCOMPARE((*record)->value(QStringLiteral("origin")).toString(),
             QStringLiteral("https://myres.openai.azure.com"));
    QCOMPARE((*record)->value(QStringLiteral("refresh_token")).toString(),
             QStringLiteral("rt-azure"));
    auto credential = rig.source->credentialFor(azureRow());
    QVERIFY2(credential.has_value(), credential.has_value() ? "" : qPrintable(credential.error()));
    QCOMPARE(credential->header, QByteArray("Authorization"));
    QCOMPARE(credential->value, QByteArray("Bearer at-azure-access"));
    // An API key, once loaded, is what Azure gets (its own api-key header).
    QVERIFY(rig.source->setApiKey(QStringLiteral("azure"), QString(32, QLatin1Char('k'))));
    credential = rig.source->credentialFor(azureRow());
    QVERIFY(credential.has_value());
    QCOMPARE(credential->header, QByteArray("api-key"));
    // Sign out forgets the token.
    QVERIFY(account.signOut().has_value());
    QVERIFY(!account.isSignedIn());
    QVERIFY(!rig.source->hasSignInToken(QStringLiteral("azure")));
}

void AiDeviceCodeSignInTests::azureRefreshRotatesTheTokenOrClearsIt() {
    for (const bool unusable : {false, true}) {
        ScriptedLoopbackHttpServer server(
            {unusable ? jsonReply(400, R"({"error":"invalid_grant"})")
                      : jsonReply(200, tokenAnswer("at-azure-2", "rt-azure-2"))});
        AzureRig rig;
        QVERIFY(rig.opened);
        const QJsonObject record{{QStringLiteral("access_token"), QStringLiteral("at-azure-1")},
                                 {QStringLiteral("refresh_token"), QStringLiteral("rt-azure-1")},
                                 {QStringLiteral("expires_at"),
                                  static_cast<double>(QDateTime::currentMSecsSinceEpoch() + 5000)},
                                 {QStringLiteral("client_id"), QStringLiteral("client-1")},
                                 {QStringLiteral("origin"),
                                  QStringLiteral("https://myres.openai.azure.com")}};
        QVERIFY(
            rig.store
                ->saveRecord(QStringLiteral("azure"), sak::ai::ModelCredentialKind::OAuth, record)
                .has_value());
        sak::ai::AzureEntraAccount account(
            rig.store.get(),
            rig.source.get(),
            &azureRow(),
            {.client_id = QStringLiteral("client-1"),
             .settings = {.authority = server.origin() + QStringLiteral("/organizations"),
                          .scope = QStringLiteral("https://ai.azure.com/.default"),
                          .scope_alternative = {}}});
        QVERIFY(account.loadSavedSignIn().has_value());
        QCOMPARE(rig.source->credentialFor(azureRow()).error(),
                 QString::fromLatin1(sak::ai::kModelTokenNeedsRefresh));
        QObject context;
        std::optional<QString> answer;
        account.refreshToken(QStringLiteral("azure"), &context, [&answer](const QString& error) {
            answer = error;
        });
        QTRY_VERIFY_WITH_TIMEOUT(answer.has_value(), kWaitMs);
        const QUrlQuery form = formOf(server.requests().front());
        QCOMPARE(form.queryItemValue(QStringLiteral("grant_type")),
                 QStringLiteral("refresh_token"));
        QCOMPARE(form.queryItemValue(QStringLiteral("refresh_token")),
                 QStringLiteral("rt-azure-1"));
        const auto saved = rig.store->loadRecord(QStringLiteral("azure"),
                                                 sak::ai::ModelCredentialKind::OAuth);
        QVERIFY(saved.has_value());
        if (unusable) {
            QVERIFY(answer->contains(QStringLiteral("sign in with a code again")));
            QVERIFY(!saved->has_value());
            QVERIFY(!rig.source->hasSignInToken(QStringLiteral("azure")));
        } else {
            QVERIFY2(answer->isEmpty(), qPrintable(*answer));
            QCOMPARE((*saved)->value(QStringLiteral("refresh_token")).toString(),
                     QStringLiteral("rt-azure-2"));
            QCOMPARE(
                rig.source->credentialFor(azureRow()).value_or(sak::ai::ModelCredential()).value,
                QByteArray("Bearer at-azure-2"));
        }
    }
}

QTEST_GUILESS_MAIN(AiDeviceCodeSignInTests)
#include "test_ai_device_code_sign_in.moc"
