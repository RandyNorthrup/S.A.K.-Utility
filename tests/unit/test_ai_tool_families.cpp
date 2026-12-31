// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The headless tool families the Workflows engine and the chat run through the tool runner:
// download_file, sak_package_manager and sak_offline_downloader. Nothing here reaches the network
// or the package manager: what is exercised is what each family refuses before it does anything,
// what prepare() tells the judge and the card, the gates' order (a change's gate only after its
// preflight, an offline operation's gate only after its arguments passed), and a family run end
// to end through AiFamilyToolRunner. The families' full behavior (moved here unchanged from the
// AI panel) is also covered through the panel's tool-dispatch suite until phase F.

#include "sak/ai/ai_artifact_store.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/tools/ai_download_tool_handler.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_offline_tool_handler.h"
#include "sak/ai/tools/ai_package_tool_handler.h"
#include "sak/app_paths.h"
#include "sak/chocolatey_manager.h"
#include "sak/package_list_manager.h"

#include "../support/web_fetch_fakes.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QUuid>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

using namespace sak;
using namespace sak::ai;
using namespace sak::ai::test;

namespace {

constexpr int kSettleWaitMs = 10'000;

AiToolCallContext assistedContext() {
    AiToolCallContext context;
    context.access_mode = AiAccessMode::AssistedFullAccess;
    context.session_policy = AiToolPolicy::MutatingRequiresLease;
    context.user_message = QStringLiteral("please install git");
    return context;
}

QString errorOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

QString refusalFor(const IAiToolFamilyHandler& handler,
                   const QString& tool_name,
                   const QJsonObject& arguments,
                   const AiToolCallContext& context) {
    AiToolPreparation preparation;
    handler.prepare(tool_name, arguments, context, &preparation);
    return preparation.refusal;
}

// ------------------------------------------------------------------ download_file on the seams

constexpr int kStopAfterMs = 100;
const QString kCdnHost = QStringLiteral("cdn.example.net");
/// A small cap, so a test can prove the cap holds while the body streams.
constexpr qint64 kSmallDownloadCap = 4096;
constexpr qsizetype kDownloadPieceBytes = 1024;
constexpr qsizetype kOverCapPieces = 10;

/// A chat to download into, in a temporary folder of its own.
struct DownloadChat {
    QTemporaryDir root;
    std::unique_ptr<ConversationStore> store;
    AiToolCallContext context;
    bool ready{false};

    DownloadChat() : store(std::make_unique<ConversationStore>(root.path())) {
        QString error;
        ready = root.isValid() && store->startSession(QStringLiteral("Download checks"), &error);
        context.access_mode = AiAccessMode::AssistedFullAccess;
        context.session_policy = AiToolPolicy::MutatingRequiresLease;
        context.session_store = store->sessionSnapshot();
    }

    /// The files the chat's downloads folder holds.
    [[nodiscard]] QStringList downloads() const {
        QString error;
        const QString folder = store->artifactSubdir(QStringLiteral("downloads"), &error);
        return QDir(folder).entryList(QDir::Files | QDir::Hidden | QDir::System);
    }
};

/// download_file on @p rig's seams within @p limits, into @p chat.
QJsonObject downloadThrough(const Rig& rig,
                            const DownloadChat& chat,
                            const QString& url,
                            const AiDownloadLimits& limits = {}) {
    return AiDownloadToolHandler::download(
        rig.deps(), limits, chat.context, url, QStringLiteral("file.bin"));
}

QString downloadRefusal(const QJsonObject& result) {
    return result.value(QStringLiteral("refusal")).toString();
}

QString downloadError(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

TransportStep binary(const QByteArray& body, const QHash<QByteArray, QByteArray>& extra = {}) {
    return page("application/octet-stream", body, extra);
}

}  // namespace

class TestAiToolFamilies : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        // download_file streams into a work folder in this run's temporary folder.
        QVERIFY(sak::app_paths::initializeDataRoot());
        QVERIFY(sak::app_paths::establishSessionTempDirectory());
    }

    // ------------------------------------------------------------------ download_file

    void downloadRefusesWhatItMustNotFetch() {
        const AiDownloadToolHandler handler;
        const AiToolCallContext context = assistedContext();
        // No chat to write into.
        QVERIFY(errorOf(AiDownloadToolHandler::download(
                            context, QStringLiteral("https://example.com/a.zip"), {}))
                    .contains(QStringLiteral("No active AI session")));
        QVERIFY(refusalFor(handler,
                           QStringLiteral("download_file"),
                           QJsonObject{{QStringLiteral("url"), QStringLiteral("https://e.com/a")}},
                           context)
                    .contains(QStringLiteral("No active AI session")));
    }

    void downloadFileNamesAndHostsAreChecked_data() {
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("filename");
        QTest::addColumn<QString>("expected");
        QTest::newRow("http") << QStringLiteral("http://example.com/a.zip") << QString()
                              << QStringLiteral("Only https URLs are accepted");
        QTest::newRow("credentials") << QStringLiteral("https://user:pw@example.com/a.zip")
                                     << QString() << QStringLiteral("not allowed");
        QTest::newRow("localhost") << QStringLiteral("https://localhost/a.zip") << QString()
                                   << QStringLiteral("not allowed");
        QTest::newRow("private literal") << QStringLiteral("https://192.168.1.10/a.zip")
                                         << QString() << QStringLiteral("not allowed");
        QTest::newRow("link-local literal") << QStringLiteral("https://169.254.169.254/latest")
                                            << QString() << QStringLiteral("not allowed");
        QTest::newRow("carrier-grade NAT literal")
            << QStringLiteral("https://100.100.100.200/latest") << QString()
            << QStringLiteral("not allowed");
        QTest::newRow("device name")
            << QStringLiteral("https://example.com/x") << QStringLiteral("CON.txt")
            << QStringLiteral("not a usable Windows file name");
        QTest::newRow("stream") << QStringLiteral("https://example.com/x")
                                << QStringLiteral("a.txt:hidden")
                                << QStringLiteral("not a usable Windows file name");
    }

    void downloadFileNamesAndHostsAreChecked() {
        QFETCH(QString, url);
        QFETCH(QString, filename);
        QFETCH(QString, expected);
        // With a chat open, the refusal named is the URL's or the file name's own.
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path());
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("Download checks"), &error), qPrintable(error));
        AiToolCallContext context = assistedContext();
        context.session_store = store.sessionSnapshot();
        const QString name =
            AiDownloadToolHandler::resolveFileName(context, QUrl(url), url, filename, &error);
        QVERIFY(name.isEmpty());
        QVERIFY2(error.contains(expected), qPrintable(error));
        // The same chat takes a plain https file under its own name.
        error.clear();
        QCOMPARE(AiDownloadToolHandler::resolveFileName(
                     context,
                     QUrl(QStringLiteral("https://example.com/tools/a.zip")),
                     QStringLiteral("https://example.com/tools/a.zip"),
                     QString(),
                     &error),
                 QStringLiteral("a.zip"));
    }

    void downloadPrepareNamesHostAndFile() {
        const AiDownloadToolHandler handler;
        const AiToolCallRequest request = handler.policyRequest(
            QStringLiteral("download_file"),
            QJsonObject{{QStringLiteral("url"), QStringLiteral("https://example.com/a.zip")}});
        QCOMPARE(request.operation, QStringLiteral("download"));
        QCOMPARE(request.command_preview, QStringLiteral("https://example.com/a.zip"));
        QCOMPARE(handler.toolNames(), QStringList{QStringLiteral("download_file")});
    }

    // ------------------------------------------------------------------ download_file, guarded

    void downloadRefusesNonPublicLiterals_data() {
        QTest::addColumn<QString>("url");
        const char* const rows[] = {
            "https://127.0.0.1/f.bin",
            "https://[::1]/f.bin",
            "https://10.1.2.3/f.bin",
            "https://172.16.5.4/f.bin",
            "https://192.168.1.1/f.bin",
            "https://169.254.169.254/latest",
            "https://[fe80::1]/f.bin",
            "https://100.64.0.1/f.bin",
            "https://100.127.255.254/f.bin",
            "https://[fc00::1]/f.bin",
            "https://[fd00:ec2::254]/f.bin",
            "https://224.0.0.251/f.bin",
            "https://[ff02::1]/f.bin",
            "https://0.0.0.0/f.bin",
            "https://[::]/f.bin",
            "https://192.0.2.10/f.bin",
            "https://198.51.100.7/f.bin",
            "https://203.0.113.9/f.bin",
            "https://[2001:db8::1]/f.bin",
            "https://[::ffff:127.0.0.1]/f.bin",
            "https://[::ffff:10.0.0.1]/f.bin",
            "https://[64:ff9b::a00:1]/f.bin",
            "https://[64:ff9b::c0a8:101]/f",
            "https://255.255.255.255/f.bin",
            "https://198.18.0.1/f.bin",
        };
        for (const char* row : rows) {
            QTest::newRow(row) << QString::fromLatin1(row);
        }
    }

    void downloadRefusesNonPublicLiterals() {
        QFETCH(QString, url);
        DownloadChat chat;
        QVERIFY(chat.ready);
        Rig rig({binary("never")});
        const AiDownloadToolHandler handler(rig.deps(), AiDownloadLimits{});
        AiToolPreparation preparation;
        handler.prepare(QStringLiteral("download_file"),
                        QJsonObject{{QStringLiteral("url"), url}},
                        chat.context,
                        &preparation);
        QVERIFY2(preparation.refusal.contains(QStringLiteral("not allowed")),
                 qPrintable(preparation.refusal));
        const QJsonObject result = downloadThrough(rig, chat, url);
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY2(downloadError(result).contains(QStringLiteral("not allowed")),
                 qPrintable(downloadError(result)));
        QVERIFY(rig.transport->targets().isEmpty());
        QVERIFY(chat.downloads().isEmpty());
    }

    void downloadRefusesANameThatResolvesPrivate_data() {
        QTest::addColumn<QStringList>("answers");
        QTest::newRow("private") << QStringList{QStringLiteral("10.0.0.5")};
        QTest::newRow("loopback") << QStringList{QStringLiteral("127.0.0.1")};
        QTest::newRow("loopback v6") << QStringList{QStringLiteral("::1")};
        QTest::newRow("ula") << QStringList{QStringLiteral("fd00::5")};
        QTest::newRow("cgnat") << QStringList{QStringLiteral("100.64.1.1")};
        QTest::newRow("metadata") << QStringList{QStringLiteral("169.254.169.254")};
        QTest::newRow("mapped") << QStringList{QStringLiteral("::ffff:192.168.0.1")};
        QTest::newRow("nat64") << QStringList{QStringLiteral("64:ff9b::a00:5")};
        QTest::newRow("mixed") << QStringList{kPublicA, QStringLiteral("192.168.7.7")};
    }

    void downloadRefusesANameThatResolvesPrivate() {
        QFETCH(QStringList, answers);
        DownloadChat chat;
        QVERIFY(chat.ready);
        Rig rig({binary("internal file")});
        rig.resolver->answer(kDocsHost, {answers});
        const QJsonObject result =
            downloadThrough(rig, chat, QStringLiteral("https://docs.example.com/f.bin"));
        QCOMPARE(downloadRefusal(result), QStringLiteral("private_address"));
        QVERIFY(rig.transport->targets().isEmpty());
        QVERIFY(chat.downloads().isEmpty());
    }

    void downloadRefusesARedirectToAPrivateHost() {
        DownloadChat chat;
        QVERIFY(chat.ready);
        Rig rig({redirect("https://cdn.example.net/f.bin"), binary("internal file")});
        rig.resolver->answer(kCdnHost, {{QStringLiteral("192.168.1.20")}});
        const QJsonObject result =
            downloadThrough(rig, chat, QStringLiteral("https://docs.example.com/f.bin"));
        QCOMPARE(downloadRefusal(result), QStringLiteral("private_address"));
        QCOMPARE(rig.transport->targets().size(), 1);
        // A redirect to a refused URL (a private literal) is refused as such.
        Rig literal({redirect("https://10.0.0.9/f.bin"), binary("internal file")});
        QCOMPARE(downloadRefusal(
                     downloadThrough(literal, chat, QStringLiteral("https://docs.example.com/f"))),
                 QStringLiteral("redirect_refused"));
        QCOMPARE(literal.transport->targets().size(), 1);
        QVERIFY(chat.downloads().isEmpty());
    }

    // A Workflows-tab run has no chat: its download lands in the run's own folder.
    void aStandaloneRunDownloadsIntoItsOwnFolder() {
        QTemporaryDir runs;
        QVERIFY(runs.isValid());
        Rig rig({binary("the file")});
        AiToolCallContext context = assistedContext();
        context.artifacts = std::make_shared<const AiRunArtifactStore>(runs.path(),
                                                                       QStringLiteral("run_1"));
        const QJsonObject result =
            AiDownloadToolHandler::download(rig.deps(),
                                            AiDownloadLimits(),
                                            context,
                                            QStringLiteral("https://docs.example.com/f.bin"),
                                            QStringLiteral("file.bin"));
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(downloadError(result)));
        const QString landed = result.value(QStringLiteral("path")).toString();
        QCOMPARE(QFileInfo(landed).canonicalFilePath(),
                 QFileInfo(runs.path() + QStringLiteral("/run_1/downloads/file.bin"))
                     .canonicalFilePath());
        QFile file(landed);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("the file"));
    }

    void downloadFollowsARedirectToAnotherPublicHost() {
        DownloadChat chat;
        QVERIFY(chat.ready);
        Rig rig({redirect("https://cdn.example.net/f.bin"), binary("the file")});
        rig.resolver->answer(kCdnHost, {{kPublicB}});
        const QJsonObject result =
            downloadThrough(rig, chat, QStringLiteral("https://docs.example.com/f.bin"));
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(downloadError(result)));
        const QList<AiWebFetchTarget> targets = rig.transport->targets();
        QCOMPARE(targets.size(), 2);
        QCOMPARE(targets.at(1).host, kCdnHost);
        QCOMPARE(targets.at(1).address, QHostAddress(kPublicB));
        QCOMPARE(rig.resolver->calls(kDocsHost), 1);
        QCOMPARE(rig.resolver->calls(kCdnHost), 1);
    }

    void downloadPinsTheCheckedAddress() {
        // A rebinding name: public when checked, loopback when asked again.
        const QString host = QStringLiteral("rebind.example.com");
        const QByteArray body = QByteArray("the downloaded bytes ").repeated(kOverCapPieces);
        DownloadChat chat;
        QVERIFY(chat.ready);
        TransportStep step = binary(body);
        step.piece_bytes = kDownloadPieceBytes / kOverCapPieces;
        Rig rig({step});
        rig.resolver->answer(host, {{kPublicA}, {QStringLiteral("127.0.0.1")}});
        const QJsonObject result =
            downloadThrough(rig, chat, QStringLiteral("https://rebind.example.com/tool.zip"));
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(downloadError(result)));
        QCOMPARE(rig.resolver->calls(host), 1);
        const QList<AiWebFetchTarget> targets = rig.transport->targets();
        QCOMPARE(targets.size(), 1);
        QCOMPARE(targets.first().address, QHostAddress(kPublicA));
        QCOMPARE(targets.first().host, host);
        QCOMPARE(targets.first().accept_encoding, QByteArray("identity"));
        // The result the tool has always given, and the file it names.
        QFile file(result.value(QStringLiteral("path")).toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), body);
        QCOMPARE(result.value(QStringLiteral("size_bytes")).toInteger(), body.size());
        QCOMPARE(result.value(QStringLiteral("sha256")).toString(),
                 QString::fromLatin1(
                     QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex()));
        QCOMPARE(result.value(QStringLiteral("source_url")).toString(),
                 QStringLiteral("https://rebind.example.com/tool.zip"));
    }

    void downloadCapIsEnforcedWhileStreaming_data() {
        QTest::addColumn<bool>("declared");
        QTest::newRow("streamed past the cap") << false;
        QTest::newRow("declared past the cap") << true;
    }

    void downloadCapIsEnforcedWhileStreaming() {
        QFETCH(bool, declared);
        DownloadChat chat;
        QVERIFY(chat.ready);
        const QByteArray body(kDownloadPieceBytes * kOverCapPieces, 'x');
        QHash<QByteArray, QByteArray> headers;
        if (declared) {
            headers.insert("content-length", QByteArray::number(body.size()));
        }
        TransportStep step = binary(body, headers);
        step.piece_bytes = kDownloadPieceBytes;
        Rig rig({step});
        const QJsonObject result = downloadThrough(
            rig,
            chat,
            QStringLiteral("https://docs.example.com/big.iso"),
            AiDownloadLimits{.max_bytes = kSmallDownloadCap, .timeout_ms = kAiDownloadTimeoutMs});
        QCOMPARE(downloadRefusal(result), QStringLiteral("too_large"));
        // Stopped at the first piece past the cap (or before any, for a declared length), never
        // after the whole body.
        const int expected_pieces =
            declared ? 0 : static_cast<int>(kSmallDownloadCap / kDownloadPieceBytes) + 1;
        QCOMPARE(rig.transport->pieces(), expected_pieces);
        QVERIFY(chat.downloads().isEmpty());
    }

    void downloadStops() {
        DownloadChat chat;
        QVERIFY(chat.ready);
        chat.context.cancel_token = CancellationToken::createRoot(QStringLiteral("download-stop"));
        TransportStep stalled;
        stalled.stall = true;
        Rig rig({stalled});
        const CancellationToken token = chat.context.cancel_token;
        std::thread stopper([token] {
            std::this_thread::sleep_for(std::chrono::milliseconds(kStopAfterMs));
            token.cancel(QStringLiteral("the user stopped the turn"));
        });
        QElapsedTimer timer;
        timer.start();
        const QJsonObject result =
            downloadThrough(rig, chat, QStringLiteral("https://docs.example.com/f.bin"));
        stopper.join();
        QCOMPARE(downloadRefusal(result), QStringLiteral("cancelled"));
        QVERIFY(timer.elapsed() < kAiDownloadTimeoutMs);
        QVERIFY(chat.downloads().isEmpty());
    }

    void downloadRefusesWhatItCannotKeep_data() {
        QTest::addColumn<int>("step_kind");
        QTest::addColumn<QString>("refusal");
        QTest::newRow("compressed") << 0 << QStringLiteral("encoding");
        QTest::newRow("404") << 1 << QStringLiteral("http_status");
        QTest::newRow("no content") << 2 << QStringLiteral("http_status");
    }

    void downloadRefusesWhatItCannotKeep() {
        QFETCH(int, step_kind);
        QFETCH(QString, refusal);
        TransportStep missing = binary("gone");
        missing.response.status = 404;
        TransportStep empty = binary({});
        empty.response.status = 204;
        const QList<TransportStep> steps = {
            binary(deflated("packed"), {{"content-encoding", "deflate"}}),
            missing,
            empty,
        };
        DownloadChat chat;
        QVERIFY(chat.ready);
        Rig rig({steps.at(step_kind)});
        const QJsonObject result =
            downloadThrough(rig, chat, QStringLiteral("https://docs.example.com/f.bin"));
        QCOMPARE(downloadRefusal(result), refusal);
        QVERIFY(chat.downloads().isEmpty());
    }

    // ------------------------------------------------------------------ sak_package_manager

    void packageFamilyRefusesWithoutItsManagerOrInChat() {
        const AiPackageToolHandler missing(nullptr);
        QVERIFY(!missing.available());
        const QJsonObject install{
            {QStringLiteral("operation"), QStringLiteral("install")},
            {QStringLiteral("package_id"), QStringLiteral("git")},
        };
        QVERIFY(errorOf(missing.run(assistedContext(), install, {}))
                    .contains(QStringLiteral("not available")));
        AiToolCallContext chat = assistedContext();
        chat.access_mode = AiAccessMode::ChatAndResearch;
        QVERIFY(errorOf(missing.run(chat, install, {})).contains(QStringLiteral("Chat mode")));
    }

    void packageGateIsNotAskedWhenTheFamilyCannotRun() {
        const AiPackageToolHandler missing(nullptr);
        bool asked = false;
        const auto gate = [&asked](const AiToolCallContext&, const QString&) {
            asked = true;
            return QJsonObject{};
        };
        (void)missing.run(assistedContext(),
                          QJsonObject{
                              {QStringLiteral("operation"), QStringLiteral("install")},
                              {QStringLiteral("package_id"), QStringLiteral("git")},
                          },
                          gate);
        QVERIFY(!asked);
    }

    void packagePrepareShowsTheChange() {
        const AiPackageToolHandler handler(nullptr);
        AiToolPreparation preparation;
        handler.prepare(QStringLiteral("sak_package_manager"),
                        QJsonObject{
                            {QStringLiteral("operation"), QStringLiteral("install")},
                            {QStringLiteral("package_id"), QStringLiteral("git")},
                            {QStringLiteral("version"), QStringLiteral("2.50.0")},
                        },
                        assistedContext(),
                        &preparation);
        QVERIFY(preparation.refusal.isEmpty());
        QCOMPARE(preparation.subject.target.value_or(QString()), QStringLiteral("git"));
        QCOMPARE(preparation.subject.command.value_or(QString()),
                 AiPackageToolHandler::changePreview(
                     QStringLiteral("install"), QStringLiteral("git"), QStringLiteral("2.50.0")));
        QVERIFY(!refusalFor(handler,
                            QStringLiteral("sak_package_manager"),
                            QJsonObject{{QStringLiteral("operation"), QStringLiteral("explode")}},
                            assistedContext())
                     .isEmpty());
    }

    void packageTokensAreRefusedNotRepaired() {
        QCOMPARE(AiPackageToolHandler::safePackageToken(QStringLiteral("  Git ")),
                 QStringLiteral("git"));
        QVERIFY(AiPackageToolHandler::safePackageToken(QStringLiteral("fire/fox")).isEmpty());
        QVERIFY(AiPackageToolHandler::safePackageToken(QStringLiteral("a b")).isEmpty());
        QVERIFY(AiPackageToolHandler::safePackageToken(QString(129, QLatin1Char('a'))).isEmpty());
        QVERIFY(AiPackageToolHandler::isChangeOperation(QStringLiteral("uninstall")));
        QVERIFY(AiPackageToolHandler::isReadOperation(QStringLiteral("installed_version")));
        QVERIFY(!AiPackageToolHandler::isChangeOperation(QStringLiteral("search")));
    }

    // ------------------------------------------------------------------ sak_offline_downloader

    void offlineFamilyRefusesWithoutItsListsOrInChat() {
        const AiOfflineToolHandler missing(AiOfflineToolHandler::Services{});
        QVERIFY(errorOf(missing.run(assistedContext(),
                                    QJsonObject{
                                        {QStringLiteral("operation"), QStringLiteral("presets")},
                                    },
                                    {}))
                    .contains(QStringLiteral("not available")));
        AiToolCallContext chat = assistedContext();
        chat.access_mode = AiAccessMode::ChatAndResearch;
        QVERIFY(errorOf(missing.run(chat,
                                    QJsonObject{
                                        {QStringLiteral("operation"), QStringLiteral("presets")},
                                    },
                                    {}))
                    .contains(QStringLiteral("Chat mode")));
    }

    void offlinePresetsComeFromThePackageLists() {
        PackageListManager lists;
        const AiOfflineToolHandler handler(
            AiOfflineToolHandler::Services{.package_lists = &lists, .operation_running = {}});
        const QJsonObject result =
            handler.run(assistedContext(),
                        QJsonObject{{QStringLiteral("operation"), QStringLiteral("presets")}},
                        {});
        QVERIFY2(result.value(QStringLiteral("success")).toBool(), qPrintable(errorOf(result)));
        QCOMPARE(result.value(QStringLiteral("preset_count")).toInt(),
                 static_cast<int>(PackageListManager::presetNames().size()));
    }

    void offlineOutputDirectoryIsCheckedBeforeTheGate_data() {
        QTest::addColumn<QString>("output_dir");
        QTest::addColumn<QString>("expected");
        QTest::newRow("relative") << QStringLiteral("relative\\out")
                                  << QStringLiteral("must be an absolute path");
        QTest::newRow("windows") << QDir::fromNativeSeparators(qEnvironmentVariable("SystemRoot")) +
                                        QStringLiteral("/Temp/sak")
                                 << QStringLiteral("protected system location");
    }

    void offlineOutputDirectoryIsCheckedBeforeTheGate() {
        QFETCH(QString, output_dir);
        QFETCH(QString, expected);
        PackageListManager lists;
        const AiOfflineToolHandler handler(
            AiOfflineToolHandler::Services{.package_lists = &lists, .operation_running = {}});
        bool asked = false;
        const auto gate = [&asked](const AiToolCallContext&, const QString&, const QJsonObject&) {
            asked = true;
            return true;
        };
        const QJsonObject result = handler.runOperation(
            assistedContext(),
            QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("direct_download")},
                {QStringLiteral("packages"),
                 QJsonArray{QJsonObject{{QStringLiteral("package_id"), QStringLiteral("git")}}}},
                {QStringLiteral("output_dir"), output_dir},
            },
            QStringLiteral("direct_download"),
            gate);
        QVERIFY2(errorOf(result).contains(expected), qPrintable(errorOf(result)));
        QVERIFY(!asked);
    }

    void offlineGateRefusalStopsTheOperation() {
        PackageListManager lists;
        const auto running = std::make_shared<std::atomic_bool>(false);
        const AiOfflineToolHandler handler(
            AiOfflineToolHandler::Services{.package_lists = &lists, .operation_running = running});
        int asked = 0;
        const auto gate = [&asked](const AiToolCallContext&, const QString&, const QJsonObject&) {
            ++asked;
            return false;
        };
        const QJsonObject result = handler.runOperation(
            assistedContext(),
            QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("install_bundle")},
                {QStringLiteral("manifest_path"), QStringLiteral("C:/bundle/manifest.json")},
            },
            QStringLiteral("install_bundle"),
            gate);
        QCOMPARE(asked, 1);
        QVERIFY(errorOf(result).contains(QStringLiteral("declined or canceled")));
        QVERIFY(!running->load());
        QVERIFY(!handler.operationRunning());
    }

    void offlinePackedOnlyMustBeABoolean() {
        PackageListManager lists;
        const AiOfflineToolHandler handler(
            AiOfflineToolHandler::Services{.package_lists = &lists, .operation_running = {}});
        const QJsonObject result = handler.runOperation(
            assistedContext(),
            QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("install_bundle")},
                {QStringLiteral("manifest_path"), QStringLiteral("C:/b/manifest.json")},
                {QStringLiteral("packed_only"), 1},
            },
            QStringLiteral("install_bundle"),
            {});
        QVERIFY2(errorOf(result).contains(QStringLiteral("packed_only")),
                 qPrintable(errorOf(result)));
        QVERIFY(AiOfflineToolHandler::needsPackages(QStringLiteral("build_bundle")));
        QVERIFY(!AiOfflineToolHandler::needsPackages(QStringLiteral("install_bundle")));
    }

    // ------------------------------------------------------------------ through the runner

    // mutating feeds the Workflows change log: what changes the PC. A download into the chat's
    // artifacts and a package search do not; an offline output folder outside the app's data
    // folder and a bundle build do.
    void mutatingMeansAChangeToThePc() {
        const auto packages = std::make_shared<AiPackageToolHandler>(nullptr);
        PackageListManager lists;
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(packages));
        QVERIFY(runner.addHandler(std::make_shared<AiDownloadToolHandler>()));
        QVERIFY(
            runner.addHandler(std::make_shared<AiOfflineToolHandler>(AiOfflineToolHandler::Services{
                .package_lists = &lists, .packages = packages.get(), .operation_running = {}})));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path() + QStringLiteral("/sessions"));
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("Change log"), &error), qPrintable(error));
        AiToolCallContext context = assistedContext();
        context.session_store = store.sessionSnapshot();
        const auto call = [](const QString& name, const QJsonObject& arguments) {
            return OpenAIFunctionCall{
                .call_id = QStringLiteral("c1"),
                .name = name,
                .arguments_json =
                    QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact)),
            };
        };
        const AiToolPreparation download = runner.prepare(
            call(QStringLiteral("download_file"),
                 QJsonObject{{QStringLiteral("url"), QStringLiteral("https://example.com/a.zip")}}),
            context);
        QVERIFY2(download.refusal.isEmpty(), qPrintable(download.refusal));
        QVERIFY(!download.mutating);
        const AiToolPreparation search =
            runner.prepare(call(QStringLiteral("sak_package_manager"),
                                QJsonObject{
                                    {QStringLiteral("operation"), QStringLiteral("search")},
                                    {QStringLiteral("query"), QStringLiteral("7zip")},
                                }),
                           context);
        QVERIFY(!search.mutating);
        QVERIFY(search.parallel_read);
        const QJsonArray git{QJsonObject{{QStringLiteral("package_id"), QStringLiteral("git")}}};
        const QJsonObject managed{
            {QStringLiteral("operation"), QStringLiteral("direct_download")},
            {QStringLiteral("packages"), git},
        };
        QVERIFY(!runner.prepare(call(QStringLiteral("sak_offline_downloader"), managed), context)
                     .mutating);
        // A folder of the model's choosing, outside the app's own folder (the test's temporary
        // folder can sit under it, which the family refuses as protected). Only judged here:
        // prepare() never creates it.
        QJsonObject outside = managed;
        outside.insert(QStringLiteral("output_dir"),
                       QDir::rootPath() + QStringLiteral("sak-h3-offline-chosen-") +
                           QUuid::createUuid().toString(QUuid::WithoutBraces));
        const AiToolPreparation chosen =
            runner.prepare(call(QStringLiteral("sak_offline_downloader"), outside), context);
        QVERIFY2(chosen.refusal.isEmpty(), qPrintable(chosen.refusal));
        QVERIFY(chosen.mutating);
        QJsonObject bundle = outside;
        bundle.insert(QStringLiteral("operation"), QStringLiteral("build_bundle"));
        QVERIFY(runner.prepare(call(QStringLiteral("sak_offline_downloader"), bundle), context)
                    .mutating);
    }

    void familiesRunThroughTheProductRunner() {
        const auto packages = std::make_shared<AiPackageToolHandler>(nullptr);
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(packages));
        QVERIFY(runner.addHandler(std::make_shared<AiDownloadToolHandler>()));
        QVERIFY(runner.addHandler(std::make_shared<AiOfflineToolHandler>(
            AiOfflineToolHandler::Services{.packages = packages.get(), .operation_running = {}})));
        QVERIFY(runner.hasTool(QStringLiteral("download_file")));
        QVERIFY(runner.hasTool(QStringLiteral("sak_offline_downloader")));

        QList<AiToolSettlement> settled;
        connect(&runner,
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });
        AiToolRunRequest request;
        request.call.call_id = QStringLiteral("c1");
        request.call.name = QStringLiteral("sak_package_manager");
        request.call.arguments_json = QStringLiteral("{\"operation\":\"version\"}");
        request.context = assistedContext();
        const AiToolPreparation preparation = runner.prepare(request.call, request.context);
        QVERIFY(preparation.refusal.isEmpty());
        QVERIFY(preparation.parallel_read);
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kSettleWaitMs);
        QCOMPARE(settled.first().kind, AiToolSettlementKind::Output);
        QVERIFY(settled.first().tool_reported_failure);
        QVERIFY(settled.first().failure_reason.contains(QStringLiteral("not available")));
    }
};

QTEST_GUILESS_MAIN(TestAiToolFamilies)
#include "test_ai_tool_families.moc"
