// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_aws_sso_sign_in.cpp
/// @brief AWS Bedrock by IAM Identity Center's device code (ai_aws_sso_sign_in.h, D16, plan P5)
///        against a loopback fake of sso-oidc and the access portal.
///
/// Contract tests only: no AWS credential exists. The fake answers in the shapes of AWS's SSO
/// OIDC API (RegisterClient, StartDeviceAuthorization, CreateToken and its error codes) and AWS
/// SSO portal API (GetRoleCredentials, Logout), as documented on docs.aws.amazon.com. Covered: the
/// device-code dialect (JSON, camelCase, client secret and start URL); a whole sign-in (S.A.K.'s
/// own client name, the code shown, polled while pending, the token and the issued client kept in
/// the vault, the role credentials held in memory only and never in the vault's file); the
/// registration reused on the next sign-in; sign out calling Logout and keeping the registration;
/// a declined code; settings missing; the refresh fetching role credentials once for two
/// waiters; an expired token redeemed with the rotated refresh token in the vault before the new
/// access token is used; invalid_grant and a refused token with no refresh token clearing the
/// sign-in.

#include "sak/ai/ai_aws_sso_sign_in.h"
#include "sak/ai/ai_device_code_sign_in.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"

#include "../support/loopback_model_vendor.h"
#include "../support/temp_dir_check.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <atomic>
#include <cctype>
#include <memory>
#include <optional>
#include <string>

using sak::ai::AwsSsoAccount;
using sak::ai::ModelCredentialKind;
using sak::test::jsonReply;
using sak::test::LoopbackHttpReply;
using sak::test::ScriptedLoopbackHttpServer;

namespace {

constexpr int kWaitMs = 20'000;

/// Every Rig's folder, removed as a standard user after each test (AiAwsSsoSignInTests::cleanup).
sak::test::TempDirCheck& rigFolders() {
    static sak::test::TempDirCheck folders;
    return folders;
}

constexpr auto kAccount = "123456789012";
constexpr auto kRole = "BedrockUser";

const sak::ai::ModelVendorPreset& bedrockRow() {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(QStringLiteral("bedrock")) : nullptr;
    return found != nullptr ? *found : kNone;
}

std::string later(qint64 ms) {
    return std::to_string(QDateTime::currentMSecsSinceEpoch() + ms);
}

/// The request with every letter lowered: HTTP header names are case-insensitive and Qt sends
/// its own capitalization, so header lines are looked for in this form (values here are lower
/// case).
std::string lower(std::string text) {
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

LoopbackHttpReply registered() {
    const qint64 expires = QDateTime::currentSecsSinceEpoch() + 90LL * 24 * 3600;
    return jsonReply(200,
                     R"({"clientId":"client-aws-1","clientSecret":"client-secret-1",)"
                     R"("clientIdIssuedAt":1,"clientSecretExpiresAt":)" +
                         std::to_string(expires) + "}");
}

LoopbackHttpReply deviceCode() {
    return jsonReply(
        200,
        R"({"deviceCode":"dev-1","userCode":"WXYZ-ABCD",)"
        R"("verificationUri":"https://device.sso.us-east-1.amazonaws.com/",)"
        R"("verificationUriComplete":"https://device.sso.us-east-1.amazonaws.com/?user_code=WXYZ-ABCD",)"
        R"("expiresIn":600,"interval":1})");
}

LoopbackHttpReply token(const char* access, const char* refresh) {
    return jsonReply(200,
                     std::string(R"({"accessToken":")") + access + R"(","tokenType":"Bearer",)" +
                         R"("expiresIn":28800,"refreshToken":")" + refresh + R"("})");
}

LoopbackHttpReply roleReply(const char* key_id) {
    return jsonReply(200,
                     std::string(R"({"roleCredentials":{"accessKeyId":")") + key_id +
                         R"(","secretAccessKey":"role-secret-never-written",)"
                         R"("sessionToken":"role-session-never-written","expiration":)" +
                         later(3'600'000) + "}}");
}

std::string pathOf(const std::string& request) {
    const size_t start = request.find(' ') + 1;
    return request.substr(start, request.find(' ', start) - start);
}

QJsonObject jsonBodyOf(const std::string& request) {
    return QJsonDocument::fromJson(
               QByteArray::fromStdString(request.substr(request.find("\r\n\r\n") + 4)))
        .object();
}

/// A vault in a temporary app folder with Bedrock's region and Identity Center set, and the
/// account under test pointed at @p server for both AWS services.
struct Rig {
    explicit Rig(const ScriptedLoopbackHttpServer& server, bool with_sso = true) {
        rigFolders().record(dir);
        store = std::make_unique<sak::ai::ModelCredentialStore>(
            source, QDir(dir.path()).filePath(QStringLiteral("credentials")));
        opened = store->openVault().has_value();
        sak::ai::ModelEndpointSettings endpoints;
        opened = opened &&
                 endpoints.setAwsRegion(QStringLiteral("bedrock"), QStringLiteral("us-east-1"))
                     .has_value();
        if (with_sso) {
            opened = opened &&
                     endpoints
                         .setAwsSso(QStringLiteral("bedrock"),
                                    QStringLiteral("https://example-portal.awsapps.com/start"),
                                    QStringLiteral("us-east-1"),
                                    QString::fromLatin1(kAccount),
                                    QString::fromLatin1(kRole))
                         .has_value();
        }
        source->setEndpointSettings(endpoints);
        account = std::make_unique<AwsSsoAccount>(
            store.get(),
            source.get(),
            &bedrockRow(),
            sak::ai::AwsSsoEndpoints{.oidc_origin = server.origin(),
                                     .portal_origin = server.origin()});
        QObject::connect(account.get(),
                         &AwsSsoAccount::promptReady,
                         account.get(),
                         [this](const sak::ai::DeviceCodePrompt& shown) { prompt = shown; });
        QObject::connect(account.get(),
                         &AwsSsoAccount::finished,
                         account.get(),
                         [this](bool ok, const QString& message) {
                             outcome = std::pair{ok, message};
                         });
        QObject::connect(account.get(),
                         &AwsSsoAccount::signedOut,
                         account.get(),
                         [this](const QString& message) { signed_out = message; });
    }

    [[nodiscard]] std::optional<QJsonObject> record(ModelCredentialKind kind) const {
        const auto loaded = store->loadRecord(QStringLiteral("bedrock"), kind);
        return loaded ? *loaded : std::nullopt;
    }

    [[nodiscard]] QByteArray vaultBytes() const {
        QFile file(QDir(dir.path()).filePath(QStringLiteral("credentials/model_vault.sakvault")));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    /// A saved sign-in (and its registration), as an earlier run left it.
    [[nodiscard]] bool seed(qint64 access_expires_in_ms, const QString& refresh) {
        const QString origin = QStringLiteral("http://127.0.0.1");
        return store
                   ->saveRecord(
                       QStringLiteral("bedrock"),
                       ModelCredentialKind::Registration,
                       QJsonObject{{QStringLiteral("client_id"), QStringLiteral("client-aws-1")},
                                   {QStringLiteral("client_secret"),
                                    QStringLiteral("client-secret-1")},
                                   {QStringLiteral("expires_at"),
                                    static_cast<double>(QDateTime::currentMSecsSinceEpoch() +
                                                        90LL * 24 * 3600 * 1000)},
                                   {QStringLiteral("oidc_origin"), origin}})
                   .has_value() &&
               store
                   ->saveRecord(
                       QStringLiteral("bedrock"),
                       ModelCredentialKind::OAuth,
                       QJsonObject{{QStringLiteral("access_token"), QStringLiteral("old-access")},
                                   {QStringLiteral("refresh_token"), refresh},
                                   {QStringLiteral("expires_at"),
                                    static_cast<double>(QDateTime::currentMSecsSinceEpoch() +
                                                        access_expires_in_ms)},
                                   {QStringLiteral("origin"), origin}})
                   .has_value();
    }

    QTemporaryDir dir;
    std::shared_ptr<sak::ai::ModelCredentialSource> source =
        std::make_shared<sak::ai::ModelCredentialSource>();
    std::unique_ptr<sak::ai::ModelCredentialStore> store;
    std::unique_ptr<AwsSsoAccount> account;
    bool opened{false};
    std::optional<sak::ai::DeviceCodePrompt> prompt;
    std::optional<std::pair<bool, QString>> outcome;
    std::optional<QString> signed_out;
};

}  // namespace

class AiAwsSsoSignInTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();

    void theAwsDialectReadsCamelCase();
    void aSignInKeepsTheTokenInTheVaultAndTheRoleInMemory();
    void theRegistrationIsReusedAndSignOutCallsLogout();
    void aDeclinedCodeEndsTheSignIn();
    void missingSettingsAreRefusedBeforeAnyRequest();
    void aRefreshFetchesTheRoleOnceForTwoWaiters();
    void anExpiredTokenIsRedeemedAndTheRotatedTokenStoredFirst();
    void invalidGrantOrARefusedTokenClearsTheSignIn();
};

// A Rig's folder must be gone after its test, removed as a standard user would remove it. One run
// on 2026-11-27 left an empty credentials folder in %TEMP% for a reason the code does not show; a
// recurrence fails here and names the test.
void AiAwsSsoSignInTests::cleanup() {
    const QStringList left = rigFolders().check();
    QVERIFY2(left.isEmpty(), qPrintable(left.join(QStringLiteral("; "))));
}

void AiAwsSsoSignInTests::theAwsDialectReadsCamelCase() {
    const auto answer = sak::ai::parseDeviceCodeAnswer(
        R"({"deviceCode":"d","userCode":"U-1","verificationUri":"https://device.sso.us-east-1.amazonaws.com/","expiresIn":600,"interval":5})",
        sak::ai::DeviceCodeDialect::AwsSsoOidc);
    QVERIFY2(answer.has_value(), answer.has_value() ? "" : qPrintable(answer.error()));
    QCOMPARE(answer->first.user_code, QStringLiteral("U-1"));
    QCOMPARE(answer->second, QStringLiteral("d"));
    // The same answer is not RFC 8628's. (Held outside the macro: moc reads "//" inside a raw
    // string as a comment and would lose the macro's closing parenthesis.)
    const QByteArray camel_case =
        R"({"deviceCode":"d","userCode":"U-1","verificationUri":"https://x.example/","expiresIn":600})";
    QVERIFY(!sak::ai::parseDeviceCodeAnswer(camel_case).has_value());
    const auto parsed = sak::ai::parseDeviceCodeToken(
        R"({"accessToken":"a","tokenType":"Bearer","expiresIn":3600,"refreshToken":"r"})",
        sak::ai::DeviceCodeDialect::AwsSsoOidc);
    QVERIFY2(parsed.has_value(), parsed.has_value() ? "" : qPrintable(parsed.error()));
    QCOMPARE(parsed->refresh_token, QStringLiteral("r"));
    const auto role = sak::ai::parseAwsRoleCredentials(
        QByteArray::fromStdString(R"({"roleCredentials":{"accessKeyId":"A","secretAccessKey":"S",)"
                                  R"("sessionToken":"T","expiration":)" +
                                  later(60'000) + "}}"),
        QStringLiteral("https://bedrock-runtime.us-east-1.amazonaws.com"));
    QVERIFY2(role.has_value(), role.has_value() ? "" : qPrintable(role.error()));
    QVERIFY(!sak::ai::parseAwsRoleCredentials(R"({"roleCredentials":{"accessKeyId":"A"}})",
                                              QStringLiteral("https://x"))
                 .has_value());
}

void AiAwsSsoSignInTests::aSignInKeepsTheTokenInTheVaultAndTheRoleInMemory() {
    ScriptedLoopbackHttpServer server({registered(),
                                       deviceCode(),
                                       jsonReply(400, R"({"error":"authorization_pending"})"),
                                       token("access-1", "refresh-1"),
                                       roleReply("ASIAROLEKEY1")});
    Rig rig(server);
    QVERIFY(rig.opened);
    QVERIFY(rig.account->startSignIn().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(rig.prompt.has_value(), kWaitMs);
    QCOMPARE(rig.prompt->user_code, QStringLiteral("WXYZ-ABCD"));
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY2(rig.outcome->first, qPrintable(rig.outcome->second));

    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{5});
    QCOMPARE(pathOf(requests[0]), std::string("/client/register"));
    const QJsonObject registration = jsonBodyOf(requests[0]);
    QCOMPARE(registration.value(QStringLiteral("clientName")).toString(),
             QStringLiteral("S.A.K. Utility"));
    QCOMPARE(registration.value(QStringLiteral("clientType")).toString(), QStringLiteral("public"));
    QCOMPARE(pathOf(requests[1]), std::string("/device_authorization"));
    const QJsonObject authorization = jsonBodyOf(requests[1]);
    QCOMPARE(authorization.value(QStringLiteral("clientSecret")).toString(),
             QStringLiteral("client-secret-1"));
    QCOMPARE(authorization.value(QStringLiteral("startUrl")).toString(),
             QStringLiteral("https://example-portal.awsapps.com/start"));
    QCOMPARE(pathOf(requests[2]), std::string("/token"));
    QCOMPARE(jsonBodyOf(requests[2]).value(QStringLiteral("grantType")).toString(),
             QString::fromLatin1(sak::ai::kDeviceCodeGrantType));
    QCOMPARE(jsonBodyOf(requests[2]).value(QStringLiteral("deviceCode")).toString(),
             QStringLiteral("dev-1"));
    QCOMPARE(pathOf(requests[4]),
             std::string("/federation/credentials?account_id=123456789012&role_name=BedrockUser"));
    QVERIFY(lower(requests[4]).find("x-amz-sso_bearer_token: access-1\r\n") != std::string::npos);

    // The role credentials are in memory and sign Bedrock's requests ...
    QVERIFY(rig.source->hasAwsRoleCredentials(QStringLiteral("bedrock")));
    const auto credential = rig.source->credentialFor(bedrockRow());
    QVERIFY2(credential.has_value(), credential.has_value() ? "" : qPrintable(credential.error()));
    QCOMPARE(credential->aws_credentials->access_key_id, QStringLiteral("ASIAROLEKEY1"));
    // ... the token and the issued client are in the vault, and the role credentials are not.
    QCOMPARE(
        rig.record(ModelCredentialKind::OAuth)->value(QStringLiteral("refresh_token")).toString(),
        QStringLiteral("refresh-1"));
    QCOMPARE(rig.record(ModelCredentialKind::Registration)
                 ->value(QStringLiteral("client_id"))
                 .toString(),
             QStringLiteral("client-aws-1"));
    const QByteArray vault = rig.vaultBytes();
    QVERIFY(vault.contains("refresh-1"));
    QVERIFY(!vault.contains("role-secret-never-written"));
    QVERIFY(!vault.contains("role-session-never-written"));
    QVERIFY(!vault.contains("ASIAROLEKEY1"));
}

void AiAwsSsoSignInTests::theRegistrationIsReusedAndSignOutCallsLogout() {
    ScriptedLoopbackHttpServer server({registered(),
                                       deviceCode(),
                                       token("access-1", "refresh-1"),
                                       roleReply("ASIAROLEKEY1"),
                                       jsonReply(200, "{}"),
                                       deviceCode(),
                                       token("access-2", "refresh-2"),
                                       roleReply("ASIAROLEKEY2")});
    Rig rig(server);
    QVERIFY(rig.account->startSignIn().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY2(rig.outcome->first, qPrintable(rig.outcome->second));

    QVERIFY(rig.account->startSignOut().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(rig.signed_out.has_value(), kWaitMs);
    QVERIFY2(rig.signed_out->isEmpty(), qPrintable(*rig.signed_out));
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
    QVERIFY(rig.record(ModelCredentialKind::Registration).has_value());  // kept across sign-out
    QVERIFY(!rig.source->hasAwsRoleCredentials(QStringLiteral("bedrock")));

    rig.outcome.reset();
    QVERIFY(rig.account->startSignIn().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY2(rig.outcome->first, qPrintable(rig.outcome->second));
    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{8});
    QCOMPARE(pathOf(requests[4]), std::string("/logout"));
    QVERIFY(lower(requests[4]).find("x-amz-sso_bearer_token: access-1\r\n") != std::string::npos);
    QCOMPARE(pathOf(requests[5]), std::string("/device_authorization"));  // no second register
    QCOMPARE(jsonBodyOf(requests[5]).value(QStringLiteral("clientId")).toString(),
             QStringLiteral("client-aws-1"));
}

void AiAwsSsoSignInTests::aDeclinedCodeEndsTheSignIn() {
    ScriptedLoopbackHttpServer server(
        {registered(), deviceCode(), jsonReply(400, R"({"error":"access_denied"})")});
    Rig rig(server);
    QVERIFY(rig.account->startSignIn().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY(!rig.outcome->first);
    QVERIFY2(rig.outcome->second.contains(QStringLiteral("declined")),
             qPrintable(rig.outcome->second));
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
    QVERIFY(!rig.source->hasAwsRoleCredentials(QStringLiteral("bedrock")));
}

void AiAwsSsoSignInTests::missingSettingsAreRefusedBeforeAnyRequest() {
    ScriptedLoopbackHttpServer server({registered()});
    Rig rig(server, false);
    const auto started = rig.account->startSignIn();
    QVERIFY(!started.has_value());
    QVERIFY2(started.error().contains(QStringLiteral("start URL")), qPrintable(started.error()));
    QTest::qWait(200);
    QVERIFY(server.requests().empty());
}

void AiAwsSsoSignInTests::aRefreshFetchesTheRoleOnceForTwoWaiters() {
    ScriptedLoopbackHttpServer server({roleReply("ASIAROLEKEY3")});
    Rig rig(server);
    QVERIFY(rig.seed(3'600'000, QStringLiteral("refresh-0")));
    QObject context;
    std::optional<QString> first;
    std::optional<QString> second;
    rig.account->refreshToken(QStringLiteral("bedrock"), &context, [&first](const QString& error) {
        first = error;
    });
    rig.account->refreshToken(QStringLiteral("bedrock"), &context, [&second](const QString& error) {
        second = error;
    });
    QTRY_VERIFY_WITH_TIMEOUT(first.has_value() && second.has_value(), kWaitMs);
    QVERIFY2(first->isEmpty(), qPrintable(*first));
    QVERIFY2(second->isEmpty(), qPrintable(*second));
    QCOMPARE(server.requests().size(), size_t{1});
    QVERIFY(lower(server.requests()[0]).find("x-amz-sso_bearer_token: old-access\r\n") !=
            std::string::npos);
    QVERIFY(rig.source->hasAwsRoleCredentials(QStringLiteral("bedrock")));
    QVERIFY(!rig.outcome.has_value());  // a refresh is not a sign-in
}

void AiAwsSsoSignInTests::anExpiredTokenIsRedeemedAndTheRotatedTokenStoredFirst() {
    // The role request is answered only after checking that the vault's file already holds the
    // rotated refresh token: it was written before the new access token was used.
    auto rig_holder = std::make_shared<Rig*>(nullptr);
    std::atomic<bool> stored_first{false};
    LoopbackHttpReply role = roleReply("ASIAROLEKEY4");
    role.deferred = [rig_holder, &stored_first, role]() {
        LoopbackHttpReply sent = role;
        sent.deferred = {};
        stored_first = *rig_holder != nullptr &&
                       (*rig_holder)->vaultBytes().contains("refresh-rotated");
        return sent;
    };
    ScriptedLoopbackHttpServer server({token("access-new", "refresh-rotated"), role});
    Rig rig(server);
    *rig_holder = &rig;
    QVERIFY(rig.seed(-1000, QStringLiteral("refresh-old")));
    QObject context;
    std::optional<QString> done;
    rig.account->refreshToken(QStringLiteral("bedrock"), &context, [&done](const QString& error) {
        done = error;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done.has_value(), kWaitMs);
    QVERIFY2(done->isEmpty(), qPrintable(*done));
    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{2});
    const QJsonObject redeem = jsonBodyOf(requests[0]);
    QCOMPARE(redeem.value(QStringLiteral("grantType")).toString(), QStringLiteral("refresh_token"));
    QCOMPARE(redeem.value(QStringLiteral("refreshToken")).toString(),
             QStringLiteral("refresh-old"));
    QCOMPARE(redeem.value(QStringLiteral("clientSecret")).toString(),
             QStringLiteral("client-secret-1"));
    QVERIFY(lower(requests[1]).find("x-amz-sso_bearer_token: access-new\r\n") != std::string::npos);
    QVERIFY(stored_first.load());
    *rig_holder = nullptr;
}

void AiAwsSsoSignInTests::invalidGrantOrARefusedTokenClearsTheSignIn() {
    {
        ScriptedLoopbackHttpServer server({jsonReply(400, R"({"error":"invalid_grant"})")});
        Rig rig(server);
        QVERIFY(rig.seed(-1000, QStringLiteral("refresh-old")));
        QObject context;
        std::optional<QString> done;
        rig.account->refreshToken(QStringLiteral("bedrock"),
                                  &context,
                                  [&done](const QString& error) { done = error; });
        QTRY_VERIFY_WITH_TIMEOUT(done.has_value(), kWaitMs);
        QVERIFY2(done->contains(QStringLiteral("sign in to AWS Bedrock again")), qPrintable(*done));
        QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
        QVERIFY(rig.record(ModelCredentialKind::Registration).has_value());
    }
    {
        ScriptedLoopbackHttpServer server(
            {jsonReply(401, R"({"message":"Session token not found or invalid"})")});
        Rig rig(server);
        QVERIFY(rig.seed(3'600'000, QString()));
        QObject context;
        std::optional<QString> done;
        rig.account->refreshToken(QStringLiteral("bedrock"),
                                  &context,
                                  [&done](const QString& error) { done = error; });
        QTRY_VERIFY_WITH_TIMEOUT(done.has_value(), kWaitMs);
        QVERIFY2(done->contains(QStringLiteral("sign in to AWS Bedrock again")), qPrintable(*done));
        QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
        QCOMPARE(server.requests().size(), size_t{1});
    }
}

QTEST_GUILESS_MAIN(AiAwsSsoSignInTests)
#include "test_ai_aws_sso_sign_in.moc"
