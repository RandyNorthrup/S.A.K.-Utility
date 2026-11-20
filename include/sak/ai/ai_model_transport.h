// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_transport.h
/// @brief Carries one model request to a vendor and its answer back, within fixed bounds.
///
/// The network half of the model path (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1, 4.6, 4.6a): a
/// wire builds the bytes, this sends them and returns the answer. What it guarantees:
///
///  - The credential is bound to one exact origin and sent nowhere else: a request whose URL is
///    not that origin is refused before anything is sent, and a redirect is followed only within
///    the same origin (a cross-origin redirect ends the request).
///  - HTTPS with TLS 1.2 or later; plain HTTP only to a loopback address (127.0.0.0/8, ::1) or
///    to the one origin the technician allowed it for (plain_http_origin, plan 4.6a).
///  - Bounded: a whole body is at most 64 MiB; a stream goes through SseDecoder's limits, or the
///    same limits of JsonLinesDecoder for a vendor that streams JSON lines (Ollama) and of
///    AwsEventStreamDecoder for AWS's binary event stream (Bedrock), whose checksums are checked.
///  - Deadlines: a bounded call ends after 30 s; a stream ends after 300 s with no decoded event,
///    and only a decoded event renews that deadline (prior research's stream-timeout finding);
///    a keep-alive comment does not.
///  - Retries: only the HTTP statuses the vendor's quirks list, at most its documented count (or
///    kModelDefaultMaxRetries where it documents none), after its Retry-After when it sends one
///    (refused, not waited, when that is over a minute). Never retried: a quota error
///    (insufficient_quota, credit_balance_exhausted, ..., or a code the vendor's quirks list as
///    one, such as Z.ai's 1113 balance and 1308-1321 plan limits), 400, 401, 402, 403, 404, 413,
///    422, a
///    network failure (the request may have reached the vendor and been billed), and anything
///    after a stream delivered its first event.
///  - cancel() stops at once and emits nothing.
///
/// No timer runs except the request's own deadline and its retry wait, and nothing is sent that
/// the caller did not ask for.

#include "sak/ai/ai_aws_event_stream.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire.h"
#include "sak/ai/ai_sse_decoder.h"

#include <QByteArray>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

class QNetworkReply;

namespace sak::ai {

/// A bounded (non-streamed) call's whole deadline (as in prior research).
inline constexpr int kModelBoundedCallMs = 30'000;
/// A stream's deadline with no decoded event (as in prior research).
inline constexpr int kModelStreamIdleMs = 300'000;
/// The first retry wait when the vendor names none; it doubles per retry (as in prior research).
inline constexpr int kModelRetryBaseMs = 1000;
/// The longest computed retry wait (Gemini's documented bound, applied to every vendor).
inline constexpr int kModelRetryMaxMs = 60'000;
/// The longest Retry-After S.A.K. waits; a longer one ends the request with its own message.
inline constexpr int kModelRetryAfterMaxMs = 60'000;
/// Retries for a vendor that documents no count: OpenAI's SDK default, as in prior research.
inline constexpr int kModelDefaultMaxRetries = 2;

struct ModelTransportRequest {
    QByteArray method{"POST"};
    /// The vendor's origin plus the wire's path.
    QUrl url;
    QByteArray body;
    /// The wire's headers. A credential header here is refused: it goes in credential_*.
    QList<std::pair<QByteArray, QByteArray>> headers;
    /// The credential, e.g. "Authorization" / "Bearer ...". Empty for a vendor that needs none.
    QByteArray credential_header;
    QByteArray credential_value;
    /// Headers that travel only with the credential and under its origin rule: an AWS
    /// signature's x-amz-date and x-amz-security-token (SigV4, ai_aws_sigv4.h).
    QList<std::pair<QByteArray, QByteArray>> credential_extra_headers;
    /// The one origin (scheme://host:port) the credential may be sent to.
    QString credential_origin;
    /// The one non-loopback origin the technician allowed plain HTTP for (owner decision D10,
    /// ModelEndpointSettings::allowPlainHttp); empty when none. Any other http:// address that is
    /// not loopback is refused before anything is sent.
    QString plain_http_origin;
    bool stream{false};
    /// How a stream is framed: an event stream, JSON lines (Ollama) or AWS's event stream.
    ModelStreamFormat stream_format{ModelStreamFormat::EventStream};
};

struct ModelTransportPolicy {
    QList<int> retry_statuses;
    int max_retries{0};
    int bounded_call_ms{kModelBoundedCallMs};
    int stream_idle_ms{kModelStreamIdleMs};
    qint64 max_body_bytes{kModelResponseMaxBodyBytes};
    SseLimits sse;
    int retry_base_ms{kModelRetryBaseMs};
    int retry_max_ms{kModelRetryMaxMs};
    int retry_after_max_ms{kModelRetryAfterMaxMs};
    /// Error codes the vendor uses for a quota or plan limit (ModelWireQuirks::quota_error_codes):
    /// an answer carrying one is never retried.
    QStringList quota_error_codes;

    /// The vendor's retry statuses, count and quota codes; every bound at its default.
    [[nodiscard]] static ModelTransportPolicy forQuirks(const ModelWireQuirks& quirks);
};

enum class ModelTransportOutcome : std::uint8_t {
    Succeeded,      ///< 2xx; a bounded call's body is in the result, a stream's events were sent
    HttpError,      ///< a non-2xx answer that is not (or no longer) retried; its body is kept
    Refused,        ///< refused before sending (origin, scheme, credential header, method)
    NetworkError,   ///< no HTTP answer: connection, TLS, or a redirect to another origin
    TimedOut,       ///< a bounded call passed its deadline
    IdleTimedOut,   ///< a stream went without a decoded event past its idle deadline
    BodyTooLarge,   ///< a body over max_body_bytes
    StreamRefused,  ///< the event stream broke one of the SseDecoder limits
};

struct ModelTransportResult {
    ModelTransportOutcome outcome{ModelTransportOutcome::Refused};
    int http_status{0};
    /// A bounded call's body, or an HTTP error's body (for the wire's own error decode).
    QByteArray body;
    /// What went wrong, for the technician; empty on success.
    QString error;
    int attempts{0};
    /// An HTTP error whose answer is a quota or plan limit (a quota kind, code or wording, or a
    /// code the vendor's quirks list as one): the answer no retry can change.
    bool quota{false};
};

/// The error envelope most vendors send: {"error": {"type", "code", "message"}}.
struct ModelApiErrorEnvelope {
    QString type;
    QString code;
    QString message;
};

class ModelTransport : public QObject {
    Q_OBJECT

public:
    explicit ModelTransport(QObject* parent = nullptr);
    ~ModelTransport() override;

    ModelTransport(const ModelTransport&) = delete;
    ModelTransport& operator=(const ModelTransport&) = delete;

    /// Send @p request. finished() follows exactly once unless cancel() comes first; a request
    /// refused before sending finishes before start() returns.
    void start(const ModelTransportRequest& request, const ModelTransportPolicy& policy);
    /// Stop now; nothing more is emitted for this request.
    void cancel();
    [[nodiscard]] bool isBusy() const noexcept { return m_busy; }

    /// Why @p request may not be sent (empty when it may).
    [[nodiscard]] static QString refusalFor(const ModelTransportRequest& request);
    /// True for a loopback address literal (127.0.0.0/8, ::1); a name ("localhost") is not
    /// trusted to resolve to one.
    [[nodiscard]] static bool isLoopbackAddress(const QString& host);
    /// scheme://host:port, lower case, with the scheme's default port filled in.
    [[nodiscard]] static QString originOf(const QUrl& url);
    [[nodiscard]] static ModelApiErrorEnvelope parseErrorEnvelope(const QByteArray& body);
    /// True for a quota or billing error, which no retry can fix.
    [[nodiscard]] static bool isQuotaError(const ModelApiErrorEnvelope& envelope);
    /// True when @p body is an answer no retry can change: a Gemini QuotaFailure naming a daily or
    /// monthly quota (one naming only per-minute or per-second quotas is a rate limit), else a
    /// quota or billing error by its kind or wording, or a code the vendor's quirks name as a quota
    /// or plan limit (Z.ai's 1113, 1308-1321).
    [[nodiscard]] static bool isQuotaAnswer(const QByteArray& body,
                                            const QStringList& vendor_codes);
    /// The wait a Gemini error asks for in its body (google.rpc.RetryInfo's retryDelay, "33s" or
    /// "33.6s"), in milliseconds; empty when absent or not a non-negative duration of seconds.
    [[nodiscard]] static std::optional<qint64> retryInfoDelayMs(const QByteArray& body);
    /// The Retry-After wait in milliseconds (delta-seconds or an HTTP date); empty when absent or
    /// unreadable.
    [[nodiscard]] static std::optional<qint64> retryAfterMs(const QByteArray& value);

Q_SIGNALS:
    /// One decoded event of a 2xx stream, as it arrives.
    void eventReceived(const sak::ai::SseEvent& event);
    void finished(const sak::ai::ModelTransportResult& result);
    /// A retryable answer: attempt @p attempt of @p max_attempts follows after @p delay_ms. @p
    /// reason is the answer that is retried, in the words finished() would have used. Emitted once
    /// per retry, after the wait has started (cancel() from a slot stops the retry).
    void retrying(int attempt, int max_attempts, qint64 delay_ms, const QString& reason);

private:
    void sendAttempt();
    void onReadyRead(QNetworkReply* reply);
    void onFinished(QNetworkReply* reply);
    void onDeadline();
    [[nodiscard]] bool readStatus(QNetworkReply* reply);
    void deliverEvents(const QVector<SseEvent>& events);
    /// Feed a stream's chunk to the decoder its framing needs; finishStream() ends that decoder.
    [[nodiscard]] std::expected<void, QString> feedStream(const QByteArray& chunk,
                                                          QVector<SseEvent>* events);
    [[nodiscard]] std::expected<void, QString> finishStream(QVector<SseEvent>* events);
    void finishWithHttpError(QNetworkReply* reply);
    [[nodiscard]] std::optional<qint64> retryDelayMs(QNetworkReply* reply, QString* refusal) const;
    void finish(ModelTransportOutcome outcome, const QString& error);
    void dropReply();

    QNetworkAccessManager m_network;
    QTimer m_deadline;
    QTimer m_retry_wait;
    ModelTransportRequest m_request;
    ModelTransportPolicy m_policy;
    QNetworkReply* m_reply{nullptr};
    SseDecoder m_decoder;
    JsonLinesDecoder m_lines;
    AwsEventStreamDecoder m_aws;
    QByteArray m_body;
    int m_status{0};
    int m_attempts{0};
    int m_events{0};
    quint64 m_generation{0};
    bool m_busy{false};
};

}  // namespace sak::ai
