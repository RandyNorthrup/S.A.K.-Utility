// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_oauth_loopback.cpp
/// @brief The browser sign-ins' loopback half (plan 4.4): the S256 PKCE pair against RFC 7636's
///        own example, and the one-shot callback server on 127.0.0.1 driven by real loopback
///        requests (the test plays the browser): the code released only to the exact path with
///        this sign-in's state, one request taken and every other connection dropped, an
///        oversize request, other methods and repeated parameters refused, a vendor's error quoted
///        only as a short token, the deadline, close() silent, the fixed page with no script, and
///        the server closed on every path.

#include "sak/ai/ai_oauth_loopback.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QtTest/QtTest>

#include <array>
#include <memory>
#include <optional>
#include <utility>

using sak::ai::OAuthCallback;
using sak::ai::OAuthLoopbackServer;

namespace {

constexpr int kWaitMs = 5000;
/// After a late probe ends: long enough for a server that wrongly still listened to signal.
constexpr int kLateSignalMs = 100;
const QString kState = QStringLiteral("state-0123456789abcdef");
const QString kPath = QStringLiteral("/auth/callback");

/// What a browser request got back.
struct BrowserVisit {
    QByteArray answer;
    bool refused{false};
    bool closed{false};
    /// Neither closed nor refused within kWaitMs: the probe ended by its own limit.
    bool timed_out{false};
};

/// The outcome the server emitted, if any.
struct Outcome {
    std::optional<OAuthCallback> callback;
    std::optional<QString> failure;
    int signals_seen{0};
};

void watch(OAuthLoopbackServer& server, Outcome& outcome) {
    QObject::connect(&server,
                     &OAuthLoopbackServer::callbackReceived,
                     &server,
                     [&outcome](const OAuthCallback& callback) {
                         outcome.callback = callback;
                         ++outcome.signals_seen;
                     });
    QObject::connect(
        &server, &OAuthLoopbackServer::failed, &server, [&outcome](const QString& reason) {
            outcome.failure = reason;
            ++outcome.signals_seen;
        });
}

/// One socket playing the browser: connects, sends @p request once connected (nothing when it
/// is empty: an idle connection), collects the answer.
class Browser {
public:
    explicit Browser(quint16 port, QByteArray request) : m_request(std::move(request)) {
        QObject::connect(&m_socket, &QTcpSocket::connected, &m_socket, [this] {
            if (!m_request.isEmpty()) {
                m_socket.write(m_request);
            }
        });
        QObject::connect(&m_socket, &QTcpSocket::readyRead, &m_socket, [this] {
            m_visit.answer += m_socket.readAll();
        });
        QObject::connect(&m_socket, &QTcpSocket::disconnected, &m_socket, [this] {
            m_visit.closed = true;
        });
        QObject::connect(&m_socket,
                         &QTcpSocket::errorOccurred,
                         &m_socket,
                         [this](QAbstractSocket::SocketError error) {
                             if (error == QAbstractSocket::ConnectionRefusedError) {
                                 m_visit.refused = true;
                             }
                             if (error == QAbstractSocket::RemoteHostClosedError) {
                                 m_visit.closed = true;
                             }
                         });
        m_socket.connectToHost(QHostAddress(QHostAddress::LocalHost), port);
    }
    [[nodiscard]] bool connected() const {
        return m_socket.state() == QAbstractSocket::ConnectedState;
    }
    /// Waits until the server answered and closed, or refused, at most kWaitMs; a wait that ends
    /// by that limit is marked timed_out, never mistaken for either.
    const BrowserVisit& finish() {
        QElapsedTimer timer;
        timer.start();
        while (!m_visit.closed && !m_visit.refused && timer.elapsed() < kWaitMs) {
            QTest::qWait(10);
        }
        m_visit.answer += m_socket.readAll();
        m_visit.timed_out = !m_visit.closed && !m_visit.refused;
        return m_visit;
    }

private:
    QTcpSocket m_socket;
    QByteArray m_request;
    BrowserVisit m_visit;
};

QByteArray get(const QString& target) {
    return "GET " + target.toLatin1() + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
}

QString callbackTarget(const QString& state, const QString& code = QStringLiteral("the-code")) {
    return kPath + QStringLiteral("?code=") + code + QStringLiteral("&state=") + state;
}

void waitForOutcome(const Outcome& outcome) {
    QTRY_VERIFY_WITH_TIMEOUT(outcome.signals_seen > 0, kWaitMs);
}

/// The server is closed, by its own state: not listening, its port cleared, and a callback sent
/// to its old port afterwards reaches nothing of it (no further signal). Whether the OS refuses
/// that connection is not this test's to decide: under parallel tests another process may bind
/// the just-freed port first, and Windows reports a refusal only after its SYN retries.
void verifyClosed(const OAuthLoopbackServer& server, quint16 port, const Outcome& outcome) {
    QVERIFY(!server.isListening());
    QCOMPARE(server.port(), quint16{0});
    const int seen = outcome.signals_seen;
    Browser late(port, get(callbackTarget(kState)));
    const BrowserVisit& visit = late.finish();
    QVERIFY2(visit.refused || visit.closed || visit.timed_out, "the late probe never ended");
    QTest::qWait(kLateSignalMs);  // a closed server that still answered would signal by now
    QVERIFY2(outcome.signals_seen == seen, "the closed sign-in server took a late callback");
}

}  // namespace

class AiOAuthLoopbackTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void pkceMatchesRfc7636AppendixB();
    void freshPairsAreRandomAndWellFormed();
    void theCallbackReleasesItsCodeAndCloses();
    void aWrongStateEndsTheSignIn();
    void aWrongPathEndsTheSignIn();
    void onlyTheFirstRequestIsTaken();
    void anOversizeRequestEndsTheSignIn();
    void otherMethodsAndRepeatedParametersAreRefused();
    void aVendorErrorIsQuotedOnlyAsAToken();
    void theDeadlineEndsTheSignIn();
    void closeEndsTheSignInSilently();
    void startIsRefusedWhileOpenOrWithoutAState();
};

void AiOAuthLoopbackTests::pkceMatchesRfc7636AppendixB() {
    // RFC 7636 appendix B: these 32 octets, their verifier and its S256 challenge.
    constexpr std::array<unsigned char, 32> kOctets{116, 24,  223, 180, 151, 153, 224, 37,
                                                    79,  250, 96,  125, 216, 173, 187, 186,
                                                    22,  212, 37,  77,  105, 214, 191, 240,
                                                    91,  88,  5,   88,  83,  132, 141, 121};
    const QByteArray octets(reinterpret_cast<const char*>(kOctets.data()),
                            static_cast<qsizetype>(kOctets.size()));
    const sak::ai::PkcePair pair = sak::ai::pkcePairFrom(octets, QByteArray(16, '\x01'));
    QCOMPARE(pair.verifier, QStringLiteral("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"));
    QCOMPARE(pair.challenge, QStringLiteral("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));
    QCOMPARE(sak::ai::pkceChallenge(pair.verifier), pair.challenge);
}

void AiOAuthLoopbackTests::freshPairsAreRandomAndWellFormed() {
    const sak::ai::PkcePair first = sak::ai::createPkcePair();
    const sak::ai::PkcePair second = sak::ai::createPkcePair();
    static const QRegularExpression kVerifier(QStringLiteral("^[A-Za-z0-9_-]{43}$"));
    static const QRegularExpression kStateForm(QStringLiteral("^[A-Za-z0-9_-]{22}$"));
    QVERIFY(kVerifier.match(first.verifier).hasMatch());
    QVERIFY(kStateForm.match(first.state).hasMatch());
    QCOMPARE(first.challenge, sak::ai::pkceChallenge(first.verifier));
    QVERIFY(first.verifier != second.verifier);
    QVERIFY(first.state != second.state);
}

void AiOAuthLoopbackTests::theCallbackReleasesItsCodeAndCloses() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    const auto redirect = server.start(kState, kPath);
    QVERIFY2(redirect.has_value(), redirect.has_value() ? "" : qPrintable(redirect.error()));
    const quint16 port = server.port();
    QVERIFY(port != 0);
    QCOMPARE(*redirect, QStringLiteral("http://127.0.0.1:%1/auth/callback").arg(port));
    Browser browser(port, get(callbackTarget(kState) + QStringLiteral("&scope=a%20b")));
    const BrowserVisit& visit = browser.finish();
    waitForOutcome(outcome);
    QVERIFY(outcome.callback.has_value());
    QVERIFY(!outcome.failure.has_value());
    QCOMPARE(outcome.callback->code, QStringLiteral("the-code"));
    QCOMPARE(outcome.callback->params.value(QStringLiteral("scope")), QStringLiteral("a b"));
    QVERIFY(visit.answer.startsWith("HTTP/1.1 200 OK\r\n"));
    QVERIFY(visit.answer.contains("Content-Security-Policy: default-src 'none'\r\n"));
    QVERIFY(visit.answer.contains("Sign-in finished."));
    QVERIFY(!visit.answer.toLower().contains("<script"));
    verifyClosed(server, port, outcome);
    QCOMPARE(outcome.signals_seen, 1);
}

void AiOAuthLoopbackTests::aWrongStateEndsTheSignIn() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    QVERIFY(server.start(kState, kPath).has_value());
    const quint16 port = server.port();
    Browser browser(port, get(callbackTarget(QStringLiteral("someone-elses-state"))));
    const BrowserVisit& visit = browser.finish();
    waitForOutcome(outcome);
    QVERIFY(!outcome.callback.has_value());
    QCOMPARE(outcome.failure.value_or(QString()),
             QStringLiteral("The sign-in callback was not for this sign-in"));
    QVERIFY(visit.answer.startsWith("HTTP/1.1 400 "));
    QVERIFY(!visit.answer.contains("Sign-in finished."));
    verifyClosed(server, port, outcome);
}

void AiOAuthLoopbackTests::aWrongPathEndsTheSignIn() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    QVERIFY(server.start(kState, kPath).has_value());
    const quint16 port = server.port();
    Browser browser(port, get(QStringLiteral("/auth/callback/extra?code=c&state=") + kState));
    const BrowserVisit& visit = browser.finish();
    waitForOutcome(outcome);
    QVERIFY(!outcome.callback.has_value());
    QCOMPARE(outcome.failure.value_or(QString()),
             QStringLiteral("The sign-in callback came to the wrong address"));
    QVERIFY(visit.answer.startsWith("HTTP/1.1 404 "));
    verifyClosed(server, port, outcome);
}

void AiOAuthLoopbackTests::onlyTheFirstRequestIsTaken() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    QVERIFY(server.start(kState, kPath).has_value());
    const quint16 port = server.port();
    // A spare connection a browser opened and never used, then the callback on another one.
    Browser idle(port, QByteArray());
    QTRY_VERIFY_WITH_TIMEOUT(idle.connected(), kWaitMs);
    Browser browser(port, get(callbackTarget(kState)));
    QVERIFY(browser.finish().answer.startsWith("HTTP/1.1 200 OK"));
    waitForOutcome(outcome);
    QVERIFY(outcome.callback.has_value());
    // The spare connection is dropped unanswered, and a second request finds nothing listening.
    const BrowserVisit& spare = idle.finish();
    QVERIFY(spare.closed);
    QVERIFY(spare.answer.isEmpty());
    verifyClosed(server, port, outcome);
    QCOMPARE(outcome.signals_seen, 1);
}

void AiOAuthLoopbackTests::anOversizeRequestEndsTheSignIn() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    QVERIFY(server.start(kState, kPath).has_value());
    const quint16 port = server.port();
    // A well-formed callback, but its headers run past 8 KiB.
    QByteArray request = "GET " + callbackTarget(kState).toLatin1() +
                         " HTTP/1.1\r\nX-Pad: " + QByteArray(9000, 'p') + "\r\n\r\n";
    Browser browser(port, request);
    const BrowserVisit& visit = browser.finish();
    waitForOutcome(outcome);
    QVERIFY(!outcome.callback.has_value());
    QCOMPARE(outcome.failure.value_or(QString()),
             QStringLiteral("The sign-in callback was larger than 8192 bytes"));
    QVERIFY(visit.answer.startsWith("HTTP/1.1 431 "));
    verifyClosed(server, port, outcome);
}

void AiOAuthLoopbackTests::otherMethodsAndRepeatedParametersAreRefused() {
    {
        OAuthLoopbackServer server;
        Outcome outcome;
        watch(server, outcome);
        QVERIFY(server.start(kState, kPath).has_value());
        const quint16 port = server.port();
        Browser browser(port,
                        "POST " + callbackTarget(kState).toLatin1() +
                            " HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
        QVERIFY(browser.finish().answer.startsWith("HTTP/1.1 405 "));
        waitForOutcome(outcome);
        QCOMPARE(outcome.failure.value_or(QString()),
                 QStringLiteral("The sign-in callback was not a GET request"));
        verifyClosed(server, port, outcome);
    }
    {
        OAuthLoopbackServer server;
        Outcome outcome;
        watch(server, outcome);
        QVERIFY(server.start(kState, kPath).has_value());
        const quint16 port = server.port();
        Browser browser(port, get(callbackTarget(kState) + QStringLiteral("&code=second")));
        QVERIFY(browser.finish().answer.startsWith("HTTP/1.1 400 "));
        waitForOutcome(outcome);
        QVERIFY(!outcome.callback.has_value());
        QCOMPARE(outcome.failure.value_or(QString()),
                 QStringLiteral("The sign-in callback carried a parameter twice"));
        verifyClosed(server, port, outcome);
    }
}

void AiOAuthLoopbackTests::aVendorErrorIsQuotedOnlyAsAToken() {
    const auto refusalFor = [](const QString& error) {
        OAuthLoopbackServer server;
        Outcome outcome;
        watch(server, outcome);
        if (!server.start(kState, kPath)) {
            return QString();
        }
        Browser browser(server.port(),
                        get(kPath + QStringLiteral("?error=") + error + QStringLiteral("&state=") +
                            kState));
        browser.finish();
        QElapsedTimer timer;
        timer.start();
        while (outcome.signals_seen == 0 && timer.elapsed() < kWaitMs) {
            QTest::qWait(10);
        }
        return outcome.failure.value_or(QString());
    };
    QCOMPARE(refusalFor(QStringLiteral("access_denied")),
             QStringLiteral("The sign-in was refused (access_denied)"));
    QCOMPARE(refusalFor(QStringLiteral("%3Cb%3Eclick%20here%3C%2Fb%3E")),
             QStringLiteral("The sign-in was refused"));
}

void AiOAuthLoopbackTests::theDeadlineEndsTheSignIn() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    QVERIFY(server.start(kState, kPath, 200).has_value());
    const quint16 port = server.port();
    waitForOutcome(outcome);
    QCOMPARE(outcome.failure.value_or(QString()),
             QStringLiteral("The sign-in timed out waiting for the browser"));
    verifyClosed(server, port, outcome);
}

void AiOAuthLoopbackTests::closeEndsTheSignInSilently() {
    OAuthLoopbackServer server;
    Outcome outcome;
    watch(server, outcome);
    QVERIFY(server.start(kState, kPath, 200).has_value());
    const quint16 port = server.port();
    server.close();
    QTest::qWait(400);  // past the deadline it had
    QCOMPARE(outcome.signals_seen, 0);
    verifyClosed(server, port, outcome);
}

void AiOAuthLoopbackTests::startIsRefusedWhileOpenOrWithoutAState() {
    OAuthLoopbackServer server;
    QVERIFY(!server.start(QString(), kPath).has_value());
    QVERIFY(!server.start(kState, QStringLiteral("auth/callback")).has_value());
    QVERIFY(!server.isListening());
    QVERIFY(server.start(kState, kPath).has_value());
    const auto again = server.start(kState, kPath);
    QVERIFY(!again.has_value());
    QCOMPARE(again.error(), QStringLiteral("A sign-in is already waiting for its callback"));
    server.close();
}

QTEST_GUILESS_MAIN(AiOAuthLoopbackTests)
#include "test_ai_oauth_loopback.moc"
