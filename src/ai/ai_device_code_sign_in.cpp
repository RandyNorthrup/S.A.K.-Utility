// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_device_code_sign_in.h"

#include "sak/ai/ai_chatgpt_sign_in.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace sak::ai {
namespace {

constexpr int kMsPerSecond = 1000;

/// A device-flow address is https, or http to a loopback address (a test's fake).
[[nodiscard]] bool usableAddress(const QString& address) {
    const QUrl url(address);
    if (!url.isValid() || url.host().isEmpty()) {
        return false;
    }
    return url.scheme() == QLatin1StringView("https") ||
           (url.scheme() == QLatin1StringView("http") &&
            ModelTransport::isLoopbackAddress(url.host()));
}

/// The name of RFC 8628's field @p name in @p dialect (device_code -> deviceCode).
[[nodiscard]] QString fieldName(const QString& name, DeviceCodeDialect dialect) {
    if (dialect == DeviceCodeDialect::Rfc8628) {
        return name;
    }
    QString camel;
    bool upper = false;
    for (const QChar ch : name) {
        if (ch == QLatin1Char('_')) {
            upper = true;
            continue;
        }
        camel.append(upper ? ch.toUpper() : ch);
        upper = false;
    }
    return camel;
}

[[nodiscard]] QString errorCode(const QByteArray& body) {
    const QJsonValue error = QJsonDocument::fromJson(body).object().value(QStringLiteral("error"));
    return error.isString() ? error.toString()
                            : error.toObject().value(QStringLiteral("code")).toString();
}

}  // namespace

std::expected<std::pair<DeviceCodePrompt, QString>, QString> parseDeviceCodeAnswer(
    const QByteArray& body, DeviceCodeDialect dialect) {
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const auto field = [&root, dialect](const char* name) {
        return root.value(fieldName(QString::fromLatin1(name), dialect));
    };
    DeviceCodePrompt prompt;
    prompt.user_code = field("user_code").toString();
    prompt.verification_uri = field("verification_uri").toString();
    prompt.verification_uri_complete = field("verification_uri_complete").toString();
    prompt.expires_in_secs = field("expires_in").toInt();
    const QJsonValue interval = field("interval");
    prompt.interval_secs = interval.isUndefined() ? kDeviceCodeDefaultIntervalSecs
                                                  : interval.toInt();
    const QString device_code = field("device_code").toString();
    if (device_code.isEmpty() || prompt.user_code.isEmpty() ||
        !usableAddress(prompt.verification_uri) || prompt.expires_in_secs <= 0 ||
        prompt.interval_secs <= 0 ||
        (!prompt.verification_uri_complete.isEmpty() &&
         !usableAddress(prompt.verification_uri_complete))) {
        return std::unexpected(QStringLiteral("The sign-in code answer was not complete"));
    }
    return std::pair{prompt, device_code};
}

DevicePollVerdict devicePollVerdict(const QByteArray& error_body) {
    const QString code = errorCode(error_body);
    if (code == QLatin1StringView("authorization_pending")) {
        return DevicePollVerdict::Pending;
    }
    if (code == QLatin1StringView("slow_down")) {
        return DevicePollVerdict::SlowDown;
    }
    if (code == QLatin1StringView("authorization_declined") ||
        code == QLatin1StringView("access_denied")) {
        return DevicePollVerdict::Declined;
    }
    if (code == QLatin1StringView("expired_token")) {
        return DevicePollVerdict::Expired;
    }
    return DevicePollVerdict::Refused;
}

std::expected<DeviceCodeToken, QString> parseDeviceCodeToken(const QByteArray& body,
                                                             DeviceCodeDialect dialect) {
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const auto field = [&root, dialect](const char* name) {
        return root.value(fieldName(QString::fromLatin1(name), dialect));
    };
    DeviceCodeToken token;
    token.access_token = field("access_token").toString();
    token.refresh_token = field("refresh_token").toString();
    token.scope = field("scope").toString();
    token.expires_in_secs = static_cast<qint64>(field("expires_in").toDouble());
    if (field("token_type").toString().compare(QLatin1StringView("Bearer"), Qt::CaseInsensitive) !=
            0 ||
        token.access_token.isEmpty() || token.expires_in_secs <= 0) {
        return std::unexpected(QStringLiteral("The sign-in's token answer was not complete"));
    }
    return token;
}

DeviceCodeSignIn::DeviceCodeSignIn(QObject* parent) : QObject(parent) {
    m_poll_timer.setSingleShot(true);
    m_expiry.setSingleShot(true);
    connect(&m_poll_timer, &QTimer::timeout, this, &DeviceCodeSignIn::poll);
    connect(&m_expiry, &QTimer::timeout, this, [this] {
        end(false, QStringLiteral("The sign-in code expired before the sign-in finished"));
    });
    connect(&m_transport, &ModelTransport::finished, this, &DeviceCodeSignIn::onTransportFinished);
}

DeviceCodeSignIn::~DeviceCodeSignIn() {
    cancel();
}

std::expected<void, QString> DeviceCodeSignIn::start(const DeviceCodeRequest& request) {
    if (isRunning()) {
        return std::unexpected(QStringLiteral("A sign-in with a code is already running"));
    }
    const bool aws = request.dialect == DeviceCodeDialect::AwsSsoOidc;
    if (!usableAddress(request.device_authorization_url) || !usableAddress(request.token_url) ||
        request.client_id.isEmpty() ||
        (aws ? request.client_secret.isEmpty() || !usableAddress(request.start_url)
             : request.scope.isEmpty())) {
        return std::unexpected(QStringLiteral("The sign-in with a code is not set up"));
    }
    m_request = request;
    m_interval_secs = kDeviceCodeDefaultIntervalSecs;
    if (aws) {
        post(Stage::Authorizing,
             request.device_authorization_url,
             {
                 {QStringLiteral("client_id"), request.client_id},
                 {QStringLiteral("client_secret"), request.client_secret},
                 {QStringLiteral("start_url"), request.start_url},
             });
    } else {
        post(Stage::Authorizing,
             request.device_authorization_url,
             {
                 {QStringLiteral("client_id"), request.client_id},
                 {QStringLiteral("scope"), request.scope},
             });
    }
    return {};
}

void DeviceCodeSignIn::cancel() {
    m_stage = Stage::Idle;
    m_poll_timer.stop();
    m_expiry.stop();
    m_transport.cancel();
    m_device_code.clear();
}

void DeviceCodeSignIn::post(Stage stage,
                            const QString& url,
                            const QList<std::pair<QString, QString>>& fields) {
    m_stage = stage;
    ModelTransportRequest request;
    request.url = QUrl(url);
    if (m_request.dialect == DeviceCodeDialect::AwsSsoOidc) {
        QJsonObject body;
        for (const auto& [name, value] : fields) {
            body.insert(fieldName(name, m_request.dialect), value);
        }
        request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        request.headers = {
            {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        };
    } else {
        request.body = formEncoded(fields);
        request.headers = {
            {
                QByteArrayLiteral("Content-Type"),
                QByteArrayLiteral("application/x-www-form-urlencoded"),
            },
        };
    }
    request.headers.append({QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")});
    ModelTransportPolicy policy;  // no retry: the poll itself is the retry
    policy.max_body_bytes = kDeviceCodeAnswerMaxBytes;
    m_transport.start(request, policy);
}

void DeviceCodeSignIn::onTransportFinished(const ModelTransportResult& result) {
    if (m_stage == Stage::Authorizing) {
        onAuthorization(result);
    } else if (m_stage == Stage::Polling) {
        onPoll(result);
    }
}

void DeviceCodeSignIn::onAuthorization(const ModelTransportResult& result) {
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        end(false,
            result.http_status != 0
                ? QStringLiteral("The sign-in service refused to issue a code (HTTP %1)")
                      .arg(result.http_status)
                : QStringLiteral("The sign-in service could not be reached: %1").arg(result.error));
        return;
    }
    auto answer = parseDeviceCodeAnswer(result.body, m_request.dialect);
    if (!answer) {
        end(false, answer.error());
        return;
    }
    m_device_code = answer->second;
    m_interval_secs = answer->first.interval_secs;
    m_stage = Stage::Waiting;
    m_expiry.start(std::min(answer->first.expires_in_secs, kDeviceCodeMaxWaitSecs) * kMsPerSecond);
    scheduleNextPoll();
    Q_EMIT promptReady(answer->first);
}

void DeviceCodeSignIn::scheduleNextPoll() {
    m_stage = Stage::Waiting;
    m_poll_timer.start(m_interval_secs * kMsPerSecond);
}

void DeviceCodeSignIn::poll() {
    if (m_stage != Stage::Waiting) {
        return;
    }
    QList<std::pair<QString, QString>> fields{
        {
            QStringLiteral("grant_type"),
            QString::fromLatin1(kDeviceCodeGrantType),
        },
        {QStringLiteral("client_id"), m_request.client_id},
        {QStringLiteral("device_code"), m_device_code},
    };
    if (m_request.dialect == DeviceCodeDialect::AwsSsoOidc) {
        fields.append({QStringLiteral("client_secret"), m_request.client_secret});
    }
    post(Stage::Polling, m_request.token_url, fields);
}

void DeviceCodeSignIn::onPoll(const ModelTransportResult& result) {
    if (result.outcome == ModelTransportOutcome::Succeeded) {
        auto token = parseDeviceCodeToken(result.body, m_request.dialect);
        if (!token) {
            end(false, token.error());
            return;
        }
        end(true, QString(), *token);
        return;
    }
    if (result.outcome != ModelTransportOutcome::HttpError) {
        end(false,
            QStringLiteral("The sign-in service could not be reached: %1").arg(result.error));
        return;
    }
    switch (devicePollVerdict(result.body)) {
    case DevicePollVerdict::SlowDown:
        m_interval_secs += kDeviceCodeSlowDownSecs;
        scheduleNextPoll();
        return;
    case DevicePollVerdict::Pending:
        scheduleNextPoll();
        return;
    case DevicePollVerdict::Declined:
        end(false, QStringLiteral("The sign-in was declined"));
        return;
    case DevicePollVerdict::Expired:
        end(false, QStringLiteral("The sign-in code expired before the sign-in finished"));
        return;
    case DevicePollVerdict::Refused:
        break;
    }
    // The service's error code is quoted only when it is a short token.
    static const QRegularExpression kToken(QStringLiteral("^[A-Za-z0-9_.-]{1,64}$"));
    const QString code = errorCode(result.body);
    end(false,
        kToken.match(code).hasMatch()
            ? QStringLiteral("The sign-in service refused the sign-in (%1)").arg(code)
            : QStringLiteral("The sign-in service refused the sign-in (HTTP %1)")
                  .arg(result.http_status));
}

void DeviceCodeSignIn::end(bool ok, const QString& message, const DeviceCodeToken& token) {
    if (m_stage == Stage::Idle) {
        return;
    }
    cancel();
    Q_EMIT finished(ok, message, token);
}

}  // namespace sak::ai
