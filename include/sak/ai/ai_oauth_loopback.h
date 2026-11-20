// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_oauth_loopback.h
/// @brief One browser sign-in's PKCE secrets, and its one-shot callback server on 127.0.0.1.
///
/// The loopback half of the browser sign-ins (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.4: Sign in
/// with ChatGPT, OpenRouter). The vendor's page sends the browser back to
/// http://127.0.0.1:<port><path>?code=...&state=..., and this server takes that one request:
///
///  - It listens on 127.0.0.1 only, at a port the system picks, and only from start() until the
///    sign-in ends: the first complete request, the deadline, or close().
///  - It takes ONE request. The first connection to send a complete request line and headers is
///    the callback, whatever it carries; every other connection is dropped unanswered, and the
///    listener is closed before anything is emitted. A request over kOAuthLoopbackMaxRequestBytes
///    before its headers end ends the sign-in too.
///  - The request must be a GET to the exact path, carry each parameter once, and carry this
///    sign-in's state; a vendor's error answer, a missing code, a wrong path or a wrong state ends
///    the sign-in with a plain reason (a vendor's error code is quoted only when it is a short
///    token: nothing a page can write reaches the dialog as text).
///  - The answer is a fixed page with no script (Content-Security-Policy default-src 'none').
///  - After kOAuthLoopbackDeadlineMs (OpenRouter's code expires after 10 minutes, plan 3.1) the
///    sign-in ends.
///
/// The PKCE pair is S256 (RFC 7636): a 32-byte random verifier and a 16-byte random state, both
/// base64url without padding, from the system's cryptographic random source. The structure is a
/// port of prior research's PKCE helper and OAuth loopback (MIT, same owner).

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTimer>

#include <expected>

class QTcpSocket;

namespace sak::ai {

/// How long a browser sign-in waits for its callback.
inline constexpr int kOAuthLoopbackDeadlineMs = 10 * 60 * 1000;
/// The most a callback's request line and headers may take.
inline constexpr qsizetype kOAuthLoopbackMaxRequestBytes = qsizetype{8} * 1024;
/// RFC 7636's verifier: 32 random bytes are 43 base64url characters (its minimum).
inline constexpr int kPkceVerifierBytes = 32;
inline constexpr int kPkceStateBytes = 16;

/// One sign-in's secrets: the verifier the code exchange sends, its S256 challenge the authorize
/// address carries, and the state the callback must bring back.
struct PkcePair {
    QString verifier;
    QString challenge;
    QString state;
};

/// Base64url without padding (RFC 7636 appendix A).
[[nodiscard]] QString base64UrlNoPadding(const QByteArray& bytes);
/// The S256 challenge of @p verifier: base64url(SHA-256(ASCII verifier)).
[[nodiscard]] QString pkceChallenge(const QString& verifier);
/// The pair made from the given random bytes (the tests' fixed inputs; createPkcePair's own).
[[nodiscard]] PkcePair pkcePairFrom(const QByteArray& verifier_bytes,
                                    const QByteArray& state_bytes);
/// A fresh pair from the system's cryptographic random source.
[[nodiscard]] PkcePair createPkcePair();
/// @p count bytes from the system's cryptographic random source.
[[nodiscard]] QByteArray systemRandomBytes(int count);

/// What the callback carried: the code and every parameter (a sign-in may need more than the
/// code).
struct OAuthCallback {
    QString code;
    QMap<QString, QString> params;
};

class OAuthLoopbackServer : public QObject {
    Q_OBJECT

public:
    explicit OAuthLoopbackServer(QObject* parent = nullptr);
    /// Closes the server; nothing is emitted.
    ~OAuthLoopbackServer() override;
    OAuthLoopbackServer(const OAuthLoopbackServer&) = delete;
    OAuthLoopbackServer& operator=(const OAuthLoopbackServer&) = delete;
    OAuthLoopbackServer(OAuthLoopbackServer&&) = delete;
    OAuthLoopbackServer& operator=(OAuthLoopbackServer&&) = delete;

    /// Listens on 127.0.0.1 for one callback to @p path (which starts with "/") carrying
    /// @p state. Returns the redirect address, http://127.0.0.1:<port><path>. Refused while a
    /// sign-in is open, for an empty state or a path that is not absolute, or when the system
    /// will not let it listen.
    [[nodiscard]] std::expected<QString, QString> start(const QString& state,
                                                        const QString& path,
                                                        int deadline_ms = kOAuthLoopbackDeadlineMs);
    /// Ends the sign-in now (Cancel): the server closes and nothing is emitted.
    void close();
    [[nodiscard]] bool isListening() const;
    /// The port while listening; 0 otherwise.
    [[nodiscard]] quint16 port() const;

Q_SIGNALS:
    /// The callback arrived with this sign-in's state and a code. The server is already closed.
    void callbackReceived(const sak::ai::OAuthCallback& callback);
    /// The sign-in ended without a code; @p reason says why. The server is already closed.
    void failed(const QString& reason);

private:
    void onNewConnection();
    void onReadyRead(QTcpSocket* socket);
    /// The one request: answered, the server closed, then the outcome emitted.
    void handleRequest(QTcpSocket* socket, const QByteArray& head);
    void onDeadline();
    /// Stops listening and drops every connection but @p keep (which is answering).
    void shutDown(const QTcpSocket* keep = nullptr);

    QTcpServer m_server;
    QTimer m_deadline;
    QHash<QTcpSocket*, QByteArray> m_pending;
    QString m_state;
    QString m_path;
    bool m_open{false};
};

}  // namespace sak::ai
