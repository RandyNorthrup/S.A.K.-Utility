// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_openrouter_sign_in.h
/// @brief "Sign in with browser" for OpenRouter: OAuth PKCE that returns the user's own API key.
///
/// openrouter.ai/docs/guides/overview/auth/oauth (plan 3.1, 4.4): the browser goes to
/// https://openrouter.ai/auth with callback_url (a loopback address on any port), the S256
/// code_challenge and a state; OpenRouter sends it back with a code, which S.A.K. exchanges once
/// at https://openrouter.ai/api/v1/auth/keys ({code, code_verifier, code_challenge_method}) for
/// {key}. The key is an ordinary OpenRouter API key: it is saved in the app folder's vault
/// (ModelCredentialStore::saveApiKey, owner ruling D15) bound to https://openrouter.ai, exactly
/// as a pasted one, and nothing else is kept. The exchange goes through ModelTransport (TLS 1.2+,
/// no redirect to another origin, bounded) with no retry: a code is exchanged once. The flow is
/// a port of prior research's OpenRouter connect (MIT, same owner).

#include "sak/ai/ai_browser_launch.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_oauth_loopback.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

#include <expected>

namespace sak::ai {

inline constexpr const char* kOpenRouterVendorId = "openrouter";
inline constexpr const char* kOpenRouterCallbackPath = "/callback";
/// The label OpenRouter gives the key it creates (shown on the user's keys page).
inline constexpr const char* kOpenRouterKeyLabel = "S.A.K. Utility";
/// The most the key exchange's answer may be.
inline constexpr qint64 kOpenRouterExchangeMaxBytes = 64LL * 1024;

/// OpenRouter's two addresses (a test points them at a loopback fake).
struct OpenRouterSignInEndpoints {
    QString authorize_url{QStringLiteral("https://openrouter.ai/auth")};
    QString key_exchange_url{QStringLiteral("https://openrouter.ai/api/v1/auth/keys")};
};

/// The authorize address: callback_url, code_challenge (S256), code_challenge_method, state and
/// key_label.
[[nodiscard]] QUrl openRouterAuthorizeUrl(const OpenRouterSignInEndpoints& endpoints,
                                          const QString& redirect_uri,
                                          const PkcePair& pkce);
/// The exchange's JSON body.
[[nodiscard]] QByteArray openRouterKeyExchangeBody(const QString& code, const QString& verifier);
/// The key from the exchange's answer, or why there is none (never the body's text: it may echo
/// the code).
[[nodiscard]] std::expected<QString, QString> openRouterKeyFromExchange(const QByteArray& body);

class OpenRouterSignIn : public QObject {
    Q_OBJECT

public:
    /// @p store and @p vendor (the openrouter row) must outlive the sign-in.
    OpenRouterSignIn(ModelCredentialStore* store,
                     const ModelVendorPreset* vendor,
                     BrowserLaunchSeams browser,
                     OpenRouterSignInEndpoints endpoints = OpenRouterSignInEndpoints(),
                     QObject* parent = nullptr);
    ~OpenRouterSignIn() override;
    OpenRouterSignIn(const OpenRouterSignIn&) = delete;
    OpenRouterSignIn& operator=(const OpenRouterSignIn&) = delete;
    OpenRouterSignIn(OpenRouterSignIn&&) = delete;
    OpenRouterSignIn& operator=(OpenRouterSignIn&&) = delete;

    /// Listens for the callback, then opens the authorize page. authorizeUrl() holds the address
    /// whether or not the browser opened; browserError() says why it did not. Refused while a
    /// sign-in runs, for a missing store or a row that is not OpenRouter's, or when the callback
    /// server cannot listen.
    [[nodiscard]] std::expected<void, QString> start();
    /// Ends the sign-in: the callback server closes, an exchange in flight is dropped, nothing
    /// is emitted.
    void cancel();
    [[nodiscard]] bool isRunning() const noexcept { return m_running; }
    [[nodiscard]] const QUrl& authorizeUrl() const noexcept { return m_authorize_url; }
    /// Empty when the browser opened.
    [[nodiscard]] const QString& browserError() const noexcept { return m_browser_error; }

Q_SIGNALS:
    /// The sign-in ended: @p signed_in with the key saved in the vault, else @p message says why.
    void finished(bool signed_in, const QString& message);

private:
    void onCallback(const sak::ai::OAuthCallback& callback);
    void onExchangeFinished(const sak::ai::ModelTransportResult& result);
    void end(bool signed_in, const QString& message);

    ModelCredentialStore* m_store{nullptr};
    const ModelVendorPreset* m_vendor{nullptr};
    BrowserLaunchSeams m_browser;
    OpenRouterSignInEndpoints m_endpoints;
    OAuthLoopbackServer m_loopback;
    ModelTransport m_transport;
    PkcePair m_pkce;
    QUrl m_authorize_url;
    QString m_browser_error;
    bool m_running{false};
};

}  // namespace sak::ai
