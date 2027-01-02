// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_pages.cpp
/// @brief Live pages in WebHostView (label web-runtime: runs only where QtWebEngine loads; W0).
///
/// UNTRUSTED content with a planted remote image, a script, a form post, a meta refresh and links
/// stays inert (no request reaches the listener its references name; the CSP's refusal is seen;
/// file:, javascript:, data: and unknown-scheme links reach the consumer as refused); a cid: image
/// renders on white; repeated content replaces the last and says when it is ready; a TRUSTED page's
/// edge is the panel's window color in light and dark; a TRUSTED page (qrc:, W-D10) reaches
/// nothing but its own prefix, and the channel only from the bridge's own world (W-D14), which
/// survives its proxy being deleted; no permission is ever granted; no inspector opens; with
/// QTWEBENGINE_REMOTE_DEBUGGING set no view starts and no port listens (W-D13); both profiles are
/// what the policy says, and two TRUSTED consumers never share a profile. Each case runs a real
/// Chromium page; the fixture font is the application font.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/web_host_loader.h"
#include "sak/web_host_view.h"
#include "sak/windows11_theme.h"

#include "../support/web_host_page_suite.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QEventLoop>
#include <QFont>
#include <QFontDatabase>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWebChannel>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineSettings>
#include <QWebEngineView>

#include <cstdio>
#include <memory>
#include <mutex>

using namespace sak;

namespace {

constexpr int kLoadTimeoutMs = 30'000;
constexpr int kPaintTimeoutMs = 10'000;
constexpr int kSettleMs = 2500;
constexpr int kScriptTimeoutMs = 10'000;
constexpr int kWindowWidth = 480;
constexpr int kWindowHeight = 320;
constexpr int kImageSide = 40;
constexpr int kEdgeInset = 2;
constexpr int kColorTolerance = 2;
constexpr int kRedFloor = 230;
constexpr int kOtherChannelCeiling = 25;
constexpr int kWhiteFloor = 250;
constexpr int kPermissionSettleMs = 5000;
constexpr int kChildTimeoutMs = 60'000;
constexpr int kChildAliveMs = 4000;
constexpr quint16 kDebuggingPort = 9333;
/// Refusals enough to spend the view's cap on logging them one by one (64), with some to spare.
constexpr int kRefusalsPastTheCap = 70;
constexpr int kRendererExitCode = 9;
/// The bridge's own world (web_host_internal.h: QWebEngineScript::UserWorld + 1).
constexpr quint32 kBridgeWorld = QWebEngineScript::UserWorld + 1;
constexpr auto kDebuggingChildArgument = "--remote-debugging-child";
constexpr auto kChildRefusedMarker = "CHILD REFUSED: ";

class PageBridge final : public WebHostBridge {
    Q_OBJECT

public:
    using WebHostBridge::WebHostBridge;

protected:
    std::expected<void, QString> validate(const QJsonObject& message) const override {
        const QString type = message.value(QStringLiteral("type")).toString();
        if (type != QLatin1String("ready") && type != QLatin1String("echoed")) {
            return std::unexpected(QStringLiteral("not a test page message"));
        }
        return {};
    }
};

/// A shown window holding one view, as a panel would.
struct Host {
    std::unique_ptr<QWidget> window;
    WebHostView* view{nullptr};
};

Host makeHost(WebHostProfile profile) {
    Host host;
    host.window = std::make_unique<QWidget>();
    host.window->resize(kWindowWidth, kWindowHeight);
    auto* layout = new QVBoxLayout(host.window.get());
    layout->setContentsMargins(QMargins());
    host.view = new WebHostView(profile, sak::webHostServices(), host.window.get());
    layout->addWidget(host.view);
    host.window->show();
    return host;
}

QWebEngineView* engineView(WebHostView* view) {
    return view->findChild<QWebEngineView*>();
}

QVariant runInWorld(QWebEnginePage* page, const QString& script, quint32 world) {
    QVariant result;
    QEventLoop loop;
    page->runJavaScript(script, world, [&](const QVariant& value) {
        result = value;
        loop.quit();
    });
    QTimer::singleShot(kScriptTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
}

QVariant runInApplicationWorld(QWebEnginePage* page, const QString& script) {
    return runInWorld(page, script, QWebEngineScript::ApplicationWorld);
}

/// The center of the element with id @p id, in the view's coordinates.
QPoint centreOf(QWebEnginePage* page, const char* id) {
    const QJsonObject rect =
        QJsonDocument::fromJson(
            runInApplicationWorld(
                page,
                QStringLiteral(
                    "JSON.stringify(document.getElementById('%1').getBoundingClientRect())")
                    .arg(QLatin1String(id)))
                .toString()
                .toUtf8())
            .object();
    return {
        rect.value(QStringLiteral("x")).toInt() + rect.value(QStringLiteral("width")).toInt() / 2,
        rect.value(QStringLiteral("y")).toInt() + rect.value(QStringLiteral("height")).toInt() / 2};
}

/// What the bridge world says about itself (web_host::bridgeWorldScript's sakBridgeStatus).
QJsonObject bridgeStatus(QWebEnginePage* page) {
    return QJsonDocument::fromJson(
               runInWorld(page, QStringLiteral("sakBridgeStatus()"), kBridgeWorld)
                   .toString()
                   .toUtf8())
        .object();
}

/// The data: document showContent loads for @p content: the same policy call the view makes.
QUrl documentUrlOf(const WebHostContent& content) {
    return web_host::inlineContentDocument(content).value().url;
}

WebHostContent htmlContent(const QString& html) {
    return {.html = html, .images = {}, .plain_text = {}};
}

QImage grabbed(WebHostView* view) {
    return engineView(view)->grab().toImage();
}

QColor pixelAt(WebHostView* view, int x, int y) {
    const QImage image = grabbed(view);
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(static_cast<int>(x * ratio), static_cast<int>(y * ratio));
}

bool closeTo(const QColor& seen, const QColor& wanted) {
    return qAbs(seen.red() - wanted.red()) <= kColorTolerance &&
           qAbs(seen.green() - wanted.green()) <= kColorTolerance &&
           qAbs(seen.blue() - wanted.blue()) <= kColorTolerance;
}

bool edgesAre(WebHostView* view, const QColor& wanted) {
    const QSize size = engineView(view)->size();
    return closeTo(pixelAt(view, kEdgeInset, kEdgeInset), wanted) &&
           closeTo(pixelAt(view, size.width() - kEdgeInset - 1, size.height() - kEdgeInset - 1),
                   wanted);
}

QByteArray redPng() {
    QImage image(kImageSide, kImageSide, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

WebHostBundle testBundle() {
    return {.qrc_prefix = QStringLiteral("/web/test/"), .entry = QStringLiteral("index.html")};
}

/// A second consumer: another bundle, its own prefix.
WebHostBundle otherBundle() {
    return {.qrc_prefix = QStringLiteral("/web/other/"), .entry = QStringLiteral("index.html")};
}

QString joined(const QSignalSpy& spy) {
    QStringList lines;
    for (const QList<QVariant>& call : spy) {
        lines.append(call.at(0).toString());
    }
    return lines.join(QLatin1Char('\n'));
}

void setTheme(ui::AppThemeMode mode) {
    ui::applyWindows11Theme(*qobject_cast<QApplication*>(QCoreApplication::instance()), mode);
}

}  // namespace

class WebHostPagesTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void untrustedPage_staysInert();
    void untrustedPage_showsCidImage();
    void untrustedPage_replacesContentAndSaysWhenReady();
    void trustedPage_meetsThePanelWithoutASeam();
    void trustedPage_isLocalOnlyAndBridged();
    void trustedPage_channelOnlyInTheBridgeWorld();
    void trustedPage_survivesItsProxyBeingDeleted();
    void permissions_areNeverGranted();
    void inspector_neverOpens();
    void remoteDebugging_noViewAndNoPort();
    void profiles_areWhatThePolicySays();
    void misuse_isRefused();
    void lazyStart_restoresTheWorkingDirectory();
    void trustedConsumers_getProfilesOfTheirOwn();
    void handle_forwardsTheViewAndDropsItsSinksWhenGone();
    void handle_saysPageGoneOnlyForAStoppedRenderer_loggedPastTheCap();
    void initTestCase();
    void cleanup();
};

namespace {

QtMessageHandler g_test_handler = nullptr;
std::mutex g_csp_mutex;

/// The page console's Content Security Policy refusals since the last clear: QWebEnginePage logs
/// console messages in the "js" category, and WebHostPage keeps that default.
QStringList& cspViolations() {
    static QStringList violations;
    return violations;
}

void clearCspViolations() {
    const std::scoped_lock lock(g_csp_mutex);
    cspViolations().clear();
}

QString cspViolationText() {
    const std::scoped_lock lock(g_csp_mutex);
    return cspViolations().join(QLatin1Char('\n'));
}

/// Each Qt message reaches the test log with its category, so a W0 run names the category of
/// Chromium's offscreen "SKIA: Failed to begin write access" warnings (the rule that silences it
/// goes in the tests' CTest environment, never in product code).
void withCategory(QtMsgType type, const QMessageLogContext& context, const QString& text) {
    const QString line = QStringLiteral("[%1] %2").arg(
        QLatin1String(context.category != nullptr ? context.category : ""), text);
    if (context.category != nullptr && qstrcmp(context.category, "js") == 0 &&
        text.contains(QLatin1String("Content Security Policy"))) {
        const std::scoped_lock lock(g_csp_mutex);
        cspViolations().append(text);
    }
    if (g_test_handler != nullptr) {
        g_test_handler(type, context, line);
    }
}

}  // namespace

void WebHostPagesTest::initTestCase() {
    g_test_handler = qInstallMessageHandler(withCategory);
}

void WebHostPagesTest::cleanup() {
    setTheme(ui::AppThemeMode::Light);
}

namespace {

/// The inert page's content: every remote reference names @p remote (a listener on this PC); a
/// web link and four links no browser may open, each a block a click can find.
WebHostContent inertContent(const QString& remote) {
    const QString link_style =
        QStringLiteral("style=\"display:block;width:300px;height:28px;font-size:20px\"");
    WebHostContent content;
    content.html = QStringLiteral(
                       "<html><head><title>inert</title>"
                       "<meta http-equiv=\"refresh\" content=\"1;url=%1/refreshed\"></head>"
                       "<body style=\"margin:0\">"
                       "<a id=\"l\" href=\"https://example.invalid/clicked\" %2>link</a>"
                       "<img src=\"%1/remote.png\" width=\"10\" height=\"10\">"
                       "<script>document.title = 'script ran';</script>"
                       "<form id=\"f\" action=\"%1/post\" method=\"post\"><input name=\"a\" "
                       "value=\"b\"></form>"
                       "<a id=\"r1\" href=\"file:///C:/Windows/win.ini\" %2>file</a>"
                       "<a id=\"r2\" href=\" JaVa&#x53;cript:alert(1)\" %2>script</a>"
                       "<a id=\"r3\" href=\"data:text/html,&lt;p&gt;x\" %2>data</a>"
                       "<a id=\"r4\" href=\"ms-settings:privacy\" %2>unknown</a>"
                       "</body></html>")
                       .arg(remote, link_style);
    return content;
}

/// Clicks each refused link of inertContent: each reaches the consumer as refused, with the link
/// the email wrote and a reason (R7, H2), and the page stays where it is.
void clickRefusedLinks(WebHostView* view, QSignalSpy& refused_links, const QUrl& document) {
    struct RefusedClick {
        const char* id;
        const char* link;
    };
    QWebEnginePage* page = engineView(view)->page();
    QWidget* target = engineView(view)->focusProxy();
    for (const RefusedClick click : {RefusedClick{"r1", "file:///C:/Windows/win.ini"},
                                     RefusedClick{"r2", "JaVaScript:alert(1)"},
                                     RefusedClick{"r3", "data:text/html,<p>x"},
                                     RefusedClick{"r4", "ms-settings:privacy"}}) {
        const qsizetype before = refused_links.count();
        QTest::mouseClick(target, Qt::LeftButton, Qt::NoModifier, centreOf(page, click.id));
        QTRY_COMPARE_WITH_TIMEOUT(refused_links.count(), before + 1, kPaintTimeoutMs);
        QCOMPARE(refused_links.last().at(0).toUrl(), QUrl(QString::fromUtf8(click.link)));
        QVERIFY(!refused_links.last().at(1).toString().isEmpty());
        QCOMPARE(page->url(), document);
    }
}

}  // namespace

void WebHostPagesTest::untrustedPage_staysInert() {
    // A listener on this PC that every remote reference of the content names: inert means it
    // never hears from the page, whichever guard stopped it.
    QTcpServer listener;
    QVERIFY(listener.listen(QHostAddress::LocalHost));
    QSignalSpy connected(&listener, &QTcpServer::newConnection);
    const QString remote = QStringLiteral("http://127.0.0.1:%1").arg(listener.serverPort());
    Host host = makeHost(WebHostProfile::Untrusted);
    QSignalSpy linked(host.view, &WebHostView::linkActivated);
    QSignalSpy loaded(host.view, &WebHostView::loadFinished);
    QSignalSpy refused_links(host.view, &WebHostView::linkRefused);
    const WebHostContent content = inertContent(remote);
    const QUrl document = documentUrlOf(content);
    clearCspViolations();
    const ShowContentResult shown = host.view->showContent(content);
    QVERIFY2(shown.ok, qPrintable(shown.error));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kLoadTimeoutMs);
    QVERIFY(loaded.first().at(0).toBool());
    QTest::qWait(kSettleMs);

    QWebEnginePage* page = engineView(host.view)->page();
    QCOMPARE(page->url(), document);
    QCOMPARE(runInApplicationWorld(page, QStringLiteral("document.title")).toString(),
             QStringLiteral("inert"));
    // The CSP refused the remote image in the page itself (Chromium reports that on the console,
    // never as a failed request), and nothing reached the network.
    const QString violations = cspViolationText();
    QVERIFY2(violations.contains(remote + QStringLiteral("/remote.png")), qPrintable(violations));

    runInApplicationWorld(page, QStringLiteral("document.getElementById('f').submit(); 1"));
    QTest::qWait(kSettleMs);
    QCOMPARE(page->url(), document);

    QWidget* target = engineView(host.view)->focusProxy();
    QVERIFY(target != nullptr);
    QTest::mouseClick(target, Qt::LeftButton, Qt::NoModifier, centreOf(page, "l"));
    QTRY_COMPARE_WITH_TIMEOUT(linked.count(), 1, kPaintTimeoutMs);
    QCOMPARE(linked.first().at(0).toUrl(), QUrl(QStringLiteral("https://example.invalid/clicked")));
    QTest::qWait(kSettleMs);
    QCOMPARE(page->url(), document);

    // A link no browser may open reaches the consumer as refused (H2): the content builder wrote
    // each as a placeholder, because Chromium blocks a click on them inside the page, unreported.
    clickRefusedLinks(host.view, refused_links, document);
    if (QTest::currentTestFailed()) {
        return;
    }
    QCOMPARE(linked.count(), 1);
    QTest::qWait(kSettleMs);
    QCOMPARE(connected.count(), 0);
}

void WebHostPagesTest::untrustedPage_showsCidImage() {
    // Dark theme: content is still shown on white (R4); the image is the carried one.
    setTheme(ui::AppThemeMode::Dark);
    Host host = makeHost(WebHostProfile::Untrusted);
    QSignalSpy ready(host.view, &WebHostView::contentReady);
    WebHostContent content;
    content.html = QStringLiteral(
        "<html><body style=\"margin:0\">"
        "<img src=\"cid:red@test\" width=\"40\" height=\"40\" style=\"display:block\">"
        "</body></html>");
    content.images = {{.cid = QStringLiteral("<red@test>"),
                       .mime = QStringLiteral("image/png"),
                       .bytes = redPng()}};
    const ShowContentResult shown = host.view->showContent(content);
    QVERIFY2(shown.ok, qPrintable(shown.error));
    QVERIFY(!shown.text_only);
    QCOMPARE(shown.left_out, 0);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, kLoadTimeoutMs);
    QVERIFY(ready.first().at(0).toBool());
    const auto isRed = [&host] {
        const QColor seen = pixelAt(host.view, kImageSide / 2, kImageSide / 2);
        return seen.red() >= kRedFloor && seen.green() <= kOtherChannelCeiling &&
               seen.blue() <= kOtherChannelCeiling;
    };
    QTRY_VERIFY_WITH_TIMEOUT(isRed(), kPaintTimeoutMs);
    const QSize size = engineView(host.view)->size();
    const QColor corner =
        pixelAt(host.view, size.width() - kEdgeInset - 1, size.height() - kEdgeInset - 1);
    QVERIFY2(corner.red() >= kWhiteFloor && corner.green() >= kWhiteFloor &&
                 corner.blue() >= kWhiteFloor,
             qPrintable(corner.name()));
}

void WebHostPagesTest::untrustedPage_replacesContentAndSaysWhenReady() {
    // R1-R3: one view, content after content; each showContent's own document reports ready
    // once, the last one wins, and what was left out is said.
    Host host = makeHost(WebHostProfile::Untrusted);
    QSignalSpy ready(host.view, &WebHostView::contentReady);
    const WebHostContent first = htmlContent(QStringLiteral("<p id=\"m\">first</p>"));
    WebHostContent second =
        htmlContent(QStringLiteral("<p id=\"m\">second</p><img src=\"cid:svg\">"));
    second.images = {{.cid = QStringLiteral("svg"),
                      .mime = QStringLiteral("image/svg+xml"),
                      .bytes = QByteArrayLiteral("<svg/>")}};
    QVERIFY(host.view->showContent(first).ok);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, kLoadTimeoutMs);
    const ShowContentResult shown = host.view->showContent(second);
    QVERIFY2(shown.ok, qPrintable(shown.error));
    QCOMPARE(shown.left_out, 1);
    QCOMPARE(shown.reasons.size(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, kLoadTimeoutMs);
    QVERIFY(ready.last().at(0).toBool());
    QWebEnginePage* page = engineView(host.view)->page();
    QCOMPARE(page->url(), documentUrlOf(second));
    QCOMPARE(runInApplicationWorld(page, QStringLiteral("document.getElementById('m').textContent"))
                 .toString(),
             QStringLiteral("second"));
    // Two at once: only the last reports ready.
    QVERIFY(host.view->showContent(first).ok);
    QVERIFY(host.view->showContent(second).ok);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 3, kLoadTimeoutMs);
    QTest::qWait(kSettleMs);
    QCOMPARE(ready.count(), 3);
    QCOMPARE(page->url(), documentUrlOf(second));
}

void WebHostPagesTest::trustedPage_meetsThePanelWithoutASeam() {
    Host host = makeHost(WebHostProfile::Trusted);
    PageBridge bridge;
    QSignalSpy messages(&bridge, &WebHostBridge::messageFromPage);
    const auto loaded = host.view->loadBundle(testBundle(), &bridge);
    QVERIFY2(loaded.has_value(), loaded.has_value() ? "" : qPrintable(loaded.error()));
    QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), kLoadTimeoutMs);
    const QColor light = QApplication::palette().color(QPalette::Window);
    QTRY_VERIFY_WITH_TIMEOUT(edgesAre(host.view, light), kPaintTimeoutMs);

    setTheme(ui::AppThemeMode::Dark);
    const QColor dark = QApplication::palette().color(QPalette::Window);
    QVERIFY(dark != light);
    QTRY_VERIFY_WITH_TIMEOUT(edgesAre(host.view, dark), kPaintTimeoutMs);
}

void WebHostPagesTest::trustedPage_isLocalOnlyAndBridged() {
    Host host = makeHost(WebHostProfile::Trusted);
    PageBridge bridge;
    QSignalSpy messages(&bridge, &WebHostBridge::messageFromPage);
    QSignalSpy host_ready(&bridge, &WebHostBridge::hostReady);
    const auto loaded = host.view->loadBundle(testBundle(), &bridge);
    QVERIFY2(loaded.has_value(), loaded.has_value() ? "" : qPrintable(loaded.error()));
    QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), kLoadTimeoutMs);
    const QJsonObject ready = messages.first().at(0).toJsonObject();
    QCOMPARE(ready.value(QStringLiteral("type")).toString(), QStringLiteral("ready"));
    // The page sent "ready" on host-ready: the host heard that hello answered, once.
    QCOMPARE(host_ready.count(), 1);
    // No inline script runs, fetch() has no connect-src, and the page's world has no channel.
    QCOMPARE(ready.value(QStringLiteral("inlineScriptRan")).toBool(), false);
    QCOMPARE(ready.value(QStringLiteral("fetched")).toString(), QStringLiteral("refused"));
    QCOMPARE(ready.value(QStringLiteral("qtInPageWorld")).toString(), QStringLiteral("undefined"));

    // What the bridge world sees: one object, the proxy's receive and hostMessage, and the four
    // events the page sent before its hello dropped. W0 records which of QObject's own Qt adds.
    QWebEnginePage* page = engineView(host.view)->page();
    const QJsonObject status = bridgeStatus(page);
    QVERIFY(status.value(QStringLiteral("ready")).toBool());
    QCOMPARE(status.value(QStringLiteral("objects")).toArray(),
             QJsonArray{QStringLiteral("bridge")});
    QVERIFY(status.value(QStringLiteral("dropped")).toInt() >= 4);
    const QJsonArray members = status.value(QStringLiteral("members")).toArray();
    std::printf("bridge members as the page's bridge world sees them: %s\n",
                QJsonDocument(members).toJson(QJsonDocument::Compact).constData());
    QVERIFY(members.contains(QStringLiteral("receive")));
    QVERIFY(members.contains(QStringLiteral("helloAnswered")));
    QVERIFY(members.contains(QStringLiteral("hostMessage")));
    for (const char* hidden :
         {"postToPage", "validate", "messageFromPage", "refused", "setSecretValueSource"}) {
        QVERIFY2(!members.contains(QLatin1String(hidden)), hidden);
    }

    bridge.postToPage(
        {{QStringLiteral("type"), QStringLiteral("echo")},
         {QStringLiteral("text"), QStringLiteral("hi password=hunter2-long-enough")}});
    QTRY_COMPARE_WITH_TIMEOUT(messages.count(), 2, kPaintTimeoutMs);
    const QJsonObject echoed = messages.last().at(0).toJsonObject();
    QCOMPARE(echoed.value(QStringLiteral("type")).toString(), QStringLiteral("echoed"));
    QVERIFY(echoed.value(QStringLiteral("text")).toString().startsWith(QStringLiteral("hi ")));
    QVERIFY(!echoed.value(QStringLiteral("text")).toString().contains(QStringLiteral("hunter2")));
}

void WebHostPagesTest::trustedPage_channelOnlyInTheBridgeWorld() {
    // W-D14: the transport exists in the bridge's own world and nowhere else.
    Host host = makeHost(WebHostProfile::Trusted);
    PageBridge bridge;
    QSignalSpy messages(&bridge, &WebHostBridge::messageFromPage);
    QVERIFY(host.view->loadBundle(testBundle(), &bridge).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), kLoadTimeoutMs);
    QWebEnginePage* page = engineView(host.view)->page();
    QCOMPARE(runInWorld(page, QStringLiteral("typeof qt"), QWebEngineScript::MainWorld).toString(),
             QStringLiteral("undefined"));
    QCOMPARE(runInApplicationWorld(page, QStringLiteral("typeof qt")).toString(),
             QStringLiteral("undefined"));
    QCOMPARE(
        runInWorld(page, QStringLiteral("typeof qt.webChannelTransport"), kBridgeWorld).toString(),
        QStringLiteral("object"));
    QCOMPARE(runInWorld(page, QStringLiteral("typeof sakBridgeStatus"), QWebEngineScript::MainWorld)
                 .toString(),
             QStringLiteral("undefined"));
}

void WebHostPagesTest::trustedPage_survivesItsProxyBeingDeleted() {
    // If QWebChannel offers QObject's deleteLater to the bridge world, calling it ends the
    // bridge: the view says so once, shows a plain message and Retry, and Retry brings the page
    // back with a new proxy. If it does not offer it, the page simply stays bridged.
    Host host = makeHost(WebHostProfile::Trusted);
    PageBridge bridge;
    QSignalSpy messages(&bridge, &WebHostBridge::messageFromPage);
    QSignalSpy failed(host.view, &WebHostView::pageFailed);
    QVERIFY(host.view->loadBundle(testBundle(), &bridge).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), kLoadTimeoutMs);
    QWebEnginePage* page = engineView(host.view)->page();
    runInWorld(page,
               QStringLiteral(
                   "new QWebChannel(qt.webChannelTransport, function (channel) {"
                   "  const target = channel.objects.bridge;"
                   "  window.sakDeleteProbe = typeof target.deleteLater;"
                   "  if (typeof target.deleteLater === 'function') { target.deleteLater(); }"
                   "}); 1"),
               kBridgeWorld);
    QTRY_VERIFY_WITH_TIMEOUT(
        !runInWorld(page, QStringLiteral("window.sakDeleteProbe || ''"), kBridgeWorld)
             .toString()
             .isEmpty(),
        kPaintTimeoutMs);
    const QString offered =
        runInWorld(page, QStringLiteral("window.sakDeleteProbe"), kBridgeWorld).toString();
    std::printf("deleteLater offered to the bridge world: %s\n", qPrintable(offered));
    if (offered != QLatin1String("function")) {
        return;
    }
    QTRY_VERIFY_WITH_TIMEOUT(joined(failed).contains(QStringLiteral("destroyed")), kPaintTimeoutMs);
    auto* retry = host.view->findChild<QPushButton*>();
    QVERIFY(retry != nullptr);
    const qsizetype before = messages.count();
    retry->click();
    QTRY_VERIFY_WITH_TIMEOUT(messages.count() > before, kLoadTimeoutMs);
    QCOMPARE(messages.last().at(0).toJsonObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("ready"));
}

void WebHostPagesTest::permissions_areNeverGranted() {
    // Item 6: no permissionRequested handler (Qt's QWebEnginePermission does not link, plan
    // section 3): every request is refused or left unanswered, never granted, and nothing asks.
    Host host = makeHost(WebHostProfile::Trusted);
    PageBridge bridge;
    QSignalSpy messages(&bridge, &WebHostBridge::messageFromPage);
    QVERIFY(host.view->loadBundle(testBundle(), &bridge).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), kLoadTimeoutMs);
    QWebEnginePage* page = engineView(host.view)->page();
    runInApplicationWorld(page, QStringLiteral(R"JS(
      window.sakPermissions = {};
      const note = function (name, value) { window.sakPermissions[name] = value; };
      const ask = function (name, start) {
        note(name, 'pending');
        try {
          Promise.resolve(start()).then(function (v) { note(name, 'granted:' + v); },
                                        function (e) { note(name, 'denied:' + e.name); });
        } catch (e) { note(name, 'denied:' + e.name); }
      };
      ask('geolocation', function () { return new Promise(function (ok, no) {
        navigator.geolocation.getCurrentPosition(function () { ok('position'); }, no); }); });
      ask('notifications', function () { return Notification.requestPermission().then(function (v) {
        if (v === 'granted') { return v; } throw { name: v }; }); });
      ask('clipboard-read', function () { return navigator.clipboard.readText(); });
      ask('clipboard-write', function () { return navigator.clipboard.writeText('x'); });
      ask('camera-microphone', function () {
        return navigator.mediaDevices.getUserMedia({ audio: true, video: true }); });
      ask('screen', function () { return navigator.mediaDevices.getDisplayMedia({ video: true }); });
      1)JS"));
    QTest::qWait(kPermissionSettleMs);
    const QJsonObject results =
        QJsonDocument::fromJson(
            runInApplicationWorld(page, QStringLiteral("JSON.stringify(window.sakPermissions)"))
                .toString()
                .toUtf8())
            .object();
    std::printf("permission results: %s\n",
                QJsonDocument(results).toJson(QJsonDocument::Compact).constData());
    QCOMPARE(results.size(), 6);
    for (auto it = results.constBegin(); it != results.constEnd(); ++it) {
        QVERIFY2(!it.value().toString().startsWith(QStringLiteral("granted")),
                 qPrintable(it.key()));
    }
}

void WebHostPagesTest::inspector_neverOpens() {
    // W-D13: no inspector by any action, and no DevTools page.
    Host host = makeHost(WebHostProfile::Trusted);
    PageBridge bridge;
    QSignalSpy loaded(host.view, &WebHostView::loadFinished);
    QVERIFY(host.view->loadBundle(testBundle(), &bridge).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), kLoadTimeoutMs);
    QWebEnginePage* page = engineView(host.view)->page();
    for (const QWebEnginePage::WebAction action :
         {QWebEnginePage::InspectElement, QWebEnginePage::ViewSource, QWebEnginePage::SavePage}) {
        QVERIFY(!page->action(action)->isEnabled());
        page->triggerAction(action);
    }
    QTest::qWait(kSettleMs);
    QVERIFY(page->devToolsPage() == nullptr);
}

void WebHostPagesTest::remoteDebugging_noViewAndNoPort() {
    // W-D13: with the variable set, prepare refuses; the view gives the pinned words instead of a
    // page, the rest of the program runs, and nothing listens on the port asked for.
    QProcess child;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("QTWEBENGINE_REMOTE_DEBUGGING"),
                       QStringLiteral("127.0.0.1:%1").arg(kDebuggingPort));
    child.setProcessEnvironment(environment);
    child.setWorkingDirectory(app_paths::childWorkingDirectory());
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(QCoreApplication::applicationFilePath(),
                {QLatin1String(kDebuggingChildArgument),
                 QStringLiteral("-platform"),
                 QStringLiteral("offscreen")});
    QVERIFY(child.waitForStarted(kChildTimeoutMs));
    QByteArray output;
    QTRY_VERIFY_WITH_TIMEOUT((output += child.readAll()).contains(kChildRefusedMarker),
                             kChildTimeoutMs);
    QTcpSocket probe;
    probe.connectToHost(QStringLiteral("127.0.0.1"), kDebuggingPort);
    QVERIFY2(!probe.waitForConnected(kPaintTimeoutMs), "something listens on the debugging port");
    QVERIFY(child.waitForFinished(kChildTimeoutMs));
    output += child.readAll();
    QCOMPARE(child.exitCode(), 0);
    QVERIFY2(output.contains(QByteArray(kChildRefusedMarker) +
                             "The web view will not start while the QTWEBENGINE_REMOTE_DEBUGGING "
                             "environment variable is set; remove it and restart S.A.K."),
             output.constData());
}

void WebHostPagesTest::profiles_areWhatThePolicySays() {
    for (const WebHostProfile profile : {WebHostProfile::Trusted, WebHostProfile::Untrusted}) {
        Host host = makeHost(profile);
        PageBridge bridge;
        QSignalSpy loaded(host.view, &WebHostView::loadFinished);
        const auto started =
            profile == WebHostProfile::Trusted
                ? host.view->loadBundle(testBundle(), &bridge)
                : (host.view->showContent(htmlContent(QStringLiteral("<p>x</p>"))).ok
                       ? std::expected<void, QString>{}
                       : std::expected<void, QString>(
                             std::unexpected(QStringLiteral("showContent refused"))));
        QVERIFY2(started.has_value(), started.has_value() ? "" : qPrintable(started.error()));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kLoadTimeoutMs);
        QWebEngineView* view = engineView(host.view);
        QWebEnginePage* page = view->page();
        QWebEngineProfile* web_profile = page->profile();
        const web_host::ProfileSettings settings = web_host::profileSettings(
            profile, WebHostRuntime::renderConfig().mode == web_host::RenderMode::Gpu);
        QVERIFY(web_profile->isOffTheRecord());
        QVERIFY(web_profile->storageName().isEmpty());
        QCOMPARE(web_profile->httpCacheType(), QWebEngineProfile::MemoryHttpCache);
        QCOMPARE(web_profile->persistentCookiesPolicy(), QWebEngineProfile::NoPersistentCookies);
        QVERIFY(!web_profile->isSpellCheckEnabled());
        QWebEngineSettings* web_settings = web_profile->settings();
        QCOMPARE(web_settings->testAttribute(QWebEngineSettings::JavascriptEnabled),
                 settings.javascript);
        QCOMPARE(web_settings->testAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls),
                 false);
        QCOMPARE(web_settings->testAttribute(QWebEngineSettings::PluginsEnabled), false);
        QCOMPARE(page->webChannel() != nullptr, settings.web_channel);
        QCOMPARE(view->contextMenuPolicy(), Qt::NoContextMenu);
        QVERIFY(page->devToolsPage() == nullptr);
    }
}

void WebHostPagesTest::misuse_isRefused() {
    Host untrusted = makeHost(WebHostProfile::Untrusted);
    PageBridge bridge;
    QVERIFY(!untrusted.view->loadBundle(testBundle(), &bridge).has_value());
    Host trusted = makeHost(WebHostProfile::Trusted);
    QVERIFY(!trusted.view->showContent({}).ok);
    QVERIFY(!trusted.view->loadBundle(testBundle(), nullptr).has_value());
    QVERIFY(trusted.view->loadBundle(testBundle(), &bridge).has_value());
    QVERIFY(!trusted.view->loadBundle(testBundle(), &bridge).has_value());
    QVERIFY(
        !WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated()).has_value());
}

void WebHostPagesTest::lazyStart_restoresTheWorkingDirectory() {
    // W-D7, scoped: the run folder's webwd only while the profile and view are made, then the
    // working directory every child is given (childWorkingDirectory) again.
    const auto expected =
        QDir::cleanPath(QDir::fromNativeSeparators(app_paths::childWorkingDirectory()));
    for (const WebHostProfile profile : {WebHostProfile::Trusted, WebHostProfile::Untrusted}) {
        Host host = makeHost(profile);
        PageBridge bridge;
        const auto started =
            profile == WebHostProfile::Trusted
                ? host.view->loadBundle(testBundle(), &bridge)
                : (host.view->showContent(htmlContent(QStringLiteral("<p>x</p>"))).ok
                       ? std::expected<void, QString>{}
                       : std::expected<void, QString>(
                             std::unexpected(QStringLiteral("showContent refused"))));
        QVERIFY2(started.has_value(), started.has_value() ? "" : qPrintable(started.error()));
        QCOMPARE(QDir::cleanPath(QDir::currentPath()).toLower(), expected.toLower());
    }
}

void WebHostPagesTest::trustedConsumers_getProfilesOfTheirOwn() {
    Host first = makeHost(WebHostProfile::Trusted);
    Host second = makeHost(WebHostProfile::Trusted);
    PageBridge first_bridge;
    PageBridge second_bridge;
    QSignalSpy first_loaded(first.view, &WebHostView::loadFinished);
    QSignalSpy second_loaded(second.view, &WebHostView::loadFinished);
    QVERIFY(first.view->loadBundle(testBundle(), &first_bridge).has_value());
    QVERIFY(second.view->loadBundle(otherBundle(), &second_bridge).has_value());
    QTRY_COMPARE_WITH_TIMEOUT(first_loaded.count(), 1, kLoadTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(second_loaded.count(), 1, kLoadTimeoutMs);
    QWebEngineProfile* first_profile = engineView(first.view)->page()->profile();
    QWebEngineProfile* second_profile = engineView(second.view)->page()->profile();
    QVERIFY(first_profile != nullptr && second_profile != nullptr);
    QVERIFY(first_profile != second_profile);
    QVERIFY(first_profile->isOffTheRecord() && second_profile->isOffTheRecord());
}

void WebHostPagesTest::handle_forwardsTheViewAndDropsItsSinksWhenGone() {
    // R5: what a consumer that delay-loads the glue holds. Its sinks hear the view's signals, and
    // a handle destroyed while a document still loads calls none of them afterwards.
    QWidget window;
    window.resize(kWindowWidth, kWindowHeight);
    int ready = 0;
    int loads = 0;
    QStringList failed;
    WebHostViewSinks sinks;
    sinks.content_ready = [&ready](bool ok) {
        ready += ok ? 1 : 0;
    };
    sinks.load_finished = [&loads](bool) {
        ++loads;
    };
    sinks.page_failed = [&failed](const QString& reason) {
        failed.append(reason);
    };
    auto handle = createWebHostView(
        WebHostProfile::Untrusted, sak::webHostServices(), std::move(sinks), &window);
    QVERIFY(handle != nullptr);
    QCOMPARE(handle->widget()->parentWidget(), &window);
    window.show();
    QVERIFY(handle->showContent(htmlContent(QStringLiteral("<p>one</p>"))).ok);
    QTRY_COMPARE_WITH_TIMEOUT(ready, 1, kLoadTimeoutMs);
    QVERIFY(loads >= 1);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QLatin1Char('\n'))));

    QVERIFY(handle->showContent(htmlContent(QStringLiteral("<p>two</p>"))).ok);
    const QPointer<QWidget> widget = handle->widget();
    const int loads_before = loads;
    handle.reset();
    QVERIFY2(widget.isNull(), "the view outlived its handle");
    QTest::qWait(kSettleMs);
    QCOMPARE(ready, 1);
    QCOMPARE(loads, loads_before);
    QVERIFY(failed.isEmpty());
}

void WebHostPagesTest::handle_saysPageGoneOnlyForAStoppedRenderer_loggedPastTheCap() {
    // A stopped renderer is said apart (page_gone), once, as a refusal too (page_failed), and
    // logged even after the view's cap on logged refusals is spent. A refusal is never said as
    // a page gone. The refusals are counted, never timed.
    QWidget window;
    window.resize(kWindowWidth, kWindowHeight);
    QStringList log;
    QStringList failed;
    QStringList gone;
    WebHostServices services = sak::webHostServices();
    services.log_warning = [&log](const QString& line) {
        log.append(line);
    };
    WebHostViewSinks sinks;
    sinks.page_failed = [&failed](const QString& reason) {
        failed.append(reason);
    };
    sinks.page_gone = [&gone](const QString& reason) {
        gone.append(reason);
    };
    auto handle =
        createWebHostView(WebHostProfile::Trusted, std::move(services), std::move(sinks), &window);
    QVERIFY(handle != nullptr);
    window.show();
    PageBridge bridge;
    QSignalSpy messages(&bridge, &WebHostBridge::messageFromPage);
    const auto loaded = handle->loadBundle(testBundle(), &bridge);
    QVERIFY2(loaded.has_value(), loaded.has_value() ? "" : qPrintable(loaded.error()));
    QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), kLoadTimeoutMs);

    const qsizetype failed_before = failed.size();
    for (int refusal = 0; refusal < kRefusalsPastTheCap; ++refusal) {
        bridge.receive(QStringLiteral("not json"));
    }
    QCOMPARE(failed.size(), failed_before + kRefusalsPastTheCap);
    QVERIFY2(gone.isEmpty(), qPrintable(gone.join(QLatin1Char('\n'))));
    QVERIFY2(!log.filter(QStringLiteral("further refusals are not logged")).isEmpty(),
             "the refusals did not spend the view's cap");

    auto* engine = handle->widget()->findChild<QWebEngineView*>();
    QVERIFY(engine != nullptr);
    const QString stopped = QStringLiteral("renderer stopped (status %1, exit code %2)")
                                .arg(static_cast<int>(QWebEnginePage::KilledTerminationStatus))
                                .arg(kRendererExitCode);
    Q_EMIT engine->page()->renderProcessTerminated(QWebEnginePage::KilledTerminationStatus,
                                                   kRendererExitCode);
    QCOMPARE(gone.size(), 1);
    QVERIFY2(gone.first().contains(stopped), qPrintable(gone.first()));
    QCOMPARE(failed.last(), gone.first());
    QCOMPARE(log.filter(stopped).size(), 1);
}

namespace {

/// The remote-debugging case's child: prepare refuses, the application still starts, and a view
/// gives the refusal instead of a page; it stays up a moment so the parent can probe the port.
int runDebuggingChild(int argc, char** argv) {
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    if (prepared.has_value() || !app_paths::initializeDataRoot() ||
        !app_paths::establishSessionTempDirectory()) {
        std::fprintf(stdout, "CHILD PREPARED OR NO DATA FOLDER\n");
        return 2;
    }
    WebHostView view(WebHostProfile::Untrusted, sak::webHostServices());
    const ShowContentResult shown = view.showContent(htmlContent(QStringLiteral("<p>x</p>")));
    std::fprintf(stdout, "%s%s\n", kChildRefusedMarker, qPrintable(shown.error));
    std::fflush(stdout);
    QTest::qWait(kChildAliveMs);
    app_paths::removeSessionTempDirectory();
    return shown.ok || shown.error != prepared.error() ? 3 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    for (int index = 1; index < argc; ++index) {
        if (qstrcmp(argv[index], kDebuggingChildArgument) == 0) {
            return runDebuggingChild(argc, argv);
        }
    }
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    // As main() does right after hardenProcessStart: the working directory children are given.
    app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    // Software rendering, settled and checked (tests/support/web_host_page_suite.h, H4).
    if (const auto software = sak::test::settleSoftwareRendering(); !software) {
        std::fprintf(stderr, "not software rendering: %s\n", qPrintable(software.error()));
        return 1;
    }
    // As the application starts: its data folder, then this run's folder under data\temp (the
    // web host starts QtWebEngine in the run folder's webwd, W-D7).
    if (!app_paths::initializeDataRoot() || !app_paths::establishSessionTempDirectory()) {
        std::fprintf(stderr, "no data folder or run folder\n");
        return 1;
    }
    // The fixture font (OFL, tests only) is the application font, so the theme's font variables,
    // pixels and layout are the same on every PC.
    const int font = QFontDatabase::addApplicationFont(QStringLiteral(SAK_WEB_HOST_FIXTURE_FONT));
    if (font < 0 || QFontDatabase::applicationFontFamilies(font).isEmpty()) {
        std::fprintf(stderr, "the fixture font did not load\n");
        return 1;
    }
    QApplication::setFont(QFont(QFontDatabase::applicationFontFamilies(font).first()));
    ui::applyWindows11Theme(app, ui::AppThemeMode::Light);
    WebHostPagesTest test;
    const int result = QTest::qExec(&test, argc, argv);
    app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_web_host_pages.moc"
