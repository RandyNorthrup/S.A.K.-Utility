// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chatgpt_sign_in.cpp
/// @brief Sign in with ChatGPT (D3, R-SIWC-1..8, plan 4.4 and 4.7) against a loopback fake issuer
///        (discovery, token, JWKS, revocation) with a fresh RSA key: the first sign-in registers
///        S.A.K. by its own name and saves the issued client, a later one reuses it, the code is
///        exchanged with the verifier and the literal 127.0.0.1 redirect, the ID token is verified,
///        a token without the plan scope, an ID token that does not verify and another account
///        are refused with nothing stored (the other account's grant revoked), the token lives
///        only in the vault (no ID token, no e-mail), one plan credential per folder, the refresh
///        is single-flight and writes the rotated refresh token before the new access token is
///        used, an invalid_grant answer clears the token, sign-out revokes and deletes it (the
///        registration stays), the disclosure comes first, unattended use needs the stored
///        consent, only the assistant's turns may read the plan credential, and the static checks
///        of R-SIWC-1, -3 and -6.

#include "sak/ai/ai_chatgpt_sign_in.h"
#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_id_token.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"

#include "../support/fake_jwks.h"
#include "../support/loopback_model_vendor.h"
#include "../support/oauth_browser.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QUrlQuery>

#include <memory>
#include <optional>
#include <string>
#include <vector>

using sak::ai::ChatGptPlanAccount;
using sak::ai::ModelCredentialCaller;
using sak::ai::ModelCredentialKind;
using sak::test::FakeRsaSigner;
using sak::test::jsonReply;
using sak::test::LoopbackHttpReply;
using sak::test::ScriptedLoopbackHttpServer;

namespace {

constexpr int kWaitMs = 15'000;
const QString kPlan = QStringLiteral("openai-plan");
const QString kIssued = QStringLiteral("oaiapp_issued_client");
const QString kSubject = QStringLiteral("user-123");
const QString kFullScope =
    QStringLiteral("openid profile email offline_access resource.invoke chatgpt.tokens.use.direct");

const sak::ai::ModelVendorPreset& planRow() {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(kPlan) : nullptr;
    return found != nullptr ? *found : kNone;
}

/// What the fake issuer needs from the running sign-in (set by the test, read by the server
/// thread when it answers).
struct IssuerState {
    QMutex mutex;
    QString nonce;
    QString client{kIssued};
    QString subject{kSubject};
    QString scope{kFullScope};
    bool sign_with_other_key{false};
};

QString issuerOrigin(quint16 port) {
    return QStringLiteral("http://127.0.0.1:%1").arg(port);
}

LoopbackHttpReply discoveryReply(quint16 port) {
    const QString origin = issuerOrigin(port);
    const QJsonObject document{{QStringLiteral("issuer"), origin},
                               {QStringLiteral("authorization_endpoint"),
                                origin + QStringLiteral("/api/accounts/authorize")},
                               {QStringLiteral("token_endpoint"),
                                origin + QStringLiteral("/api/accounts/oauth/token")},
                               {QStringLiteral("revocation_endpoint"),
                                origin + QStringLiteral("/api/accounts/oauth/revoke")},
                               {QStringLiteral("jwks_uri"), origin + QStringLiteral("/jwks")}};
    return jsonReply(200, QJsonDocument(document).toJson(QJsonDocument::Compact).toStdString());
}

/// What the token answer carries; the ID token is made when it is asked for (it carries the
/// sign-in's nonce).
struct TokenScript {
    quint16 port{0};
    std::shared_ptr<IssuerState> state;
    const FakeRsaSigner* signer{nullptr};
    const FakeRsaSigner* other{nullptr};
    QString access;
    QString refresh;
};

LoopbackHttpReply tokenReply(const TokenScript& script) {
    LoopbackHttpReply reply;
    reply.deferred = [script] {
        const QMutexLocker locker(&script.state->mutex);
        const QJsonObject claims{{QStringLiteral("iss"), issuerOrigin(script.port)},
                                 {QStringLiteral("sub"), script.state->subject},
                                 {QStringLiteral("aud"), script.state->client},
                                 {QStringLiteral("exp"), 4'000'000'000.0},
                                 {QStringLiteral("nonce"), script.state->nonce},
                                 {QStringLiteral("email"), QStringLiteral("person@example.test")}};
        const QJsonObject header{{QStringLiteral("alg"), QStringLiteral("RS256")},
                                 {QStringLiteral("kid"), QStringLiteral("k1")}};
        const FakeRsaSigner* key = script.state->sign_with_other_key ? script.other : script.signer;
        const QJsonObject answer{{QStringLiteral("access_token"), script.access},
                                 {QStringLiteral("refresh_token"), script.refresh},
                                 {QStringLiteral("token_type"), QStringLiteral("Bearer")},
                                 {QStringLiteral("expires_in"), 3600},
                                 {QStringLiteral("scope"), script.state->scope},
                                 {QStringLiteral("id_token"),
                                  QString::fromLatin1(key->token(header, claims))}};
        return jsonReply(200, QJsonDocument(answer).toJson(QJsonDocument::Compact).toStdString());
    };
    return reply;
}

LoopbackHttpReply jwksReply(const FakeRsaSigner& signer) {
    return jsonReply(200, signer.jwks(QStringLiteral("k1")).toStdString());
}

QUrlQuery formOf(const std::string& request) {
    const auto at = request.find("\r\n\r\n");
    return QUrlQuery(QString::fromStdString(request.substr(at + 4)));
}

std::optional<std::string> requestTo(const std::vector<std::string>& requests, const char* start) {
    for (const std::string& request : requests) {
        if (request.starts_with(start)) {
            return request;
        }
    }
    return std::nullopt;
}

/// A vault in a temporary app folder, the account, a fake issuer and a recording browser.
struct Rig {
    explicit Rig(const std::function<std::vector<LoopbackHttpReply>(quint16, Rig&)>& script)
        : issuer([this, script](quint16 port) { return script(port, *this); }) {
        store = std::make_unique<sak::ai::ModelCredentialStore>(
            source, QDir(dir.path()).filePath(QStringLiteral("credentials")));
        opened = store->openVault().has_value();
        browser.is_elevated = [] {
            return false;
        };
        browser.open_direct = [this](const QUrl& url) -> std::expected<void, QString> {
            pages.append(url);
            return {};
        };
        browser.open_through_desktop_shell = browser.open_direct;
        endpoints.issuer = issuer.origin();
        account =
            std::make_unique<ChatGptPlanAccount>(store.get(), source.get(), browser, endpoints);
        QObject::connect(account.get(),
                         &ChatGptPlanAccount::finished,
                         account.get(),
                         [this](bool ok, const QString& message) {
                             outcome = std::pair{ok, message};
                         });
    }

    /// Starts a sign-in and plays the browser: the page's nonce goes to the issuer, the callback
    /// carries the code, the state and @p client (empty: none).
    void signIn(const QString& client) {
        QVERIFY(account->startSignIn(true).has_value());
        QTRY_VERIFY_WITH_TIMEOUT(!pages.isEmpty(), kWaitMs);
        const QUrl page = pages.last();
        {
            const QMutexLocker locker(&state->mutex);
            state->nonce = sak::test::queryValue(page, QStringLiteral("nonce"));
        }
        QUrl callback =
            sak::test::vendorRedirect(sak::test::queryValue(page, QStringLiteral("redirect_uri")),
                                      QStringLiteral("the-code"),
                                      sak::test::queryValue(page, QStringLiteral("state")));
        if (!client.isEmpty()) {
            QUrlQuery query(callback);
            query.addQueryItem(QStringLiteral("client_id"), client);
            callback.setQuery(query);
        }
        (void)sak::test::visitLoopbackCallback(callback);
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), kWaitMs);
    }

    [[nodiscard]] std::optional<QJsonObject> record(ModelCredentialKind kind) const {
        const auto found = store->loadRecord(kPlan, kind);
        return found ? *found : std::nullopt;
    }

    QTemporaryDir dir;
    std::shared_ptr<sak::ai::ModelCredentialSource> source =
        std::make_shared<sak::ai::ModelCredentialSource>();
    std::unique_ptr<sak::ai::ModelCredentialStore> store;
    std::shared_ptr<IssuerState> state = std::make_shared<IssuerState>();
    FakeRsaSigner signer;
    FakeRsaSigner other;
    ScriptedLoopbackHttpServer issuer;
    sak::ai::ChatGptSignInEndpoints endpoints;
    sak::ai::BrowserLaunchSeams browser;
    QList<QUrl> pages;
    std::unique_ptr<ChatGptPlanAccount> account;
    std::optional<std::pair<bool, QString>> outcome;
    bool opened{false};
};

/// The usual first sign-in: discovery, token, JWKS.
std::vector<LoopbackHttpReply> signInScript(quint16 port, Rig& rig) {
    return {discoveryReply(port),
            tokenReply({.port = port,
                        .state = rig.state,
                        .signer = &rig.signer,
                        .other = &rig.other,
                        .access = QStringLiteral("at-1-access-token"),
                        .refresh = QStringLiteral("rt-1-refresh-token")}),
            jwksReply(rig.signer)};
}

/// A signed-in vault: the token record (expiring in @p expires_in_ms) and the registration.
void seedSignedIn(Rig& rig, qint64 expires_in_ms) {
    const QJsonObject record{
        {QStringLiteral("access_token"), QStringLiteral("at-old-access-token")},
        {QStringLiteral("refresh_token"), QStringLiteral("rt-old-refresh-token")},
        {QStringLiteral("expires_at"),
         static_cast<double>(QDateTime::currentMSecsSinceEpoch() + expires_in_ms)},
        {QStringLiteral("scope"), kFullScope},
        {QStringLiteral("client_id"), kIssued},
        {QStringLiteral("origin"), QStringLiteral("https://api.openai.com")},
        {QStringLiteral("unattended_consent"), false}};
    QVERIFY(rig.store->saveRecord(kPlan, ModelCredentialKind::OAuth, record).has_value());
    QVERIFY(rig.store
                ->saveRecord(kPlan,
                             ModelCredentialKind::Registration,
                             QJsonObject{{QStringLiteral("client_id"), kIssued}})
                .has_value());
    QVERIFY(rig.account->loadSavedSignIn().has_value());
}

QString repoFile(const QString& relative) {
    return QDir(QStringLiteral(SAK_REPO_ROOT)).filePath(relative);
}

}  // namespace

class AiChatGptSignInTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theFirstSignInRegistersSakAndKeepsOnlyTheVaultRecord();
    void aLaterSignInReusesTheIssuedClient();
    void aTokenWithoutThePlanScopeIsRefused();
    void anIdTokenThatDoesNotVerifyIsRefused();
    void anotherAccountIsRefusedAndItsGrantRevoked();
    void theRefreshIsSingleFlightAndStoresTheRotatedTokenFirst();
    void anUnusableGrantClearsTheTokenAndAsksForASignIn();
    void signOutRevokesAndDeletesTheTokenKeepingTheRegistration();
    void theDisclosureComesFirst();
    void unattendedUseNeedsTheStoredConsent();
    void onlyTheAssistantsTurnsReadThePlanCredential();
    void callbackClientRules();
    void noMcpServerOrBrowserBridgeSourceReachesTheModelCredentials();
    void theButtonIsPlainTextAndNoOpenAiImageShips();
    void theSignInSourcesAskForNoPasswordAndReadNoCookie();

private:
    static void verifyStoredRecords(const Rig& rig, const QString& host);
    static void verifyOnlyTheVaultWasWritten(const Rig& rig);
};

void AiChatGptSignInTests::theFirstSignInRegistersSakAndKeepsOnlyTheVaultRecord() {
    Rig rig(signInScript);
    QVERIFY(rig.opened && rig.signer.valid());
    rig.signIn(kIssued);
    QVERIFY2(rig.outcome->first, qPrintable(rig.outcome->second));
    QCOMPARE(rig.outcome->second, QStringLiteral("Signed in to ChatGPT (plan usage)"));

    // The authorize address (R-SIWC-1: S.A.K.'s own name; the documented scopes and resource).
    const QUrl page = rig.pages.first();
    QCOMPARE(page.path(), QStringLiteral("/api/accounts/authorize"));
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("client_id")),
             QStringLiteral("dynamic_agent_client"));
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("agent_name_hint")),
             QStringLiteral("S.A.K. Utility"));
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("scope")), kFullScope);
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("resource")),
             QStringLiteral("https://api.openai.com/v1"));
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("response_type")), QStringLiteral("code"));
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("code_challenge_method")),
             QStringLiteral("S256"));
    const QString redirect = sak::test::queryValue(page, QStringLiteral("redirect_uri"));
    QVERIFY(QRegularExpression(QStringLiteral("^http://127\\.0\\.0\\.1:\\d+/auth/callback$"))
                .match(redirect)
                .hasMatch());
    const QString host = sak::test::queryValue(page, QStringLiteral("ext_agent_host_id"));
    QVERIFY(QRegularExpression(QStringLiteral("^urn:uuid:[0-9a-f-]{36}$")).match(host).hasMatch());

    // The code exchanged once, with the verifier of the page's challenge and the same redirect.
    const auto token = requestTo(rig.issuer.requests(), "POST /api/accounts/oauth/token");
    QVERIFY(token.has_value());
    const QUrlQuery form = formOf(*token);
    QCOMPARE(form.queryItemValue(QStringLiteral("grant_type")),
             QStringLiteral("authorization_code"));
    QCOMPARE(form.queryItemValue(QStringLiteral("client_id")), kIssued);
    QCOMPARE(form.queryItemValue(QStringLiteral("code")), QStringLiteral("the-code"));
    QCOMPARE(form.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded), redirect);
    QCOMPARE(sak::ai::pkceChallenge(form.queryItemValue(QStringLiteral("code_verifier"))),
             sak::test::queryValue(page, QStringLiteral("code_challenge")));

    verifyStoredRecords(rig, host);
    verifyOnlyTheVaultWasWritten(rig);

    // The assistant's turn gets the token, bound to OpenAI's API origin.
    const auto credential = rig.source->credentialFor(planRow(),
                                                      ModelCredentialCaller::AssistantTurn);
    QVERIFY2(credential.has_value(), credential.has_value() ? "" : qPrintable(credential.error()));
    QCOMPARE(credential->value, QByteArray("Bearer at-1-access-token"));
    QCOMPARE(credential->origin, QStringLiteral("https://api.openai.com"));
    QVERIFY(rig.account->isSignedIn());
}

void AiChatGptSignInTests::verifyStoredRecords(const Rig& rig, const QString& host) {
    // The registration, the host id and the token record; nothing of the ID token or e-mail.
    const auto registration = rig.record(ModelCredentialKind::Registration);
    QVERIFY(registration.has_value());
    QCOMPARE(registration->value(QStringLiteral("client_id")).toString(), kIssued);
    const QString account_hash = sak::ai::idTokenAccountHash(rig.issuer.origin(), kSubject);
    QCOMPARE(registration->value(QStringLiteral("account_hash")).toString(), account_hash);
    QCOMPARE(rig.record(ModelCredentialKind::HostId)
                 .value_or(QJsonObject())
                 .value(QStringLiteral("host_id"))
                 .toString(),
             host);
    const auto oauth = rig.record(ModelCredentialKind::OAuth);
    QVERIFY(oauth.has_value());
    QCOMPARE(oauth->value(QStringLiteral("access_token")).toString(),
             QStringLiteral("at-1-access-token"));
    QCOMPARE(oauth->value(QStringLiteral("refresh_token")).toString(),
             QStringLiteral("rt-1-refresh-token"));
    QCOMPARE(oauth->value(QStringLiteral("origin")).toString(),
             QStringLiteral("https://api.openai.com"));
    QCOMPARE(oauth->value(QStringLiteral("account_hash")).toString(), account_hash);
    const QByteArray vault = [&] {
        QFile file(rig.store->vault().path());
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }();
    QVERIFY(!vault.isEmpty());
    QVERIFY(!vault.contains("person@example.test"));
    QVERIFY(!vault.contains("id_token"));
    QVERIFY(!vault.contains(kSubject.toUtf8()));
}

void AiChatGptSignInTests::verifyOnlyTheVaultWasWritten(const Rig& rig) {
    // R-SIWC-2: the vault is the one file the sign-in wrote, inside the app folder.
    QStringList written;
    QDirIterator files(rig.dir.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        written.append(QDir(rig.dir.path()).relativeFilePath(files.next()));
    }
    QCOMPARE(written, QStringList{QStringLiteral("credentials/model_vault.sakvault")});
}

void AiChatGptSignInTests::aLaterSignInReusesTheIssuedClient() {
    Rig rig(signInScript);
    QVERIFY(rig.store
                ->saveRecord(kPlan,
                             ModelCredentialKind::Registration,
                             QJsonObject{{QStringLiteral("client_id"), kIssued}})
                .has_value());
    rig.signIn(QString());  // a reauthorization's callback may leave the client out
    QVERIFY2(rig.outcome->first, qPrintable(rig.outcome->second));
    const QUrl page = rig.pages.first();
    QCOMPARE(sak::test::queryValue(page, QStringLiteral("client_id")), kIssued);
    QVERIFY(!QUrlQuery(page).hasQueryItem(QStringLiteral("agent_name_hint")));
    const auto token = requestTo(rig.issuer.requests(), "POST /api/accounts/oauth/token");
    QVERIFY(token.has_value());
    QCOMPARE(formOf(*token).queryItemValue(QStringLiteral("client_id")), kIssued);
    // A second sign-in replaced nothing but the one token record (R-SIWC-5).
    const auto index = rig.store->vault().index();
    QVERIFY(index.has_value());
    int oauth_records = 0;
    for (const auto& [vendor, kind] : *index) {
        oauth_records += kind == ModelCredentialKind::OAuth ? 1 : 0;
    }
    QCOMPARE(oauth_records, 1);
}

void AiChatGptSignInTests::aTokenWithoutThePlanScopeIsRefused() {
    Rig rig(signInScript);
    rig.state->scope = QStringLiteral("openid profile email offline_access resource.invoke");
    rig.signIn(kIssued);
    QVERIFY(!rig.outcome->first);
    QCOMPARE(rig.outcome->second,
             QStringLiteral(
                 "ChatGPT did not grant plan usage (chatgpt.tokens.use.direct) to S.A.K."));
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
    QVERIFY(!rig.source->hasSignInToken(kPlan));
}

void AiChatGptSignInTests::anIdTokenThatDoesNotVerifyIsRefused() {
    Rig rig(signInScript);
    rig.state->sign_with_other_key = true;
    rig.signIn(kIssued);
    QVERIFY(!rig.outcome->first);
    QCOMPARE(rig.outcome->second, QString::fromLatin1(sak::ai::kIdTokenRefused));
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
}

void AiChatGptSignInTests::anotherAccountIsRefusedAndItsGrantRevoked() {
    Rig rig([](quint16 port, Rig& r) {
        auto script = signInScript(port, r);
        script.push_back(jsonReply(200, "{}"));  // the revocation
        return script;
    });
    QVERIFY(
        rig.store
            ->saveRecord(kPlan,
                         ModelCredentialKind::Registration,
                         QJsonObject{{QStringLiteral("client_id"), kIssued},
                                     {QStringLiteral("account_hash"),
                                      sak::ai::idTokenAccountHash(rig.issuer.origin(),
                                                                  QStringLiteral("someone-else"))}})
            .has_value());
    rig.signIn(QString());
    QVERIFY(!rig.outcome->first);
    QVERIFY(rig.outcome->second.contains(QStringLiteral("not the one S.A.K. is registered for")));
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
    const auto revoke = requestTo(rig.issuer.requests(), "POST /api/accounts/oauth/revoke");
    QVERIFY(revoke.has_value());
    QCOMPARE(formOf(*revoke).queryItemValue(QStringLiteral("token")),
             QStringLiteral("rt-1-refresh-token"));
}

void AiChatGptSignInTests::theRefreshIsSingleFlightAndStoresTheRotatedTokenFirst() {
    Rig rig([](quint16 port, Rig&) {
        return std::vector<LoopbackHttpReply>{
            discoveryReply(port),
            jsonReply(200,
                      R"({"access_token":"at-2-access-token","refresh_token":"rt-2-refresh-token",)"
                      R"("token_type":"Bearer","expires_in":3600})")};
    });
    seedSignedIn(rig, 30'000);  // inside the 60 s window
    QCOMPARE(rig.source->credentialFor(planRow(), ModelCredentialCaller::AssistantTurn).error(),
             QString::fromLatin1(sak::ai::kModelTokenNeedsRefresh));
    QObject context;
    QStringList answers;
    for (int caller = 0; caller < 2; ++caller) {
        rig.account->refreshToken(kPlan, &context, [&answers](const QString& error) {
            answers.append(error);
        });
    }
    QTRY_COMPARE_WITH_TIMEOUT(answers.size(), 2, kWaitMs);
    QCOMPARE(answers, (QStringList{QString(), QString()}));
    // One refresh: one discovery and one token request.
    const auto requests = rig.issuer.requests();
    QCOMPARE(requests.size(), size_t{2});
    const QUrlQuery form = formOf(requests.at(1));
    QCOMPARE(form.queryItemValue(QStringLiteral("grant_type")), QStringLiteral("refresh_token"));
    QCOMPARE(form.queryItemValue(QStringLiteral("refresh_token")),
             QStringLiteral("rt-old-refresh-token"));
    QCOMPARE(form.queryItemValue(QStringLiteral("client_id")), kIssued);
    // The rotated refresh token is in the vault on disk, and the new access token is what goes out.
    sak::ai::ModelCredentialVault fresh(rig.store->vault().path());
    QVERIFY(fresh.open().has_value());
    const auto on_disk = fresh.record(kPlan, ModelCredentialKind::OAuth);
    QVERIFY(on_disk.has_value() && on_disk->has_value());
    QCOMPARE((*on_disk)->value(QStringLiteral("refresh_token")).toString(),
             QStringLiteral("rt-2-refresh-token"));
    const auto credential = rig.source->credentialFor(planRow(),
                                                      ModelCredentialCaller::AssistantTurn);
    QVERIFY(credential.has_value());
    QCOMPARE(credential->value, QByteArray("Bearer at-2-access-token"));
}

void AiChatGptSignInTests::anUnusableGrantClearsTheTokenAndAsksForASignIn() {
    Rig rig([](quint16 port, Rig&) {
        return std::vector<LoopbackHttpReply>{discoveryReply(port),
                                              jsonReply(400, R"({"error":"invalid_grant"})")};
    });
    seedSignedIn(rig, 10'000);
    QObject context;
    std::optional<QString> answer;
    rig.account->refreshToken(kPlan, &context, [&answer](const QString& error) { answer = error; });
    QTRY_VERIFY_WITH_TIMEOUT(answer.has_value(), kWaitMs);
    QCOMPARE(*answer,
             QStringLiteral(
                 "Your ChatGPT sign-in has expired or was revoked; sign in with ChatGPT again"));
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
    QVERIFY(rig.record(ModelCredentialKind::Registration).has_value());
    QVERIFY(!rig.source->hasSignInToken(kPlan));
}

void AiChatGptSignInTests::signOutRevokesAndDeletesTheTokenKeepingTheRegistration() {
    Rig rig([](quint16 port, Rig&) {
        return std::vector<LoopbackHttpReply>{discoveryReply(port), jsonReply(200, "{}")};
    });
    seedSignedIn(rig, 3'600'000);
    QVERIFY(rig.account->startSignOut().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY(rig.outcome->first);
    QCOMPARE(rig.outcome->second, QStringLiteral("Signed out of ChatGPT; the sign-in is revoked"));
    const auto revoke = requestTo(rig.issuer.requests(), "POST /api/accounts/oauth/revoke");
    QVERIFY(revoke.has_value());
    const QUrlQuery form = formOf(*revoke);
    QCOMPARE(form.queryItemValue(QStringLiteral("token")), QStringLiteral("rt-old-refresh-token"));
    QCOMPARE(form.queryItemValue(QStringLiteral("token_type_hint")),
             QStringLiteral("refresh_token"));
    QCOMPARE(form.queryItemValue(QStringLiteral("client_id")), kIssued);
    QVERIFY(!rig.record(ModelCredentialKind::OAuth).has_value());
    QVERIFY(rig.record(ModelCredentialKind::Registration).has_value());
    QVERIFY(!rig.source->hasSignInToken(kPlan));
    QVERIFY(!rig.account->isSignedIn());
}

void AiChatGptSignInTests::theDisclosureComesFirst() {
    Rig rig(signInScript);
    const auto refused = rig.account->startSignIn(false);
    QVERIFY(!refused.has_value());
    QTest::qWait(100);
    QVERIFY(rig.issuer.requests().empty());
    QVERIFY(rig.pages.isEmpty());
    QVERIFY(!rig.account->isBusy());
    const QString disclosure = QString::fromLatin1(sak::ai::kChatGptSignInDisclosure);
    for (const char* says : {"prompts",
                             "attach",
                             "tools",
                             "key vault",
                             "account",
                             "client id",
                             "Sign out revokes",
                             "not made or endorsed by OpenAI"}) {
        QVERIFY2(disclosure.contains(QString::fromLatin1(says)), says);
    }
}

void AiChatGptSignInTests::unattendedUseNeedsTheStoredConsent() {
    Rig rig(signInScript);
    seedSignedIn(rig, 3'600'000);
    const auto unattended = [&] {
        return rig.source->credentialFor(planRow(), ModelCredentialCaller::UnattendedTurn);
    };
    QVERIFY(!unattended().has_value());
    QCOMPARE(
        unattended().error(),
        QStringLiteral(
            "Unattended runs may not use your ChatGPT plan until you allow it in AI Accounts"));
    QVERIFY(rig.account->setUnattendedConsent(true).has_value());
    QVERIFY(unattended().has_value());
    QVERIFY(rig.record(ModelCredentialKind::OAuth)
                .value_or(QJsonObject())
                .value(QStringLiteral("unattended_consent"))
                .toBool());
    // Kept with the credential: a new run (a reload from the vault) still has it.
    rig.source->clearSignInToken(kPlan);
    QVERIFY(rig.account->loadSavedSignIn().has_value());
    QVERIFY(unattended().has_value());
    // Revoked: refused again.
    QVERIFY(rig.account->setUnattendedConsent(false).has_value());
    QVERIFY(!unattended().has_value());
}

void AiChatGptSignInTests::onlyTheAssistantsTurnsReadThePlanCredential() {
    Rig rig(signInScript);
    seedSignedIn(rig, 3'600'000);
    const auto other = rig.source->credentialFor(planRow());  // the default caller kind
    QVERIFY(!other.has_value());
    QCOMPARE(other.error(),
             QStringLiteral("The ChatGPT plan is used only for the assistant's own turns; "
                            "nothing else may use it"));
    QVERIFY(rig.source->credentialFor(planRow(), ModelCredentialCaller::AssistantTurn).has_value());
    // The token is in the redactor while it is held.
    QVERIFY(!sak::ai::CredentialStore::redactSecrets(QStringLiteral("x at-old-access-token y"))
                 .contains(QStringLiteral("at-old-access-token")));
}

void AiChatGptSignInTests::callbackClientRules() {
    sak::ai::OAuthCallback callback;
    callback.params.insert(QStringLiteral("client_id"), QStringLiteral("dynamic_agent_client"));
    QVERIFY(!sak::ai::chatGptCallbackClient(callback, QString()).has_value());
    callback.params.insert(QStringLiteral("client_id"), QStringLiteral("oaiapp_other"));
    QVERIFY(!sak::ai::chatGptCallbackClient(callback, kIssued).has_value());
    QCOMPARE(*sak::ai::chatGptCallbackClient(callback, QString()), QStringLiteral("oaiapp_other"));
    callback.params.remove(QStringLiteral("client_id"));
    QVERIFY(!sak::ai::chatGptCallbackClient(callback, QString()).has_value());
    QCOMPARE(*sak::ai::chatGptCallbackClient(callback, kIssued), kIssued);
    QVERIFY(sak::ai::chatGptScopeGrantsPlan(kFullScope));
    QVERIFY(!sak::ai::chatGptScopeGrantsPlan(QStringLiteral("chatgpt.tokens.use")));
    QVERIFY(sak::ai::chatGptGrantIsUnusable(R"({"error":"refresh_token_reused"})"));
    QVERIFY(!sak::ai::chatGptGrantIsUnusable(R"({"error":"temporarily_unavailable"})"));
    QVERIFY(
        !sak::ai::parseChatGptDiscovery(
             R"({"issuer":"https://auth.openai.com","authorization_endpoint":"https://evil.test/a",)"
             R"("token_endpoint":"https://auth.openai.com/t","revocation_endpoint":"https://auth.openai.com/r",)"
             R"("jwks_uri":"https://auth.openai.com/j"})",
             QStringLiteral("https://auth.openai.com"))
             .has_value());
}

void AiChatGptSignInTests::noMcpServerOrBrowserBridgeSourceReachesTheModelCredentials() {
    // R-SIWC-3: S.A.K.'s MCP server and the browser bridge (src/win32mcp, include/sak/win32mcp)
    // have no route to the model client, the credentials or the sign-in.
    static const QRegularExpression kForbidden(QStringLiteral(
        "#\\s*include\\s*[\"<][^\">]*(ai_model_client|ai_model_credential_source|"
        "ai_model_credential_store|ai_chatgpt_sign_in|ai_multi_vendor_model_client)\\.h"));
    int scanned = 0;
    for (const QString& root : {repoFile(QStringLiteral("src/win32mcp")),
                                repoFile(QStringLiteral("include/sak/win32mcp"))}) {
        QDirIterator files(root,
                           {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                           QDir::Files,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            ++scanned;
            const QString text = QString::fromUtf8(file.readAll());
            QVERIFY2(!kForbidden.match(text).hasMatch(), qPrintable(file.fileName()));
        }
    }
    QVERIFY(scanned >= 20);  // the scan saw the sources (browser_bridge.cpp among them)
    // And the MCP server's library does not link the AI core.
    QFile cmake(repoFile(QStringLiteral("CMakeLists.txt")));
    QVERIFY(cmake.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(cmake.readAll());
    const auto at = text.indexOf(QStringLiteral("target_link_libraries(sak_win32mcp"));
    QVERIFY(at >= 0);
    const QString block = text.mid(at, text.indexOf(QLatin1Char(')'), at) - at);
    QVERIFY2(!block.contains(QStringLiteral("sak_ai_core")), qPrintable(block));
}

void AiChatGptSignInTests::theButtonIsPlainTextAndNoOpenAiImageShips() {
    QCOMPARE(QString::fromLatin1(sak::ai::kChatGptSignInButton),
             QStringLiteral("Sign in with ChatGPT"));
    static const QRegularExpression kOpenAiImage(
        QStringLiteral("(openai|chatgpt).*\\.(png|svg|ico|jpg|jpeg|gif|bmp|webp)$"),
        QRegularExpression::CaseInsensitiveOption);
    int scanned = 0;
    for (const QString& root :
         {repoFile(QStringLiteral("resources")), repoFile(QStringLiteral("browser"))}) {
        QDirIterator files(root, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString path = files.next();
            ++scanned;
            QVERIFY2(!kOpenAiImage.match(path).hasMatch(), qPrintable(path));
        }
    }
    QVERIFY(scanned > 0);
}

void AiChatGptSignInTests::theSignInSourcesAskForNoPasswordAndReadNoCookie() {
    // R-SIWC-1: no field takes a ChatGPT password and nothing reads a cookie.
    for (const char* source : {"src/ai/ai_chatgpt_sign_in.cpp",
                               "include/sak/ai/ai_chatgpt_sign_in.h",
                               "src/ai/ai_oauth_loopback.cpp",
                               "src/ai/ai_browser_launch.cpp"}) {
        QFile file(repoFile(QString::fromLatin1(source)));
        QVERIFY2(file.open(QIODevice::ReadOnly), source);
        const QString text = QString::fromUtf8(file.readAll());
        QVERIFY2(!text.contains(QStringLiteral("cookie"), Qt::CaseInsensitive), source);
        QVERIFY2(!text.contains(QStringLiteral("EchoMode"), Qt::CaseInsensitive), source);
        QVERIFY2(!text.contains(QStringLiteral("password"), Qt::CaseInsensitive), source);
    }
}

QTEST_GUILESS_MAIN(AiChatGptSignInTests)
#include "test_ai_chatgpt_sign_in.moc"
