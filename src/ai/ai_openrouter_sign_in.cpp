// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_openrouter_sign_in.h"

#include "sak/ai/ai_model_credential_source.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>

namespace sak::ai {
namespace {

/// Every OpenRouter key starts so (prior research's OpenRouter key shape).
constexpr QLatin1StringView kOpenRouterKeyPrefix("sk-or-");

}  // namespace

QUrl openRouterAuthorizeUrl(const OpenRouterSignInEndpoints& endpoints,
                            const QString& redirect_uri,
                            const PkcePair& pkce) {
    QUrl url(endpoints.authorize_url);
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("callback_url"), redirect_uri);
    query.addQueryItem(QStringLiteral("code_challenge"), pkce.challenge);
    query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    query.addQueryItem(QStringLiteral("state"), pkce.state);
    query.addQueryItem(QStringLiteral("key_label"), QString::fromLatin1(kOpenRouterKeyLabel));
    url.setQuery(query);
    return url;
}

QByteArray openRouterKeyExchangeBody(const QString& code, const QString& verifier) {
    return QJsonDocument(QJsonObject{
                             {QStringLiteral("code"), code},
                             {QStringLiteral("code_verifier"), verifier},
                             {QStringLiteral("code_challenge_method"), QStringLiteral("S256")},
                         })
        .toJson(QJsonDocument::Compact);
}

std::expected<QString, QString> openRouterKeyFromExchange(const QByteArray& body) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    QString key = document.object().value(QStringLiteral("key")).toString().trimmed();
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::unexpected(QStringLiteral("OpenRouter's answer to the sign-in was not JSON"));
    }
    if (!key.startsWith(kOpenRouterKeyPrefix) || !ModelCredentialSource::isUsableApiKey(key)) {
        return std::unexpected(QStringLiteral("OpenRouter's answer carried no OpenRouter key"));
    }
    return key;
}

OpenRouterSignIn::OpenRouterSignIn(ModelCredentialStore* store,
                                   const ModelVendorPreset* vendor,
                                   BrowserLaunchSeams browser,
                                   OpenRouterSignInEndpoints endpoints,
                                   QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_vendor(vendor)
    , m_browser(std::move(browser))
    , m_endpoints(std::move(endpoints)) {
    connect(
        &m_loopback, &OAuthLoopbackServer::callbackReceived, this, &OpenRouterSignIn::onCallback);
    connect(&m_loopback, &OAuthLoopbackServer::failed, this, [this](const QString& reason) {
        end(false, reason);
    });
    connect(&m_transport, &ModelTransport::finished, this, &OpenRouterSignIn::onExchangeFinished);
}

OpenRouterSignIn::~OpenRouterSignIn() {
    cancel();
}

std::expected<void, QString> OpenRouterSignIn::start() {
    if (m_running) {
        return std::unexpected(QStringLiteral("An OpenRouter sign-in is already running"));
    }
    if (m_store == nullptr || m_vendor == nullptr ||
        m_vendor->id != QLatin1StringView(kOpenRouterVendorId)) {
        return std::unexpected(QStringLiteral("The OpenRouter sign-in has no vault or vendor"));
    }
    m_pkce = createPkcePair();
    auto redirect = m_loopback.start(m_pkce.state, QString::fromLatin1(kOpenRouterCallbackPath));
    if (!redirect) {
        return std::unexpected(redirect.error());
    }
    m_running = true;
    m_authorize_url = openRouterAuthorizeUrl(m_endpoints, *redirect, m_pkce);
    m_browser_error.clear();
    // Listening before the browser opens: a fast callback is never lost.
    auto opened = openSignInPage(m_authorize_url, m_browser);
    if (!opened) {
        m_browser_error = QString::fromLatin1(kBrowserLaunchFailedNote).arg(opened.error());
    }
    return {};
}

void OpenRouterSignIn::cancel() {
    m_running = false;
    m_loopback.close();
    m_transport.cancel();
}

void OpenRouterSignIn::onCallback(const OAuthCallback& callback) {
    if (!m_running) {
        return;
    }
    ModelTransportRequest request;
    request.method = "POST";
    request.url = QUrl(m_endpoints.key_exchange_url);
    request.body = openRouterKeyExchangeBody(callback.code, m_pkce.verifier);
    request.headers.append(
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")});
    ModelTransportPolicy policy;  // no retry: a code is exchanged once
    policy.max_body_bytes = kOpenRouterExchangeMaxBytes;
    m_transport.start(request, policy);
}

void OpenRouterSignIn::onExchangeFinished(const ModelTransportResult& result) {
    if (!m_running) {
        return;
    }
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        // Never the body: it may echo the code.
        end(false,
            result.http_status != 0
                ? QStringLiteral("OpenRouter refused the sign-in (HTTP %1)").arg(result.http_status)
                : QStringLiteral("The OpenRouter sign-in could not finish: %1").arg(result.error));
        return;
    }
    auto key = openRouterKeyFromExchange(result.body);
    if (!key) {
        end(false, key.error());
        return;
    }
    auto saved = m_store->saveApiKey(*m_vendor, *key, ModelCredentialPlace::Vault);
    if (!saved) {
        end(false, saved.error());
        return;
    }
    end(true, QStringLiteral("Signed in to OpenRouter; its key is saved in the vault"));
}

void OpenRouterSignIn::end(bool signed_in, const QString& message) {
    if (!m_running) {
        return;
    }
    m_running = false;
    m_loopback.close();
    m_pkce = PkcePair();
    Q_EMIT finished(signed_in, message);
}

}  // namespace sak::ai
