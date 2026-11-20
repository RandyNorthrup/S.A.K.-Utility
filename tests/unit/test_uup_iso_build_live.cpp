// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_uup_iso_build_live.cpp
/// @brief A real UUP build, end to end, and what the finished ISO really holds. Opt-in only: it
///        downloads about 9 GB from Microsoft, needs about 40 GB free beside the program and an
///        elevated session, and takes two to seven hours. Never on the workstation.
///
/// Environment:
///   SAK_RUN_LIVE_UUP_BUILD=1      run at all
///   SAK_LIVE_UUP_BUILD            the build to pick by its number's start, e.g. "26300."
///   SAK_LIVE_UUP_CHANNEL          retail | releasepreview | beta | dev | canary (default retail)
///   SAK_LIVE_UUP_EDITIONS         UUP dump codes joined with ';' (default PROFESSIONAL)
///   SAK_LIVE_UUP_OUT              folder for the ISO and report.json (default: data\downloads)
///   QTEST_FUNCTION_TIMEOUT=46800000  QtTest stops a test function after 5 minutes otherwise
///
/// After the build, the ISO's install.wim is read out with the bundled 7-Zip into the run folder,
/// every image in it is read with DISM (/Get-WimInfo) and the first one is mounted read-only for
/// /Get-Packages, so the report shows the version, the servicing build, the editions and the
/// installed packages: the proof that the ISO is the build that was chosen.
///
/// The test hardware guard stays on. Its one exception, which only SAK_RUN_LIVE_UUP_BUILD=1 turns
/// on, lets DISM through for image files (test_hardware_guard.h); servicing's own dismArguments
/// holds every DISM command line to the run folder.

#include "sak/app_paths.h"
#include "sak/bundled_tools_manager.h"
#include "sak/process_runner.h"
#include "sak/uup_dump_api.h"
#include "sak/uup_iso_builder.h"
#include "sak/windows_image_servicer.h"

#include "../support/test_hardware_guard.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

constexpr int kApiWaitMs = 60'000;
/// The whole build: servicing has no overall limit of its own (each DISM step has one), so
/// this wait only has to outlast a slow PC. A Windows 10 VM (4 GB, 4 vCPU, testpc2, 2026-11-18)
/// was still servicing its last image, Windows Setup's, when the earlier five hours ran out.
constexpr int kBuildWaitMs = 12 * 60 * 60 * 1000;
constexpr int kDismWaitMs = 30 * 60 * 1000;
constexpr qsizetype kDismTailChars = 600;  ///< How much of a failed mount's output the report keeps

UupDumpApi::ReleaseChannel channelFromEnv() {
    const QString name = qEnvironmentVariable("SAK_LIVE_UUP_CHANNEL").toLower();
    if (name == QStringLiteral("releasepreview")) {
        return UupDumpApi::ReleaseChannel::ReleasePreview;
    }
    if (name == QStringLiteral("beta")) {
        return UupDumpApi::ReleaseChannel::Beta;
    }
    if (name == QStringLiteral("dev")) {
        return UupDumpApi::ReleaseChannel::Dev;
    }
    if (name == QStringLiteral("canary")) {
        return UupDumpApi::ReleaseChannel::Canary;
    }
    return UupDumpApi::ReleaseChannel::Retail;
}

constexpr double kMsPerMinute = 60'000.0;

QString firstError(const QSignalSpy& spy) {
    return spy.isEmpty() ? QString() : spy.first().first().toString();
}

QString dism() {
    return sak::system32Path(QStringLiteral("dism.exe"));
}

sak::ProcessResult runDism(const QStringList& args) {
    sak::ProcessStreamingRequest request;
    // /Mount-Image starts wimserv.exe, which must outlive dism.exe and serve the image until the
    // unmount, as servicing lets it (windows_image_servicer's dismMount). Without it the proof
    // mount failed in the 2026-11-18 run and stayed registered, Invalid, while the same read-only
    // mount by hand, outside a Job, succeeded at the same path length (testpc2).
    if (args.value(0) == QStringLiteral("/Mount-Image")) {
        request.options = {.child_policy = sak::ChildProcessPolicy::WaitForJobEmpty,
                           .job_wait_ms = sak::windows_image::kToolHelperWaitMs,
                           .children_leave_job = true};
    }
    request.program = dism();
    // DISM's log in this run's folder (TMP), as servicing's own calls write theirs.
    request.args =
        QStringList{QStringLiteral("/English")} + args +
        QStringList{QStringLiteral("/LogPath:") +
                    QDir::toNativeSeparators(
                        QDir(QDir::tempPath()).filePath(QStringLiteral("proof-dism.log")))};
    request.timeout_ms = kDismWaitMs;
    return sak::runProcessStreaming(request);
}

}  // namespace

class TestUupIsoBuildLive : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void theChosenBuildIsTheBuildInTheIso_Network();

private:
    void reportIso(const QString& iso, const QString& build, QJsonObject& report);
    void fetchSet(UupDumpApi& api,
                  const QString& editions,
                  QString* update_id,
                  QList<UupDumpApi::FileInfo>* set);
    void logProgress(int percent, const QString& text);
    QString m_lastProgress;
};

void TestUupIsoBuildLive::initTestCase() {
    if (qEnvironmentVariable("SAK_RUN_LIVE_UUP_BUILD") != QStringLiteral("1")) {
        QSKIP("A live UUP build downloads about 9 GB; set SAK_RUN_LIVE_UUP_BUILD=1 to run it.");
    }
    QVERIFY(sak::test::allowImageFileDismForLiveUupBuild());
    QVERIFY(sak::app_paths::initializeDataRoot());
    QVERIFY(sak::app_paths::establishSessionTempDirectory());
}

void TestUupIsoBuildLive::reportIso(const QString& iso, const QString& build, QJsonObject& report) {
    // The ISO's install.wim is read out with the bundled 7-Zip into this run's folder (TMP), so
    // DISM reads and mounts files there and nothing else.
    QTemporaryDir work(QDir(QDir::tempPath()).filePath(QStringLiteral("uup-proof-XXXXXX")));
    QVERIFY(work.isValid());
    const QString media = QDir(work.path()).filePath(QStringLiteral("media"));
    sak::ProcessStreamingRequest unpack;
    unpack.program = sak::BundledToolsManager::instance().toolPath("chocolatey/tools", "7z.exe");
    unpack.args = {QStringLiteral("x"),
                   QStringLiteral("-y"),
                   QStringLiteral("-o%1").arg(QDir::toNativeSeparators(media)),
                   QDir::toNativeSeparators(iso),
                   QStringLiteral("sources\\install.wim")};
    unpack.timeout_ms = kDismWaitMs;
    const auto unpacked = sak::runProcessStreaming(unpack);
    QVERIFY2(unpacked.exit_code == 0, qPrintable(unpacked.std_out + unpacked.std_err));
    const QString wim =
        QDir::toNativeSeparators(QDir(media).filePath(QStringLiteral("sources/install.wim")));
    const auto listing =
        runDism({QStringLiteral("/Get-WimInfo"), QStringLiteral("/WimFile:") + wim});
    QJsonArray images;
    QList<sak::windows_image::WimImage> parsed;
    for (const int index : sak::windows_image::parseWimIndexes(listing.std_out)) {
        const auto details = runDism({QStringLiteral("/Get-WimInfo"),
                                      QStringLiteral("/WimFile:") + wim,
                                      QStringLiteral("/Index:%1").arg(index)});
        const auto image = sak::windows_image::parseWimImage(details.std_out);
        QVERIFY2(image.has_value(), qPrintable(details.std_out));
        parsed.append(*image);
        images.append(QJsonObject{{"index", image->index},
                                  {"name", image->name},
                                  {"edition", image->edition},
                                  {"version", image->version},
                                  {"servicepack_build", image->sp_build}});
    }
    report.insert(QStringLiteral("images"), images);
    // The build is proved from each image's own metadata (DISM /Get-WimInfo: version and servicing
    // build); the package list of image 1 shows which updates are in it.
    const auto chosen = *sak::windows_image::parseBuild(build);
    const auto matches = sak::windows_image::buildMatches(parsed, chosen);
    report.insert(QStringLiteral("build_matches"), matches.has_value());
    QVERIFY2(matches, qPrintable(matches ? QString() : matches.error()));
    // Image 1 is mounted read-only where servicing mounts, a new folder of this run's directly in
    // data\temp (short), let go of for the mount; it is discarded whatever DISM said (testpc2,
    // 2026-11-18: a failed mount in this run's folder stayed registered), and a failed mount fails.
    const auto mount = sak::app_paths::createRunMountFolder();
    QVERIFY2(mount, qPrintable(mount ? QString() : mount.error()));
    const auto remove = qScopeGuard([&mount] { sak::app_paths::removeRunMountFolder(*mount); });
    QVERIFY(sak::app_paths::releaseRunMountFolder(*mount));
    const QString mount_dir = QStringLiteral("/MountDir:") + QDir::toNativeSeparators(*mount);
    const auto mounted = runDism({QStringLiteral("/Mount-Image"),
                                  QStringLiteral("/ImageFile:") + wim,
                                  QStringLiteral("/Index:1"),
                                  mount_dir,
                                  QStringLiteral("/ReadOnly")});
    QStringList names;
    if (mounted.exit_code == 0) {
        const auto list = runDism({QStringLiteral("/Image:") + QDir::toNativeSeparators(*mount),
                                   QStringLiteral("/Get-Packages")});
        for (const QString& line : list.std_out.split(QLatin1Char('\n'))) {
            if (line.startsWith(QStringLiteral("Package Identity"))) {
                names.append(line.section(QLatin1Char(':'), 1).trimmed());
            }
        }
    }
    (void)runDism({QStringLiteral("/Unmount-Image"), mount_dir, QStringLiteral("/Discard")});
    report.insert(QStringLiteral("packages_image_1"), QJsonArray::fromStringList(names));
    QVERIFY2(mounted.exit_code == 0, qPrintable(mounted.std_out.right(kDismTailChars)));
    QVERIFY2(!names.isEmpty(), "DISM listed no package in image 1");
}

void TestUupIsoBuildLive::fetchSet(UupDumpApi& api,
                                   const QString& editions,
                                   QString* update_id,
                                   QList<UupDumpApi::FileInfo>* set) {
    const QString wanted = qEnvironmentVariable("SAK_LIVE_UUP_BUILD", QStringLiteral("26300."));
    QSignalSpy builds(&api, &UupDumpApi::buildsFetched);
    QSignalSpy errors(&api, &UupDumpApi::apiError);
    api.fetchAvailableBuilds(QStringLiteral("amd64"), channelFromEnv());
    QVERIFY(QTest::qWaitFor([&]() { return !builds.isEmpty() || !errors.isEmpty(); }, kApiWaitMs));
    QVERIFY2(errors.isEmpty(), qPrintable(firstError(errors)));
    for (const auto& build : builds.first().first().value<QList<UupDumpApi::BuildInfo>>()) {
        if (build.build.startsWith(wanted) && update_id->isEmpty()) {
            *update_id = build.uuid;
        }
    }
    QVERIFY2(!update_id->isEmpty(), qPrintable(QStringLiteral("no build %1 offered").arg(wanted)));
    QSignalSpy files(&api, &UupDumpApi::filesFetched);
    api.getFiles(*update_id, QStringLiteral("en-us"), editions);
    QVERIFY(QTest::qWaitFor([&]() { return !files.isEmpty() || !errors.isEmpty(); }, kApiWaitMs));
    QVERIFY2(errors.isEmpty(), qPrintable(firstError(errors)));
    *set = files.first().at(1).value<QList<UupDumpApi::FileInfo>>();
}

void TestUupIsoBuildLive::theChosenBuildIsTheBuildInTheIso_Network() {
    const QString editions = qEnvironmentVariable("SAK_LIVE_UUP_EDITIONS",
                                                  QStringLiteral("PROFESSIONAL"));
    UupDumpApi api;
    QString update_id;
    QList<UupDumpApi::FileInfo> set;
    fetchSet(api, editions, &update_id, &set);
    if (QTest::currentTestFailed()) {
        return;
    }
    const QString out = qEnvironmentVariable(
        "SAK_LIVE_UUP_OUT", QDir(sak::app_paths::dataRoot()).filePath(QStringLiteral("downloads")));
    QVERIFY(QDir().mkpath(out));
    const QString iso = QDir(out).filePath(QStringLiteral("Win11_%1.iso").arg(api.fetchedBuild()));
    UupIsoBuilder builder;
    QSignalSpy done(&builder, &UupIsoBuilder::buildCompleted);
    QSignalSpy failed(&builder, &UupIsoBuilder::buildError);
    connect(&builder, &UupIsoBuilder::progressUpdated, this, &TestUupIsoBuildLive::logProgress);
    QElapsedTimer took;
    took.start();
    builder.startBuild(
        {set, iso, editions, QStringLiteral("en-us"), update_id, api.fetchedBuild()});
    QVERIFY(QTest::qWaitFor([&]() { return !done.isEmpty() || !failed.isEmpty(); }, kBuildWaitMs));
    QJsonObject report{{"build", api.fetchedBuild()},
                       {"editions", editions},
                       {"iso", iso},
                       {"minutes", static_cast<double>(took.elapsed()) / kMsPerMinute}};
    if (failed.isEmpty()) {
        report.insert(QStringLiteral("size"), QFileInfo(iso).size());
        reportIso(iso, api.fetchedBuild(), report);
    } else {
        report.insert(QStringLiteral("error"), firstError(failed));
    }
    QFile json(QDir(out).filePath(QStringLiteral("report.json")));
    QVERIFY(json.open(QIODevice::WriteOnly));
    json.write(QJsonDocument(report).toJson());
    json.close();
    QVERIFY2(failed.isEmpty(), qPrintable(firstError(failed)));
}

void TestUupIsoBuildLive::logProgress(int percent, const QString& text) {
    if (text != m_lastProgress) {
        m_lastProgress = text;
        qInfo().noquote() << percent << text;
    }
}

QTEST_GUILESS_MAIN(TestUupIsoBuildLive)
#include "test_uup_iso_build_live.moc"
