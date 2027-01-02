// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_policy.cpp
/// @brief The web host's decisions (sak_web_host_policy), with no Chromium loaded: bundle paths,
///        both interceptors, the frames no page may reach, navigation, CSP, entry pages, bridge
///        messages, profiles, the runtime's environment and GPU switches, and the theme's
///        variables. (Content: test_web_host_content; the bridge's guards: test_web_host_bridge.)

#include "sak/ai/ai_secret_redaction.h"
#include "sak/color_constants.h"
#include "sak/design_token_constants.h"
#include "sak/theme_palette_spec.h"
#include "sak/web_host_bridge.h"
#include "sak/web_host_manifest.h"
#include "sak/web_host_policy.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <array>
#include <functional>
#include <stdexcept>

using namespace sak;
using namespace sak::web_host;

namespace {

constexpr int kOverDepth = kMaxBridgeJsonDepth + 1;

WebHostBundle testBundle() {
    return {.qrc_prefix = QStringLiteral("/web/test/"), .entry = QStringLiteral("index.html")};
}

QUrl qrcUrl(const QString& path) {
    QUrl url;
    url.setScheme(QStringLiteral("qrc"));
    url.setPath(path);
    return url;
}

QString variableValue(const QList<ThemeVariable>& variables, const QString& name) {
    for (const ThemeVariable& variable : variables) {
        if (variable.name == name) {
            return variable.value;
        }
    }
    return {};
}

QJsonObject nestedObject(int depth) {
    QJsonObject inner{{QStringLiteral("leaf"), 1}};
    for (int level = 1; level < depth; ++level) {
        inner = QJsonObject{{QStringLiteral("next"), inner}};
    }
    return inner;
}

/// A bridge that accepts "ready" and "echo" only, and counts what reaches it.
class TestBridge final : public WebHostBridge {
    Q_OBJECT

public:
    using WebHostBridge::WebHostBridge;
    mutable int validated{0};

protected:
    std::expected<void, QString> validate(const QJsonObject& message) const override {
        ++validated;
        const QString type = message.value(QStringLiteral("type")).toString();
        if (type != QLatin1String("ready") && type != QLatin1String("echo")) {
            return std::unexpected(QStringLiteral("unknown type"));
        }
        return {};
    }
};

}  // namespace

class WebHostPolicyTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void bundle_checkAcceptsAWellFormedBundle();
    void bundle_checkRefusesMalformedBundles();
    void bundlePaths_serveFilesBelowTheRoot();
    void bundlePaths_refuseTraversal();
    void bundlePaths_refuseOddPathsAndRequests();
    void trustedRequests_allowTheirOwnBundleOnly();
    void untrustedRequests_refuseEverythingButData();
    void frames_refuseWhatNoPageMayReach();
    void trustedFrames_checkTheTargetThenTheBundle();
    void untrustedFrames_loadTheHostDocumentOnce();
    void navigation_onlyTheInitialLoad();
    void navigation_linkIsRefusedAndOffered();
    void navigation_refusedLinkPlaceholderIsNeverFollowed();
    void csp_untrustedMatchesThePlan();
    void workingDirectory_isNeverTheSystemFolder();
    void engineFolder_readersGetNoWrite();
    void engineScope_restoresOnSuccessErrorAndException();
    void entryPage_acceptsTheFixture();
    void entryPage_refusesWrongCspOrInlineScript();
    void bridge_refusesOversizedMessage();
    void bridge_refusesMalformedAndKeyFields();
    void bridge_attachMediaPathTokenIsTheOneExemptKey();
    void bridge_outgoingIsRedacted();
    void bridge_baseChecksBeforeTheSubclass();
    void bridge_postToPageRedactsAndLimits();
    void profile_bothOffTheRecord();
    void profile_untrustedHasNoJavaScript();
    void runtime_refusesSandboxOffAndDebugging();
    void runtime_remoteDebuggingRefusalIsExact();
    void gpu_followsElevation();
    void render_isSoftwareUnlessTheUserChoseTheGpu();
    void unavailableReason_namesTheMediaFeaturePack();
    void render_turnsQtsDiskCachesOffInEveryConfiguration();
    void productCode_setsNoLoggingRules();
    void theme_variablesComeFromThePaletteSpec();
    void theme_scriptCarriesTheVariablesAndThePageBase();
    void pageRules_reachTheScriptAsOneString();
};

// ======================================================================================
// Bundles
// ======================================================================================

void WebHostPolicyTest::bundle_checkAcceptsAWellFormedBundle() {
    QVERIFY(checkBundle(testBundle()).has_value());
    QCOMPARE(bundleEntryUrl(testBundle()), QUrl(QStringLiteral("qrc:/web/test/index.html")));
    QCOMPARE(bundleEntryResource(testBundle()), QStringLiteral(":/web/test/index.html"));
    QCOMPARE(bundleName(testBundle()), QStringLiteral("test"));
}

void WebHostPolicyTest::bundle_checkRefusesMalformedBundles() {
    const auto refused = [](const std::function<void(WebHostBundle&)>& change) {
        WebHostBundle bundle = testBundle();
        change(bundle);
        return !checkBundle(bundle).has_value();
    };
    for (const char* prefix : {"/web/Test/",
                               "/web/te st/",
                               "",
                               "/web/test",
                               "/web/test/sub/",
                               "/other/test/",
                               ":/web/test/",
                               "qrc:/web/test/",
                               "/web/../test/",
                               "/web/1test/",
                               "/web/abcdefghijabcdefghijabcdefghijabc/"}) {
        QVERIFY2(refused([prefix](WebHostBundle& b) { b.qrc_prefix = QLatin1String(prefix); }),
                 prefix);
    }
    QVERIFY(refused([](WebHostBundle& b) { b.entry = QStringLiteral("sub/index.html"); }));
    QVERIFY(refused([](WebHostBundle& b) { b.entry = QStringLiteral("index.js"); }));
    QVERIFY(refused([](WebHostBundle& b) { b.entry = QStringLiteral(".index.html"); }));
}

void WebHostPolicyTest::bundlePaths_serveFilesBelowTheRoot() {
    const WebHostBundle bundle = testBundle();
    for (const char* url : {"qrc:/web/test/index.html",
                            "qrc:/web/test/app.js",
                            "qrc:/web/test/styles/site.css",
                            "qrc:///web/test/app.js"}) {
        const auto allowed = checkTrustedRequest(QUrl(QLatin1String(url)), "GET", bundle);
        QVERIFY2(allowed.has_value(), url);
    }
}

void WebHostPolicyTest::bundlePaths_refuseTraversal() {
    // The file a climb out of the prefix would reach is really there: only the prefix check
    // stands between the request and it.
    QVERIFY(QFileInfo(QStringLiteral(":/web/other/secret.js")).isFile());
    QVERIFY(QFileInfo(QStringLiteral(":/web/test/../other/secret.js")).isFile());
    const WebHostBundle bundle = testBundle();
    for (const char* path : {"/web/test/../other/secret.js",
                             "/web/test/styles/../../other/secret.js",
                             "/web/test/./app.js",
                             "/web/test/styles/./site.css",
                             "/web/other/secret.js",
                             "/web/test-other/app.js",
                             "/web/testx/app.js",
                             "/web/app.js",
                             "/otherprefix/marker.js",
                             "/qtwebchannel/other.js"}) {
        const auto checked = checkTrustedRequest(qrcUrl(QLatin1String(path)), "GET", bundle);
        QVERIFY2(!checked.has_value(), path);
    }
}

void WebHostPolicyTest::bundlePaths_refuseOddPathsAndRequests() {
    const WebHostBundle bundle = testBundle();
    for (const char* path : {"/web/test/.hidden.js",
                             "/web/test//app.js",
                             "/web/test/styles//site.css",
                             "/web/test/a\\b.js",
                             "/web/test/C:/Windows/win.ini",
                             "/web/test/app.exe",
                             "/web/test/no-extension"}) {
        QVERIFY2(!checkTrustedRequest(qrcUrl(QLatin1String(path)), "GET", bundle).has_value(),
                 path);
    }
    // Escapes: an encoded slash or dot, and the prefix in another case. (QUrl decodes an encoded
    // unreserved character such as %2e in a plain name, so qrc:/web/test/app%2ejs is app.js: no
    // escape.)
    for (const char* url : {"qrc:/web/test%2Fapp.js",
                            "qrc:/web/test/%2e%2e/other/secret.js",
                            "qrc:/web/test/..%2Fother/secret.js",
                            "qrc:/web%2Ftest/app.js",
                            "qrc:/WEB/test/app.js",
                            "qrc:/web/Test/app.js",
                            "qrc:/web/TEST/index.html",
                            "qrc:/QtWebChannel/qwebchannel.js",
                            "qrc://evil/web/test/app.js",
                            "qrc://u@/web/test/app.js",
                            "qrc:/web/test/app.js?x=1",
                            "qrc:/web/test/app.js#x"}) {
        QVERIFY2(!checkTrustedRequest(QUrl(QLatin1String(url)), "GET", bundle).has_value(), url);
    }
    QVERIFY(!checkTrustedRequest(qrcUrl(QStringLiteral("/web/test/app.js")), "POST", bundle)
                 .has_value());
    QString deep = QStringLiteral("/web/test");
    for (int level = 0; level <= kMaxBundlePathSegments; ++level) {
        deep += QStringLiteral("/d");
    }
    QVERIFY(!checkTrustedRequest(qrcUrl(deep + QStringLiteral(".js")), "GET", bundle).has_value());
}

// ======================================================================================
// Requests and navigation
// ======================================================================================

void WebHostPolicyTest::trustedRequests_allowTheirOwnBundleOnly() {
    const WebHostBundle bundle = testBundle();
    QVERIFY(
        checkTrustedRequest(qrcUrl(QStringLiteral("/web/test/app.js")), "GET", bundle).has_value());
    for (const char* url : {"https://example.com/x.js",
                            "http://example.com/x.js",
                            "file:///C:/Windows/win.ini",
                            "ws://example.com/socket",
                            "wss://example.com/socket",
                            "ftp://example.com/x",
                            "data:text/javascript,alert(1)",
                            "blob:qrc:/web/test/1234",
                            "sak-app://test/app.js",
                            "sak-cid:part/x",
                            "chrome://gpu",
                            "about:blank",
                            // Injected into the bridge's own world (W-D14), never requested.
                            "qrc:/qtwebchannel/qwebchannel.js"}) {
        QVERIFY2(!checkTrustedRequest(QUrl(QLatin1String(url)), "GET", bundle).has_value(), url);
    }
    // Two consumers: each page reaches its own prefix only.
    WebHostBundle other = testBundle();
    other.qrc_prefix = QStringLiteral("/web/other/");
    QVERIFY(!checkTrustedRequest(qrcUrl(QStringLiteral("/web/other/secret.js")), "GET", bundle)
                 .has_value());
    QVERIFY(checkTrustedRequest(qrcUrl(QStringLiteral("/web/other/secret.js")), "GET", other)
                .has_value());
    QVERIFY(
        !checkTrustedRequest(qrcUrl(QStringLiteral("/web/test/app.js")), "GET", other).has_value());

    // A prefix of the same length as the bundle's: only the prefix comparison refuses it.
    QVERIFY(!checkTrustedRequest(qrcUrl(QStringLiteral("/web/tset/app.js")), "GET", bundle)
                 .has_value());
}

void WebHostPolicyTest::untrustedRequests_refuseEverythingButData() {
    QVERIFY(checkUntrustedRequest(QUrl(QStringLiteral("data:image/png;base64,AAAA")), "GET")
                .has_value());
    for (const char* url : {"https://example.com/pixel.gif",
                            "http://example.com/pixel.gif",
                            "ftp://example.com/x",
                            "ws://example.com/socket",
                            "wss://example.com/socket",
                            "file:///C:/Windows/win.ini",
                            "blob:null/1234",
                            "qrc:/web/chat/index.html",
                            "sak-cid:part/logo@x",
                            "cid:logo@x",
                            "about:blank",
                            "javascript:alert(1)"}) {
        QVERIFY2(!checkUntrustedRequest(QUrl(QLatin1String(url)), "GET").has_value(), url);
    }
    QVERIFY(!checkUntrustedRequest(QUrl(QStringLiteral("data:,x")), "POST").has_value());
}

void WebHostPolicyTest::frames_refuseWhatNoPageMayReach() {
    struct Row {
        const char* url;
        bool top_level;
        bool host_document;
        bool allowed;
    };
    // W-D13, as a table: the browser's own pages and tools, the disk and script URLs, about:
    // pages but about:blank, and a data: page that is not the host's own.
    const auto rows = std::to_array<Row>({
        {.url = "chrome://gpu", .top_level = true, .host_document = false, .allowed = false},
        {.url = "CHROME://settings", .top_level = false, .host_document = false, .allowed = false},
        {.url = "devtools://devtools/x",
         .top_level = true,
         .host_document = false,
         .allowed = false},
        {.url = "chrome-untrusted://x/",
         .top_level = true,
         .host_document = false,
         .allowed = false},
        {.url = "chrome-extension://a/x",
         .top_level = false,
         .host_document = false,
         .allowed = false},
        {.url = "view-source:qrc:/web/test/index.html",
         .top_level = true,
         .host_document = false,
         .allowed = false},
        {.url = "file:///C:/Windows/win.ini",
         .top_level = false,
         .host_document = false,
         .allowed = false},
        {.url = "javascript:alert(1)", .top_level = true, .host_document = false, .allowed = false},
        {.url = "about:config", .top_level = true, .host_document = false, .allowed = false},
        {.url = "about:blank", .top_level = false, .host_document = false, .allowed = true},
        {.url = "data:text/html,x", .top_level = true, .host_document = false, .allowed = false},
        {.url = "data:text/html,x", .top_level = true, .host_document = true, .allowed = true},
        {.url = "data:image/png;base64,AAAA",
         .top_level = false,
         .host_document = false,
         .allowed = true},
        {.url = "qrc:/web/test/index.html",
         .top_level = true,
         .host_document = false,
         .allowed = true},
        {.url = "https://example.com/", .top_level = true, .host_document = false, .allowed = true},
    });
    for (const Row& row : rows) {
        const auto verdict =
            checkFrameTarget(QUrl(QLatin1String(row.url)), row.top_level, row.host_document);
        QVERIFY2(verdict.has_value() == row.allowed, row.url);
        QVERIFY2(verdict.has_value() || !verdict.error().isEmpty(), row.url);
    }
}

void WebHostPolicyTest::trustedFrames_checkTheTargetThenTheBundle() {
    const WebHostBundle bundle = testBundle();
    const QUrl entry = bundleEntryUrl(bundle);
    QVERIFY(checkTrustedFrameRequest(entry, "GET", RequestKind::MainFrame, bundle).has_value());
    QVERIFY(checkTrustedFrameRequest(
                qrcUrl(QStringLiteral("/web/test/app.js")), "GET", RequestKind::Other, bundle)
                .has_value());
    QVERIFY(!checkTrustedFrameRequest(
                 QUrl(QStringLiteral("chrome://gpu")), "GET", RequestKind::SubFrame, bundle)
                 .has_value());
    QVERIFY(!checkTrustedFrameRequest(
                 QUrl(QStringLiteral("data:text/html,x")), "GET", RequestKind::MainFrame, bundle)
                 .has_value());
    QVERIFY(!checkTrustedFrameRequest(qrcUrl(QStringLiteral("/web/other/index.html")),
                                      "GET",
                                      RequestKind::SubFrame,
                                      bundle)
                 .has_value());
}

void WebHostPolicyTest::untrustedFrames_loadTheHostDocumentOnce() {
    const QUrl document(QStringLiteral("data:text/html;charset=utf-8;base64,PHA+eDwvcD4="));
    HostDocumentAllowance allowance;
    const auto request = [&allowance](const QUrl& url, RequestKind kind, const char* method) {
        return checkUntrustedFrameRequest({.url = url, .method = QByteArray(method), .kind = kind},
                                          allowance)
            .has_value();
    };
    // Nothing expected: no page at all.
    QVERIFY(!request(document, RequestKind::MainFrame, "GET"));
    allowance.expect(document);
    QVERIFY(allowance.pending());
    QVERIFY(!request(document, RequestKind::MainFrame, "POST"));
    QVERIFY(!request(QUrl(QStringLiteral("data:text/html,other")), RequestKind::MainFrame, "GET"));
    QVERIFY(request(document, RequestKind::MainFrame, "GET"));
    // Spent: the same document a second time is refused.
    QVERIFY(!allowance.pending());
    QVERIFY(!request(document, RequestKind::MainFrame, "GET"));
    // A new showContent revokes an allowance not yet spent.
    const QUrl second(QStringLiteral("data:text/html;charset=utf-8;base64,PGI+eTwvYj4="));
    allowance.expect(document);
    allowance.expect(second);
    QVERIFY(!request(document, RequestKind::MainFrame, "GET"));
    QVERIFY(request(second, RequestKind::MainFrame, "GET"));
    // data: never as a frame; images only as data: GETs; nothing else at all.
    allowance.expect(document);
    QVERIFY(!request(document, RequestKind::SubFrame, "GET"));
    QVERIFY(allowance.pending());
    QVERIFY(request(QUrl(QStringLiteral("data:image/png;base64,AAAA")), RequestKind::Image, "GET"));
    QVERIFY(!request(QUrl(QStringLiteral("https://example.com/p.gif")), RequestKind::Image, "GET"));
    QVERIFY(!request(QUrl(QStringLiteral("data:text/css,p{}")), RequestKind::Other, "GET"));
}

void WebHostPolicyTest::navigation_onlyTheInitialLoad() {
    const QUrl entry = bundleEntryUrl(testBundle());
    NavigationRequest request{
        .url = entry, .kind = NavigationKind::Typed, .main_frame = true, .expected_initial = entry};
    QVERIFY(decideNavigation(request).allowed);

    // Once the first load ended, nothing navigates; not even to the same page.
    request.expected_initial = QUrl();
    QVERIFY(!decideNavigation(request).allowed);

    request.expected_initial = entry;
    request.url = QUrl(QStringLiteral("https://example.com/"));
    QVERIFY(!decideNavigation(request).allowed);
    request.url = entry;
    for (const NavigationKind kind : {NavigationKind::FormSubmitted,
                                      NavigationKind::BackForward,
                                      NavigationKind::Reload,
                                      NavigationKind::Redirect}) {
        request.kind = kind;
        const NavigationVerdict verdict = decideNavigation(request);
        QVERIFY(!verdict.allowed);
        QVERIFY(!verdict.reason.isEmpty());
        QVERIFY(verdict.link_activated.isEmpty());
    }
    request.kind = NavigationKind::Typed;
    request.main_frame = false;
    QVERIFY(!decideNavigation(request).allowed);
}

void WebHostPolicyTest::navigation_linkIsRefusedAndOffered() {
    const QUrl entry(QStringLiteral("data:text/html;charset=utf-8;base64,PHA+eDwvcD4="));
    const QUrl link(QStringLiteral("https://example.com/offer"));
    NavigationRequest request{.url = link,
                              .kind = NavigationKind::LinkClicked,
                              .main_frame = true,
                              .expected_initial = entry};
    NavigationVerdict verdict = decideNavigation(request);
    QVERIFY(!verdict.allowed);
    QCOMPARE(verdict.link_activated, link);
    QVERIFY(verdict.link_refused.isEmpty());

    // Even a link to the page itself, while its first load is pending, is not a load.
    request.url = entry;
    QVERIFY(!decideNavigation(request).allowed);

    request.url = QUrl(QStringLiteral("mailto:someone@example.com"));
    QCOMPARE(decideNavigation(request).link_activated, request.url);
    // Any other click reaches the consumer as refused, with its reason (R7).
    for (const char* url : {"file:///C:/Windows/win.ini",
                            "javascript:alert(1)",
                            "sak-app://chat/index.html",
                            "chrome://settings",
                            "data:text/html,x"}) {
        request.url = QUrl(QLatin1String(url));
        verdict = decideNavigation(request);
        QVERIFY2(!verdict.allowed && verdict.link_activated.isEmpty(), url);
        QVERIFY2(verdict.link_refused == request.url && !verdict.reason.isEmpty(), url);
    }
    request.url = link;
    request.main_frame = false;
    verdict = decideNavigation(request);
    QVERIFY(!verdict.allowed && verdict.link_activated.isEmpty() && verdict.link_refused.isEmpty());

    // The view's own load of what no page may reach is refused too (W-D13).
    const QUrl chrome(QStringLiteral("chrome://gpu"));
    QVERIFY(!decideNavigation({.url = chrome,
                               .kind = NavigationKind::Typed,
                               .main_frame = true,
                               .expected_initial = chrome})
                 .allowed);
}

void WebHostPolicyTest::navigation_refusedLinkPlaceholderIsNeverFollowed() {
    const QUrl entry(QStringLiteral("data:text/html;charset=utf-8;base64,PHA+eDwvcD4="));
    // A click on a link the content builder rewrote reaches the consumer with the link the email
    // wrote and a reason (H2), whatever the link was.
    for (const char* link : {"file:///C:/Windows/win.ini",
                             "javascript:alert(1)",
                             "data:text/html,x",
                             "ms-settings:privacy"}) {
        const QString original = QString::fromUtf8(link);
        NavigationRequest request{.url = QUrl(refusedLinkPlaceholder(original).value()),
                                  .kind = NavigationKind::LinkClicked,
                                  .main_frame = true,
                                  .expected_initial = entry};
        NavigationVerdict verdict = decideNavigation(request);
        QVERIFY2(!verdict.allowed && verdict.link_activated.isEmpty(), link);
        QCOMPARE(verdict.link_refused, QUrl(original));
        QVERIFY2(verdict.reason.contains(QStringLiteral("http, https, mailto")),
                 qPrintable(verdict.reason));
        // Not a click (a frame, a redirect, the view's own load of it): refused, unreported.
        request.main_frame = false;
        verdict = decideNavigation(request);
        QVERIFY(!verdict.allowed && verdict.link_refused.isEmpty());
        request = {.url = request.url,
                   .kind = NavigationKind::Typed,
                   .main_frame = true,
                   .expected_initial = request.url};
        QVERIFY(!decideNavigation(request).allowed);
    }
    // One that does not read back is refused too, never passed through or offered; a click on it
    // is reported as itself.
    for (const char* url :
         {"sak-refused:", "sak-refused:a+b/", "sak-refused:aHR0cHM6Ly9ldmls?x", "SAK-REFUSED:_w"}) {
        const NavigationVerdict verdict = decideNavigation({.url = QUrl(QLatin1String(url)),
                                                            .kind = NavigationKind::LinkClicked,
                                                            .main_frame = true,
                                                            .expected_initial = entry});
        QVERIFY2(!verdict.allowed && verdict.link_activated.isEmpty(), url);
        QCOMPARE(verdict.link_refused, QUrl(QLatin1String(url)));
        QVERIFY2(verdict.reason.contains(QStringLiteral("does not read back")),
                 qPrintable(verdict.reason));
    }
}

void WebHostPolicyTest::workingDirectory_isNeverTheSystemFolder() {
    const QString system = QStringLiteral("C:\\Windows\\System32");
    const QString run = QStringLiteral("D:\\SAK\\data\\temp\\run-42-0123abcd");
    const auto chosen = engineWorkingDirectory(run, system);
    QVERIFY2(chosen.has_value(), chosen.has_value() ? "" : qPrintable(chosen.error()));
    QCOMPARE(*chosen, run);
    QCOMPARE(engineWorkingDirectory(QStringLiteral("D:/SAK/data/temp/run-42-0123abcd/"), system)
                 .value_or(QString()),
             run);
    for (const char* refused : {"C:\\Windows\\System32",
                                "c:/windows/system32",
                                "C:\\WINDOWS\\system32\\",
                                "C:\\Windows\\System32\\drivers",
                                "C:\\Windows\\System32\\..\\System32",
                                "",
                                "data\\temp\\run-1-0123abcd"}) {
        QVERIFY2(!engineWorkingDirectory(QLatin1String(refused), system).has_value(), refused);
    }
    // A sibling whose name merely starts with the system folder's is not inside it.
    QVERIFY(engineWorkingDirectory(QStringLiteral("C:\\Windows\\System32x"), system).has_value());
}

void WebHostPolicyTest::engineScope_restoresOnSuccessErrorAndException() {
    QTemporaryDir hardened;
    QTemporaryDir engine;
    QVERIFY(hardened.isValid() && engine.isValid());
    const QString system = qEnvironmentVariable("SystemRoot") + QStringLiteral("\\System32");
    const QString start = QDir::currentPath();
    const auto same = [](const QString& a, const QString& b) {
        return QDir::cleanPath(QDir::fromNativeSeparators(a))
                   .compare(QDir::cleanPath(QDir::fromNativeSeparators(b)), Qt::CaseInsensitive) ==
               0;
    };
    const auto restored = [&] {
        return same(QDir::currentPath(), hardened.path());
    };
    QVERIFY(QDir::setCurrent(hardened.path()));
    QString inside;
    const auto ok = runInEngineWorkingDirectory(engine.path(), system, hardened.path(), [&] {
        inside = QDir::currentPath();
        return std::expected<void, QString>{};
    });
    QVERIFY2(ok.has_value(), ok.has_value() ? "" : qPrintable(ok.error()));
    QVERIFY2(same(inside, engine.path()), qPrintable(inside));
    QVERIFY2(restored(), qPrintable(QDir::currentPath()));

    const auto failed = runInEngineWorkingDirectory(engine.path(), system, hardened.path(), [] {
        return std::expected<void, QString>(std::unexpected(QStringLiteral("profile refused")));
    });
    QVERIFY(!failed.has_value());
    QCOMPARE(failed.error(), QStringLiteral("profile refused"));
    QVERIFY2(restored(), qPrintable(QDir::currentPath()));

    bool thrown = false;
    try {
        (void)runInEngineWorkingDirectory(
            engine.path(), system, hardened.path(), []() -> std::expected<void, QString> {
                throw std::runtime_error("view creation threw");
            });
    } catch (const std::runtime_error&) {
        thrown = true;
    }
    QVERIFY(thrown);
    QVERIFY2(restored(), qPrintable(QDir::currentPath()));

    // Refused before anything runs: the system folder, or nowhere to return to.
    bool ran = false;
    const auto mark = [&ran] {
        ran = true;
        return std::expected<void, QString>{};
    };
    QVERIFY(!runInEngineWorkingDirectory(system, system, hardened.path(), mark).has_value());
    QVERIFY(!runInEngineWorkingDirectory(engine.path(), system, QString(), mark).has_value());
    QVERIFY(!ran);
    QVERIFY2(restored(), qPrintable(QDir::currentPath()));
    QVERIFY(QDir::setCurrent(start));
}

void WebHostPolicyTest::engineFolder_readersGetNoWrite() {
    // Every right that writes, deletes, or changes the folder's attributes, owner or permissions.
    constexpr quint32 kWriteCapable = 0x2U | 0x4U | 0x10U | 0x40U | 0x100U | 0x10000U | 0x40000U |
                                      0x80000U | 0x10'00'00'00U | 0x40'00'00'00U;
    constexpr quint32 kListAndTraverse = 0x1U | 0x20U;
    const QStringList readers = engineFolderReaderAces();
    // None today (P0): webwd's DACL is exactly the run folder's. One added later stays
    // read-only.
    QVERIFY2(readers.isEmpty(), qPrintable(readers.join(QLatin1Char(' '))));
    for (const QString& ace : readers) {
        const auto mask = sddlAllowMask(ace);
        QVERIFY2(mask.has_value(), qPrintable(ace));
        QVERIFY2((*mask & kWriteCapable) == 0, qPrintable(ace));
        QVERIFY2((*mask & kListAndTraverse) == kListAndTraverse, qPrintable(ace));
    }
    QCOMPARE(sddlAllowMask(QStringLiteral("(A;OICI;0x1200a9;;;AC)")).value_or(0), 0x12'00'a9U);
    for (const char* unreadable : {"(A;OICI;FA;;;BU)", "(D;OICI;0x1;;;WD)", "A;;0x1;;;AC", ""}) {
        QVERIFY2(!sddlAllowMask(QLatin1String(unreadable)).has_value(), unreadable);
    }
}

// ======================================================================================
// CSP, entry page, documents
// ======================================================================================

// The TRUSTED policy pins its bundle's scripts by SHA-256: test_web_host_manifest.
void WebHostPolicyTest::csp_untrustedMatchesThePlan() {
    QCOMPARE(untrustedCsp(),
             QStringLiteral("default-src 'none'; img-src data:; style-src 'unsafe-inline'; "
                            "form-action 'none'; base-uri 'none'"));
    QCOMPARE(cspMetaElement(QStringLiteral("a 'b' \"c\"")),
             QByteArray("<meta http-equiv=\"Content-Security-Policy\" content=\"a 'b' "
                        "&quot;c&quot;\">"));
}

void WebHostPolicyTest::entryPage_acceptsTheFixture() {
    QFile file(bundleEntryResource(testBundle()));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray page = file.readAll();
    const auto csp = checkTrustedBundle(testBundle());
    QVERIFY2(csp.has_value(), csp.has_value() ? "" : qPrintable(csp.error()));
    const auto fit = checkEntryPage(page, *csp);
    QVERIFY2(fit.has_value(), fit.has_value() ? "" : qPrintable(fit.error()));
    QVERIFY(page.contains(cspMetaElement(*csp)));
}

void WebHostPolicyTest::entryPage_refusesWrongCspOrInlineScript() {
    const QString csp = trustedCsp({QCryptographicHash::hash("app", QCryptographicHash::Sha256)});
    const QByteArray meta = cspMetaElement(csp);
    const QByteArray script = "<script src=\"app.js\"></script>";
    const auto fits = [&csp](const QByteArray& page) {
        return checkEntryPage(page, csp).has_value();
    };
    QVERIFY(fits("<head>" + meta + "<link rel=\"stylesheet\" href=\"s.css\"></head>" + script));
    QVERIFY(!fits("<head></head>" + script));
    QVERIFY(!fits("<head>" + cspMetaElement(csp + QStringLiteral("; script-src *")) + "</head>" +
                  script));
    QVERIFY(!fits("<head>" + meta + meta + "</head>" + script));
    QVERIFY(!fits("<head>" + script + meta + "</head>"));
    QVERIFY(!fits("<head><LINK rel=\"stylesheet\" href=\"s.css\">" + meta + "</head>"));
    QVERIFY(!fits("<head>" + meta + cspMetaElement(QStringLiteral("default-src *")) + "</head>"));
    QVERIFY(!fits("<head>" + meta + "</head><script>window.x = 1;</script>"));
    QVERIFY(!fits("<head>" + meta + "</head><SCRIPT type=\"module\">import 'x';</SCRIPT>"));
    QVERIFY(!fits("<head>" + meta + "</head>" + script + "<script data-src=\"x\"></script>"));
    for (const char* name : {":/web/test/no-markers.html", ":/web/test/inline-script.html"}) {
        QFile file{QLatin1String(name)};
        QVERIFY2(file.open(QIODevice::ReadOnly), name);
        QVERIFY2(!fits(file.readAll()), name);
    }
}

// ======================================================================================
// Bridge
// ======================================================================================

void WebHostPolicyTest::bridge_refusesOversizedMessage() {
    const QByteArray prefix = "{\"type\":\"ready\",\"pad\":\"";
    const QByteArray suffix = "\"}";
    const qsizetype pad = kMaxBridgeMessageBytes - prefix.size() - suffix.size();
    const QString at_limit = QString::fromLatin1(prefix + QByteArray(pad, 'a') + suffix);
    QVERIFY(parsePageMessage(at_limit).has_value());
    const QString over_limit = QString::fromLatin1(prefix + QByteArray(pad + 1, 'a') + suffix);
    const auto refused = parsePageMessage(over_limit);
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QString::number(kMaxBridgeMessageBytes)));
}

// SECURITY (ruling 2026-12-01): one named key in one message type is exempt from the
// secret-name check, because the host discards its value unread: attachMedia's top-level
// "pathToken". Anywhere else, or spelled another way, the key is refused like any other.
void WebHostPolicyTest::bridge_attachMediaPathTokenIsTheOneExemptKey() {
    QVERIFY(parsePageMessage(QStringLiteral(R"({"type":"attachMedia","requestId":"r1",)"
                                            R"("pathToken":"anything","attachmentEpoch":1})"))
                .has_value());
    for (const char* json : {
             // The same key in another message type.
             R"({"type":"attachImageData","pathToken":"x"})",
             R"({"type":"ready","pathToken":"x"})",
             // Another token-named key in attachMedia.
             R"({"type":"attachMedia","requestId":"r1","pathToken":"x","fileToken":"y"})",
             R"({"type":"attachMedia","requestId":"r1","accessToken":"y"})",
             // The key nested inside attachMedia, in an object or an array.
             R"({"type":"attachMedia","requestId":"r1","inner":{"pathToken":"x"}})",
             R"({"type":"attachMedia","requestId":"r1","list":[{"pathToken":"x"}]})",
             // The key spelled another way ("pathtoken", one word, names no secret here; the
             // chat's decoder refuses it as a field attachMedia does not define).
             R"({"type":"attachMedia","requestId":"r1","PathToken":"x"})",
         }) {
        QVERIFY2(!parsePageMessage(QLatin1String(json)).has_value(), json);
    }
}

void WebHostPolicyTest::bridge_refusesMalformedAndKeyFields() {
    QVERIFY(
        parsePageMessage(QStringLiteral("{\"type\":\"ready\",\"n\":[1,{\"a\":2}]}")).has_value());
    for (const char* json : {"not json",
                             "[1,2]",
                             "\"text\"",
                             "{}",
                             "{\"type\":3}",
                             "{\"type\":\"\"}",
                             "{\"type\":\"1ready\"}",
                             "{\"type\":\"re ady\"}",
                             "{\"type\":\"ready\",\"apiKey\":\"x\"}",
                             "{\"type\":\"ready\",\"inner\":{\"password\":\"x\"}}",
                             "{\"type\":\"ready\",\"list\":[{\"Authorization\":\"Bearer x\"}]}",
                             "{\"type\":\"ready\",\"client_secret\":1}",
                             // The bridge world's own handshake never reaches the host.
                             "{\"sak\":\"hello\"}",
                             "{\"type\":\"ready\",\"sak\":\"to-host\"}"}) {
        QVERIFY2(!parsePageMessage(QLatin1String(json)).has_value(), json);
    }
    QJsonObject deep = nestedObject(kOverDepth);
    deep.insert(QStringLiteral("type"), QStringLiteral("ready"));
    QVERIFY(!parsePageMessage(QString::fromUtf8(QJsonDocument(deep).toJson())).has_value());
    QJsonObject fits = nestedObject(kMaxBridgeJsonDepth - 1);
    fits.insert(QStringLiteral("type"), QStringLiteral("ready"));
    QVERIFY(parsePageMessage(QString::fromUtf8(QJsonDocument(fits).toJson())).has_value());
    const QString long_type(kMaxBridgeTypeLength + 1, QLatin1Char('a'));
    QVERIFY(!parsePageMessage(QStringLiteral("{\"type\":\"%1\"}").arg(long_type)).has_value());
}

void WebHostPolicyTest::bridge_outgoingIsRedacted() {
    // Built in pieces so the tree's secret scan does not read the fixture as a real key.
    const QString key = QStringLiteral("sk") + QStringLiteral("-proj-") +
                        QStringLiteral("abcdefghijklmnopqrstuvwxyz0123456789ABCD");
    const QJsonObject message{
        {QStringLiteral("type"), QStringLiteral("toolOutput")},
        {QStringLiteral("text"), QStringLiteral("export OPENAI_API_KEY=%1").arg(key)},
        {QStringLiteral("password"), QStringLiteral("hunter2-long-enough")},
        {QStringLiteral("items"), QJsonArray{QStringLiteral("Authorization: Bearer %1").arg(key)}}};
    auto prepared = preparePageMessage(message);
    QVERIFY2(prepared.has_value(), prepared.has_value() ? "" : qPrintable(prepared.error()));
    QVERIFY(!prepared->contains(key));
    QVERIFY(!prepared->contains(QStringLiteral("hunter2-long-enough")));
    QVERIFY(prepared->contains(QStringLiteral("\"type\":\"toolOutput\"")));
    QCOMPARE(QJsonDocument::fromJson(prepared->toUtf8()).object(),
             sak::ai::redactSecretsInJson(message));
}

void WebHostPolicyTest::bridge_baseChecksBeforeTheSubclass() {
    TestBridge bridge;
    QSignalSpy accepted(&bridge, &WebHostBridge::messageFromPage);
    QSignalSpy refused(&bridge, &WebHostBridge::refused);

    bridge.receive(QStringLiteral("{\"type\":\"ready\",\"token\":\"x\"}"));
    QCOMPARE(bridge.validated, 0);
    QCOMPARE(refused.count(), 1);

    bridge.receive(QStringLiteral("{\"type\":\"other\"}"));
    QCOMPARE(bridge.validated, 1);
    QCOMPARE(refused.count(), 2);
    QVERIFY(refused.last().at(0).toString().contains(QStringLiteral("unknown type")));

    bridge.receive(QStringLiteral("{\"type\":\"ready\",\"count\":2}"));
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(accepted.first().at(0).toJsonObject().value(QStringLiteral("count")).toInt(), 2);
    QCOMPARE(refused.count(), 2);
}

void WebHostPolicyTest::bridge_postToPageRedactsAndLimits() {
    TestBridge bridge;
    QSignalSpy sent(&bridge, &WebHostBridge::hostMessage);
    QSignalSpy refused(&bridge, &WebHostBridge::refused);
    bridge.postToPage({{QStringLiteral("type"), QStringLiteral("echo")},
                       {QStringLiteral("text"), QStringLiteral("password=hunter2-long-enough")}});
    QCOMPARE(sent.count(), 1);
    QVERIFY(!sent.first().at(0).toString().contains(QStringLiteral("hunter2-long-enough")));

    // Short words, so no secret rule shortens the text before its size is checked.
    constexpr qsizetype kWordBytes = 5;
    const QString words = QStringLiteral("word ").repeated(kMaxBridgeMessageBytes / kWordBytes + 1);
    bridge.postToPage(
        {{QStringLiteral("type"), QStringLiteral("echo")}, {QStringLiteral("text"), words}});
    QCOMPARE(sent.count(), 1);
    QCOMPARE(refused.count(), 1);
}

// ======================================================================================
// Profiles and runtime
// ======================================================================================

void WebHostPolicyTest::profile_bothOffTheRecord() {
    for (const WebHostProfile profile : {WebHostProfile::Trusted, WebHostProfile::Untrusted}) {
        const ProfileSettings settings = profileSettings(profile, false);
        QVERIFY(settings.off_the_record);
        QVERIFY(settings.storage_name.isEmpty());
        QVERIFY(settings.memory_http_cache);
        QVERIFY(!settings.persistent_cookies);
        QVERIFY(!settings.spell_check);
        QVERIFY(!settings.dev_tools);
        QVERIFY(!settings.context_menu);
        QVERIFY(!settings.javascript_can_open_windows);
        QVERIFY(!settings.javascript_can_access_clipboard);
        QVERIFY(!settings.local_content_can_access_remote_urls);
        QVERIFY(!settings.local_content_can_access_file_urls);
        QVERIFY(!settings.plugins);
        QVERIFY(!settings.pdf_viewer);
        QVERIFY(!settings.error_page);
        QVERIFY(!settings.dns_prefetch);
        QVERIFY(!settings.hyperlink_auditing);
    }
}

void WebHostPolicyTest::profile_untrustedHasNoJavaScript() {
    const ProfileSettings untrusted = profileSettings(WebHostProfile::Untrusted, false);
    QVERIFY(!untrusted.javascript);
    QVERIFY(!untrusted.web_channel);
    QVERIFY(untrusted.auto_load_images);
    const ProfileSettings trusted = profileSettings(WebHostProfile::Trusted, false);
    QVERIFY(trusted.javascript);
    QVERIFY(trusted.web_channel);
}

// The N editions (Windows without the Media Feature Pack): Qt WebEngine's core imports Media
// Foundation, so the web host cannot load there, and the user is told why and what to install (W3;
// coordinator, 2026-11-24). Any other missing module keeps the generic answer.
void WebHostPolicyTest::unavailableReason_namesTheMediaFeaturePack() {
    const QString generic = QStringLiteral("generic reason");
    const QString pack = QString::fromLatin1(kMediaFeaturePackReason);
    QCOMPARE(webHostUnavailableReason({}, generic), generic);
    QCOMPARE(webHostUnavailableReason({QStringLiteral("d3d12.dll")}, generic), generic);
    for (const QString& module : {QStringLiteral("mf.dll"),
                                  QStringLiteral("MFPlat.DLL"),
                                  QStringLiteral("MFReadWrite.dll")}) {
        QCOMPARE(webHostUnavailableReason({module}, generic), pack);
        QCOMPARE(webHostUnavailableReason({QStringLiteral("d3d12.dll"), module}, generic), pack);
    }
    QStringList modules;
    for (const char* module : kMediaFoundationModules) {
        modules.append(QLatin1String(module));
    }
    QCOMPARE(modules,
             QStringList({QStringLiteral("mf.dll"),
                          QStringLiteral("mfplat.dll"),
                          QStringLiteral("mfreadwrite.dll")}));
    QVERIFY(pack.contains(QStringLiteral("Media Feature Pack")));
    QVERIFY(pack.contains(QStringLiteral("Settings > Apps > Optional features")));
}

void WebHostPolicyTest::runtime_refusesSandboxOffAndDebugging() {
    // The GPU configuration adds no switch of its own, so these see the environment's.
    const RenderConfig gpu = renderConfigFor(false, true);
    const QString sandbox = QLatin1String(kDisableSandboxVariable);
    const QString debugging = QLatin1String(kRemoteDebuggingVariable);
    const QString flags = QLatin1String(kChromiumFlagsVariable);
    for (const bool elevated : {false, true}) {
        QVERIFY(!chromiumFlagsFor({{sandbox, QStringLiteral("1")}}, elevated, gpu).has_value());
        QVERIFY(!chromiumFlagsFor({{sandbox, QString()}}, elevated, gpu).has_value());
        QVERIFY(
            !chromiumFlagsFor({{debugging, QStringLiteral("9222")}}, elevated, gpu).has_value());
    }
    for (const char* inherited : {"--no-sandbox",
                                  "--single-process",
                                  "--remote-debugging-port=9",
                                  "--disable-web-security",
                                  "--user-data-dir=C:\\x",
                                  "--enable-features=NetworkServiceSandbox",
                                  "--disable-features=NetworkServiceInProcess"}) {
        QVERIFY2(!chromiumFlagsFor(
                      {{flags, QStringLiteral("--disable-gpu %1").arg(inherited)}}, false, gpu)
                      .has_value(),
                 inherited);
    }
    const QString required = requiredChromiumSwitches().join(QLatin1Char(' '));
    QVERIFY(required.contains(QStringLiteral("--disable-gpu-shader-disk-cache")));
    QCOMPARE(chromiumFlagsFor({}, false, gpu).value(), required);
    QCOMPARE(chromiumFlagsFor({{flags, QStringLiteral("  --disable-gpu  ")}}, false, gpu).value(),
             QStringLiteral("--disable-gpu ") + required);
    // Elevated: an inherited --disable-gpu is not added twice.
    QCOMPARE(chromiumFlagsFor({{flags, QStringLiteral("--disable-gpu")}}, true, gpu).value(),
             QStringLiteral("--disable-gpu ") + required + QStringLiteral(" --disable-3d-apis"));
}

void WebHostPolicyTest::runtime_remoteDebuggingRefusalIsExact() {
    // The words the view shows instead of a page (W-D13), pinned: the rest of S.A.K. runs.
    const auto refused =
        chromiumFlagsFor({{QLatin1String(kRemoteDebuggingVariable), QStringLiteral("9222")}},
                         false,
                         renderConfigFor(false, false));
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(),
             QStringLiteral("The web view will not start while the QTWEBENGINE_REMOTE_DEBUGGING "
                            "environment variable is set; remove it and restart S.A.K."));
}

void WebHostPolicyTest::gpu_followsElevation() {
    const QStringList required = requiredChromiumSwitches();
    // Not elevated: the GPU as Qt sets it.
    QCOMPARE(chromiumSwitchesFor(false), required);
    QCOMPARE(chromiumSwitchesFor(false, ElevatedGpu::Disabled), required);
    // Elevated, (b) by default until slot 2: no GPU, no 3D APIs.
    const QStringList elevated = chromiumSwitchesFor(true);
    QVERIFY(elevated.contains(QStringLiteral("--disable-gpu")));
    QVERIFY(elevated.contains(QStringLiteral("--disable-3d-apis")));
    for (const QString& each : required) {
        QVERIFY2(elevated.contains(each), qPrintable(each));
    }
    // Elevated, (a): Qt's own sandboxed GPU process, nothing added.
    QCOMPARE(chromiumSwitchesFor(true, ElevatedGpu::SandboxedProcess), required);
    for (const bool is_elevated : {false, true}) {
        for (const bool prefers_gpu : {false, true}) {
            const QString all =
                chromiumFlagsFor({}, is_elevated, renderConfigFor(is_elevated, prefers_gpu))
                    .value();
            for (const char* never : {"--no-sandbox",
                                      "--in-process-gpu",
                                      "--disable-gpu-sandbox",
                                      "--single-process",
                                      "NetworkService"}) {
                QVERIFY2(!all.contains(QLatin1String(never)), never);
            }
        }
    }
    // WebGL: TRUSTED on the GPU only (never elevated); never in UNTRUSTED.
    QVERIFY(profileSettings(WebHostProfile::Trusted, true).webgl);
    QVERIFY(!profileSettings(WebHostProfile::Trusted, false).webgl);
    QVERIFY(!profileSettings(WebHostProfile::Untrusted, false).webgl);
    QVERIFY(!profileSettings(WebHostProfile::Untrusted, true).webgl);
}

void WebHostPolicyTest::render_isSoftwareUnlessTheUserChoseTheGpu() {
    // W-D12 (owner, 2026-11-21): every view renders in software by default (Direct3D WARP and
    // Chromium without the GPU: no graphics driver, nothing written outside the app folder); the
    // user's setting gives the GPU, and an elevated run never has it.
    const QStringList required = requiredChromiumSwitches();
    for (const bool elevated : {false, true}) {
        for (const bool prefers_gpu : {false, true}) {
            const RenderConfig config = renderConfigFor(elevated, prefers_gpu);
            const bool gpu = prefers_gpu && !elevated;
            QVERIFY(config.mode == (gpu ? RenderMode::Gpu : RenderMode::Software));
            const QString flags = chromiumFlagsFor({}, elevated, config).value();
            if (gpu) {
                // Qt's default back end; only Qt's disk caches are turned off (the next test).
                QCOMPARE(config.name, QStringLiteral("gpu"));
                QCOMPARE(config.environment.keys(),
                         QStringList({QStringLiteral("QT_DISABLE_SHADER_DISK_CACHE")}));
                QVERIFY(config.chromium_switches.isEmpty());
                QCOMPARE(flags, required.join(QLatin1Char(' ')));
                continue;
            }
            QCOMPARE(config.name, QStringLiteral("software"));
            const QHash<QString, QString> software = {
                {QStringLiteral("QSG_RHI_BACKEND"), QStringLiteral("d3d11")},
                {QStringLiteral("QSG_RHI_PREFER_SOFTWARE_RENDERER"), QStringLiteral("1")},
                {QStringLiteral("QT_DISABLE_SHADER_DISK_CACHE"), QStringLiteral("1")},
            };
            QVERIFY(config.environment == software);
            QCOMPARE(config.chromium_switches,
                     QStringList(
                         {QStringLiteral("--disable-gpu"), QStringLiteral("--disable-3d-apis")}));
            for (const QString& each : required + config.chromium_switches) {
                QVERIFY2(flags.split(QLatin1Char(' ')).count(each) == 1, qPrintable(each));
            }
        }
    }
}

void WebHostPolicyTest::render_turnsQtsDiskCachesOffInEveryConfiguration() {
    // W-D3: nothing of S.A.K.'s is written outside its folder. Qt Quick's automatic pipeline
    // cache made %LOCALAPPDATA%\<app>\cache\qtpipelinecache-<abi> on a hosted runner
    // (test_web_host_app_folder, 2026-11-29). Qt reads QT_DISABLE_SHADER_DISK_CACHE for that
    // cache and for the OpenGL program binary cache, so every configuration, software and GPU,
    // elevated or not, sets it to 1. The name is pinned as Qt spells it, not through the constant.
    QCOMPARE(QLatin1String(kShaderDiskCacheOffVariable),
             QLatin1String("QT_DISABLE_SHADER_DISK_CACHE"));
    for (const bool elevated : {false, true}) {
        for (const bool prefers_gpu : {false, true}) {
            const RenderConfig config = renderConfigFor(elevated, prefers_gpu);
            const QString value =
                config.environment.value(QStringLiteral("QT_DISABLE_SHADER_DISK_CACHE"));
            const QString where = config.name + (elevated ? QStringLiteral(", elevated")
                                                          : QStringLiteral(", not elevated"));
            QVERIFY2(value == QStringLiteral("1"), qPrintable(where));
            // And the inherited variables that name a cache file or folder are cleared
            // (test_web_host_runtime_prepare proves the clearing itself).
            QVERIFY2(config.cleared == clearedQtVariables(), qPrintable(where));
            QVERIFY2(config.cleared.contains(QStringLiteral("QSG_RHI_PIPELINE_CACHE_SAVE")),
                     qPrintable(where));
        }
    }
    QVERIFY(renderConfigFor(false, true).mode == RenderMode::Gpu);
    QVERIFY(renderConfigFor(false, false).mode == RenderMode::Software);
}

void WebHostPolicyTest::productCode_setsNoLoggingRules() {
    // The page tests silence one Skia category through QT_LOGGING_RULES in their CTest
    // environment only; product code never sets logging rules (no hidden switch in the app).
    const QDir source(QStringLiteral(SAK_REPO_ROOT));
    QVERIFY2(source.exists(QStringLiteral("src")), SAK_REPO_ROOT);
    int read = 0;
    for (const QString& folder : {QStringLiteral("src"), QStringLiteral("include")}) {
        QDirIterator files(source.filePath(folder),
                           {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                           QDir::Files,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
            const QByteArray text = file.readAll();
            ++read;
            for (const char* rule : {"setFilterRules", "QT_LOGGING_RULES", "installFilter("}) {
                QVERIFY2(!text.contains(rule),
                         qPrintable(file.fileName() + QLatin1Char(' ') + QLatin1String(rule)));
            }
        }
    }
    constexpr int kAtLeastFiles = 100;
    QVERIFY2(read > kAtLeastFiles, qPrintable(QString::number(read)));
}

// ======================================================================================
// Theme
// ======================================================================================

void WebHostPolicyTest::theme_variablesComeFromThePaletteSpec() {
    const ThemeInputs light{.mode = ThemeMode::Light,
                            .font_family = QStringLiteral("Segoe UI"),
                            .font_point_size = 9};
    ThemeInputs dark = light;
    dark.mode = ThemeMode::Dark;
    const QList<ThemeVariable> light_variables = themeVariables(light);
    const QList<ThemeVariable> dark_variables = themeVariables(dark);
    QCOMPARE(variableValue(light_variables, QStringLiteral("--sak-window")),
             QLatin1String(ui::kColorBgPage));
    QCOMPARE(variableValue(dark_variables, QStringLiteral("--sak-window")),
             QLatin1String(ui::kColorDarkBgPage));
    QCOMPARE(variableValue(light_variables, QStringLiteral("--sak-base")),
             QLatin1String(ui::kLightPaletteSpec.base));
    QCOMPARE(variableValue(dark_variables, QStringLiteral("--sak-text")),
             QLatin1String(ui::kDarkPaletteSpec.text));
    QCOMPARE(variableValue(dark_variables, QStringLiteral("--sak-border")),
             QLatin1String(ui::kDarkPaletteSpec.border));
    QCOMPARE(variableValue(light_variables, QStringLiteral("--sak-highlight")),
             QLatin1String(ui::kColorPrimary));
    QCOMPARE(variableValue(light_variables, QStringLiteral("--sak-radius-large")),
             QStringLiteral("%1px").arg(ui::kCssRadiusLargePx));
    QCOMPARE(variableValue(light_variables, QStringLiteral("--sak-font-size")),
             QStringLiteral("9pt"));
    QCOMPARE(windowColor(ThemeMode::Dark), QLatin1String(ui::kColorDarkBgPage));
    QSet<QString> names;
    for (const ThemeVariable& variable : light_variables) {
        QVERIFY2(variable.name.startsWith(QStringLiteral("--sak-")), qPrintable(variable.name));
        QVERIFY2(!names.contains(variable.name), qPrintable(variable.name));
        names.insert(variable.name);
    }
    ThemeInputs odd = light;
    // The e-acute is added as a QChar: a \x escape inside QStringLiteral is decoded in the narrow
    // literal before the u"" prefix joins it, and MSVC dropped it (testpc2, 2026-11-20).
    constexpr char16_t kEAcute = 0x00E9;
    odd.font_family = QStringLiteral("A\"B\\C</style>") + QChar(kEAcute);
    const QString family = variableValue(themeVariables(odd), QStringLiteral("--sak-font-family"));
    QCOMPARE(family, QStringLiteral("\"A\\\"B\\\\C\\3c /style\\3e \\e9 \", sans-serif"));
}

void WebHostPolicyTest::theme_scriptCarriesTheVariablesAndThePageBase() {
    const ThemeInputs dark{.mode = ThemeMode::Dark,
                           .font_family = QStringLiteral("Segoe UI"),
                           .font_point_size = 9};
    const QString script = themeUpdateScript(dark);
    QVERIFY(script.contains(QStringLiteral("[\"color-scheme\",\"dark\"]")));
    for (const ThemeVariable& variable : themeVariables(dark)) {
        QVERIFY2(script.contains(QStringLiteral("[\"%1\",").arg(variable.name)),
                 qPrintable(variable.name));
    }
    // html and body meet the panel without a seam: no margin, the window color, the app's font.
    for (const char* base : {"[\"margin\",\"0\"]",
                             "[\"padding\",\"0\"]",
                             "[\"background\",\"var(--sak-window)\"]",
                             "[\"color\",\"var(--sak-text)\"]",
                             "[\"font-family\",\"var(--sak-font-family)\"]"}) {
        QVERIFY2(script.contains(QLatin1String(base)), base);
    }
    QVERIFY(script.contains(QStringLiteral("[root, document.body]")));
    QVERIFY(!script.contains(QLatin1Char('<')));
}

// A bundle's own rules go into the script as one JSON string: quotes, backslashes and a closing
// bracket in them end nothing early.
void WebHostPolicyTest::pageRules_reachTheScriptAsOneString() {
    const QString rules = QStringLiteral("a[b=\"c\"] { content: \"\\201C\"; } .d { margin: 0; }");
    const QString script = pageRulesScript(rules);
    QVERIFY2(script.contains(QStringLiteral("adoptedStyleSheets")), qPrintable(script));
    const qsizetype from = script.lastIndexOf(QStringLiteral("})(")) + 3;
    const QByteArray argument =
        script.mid(from, script.lastIndexOf(QStringLiteral(");")) - from).toUtf8();
    const QJsonArray parsed = QJsonDocument::fromJson(argument).array();
    QCOMPARE(parsed, QJsonArray{rules});
}

QTEST_GUILESS_MAIN(WebHostPolicyTest)
#include "test_web_host_policy.moc"
