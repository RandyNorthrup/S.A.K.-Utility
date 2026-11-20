// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_oauth_loopback.h"

#include <QCryptographicHash>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

#include <utility>
#include <vector>

namespace sak::ai {
namespace {

constexpr QByteArrayView kHeadEnd("\r\n\r\n");
constexpr int kHttpOk = 200;
/// A request line is "METHOD target HTTP/1.x": three parts, the version last.
constexpr qsizetype kRequestLineParts = 3;
/// QRandomGenerator fills 32-bit words.
constexpr int kRandomWordBytes = 4;
constexpr int kHttpBadRequest = 400;
constexpr int kHttpNotFound = 404;
constexpr int kHttpMethodNotAllowed = 405;
constexpr int kHttpHeadersTooLarge = 431;
/// A vendor's error code is quoted only when it is a short token.
constexpr qsizetype kMaxQuotedErrorChars = 64;

/// The fixed pages: no script, nothing from the request.
constexpr QLatin1StringView kDonePage(
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>S.A.K. Utility</title></head>"
    "<body><p>Sign-in finished. You can close this tab and return to S.A.K. Utility.</p>"
    "</body></html>");
constexpr QLatin1StringView kNotDonePage(
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>S.A.K. Utility</title></head>"
    "<body><p>Sign-in did not finish. Return to S.A.K. Utility to see why.</p></body></html>");

[[nodiscard]] QByteArray statusLine(int status) {
    switch (status) {
    case kHttpOk:
        return QByteArrayLiteral("HTTP/1.1 200 OK");
    case kHttpNotFound:
        return QByteArrayLiteral("HTTP/1.1 404 Not Found");
    case kHttpMethodNotAllowed:
        return QByteArrayLiteral("HTTP/1.1 405 Method Not Allowed");
    case kHttpHeadersTooLarge:
        return QByteArrayLiteral("HTTP/1.1 431 Request Header Fields Too Large");
    default:
        return QByteArrayLiteral("HTTP/1.1 400 Bad Request");
    }
}

/// The whole answer: the fixed page, never cached, no script allowed, the connection closed.
[[nodiscard]] QByteArray answerBytes(int status) {
    const QByteArray page =
        (status == kHttpOk ? QString(kDonePage) : QString(kNotDonePage)).toUtf8();
    QByteArray bytes = statusLine(status);
    bytes +=
        "\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Security-Policy: default-src 'none'\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "Content-Length: ";
    bytes += QByteArray::number(page.size());
    bytes += "\r\n\r\n";
    bytes += page;
    return bytes;
}

/// The HTTP status a refusal is answered with.
struct Refusal {
    int status{kHttpBadRequest};
    QString reason;
};

/// The request line's method and target, or why it has none.
[[nodiscard]] std::expected<std::pair<QByteArray, QByteArray>, Refusal> requestLine(
    const QByteArray& head) {
    const qsizetype line_end = head.indexOf("\r\n");
    const QList<QByteArray> parts = head.left(line_end).split(' ');
    if (parts.size() != kRequestLineParts ||
        !parts.at(kRequestLineParts - 1).startsWith("HTTP/1.")) {
        return std::unexpected(Refusal{
            .status = kHttpBadRequest,
            .reason = QStringLiteral("The sign-in callback was not an HTTP request"),
        });
    }
    return std::pair{parts.at(0), parts.at(1)};
}

/// A vendor's error answer as the reason: its code quoted only when it is a short token.
[[nodiscard]] QString vendorRefusal(const QString& error) {
    static const QRegularExpression kToken(QStringLiteral("^[A-Za-z0-9_.-]+$"));
    if (error.size() <= kMaxQuotedErrorChars && kToken.match(error).hasMatch()) {
        return QStringLiteral("The sign-in was refused (%1)").arg(error);
    }
    return QStringLiteral("The sign-in was refused");
}

/// The callback address's parameters, each once, or why the request is not a GET to @p path.
[[nodiscard]] std::expected<QMap<QString, QString>, Refusal> callbackParams(const QByteArray& head,
                                                                            const QString& path) {
    const auto line = requestLine(head);
    if (!line) {
        return std::unexpected(line.error());
    }
    if (line->first != "GET") {
        return std::unexpected(Refusal{
            .status = kHttpMethodNotAllowed,
            .reason = QStringLiteral("The sign-in callback was not a GET request"),
        });
    }
    const QUrl url(QStringLiteral("http://127.0.0.1") + QString::fromLatin1(line->second),
                   QUrl::StrictMode);
    if (!line->second.startsWith('/') || !url.isValid() || url.path() != path) {
        return std::unexpected(Refusal{
            .status = kHttpNotFound,
            .reason = QStringLiteral("The sign-in callback came to the wrong address"),
        });
    }
    QMap<QString, QString> params;
    for (const auto& item : QUrlQuery(url).queryItems(QUrl::FullyDecoded)) {
        if (params.contains(item.first)) {
            return std::unexpected(Refusal{
                .status = kHttpBadRequest,
                .reason = QStringLiteral("The sign-in callback carried a parameter twice"),
            });
        }
        params.insert(item.first, item.second);
    }
    return params;
}

/// The code, or why the request is not this sign-in's callback (and the status it is answered
/// with).
[[nodiscard]] std::expected<OAuthCallback, Refusal> callbackFrom(const QByteArray& head,
                                                                 const QString& path,
                                                                 const QString& state) {
    auto params = callbackParams(head, path);
    if (!params) {
        return std::unexpected(params.error());
    }
    OAuthCallback callback;
    callback.params = std::move(*params);
    if (callback.params.value(QStringLiteral("state")) != state) {
        return std::unexpected(Refusal{
            .status = kHttpBadRequest,
            .reason = QStringLiteral("The sign-in callback was not for this sign-in"),
        });
    }
    if (callback.params.contains(QStringLiteral("error"))) {
        return std::unexpected(Refusal{
            .status = kHttpBadRequest,
            .reason = vendorRefusal(callback.params.value(QStringLiteral("error"))),
        });
    }
    callback.code = callback.params.value(QStringLiteral("code"));
    if (callback.code.isEmpty()) {
        return std::unexpected(Refusal{
            .status = kHttpBadRequest,
            .reason = QStringLiteral("The sign-in callback carried no code"),
        });
    }
    return callback;
}

}  // namespace

QString base64UrlNoPadding(const QByteArray& bytes) {
    return QString::fromLatin1(
        bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString pkceChallenge(const QString& verifier) {
    return base64UrlNoPadding(
        QCryptographicHash::hash(verifier.toLatin1(), QCryptographicHash::Sha256));
}

PkcePair pkcePairFrom(const QByteArray& verifier_bytes, const QByteArray& state_bytes) {
    PkcePair pair;
    pair.verifier = base64UrlNoPadding(verifier_bytes);
    pair.challenge = pkceChallenge(pair.verifier);
    pair.state = base64UrlNoPadding(state_bytes);
    return pair;
}

QByteArray systemRandomBytes(int count) {
    std::vector<quint32> words(
        static_cast<size_t>((count + kRandomWordBytes - 1) / kRandomWordBytes));
    QRandomGenerator::system()->fillRange(words.data(), static_cast<qsizetype>(words.size()));
    QByteArray bytes(reinterpret_cast<const char*>(words.data()),
                     static_cast<qsizetype>(words.size() * sizeof(quint32)));
    bytes.truncate(count);
    return bytes;
}

PkcePair createPkcePair() {
    return pkcePairFrom(systemRandomBytes(kPkceVerifierBytes), systemRandomBytes(kPkceStateBytes));
}

OAuthLoopbackServer::OAuthLoopbackServer(QObject* parent) : QObject(parent) {
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, &OAuthLoopbackServer::onDeadline);
    connect(&m_server, &QTcpServer::newConnection, this, &OAuthLoopbackServer::onNewConnection);
}

OAuthLoopbackServer::~OAuthLoopbackServer() {
    shutDown();
}

std::expected<QString, QString> OAuthLoopbackServer::start(const QString& state,
                                                           const QString& path,
                                                           int deadline_ms) {
    if (m_open) {
        return std::unexpected(QStringLiteral("A sign-in is already waiting for its callback"));
    }
    if (state.isEmpty() || !path.startsWith(QLatin1Char('/'))) {
        return std::unexpected(QStringLiteral("The sign-in has no state or no callback path"));
    }
    if (!m_server.listen(QHostAddress(QHostAddress::LocalHost), 0)) {
        return std::unexpected(QStringLiteral("The sign-in could not listen on 127.0.0.1: %1")
                                   .arg(m_server.errorString()));
    }
    m_state = state;
    m_path = path;
    m_open = true;
    m_deadline.start(deadline_ms);
    return QStringLiteral("http://127.0.0.1:%1%2").arg(m_server.serverPort()).arg(path);
}

void OAuthLoopbackServer::close() {
    shutDown();
}

bool OAuthLoopbackServer::isListening() const {
    return m_server.isListening();
}

quint16 OAuthLoopbackServer::port() const {
    return m_server.isListening() ? m_server.serverPort() : quint16{0};
}

void OAuthLoopbackServer::onNewConnection() {
    while (QTcpSocket* socket = m_server.nextPendingConnection()) {
        if (!m_open) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        m_pending.insert(socket, QByteArray());
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            if (m_pending.remove(socket)) {
                socket->deleteLater();
            }
        });
    }
}

void OAuthLoopbackServer::onReadyRead(QTcpSocket* socket) {
    const auto pending = m_pending.find(socket);
    if (!m_open || pending == m_pending.end()) {
        return;
    }
    QByteArray& buffer = pending.value();
    buffer += socket->read(kOAuthLoopbackMaxRequestBytes + 1 - buffer.size());
    const qsizetype head_end = buffer.indexOf(kHeadEnd);
    if (head_end >= 0 && head_end + kHeadEnd.size() <= kOAuthLoopbackMaxRequestBytes) {
        handleRequest(socket, buffer.left(head_end + kHeadEnd.size()));
        return;
    }
    if (buffer.size() > kOAuthLoopbackMaxRequestBytes ||
        (head_end >= 0 && head_end + kHeadEnd.size() > kOAuthLoopbackMaxRequestBytes)) {
        shutDown(socket);
        socket->write(answerBytes(kHttpHeadersTooLarge));
        socket->disconnectFromHost();
        Q_EMIT failed(QStringLiteral("The sign-in callback was larger than %1 bytes")
                          .arg(kOAuthLoopbackMaxRequestBytes));
    }
}

void OAuthLoopbackServer::handleRequest(QTcpSocket* socket, const QByteArray& head) {
    const auto callback = callbackFrom(head, m_path, m_state);
    shutDown(socket);
    socket->write(answerBytes(callback ? kHttpOk : callback.error().status));
    socket->disconnectFromHost();
    if (callback) {
        Q_EMIT callbackReceived(*callback);
    } else {
        Q_EMIT failed(callback.error().reason);
    }
}

void OAuthLoopbackServer::onDeadline() {
    if (!m_open) {
        return;
    }
    shutDown();
    Q_EMIT failed(QStringLiteral("The sign-in timed out waiting for the browser"));
}

void OAuthLoopbackServer::shutDown(const QTcpSocket* keep) {
    m_open = false;
    m_deadline.stop();
    m_server.close();
    const auto sockets = m_pending.keys();
    m_pending.clear();
    for (QTcpSocket* socket : sockets) {
        if (socket == keep) {
            // Answering: it closes itself once its answer is written.
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            continue;
        }
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}

}  // namespace sak::ai
