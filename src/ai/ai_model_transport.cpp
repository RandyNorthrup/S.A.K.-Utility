// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_transport.h"

#include "sak/version.h"

#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSslConfiguration>

#include <algorithm>
#include <array>

namespace sak::ai {

namespace {

constexpr int kHttpSuccessFirst = 200;
constexpr int kHttpSuccessLast = 299;
constexpr int kHttpsDefaultPort = 443;
constexpr int kHttpDefaultPort = 80;
constexpr qint64 kMillisecondsPerSecond = 1000;
// The computed wait doubles per retry up to retry_max_ms; the shift stops here so it cannot
// overflow.
constexpr int kMaxBackoffDoublings = 20;

/// Statuses a retry cannot change (plan 4.6, "Never retried"), whatever a vendor's table says.
constexpr std::array kDefiniteRefusalStatuses{400, 401, 402, 403, 404, 413, 422};

/// Quota and billing error kinds (prior research's retry policy, MIT, same owner).
constexpr std::array kQuotaErrorKinds{
    QLatin1StringView("insufficient_quota"),
    QLatin1StringView("quota_exceeded"),
    QLatin1StringView("credit_balance_exhausted"),
    QLatin1StringView("organization_spend_limit_exceeded"),
    QLatin1StringView("project_spend_limit_exceeded"),
    QLatin1StringView("organization_usage_limit_exceeded"),
    QLatin1StringView("enforced_spend_limit_reached"),
};

[[nodiscard]] bool isSuccess(int status) {
    return status >= kHttpSuccessFirst && status <= kHttpSuccessLast;
}

[[nodiscard]] bool isDefiniteRefusal(int status) {
    return std::ranges::find(kDefiniteRefusalStatuses, status) != kDefiniteRefusalStatuses.end();
}

/// Plain HTTP goes only to a loopback address literal, or to the one origin the technician
/// allowed it for after the warning (D10).
[[nodiscard]] QString schemeRefusal(const QUrl& url, const QString& plain_http_origin) {
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https")) {
        return {};
    }
    if (scheme == QLatin1String("http") &&
        (ModelTransport::isLoopbackAddress(url.host()) ||
         (!plain_http_origin.isEmpty() &&
          ModelTransport::originOf(QUrl(plain_http_origin)) == ModelTransport::originOf(url)))) {
        return {};
    }
    return QStringLiteral(
               "Model requests go over HTTPS (plain HTTP only to this PC, or to an endpoint "
               "allowed it in its settings): %1")
        .arg(url.toDisplayString(QUrl::RemoveUserInfo | QUrl::RemovePath | QUrl::RemoveQuery));
}

[[nodiscard]] QString credentialRefusal(const ModelTransportRequest& request) {
    for (const auto& header : request.headers) {
        if (header.first.compare("Authorization", Qt::CaseInsensitive) == 0 ||
            header.first.compare("X-Amz-Security-Token", Qt::CaseInsensitive) == 0 ||
            header.first.compare(request.credential_header, Qt::CaseInsensitive) == 0) {
            return QStringLiteral("A credential header was passed as a plain header");
        }
    }
    if (request.credential_value.isEmpty()) {
        // Headers that belong to a credential never travel without one.
        return request.credential_extra_headers.isEmpty()
                   ? QString()
                   : QStringLiteral("A credential's headers were passed without the credential");
    }
    if (request.credential_header.isEmpty() ||
        ModelTransport::originOf(QUrl(request.credential_origin)) !=
            ModelTransport::originOf(request.url)) {
        return QStringLiteral("The credential is not for %1; it was not sent")
            .arg(ModelTransport::originOf(request.url));
    }
    return {};
}

[[nodiscard]] QString jsonText(const QJsonValue& value) {
    if (value.isString()) {
        return value.toString();
    }
    if (value.isDouble()) {
        return QString::number(value.toInteger());
    }
    return {};
}

// Gemini's error details (google.rpc), read from an untrusted body: only these two types, and at
// most this many entries of each list.
constexpr qsizetype kMaxErrorDetails = 16;
constexpr qsizetype kMaxQuotaViolations = 16;
constexpr QLatin1StringView kQuotaFailureType("type.googleapis.com/google.rpc.QuotaFailure");
constexpr QLatin1StringView kRetryInfoType("type.googleapis.com/google.rpc.RetryInfo");
constexpr qint64 kNanosecondsPerMillisecond = 1'000'000;
constexpr qsizetype kDurationFractionDigits = 9;

/// What a google.rpc.QuotaFailure says about the limit an answer hit.
enum class GoogleQuotaLimit : std::uint8_t {
    None,  ///< no QuotaFailure, or none of its quotas is named by a period
    Rate,  ///< only per-minute or per-second quotas: a wait helps
    Plan,  ///< a per-day or per-month quota: the plan's limit, which no retry changes
};

/// The details of a Google API error ({"error": {"details": [...]}}), at most kMaxErrorDetails.
[[nodiscard]] QJsonArray googleErrorDetails(const QByteArray& body) {
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    const QJsonObject error = (doc.isArray() ? doc.array().at(0).toObject() : doc.object())
                                  .value(QStringLiteral("error"))
                                  .toObject();
    const QJsonArray details = error.value(QStringLiteral("details")).toArray();
    QJsonArray bounded;
    for (qsizetype index = 0; index < std::min(details.size(), kMaxErrorDetails); ++index) {
        bounded.append(details.at(index));
    }
    return bounded;
}

/// The limit one QuotaFailure names: a quota id naming a day or a month wins over one naming a
/// minute or a second. A quota id that is not a string is skipped.
[[nodiscard]] GoogleQuotaLimit quotaLimitOf(const QJsonObject& failure) {
    const QJsonArray violations = failure.value(QStringLiteral("violations")).toArray();
    bool rate = false;
    for (qsizetype index = 0; index < std::min(violations.size(), kMaxQuotaViolations); ++index) {
        const QJsonValue id = violations.at(index).toObject().value(QStringLiteral("quotaId"));
        if (!id.isString()) {
            continue;
        }
        const QString quota = id.toString();
        if (quota.contains(QLatin1StringView("PerDay")) ||
            quota.contains(QLatin1StringView("PerMonth"))) {
            return GoogleQuotaLimit::Plan;
        }
        rate = rate || quota.contains(QLatin1StringView("PerMinute")) ||
               quota.contains(QLatin1StringView("PerSecond"));
    }
    return rate ? GoogleQuotaLimit::Rate : GoogleQuotaLimit::None;
}

/// The limit a Google API error's QuotaFailure details name, over all of them.
[[nodiscard]] GoogleQuotaLimit googleQuotaLimit(const QByteArray& body) {
    GoogleQuotaLimit limit = GoogleQuotaLimit::None;
    for (const QJsonValue detail : googleErrorDetails(body)) {
        const QJsonObject object = detail.toObject();
        if (object.value(QStringLiteral("@type")).toString() != kQuotaFailureType) {
            continue;
        }
        const GoogleQuotaLimit named = quotaLimitOf(object);
        if (named == GoogleQuotaLimit::Plan) {
            return named;
        }
        if (named == GoogleQuotaLimit::Rate) {
            limit = named;
        }
    }
    return limit;
}

/// @p duration ("33s", "33.6s": google.protobuf.Duration's JSON) in milliseconds, a fraction
/// rounded up; empty for anything else, a negative one included.
[[nodiscard]] std::optional<qint64> durationMs(const QString& duration) {
    static const QRegularExpression kDuration(
        QStringLiteral("^(?<seconds>\\d{1,9})(?:\\.(?<fraction>\\d{1,9}))?s$"));
    const QRegularExpressionMatch match = kDuration.match(duration);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    const qint64 seconds = match.captured(QStringView(u"seconds")).toLongLong();
    const qint64 nanos = match.captured(QStringView(u"fraction"))
                             .leftJustified(kDurationFractionDigits, QLatin1Char('0'))
                             .toLongLong();
    return (seconds * kMillisecondsPerSecond) +
           ((nanos + kNanosecondsPerMillisecond - 1) / kNanosecondsPerMillisecond);
}

[[nodiscard]] QString outcomeError(int status, const QByteArray& body) {
    const ModelApiErrorEnvelope envelope = ModelTransport::parseErrorEnvelope(body);
    if (envelope.message.isEmpty()) {
        return QStringLiteral("The model vendor answered HTTP %1").arg(status);
    }
    return QStringLiteral("The model vendor answered HTTP %1: %2")
        .arg(status)
        .arg(envelope.message);
}

}  // namespace

ModelTransportPolicy ModelTransportPolicy::forQuirks(const ModelWireQuirks& quirks) {
    ModelTransportPolicy policy;
    policy.retry_statuses = quirks.retry_statuses;
    policy.max_retries = quirks.max_retries.value_or(kModelDefaultMaxRetries);
    policy.quota_error_codes = quirks.quota_error_codes;
    return policy;
}

ModelTransport::ModelTransport(QObject* parent) : QObject(parent) {
    m_network.setRedirectPolicy(QNetworkRequest::SameOriginRedirectPolicy);
    m_deadline.setSingleShot(true);
    m_retry_wait.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, &ModelTransport::onDeadline);
    connect(&m_retry_wait, &QTimer::timeout, this, &ModelTransport::sendAttempt);
}

ModelTransport::~ModelTransport() {
    cancel();
}

bool ModelTransport::isLoopbackAddress(const QString& host) {
    const QHostAddress address(host);
    return !address.isNull() && address.isLoopback();
}

QString ModelTransport::originOf(const QUrl& url) {
    const QString scheme = url.scheme().toLower();
    const int default_port = scheme == QLatin1String("https") ? kHttpsDefaultPort
                                                              : kHttpDefaultPort;
    return QStringLiteral("%1://%2:%3")
        .arg(scheme, url.host(QUrl::FullyEncoded).toLower())
        .arg(url.port(default_port));
}

QString ModelTransport::refusalFor(const ModelTransportRequest& request) {
    if (!request.url.isValid() || request.url.host().isEmpty()) {
        return QStringLiteral("The model request has no valid address");
    }
    if (request.method != "POST" && request.method != "GET") {
        return QStringLiteral("The model request method is not GET or POST");
    }
    QString scheme = schemeRefusal(request.url, request.plain_http_origin);
    if (!scheme.isEmpty()) {
        return scheme;
    }
    return credentialRefusal(request);
}

ModelApiErrorEnvelope ModelTransport::parseErrorEnvelope(const QByteArray& body) {
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    const QJsonValue error = doc.isArray()
                                 ? doc.array().at(0).toObject().value(QStringLiteral("error"))
                                 : doc.object().value(QStringLiteral("error"));
    const QJsonObject object = error.toObject();
    ModelApiErrorEnvelope envelope;
    envelope.type = jsonText(object.value(QStringLiteral("type")));
    envelope.code = jsonText(object.value(QStringLiteral("code")));
    envelope.message = jsonText(object.value(QStringLiteral("message")));
    if (envelope.type.isEmpty()) {
        envelope.type = jsonText(object.value(QStringLiteral("status")));  // Gemini's word
    }
    return envelope;
}

bool ModelTransport::isQuotaAnswer(const QByteArray& body, const QStringList& vendor_codes) {
    // Gemini names the quota it hit (google.rpc.QuotaFailure), and "Quota exceeded" heads both a
    // daily cap and a per-minute limit: the period decides.
    switch (googleQuotaLimit(body)) {
    case GoogleQuotaLimit::Plan:
        return true;
    case GoogleQuotaLimit::Rate:
        return false;
    case GoogleQuotaLimit::None:
        break;
    }
    const ModelApiErrorEnvelope envelope = parseErrorEnvelope(body);
    if (isQuotaError(envelope)) {
        return true;
    }
    return !envelope.code.isEmpty() && vendor_codes.contains(envelope.code);
}

std::optional<qint64> ModelTransport::retryInfoDelayMs(const QByteArray& body) {
    for (const QJsonValue detail : googleErrorDetails(body)) {
        const QJsonObject object = detail.toObject();
        if (object.value(QStringLiteral("@type")).toString() != kRetryInfoType) {
            continue;
        }
        const QJsonValue delay = object.value(QStringLiteral("retryDelay"));
        return delay.isString() ? durationMs(delay.toString()) : std::nullopt;
    }
    return std::nullopt;
}

bool ModelTransport::isQuotaError(const ModelApiErrorEnvelope& envelope) {
    const auto named = [](const QString& value) {
        return std::ranges::any_of(kQuotaErrorKinds, [&](QLatin1StringView kind) {
            return value.compare(kind, Qt::CaseInsensitive) == 0;
        });
    };
    // A quota kind or code, or quota wording in the message ("You exceeded your current quota").
    static const QRegularExpression kQuotaWord(QStringLiteral("\\bquota\\b"),
                                               QRegularExpression::CaseInsensitiveOption);
    return named(envelope.type) || named(envelope.code) ||
           kQuotaWord.match(envelope.message).hasMatch();
}

std::optional<qint64> ModelTransport::retryAfterMs(const QByteArray& value) {
    const QByteArray text = value.trimmed();
    if (text.isEmpty()) {
        return std::nullopt;
    }
    bool is_number = false;
    const qint64 seconds = text.toLongLong(&is_number);
    if (is_number) {
        if (seconds < 0) {
            return std::nullopt;
        }
        return seconds * kMillisecondsPerSecond;
    }
    // An HTTP date (RFC 9110 IMF-fixdate) ends in "GMT", which Qt's RFC 2822 reader does not
    // take; it is the same instant as "+0000".
    QString date = QString::fromLatin1(text);
    if (date.endsWith(QLatin1String(" GMT"))) {
        date.chop(QLatin1String("GMT").size());
        date += QLatin1String("+0000");
    }
    const QDateTime when = QDateTime::fromString(date, Qt::RFC2822Date);
    if (!when.isValid()) {
        return std::nullopt;
    }
    return std::max<qint64>(0, QDateTime::currentDateTimeUtc().msecsTo(when));
}

void ModelTransport::start(const ModelTransportRequest& request,
                           const ModelTransportPolicy& policy) {
    cancel();
    m_request = request;
    m_policy = policy;
    m_attempts = 0;
    m_busy = true;
    const QString refusal = refusalFor(request);
    if (!refusal.isEmpty()) {
        finish(ModelTransportOutcome::Refused, refusal);
        return;
    }
    sendAttempt();
}

void ModelTransport::cancel() {
    ++m_generation;
    m_deadline.stop();
    m_retry_wait.stop();
    dropReply();
    m_busy = false;
}

void ModelTransport::dropReply() {
    if (m_reply == nullptr) {
        return;
    }
    QNetworkReply* reply = std::exchange(m_reply, nullptr);
    reply->disconnect(this);  // abort() finishes synchronously; nothing of ours may run for it
    reply->abort();
    reply->deleteLater();
}

void ModelTransport::sendAttempt() {
    ++m_attempts;
    m_status = 0;
    m_events = 0;
    m_body.clear();
    m_decoder = SseDecoder(m_policy.sse);
    m_lines = JsonLinesDecoder(m_policy.sse);
    m_aws = AwsEventStreamDecoder(m_policy.sse);
    QNetworkRequest request(m_request.url);
    for (const auto& [name, value] : m_request.headers) {
        request.setRawHeader(name, value);
    }
    if (!m_request.credential_value.isEmpty()) {
        request.setRawHeader(m_request.credential_header, m_request.credential_value);
        for (const auto& [name, value] : m_request.credential_extra_headers) {
            request.setRawHeader(name, value);
        }
    }
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("SAK-Utility/%1 AI").arg(QString::fromLatin1(get_version())));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    ssl.setProtocol(QSsl::TlsV1_2OrLater);
    request.setSslConfiguration(ssl);
    m_reply = m_request.method == "GET" ? m_network.get(request)
                                        : m_network.post(request, m_request.body);
    QNetworkReply* reply = m_reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { onReadyRead(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply] { onFinished(reply); });
    m_deadline.start(m_request.stream ? m_policy.stream_idle_ms : m_policy.bounded_call_ms);
}

bool ModelTransport::readStatus(QNetworkReply* reply) {
    if (m_status == 0) {
        m_status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }
    bool declared = false;
    const qint64 length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong(&declared);
    if (declared && length > m_policy.max_body_bytes) {
        finish(ModelTransportOutcome::BodyTooLarge,
               QStringLiteral("The model's answer is larger than its limit"));
        return false;
    }
    return true;
}

void ModelTransport::onReadyRead(QNetworkReply* reply) {
    if (reply != m_reply || !readStatus(reply)) {
        return;
    }
    const QByteArray chunk = reply->readAll();
    if (m_request.stream && isSuccess(m_status)) {
        QVector<SseEvent> events;
        if (auto fed = feedStream(chunk, &events); !fed) {
            finish(ModelTransportOutcome::StreamRefused, fed.error());
            return;
        }
        deliverEvents(events);
        return;
    }
    m_body += chunk;
    if (m_body.size() > m_policy.max_body_bytes) {
        finish(ModelTransportOutcome::BodyTooLarge,
               QStringLiteral("The model's answer is larger than its limit"));
    }
}

std::expected<void, QString> ModelTransport::feedStream(const QByteArray& chunk,
                                                        QVector<SseEvent>* events) {
    if (m_request.stream_format == ModelStreamFormat::JsonLines) {
        return m_lines.feed(chunk, events);
    }
    if (m_request.stream_format == ModelStreamFormat::AwsEventStream) {
        QVector<AwsEventStreamMessage> messages;
        if (auto fed = m_aws.feed(chunk, &messages); !fed) {
            return fed;
        }
        for (const AwsEventStreamMessage& message : messages) {
            events->append(awsEventStreamSseEvent(message));
        }
        return {};
    }
    return m_decoder.feed(chunk, events);
}

std::expected<void, QString> ModelTransport::finishStream(QVector<SseEvent>* events) {
    if (m_request.stream_format == ModelStreamFormat::JsonLines) {
        return m_lines.finish(events);
    }
    if (m_request.stream_format == ModelStreamFormat::AwsEventStream) {
        return m_aws.finish();  // every whole message was delivered as it arrived
    }
    return m_decoder.finish(events);
}

void ModelTransport::deliverEvents(const QVector<SseEvent>& events) {
    const quint64 generation = m_generation;
    for (const SseEvent& event : events) {
        ++m_events;
        m_deadline.start(m_policy.stream_idle_ms);  // only a decoded event renews the deadline
        Q_EMIT eventReceived(event);
        if (generation != m_generation) {
            return;  // the receiver cancelled
        }
    }
}

void ModelTransport::onFinished(QNetworkReply* reply) {
    if (reply != m_reply) {
        return;
    }
    onReadyRead(reply);
    if (reply != m_reply) {
        return;  // the last bytes ended the request
    }
    if (reply->error() == QNetworkReply::InsecureRedirectError) {
        finish(ModelTransportOutcome::NetworkError,
               QStringLiteral("The model vendor redirected to another address; S.A.K. does not "
                              "follow it"));
        return;
    }
    if (m_status == 0) {
        finish(ModelTransportOutcome::NetworkError,
               QStringLiteral("The model request failed: %1").arg(reply->errorString()));
        return;
    }
    if (!isSuccess(m_status)) {
        finishWithHttpError(reply);
        return;
    }
    if (m_request.stream) {
        QVector<SseEvent> events;
        if (auto ended = finishStream(&events); !ended) {
            finish(ModelTransportOutcome::StreamRefused, ended.error());
            return;
        }
        const quint64 generation = m_generation;
        deliverEvents(events);
        if (generation != m_generation) {
            return;
        }
    }
    finish(ModelTransportOutcome::Succeeded, QString());
}

std::optional<qint64> ModelTransport::retryDelayMs(QNetworkReply* reply, QString* refusal) const {
    const bool retryable = m_policy.retry_statuses.contains(m_status) &&
                           !isDefiniteRefusal(m_status) && m_events == 0 &&
                           m_attempts <= m_policy.max_retries &&
                           !isQuotaAnswer(m_body, m_policy.quota_error_codes);
    if (!retryable) {
        return std::nullopt;
    }
    std::optional<qint64> asked = retryAfterMs(reply->rawHeader("Retry-After"));
    if (!asked.has_value()) {
        asked = retryInfoDelayMs(m_body);  // Gemini names its wait in the body (RetryInfo)
    }
    if (asked.has_value() && *asked > m_policy.retry_after_max_ms) {
        *refusal = QStringLiteral("The model vendor asked S.A.K. to wait %1 s before trying again")
                       .arg(*asked / kMillisecondsPerSecond);
        return std::nullopt;
    }
    if (asked.has_value()) {
        return asked;
    }
    const auto doublings =
        static_cast<quint64>(std::clamp(m_attempts - 1, 0, kMaxBackoffDoublings));
    const auto doubled = static_cast<qint64>(static_cast<quint64>(m_policy.retry_base_ms)
                                             << doublings);
    return std::min<qint64>(doubled, m_policy.retry_max_ms);
}

void ModelTransport::finishWithHttpError(QNetworkReply* reply) {
    QString refusal;
    const std::optional<qint64> delay = retryDelayMs(reply, &refusal);
    if (!delay.has_value()) {
        finish(ModelTransportOutcome::HttpError,
               refusal.isEmpty() ? outcomeError(m_status, m_body) : refusal);
        return;
    }
    m_deadline.stop();
    dropReply();
    m_retry_wait.start(static_cast<int>(*delay));
    Q_EMIT retrying(
        m_attempts + 1, m_policy.max_retries + 1, *delay, outcomeError(m_status, m_body));
}

void ModelTransport::onDeadline() {
    if (m_request.stream) {
        finish(ModelTransportOutcome::IdleTimedOut,
               QStringLiteral("The model sent nothing for %1 s")
                   .arg(m_policy.stream_idle_ms / kMillisecondsPerSecond));
        return;
    }
    finish(ModelTransportOutcome::TimedOut,
           QStringLiteral("The model did not answer within %1 s")
               .arg(m_policy.bounded_call_ms / kMillisecondsPerSecond));
}

void ModelTransport::finish(ModelTransportOutcome outcome, const QString& error) {
    ModelTransportResult result;
    result.outcome = outcome;
    result.http_status = m_status;
    result.body = std::exchange(m_body, {});
    result.error = error;
    result.attempts = m_attempts;
    result.quota = outcome == ModelTransportOutcome::HttpError &&
                   isQuotaAnswer(result.body, m_policy.quota_error_codes);
    cancel();
    Q_EMIT finished(result);
}

}  // namespace sak::ai
