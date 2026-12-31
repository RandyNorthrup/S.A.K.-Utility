// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_web_fetch_transport.h"

#include "sak/hosted_job_thread.h"
#include "sak/layout_constants.h"

#include <QHostInfo>
#include <QList>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr int kHttpNoContent = 204;
constexpr int kHttpInterimMin = 100;
constexpr int kHttpSwitchingProtocols = 101;
constexpr QByteArrayView kHeadEnd{"\r\n\r\n"};
constexpr QByteArrayView kLineEnd{"\r\n"};
/// A chunk size of more hexadecimal digits than this would not fit a qint64.
constexpr qsizetype kMaxChunkSizeDigits = 15;
/// How often a running exchange looks at the turn's Stop.
constexpr int kCancelPollMs = 100;
/// The exchange ends itself at its deadline or on Stop; this is the caller's margin past it
/// before it reports a stuck job, and the time a stopped job has to say it is done.
constexpr int kExchangeOverrunGraceMs = 5000;
constexpr int kExchangeStopGraceMs = 2000;
/// A lookup cannot be interrupted: once its time is up the caller stops waiting almost at once
/// (the lookup's late answer then goes nowhere).
constexpr int kLookupStopGraceMs = 250;
/// What the socket buffers between reads, so one read never holds much more than this.
constexpr qint64 kSocketReadBufferBytes = qint64{64} * 1024;

constexpr QByteArrayView kUserAgent{"Mozilla/5.0 (compatible; SAK-Utility-WebFetch/1)"};

bool isTokenCharacter(char character) {
    static constexpr QByteArrayView kTokenPunctuation{"!#$%&'*+-.^_`|~"};
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || kTokenPunctuation.contains(character);
}

bool isDigits(QByteArrayView text) {
    return !text.isEmpty() && std::ranges::all_of(text, [](char character) {
        return character >= '0' && character <= '9';
    });
}

bool isHexDigits(QByteArrayView text) {
    return !text.isEmpty() && std::ranges::all_of(text, [](char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
               (character >= 'A' && character <= 'F');
    });
}

/// A Content-Length value (repeated ones joined with ", " must all agree), or nullopt.
std::optional<qint64> contentLengthOf(const QByteArray& value) {
    std::optional<qint64> length;
    for (const QByteArray& part : value.split(',')) {
        const QByteArray digits = part.trimmed();
        bool ok = false;
        const qint64 parsed = digits.toLongLong(&ok);
        if (!isDigits(digits) || !ok || (length && *length != parsed)) {
            return std::nullopt;
        }
        length = parsed;
    }
    return length;
}

/// A chunk-size line's size (any extension after ';' ignored), or nullopt.
std::optional<qint64> chunkSizeOf(QByteArrayView line) {
    const qsizetype extension = line.indexOf(';');
    const QByteArray digits =
        (extension < 0 ? line : line.first(extension)).trimmed().toByteArray();
    bool ok = false;
    const qint64 size = digits.toLongLong(&ok, kHexBase);
    if (!isHexDigits(digits) || digits.size() > kMaxChunkSizeDigits || !ok) {
        return std::nullopt;
    }
    return size;
}

/// The response head split at CRLF; a bare CR or LF inside a line is malformed.
std::optional<QList<QByteArrayView>> headLines(QByteArrayView head) {
    QList<QByteArrayView> lines;
    for (qsizetype at = 0; at <= head.size();) {
        qsizetype end = head.indexOf(kLineEnd, at);
        if (end < 0) {
            end = head.size();
        }
        const QByteArrayView line = head.sliced(at, end - at);
        if (line.contains('\r') || line.contains('\n')) {
            return std::nullopt;
        }
        lines.append(line);
        at = end + kLineEnd.size();
    }
    return lines;
}

}  // namespace

// ======================================================================================
// AiHttpResponseReader
// ======================================================================================

AiHttpResponseReader::AiHttpResponseReader(IAiWebFetchBodySink& sink) : m_sink(&sink) {}

void AiHttpResponseReader::feed(QByteArrayView bytes) {
    if (m_state == State::Done || m_state == State::Failed) {
        return;
    }
    m_pending.append(bytes);
    process();
}

void AiHttpResponseReader::process() {
    // Each step that returns true consumed bytes or moved the state on, so this ends once the
    // pending bytes are used up or the response is over.
    bool progressed = true;
    while (progressed && (m_state == State::Head || m_state == State::Body)) {
        progressed = m_state == State::Head ? processHead() : processBody();
    }
}

void AiHttpResponseReader::finishAtClose() {
    if (m_state == State::Done || m_state == State::Failed) {
        return;
    }
    if (m_state == State::Body && m_framing == Framing::UntilClose) {
        finish();
        return;
    }
    fail(AiWebFetchTransportError::Network,
         m_state == State::Head ? QStringLiteral("the connection closed before the response head")
                                : QStringLiteral("the connection closed before the whole body"));
}

bool AiHttpResponseReader::processHead() {
    const qsizetype end = m_pending.indexOf(kHeadEnd);
    if (end < 0 || end > kAiWebFetchMaxHeadBytes) {
        if (end > kAiWebFetchMaxHeadBytes || m_pending.size() > kAiWebFetchMaxHeadBytes) {
            fail(AiWebFetchTransportError::Malformed,
                 QStringLiteral("the response head is longer than %1 bytes")
                     .arg(kAiWebFetchMaxHeadBytes));
        }
        return false;
    }
    const QByteArray head = m_pending.left(end);
    m_pending.remove(0, end + kHeadEnd.size());
    m_response = AiWebFetchResponse{};
    if (!parseHead(head)) {
        return false;
    }
    const int status = m_response.status;
    if (status >= kHttpInterimMin && status < kAiWebFetchHttpSuccessMin) {
        // An interim answer (103 Early Hints, 100 Continue): the real one follows. Nothing here
        // asks to switch protocols, so a 101 is refused.
        if (status == kHttpSwitchingProtocols ||
            ++m_interim_responses > kAiWebFetchMaxInterimResponses) {
            fail(AiWebFetchTransportError::Malformed,
                 QStringLiteral("unexpected interim response %1").arg(status));
            return false;
        }
        return true;
    }
    return startBody();
}

bool AiHttpResponseReader::parseHead(QByteArrayView head) {
    static const QRegularExpression kStatusLine(QStringLiteral("^HTTP/1\\.\\d (\\d{3})(?: .*)?$"));
    const std::optional<QList<QByteArrayView>> lines = headLines(head);
    const QRegularExpressionMatch status_line =
        lines ? kStatusLine.match(QString::fromLatin1(lines->constFirst()))
              : QRegularExpressionMatch();
    if (!lines || !status_line.hasMatch()) {
        fail(AiWebFetchTransportError::Malformed, QStringLiteral("no HTTP/1.x status line"));
        return false;
    }
    m_response.status = status_line.captured(1).toInt();
    return std::ranges::all_of(lines->sliced(1),
                               [this](QByteArrayView line) { return parseHeaderLine(line); });
}

bool AiHttpResponseReader::parseHeaderLine(QByteArrayView line) {
    const qsizetype colon = line.indexOf(':');
    const QByteArrayView name = colon > 0 ? line.first(colon) : QByteArrayView();
    // A folded line (leading space) or a name with spaces or other non-token characters is
    // refused: two readers could split such a head differently.
    if (name.isEmpty() || !std::ranges::all_of(name, isTokenCharacter)) {
        fail(AiWebFetchTransportError::Malformed,
             QStringLiteral("a header line is not name: value"));
        return false;
    }
    const QByteArray key = name.toByteArray().toLower();
    const QByteArray value = line.sliced(colon + 1).toByteArray().trimmed();
    const auto existing = m_response.headers.find(key);
    if (existing == m_response.headers.end()) {
        m_response.headers.insert(key, value);
    } else {
        existing.value() += ", " + value;
    }
    return true;
}

bool AiHttpResponseReader::startBody() {
    const int status = m_response.status;
    if (status < kAiWebFetchHttpSuccessMin || status > kAiWebFetchHttpSuccessMax ||
        status == kHttpNoContent) {
        finish();  // a redirect's or an error's body is never read
        return true;
    }
    const std::optional<Framing> framing = framingOf();
    if (!framing) {
        return false;
    }
    if (const std::expected<void, QString> began = m_sink->begin(m_response); !began) {
        fail(AiWebFetchTransportError::Refused, began.error());
        return false;
    }
    m_framing = *framing;
    m_state = State::Body;
    if (m_framing == Framing::Length && m_remaining == 0) {
        finish();
    }
    return true;
}

std::optional<AiHttpResponseReader::Framing> AiHttpResponseReader::framingOf() {
    const QByteArray transfer = m_response.headers.value("transfer-encoding").trimmed().toLower();
    if (!transfer.isEmpty()) {
        if (transfer != "chunked") {
            fail(AiWebFetchTransportError::Malformed,
                 QStringLiteral("a transfer coding other than chunked"));
            return std::nullopt;
        }
        return Framing::Chunked;
    }
    if (!m_response.headers.contains("content-length")) {
        return Framing::UntilClose;
    }
    const std::optional<qint64> length =
        contentLengthOf(m_response.headers.value("content-length"));
    if (!length) {
        fail(AiWebFetchTransportError::Malformed,
             QStringLiteral("Content-Length is not one number"));
        return std::nullopt;
    }
    m_remaining = *length;
    return Framing::Length;
}

bool AiHttpResponseReader::processBody() {
    if (m_framing == Framing::Chunked) {
        return processChunked();
    }
    if (m_pending.isEmpty()) {
        return false;
    }
    if (m_framing == Framing::UntilClose) {
        const bool appended = appendBody(m_pending);
        m_pending.clear();
        return appended;
    }
    const auto take = static_cast<qsizetype>(std::min<qint64>(m_remaining, m_pending.size()));
    if (!appendBody(QByteArrayView(m_pending).first(take))) {
        return false;
    }
    m_pending.remove(0, take);
    m_remaining -= take;
    if (m_remaining == 0) {
        finish();  // bytes after the declared length are not this response's
    }
    return true;
}

bool AiHttpResponseReader::processChunked() {
    switch (m_chunk_phase) {
    case ChunkPhase::Size:
        return processChunkSize();
    case ChunkPhase::Data:
        return processChunkData();
    case ChunkPhase::DataEnd:
        return processChunkDataEnd();
    case ChunkPhase::Trailers:
        break;
    }
    return processTrailers();
}

bool AiHttpResponseReader::processChunkSize() {
    const qsizetype end = m_pending.indexOf(kLineEnd);
    if (end < 0 || end > kAiWebFetchMaxChunkLineBytes) {
        if (end > kAiWebFetchMaxChunkLineBytes || m_pending.size() > kAiWebFetchMaxChunkLineBytes) {
            fail(AiWebFetchTransportError::Malformed,
                 QStringLiteral("a chunk-size line is too long"));
        }
        return false;
    }
    const std::optional<qint64> chunk_size = chunkSizeOf(QByteArrayView(m_pending).first(end));
    if (!chunk_size) {
        fail(AiWebFetchTransportError::Malformed,
             QStringLiteral("a chunk size is not hexadecimal"));
        return false;
    }
    const qint64 size = *chunk_size;
    m_pending.remove(0, end + kLineEnd.size());
    if (size == 0) {
        m_chunk_phase = ChunkPhase::Trailers;
        return true;
    }
    m_remaining = size;
    m_chunk_phase = ChunkPhase::Data;
    return true;
}

bool AiHttpResponseReader::processChunkData() {
    if (m_pending.isEmpty()) {
        return false;
    }
    const auto take = static_cast<qsizetype>(std::min<qint64>(m_remaining, m_pending.size()));
    if (!appendBody(QByteArrayView(m_pending).first(take))) {
        return false;
    }
    m_pending.remove(0, take);
    m_remaining -= take;
    if (m_remaining == 0) {
        m_chunk_phase = ChunkPhase::DataEnd;
    }
    return true;
}

bool AiHttpResponseReader::processChunkDataEnd() {
    if (m_pending.size() < kLineEnd.size()) {
        return false;
    }
    if (!m_pending.startsWith(kLineEnd)) {
        fail(AiWebFetchTransportError::Malformed, QStringLiteral("a chunk does not end with CRLF"));
        return false;
    }
    m_pending.remove(0, kLineEnd.size());
    m_chunk_phase = ChunkPhase::Size;
    return true;
}

bool AiHttpResponseReader::processTrailers() {
    const qsizetype end = m_pending.indexOf(kLineEnd);
    if (end < 0) {
        if (m_trailer_bytes + m_pending.size() > kAiWebFetchMaxHeadBytes) {
            fail(AiWebFetchTransportError::Malformed, QStringLiteral("the trailers are too long"));
        }
        return false;
    }
    m_pending.remove(0, end + kLineEnd.size());
    m_trailer_bytes += end + kLineEnd.size();
    if (m_trailer_bytes > kAiWebFetchMaxHeadBytes) {
        fail(AiWebFetchTransportError::Malformed, QStringLiteral("the trailers are too long"));
        return false;
    }
    if (end == 0) {
        finish();  // trailer fields are not read: nothing here needs them
    }
    return true;
}

bool AiHttpResponseReader::appendBody(QByteArrayView bytes) {
    if (const std::expected<void, QString> written = m_sink->write(bytes); !written) {
        fail(AiWebFetchTransportError::Refused, written.error());
        return false;
    }
    return true;
}

void AiHttpResponseReader::fail(AiWebFetchTransportError error, const QString& detail) {
    m_state = State::Failed;
    m_failure = error;
    m_failure_detail = detail;
    m_pending.clear();
}

void AiHttpResponseReader::finish() {
    m_state = State::Done;
    m_pending.clear();
}

// ======================================================================================
// The request
// ======================================================================================

QByteArray aiWebFetchRequestBytes(const AiWebFetchTarget& target) {
    QByteArray path =
        target.url.toEncoded(QUrl::RemoveScheme | QUrl::RemoveAuthority | QUrl::RemoveFragment);
    // "https://host" and "https://host?q" send the root path.
    if (!path.startsWith('/')) {
        path.prepend('/');
    }
    QByteArray host = target.host.contains(u':') ? "[" + target.host.toLatin1() + "]"
                                                 : target.host.toLatin1();
    if (target.port != kAiWebFetchDefaultPort) {
        host += ":" + QByteArray::number(target.port);
    }
    QByteArray request = "GET " + path + " HTTP/1.1\r\nHost: " + host +
                         "\r\nUser-Agent: " + kUserAgent.toByteArray() + "\r\n";
    if (!target.accept.isEmpty()) {
        request += "Accept: " + target.accept + "\r\n";
    }
    if (!target.accept_encoding.isEmpty()) {
        request += "Accept-Encoding: " + target.accept_encoding + "\r\n";
    }
    return request + "Connection: close\r\n\r\n";
}

namespace {

// ======================================================================================
// The pinned exchange, on the hosted job's thread
// ======================================================================================

/// The caller's sink, reached only through the hosted job's gate: once the caller stops waiting
/// (an abandoned job) the gate is closed and the job never reaches the sink again.
class GatedSink final : public IAiWebFetchBodySink {
public:
    GatedSink(IAiWebFetchBodySink& inner, std::shared_ptr<sak::HostedJobGate> gate)
        : m_inner(&inner), m_gate(std::move(gate)) {}

    [[nodiscard]] std::expected<void, QString> begin(const AiWebFetchResponse& head) override {
        std::expected<void, QString> answer = closedAnswer();
        m_gate->run([this, &answer, &head] { answer = m_inner->begin(head); });
        return answer;
    }

    [[nodiscard]] std::expected<void, QString> write(QByteArrayView bytes) override {
        std::expected<void, QString> answer = closedAnswer();
        m_gate->run([this, &answer, bytes] { answer = m_inner->write(bytes); });
        return answer;
    }

private:
    static std::expected<void, QString> closedAnswer() {
        return std::unexpected(QStringLiteral("the caller stopped waiting for this answer"));
    }

    IAiWebFetchBodySink* m_inner{nullptr};
    std::shared_ptr<sak::HostedJobGate> m_gate;
};

/// What the exchange writes for the caller; read only after the job said it is done.
struct ExchangeState {
    ExchangeState(IAiWebFetchBodySink& sink, std::shared_ptr<sak::HostedJobGate> gate)
        : gated(sink, std::move(gate)), reader(gated) {}

    GatedSink gated;
    AiHttpResponseReader reader;
    std::optional<AiWebFetchTransportFailure> failure;
};

struct ExchangeSetup {
    AiWebFetchTarget target;
    QByteArray request;
    int timeout_ms{0};
    int connect_ms{0};
    std::function<bool()> cancelled;
    std::shared_ptr<ExchangeState> state;
};

/// One connection's life: every object it touches lives on the job's thread.
class Exchange {
public:
    Exchange(ExchangeSetup setup, sak::HostedJobDone done)
        : m_setup(std::move(setup)), m_done(std::move(done)) {}

    void start(QObject* context, const std::shared_ptr<Exchange>& self);

private:
    void makeSocket(QObject* context);
    void makeTimers(QObject* context, const std::shared_ptr<Exchange>& self);
    void wireSocket(const std::shared_ptr<Exchange>& self);
    void onEncrypted();
    void onReadyRead();
    void onDisconnected();
    void onError(QAbstractSocket::SocketError error);
    void settleFromReader();
    void end(std::optional<AiWebFetchTransportFailure> outcome);
    [[nodiscard]] AiWebFetchTransportFailure failure(AiWebFetchTransportError error,
                                                     const QString& detail) const;

    ExchangeSetup m_setup;
    sak::HostedJobDone m_done;
    QSslSocket* m_socket{nullptr};
    QTimer* m_deadline{nullptr};
    QTimer* m_connect_deadline{nullptr};
    QTimer* m_poll{nullptr};
    bool m_connected{false};
    bool m_ended{false};
    QString m_tls_detail;
};

void Exchange::start(QObject* context, const std::shared_ptr<Exchange>& self) {
    makeSocket(context);
    makeTimers(context, self);
    wireSocket(self);
    // The checked address itself, so Qt looks nothing up; the page's name is the TLS peer name,
    // which TLS sends as SNI and verifies the certificate against.
    m_socket->connectToHostEncrypted(m_setup.target.address.toString(),
                                     m_setup.target.port,
                                     m_setup.target.host,
                                     QIODevice::ReadWrite,
                                     m_setup.target.address.protocol());
}

void Exchange::makeSocket(QObject* context) {
    m_socket = new QSslSocket(context);
    // A proxy would connect wherever it resolves the name: straight to the checked address.
    m_socket->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    m_socket->setReadBufferSize(kSocketReadBufferBytes);
    QSslConfiguration configuration = m_socket->sslConfiguration();
    configuration.setPeerVerifyMode(QSslSocket::VerifyPeer);
    // HTTP/1.1 only: the response reader speaks nothing else (Qt names this protocol
    // QSslConfiguration::NextProtocolHttp1_1).
    configuration.setAllowedNextProtocols({QByteArray(QSslConfiguration::NextProtocolHttp1_1)});
    m_socket->setSslConfiguration(configuration);
}

void Exchange::makeTimers(QObject* context, const std::shared_ptr<Exchange>& self) {
    m_deadline = new QTimer(context);
    m_deadline->setSingleShot(true);
    QObject::connect(m_deadline, &QTimer::timeout, context, [self] {
        self->end(self->failure(AiWebFetchTransportError::Timeout,
                                QStringLiteral("no complete answer within the time left")));
    });
    m_connect_deadline = new QTimer(context);
    m_connect_deadline->setSingleShot(true);
    QObject::connect(m_connect_deadline, &QTimer::timeout, context, [self] {
        self->end(self->failure(AiWebFetchTransportError::Timeout,
                                QStringLiteral("no TLS connection within %1 seconds")
                                    .arg(self->m_setup.connect_ms / kMillisecondsPerSecond)));
    });
    m_poll = new QTimer(context);
    QObject::connect(m_poll, &QTimer::timeout, context, [self] {
        if (self->m_setup.cancelled && self->m_setup.cancelled()) {
            self->end(self->failure(AiWebFetchTransportError::Cancelled,
                                    QStringLiteral("the turn was stopped during the exchange")));
        }
    });
    m_deadline->start(m_setup.timeout_ms);
    m_connect_deadline->start(m_setup.connect_ms);
    m_poll->start(kCancelPollMs);
}

void Exchange::wireSocket(const std::shared_ptr<Exchange>& self) {
    QObject::connect(m_socket, &QSslSocket::encrypted, m_socket, [self] { self->onEncrypted(); });
    QObject::connect(
        m_socket, &QSslSocket::sslErrors, m_socket, [self](const QList<QSslError>& errors) {
            // Never ignored: the handshake fails on them. Their words name no certificate.
            QStringList shown;
            for (const QSslError& error : errors) {
                shown.append(error.errorString());
            }
            self->m_tls_detail = shown.join(QStringLiteral("; "));
        });
    QObject::connect(m_socket, &QIODevice::readyRead, m_socket, [self] { self->onReadyRead(); });
    QObject::connect(m_socket, &QAbstractSocket::disconnected, m_socket, [self] {
        self->onDisconnected();
    });
    QObject::connect(m_socket,
                     &QAbstractSocket::errorOccurred,
                     m_socket,
                     [self](QAbstractSocket::SocketError error) { self->onError(error); });
}

void Exchange::onEncrypted() {
    m_connected = true;
    m_connect_deadline->stop();
    if (m_socket->write(m_setup.request) != m_setup.request.size()) {
        end(failure(AiWebFetchTransportError::Network, QStringLiteral("the request was not sent")));
    }
}

void Exchange::onReadyRead() {
    if (!m_connected) {
        return;
    }
    m_setup.state->reader.feed(m_socket->readAll());
    settleFromReader();
}

void Exchange::onDisconnected() {
    if (!m_connected) {
        end(failure(AiWebFetchTransportError::Unreachable,
                    QStringLiteral("the connection closed before TLS was set up")));
        return;
    }
    m_setup.state->reader.feed(m_socket->readAll());
    m_setup.state->reader.finishAtClose();
    settleFromReader();
}

void Exchange::onError(QAbstractSocket::SocketError error) {
    if (error == QAbstractSocket::RemoteHostClosedError && m_connected) {
        return;  // disconnected follows and reads what arrived
    }
    if (error == QAbstractSocket::SslHandshakeFailedError) {
        end(failure(m_tls_detail.isEmpty() ? AiWebFetchTransportError::Network
                                           : AiWebFetchTransportError::Certificate,
                    m_tls_detail.isEmpty() ? m_socket->errorString() : m_tls_detail));
        return;
    }
    end(failure(m_connected ? AiWebFetchTransportError::Network
                            : AiWebFetchTransportError::Unreachable,
                m_socket->errorString()));
}

void Exchange::settleFromReader() {
    const AiHttpResponseReader& reader = m_setup.state->reader;
    if (reader.state() == AiHttpResponseReader::State::Done) {
        end(std::nullopt);
    } else if (reader.state() == AiHttpResponseReader::State::Failed) {
        end(failure(reader.failure(), reader.failureDetail()));
    }
}

AiWebFetchTransportFailure Exchange::failure(AiWebFetchTransportError error,
                                             const QString& detail) const {
    return AiWebFetchTransportFailure{
        .error = error,
        .connected = m_connected,
        .detail = detail.left(kAiWebFetchDetailMaxChars),
    };
}

void Exchange::end(std::optional<AiWebFetchTransportFailure> outcome) {
    if (m_ended) {
        return;
    }
    m_ended = true;
    m_setup.state->failure = std::move(outcome);
    m_deadline->stop();
    m_connect_deadline->stop();
    m_poll->stop();
    QObject::disconnect(m_socket, nullptr, nullptr, nullptr);
    m_socket->abort();
    m_done();
}

/// What the caller says when it stopped waiting on a job (it reads none of the job's state).
AiWebFetchTransportFailure abandonedFailure(const AiWebFetchCallBounds& bounds) {
    const bool stopped = bounds.cancelled && bounds.cancelled();
    return AiWebFetchTransportFailure{
        .error = stopped ? AiWebFetchTransportError::Cancelled : AiWebFetchTransportError::Timeout,
        .connected = false,
        .detail = stopped ? QStringLiteral("the turn was stopped; the connection was left")
                          : QStringLiteral("the connection did not end in time"),
    };
}

struct LookupState {
    QList<QHostAddress> addresses;
    QString error;
};

}  // namespace

std::expected<AiWebFetchResponse, AiWebFetchTransportFailure> AiPinnedHttpsTransport::get(
    const AiWebFetchTarget& target,
    const AiWebFetchCallBounds& bounds,
    IAiWebFetchBodySink& sink) const {
    if (!QSslSocket::supportsSsl()) {
        return std::unexpected(AiWebFetchTransportFailure{
            .error = AiWebFetchTransportError::Network,
            .connected = false,
            .detail = QStringLiteral("this build of Qt has no TLS back end for web_fetch"),
        });
    }
    const int timeout_ms = std::max(bounds.timeout_ms, 1);
    const auto gate = std::make_shared<sak::HostedJobGate>();
    const auto state = std::make_shared<ExchangeState>(sink, gate);
    const ExchangeSetup setup{
        .target = target,
        .request = aiWebFetchRequestBytes(target),
        .timeout_ms = timeout_ms,
        .connect_ms = std::min(timeout_ms, kAiWebFetchConnectAttemptMs),
        .cancelled = bounds.cancelled,
        .state = state,
    };
    const sak::HostedJobEnd end = sak::runHostedJob(
        [setup](QObject* context, const sak::HostedJobDone& done) {
            const auto exchange = std::make_shared<Exchange>(setup, done);
            exchange->start(context, exchange);
        },
        state,
        {
            .budget_ms = sak::hostedJobBudget(timeout_ms, kExchangeOverrunGraceMs),
            .should_cancel = bounds.cancelled,
            .request_stop = nullptr,
            .stop_grace_ms = kExchangeStopGraceMs,
            .what = QStringLiteral("Web fetch from %1 at %2")
                        .arg(target.host, target.address.toString()),
            .gate = gate,
        });
    if (end != sak::HostedJobEnd::Finished) {
        return std::unexpected(abandonedFailure(bounds));
    }
    if (state->failure) {
        return std::unexpected(*state->failure);
    }
    return state->reader.response();
}

std::expected<QList<QHostAddress>, QString> AiSystemWebFetchResolver::resolve(
    const QString& host, const AiWebFetchCallBounds& bounds) const {
    const auto state = std::make_shared<LookupState>();
    const sak::HostedJobEnd end = sak::runHostedJob(
        [state, host](QObject* context, const sak::HostedJobDone& done) {
            QHostInfo::lookupHost(host, context, [state, done](const QHostInfo& info) {
                state->addresses = info.addresses();
                state->error = info.error() == QHostInfo::NoError ? QString() : info.errorString();
                done();
            });
        },
        state,
        {
            .budget_ms = std::max(bounds.timeout_ms, 1),
            .should_cancel = bounds.cancelled,
            .request_stop = nullptr,
            .stop_grace_ms = kLookupStopGraceMs,
            .what = QStringLiteral("Web fetch lookup of %1").arg(host),
            .gate = nullptr,
        });
    if (end != sak::HostedJobEnd::Finished) {
        return std::unexpected(bounds.cancelled && bounds.cancelled()
                                   ? QStringLiteral("the lookup was stopped")
                                   : QStringLiteral("the lookup did not answer in time"));
    }
    if (!state->error.isEmpty()) {
        return std::unexpected(state->error);
    }
    return state->addresses;
}

AiWebFetchDeps aiSystemWebFetchDeps() {
    return AiWebFetchDeps{
        .resolver = std::make_shared<AiSystemWebFetchResolver>(),
        .transport = std::make_shared<AiPinnedHttpsTransport>(),
        .timeout_ms = kAiWebFetchTimeoutMs,
    };
}

}  // namespace sak::ai
