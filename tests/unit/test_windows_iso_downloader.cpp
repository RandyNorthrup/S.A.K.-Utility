// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file test_windows_iso_downloader.cpp
 * @brief Tests for UUP dump-based Windows ISO downloader
 */

#include "sak/uup_dump_api.h"
#include "sak/windows_iso_downloader.h"

#include "../support/loopback_http_server.h"

#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

/// The longest the loopback proxy keeps a tunnel request unanswered (the test lets it go sooner).
constexpr int kProxyHoldMs = 30'000;
constexpr int kProxyPollMs = 10;
/// How long the fetch may take to reach the loopback proxy.
constexpr int kProxyRequestWaitMs = 10'000;

}  // namespace

class WindowsISODownloaderTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void cleanup();

    // Static helpers
    void testAvailableArchitectures();
    void testAvailableChannels();

    // UUP dump API (network required)
    void testFetchBuilds();
    void testCancel();

    // Channel display names
    void testChannelDisplayNames();

    // UUP dump API file fetching (exercises URL validation)
    void testGetFilesReturnsResults();
    void testFileUrlsAreValid();

private:
    WindowsISODownloader* downloader = nullptr;
    UupDumpApi* api = nullptr;

    void validateFileEntry(const UupDumpApi::FileInfo& entry);
};

void WindowsISODownloaderTests::initTestCase() {
    qInfo() << "=== Windows ISO Downloader Tests (UUP dump) ===";
}

void WindowsISODownloaderTests::cleanupTestCase() {
    qInfo() << "=== All tests completed ===";
}

void WindowsISODownloaderTests::init() {
    // The tests that hit the third-party UUP dump API over the network are opt-in, so the
    // automated suite skips them DETERMINISTICALLY (a network-dependent pass/skip is exactly the
    // accidental environment dependence G18-5 bans, and it made the skip baseline flaky). A
    // technician runs the real API by setting SAK_RUN_LIVE_UUP_TESTS. Centralized here so the
    // guard lives in one place rather than three test bodies.
    static const QSet<QString> live_network_tests = {QStringLiteral("testFetchBuilds"),
                                                     QStringLiteral("testGetFilesReturnsResults"),
                                                     QStringLiteral("testFileUrlsAreValid")};
    if (live_network_tests.contains(QString::fromLatin1(QTest::currentTestFunction())) &&
        !qEnvironmentVariableIsSet("SAK_RUN_LIVE_UUP_TESTS")) {
        QSKIP("Live UUP dump API network test; set SAK_RUN_LIVE_UUP_TESTS=1 to run");
    }
    downloader = new WindowsISODownloader(this);
    api = new UupDumpApi(this);
}

void WindowsISODownloaderTests::cleanup() {
    if (downloader) {
        downloader->cancel();
        delete downloader;
        downloader = nullptr;
    }
    if (api) {
        api->cancelAll();
        delete api;
        api = nullptr;
    }
}

/**
 * Test availableArchitectures()
 * Should return amd64 and arm64.
 */
void WindowsISODownloaderTests::testAvailableArchitectures() {
    auto archs = WindowsISODownloader::availableArchitectures();
    // Exact ordered list; size()==2 + order-independent contains() accepted a reordered
    // {arm64,amd64}.
    QCOMPARE(archs, QStringList({"amd64", "arm64"}));
}

/**
 * Test availableChannels()
 * Should return exactly the five UUP dump release rings.
 */
void WindowsISODownloaderTests::testAvailableChannels() {
    auto channels = WindowsISODownloader::availableChannels();
    // The exact ordered ring list; the set-only contains() checks accepted any permutation, but the
    // production order maps directly to the wizard dropdown display order.
    QCOMPARE(channels,
             QList<UupDumpApi::ReleaseChannel>({UupDumpApi::ReleaseChannel::Retail,
                                                UupDumpApi::ReleaseChannel::ReleasePreview,
                                                UupDumpApi::ReleaseChannel::Beta,
                                                UupDumpApi::ReleaseChannel::Dev,
                                                UupDumpApi::ReleaseChannel::Canary}));
}

/**
 * Test fetchBuilds() with real network call to UUP dump API.
 * Should emit buildsFetched with at least one result.
 */
void WindowsISODownloaderTests::testFetchBuilds() {
    // Opt-in live network test; init() skips it unless SAK_RUN_LIVE_UUP_TESTS is set.
    QSignalSpy buildsSpy(downloader, &WindowsISODownloader::buildsFetched);
    QSignalSpy errorSpy(downloader, &WindowsISODownloader::downloadError);

    downloader->fetchBuilds("amd64", UupDumpApi::ReleaseChannel::Retail);

    // Wait up to 15 seconds for whichever signal lands first. QSignalSpy::wait()
    // latches the count on entry, so an emission that already arrived is invisible to
    // it, and it never looks at the error spy -- an early apiError would still burn the
    // whole timeout. Polling the absolute counts settles as soon as either one fires.
    QTRY_VERIFY_WITH_TIMEOUT(buildsSpy.count() > 0 || errorSpy.count() > 0, 15'000);

    if (errorSpy.count() > 0) {
        const QString error = errorSpy.at(0).at(0).toString();
        QFAIL(qPrintable(QStringLiteral("Opted-in UUP build fetch failed: %1").arg(error)));
    }

    QCOMPARE(buildsSpy.count(), 1);

    auto builds = buildsSpy.at(0).at(0).value<QList<UupDumpApi::BuildInfo>>();
    qInfo() << "Builds fetched:" << builds.size();
    QVERIFY2(!builds.isEmpty(), "Expected at least one Retail build");

    // Verify build info fields
    const auto& first = builds.first();
    QVERIFY(!first.uuid.isEmpty());
    QVERIFY(!first.build.isEmpty());
    QCOMPARE(first.arch, "amd64");
}

/**
 * Test cancel() aborts an in-flight API fetch.
 *
 * The primary claim is a CRASH regression: cancelAll() aborts every pending QNetworkReply, and
 * abort() delivers finished() SYNCHRONOUSLY, whose slot removes the reply from the very list
 * being walked. Iterating that list directly is use-after-free / iterator invalidation, so
 * "the process is still alive after this line" is the assertion QVERIFY(true) stands for.
 * The spy makes the functional half non-vacuous: once aborted, the fetch must never deliver
 * results.
 *
 * No request leaves the PC (CI's network gate, run 46884381461, found this test reaching
 * api.uupdump.net). Qt's application proxy is a loopback server that reads the tunnel request and
 * answers nothing, so the fetch is a real QNetworkReply still in flight when cancel() runs, which
 * is what the crash claim needs: an injected reply's abort() finishes asynchronously.
 */
void WindowsISODownloaderTests::testCancel() {
    const auto let_go = std::make_shared<std::atomic<bool>>(false);
    sak::test::ScriptedLoopbackHttpServer proxy(std::vector<sak::test::LoopbackHttpReply>{
        {.head = {}, .pieces = {}, .deferred = [let_go]() {
             for (int waited = 0; waited < kProxyHoldMs && !let_go->load();
                  waited += kProxyPollMs) {
                 std::this_thread::sleep_for(std::chrono::milliseconds(kProxyPollMs));
             }
             return sak::test::LoopbackHttpReply{.head = "HTTP/1.1 502 Bad Gateway\r\n",
                                                 .pieces = {}};
         }}});
    // Declared after the server, so it runs first on every exit path and the server's thread,
    // waiting in the reply above, can end before the server is destroyed.
    const auto release_proxy = qScopeGuard([let_go]() { let_go->store(true); });
    QVERIFY(proxy.listening());

    const QNetworkProxy previous_proxy = QNetworkProxy::applicationProxy();
    const auto restore_proxy =
        qScopeGuard([previous_proxy]() { QNetworkProxy::setApplicationProxy(previous_proxy); });
    const QNetworkProxy loopback(QNetworkProxy::HttpProxy,
                                 QStringLiteral("127.0.0.1"),
                                 proxy.port());
    QNetworkProxy::setApplicationProxy(loopback);

    QSignalSpy buildsSpy(downloader, &WindowsISODownloader::buildsFetched);
    downloader->fetchBuilds("amd64", UupDumpApi::ReleaseChannel::Retail);

    // The fetch asked the loopback proxy for a tunnel to the API, so it went nowhere else.
    QTRY_VERIFY2_WITH_TIMEOUT(!proxy.requests().empty(),
                              "The fetch never reached the loopback proxy: it went to the network",
                              kProxyRequestWaitMs);
    const std::string tunnel = proxy.requests().front();
    QVERIFY2(tunnel.starts_with("CONNECT api.uupdump.net:443 "), tunnel.c_str());

    const auto delivered_before_cancel = buildsSpy.count();
    // The proxy has answered nothing, so the reply is still in flight.
    QCOMPARE(delivered_before_cancel, 0);
    downloader->cancel();
    QTest::qWait(500);

    // An aborted fetch reports an apiError, never a buildsFetched: the count cannot grow.
    // (isDownloading() is deliberately NOT asserted here -- fetchBuilds never sets the
    // downloading flag, so it reads false with or without the cancel.)
    QCOMPARE(buildsSpy.count(), delivered_before_cancel);
    // Surviving the abort/teardown above (no crash, no hang) is the rest of the claim.
    QVERIFY(true);
}

/**
 * Test channel display names are non-empty.
 */
void WindowsISODownloaderTests::testChannelDisplayNames() {
    using RC = UupDumpApi::ReleaseChannel;
    // Each channel maps to its exact display name; the old `!isEmpty()` loop caught no wrong label.
    QCOMPARE(UupDumpApi::channelToDisplayName(RC::Retail), QStringLiteral("Public Release"));
    QCOMPARE(UupDumpApi::channelToDisplayName(RC::ReleasePreview),
             QStringLiteral("Release Preview"));
    QCOMPARE(UupDumpApi::channelToDisplayName(RC::Beta), QStringLiteral("Beta Channel"));
    QCOMPARE(UupDumpApi::channelToDisplayName(RC::Dev), QStringLiteral("Dev Channel"));
    QCOMPARE(UupDumpApi::channelToDisplayName(RC::Canary), QStringLiteral("Canary Channel"));
}

/**
 * Test getFiles() returns non-empty file list.
 * Verifies the URL validation logic accepts Microsoft CDN HTTP URLs.
 */
void WindowsISODownloaderTests::testGetFilesReturnsResults() {
    // Opt-in live network test; init() skips it unless SAK_RUN_LIVE_UUP_TESTS is set.
    // First fetch a build UUID from the API
    QSignalSpy buildsSpy(api, &UupDumpApi::buildsFetched);
    QSignalSpy buildErrorSpy(api, &UupDumpApi::apiError);

    api->fetchAvailableBuilds("amd64", UupDumpApi::ReleaseChannel::Retail);

    // Poll absolute counts for the same reason as testFetchBuilds.
    const bool ok = QTest::qWaitFor(
        [&]() { return buildsSpy.count() > 0 || buildErrorSpy.count() > 0; }, 15'000);
    QVERIFY2(ok, "Opted-in UUP build fetch timed out after 15 seconds");
    const QString build_error = buildErrorSpy.isEmpty() ? QString()
                                                        : buildErrorSpy.at(0).at(0).toString();
    QVERIFY2(buildErrorSpy.isEmpty(),
             qPrintable(QStringLiteral("Opted-in UUP build fetch failed: %1").arg(build_error)));

    auto builds = buildsSpy.at(0).at(0).value<QList<UupDumpApi::BuildInfo>>();
    QVERIFY2(!builds.isEmpty(), "Opted-in UUP build fetch returned no builds");

    // Now fetch files for the first build
    QString uuid = builds.first().uuid;
    QSignalSpy filesSpy(api, &UupDumpApi::filesFetched);
    QSignalSpy fileErrorSpy(api, &UupDumpApi::apiError);

    api->getFiles(uuid, "en-us", "PROFESSIONAL");

    QTRY_VERIFY_WITH_TIMEOUT(filesSpy.count() > 0 || fileErrorSpy.count() > 0, 15'000);
    if (fileErrorSpy.count() > 0) {
        const QString error = fileErrorSpy.at(0).at(0).toString();
        QFAIL(qPrintable(QStringLiteral("Opted-in UUP file fetch failed: %1").arg(error)));
    }

    QCOMPARE(filesSpy.count(), 1);

    auto files = filesSpy.at(0).at(1).value<QList<UupDumpApi::FileInfo>>();
    qInfo() << "Files fetched:" << files.size();
    QVERIFY2(!files.isEmpty(),
             "Expected non-empty file list (URL validation may be rejecting valid Microsoft CDN "
             "URLs)");
}

/**
 * Test that file URLs from getFiles() are well-formed.
 * Verifies filenames are safe (no path traversal) and URLs are valid.
 */
void WindowsISODownloaderTests::testFileUrlsAreValid() {
    // Opt-in live network test; init() skips it unless SAK_RUN_LIVE_UUP_TESTS is set.
    // First fetch a build UUID
    QSignalSpy buildsSpy(api, &UupDumpApi::buildsFetched);
    QSignalSpy buildErrorSpy(api, &UupDumpApi::apiError);

    api->fetchAvailableBuilds("amd64", UupDumpApi::ReleaseChannel::Retail);

    const bool ok = QTest::qWaitFor(
        [&]() { return buildsSpy.count() > 0 || buildErrorSpy.count() > 0; }, 15'000);
    QVERIFY2(ok, "Opted-in UUP build fetch timed out after 15 seconds");
    const QString build_error = buildErrorSpy.isEmpty() ? QString()
                                                        : buildErrorSpy.at(0).at(0).toString();
    QVERIFY2(buildErrorSpy.isEmpty(),
             qPrintable(QStringLiteral("Opted-in UUP build fetch failed: %1").arg(build_error)));

    auto builds = buildsSpy.at(0).at(0).value<QList<UupDumpApi::BuildInfo>>();
    QVERIFY2(!builds.isEmpty(), "Opted-in UUP build fetch returned no builds");

    QString uuid = builds.first().uuid;
    QSignalSpy filesSpy(api, &UupDumpApi::filesFetched);
    QSignalSpy fileErrorSpy(api, &UupDumpApi::apiError);

    api->getFiles(uuid, "en-us", "PROFESSIONAL");

    const bool filesOk =
        QTest::qWaitFor([&]() { return filesSpy.count() > 0 || fileErrorSpy.count() > 0; }, 15'000);
    QVERIFY2(filesOk, "Opted-in UUP file fetch timed out after 15 seconds");
    const QString file_error = fileErrorSpy.isEmpty() ? QString()
                                                      : fileErrorSpy.at(0).at(0).toString();
    QVERIFY2(fileErrorSpy.isEmpty(),
             qPrintable(QStringLiteral("Opted-in UUP file fetch failed: %1").arg(file_error)));

    auto files = filesSpy.at(0).at(1).value<QList<UupDumpApi::FileInfo>>();
    QVERIFY2(!files.isEmpty(), "Opted-in UUP file fetch returned no files");

    for (const auto& file_entry : files) {
        validateFileEntry(file_entry);
    }

    qInfo() << "Validated" << files.size() << "file URLs successfully";
}

void WindowsISODownloaderTests::validateFileEntry(const UupDumpApi::FileInfo& entry) {
    QVERIFY2(!entry.fileName.contains(".."),
             qPrintable("Path traversal in filename: " + entry.fileName));
    QVERIFY2(!entry.fileName.contains('/') && !entry.fileName.contains('\\'),
             qPrintable("Directory separator in filename: " + entry.fileName));

    QUrl url(entry.url);
    QVERIFY2(url.isValid(), qPrintable("Invalid URL for: " + entry.fileName));

    QString scheme = url.scheme().toLower();
    QVERIFY2(scheme == "http" || scheme == "https",
             qPrintable("Unexpected scheme " + scheme + " for: " + entry.fileName));

    QVERIFY2(UupDumpApi::isValidSha256(entry.sha256),
             qPrintable("No valid SHA-256 for: " + entry.fileName));
}

#include <QApplication>
int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    WindowsISODownloaderTests tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

#include "test_windows_iso_downloader.moc"
