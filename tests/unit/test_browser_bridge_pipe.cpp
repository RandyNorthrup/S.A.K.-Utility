// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_bridge_pipe.h"
#include "sak/win32mcp/browser_bridge_security.h"
#include "sak/win32mcp/native_messaging.h"

#include "../support/large_allocation_counter.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>


using sak::win32mcp::BridgeConnectionInfo;
using sak::win32mcp::BrowserBridgePipeServer;
using sak::win32mcp::closeNativeIpcHandle;
using sak::win32mcp::encodeFrame;
using sak::win32mcp::kBrowserBridgeProtocol;
using sak::win32mcp::kInvalidNativeIpcHandle;
using sak::win32mcp::NativeFrame;
using sak::win32mcp::NativeIpcHandle;
using sak::win32mcp::parseFrame;

namespace {

template <typename Predicate>
bool waitUntil(Predicate predicate, int timeout_ms) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeout_ms) {
        QTest::qWait(10);
    }
    return predicate();
}

// -- Minimal synchronous test client (stands in for the Chrome-spawned relay)
// ------

void sleepMilliseconds(int milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

void flushClient(NativeIpcHandle handle) {
    FlushFileBuffers(handle);
}

NativeIpcHandle clientConnect(const QString& name) {
    const std::wstring wide = name.toStdWString();
    for (int attempt = 0; attempt < 200; ++attempt) {
        const NativeIpcHandle handle = CreateFileW(wide.c_str(),
                                                   GENERIC_READ | GENERIC_WRITE,
                                                   0,
                                                   nullptr,
                                                   OPEN_EXISTING,
                                                   SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                                                   nullptr);
        if (handle != kInvalidNativeIpcHandle) {
            return handle;
        }
        if (GetLastError() == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(wide.c_str(), 100);
        } else {
            sleepMilliseconds(10);
        }
    }
    return kInvalidNativeIpcHandle;
}

bool clientWrite(NativeIpcHandle handle, const QJsonObject& object) {
    const QByteArray frame = encodeFrame(object);
    qsizetype offset = 0;
    while (offset < frame.size()) {
        DWORD wrote = 0;
        if (WriteFile(handle,
                      frame.constData() + offset,
                      static_cast<DWORD>(frame.size() - offset),
                      &wrote,
                      nullptr) == FALSE ||
            wrote == 0) {
            return false;
        }
        offset += wrote;
    }
    return true;
}

// Write one frame in pieces, pausing between them: what a multi-megabyte reply
// looks like crossing a busy machine. Returns false as soon as the peer stops
// taking it.
bool clientWriteSlowly(NativeIpcHandle handle,
                       const QJsonObject& object,
                       qsizetype chunk,
                       int gap_ms) {
    const QByteArray frame = encodeFrame(object);
    qsizetype offset = 0;
    while (offset < frame.size()) {
        const qsizetype piece = qMin(chunk, frame.size() - offset);
        qsizetype written = 0;
        while (written < piece) {
            DWORD wrote = 0;
            if (WriteFile(handle,
                          frame.constData() + offset + written,
                          static_cast<DWORD>(piece - written),
                          &wrote,
                          nullptr) == FALSE ||
                wrote == 0) {
                return false;
            }
            written += wrote;
        }
        offset += piece;
        if (offset < frame.size()) {
            sleepMilliseconds(gap_ms);
        }
    }
    return true;
}

bool clientReadExact(NativeIpcHandle handle, char* buffer, qsizetype size) {
    qsizetype offset = 0;
    while (offset < size) {
        DWORD got = 0;
        if (ReadFile(handle, buffer + offset, static_cast<DWORD>(size - offset), &got, nullptr) ==
                FALSE ||
            got == 0) {
            return false;
        }
        offset += got;
    }
    return true;
}

bool clientRead(NativeIpcHandle handle, QJsonObject* out) {
    char header[4];
    if (!clientReadExact(handle, header, 4)) {
        return false;
    }
    const quint32 length = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(header));
    QByteArray frame(header, 4);
    QByteArray body(static_cast<int>(length), Qt::Uninitialized);
    if (!clientReadExact(handle, body.data(), length)) {
        return false;
    }
    frame.append(body);
    const NativeFrame parsed = parseFrame(frame);
    if (parsed.status != NativeFrame::Status::Ok) {
        return false;
    }
    *out = parsed.message;
    return true;
}

// Connect + complete the hello/welcome handshake. Returns the connected handle,
// or kInvalidNativeIpcHandle on any failure.
NativeIpcHandle connectAndHandshake(const QString& name, const QString& token) {
    const NativeIpcHandle handle = clientConnect(name);
    if (handle == kInvalidNativeIpcHandle) {
        return handle;
    }
    // The version from its one definition: a literal here would have to be found
    // and raised by hand every time the protocol moves, and a stale one fails
    // every handshake in the suite rather than the one test that is about it.
    const bool sent =
        clientWrite(handle,
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                                {QStringLiteral("token"), token},
                                {QStringLiteral("protocol"), kBrowserBridgeProtocol}});
    QJsonObject welcome;
    if (!sent || !clientRead(handle, &welcome) ||
        welcome.value(QStringLiteral("type")).toString() != QLatin1String("welcome")) {
        closeNativeIpcHandle(handle);
        return kInvalidNativeIpcHandle;
    }
    return handle;
}

// Result of a single handshake attempt with a caller-supplied hello frame.
// Unlike connectAndHandshake this does NOT require a welcome -- it reports
// exactly what the server did, so a test can assert a REFUSAL (no welcome, or
// an explicit error frame).
struct HandshakeAttempt {
    bool connected{false};  // the pipe opened
    bool got_frame{false};  // the server sent a frame back before dropping
    QJsonObject reply;      // that frame (empty if the server dropped silently)
};

HandshakeAttempt attemptHandshake(const QString& name, const QJsonObject& hello) {
    HandshakeAttempt out;
    const NativeIpcHandle handle = clientConnect(name);
    if (handle == kInvalidNativeIpcHandle) {
        return out;
    }
    out.connected = true;
    if (clientWrite(handle, hello)) {
        QJsonObject frame;
        if (clientRead(handle, &frame)) {
            out.got_frame = true;
            out.reply = frame;
        }
    }
    closeNativeIpcHandle(handle);
    return out;
}

// attemptHandshake on a thread of its own, as a relay process would make it,
// joined before it returns: what the server did with @p hello.
HandshakeAttempt attemptHandshakeOnThread(const QString& name, const QJsonObject& hello) {
    HandshakeAttempt attempt;
    std::thread client([&] { attempt = attemptHandshake(name, hello); });
    client.join();
    return attempt;
}

// A relay that completes the handshake, answers the first command it is sent
// with an empty result, and sets @p replied once that reply is flushed. Given
// @p first_id, it records that command's id there. Run on a thread of its own.
void answerFirstCommand(const QString& name,
                        const QString& token,
                        std::atomic<bool>* replied,
                        QString* first_id = nullptr) {
    const NativeIpcHandle handle = connectAndHandshake(name, token);
    if (handle == kInvalidNativeIpcHandle) {
        return;
    }
    QJsonObject command;
    if (clientRead(handle, &command)) {
        if (first_id != nullptr) {
            *first_id = command.value(QStringLiteral("id")).toString();
        }
        clientWrite(handle,
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                {QStringLiteral("id"), command.value(QStringLiteral("id"))},
                                {QStringLiteral("payload"), QJsonObject{}}});
        flushClient(handle);
        replied->store(true);
    }
    closeNativeIpcHandle(handle);
}

BrowserBridgePipeServer::Options testOptions(const QString& rendezvous, int timeout_ms) {
    BrowserBridgePipeServer::Options options;
    options.require_chrome_ancestor = false;  // the test client is not a Chrome child
    options.rendezvous_path = rendezvous;
    options.io_timeout_ms = timeout_ms;
    return options;
}

QJsonObject commandFrame(const QString& id) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                       {QStringLiteral("id"), id},
                       {QStringLiteral("cmd"), QStringLiteral("snapshot")}};
}

// A relay serving one Chrome profile: it handshakes as @p profile and answers
// every command it is sent with the profile's name, until the server closes the
// connection -- or, given @p serve, after that many commands, when it closes
// its own end. Declared before the server in a test, so a failed check stops
// the server first and this thread always has an end to reach.
struct EchoRelay {
    std::thread thread;
    std::atomic<int> served{0};

    EchoRelay() = default;
    EchoRelay(const EchoRelay&) = delete;
    EchoRelay& operator=(const EchoRelay&) = delete;
    ~EchoRelay() {
        if (thread.joinable()) {
            thread.join();
        }
    }

    void start(const QString& name,
               const QString& token,
               const QString& profile,
               int serve = 0,
               const QString& email = {}) {
        thread = std::thread([this, name, token, profile, serve, email] {
            QJsonObject hello{{QStringLiteral("type"), QStringLiteral("hello")},
                              {QStringLiteral("token"), token},
                              {QStringLiteral("protocol"), kBrowserBridgeProtocol},
                              {QStringLiteral("profile_name"), profile}};
            if (!email.isEmpty()) {
                hello.insert(QStringLiteral("profile_email"), email);
            }
            const NativeIpcHandle handle = clientConnect(name);
            if (handle == kInvalidNativeIpcHandle) {
                return;
            }
            QJsonObject welcome;
            if (clientWrite(handle, hello) && clientRead(handle, &welcome) &&
                welcome.value(QStringLiteral("type")).toString() == QLatin1String("welcome")) {
                QJsonObject command;
                while (clientRead(handle, &command)) {
                    // Counted before the reply goes, so a test that has its reply sees
                    // the count.
                    const int count = ++served;
                    clientWrite(
                        handle,
                        QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                    {QStringLiteral("id"), command.value(QStringLiteral("id"))},
                                    {QStringLiteral("cmd"), command.value(QStringLiteral("cmd"))},
                                    {QStringLiteral("payload"),
                                     QJsonObject{{QStringLiteral("profile"), profile}}}});
                    flushClient(handle);
                    if (serve > 0 && count >= serve) {
                        break;
                    }
                }
            }
            closeNativeIpcHandle(handle);
        });
    }
};

}  // namespace

class BrowserBridgePipeTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void send_beforeAnyClientReturnsNotConnected();
    void handshake_refusesForgedTokenAndUnknownType();
    void handshake_refusesProtocolMismatch();
    void ancestorChain_boundsDepthAndMatchesImage();
    void browserAncestor_isChromeOrEdgeTheNearer();
    void handshake_thenCommandReplyRoundTrips();
    void silentPeer_deadlineResetsConnection();
    void closingPeer_isReportedAsClosedNotSilent();
    void workingPeer_beatsHoldTheConnectionOpen();
    void slowFrame_transferHoldsTheConnectionOpen();
    void endlessPeer_absoluteCapAbandonsTheCommand();
    void reconnect_secondClientServedWithNewGeneration();
    void idlePeer_departureIsNoticedWithoutACommand();
    void idlePeer_departureFreesThePipeForTheNextRelay();
    void idlePeer_unpromptedFrameDropsTheConnection();
    void idlePeer_commandRacingTheDepartureFailsAndIsNeverReplayed();
    void doubleStop_isSafe();
    void restartAfterStopWorksAndDoubleStartRefused();
    void stop_keepsRendezvousOwnedByAnotherProcess();
    void start_takesOverStaleRendezvousRecord();
    void ensurePublished_republishesALostRecord();
    void ensurePublished_takesOverARecordLeftByAnExitedServer();
    void ensurePublished_refusesWhileNotRunning();
    void sweep_removesDepartedServersAndSparesTheLiving();
    void severalRelays_areServedTogetherEachByItsOwn();
    void ninthRelay_isRefusedAndTheEightKeepWorking();
    void oneRelayLeaving_leavesTheOthersServed();
    void profile_isCleanedAsUntrustedText();
    void otherBrowser_isRefusedOnlyWhileItsChromeRuns();
    void olderRelay_isServedOnlyAloneFromItsChrome();
    void handshake_refusesAnOversizedHelloBeforeReadingIt();
    void handshake_dropsAForeignPeerBeforeReadingAnything();
};

void BrowserBridgePipeTests::send_beforeAnyClientReturnsNotConnected() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")}});
    QVERIFY(!exchange.ok);
    QCOMPARE(exchange.error, QStringLiteral("Browser not connected."));
    server.stop();
}

void BrowserBridgePipeTests::handshake_refusesForgedTokenAndUnknownType() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();
    const QString real_token = server.token();

    // (1) Forged token: the token is the shared secret authorizing the pipe peer.
    // A hello
    //     carrying the wrong token (a foreign process that connected to the pipe
    //     and guessed) is dropped with no welcome, and the server never admits
    //     the peer.
    const HandshakeAttempt forged = attemptHandshakeOnThread(
        name,
        QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                    {QStringLiteral("token"), real_token + QStringLiteral("_forged")},
                    {QStringLiteral("protocol"), kBrowserBridgeProtocol}});
    QVERIFY(forged.connected);  // pipe opened -- the refusal is the token gate,
                                // not connect
    // Token gate drops the peer before any frame; !got_frame pins that (!=
    // welcome was vacuous).
    QVERIFY(!forged.got_frame);
    QVERIFY(!server.clientConnected());

    // (2) Unknown first-frame type WITH the correct token: the handshake must
    // open with a
    //     "hello"; anything else ("attach" here) is refused even though the token
    //     is right.
    const HandshakeAttempt bad_type =
        attemptHandshakeOnThread(name,
                                 QJsonObject{{QStringLiteral("type"), QStringLiteral("attach")},
                                             {QStringLiteral("token"), real_token},
                                             {QStringLiteral("protocol"), kBrowserBridgeProtocol}});
    QVERIFY(!bad_type.got_frame);  // wrong first-frame type is dropped before any
                                   // welcome frame
    QVERIFY(!server.clientConnected());

    // Non-vacuity control: the SAME harness, with a correct hello (right type +
    // token + protocol), completes the handshake and the server admits the peer
    // and serves a command -- so the refusals above are the hello/token gates,
    // not a server that welcomes nobody. The re-armed accept loop (proven
    // elsewhere) accepts this connection.
    std::atomic<bool> good_ok{false};
    std::thread good_client([&] { answerFirstCommand(name, real_token, &good_ok); });
    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    const auto served = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("ok-1")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY2(served.ok, qPrintable(served.error));
    good_client.join();
    QVERIFY(good_ok.load());
    server.stop();
}

void BrowserBridgePipeTests::handshake_refusesProtocolMismatch() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();
    const QString real_token = server.token();

    // A hello with the right type and token but a mismatched protocol version is
    // refused: no welcome, and the server never admits the peer. The server makes
    // a best-effort "protocol_mismatch" diagnostic write before it drops, but its
    // immediate DisconnectNamedPipe can discard that frame before the client
    // reads it (a named pipe drops unread data on disconnect), so the RELIABLE
    // contract asserted here is the refusal itself; if the diagnostic frame does
    // survive the race it must be the error, never a welcome. This stays specific
    // to the protocol gate: were that gate removed, the mismatched hello would be
    // welcomed and the "!= welcome" checks would go red.
    HandshakeAttempt mism;
    std::thread client([&] {
        mism = attemptHandshake(name,
                                QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                                            {QStringLiteral("token"), real_token},
                                            {QStringLiteral("protocol"), 999}});
    });
    client.join();
    QVERIFY(mism.reply.value(QStringLiteral("type")).toString() != QLatin1String("welcome"));
    if (mism.got_frame) {
        QCOMPARE(mism.reply.value(QStringLiteral("type")).toString(), QStringLiteral("error"));
        QCOMPARE(mism.reply.value(QStringLiteral("error")).toString(),
                 QStringLiteral("protocol_mismatch"));
    }
    QVERIFY(!server.clientConnected());
    server.stop();
}

void BrowserBridgePipeTests::ancestorChain_boundsDepthAndMatchesImage() {
    // In production the pipe optionally binds the peer to a Chrome-launched
    // process (require_chrome_ancestor) by walking the process tree for
    // chrome.exe within a depth cap. Model a tree: leaf 100 -> 90 -> 80 ->
    // 70(chrome.exe) -> 0(root), so chrome is three ancestors above the leaf.
    // Images are stored LOWERCASED (as the live walk does).
    const QHash<quint64, quint64> parent{{100, 90}, {90, 80}, {80, 70}, {70, 0}};
    const QHash<quint64, QString> image{{100, QStringLiteral("tab.exe")},
                                        {90, QStringLiteral("renderer.exe")},
                                        {80, QStringLiteral("gpu.exe")},
                                        {70, QStringLiteral("chrome.exe")}};

    // Authorized: a generous depth budget reaches the chrome ancestor.
    QVERIFY(sak::win32mcp::ancestorChainContainsImage(
        100, parent, image, QStringLiteral("chrome.exe"), 12));

    // Depth cap (the security bound): a budget too small to reach chrome must NOT
    // authorize. The walk inspects one ancestor per iteration, so a budget of 2
    // sees only the two nearest ancestors (renderer, gpu) and stops before chrome
    // -> refused. This is what stops a peer with a very distant, coincidental
    // chrome.exe ancestor from being bound.
    QVERIFY(!sak::win32mcp::ancestorChainContainsImage(
        100, parent, image, QStringLiteral("chrome.exe"), 2));

    // No chrome anywhere in the chain -> refused (a non-Chrome-launched peer).
    const QHash<quint64, QString> noChrome{{100, QStringLiteral("tab.exe")},
                                           {90, QStringLiteral("renderer.exe")},
                                           {80, QStringLiteral("gpu.exe")},
                                           {70, QStringLiteral("explorer.exe")}};
    QVERIFY(!sak::win32mcp::ancestorChainContainsImage(
        100, parent, noChrome, QStringLiteral("chrome.exe"), 12));

    // A CYCLE in the parent map (100 -> 90 -> 100) must terminate under the depth
    // bound rather than loop forever, and with no chrome ancestor it fails
    // closed. A stale/reused Toolhelp parent pid can produce exactly such a
    // cycle.
    const QHash<quint64, quint64> cyclic{{100, 90}, {90, 100}};
    const QHash<quint64, QString> cyclicImage{{100, QStringLiteral("tab.exe")},
                                              {90, QStringLiteral("renderer.exe")}};
    QVERIFY(!sak::win32mcp::ancestorChainContainsImage(
        100, cyclic, cyclicImage, QStringLiteral("chrome.exe"), 12));
}

// The relay may be started by Chrome or, for a manual install, by Microsoft Edge:
// either counts, the nearer wins, the depth cap still holds, and nothing else does.
void BrowserBridgePipeTests::browserAncestor_isChromeOrEdgeTheNearer() {
    using sak::win32mcp::nearestBrowserAncestor;
    const QHash<quint64, quint64> parent{{100, 90}, {90, 80}, {80, 70}, {70, 0}};
    QHash<quint64, QString> image{{100, QStringLiteral("sak_utility.exe")},
                                  {90, QStringLiteral("msedge.exe")},
                                  {80, QStringLiteral("explorer.exe")},
                                  {70, QStringLiteral("chrome.exe")}};
    QCOMPARE(nearestBrowserAncestor(100, parent, image, 12), quint64{90});  // Edge, nearer
    image[90] = QStringLiteral("renderer.exe");
    QCOMPARE(nearestBrowserAncestor(100, parent, image, 12), quint64{70});  // then Chrome
    QCOMPARE(nearestBrowserAncestor(100, parent, image, 2), quint64{0});    // beyond the cap
    image[70] = QStringLiteral("firefox.exe");
    QCOMPARE(nearestBrowserAncestor(100, parent, image, 12), quint64{0});   // no browser of ours
}

void BrowserBridgePipeTests::handshake_thenCommandReplyRoundTrips() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const QString name = server.pipeName();
    const QString token = server.token();
    std::atomic<bool> client_ok{false};
    std::thread client([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        if (clientRead(handle, &command)) {
            clientWrite(handle,
                        QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                    {QStringLiteral("id"), command.value(QStringLiteral("id"))},
                                    {QStringLiteral("cmd"), command.value(QStringLiteral("cmd"))},
                                    {QStringLiteral("payload"),
                                     QJsonObject{{QStringLiteral("echoed"), true}}}});
            flushClient(handle);  // ensure the server reads the reply before we close
            client_ok = true;
        }
        closeNativeIpcHandle(handle);
    });

    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    QCOMPARE(server.connectionGeneration(), quint64{1});

    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY2(exchange.ok, qPrintable(exchange.error));
    QCOMPARE(exchange.reply.value(QStringLiteral("id")).toString(), QStringLiteral("b-1"));
    QCOMPARE(exchange.reply.value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("echoed"))
                 .toBool(),
             true);

    client.join();
    QVERIFY(client_ok.load());
    server.stop();
}

void BrowserBridgePipeTests::silentPeer_deadlineResetsConnection() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 300));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const QString name = server.pipeName();
    const QString token = server.token();
    std::thread client([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        clientRead(handle, &command);  // read the command but never reply
        sleepMilliseconds(600);        // stay connected past the server's 300 ms deadline
        closeNativeIpcHandle(handle);
    });

    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY(!exchange.ok);
    QCOMPARE(exchange.error,
             QStringLiteral("browser did not reply within 300 ms (connection reset)"));
    QVERIFY(waitUntil([&server] { return !server.clientConnected(); },
                      5000));  // connection torn down

    client.join();
    server.stop();
}

// A relay that goes away mid-command is not a browser gone quiet. Both used to
// be reported as "browser did not reply within N ms" -- here the budget is 30 s
// and the relay closes at once, so that text would have claimed half a minute
// of silence for a connection that was gone in a millisecond, and a stalled
// browser could not be told from a broken bridge.
void BrowserBridgePipeTests::closingPeer_isReportedAsClosedNotSilent() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const QString name = server.pipeName();
    const QString token = server.token();
    std::thread client([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        clientRead(handle, &command);  // take the command, then leave
        closeNativeIpcHandle(handle);
    });

    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    QElapsedTimer timer;
    timer.start();
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("click")}});
    QVERIFY(!exchange.ok);
    QVERIFY2(exchange.error.startsWith(
                 QStringLiteral("the browser's relay closed the connection ")),
             qPrintable(exchange.error));
    QVERIFY2(exchange.error.contains(QStringLiteral(" ms into click, before "
                                                    "replying (connection reset)")),
             qPrintable(exchange.error));
    QVERIFY2(timer.elapsed() < 10'000, "reported at once, not after the budget");

    client.join();
    server.stop();
}

// The reply budget is a SILENCE budget, not a work budget.
//
// Before this, 30 s without a frame on the pipe tore the connection down --
// while handlers are allowed far longer by design (browser_download polls to
// 120 s). A download on a slow link, or a loaded machine, therefore came back
// as "browser did not reply within 30000 ms (connection reset)": a transport
// failure reported for work that was proceeding normally, and a reset for a
// browser that was perfectly healthy.
//
// Here the peer takes four times its silence budget to answer, and says so
// while it works.
void BrowserBridgePipeTests::workingPeer_beatsHoldTheConnectionOpen() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 300));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const QString name = server.pipeName();
    const QString token = server.token();
    std::atomic<bool> asked_for_progress{false};
    std::thread client([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        if (!clientRead(handle, &command)) {
            closeNativeIpcHandle(handle);
            return;
        }
        // The server asks for the beats it is about to rely on. An extension older
        // than this server never sees the flag, ignores it, and is held to the
        // plain silence budget.
        asked_for_progress.store(command.value(QStringLiteral("progress")).toBool(false));
        // Four beats at 150 ms: every one of them lands inside the 300 ms budget,
        // and together they carry the exchange to twice what a silent peer is
        // allowed.
        for (int beat = 0; beat < 4; ++beat) {
            sleepMilliseconds(150);
            if (!clientWrite(handle,
                             QJsonObject{{QStringLiteral("type"), QStringLiteral("progress")},
                                         {QStringLiteral("id"), QStringLiteral("b-1")},
                                         {QStringLiteral("elapsed_ms"), 150 * (beat + 1)}})) {
                closeNativeIpcHandle(handle);
                return;
            }
        }
        clientWrite(handle,
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                {QStringLiteral("id"), QStringLiteral("b-1")},
                                {QStringLiteral("payload"),
                                 QJsonObject{{QStringLiteral("slow"), true}}}});
        closeNativeIpcHandle(handle);
    });

    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("download")}});
    QVERIFY2(exchange.ok, qPrintable(exchange.error));
    QVERIFY(asked_for_progress.load());
    QCOMPARE(exchange.reply.value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("slow"))
                 .toBool(),
             true);
    // The beats were consumed by the transport, never handed up as the answer.
    QCOMPARE(exchange.reply.value(QStringLiteral("type")).toString(), QStringLiteral("result"));

    client.join();
    server.stop();
}

// A beat every few seconds must not be able to hold a command open forever: a
// handler still running this long is not going to finish, and the alternative
// is an MCP call that never returns. The refusal says the command ran too long
// rather than blaming the connection -- the caller's next move is not the one a
// transport failure calls for.
// A frame that is still arriving is not a peer that has gone silent.
//
// The read loop handed every chunk the SAME shrinking deadline, so a reply had
// to cross the pipe IN FULL inside one budget however steadily its bytes
// flowed. A screenshot at 5120x2880 is megabytes; on a loaded runner that
// transfer outran 30 s and came back as "browser did not reply within 30000 ms
// (connection reset)" -- for a reply that was arriving perfectly well. The
// progress beats cannot help there: once the extension starts posting the reply
// there are no more beats to send, and the stall is in the transfer itself.
//
// Here the peer takes three times its silence budget to deliver one frame, a
// piece at a time.
void BrowserBridgePipeTests::slowFrame_transferHoldsTheConnectionOpen() {
    QTemporaryDir dir;
    // A 1 s silence budget against pieces 100 ms apart: ten times the gap, so a loaded PC
    // scheduling the writer late does not read as silence (300 ms flaked on testpc2 with three
    // builds running), while the whole transfer (about two seconds) still outlasts the budget.
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 1000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const QString name = server.pipeName();
    const QString token = server.token();
    // Big enough that it has to be chunked, and recognisable on the way out.
    const QString payload(8000, QLatin1Char('x'));
    std::thread client([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        if (!clientRead(handle, &command)) {
            closeNativeIpcHandle(handle);
            return;
        }
        // About eighteen pieces, 100 ms apart: two seconds of transfer against a one-second
        // budget.
        clientWriteSlowly(handle,
                          QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                      {QStringLiteral("id"), QStringLiteral("b-1")},
                                      {QStringLiteral("payload"),
                                       QJsonObject{{QStringLiteral("data"), payload}}}},
                          450,
                          100);
        closeNativeIpcHandle(handle);
    });

    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("screenshot")}});
    QVERIFY2(exchange.ok, qPrintable(exchange.error));
    // Whole and intact, not merely accepted.
    QCOMPARE(exchange.reply.value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("data"))
                 .toString()
                 .size(),
             payload.size());

    client.join();
    server.stop();
}

void BrowserBridgePipeTests::endlessPeer_absoluteCapAbandonsTheCommand() {
    QTemporaryDir dir;
    auto options = testOptions(dir.filePath(QStringLiteral("r.json")), 1000);
    options.max_exchange_ms = 700;  // the whole exchange, however lively the peer
    BrowserBridgePipeServer server(options);
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const QString name = server.pipeName();
    const QString token = server.token();
    std::thread client([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        if (!clientRead(handle, &command)) {
            closeNativeIpcHandle(handle);
            return;
        }
        // Beats, and never an answer: the shape of a handler wedged in a poll loop.
        while (clientWrite(handle,
                           QJsonObject{{QStringLiteral("type"), QStringLiteral("progress")},
                                       {QStringLiteral("id"), QStringLiteral("b-1")}})) {
            sleepMilliseconds(100);
        }
        closeNativeIpcHandle(handle);
    });

    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("wait_for")}});
    QVERIFY(!exchange.ok);
    // Names the command, the budget it spent, and that it was working rather than
    // silent.
    QVERIFY2(exchange.error.contains(QStringLiteral("still working on wait_for")),
             qPrintable(exchange.error));
    QVERIFY2(exchange.error.contains(QStringLiteral("700 ms")), qPrintable(exchange.error));
    QVERIFY2(!exchange.error.contains(QStringLiteral("connection reset")),
             qPrintable(exchange.error));
    QVERIFY(waitUntil([&server] { return !server.clientConnected(); }, 5000));

    client.join();
    server.stop();
}

void BrowserBridgePipeTests::reconnect_secondClientServedWithNewGeneration() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 500));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();
    const QString token = server.token();

    // Relay A: connect, read the command, then vanish without replying (a reset).
    std::thread client_a([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        clientRead(handle, &command);
        closeNativeIpcHandle(handle);  // die mid-command
    });
    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    const auto reset = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY(!reset.ok);
    // A relay that died is reported as one that closed the connection, not as
    // one that stayed silent for the whole budget.
    QVERIFY2(reset.error.startsWith(QStringLiteral("the browser's relay closed the connection ")),
             qPrintable(reset.error));
    client_a.join();
    QVERIFY(waitUntil([&server] { return !server.clientConnected(); },
                      5000));  // the accept loop re-armed

    // Relay B: a fresh connection must be accepted and served (generation
    // advances).
    std::atomic<bool> client_ok{false};
    std::thread client_b([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle == kInvalidNativeIpcHandle) {
            return;
        }
        QJsonObject command;
        if (clientRead(handle, &command)) {
            clientWrite(handle,
                        QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                    {QStringLiteral("id"), command.value(QStringLiteral("id"))},
                                    {QStringLiteral("payload"), QJsonObject{}}});
            flushClient(handle);
            client_ok = true;
        }
        closeNativeIpcHandle(handle);
    });
    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    QCOMPARE(server.connectionGeneration(), quint64{2});
    const auto served = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-2")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY2(served.ok, qPrintable(served.error));
    QCOMPARE(served.reply.value(QStringLiteral("id")).toString(), QStringLiteral("b-2"));
    client_b.join();
    QVERIFY(client_ok.load());
    server.stop();
}

// -- A relay that leaves while nothing is being asked of it ------------------
//
// The server only ever looked at its connection while it had a command to
// send. A relay that went away between commands -- Chrome restarting, the
// extension reloading, both routine -- left the server holding its one pipe
// instance "connected" until the next command happened to fail, and every
// relay Chrome started in the meantime was turned away with ERROR_PIPE_BUSY.
// Observed live on Windows: a server started the day before had been
// unreachable all day, because nothing had sent it a command since its relay
// died. These pin that the server notices on its own.

namespace {

// Far longer than any of these tests run, so no exchange deadline can be what
// notices the departure: if the server lets go inside the test's window, it was
// the idle check that did it.
constexpr int kNoDeadlineInPlayMs = 60'000;

// The bound on noticing. The check runs several times a second, so this is
// generous; it exists so that a server which never notices FAILS the test
// rather than hanging it.
constexpr int kDepartureNoticedWithinMs = 2000;

// How long a command that raced the departure may take to be refused. Well
// under kNoDeadlineInPlayMs, so a sender left waiting for a connection that is
// already gone cannot pass by timing out.
constexpr int kRacingCommandSettledWithinMs = 5000;

// What became of a command sent while its relay was leaving: whether it
// settled within kRacingCommandSettledWithinMs, and how.
struct RacedCommand {
    bool prompt{false};
    BrowserBridgePipeServer::Exchange outcome;
};

// Send one command from a thread of its own and wait, within the bound, for it
// to settle. A sender still waiting then is released by stopping @p server.
RacedCommand sendRacingCommand(BrowserBridgePipeServer& server) {
    RacedCommand raced;
    std::atomic<bool> settled{false};
    std::thread sender([&] {
        raced.outcome = server.sendCommandAwaitReply(
            QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                        {QStringLiteral("id"), QStringLiteral("stale")},
                        {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
        settled.store(true);
    });
    raced.prompt = waitUntil([&] { return settled.load(); }, kRacingCommandSettledWithinMs);
    if (!raced.prompt) {
        server.stop();  // the only thing left that wakes a stranded sender
    }
    sender.join();
    return raced;
}

}  // namespace

void BrowserBridgePipeTests::idlePeer_departureIsNoticedWithoutACommand() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(
        testOptions(dir.filePath(QStringLiteral("r.json")), kNoDeadlineInPlayMs));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const NativeIpcHandle relay = connectAndHandshake(server.pipeName(), server.token());
    QVERIFY(relay != kInvalidNativeIpcHandle);
    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    closeNativeIpcHandle(relay);  // gone, and no command was ever sent

    QVERIFY2(waitUntil([&server] { return !server.clientConnected(); }, kDepartureNoticedWithinMs),
             "the server still believes a relay that left is connected");
    // And the next caller is told so at once, rather than being handed a
    // connection that will fail it.
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY(!exchange.ok);
    QCOMPARE(exchange.error, QStringLiteral("Browser not connected."));
    server.stop();
}

// The half of the fault a user actually sees: the NEXT relay is turned away.
// Nothing here sends a command, because nothing did in the field either.
void BrowserBridgePipeTests::idlePeer_departureFreesThePipeForTheNextRelay() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(
        testOptions(dir.filePath(QStringLiteral("r.json")), kNoDeadlineInPlayMs));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();
    const QString token = server.token();

    const NativeIpcHandle first = connectAndHandshake(name, token);
    QVERIFY(first != kInvalidNativeIpcHandle);
    QVERIFY(waitUntil([&server] { return server.connectionGeneration() == 1; }, 5000));
    closeNativeIpcHandle(first);

    // On a thread, because against a server that never noticed the first relay
    // leave, this connect is refused for as long as it retries (Windows:
    // ERROR_PIPE_BUSY) or its hello is never answered (POSIX: it sits in the
    // listen backlog). The test has to fail on that, not hang on it.
    std::atomic<bool> welcomed{false};
    std::thread second([&] {
        const NativeIpcHandle handle = connectAndHandshake(name, token);
        if (handle != kInvalidNativeIpcHandle) {
            welcomed.store(true);
            closeNativeIpcHandle(handle);
        }
    });
    // Both sides of the handshake, so stop() below cannot race the welcome: a
    // named pipe discards unread bytes on disconnect.
    const bool admitted =
        waitUntil([&] { return welcomed.load() && server.connectionGeneration() == 2; },
                  kDepartureNoticedWithinMs + 3000);
    server.stop();  // releases a second relay that the server never turned to
    second.join();
    QVERIFY2(admitted,
             "a relay that left with no command outstanding still "
             "holds the pipe, and the next relay was turned away");
}

// The relay speaks on the pipe only to answer a command. A frame with no
// command outstanding is a peer out of step with the protocol -- and left
// unread it would be taken as the reply to the NEXT command, which would then
// be "answered" before it was even sent.
void BrowserBridgePipeTests::idlePeer_unpromptedFrameDropsTheConnection() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(
        testOptions(dir.filePath(QStringLiteral("r.json")), kNoDeadlineInPlayMs));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const NativeIpcHandle relay = connectAndHandshake(server.pipeName(), server.token());
    QVERIFY(relay != kInvalidNativeIpcHandle);
    QVERIFY(waitUntil([&server] { return server.clientConnected(); }, 5000));
    // Not flushed: on Windows FlushFileBuffers waits for the server to READ the
    // bytes, and a server that only peeks never will.
    QVERIFY(clientWrite(relay,
                        QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                    {QStringLiteral("id"), QStringLiteral("unasked")},
                                    {QStringLiteral("payload"), QJsonObject{}}}));

    QVERIFY2(waitUntil([&server] { return !server.clientConnected(); }, kDepartureNoticedWithinMs),
             "a peer that spoke unprompted is still being served");
    closeNativeIpcHandle(relay);
    server.stop();
}

// The drop decides on its own thread, so a command can arrive while it is
// deciding. Whichever side wins, the command must FAIL -- promptly, not after
// a successor relay happens to arrive -- and it must never be executed on the
// connection that comes next. Swept across the window in which the idle check
// can land, since which side wins is a matter of timing.
void BrowserBridgePipeTests::idlePeer_commandRacingTheDepartureFailsAndIsNeverReplayed() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(
        testOptions(dir.filePath(QStringLiteral("r.json")), kNoDeadlineInPlayMs));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();
    const QString token = server.token();

    // Every way a command can fail against a relay that has just gone, and
    // nothing else. The last is the existing wording for a reply read that hit
    // end-of-stream, which names the budget even though it ended at once.
    const QStringList refusals{
        QStringLiteral("Browser not connected."),
        QStringLiteral("Browser connection closed before it replied."),
        QStringLiteral("browser did not accept the command (timeout or reset)"),
        QStringLiteral("browser did not reply within %1 ms (connection reset)")
            .arg(kNoDeadlineInPlayMs)};

    constexpr int kRounds = 12;
    constexpr int kStepMs = 25;  // 0..275 ms after the departure: one full check
    quint64 generation = 0;
    for (int round = 0; round < kRounds; ++round) {
        const NativeIpcHandle doomed = connectAndHandshake(name, token);
        QVERIFY(doomed != kInvalidNativeIpcHandle);
        ++generation;
        QVERIFY(waitUntil(
            [&] { return server.clientConnected() && server.connectionGeneration() == generation; },
            5000));
        closeNativeIpcHandle(doomed);
        sleepMilliseconds(round * kStepMs);

        const RacedCommand raced = sendRacingCommand(server);
        QVERIFY2(raced.prompt,
                 qPrintable(QStringLiteral("round %1: a command that raced "
                                           "the departure was left waiting")
                                .arg(round)));
        QVERIFY(!raced.outcome.ok);
        QVERIFY2(refusals.contains(raced.outcome.error), qPrintable(raced.outcome.error));
        QVERIFY(
            waitUntil([&server] { return !server.clientConnected(); }, kDepartureNoticedWithinMs));
    }

    // The relay that comes next is asked only what it is asked: none of the
    // commands above reaches it.
    std::atomic<bool> replied{false};
    QString first_id;
    std::thread successor([&] { answerFirstCommand(name, token, &replied, &first_id); });
    ++generation;
    QVERIFY(waitUntil(
        [&] { return server.clientConnected() && server.connectionGeneration() == generation; },
        5000));
    const auto served = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("fresh")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    successor.join();
    QVERIFY2(served.ok, qPrintable(served.error));
    QVERIFY(replied.load());
    QCOMPARE(first_id, QStringLiteral("fresh"));
    server.stop();
}

void BrowserBridgePipeTests::doubleStop_isSafe() {
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    QVERIFY(QFile::exists(rendezvous));  // start() published the discovery record
    server.stop();
    server.stop();  // second stop (and the destructor's) must be a safe no-op, not
                    // a crash

    // Idempotence is OBSERVABLE, not just "it did not crash": the first stop tore
    // the cycle down -- rendezvous record removed, sender fails closed -- and the
    // second left that teardown exactly as it found it rather than re-closing a
    // handle or re-joining a thread.
    QVERIFY(!QFile::exists(rendezvous));
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")}});
    QVERIFY(!exchange.ok);
    QCOMPARE(exchange.error, QStringLiteral("Browser not connected."));
}

void BrowserBridgePipeTests::restartAfterStopWorksAndDoubleStartRefused() {
    // B13-05: start -> stop -> start must tear down each cycle (the old
    // std::once_flag disabled every stop() after the first), and a second start()
    // while running must be refused rather than move-assign onto a joinable
    // std::thread (which would std::terminate).
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    // A second start while running is refused (not a crash).
    QString busy;
    QVERIFY(!server.start(&busy));
    QCOMPARE(busy, QStringLiteral("Bridge IPC server is already running"));

    server.stop();
    QVERIFY(!QFile::exists(rendezvous));  // cycle 1 really tore down
    // A fresh cycle starts and tears down cleanly (the once_flag would have
    // blocked this stop()).
    QVERIFY2(server.start(&error), qPrintable(error));
    QVERIFY(QFile::exists(rendezvous));  // cycle 2 re-published the record
    server.stop();
    // The SECOND stop is the whole point: under the retired std::once_flag it
    // silently did nothing, leaving cycle 2's pipe handle, I/O thread and
    // rendezvous record alive. The record being gone -- and the sender failing
    // closed -- is the observable proof that this teardown ran, which the old
    // terminal QVERIFY(true) never established.
    QVERIFY(!QFile::exists(rendezvous));
    const auto exchange = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("b-1")}});
    QVERIFY(!exchange.ok);
    QCOMPARE(exchange.error, QStringLiteral("Browser not connected."));
}

// A dead pid far above any live process, used to forge "another server" and
// "a server that has exited" records without a second process.
constexpr qint64 kAbsentPid = 0x7F'FF'FF'F0;

void BrowserBridgePipeTests::stop_keepsRendezvousOwnedByAnotherProcess() {
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    // A peer server (re)claims the shared rendezvous by overwriting the record to
    // advertise a different pid. stop() must leave that record in place: deleting
    // another instance's record would orphan the pipe its relay is bound to.
    const sak::win32mcp::RendezvousRecord foreign{server.pipeName(), server.token(), 0, kAbsentPid};
    QVERIFY2(sak::win32mcp::writeRendezvousRecord(rendezvous, foreign, &error), qPrintable(error));

    server.stop();

    QVERIFY(QFile::exists(rendezvous));
    sak::win32mcp::RendezvousRecord after;
    QVERIFY2(sak::win32mcp::readRendezvousRecord(rendezvous, &after, &error), qPrintable(error));
    QCOMPARE(after.app_pid, kAbsentPid);
}

void BrowserBridgePipeTests::start_takesOverStaleRendezvousRecord() {
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    QString error;

    // A record left behind by a server that has since exited: its pid resolves to
    // no live process, so a fresh server is free to claim the bridge rather than
    // stand down.
    const sak::win32mcp::RendezvousRecord stale{
        QStringLiteral("stale-endpoint"), QStringLiteral("t"), 0, kAbsentPid};
    QVERIFY2(sak::win32mcp::writeRendezvousRecord(rendezvous, stale, &error), qPrintable(error));

    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QVERIFY2(server.start(&error), qPrintable(error));

    sak::win32mcp::RendezvousRecord after;
    QVERIFY2(sak::win32mcp::readRendezvousRecord(rendezvous, &after, &error), qPrintable(error));
    QVERIFY(after.pipe_name != QLatin1String("stale-endpoint"));
    QCOMPARE(after.pipe_name, server.pipeName());
    server.stop();
}

// The race the fix is for: a concurrent short-lived instance wrote the record
// last and removed it on exit, so the long-lived server is listening on an
// endpoint nothing can discover. Before a browser tool call the server puts
// its record back.
void BrowserBridgePipeTests::ensurePublished_republishesALostRecord() {
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    QVERIFY(QFile::remove(rendezvous));
    QVERIFY(!QFile::exists(rendezvous));

    QVERIFY2(server.ensurePublished(&error), qPrintable(error));

    sak::win32mcp::RendezvousRecord after;
    QVERIFY2(sak::win32mcp::readRendezvousRecord(rendezvous, &after, &error), qPrintable(error));
    QCOMPARE(after.pipe_name, server.pipeName());
    QCOMPARE(after.token, server.token());
    // Already ours: a second call changes nothing and still says so.
    QVERIFY2(server.ensurePublished(&error), qPrintable(error));
    server.stop();
    QVERIFY(!QFile::exists(rendezvous));  // stop() removed what was ours
}

// A record naming a server that has exited is nobody's: it is taken over,
// the way start() takes over a stale record.
void BrowserBridgePipeTests::ensurePublished_takesOverARecordLeftByAnExitedServer() {
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));

    const sak::win32mcp::RendezvousRecord foreign{
        QStringLiteral("gone-endpoint"), QStringLiteral("t"), 0, kAbsentPid};
    QVERIFY2(sak::win32mcp::writeRendezvousRecord(rendezvous, foreign, &error), qPrintable(error));

    QVERIFY2(server.ensurePublished(&error), qPrintable(error));

    sak::win32mcp::RendezvousRecord after;
    QVERIFY2(sak::win32mcp::readRendezvousRecord(rendezvous, &after, &error), qPrintable(error));
    QCOMPARE(after.pipe_name, server.pipeName());
    QVERIFY(after.app_pid != kAbsentPid);
    server.stop();
}

// Nothing to publish for a server that is not listening: it says so rather
// than advertising an endpoint that would refuse every relay.
void BrowserBridgePipeTests::ensurePublished_refusesWhileNotRunning() {
    QTemporaryDir dir;
    const QString rendezvous = dir.filePath(QStringLiteral("r.json"));
    BrowserBridgePipeServer server(testOptions(rendezvous, 30'000));
    QString error;
    QVERIFY(!server.ensurePublished(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFile::exists(rendezvous));
}

// Records a departed server left behind are swept when a server starts, so a
// relay never pays a failed connection attempt for one. With one shared record
// a dead server's entry was simply overwritten and nothing ever accumulated.
void BrowserBridgePipeTests::sweep_removesDepartedServersAndSparesTheLiving() {
    // One shared record was overwritten by whoever published next, so nothing
    // ever accumulated and nothing ever had to be cleaned up. Per-pid records do
    // accumulate, and a directory of dead servers is what a relay would then have
    // to search through, paying a failed connection attempt for each.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir::cleanPath(dir.path());
    const qint64 self = sak::win32mcp::currentProcessId();
    const QString own = QDir(root).filePath(QStringLiteral("browser_bridge-%1.json").arg(self));
    const QString departed =
        QDir(root).filePath(QStringLiteral("browser_bridge-%1.json").arg(kAbsentPid));
    const QString also_departed =
        QDir(root).filePath(QStringLiteral("browser_bridge-%1.json").arg(kAbsentPid - 1));

    QString error;
    const sak::win32mcp::RendezvousRecord mine{
        QStringLiteral("mine"), QStringLiteral("t"), 0, self};
    const sak::win32mcp::RendezvousRecord gone{
        QStringLiteral("gone"), QStringLiteral("t"), 0, kAbsentPid};
    QVERIFY2(sak::win32mcp::writeRendezvousRecord(own, mine, &error), qPrintable(error));
    QVERIFY2(sak::win32mcp::writeRendezvousRecord(departed, gone, &error), qPrintable(error));
    QVERIFY2(sak::win32mcp::writeRendezvousRecord(also_departed, gone, &error), qPrintable(error));

    QCOMPARE(sak::win32mcp::sweepStaleRendezvousRecords(own), 2);
    QVERIFY2(QFile::exists(own), "our own record is never swept");
    QVERIFY2(!QFile::exists(departed), "a departed server's record is removed");
    QVERIFY2(!QFile::exists(also_departed), "and so is the next one");

    // Sweeping again finds nothing left to do, so a server that starts repeatedly
    // does not churn the directory.
    QCOMPARE(sak::win32mcp::sweepStaleRendezvousRecords(own), 0);
    QVERIFY(QFile::exists(own));
}

// Several relays at once: one per Chrome profile whose extension reaches the
// server. Each answers only what was sent to it, saying which profile it is.
void BrowserBridgePipeTests::severalRelays_areServedTogetherEachByItsOwn() {
    QTemporaryDir dir;
    EchoRelay work;
    EchoRelay personal;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    work.start(server.pipeName(), server.token(), QStringLiteral("work"));
    personal.start(server.pipeName(), server.token(), QStringLiteral("personal"));
    QVERIFY(waitUntil([&server] { return server.connections().size() == 2; }, 5000));
    QCOMPARE(server.connectionGeneration(), quint64{2});

    for (const BridgeConnectionInfo& connection : server.connections()) {
        const auto exchange = server.sendCommandAwaitReply(
            connection.id, commandFrame(QStringLiteral("p-%1").arg(connection.id)));
        QVERIFY2(exchange.ok, qPrintable(exchange.error));
        // Answered by the relay it was sent to, and no other.
        QCOMPARE(exchange.reply.value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("profile"))
                     .toString(),
                 connection.profile.name);
    }
    QCOMPARE(work.served.load(), 1);
    QCOMPARE(personal.served.load(), 1);
    // The call that names no connection goes to the newest, as it always has
    // gone to the one.
    const auto newest = server.sendCommandAwaitReply(commandFrame(QStringLiteral("p-0")));
    QVERIFY2(newest.ok, qPrintable(newest.error));
    server.stop();
}

void BrowserBridgePipeTests::ninthRelay_isRefusedAndTheEightKeepWorking() {
    QTemporaryDir dir;
    std::vector<std::unique_ptr<EchoRelay>> relays;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    for (int i = 0; i < sak::win32mcp::kMaxBridgeConnections; ++i) {
        relays.push_back(std::make_unique<EchoRelay>());
        relays.back()->start(server.pipeName(), server.token(), QStringLiteral("p%1").arg(i));
        // One at a time: on Windows each takes the instance that was listening.
        const auto want = static_cast<qsizetype>(i + 1);
        QVERIFY(waitUntil([&server, want] { return server.connections().size() == want; }, 5000));
    }
    const HandshakeAttempt ninth =
        attemptHandshake(server.pipeName(),
                         QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                                     {QStringLiteral("token"), server.token()},
                                     {QStringLiteral("protocol"), kBrowserBridgeProtocol}});
    QVERIFY(ninth.got_frame);
    QCOMPARE(ninth.reply.value(QStringLiteral("type")).toString(), QStringLiteral("error"));
    QVERIFY2(ninth.reply.value(QStringLiteral("error"))
                 .toString()
                 .contains(QStringLiteral("too many connections")),
             qPrintable(ninth.reply.value(QStringLiteral("error")).toString()));
    QCOMPARE(server.connections().size(), qsizetype{sak::win32mcp::kMaxBridgeConnections});
    const auto first = server.sendCommandAwaitReply(server.connections().first().id,
                                                    commandFrame(QStringLiteral("n-1")));
    QVERIFY2(first.ok, qPrintable(first.error));
    server.stop();
}

void BrowserBridgePipeTests::oneRelayLeaving_leavesTheOthersServed() {
    QTemporaryDir dir;
    EchoRelay staying;
    EchoRelay leaving;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    staying.start(server.pipeName(), server.token(), QStringLiteral("staying"));
    leaving.start(server.pipeName(),
                  server.token(),
                  QStringLiteral("leaving"),
                  /*serve=*/1);
    QVERIFY(waitUntil([&server] { return server.connections().size() == 2; }, 5000));
    quint64 leaving_id = 0;
    quint64 staying_id = 0;
    for (const BridgeConnectionInfo& connection : server.connections()) {
        (connection.profile.name == QLatin1String("leaving") ? leaving_id
                                                             : staying_id) = connection.id;
    }
    // The leaver answers once, then closes its end.
    QVERIFY(server.sendCommandAwaitReply(leaving_id, commandFrame(QStringLiteral("l-1"))).ok);
    QVERIFY(waitUntil([&server] { return server.connections().size() == 1; }, 5000));
    QCOMPARE(server.connections().first().id, staying_id);
    // Its id is gone for good, and the other connection never noticed.
    const auto gone = server.sendCommandAwaitReply(leaving_id, commandFrame(QStringLiteral("l-2")));
    QVERIFY(!gone.ok);
    QCOMPARE(gone.error, QStringLiteral("Browser not connected."));
    const auto still = server.sendCommandAwaitReply(staying_id,
                                                    commandFrame(QStringLiteral("s-1")));
    QVERIFY2(still.ok, qPrintable(still.error));
    server.stop();
}

void BrowserBridgePipeTests::profile_isCleanedAsUntrustedText() {
    QTemporaryDir dir;
    EchoRelay relay;
    BrowserBridgePipeServer server(testOptions(dir.filePath(QStringLiteral("r.json")), 30'000));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    // A bidi override, a control character and a line break around the name; an
    // email that is not one.
    relay.start(server.pipeName(),
                server.token(),
                QString::fromUtf8("\xe2\x80\xae"
                                  "work\x07\n  home"),
                0,
                QStringLiteral("not an email"));
    QVERIFY(waitUntil([&server] { return server.connections().size() == 1; }, 5000));
    const BridgeConnectionInfo info = server.connections().first();
    QCOMPARE(info.profile.name, QStringLiteral("work home"));
    QVERIFY(info.profile.email.isEmpty());
    server.stop();

    // Bounded, and a real address kept.
    const auto profile =
        sak::win32mcp::peerProfileFromJson(QJsonValue(QString(500, QLatin1Char('x'))),
                                           QJsonValue(QStringLiteral("randy@example.com")));
    QCOMPARE(profile.name.size(), qsizetype{sak::win32mcp::kMaxProfileNameChars});
    QCOMPARE(profile.email, QStringLiteral("randy@example.com"));
}

void BrowserBridgePipeTests::otherBrowser_isRefusedOnlyWhileItsChromeRuns() {
    using sak::win32mcp::otherBrowserRefusal;
    const auto alive = [](quint64) {
        return true;
    };
    const auto exited = [](quint64) {
        return false;
    };
    // Unknown (the ancestor check is off), or the same Chrome: admitted.
    QVERIFY(otherBrowserRefusal(0, {100}, alive).isEmpty());
    QVERIFY(otherBrowserRefusal(100, {100, 100}, alive).isEmpty());
    QVERIFY(otherBrowserRefusal(100, {0}, alive).isEmpty());
    QVERIFY(otherBrowserRefusal(100, {}, alive).isEmpty());
    // Another Chrome, still running: refused, naming it.
    const QString refused = otherBrowserRefusal(200, {100}, alive);
    QVERIFY2(refused.contains(QStringLiteral("100")) &&
                 refused.contains(QStringLiteral("one Chrome at a time")),
             qPrintable(refused));
    // Another Chrome that has exited -- a restart whose old relays are not yet
    // noticed gone: admitted at once.
    QVERIFY(otherBrowserRefusal(200, {100}, exited).isEmpty());
}

void BrowserBridgePipeTests::olderRelay_isServedOnlyAloneFromItsChrome() {
    using sak::win32mcp::olderRelayRefusal;
    // A relay older than 1.10.0 beside another connection of its Chrome: it
    // may be a port with no work that it connected anyway, so it is refused.
    const QString refused = olderRelayRefusal(100, QStringLiteral("1.9.0"), {100});
    QVERIFY2(refused.contains(QStringLiteral("older than 1.10.0")), qPrintable(refused));
    // From before relays said their version, the same.
    QVERIFY(!olderRelayRefusal(100, QString{}, {100}).isEmpty());
    // Alone from its Chrome, it is served as it always was.
    QVERIFY(olderRelayRefusal(100, QStringLiteral("1.9.0"), {}).isEmpty());
    QVERIFY(olderRelayRefusal(100, QStringLiteral("1.9.0"), {0}).isEmpty());
    // A relay of this version never connects a port with no work.
    QVERIFY(olderRelayRefusal(100, QStringLiteral("1.10.0"), {100}).isEmpty());
    QVERIFY(olderRelayRefusal(100, QStringLiteral("1.11.2"), {100}).isEmpty());
    // Chrome not known (the ancestor check is off): nothing to compare.
    QVERIFY(olderRelayRefusal(0, QStringLiteral("1.9.0"), {0}).isEmpty());
}

namespace {

void verifyGoodHandshakeIsAdmittedExactlyOnce(BrowserBridgePipeServer& server,
                                              const QString& name,
                                              const QString& real_token) {
    std::atomic<bool> good_ok{false};
    std::thread good_client([&] {
        const HANDLE handle = connectAndHandshake(name, real_token);
        if (handle == INVALID_HANDLE_VALUE) {
            return;
        }
        QJsonObject command;
        if (clientRead(handle, &command)) {
            clientWrite(handle,
                        QJsonObject{{QStringLiteral("type"), QStringLiteral("result")},
                                    {QStringLiteral("id"), command.value(QStringLiteral("id"))},
                                    {QStringLiteral("payload"), QJsonObject{}}});
            FlushFileBuffers(handle);
            good_ok = true;
        }
        CloseHandle(handle);
    });
    QTRY_VERIFY_WITH_TIMEOUT(server.clientConnected(), 5000);
    const auto served = server.sendCommandAwaitReply(
        QJsonObject{{QStringLiteral("type"), QStringLiteral("command")},
                    {QStringLiteral("id"), QStringLiteral("ok-1")},
                    {QStringLiteral("cmd"), QStringLiteral("snapshot")}});
    QVERIFY2(served.ok, qPrintable(served.error));
    // Exactly ONE connection was ever ADMITTED. The generation counts verified peers (it is what
    // browser_control's syncSessionToConnection watches to fire onHostConnected), so the two
    // refused handshakes above must not have advanced it: after them plus this one good peer it
    // is 1, not 3. clientConnected() is only an instantaneous sample and cannot see a peer that
    // was counted and then dropped.
    QCOMPARE(server.connectionGeneration(), quint64{1});
    good_client.join();
    QVERIFY(good_ok.load());
}


// What a peer's dropped connection looks like from its side: a blocking read that fails. Returns
// how long the server took to drop it, or -1 if the read returned data (it was not dropped).
qint64 millisecondsUntilDropped(HANDLE handle) {
    QElapsedTimer timer;
    timer.start();
    char byte = 0;
    DWORD got = 0;
    if (ReadFile(handle, &byte, 1, &got, nullptr) != FALSE && got > 0) {
        return -1;
    }
    return timer.elapsed();
}

// The server's deadline in the two tests below: far longer than the drop they expect, so a server
// that waits for the peer instead of refusing it is plainly red.
constexpr DWORD kPatientDeadlineMs = 30'000;
constexpr qint64 kPromptDropMs = 5000;

}  // namespace

// The hello is the one frame a peer sends before it is trusted, and it was read against the
// 64 MiB native-messaging limit: a length prefix alone made the server allocate up to 64 MiB and
// wait out the deadline for a body that never came. A hello over a few KiB is now refused from
// its length prefix, before anything is allocated.
void BrowserBridgePipeTests::handshake_refusesAnOversizedHelloBeforeReadingIt() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(
        testOptions(dir.filePath(QStringLiteral("r.json")), kPatientDeadlineMs));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();

    constexpr quint32 kClaimedHelloBytes = 60U * 1024U * 1024U;
    qint64 dropped_after_ms = -1;
    int large_allocations = 0;
    {
        const sak::test::LargeAllocationCounter counter;
        std::thread client([&] {
            const HANDLE handle = clientConnect(name);
            if (handle == INVALID_HANDLE_VALUE) {
                return;
            }
            uchar header[4];
            qToLittleEndian<quint32>(kClaimedHelloBytes, header);
            DWORD wrote = 0;
            if (WriteFile(handle, header, sizeof(header), &wrote, nullptr) != FALSE) {
                dropped_after_ms = millisecondsUntilDropped(handle);
            }
            CloseHandle(handle);
        });
        client.join();
        large_allocations = sak::test::LargeAllocationCounter::count();
    }
    QVERIFY2(dropped_after_ms >= 0 && dropped_after_ms < kPromptDropMs,
             qPrintable(QStringLiteral("dropped after %1 ms").arg(dropped_after_ms)));
    QVERIFY2(large_allocations == 0,
             qPrintable(QStringLiteral("%1 allocations of 1 MiB or more for a hello that claimed "
                                       "%2 bytes")
                            .arg(large_allocations)
                            .arg(kClaimedHelloBytes)));
    QCOMPARE(server.connectionGeneration(), quint64{0});

    verifyGoodHandshakeIsAdmittedExactlyOnce(server, name, server.token());
    server.stop();
}

// The peer check ran after the hello was read, so any process that could open the pipe held its
// single instance for the whole deadline and had the server read what it sent. The peer is now
// checked the moment it connects: a process that is not the bridge binary is dropped at once, and
// the real relay is not kept waiting behind it.
void BrowserBridgePipeTests::handshake_dropsAForeignPeerBeforeReadingAnything() {
    QTemporaryDir dir;
    BrowserBridgePipeServer server(
        testOptions(dir.filePath(QStringLiteral("r.json")), kPatientDeadlineMs));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    const QString name = server.pipeName();
    const QString shortName = name.mid(QStringLiteral("\\\\.\\pipe\\").size());

    // Windows PowerShell is the foreign peer: another program, run by the same user. It connects,
    // sends nothing, and reports when the server hangs up on it.
    const QString script = QStringLiteral(
                               "$p = [System.IO.Pipes.NamedPipeClientStream]::new('.', '%1', "
                               "[System.IO.Pipes.PipeDirection]::InOut); $p.Connect(20000); "
                               "[Console]::Out.WriteLine('connected'); [Console]::Out.Flush(); "
                               "$b = [byte[]]::new(256); "
                               "try { while ($p.Read($b, 0, $b.Length) -gt 0) { } } catch { } "
                               "[Console]::Out.WriteLine('dropped'); [Console]::Out.Flush()")
                               .arg(shortName);
    QProcess peer;
    peer.start(QDir(qEnvironmentVariable("SystemRoot"))
                   .filePath(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe")),
               {QStringLiteral("-NoProfile"),
                QStringLiteral("-NonInteractive"),
                QStringLiteral("-Command"),
                script});
    QVERIFY2(peer.waitForStarted(10'000), qPrintable(peer.errorString()));
    QByteArray said;
    QElapsedTimer startup;
    startup.start();
    while (!said.contains("connected") && startup.elapsed() < 30'000) {
        peer.waitForReadyRead(1000);
        said += peer.readAllStandardOutput();
    }
    QVERIFY2(said.contains("connected"), said.constData());
    QElapsedTimer sinceConnect;
    sinceConnect.start();
    while (!said.contains("dropped") && sinceConnect.elapsed() < kPromptDropMs) {
        peer.waitForReadyRead(250);
        said += peer.readAllStandardOutput();
    }
    const bool dropped = said.contains("dropped");
    peer.kill();
    peer.waitForFinished(5000);
    QVERIFY2(dropped,
             qPrintable(QStringLiteral("a foreign peer still held the pipe %1 ms after it "
                                       "connected")
                            .arg(sinceConnect.elapsed())));
    QCOMPARE(server.connectionGeneration(), quint64{0});

    verifyGoodHandshakeIsAdmittedExactlyOnce(server, name, server.token());
    server.stop();
}

QTEST_MAIN(BrowserBridgePipeTests)
#include "test_browser_bridge_pipe.moc"
