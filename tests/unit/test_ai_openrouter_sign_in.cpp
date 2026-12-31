// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_openrouter_sign_in.cpp
/// @brief "Sign in with browser" for OpenRouter against a loopback fake of its key exchange: the
///        authorize address (loopback callback_url, S256 challenge, state, key label), the code
///        exchanged once with the verifier that matches the challenge and no credential, the
///        returned key saved in the app folder's vault bound to https://openrouter.ai, an answer
///        that is not an OpenRouter key refused with nothing saved, a refused exchange reported
///        without its body, the browser's failure shown with the address kept, and Cancel silent.

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_openrouter_sign_in.h"

#include "../support/loopback_model_vendor.h"
#include "../support/oauth_browser.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <optional>
#include <string>

using sak::ai::ModelCredentialPlace;
using sak::ai::OpenRouterSignIn;
using sak::test::jsonReply;
using sak::test::ScriptedLoopbackHttpServer;

namespace {

constexpr int kWaitMs = 10'000;

const QString kKey = QStringLiteral("sk-or-v1-") + QString(64, QLatin1Char('a'));

const sak::ai::ModelVendorPreset& openRouter() {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(QStringLiteral("openrouter")) : nullptr;
    return found != nullptr ? *found : kNone;
}

/// A vault in a temporary app folder, a fake key exchange, and a browser that only records.
struct Rig {
    explicit Rig(std::vector<sak::test::LoopbackHttpReply> replies) : issuer(std::move(replies)) {
        store = std::make_unique<sak::ai::ModelCredentialStore>(
            source, QDir(dir.path()).filePath(QStringLiteral("credentials")));
        opened = store->openVault().has_value();
        endpoints.key_exchange_url = issuer.url(QStringLiteral("/api/v1/auth/keys")).toString();
        browser.is_elevated = [] {
            return false;
        };
        browser.open_direct = [this](const QUrl& url) -> std::expected<void, QString> {
            pages.append(url);
            if (browser_fails) {
                return std::unexpected(QStringLiteral("no browser"));
            }
            return {};
        };
        browser.open_through_desktop_shell = browser.open_direct;
    }

    std::unique_ptr<OpenRouterSignIn> signIn() {
        auto flow =
            std::make_unique<OpenRouterSignIn>(store.get(), &openRouter(), browser, endpoints);
        QObject::connect(flow.get(),
                         &OpenRouterSignIn::finished,
                         flow.get(),
                         [this](bool signed_in, const QString& message) {
                             outcome = std::pair{signed_in, message};
                         });
        return flow;
    }
    QTemporaryDir dir;
    std::shared_ptr<sak::ai::ModelCredentialSource> source =
        std::make_shared<sak::ai::ModelCredentialSource>();
    std::unique_ptr<sak::ai::ModelCredentialStore> store;
    ScriptedLoopbackHttpServer issuer;
    sak::ai::OpenRouterSignInEndpoints endpoints;
    sak::ai::BrowserLaunchSeams browser;
    QList<QUrl> pages;
    bool browser_fails{false};
    bool opened{false};
    std::optional<std::pair<bool, QString>> outcome;
};

/// The browser coming back from OpenRouter's page with @p code.
void returnFromVendor(const QUrl& page, const QString& code = QStringLiteral("the-code")) {
    const QString redirect = sak::test::queryValue(page, QStringLiteral("callback_url"));
    const QString state = sak::test::queryValue(page, QStringLiteral("state"));
    (void)sak::test::visitLoopbackCallback(sak::test::vendorRedirect(redirect, code, state));
}

std::string keyAnswer(const QString& key) {
    return QJsonDocument(QJsonObject{{QStringLiteral("key"), key}})
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

QJsonObject requestBody(const std::string& request) {
    const auto at = request.find("\r\n\r\n");
    return QJsonDocument::fromJson(QByteArray::fromStdString(request.substr(at + 4))).object();
}

}  // namespace

class AiOpenRouterSignInTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theAuthorizeAddressCarriesTheLoopbackAndTheChallenge();
    void theKeyIsSavedInTheVaultBoundToOpenRouter();
    void anAnswerThatIsNotAnOpenRouterKeyIsRefused();
    void aRefusedExchangeIsReportedWithoutItsBody();
    void aBrowserThatDoesNotOpenKeepsTheAddress();
    void cancelEndsTheSignInSilently();
};

void AiOpenRouterSignInTests::theAuthorizeAddressCarriesTheLoopbackAndTheChallenge() {
    sak::ai::PkcePair pkce;
    pkce.challenge = QStringLiteral("the-challenge");
    pkce.state = QStringLiteral("the-state");
    const QUrl url = sak::ai::openRouterAuthorizeUrl(sak::ai::OpenRouterSignInEndpoints(),
                                                     QStringLiteral("http://127.0.0.1:5/callback"),
                                                     pkce);
    QCOMPARE(url.toString(QUrl::RemoveQuery), QStringLiteral("https://openrouter.ai/auth"));
    QCOMPARE(sak::test::queryValue(url, QStringLiteral("callback_url")),
             QStringLiteral("http://127.0.0.1:5/callback"));
    QCOMPARE(sak::test::queryValue(url, QStringLiteral("code_challenge")), pkce.challenge);
    QCOMPARE(sak::test::queryValue(url, QStringLiteral("code_challenge_method")),
             QStringLiteral("S256"));
    QCOMPARE(sak::test::queryValue(url, QStringLiteral("state")), pkce.state);
    QCOMPARE(sak::test::queryValue(url, QStringLiteral("key_label")),
             QStringLiteral("S.A.K. Utility"));
    QCOMPARE(sak::ai::OpenRouterSignInEndpoints().key_exchange_url,
             QStringLiteral("https://openrouter.ai/api/v1/auth/keys"));
}

void AiOpenRouterSignInTests::theKeyIsSavedInTheVaultBoundToOpenRouter() {
    Rig rig({jsonReply(200, keyAnswer(kKey))});
    QVERIFY(rig.issuer.listening() && rig.opened);
    auto flow = rig.signIn();
    QVERIFY(flow->start().has_value());
    QCOMPARE(rig.pages.size(), 1);
    QCOMPARE(flow->authorizeUrl(), rig.pages.first());
    QVERIFY(flow->browserError().isEmpty());
    const QString redirect = sak::test::queryValue(rig.pages.first(),
                                                   QStringLiteral("callback_url"));
    QVERIFY(redirect.startsWith(QStringLiteral("http://127.0.0.1:")));
    QVERIFY(redirect.endsWith(QStringLiteral("/callback")));
    returnFromVendor(rig.pages.first());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY2(rig.outcome->first, qPrintable(rig.outcome->second));
    QCOMPARE(rig.outcome->second,
             QStringLiteral("Signed in to OpenRouter; its key is saved in the vault"));

    // Exchanged once, with the code and the verifier whose S256 is the page's challenge.
    const auto requests = rig.issuer.requests();
    QCOMPARE(requests.size(), size_t{1});
    QVERIFY(requests.front().starts_with("POST /api/v1/auth/keys HTTP/1.1"));
    QVERIFY(QByteArray::fromStdString(requests.front()).toLower().indexOf("authorization:") < 0);
    const QJsonObject body = requestBody(requests.front());
    QCOMPARE(body.value(QStringLiteral("code")).toString(), QStringLiteral("the-code"));
    QCOMPARE(body.value(QStringLiteral("code_challenge_method")).toString(),
             QStringLiteral("S256"));
    QCOMPARE(sak::ai::pkceChallenge(body.value(QStringLiteral("code_verifier")).toString()),
             sak::test::queryValue(rig.pages.first(), QStringLiteral("code_challenge")));

    // An ordinary OpenRouter key in the vault, bound to OpenRouter's origin.
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openrouter")), ModelCredentialPlace::Vault);
    const auto record = rig.store->loadRecord(QStringLiteral("openrouter"),
                                              sak::ai::ModelCredentialKind::ApiKey);
    QVERIFY(record.has_value() && record->has_value());
    QCOMPARE((*record)->value(QStringLiteral("key")).toString(), kKey);
    QCOMPARE((*record)->value(QStringLiteral("origin")).toString(),
             QStringLiteral("https://openrouter.ai"));
    const auto credential = rig.source->credentialFor(openRouter());
    QVERIFY(credential.has_value());
    QCOMPARE(credential->value, QByteArray("Bearer ") + kKey.toLatin1());
    QVERIFY(!flow->isRunning());
}

void AiOpenRouterSignInTests::anAnswerThatIsNotAnOpenRouterKeyIsRefused() {
    Rig rig(
        {jsonReply(200, keyAnswer(QStringLiteral("sk-proj-") + QString(64, QLatin1Char('b'))))});
    auto flow = rig.signIn();
    QVERIFY(flow->start().has_value());
    returnFromVendor(rig.pages.first());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY(!rig.outcome->first);
    QCOMPARE(rig.outcome->second, QStringLiteral("OpenRouter's answer carried no OpenRouter key"));
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openrouter")), ModelCredentialPlace::None);
}

void AiOpenRouterSignInTests::aRefusedExchangeIsReportedWithoutItsBody() {
    Rig rig({jsonReply(403, R"({"error":{"message":"code the-code is not valid"}})")});
    auto flow = rig.signIn();
    QVERIFY(flow->start().has_value());
    returnFromVendor(rig.pages.first());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY(!rig.outcome->first);
    QCOMPARE(rig.outcome->second, QStringLiteral("OpenRouter refused the sign-in (HTTP 403)"));
    QCOMPARE(rig.issuer.requests().size(), size_t{1});  // never retried
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openrouter")), ModelCredentialPlace::None);
}

void AiOpenRouterSignInTests::aBrowserThatDoesNotOpenKeepsTheAddress() {
    Rig rig({jsonReply(200, keyAnswer(kKey))});
    rig.browser_fails = true;
    auto flow = rig.signIn();
    QVERIFY(flow->start().has_value());
    QCOMPARE(flow->browserError(),
             QStringLiteral("The browser could not be opened (no browser). Copy the address "
                            "below into a browser to sign in."));
    QVERIFY(flow->isRunning());
    // The technician pastes the address into a browser; the sign-in still finishes.
    returnFromVendor(flow->authorizeUrl());
    QTRY_VERIFY_WITH_TIMEOUT(rig.outcome.has_value(), kWaitMs);
    QVERIFY(rig.outcome->first);
}

void AiOpenRouterSignInTests::cancelEndsTheSignInSilently() {
    Rig rig({jsonReply(200, keyAnswer(kKey))});
    auto flow = rig.signIn();
    QVERIFY(flow->start().has_value());
    const QUrl page = rig.pages.first();
    flow->cancel();
    QVERIFY(!flow->isRunning());
    const QByteArray answer = sak::test::visitLoopbackCallback(
        sak::test::vendorRedirect(sak::test::queryValue(page, QStringLiteral("callback_url")),
                                  QStringLiteral("c"),
                                  sak::test::queryValue(page, QStringLiteral("state"))));
    QVERIFY(answer.isEmpty());  // nothing listens any more
    QTest::qWait(200);
    QVERIFY(!rig.outcome.has_value());
    QVERIFY(rig.issuer.requests().empty());
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openrouter")), ModelCredentialPlace::None);
}

QTEST_GUILESS_MAIN(AiOpenRouterSignInTests)
#include "test_ai_openrouter_sign_in.moc"
