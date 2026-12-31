// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_bridge.cpp
/// @brief The bridge's guards (W-D14), with no Chromium loaded: the flood limits (10,000 messages
///        at once and a replay of the 13,476 a render loop sent in 11 s), the minimal proxy the
///        page reaches (its members, both directions, either end going away), the secret guard on
///        what the host posts, and the bridge world's script.

#include "sak/web_host_bridge.h"
#include "sak/web_host_policy.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaMethod>
#include <QPointer>
#include <QSet>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <memory>

using namespace sak;
using namespace sak::web_host;

namespace {

/// The render loop's real flood: 13,476 messages in 11 s.
constexpr int kReplayMessages = 13'476;
constexpr qint64 kReplayMs = 11'000;
constexpr int kBurstMessages = 10'000;
/// A generous bound on the time a guard may take over a flood (it does a hash per message).
constexpr qint64 kFloodBudgetMs = 5000;
/// A canary long enough for the guard, short enough to read.
constexpr auto kCanary = "CANARY-7f3c9e1a-not-a-real-key";

/// A bridge that accepts "saveState", "note" and "echo", and counts what reaches it.
class TestBridge final : public WebHostBridge {
    Q_OBJECT

public:
    using WebHostBridge::WebHostBridge;

protected:
    std::expected<void, QString> validate(const QJsonObject& message) const override {
        const QString type = message.value(QStringLiteral("type")).toString();
        if (type != QLatin1String("saveState") && type != QLatin1String("note") &&
            type != QLatin1String("echo")) {
            return std::unexpected(QStringLiteral("unknown type"));
        }
        return {};
    }
};

/// The in-memory secrets of a vault, as S.A.K.'s store would hand them; counts every read.
class FakeSecrets final : public SecretValueSource {
public:
    explicit FakeSecrets(QStringList values) : m_values(std::move(values)) {}
    [[nodiscard]] QStringList currentSecretValues() const override {
        ++reads;
        return m_values;
    }
    mutable int reads{0};

private:
    QStringList m_values;
};

QString saveState(int number) {
    return QStringLiteral("{\"type\":\"saveState\",\"state\":{\"n\":%1}}").arg(number);
}

/// Every message Qt's handler sees while it lives.
class CapturedLog {
public:
    CapturedLog() : m_previous(installFor(&m_lines)) {}
    ~CapturedLog() {
        qInstallMessageHandler(m_previous);
        s_lines = nullptr;
    }
    CapturedLog(const CapturedLog&) = delete;
    CapturedLog& operator=(const CapturedLog&) = delete;
    CapturedLog(CapturedLog&&) = delete;
    CapturedLog& operator=(CapturedLog&&) = delete;

    [[nodiscard]] const QStringList& lines() const { return m_lines; }

private:
    static void capture(QtMsgType /*type*/,
                        const QMessageLogContext& /*context*/,
                        const QString& text) {
        s_lines->append(text);
    }
    static QtMessageHandler installFor(QStringList* lines) {
        s_lines = lines;
        return qInstallMessageHandler(&CapturedLog::capture);
    }

    static inline QStringList* s_lines = nullptr;
    QStringList m_lines;
    QtMessageHandler m_previous{nullptr};
};

}  // namespace

class WebHostBridgeTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void flood_dropsPastTheRateAndSummarisesOnce();
    void flood_dropsRepeatsOfOneMessage();
    void flood_replayOfTheRenderLoopStaysBounded();
    void proxy_publishesItsThreeMembersOnly();
    void proxy_forwardsBothWays();
    void proxy_saysWhenTheHelloWasAnswered();
    void proxy_survivesEitherEndGoing();
    void secret_refusedNeverSentNeverLogged();
    void secret_lockedOrEmptyVaultPostsNormally();
    void bridgeWorld_scriptSpeaksTheAgreedWire();
};

void WebHostBridgeTest::flood_dropsPastTheRateAndSummarisesOnce() {
    MessageFloodGuard guard;
    const FloodLimits limits;
    QElapsedTimer timer;
    timer.start();
    int passed = 0;
    for (int number = 0; number < kBurstMessages; ++number) {
        passed += guard.admit(0, saveState(number)) == FloodVerdict::Passed ? 1 : 0;
    }
    QVERIFY2(timer.elapsed() < kFloodBudgetMs, qPrintable(QString::number(timer.elapsed())));
    QCOMPARE(passed, limits.per_second);
    // Nothing is said while the window lasts, then one line for all of it, once.
    QVERIFY(!guard.takeSummary(kFloodWindowMs - 1).has_value());
    const auto summary = guard.takeSummary(kFloodWindowMs);
    QVERIFY(summary.has_value());
    QVERIFY2(summary->contains(QString::number(kBurstMessages - limits.per_second)),
             qPrintable(*summary));
    QVERIFY(!guard.takeSummary(kFloodWindowMs).has_value());
    QVERIFY(!guard.takeSummary(2 * kFloodWindowMs).has_value());
    // A new window passes again.
    QCOMPARE(guard.admit(2 * kFloodWindowMs, saveState(0)), FloodVerdict::Passed);
}

void WebHostBridgeTest::flood_dropsRepeatsOfOneMessage() {
    MessageFloodGuard guard;
    const FloodLimits limits;
    const QString same = saveState(1);
    for (int copy = 0; copy < limits.identical_per_second; ++copy) {
        QCOMPARE(guard.admit(0, same), FloodVerdict::Passed);
    }
    QCOMPARE(guard.admit(0, same), FloodVerdict::DroppedRepeated);
    QCOMPARE(guard.admit(0, saveState(2)), FloodVerdict::Passed);
    const auto summary = guard.takeSummary(kFloodWindowMs);
    QVERIFY(summary.has_value());
    QVERIFY2(summary->contains(QStringLiteral("1 repeats")), qPrintable(*summary));
}

void WebHostBridgeTest::flood_replayOfTheRenderLoopStaysBounded() {
    for (const bool identical : {false, true}) {
        TestBridge bridge;
        QSignalSpy accepted(&bridge, &WebHostBridge::messageFromPage);
        QStringList summaries;
        qint64 now = 0;
        WebHostBridgeProxy proxy(
            &bridge,
            {.refuse = [&summaries](const QString& line) { summaries.append(line); },
             .lost = [](const QString&) { QFAIL("the bridge is alive"); }},
            [&now] { return now; });
        QElapsedTimer timer;
        timer.start();
        for (int number = 0; number < kReplayMessages; ++number) {
            now = number * kReplayMs / kReplayMessages;
            proxy.receive(saveState(identical ? 0 : number));
        }
        QVERIFY2(timer.elapsed() < kFloodBudgetMs, qPrintable(QString::number(timer.elapsed())));
        const FloodLimits limits;
        const qint64 windows = kReplayMs / kFloodWindowMs + 1;
        const int cap = identical ? limits.identical_per_second : limits.per_second;
        QVERIFY2(accepted.count() <= windows * cap, qPrintable(QString::number(accepted.count())));
        QVERIFY(accepted.count() >= cap);
        // One line per window at most, never one per message.
        QVERIFY2(summaries.size() <= windows, qPrintable(QString::number(summaries.size())));
        QVERIFY(!summaries.isEmpty());
    }
}

void WebHostBridgeTest::proxy_publishesItsThreeMembersOnly() {
    // What QWebChannel shows the page is this meta-object: its own part holds receive,
    // helloAnswered and hostMessage and nothing else (Qt adds QObject's own, which the page test
    // lists).
    const QMetaObject& meta = WebHostBridgeProxy::staticMetaObject;
    QSet<QByteArray> own;
    for (int index = meta.methodOffset(); index < meta.methodCount(); ++index) {
        own.insert(meta.method(index).name());
    }
    QCOMPARE(own, (QSet<QByteArray>{"receive", "helloAnswered", "hostMessage"}));
    QCOMPARE(meta.propertyCount(), meta.propertyOffset());
    QCOMPARE(meta.enumeratorCount(), meta.enumeratorOffset());
    QCOMPARE(meta.method(meta.indexOfSlot("receive(QString)")).access(), QMetaMethod::Public);
    QCOMPARE(meta.method(meta.indexOfSlot("helloAnswered()")).access(), QMetaMethod::Public);
}

void WebHostBridgeTest::proxy_saysWhenTheHelloWasAnswered() {
    // The bridge world calls helloAnswered right after it posts host-ready: the consumer's bridge
    // says hostReady, and the consumer sends the page's first state to a page that listens.
    TestBridge bridge;
    QSignalSpy ready(&bridge, &WebHostBridge::hostReady);
    QSignalSpy accepted(&bridge, &WebHostBridge::messageFromPage);
    QStringList summaries;
    WebHostBridgeProxy proxy(
        &bridge,
        {.refuse = [&summaries](const QString& summary) { summaries.append(summary); }, .lost = {}},
        [] { return qint64{0}; });
    proxy.helloAnswered();
    QCOMPARE(ready.count(), 1);
    QCOMPARE(accepted.count(), 0);
    // A page that says hello in a loop is held to the flood guard's repeat limit in one window.
    const FloodLimits limits;
    for (int index = 0; index < 2 * limits.identical_per_second; ++index) {
        proxy.helloAnswered();
    }
    QCOMPARE(ready.count(), limits.identical_per_second);
    // The consumer's bridge gone: nothing is called on it.
    auto gone = std::make_unique<TestBridge>();
    WebHostBridgeProxy orphan(gone.get(), {.refuse = {}, .lost = {}});
    gone.reset();
    orphan.helloAnswered();
    QVERIFY(!orphan.attached());
}

void WebHostBridgeTest::proxy_forwardsBothWays() {
    TestBridge bridge;
    QSignalSpy accepted(&bridge, &WebHostBridge::messageFromPage);
    QSignalSpy refused(&bridge, &WebHostBridge::refused);
    WebHostBridgeProxy proxy(&bridge, {.refuse = {}, .lost = {}});
    QSignalSpy to_page(&proxy, &WebHostBridgeProxy::hostMessage);
    QVERIFY(proxy.attached());
    proxy.receive(QStringLiteral("{\"type\":\"note\",\"text\":\"hi\"}"));
    QCOMPARE(accepted.count(), 1);
    proxy.receive(QStringLiteral("{\"sak\":\"hello\"}"));
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(refused.count(), 1);
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("echo")}});
    QCOMPARE(to_page.count(), 1);
    QCOMPARE(QJsonDocument::fromJson(to_page.first().at(0).toString().toUtf8())
                 .object()
                 .value(QStringLiteral("type"))
                 .toString(),
             QStringLiteral("echo"));
}

void WebHostBridgeTest::proxy_survivesEitherEndGoing() {
    // The consumer's bridge goes: the proxy stops, says so once, and calls nothing on it.
    auto bridge = std::make_unique<TestBridge>();
    QStringList lost;
    WebHostBridgeProxy proxy(bridge.get(), {.refuse = {}, .lost = [&lost](const QString& why) {
                                                lost.append(why);
                                            }});
    bridge.reset();
    QCOMPARE(lost.size(), 1);
    QVERIFY(!proxy.attached());
    proxy.receive(QStringLiteral("{\"type\":\"note\"}"));
    proxy.receive(QStringLiteral("{\"type\":\"note\"}"));
    QCOMPARE(lost.size(), 1);

    // The proxy goes (the page called deleteLater, or the view deleted it): the bridge still posts,
    // and nothing calls into the dead proxy.
    TestBridge alive;
    QSignalSpy refused(&alive, &WebHostBridge::refused);
    auto* doomed = new WebHostBridgeProxy(&alive, {.refuse = {}, .lost = [](const QString&) {
                                                       QFAIL("the bridge is alive");
                                                   }});
    QPointer<WebHostBridgeProxy> watch(doomed);
    delete doomed;
    QVERIFY(watch.isNull());
    QSignalSpy sent(&alive, &WebHostBridge::hostMessage);
    alive.postToPage({{QStringLiteral("type"), QStringLiteral("echo")}});
    QCOMPARE(sent.count(), 1);
    QCOMPARE(refused.count(), 0);
}

void WebHostBridgeTest::secret_refusedNeverSentNeverLogged() {
    const QString canary = QLatin1String(kCanary);
    FakeSecrets secrets({canary, QStringLiteral("short")});
    TestBridge bridge;
    bridge.setSecretValueSource(&secrets);
    QSignalSpy sent(&bridge, &WebHostBridge::hostMessage);
    QStringList reasons;
    // As the view does: every refusal is logged.
    connect(&bridge, &WebHostBridge::refused, &bridge, [&reasons](const QString& reason) {
        reasons.append(reason);
        qWarning("Web host (test): %s", qPrintable(reason));
    });
    CapturedLog log;
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("note")},
                       {QStringLiteral("text"), QStringLiteral("key is %1 here").arg(canary)}});
    bridge.postToPage(
        {{QStringLiteral("type"), QStringLiteral("note")},
         {QStringLiteral("deep"), QJsonArray{QJsonObject{{QStringLiteral("v"), canary}}}}});
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("note")}, {canary, 1}});
    QCOMPARE(sent.count(), 0);
    QCOMPARE(reasons.size(), 3);
    for (const QString& reason : reasons) {
        QCOMPARE(reason,
                 QStringLiteral("to-page message refused: contained a credential (type 'note')"));
    }
    for (const QString& line : log.lines()) {
        QVERIFY2(!line.contains(canary), "the canary reached the log");
    }
    QCOMPARE(log.lines().size(), 3);
    // A value shorter than kMinGuardedSecretChars is not matched.
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("note")},
                       {QStringLiteral("text"), QStringLiteral("a short word")}});
    QCOMPARE(sent.count(), 1);
}

void WebHostBridgeTest::secret_lockedOrEmptyVaultPostsNormally() {
    // A locked or empty vault hands over nothing: messages post, nothing is unlocked or asked.
    FakeSecrets locked({});
    TestBridge bridge;
    bridge.setSecretValueSource(&locked);
    QSignalSpy sent(&bridge, &WebHostBridge::hostMessage);
    QSignalSpy refused(&bridge, &WebHostBridge::refused);
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("note")},
                       {QStringLiteral("text"), QLatin1String(kCanary)}});
    QCOMPARE(sent.count(), 1);
    QCOMPARE(refused.count(), 0);
    QCOMPARE(locked.reads, 1);
    // No source at all: the same.
    bridge.setSecretValueSource(nullptr);
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("note")}});
    QCOMPARE(sent.count(), 2);
    QVERIFY(!carriesSecret({{QStringLiteral("type"), QStringLiteral("note")}}, {}));
}

void WebHostBridgeTest::bridgeWorld_scriptSpeaksTheAgreedWire() {
    const QString script = bridgeWorldScript();
    // The strings agreed with the chat lane, filled in from one place.
    QVERIFY(script.contains(QStringLiteral("const toHost = 'sak-to-host';")));
    QVERIFY(script.contains(QStringLiteral("const toPage = 'sak-to-page';")));
    QVERIFY(script.contains(QStringLiteral("const hostReady = '{\"sak\":\"host-ready\"}';")));
    // The host hears each answered hello, right after the page does.
    QVERIFY(script.contains(QStringLiteral("const answered = 'helloAnswered';")));
    QCOMPARE(script.count(QStringLiteral("post(hostReady); bridge[answered]();")), 2);
    QCOMPARE(script.count(QStringLiteral("post(hostReady)")), 2);
    QVERIFY(script.contains(QStringLiteral("channel.objects['bridge']")));
    QVERIFY(!script.contains(QLatin1Char('%')));
    // It listens for the page's events only, never for its own (no loop).
    QCOMPARE(script.count(QStringLiteral("addEventListener(")), 1);
    QVERIFY(script.contains(QStringLiteral("document.addEventListener(toHost,")));
    // Only a string detail; the hello is answered here, never forwarded.
    QVERIFY(script.contains(QStringLiteral("typeof text === 'string'")));
    QVERIFY(script.contains(QStringLiteral("message.sak === 'hello'")));
}

QTEST_GUILESS_MAIN(WebHostBridgeTest)
#include "test_web_host_bridge.moc"
