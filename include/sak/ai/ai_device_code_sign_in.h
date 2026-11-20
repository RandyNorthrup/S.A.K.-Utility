// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_device_code_sign_in.h
/// @brief "Sign in with a code" (OAuth 2.0 device authorization grant, RFC 8628): Azure's Entra
///        ID route and AWS IAM Identity Center's (owner decisions D4 and D16).
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.4 and 4.8. S.A.K. asks the device authorization
/// endpoint for a code, shows the code and the verification address (the dialog keeps both with
/// Copy; nothing opens by itself), and polls the token endpoint at the server's interval while the
/// sign-in is open:
///  - authorization_pending: keep polling; slow_down: the interval grows by kDeviceCodeSlowDownSecs
///    (RFC 8628 3.5) and stays grown;
///  - authorization_declined / access_denied: the technician said no; expired_token or the code's
///    own expiry: the code ran out; bad_verification_code or anything else: refused as it is;
///  - Cancel (cancel()) stops at once and emits nothing.
/// The two services speak the same grant in two dialects (DeviceCodeDialect): Entra is RFC 8628
/// as written (form-encoded requests, snake_case answers, a scope); IAM Identity Center's sso-oidc
/// takes JSON with camelCase names, its registered client's secret and the access portal's start
/// URL instead of a scope (AWS SSO OIDC API: StartDeviceAuthorization, CreateToken), and answers
/// its errors with the same RFC 8628 error codes (authorization_pending, slow_down, ...).
/// The token goes to the caller (finished()), which keeps it in the app folder's vault (D15). The
/// calls go through ModelTransport (TLS 1.2+, same-origin redirects only, bounded) with no retry,
/// and there is no timer but the poll and the code's expiry.

#include "sak/ai/ai_model_transport.h"

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <expected>
#include <utility>

namespace sak::ai {

inline constexpr const char* kDeviceCodeGrantType = "urn:ietf:params:oauth:grant-type:device_code";
/// RFC 8628 3.5: slow_down adds 5 seconds to the polling interval, for good.
inline constexpr int kDeviceCodeSlowDownSecs = 5;
/// The interval when the server names none (RFC 8628 3.2's default).
inline constexpr int kDeviceCodeDefaultIntervalSecs = 5;
/// The longest a code may be waited for, whatever the server says (Entra's codes last 15 minutes).
inline constexpr int kDeviceCodeMaxWaitSecs = 30 * 60;
inline constexpr qint64 kDeviceCodeAnswerMaxBytes = 64LL * 1024;

/// How a device-code service spells the grant (see the file comment).
enum class DeviceCodeDialect : std::uint8_t {
    Rfc8628,     ///< form-encoded, snake_case, a scope (Entra ID)
    AwsSsoOidc,  ///< JSON, camelCase, client secret and start URL (IAM Identity Center)
};

struct DeviceCodeRequest {
    QString device_authorization_url;
    QString token_url;
    QString client_id;
    /// Space-separated (RFC 8628).
    QString scope;
    DeviceCodeDialect dialect{DeviceCodeDialect::Rfc8628};
    /// AwsSsoOidc: the secret RegisterClient issued with the client id.
    QString client_secret;
    /// AwsSsoOidc: the AWS access portal's start URL.
    QString start_url;
};

/// What the technician sees: the code and where to enter it.
struct DeviceCodePrompt {
    QString user_code;
    QString verification_uri;
    QString verification_uri_complete;
    int expires_in_secs{0};
    int interval_secs{kDeviceCodeDefaultIntervalSecs};
};

struct DeviceCodeToken {
    QString access_token;
    QString refresh_token;
    QString scope;
    qint64 expires_in_secs{0};
};

/// The device authorization answer: the prompt and the device code (kept by the flow only), or why
/// it is refused (a field missing, an address that is not https).
[[nodiscard]] std::expected<std::pair<DeviceCodePrompt, QString>, QString> parseDeviceCodeAnswer(
    const QByteArray& body, DeviceCodeDialect dialect = DeviceCodeDialect::Rfc8628);

/// How a token-endpoint error answer steers the polling.
enum class DevicePollVerdict : std::uint8_t {
    Pending,
    SlowDown,
    Declined,
    Expired,
    Refused,
};
[[nodiscard]] DevicePollVerdict devicePollVerdict(const QByteArray& error_body);

/// A token answer: Bearer, an access token and a positive lifetime (a refresh token where given).
[[nodiscard]] std::expected<DeviceCodeToken, QString> parseDeviceCodeToken(
    const QByteArray& body, DeviceCodeDialect dialect = DeviceCodeDialect::Rfc8628);

class DeviceCodeSignIn : public QObject {
    Q_OBJECT

public:
    explicit DeviceCodeSignIn(QObject* parent = nullptr);
    ~DeviceCodeSignIn() override;
    DeviceCodeSignIn(const DeviceCodeSignIn&) = delete;
    DeviceCodeSignIn& operator=(const DeviceCodeSignIn&) = delete;
    DeviceCodeSignIn(DeviceCodeSignIn&&) = delete;
    DeviceCodeSignIn& operator=(DeviceCodeSignIn&&) = delete;

    /// Asks for a code; promptReady() then finished() follow. Refused while one runs, or for a
    /// request missing its addresses, client id or scope (AwsSsoOidc: client secret and start
    /// URL instead of the scope).
    [[nodiscard]] std::expected<void, QString> start(const DeviceCodeRequest& request);
    /// Stops now; nothing more is emitted.
    void cancel();
    [[nodiscard]] bool isRunning() const noexcept { return m_stage != Stage::Idle; }
    /// The polling interval in use (the server's, grown by every slow_down).
    [[nodiscard]] int intervalSecs() const noexcept { return m_interval_secs; }

Q_SIGNALS:
    void promptReady(const sak::ai::DeviceCodePrompt& prompt);
    /// The sign-in ended: @p ok with @p token, else @p message says why.
    void finished(bool ok, const QString& message, const sak::ai::DeviceCodeToken& token);

private:
    enum class Stage : std::uint8_t {
        Idle,
        Authorizing,
        Waiting,
        Polling,
    };
    void onTransportFinished(const sak::ai::ModelTransportResult& result);
    void onAuthorization(const ModelTransportResult& result);
    void onPoll(const ModelTransportResult& result);
    void poll();
    void scheduleNextPoll();
    void end(bool ok, const QString& message, const DeviceCodeToken& token = DeviceCodeToken());
    /// Posts @p fields in the request's dialect: form-encoded, or a JSON object of camelCase names
    /// (@p fields are given in RFC 8628's names and renamed).
    void post(Stage stage, const QString& url, const QList<std::pair<QString, QString>>& fields);

    ModelTransport m_transport;
    QTimer m_poll_timer;
    QTimer m_expiry;
    DeviceCodeRequest m_request;
    QString m_device_code;
    int m_interval_secs{kDeviceCodeDefaultIntervalSecs};
    Stage m_stage{Stage::Idle};
};

}  // namespace sak::ai
