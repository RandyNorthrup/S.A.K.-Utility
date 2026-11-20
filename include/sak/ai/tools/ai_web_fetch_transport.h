// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_web_fetch.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <cstdint>
#include <optional>

/// @file ai_web_fetch_transport.h
/// @brief web_fetch's product seams: this PC's resolver and the pinned HTTPS transport, and the
/// HTTP/1.1 response reader the transport feeds.
///
/// The transport makes one GET to the checked address and nothing else. QSslSocket is handed the
/// address itself (a literal, so Qt looks nothing up) and the page's name as the TLS peer name,
/// which TLS sends as SNI and verifies the certificate against; the Host header carries the name
/// too. QNetworkAccessManager is not used for it: given a name it looks the name up again. No
/// proxy is used, since a proxy connects wherever it resolves the name; HTTP/1.1 only (ALPN), no
/// cookies, no credentials, and the connection is closed after the one answer.

namespace sak::ai {

/// The status line and headers of one response, at most this long.
inline constexpr qsizetype kAiWebFetchMaxHeadBytes = qsizetype{64} * 1024;
/// A chunk-size line (with any extension), at most this long.
inline constexpr qsizetype kAiWebFetchMaxChunkLineBytes = 1024;
/// Interim (1xx) responses skipped before the real one, at most.
inline constexpr int kAiWebFetchMaxInterimResponses = 4;

/// Reads one HTTP/1.1 response from the bytes a connection delivers, in pieces of any size. The
/// body is read only for a 2xx answer other than 204 (a redirect's or an error's body is never
/// needed), framed by Content-Length, chunked transfer coding, or the end of the connection, and
/// handed to the sink piece by piece as it arrives: the reader keeps none of it, and the sink's
/// refusal (its cap) stops it. Pure: no socket, no thread.
class AiHttpResponseReader {
public:
    enum class State : std::uint8_t {
        Head,
        Body,
        Done,
        Failed,
    };

    /// @p sink must outlive the reader.
    explicit AiHttpResponseReader(IAiWebFetchBodySink& sink);

    /// The next bytes the connection delivered. Ignored once Done or Failed.
    void feed(QByteArrayView bytes);
    /// The connection closed: a body framed by the close is whole, anything unfinished fails.
    void finishAtClose();

    [[nodiscard]] State state() const { return m_state; }
    /// The status and headers; whole once Done. Its body is always empty.
    [[nodiscard]] const AiWebFetchResponse& response() const { return m_response; }
    /// Once Failed: Malformed, Refused (the sink refused the body), or Network for a connection
    /// that closed early.
    [[nodiscard]] AiWebFetchTransportError failure() const { return m_failure; }
    [[nodiscard]] const QString& failureDetail() const { return m_failure_detail; }

private:
    enum class Framing : std::uint8_t {
        Length,
        Chunked,
        UntilClose,
    };
    enum class ChunkPhase : std::uint8_t {
        Size,
        Data,
        DataEnd,
        Trailers,
    };

    void process();
    [[nodiscard]] bool processHead();
    [[nodiscard]] bool parseHead(QByteArrayView head);
    [[nodiscard]] bool parseHeaderLine(QByteArrayView line);
    [[nodiscard]] bool startBody();
    [[nodiscard]] std::optional<Framing> framingOf();
    [[nodiscard]] bool processBody();
    [[nodiscard]] bool processChunked();
    [[nodiscard]] bool processChunkSize();
    [[nodiscard]] bool processChunkData();
    [[nodiscard]] bool processChunkDataEnd();
    [[nodiscard]] bool processTrailers();
    [[nodiscard]] bool appendBody(QByteArrayView bytes);
    void fail(AiWebFetchTransportError error, const QString& detail);
    void finish();

    IAiWebFetchBodySink* m_sink{nullptr};
    State m_state{State::Head};
    Framing m_framing{Framing::UntilClose};
    ChunkPhase m_chunk_phase{ChunkPhase::Size};
    qint64 m_remaining{0};
    qsizetype m_trailer_bytes{0};
    int m_interim_responses{0};
    QByteArray m_pending;
    AiWebFetchResponse m_response;
    AiWebFetchTransportError m_failure{AiWebFetchTransportError::Malformed};
    QString m_failure_detail;
};

/// The request sent for @p target: GET of its path and query, HTTP/1.1, with the Host header on
/// the real name (and a port other than 443), the target's Accept and Accept-Encoding, and
/// Connection: close. No cookie, no credential.
[[nodiscard]] QByteArray aiWebFetchRequestBytes(const AiWebFetchTarget& target);

/// The pinned HTTPS transport: one GET to the target's address, TLS verified against its name.
/// Runs the connection in the event loop of a thread made for it (sak::runHostedJob) while the
/// caller waits, within the bounds' time, polling their cancel check. The body goes to the sink
/// as it arrives, through a gate the wait closes, so a job the caller gave up on never reaches
/// the sink again.
class AiPinnedHttpsTransport final : public IAiWebFetchTransport {
public:
    [[nodiscard]] std::expected<AiWebFetchResponse, AiWebFetchTransportFailure> get(
        const AiWebFetchTarget& target,
        const AiWebFetchCallBounds& bounds,
        IAiWebFetchBodySink& sink) const override;
};

/// This PC's resolver (QHostInfo, as a connection's lookup asks it), run the same way.
class AiSystemWebFetchResolver final : public IAiWebFetchResolver {
public:
    [[nodiscard]] std::expected<QList<QHostAddress>, QString> resolve(
        const QString& host, const AiWebFetchCallBounds& bounds) const override;
};

}  // namespace sak::ai
