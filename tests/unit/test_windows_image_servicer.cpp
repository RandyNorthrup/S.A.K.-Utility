// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_windows_image_servicer.cpp
/// @brief The parts of bringing a UUP-built ISO to the chosen build that need no DISM: which
///        package in the set is what (the 26300.10066 set L5 built, as UUP dump lists it), DISM's
///        description of an image, the build-match gate (a base-only 26100.1 ISO for a chosen
///        26300.10066 is refused), the edition check, the host-DISM rule, the scratch space, and
///        cdimage's command line. The servicing run itself is proved live (tests/README.md).

#include "sak/app_paths.h"
#include "sak/windows_image_servicer.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QtTest>

#include <cstdio>
#include <optional>
#include <string>

#include <windows.h>

namespace wi = sak::windows_image;

namespace {

/// The 26300.10066 Pro en-us set's update files (UUP dump, 2026-11-16), among a few others.
QStringList set26300() {
    return {QStringLiteral("U:/UUPs/Windows11.0-KB5043080-x64.msu"),
            QStringLiteral("U:/UUPs/Windows11.0-KB5132057-x64.msu"),
            QStringLiteral("U:/UUPs/Windows11.0-KB5121794-x64.cab"),
            QStringLiteral("U:/UUPs/Windows11.0-KB5133853-x64.cab"),
            QStringLiteral("U:/UUPs/Windows11.0-KB5128977-x64.cab"),
            QStringLiteral("U:/UUPs/Windows11.0-KB5127694-x64-NDP481.cab"),
            QStringLiteral("U:/UUPs/professional_en-us.esd"),
            QStringLiteral("U:/UUPs/0344497f-5f08-49b5-9eae-6adf91923a2e.AggregatedMetadata.cab"),
            QStringLiteral("U:/UUPs/DesktopDeployment.cab")};
}

/// The names inside its AggregatedMetadata cab (expand -D), less the hundreds of language ones.
QStringList metadata26300() {
    return {QStringLiteral("DotNetServicingCompDB.xml.cab"),
            QStringLiteral("DesktopTargetCompDB_professional_en-us.xml.cab"),
            QStringLiteral("outer.AggregatedMetadata_KB5132057.cab"),
            QStringLiteral("SafeOSDUCompDB_KB5133853.xml.cab"),
            QStringLiteral("SSUCompDB_KB5132056-express.xml.cab"),
            QStringLiteral("SetupDUCompDB_KB5128977.xml.cab"),
            QStringLiteral("EKBUpdateCompDB_KB5121794.xml.cab"),
            QStringLiteral("outer.AggregatedMetadata_KB5043080.cab")};
}

QString wimInfo(int index, const QString& version, int sp_build, const QString& edition) {
    return QStringLiteral(
               "Deployment Image Servicing and Management tool\r\n"
               "Version: 10.0.26100.5074\r\n\r\n"
               "Details for image : install.wim\r\n\r\n"
               "Index : %1\r\n"
               "Name : Windows 11 Pro\r\n"
               "Description : Windows 11 Pro\r\n"
               "Size : 18,431,123,456 bytes\r\n"
               "WIM Bootable : No\r\n"
               "Architecture : x64\r\n"
               "Hal : <undefined>\r\n"
               "Version : %2\r\n"
               "ServicePack Build : %3\r\n"
               "ServicePack Level : 0\r\n"
               "Edition : %4\r\n"
               "Installation : Client\r\n\r\n"
               "The operation completed successfully.\r\n")
        .arg(QString::number(index), version, QString::number(sp_build), edition);
}


// ============================================================================
// The fake tools: serviceIso runs this binary as its dism, expand and 7z. A run's folder holds
// fake-tools.cfg (what the tools do) and fake-tools.log (one line per call, in order).
// ============================================================================

constexpr auto kLingerSwitch = "--fake-tool-linger";
const QString kFakeConfig = QStringLiteral("fake-tools.cfg");
const QString kFakeLog = QStringLiteral("fake-tools.log");
constexpr int kFakeToolFailed = 1;

/// The run folder of the fake tools, which the test sets before serviceIso starts them (they
/// inherit it); only a call shaped like dism ("/English ..."), expand ("-D") or 7z ("x") is one.
constexpr auto kFakeRootVariable = "SAK_TEST_FAKE_SERVICING_TOOLS";

QString fakeRootFor(const QStringList& args) {
    const QString first = args.value(0);
    // DISM, expand -D (listing) or -F (unpacking Setup's update), 7-Zip, and cdimage.
    const bool tool_call = first == QStringLiteral("/English") || first == QStringLiteral("-D") ||
                           first == QStringLiteral("x") ||
                           args.value(1) == QStringLiteral("-F:*") ||
                           first.startsWith(QStringLiteral("-bootdata:"));
    return tool_call ? qEnvironmentVariable(kFakeRootVariable) : QString();
}

QString fakeSetting(const QString& root, const QString& key) {
    QFile file(QDir(root).filePath(kFakeConfig));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    for (const QByteArray& line : file.readAll().split('\n')) {
        const QString text = QString::fromUtf8(line).trimmed();
        if (text.startsWith(key + QLatin1Char('='))) {
            return text.mid(key.size() + 1);
        }
    }
    return {};
}

void fakeLog(const QString& root, const QString& line) {
    QFile file(QDir(root).filePath(kFakeLog));
    if (file.open(QIODevice::Append)) {
        file.write(line.toUtf8() + '\n');
    }
}

void fakePrint(const QString& text) {
    std::fputs(text.toUtf8().constData(), stdout);
    std::fflush(stdout);
}

/// 7z x -y -o<media> <iso> [member]: the media with an install.wim and a boot.wim. With
/// linger_ms set, a child of this tool runs on that long after it exits.
int fakeSevenZip(const QString& root, const QStringList& args) {
    const QString media = args.value(2).mid(2);
    QDir().mkpath(QDir(media).filePath(QStringLiteral("sources")));
    for (const QString& name : {QStringLiteral("install.wim"), QStringLiteral("boot.wim")}) {
        QFile wim(QDir(media).filePath(QStringLiteral("sources/") + name));
        if (!wim.open(QIODevice::WriteOnly)) {
            return kFakeToolFailed;
        }
        wim.write("wim");
    }
    const QString linger = fakeSetting(root, QStringLiteral("linger_ms"));
    if (!linger.isEmpty()) {
        QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                {QString::fromLatin1(kLingerSwitch), linger});
    }
    return 0;
}

/// DISM /Mount-Image: with mount_server_ms, a child that runs on that long after the mount (as
/// wimserv.exe serves a mounted image until the unmount); the mounted image holds a WinRE.
int fakeMount(const QString& root, const QStringList& args) {
    if (fakeSetting(root, QStringLiteral("mount")) == QStringLiteral("fail")) {
        fakePrint(QStringLiteral("Error: 0xc1420127\r\n"));
        return kFakeToolFailed;
    }
    const QString server = fakeSetting(root, QStringLiteral("mount_server_ms"));
    if (!server.isEmpty()) {
        QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                {QString::fromLatin1(kLingerSwitch), server});
    }
    const QString mount = args.filter(QStringLiteral("/MountDir:")).value(0).mid(10);
    const QDir recovery(QDir(mount).filePath(QStringLiteral("Windows/System32/Recovery")));
    QDir().mkpath(recovery.path());
    QFile winre(recovery.filePath(QStringLiteral("Winre.wim")));
    if (winre.open(QIODevice::WriteOnly)) {
        winre.write("wim");
    }
    return 0;
}

/// DISM /Get-MountedWimInfo: the mounts fake-tools.cfg lists ("mounted=<folder>|<folder>").
int fakeMountedImages(const QString& root) {
    QString listing = QStringLiteral("Mounted images:\r\n\r\n");
    const QString mounted = fakeSetting(root, QStringLiteral("mounted"));
    for (const QString& folder : mounted.split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
        listing += QStringLiteral(
                       "Mount Dir : %1\r\nImage File : x.wim\r\nImage Index : 1\r\n"
                       "Mounted Read/Write : No\r\nStatus : Invalid\r\n\r\n")
                       .arg(folder);
    }
    fakePrint(listing);
    return 0;
}

/// DISM /Add-Package: refused for the KB in fail_kb, or for every package with add=fail.
int fakeAddPackage(const QString& root, const QStringList& args) {
    const QString fail_kb = fakeSetting(root, QStringLiteral("fail_kb"));
    if (!fail_kb.isEmpty() && !args.filter(fail_kb).isEmpty()) {
        fakePrint(QStringLiteral("Error: 0x800f0922\r\n"));
        return kFakeToolFailed;
    }
    if (fakeSetting(root, QStringLiteral("add")) == QStringLiteral("fail")) {
        fakePrint(QStringLiteral("Error: 0x800f081e\r\n"));
        return kFakeToolFailed;
    }
    return 0;
}

/// True when another handle holds @p folder open without sharing delete, so that it cannot be
/// opened for delete (the way S.A.K.'s no_follow hold keeps a folder).
bool mountFolderIsHeld(const QString& folder) {
    const std::wstring name = QDir::toNativeSeparators(folder).toStdWString();
    const HANDLE handle = CreateFileW(name.c_str(),
                                      DELETE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                      nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_SHARING_VIOLATION;
    }
    CloseHandle(handle);
    return false;
}

/// DISM /Unmount-Image: refused while the folder is held, as DISM refuses it.
int fakeUnmount(const QString& root, const QStringList& args) {
    const QString mount = args.filter(QStringLiteral("/MountDir:")).value(0).mid(10);
    // As DISM does (testpc2, 2026-11-17): it cannot unmount from a folder another program holds
    // open without sharing delete (S.A.K.'s no_follow hold).
    if (mountFolderIsHeld(mount)) {
        fakePrint(
            QStringLiteral("Error: 0xc1420117\r\n\r\nThe directory could not be "
                           "completely unmounted.\r\n"));
        return kFakeToolFailed;
    }
    fakeLog(root, QStringLiteral("mount folder there: %1").arg(QDir(mount).exists() ? 1 : 0));
    // As DISM's unmount of a real image does (testpc2, 2026-11-17): the image's files go, and a
    // new, empty folder is left under the name.
    if (QDir(mount).exists() && QDir(mount).removeRecursively()) {
        QDir().mkdir(mount);
    }
    return 0;
}

/// DISM /Export-Image: the destination image file, made (or added to).
int fakeExport(const QStringList& args) {
    const QString option = QStringLiteral("/DestinationImageFile:");
    QFile exported(args.filter(option).value(0).mid(option.size()));
    if (!exported.open(QIODevice::Append)) {
        return kFakeToolFailed;
    }
    exported.write("wim");
    return 0;
}

int fakeDism(const QString& root, const QStringList& args) {
    // As DISM does (testpc2, 2026-11-17): a /LogPath in a folder that does not exist fails the
    // command before it does anything.
    const QString log_switch = QStringLiteral("/LogPath:");
    const QString log_file = args.filter(log_switch).value(0).mid(log_switch.size());
    if (!log_file.isEmpty() && !QFileInfo(log_file).absoluteDir().exists()) {
        fakePrint(
            QStringLiteral("Error: 3\r\n\r\nAn error occurred while creating the log file.\r\n"));
        return kFakeToolFailed;
    }
    if (args.contains(QStringLiteral("/Get-WimInfo"))) {
        const QString index = args.filter(QStringLiteral("/Index:")).value(0).mid(7);
        if (index.isEmpty()) {
            fakePrint(QStringLiteral("Index : 1\r\nName : Windows 11 Pro\r\n\r\n"));
        } else {
            fakePrint(wimInfo(index.toInt(),
                              fakeSetting(root, QStringLiteral("version")),
                              fakeSetting(root, QStringLiteral("sp")).toInt(),
                              QStringLiteral("Professional")));
        }
        return 0;
    }
    if (args.contains(QStringLiteral("/Unmount-Image"))) {
        return fakeUnmount(root, args);
    }
    if (args.contains(QStringLiteral("/Get-MountedWimInfo"))) {
        return fakeMountedImages(root);
    }
    if (args.contains(QStringLiteral("/Mount-Image"))) {
        return fakeMount(root, args);
    }
    if (args.contains(QStringLiteral("/Add-Package"))) {
        return fakeAddPackage(root, args);
    }
    if (args.contains(QStringLiteral("/Export-Image"))) {
        return fakeExport(args);
    }
    return 0;
}

/// expand -D <cab>: the metadata names of the 26300 set.
int fakeExpand() {
    QString listing;
    for (const QString& name : metadata26300()) {
        listing += QStringLiteral("U:\\UUPs\\x.AggregatedMetadata.cab: %1\r\n").arg(name);
    }
    fakePrint(listing);
    return 0;
}

/// When this binary was started as one of servicing's tools, what that tool did; otherwise none.
std::optional<int> runAsFakeTool(const QStringList& arguments) {
    const QStringList args = arguments.mid(1);
    if (args.value(0) == QLatin1String(kLingerSwitch)) {
        QThread::msleep(args.value(1).toULong());
        return 0;
    }
    const QString root = fakeRootFor(args);
    if (root.isEmpty()) {
        return std::nullopt;
    }
    fakeLog(root, args.join(QLatin1Char(' ')));
    if (args.value(0) == QStringLiteral("x")) {
        return fakeSevenZip(root, args);
    }
    if (args.value(0) == QStringLiteral("-D")) {
        return fakeExpand();
    }
    return fakeDism(root, args);
}

/// A servicing run against the fake tools, in a folder of its own.
struct FakeRun {
    QTemporaryDir root;
    wi::ServicingJob job;
    QStringList log() const {
        QFile file(QDir(root.path()).filePath(kFakeLog));
        return file.open(QIODevice::ReadOnly)
                   ? QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)
                   : QStringList();
    }
};

/// @p settings go in fake-tools.cfg; @p with_updates puts the 26300 set's update files in the
/// UUP folder, so the run services the images; otherwise it is a base build that is only read.
void prepareFakeRun(FakeRun& run, const QStringList& settings, bool with_updates, int dism_build) {
    const QDir root(run.root.path());
    qputenv(kFakeRootVariable, run.root.path().toUtf8());
    QFile config(root.filePath(kFakeConfig));
    if (config.open(QIODevice::WriteOnly)) {
        config.write(settings.join(QLatin1Char('\n')).toUtf8());
    }
    root.mkpath(QStringLiteral("uup"));
    // The servicing folder is not made here: as windows_image::newServicingFolder names it, it does
    // not exist until servicing makes it.
    if (with_updates) {
        for (const QString& file : set26300()) {
            QFile empty(root.filePath(QStringLiteral("uup/") + QFileInfo(file).fileName()));
            (void)empty.open(QIODevice::WriteOnly);
        }
    }
    QFile iso(root.filePath(QStringLiteral("base.iso")));
    (void)iso.open(QIODevice::WriteOnly);
    const QString self = QCoreApplication::applicationFilePath();
    run.job.base_iso = root.filePath(QStringLiteral("base.iso"));
    run.job.uup_folder = root.filePath(QStringLiteral("uup"));
    run.job.work_folder = root.filePath(QStringLiteral("work"));
    // As app_paths::createRunMountFolder makes it: directly in data\temp, m and 4 hex digits.
    run.job.mount_folder = root.filePath(QStringLiteral("temp/m1234"));
    root.mkpath(QStringLiteral("temp/m1234"));
    run.job.serviced_iso = root.filePath(QStringLiteral("serviced.iso"));
    run.job.expected = *wi::parseBuild(QStringLiteral("26300.10066"));
    run.job.editions = {QStringLiteral("PROFESSIONAL")};
    run.job.tools = {self, self, self, self, dism_build};
}

}  // namespace

class TestWindowsImageServicer : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void buildsParseAsUupDumpNamesThem();
    void theSetsPackagesAreSortedByWhatTheMetadataSays();
    void aPackageTheMetadataDoesNotExplainIsRefused();
    void aPackageTheMetadataNamesButTheSetLacksIsRefused();
    void aBaseBuildSetHasNoPackages();
    void dismsDescriptionOfAnImageIsRead();
    void aBaseOnlyIsoIsRefusedForTheChosenBuild();
    void theChosenEditionsMustBeInTheIso();
    void anOlderHostDismIsRefusedWithTheReason();
    void scratchSpaceAndCdimageArguments();
    void theBuildsOwnDismIsCopiedWithItsProviders();
    void servicingRunsDismOnImageFilesOnly_data();
    void servicingRunsDismOnImageFilesOnly();
    void aToolsHelperThatFinishesInTimeIsWaitedFor();
    void aToolsHelperThatOutlivesTheWaitFailsTheStep();
    void aMountThatReportedAFailureIsStillDiscarded_data();
    void aMountThatReportedAFailureIsStillDiscarded();
    void theMountServerMayOutliveDismButNothingElseMay();
    void dismsListOfMountedImagesIsRead();
    void eachCumulativeUpdateGoesInAloneCheckpointFirst();
    void servicingFoldersHaveShortNames();
    void everyDismCallLogsInsideTheServicingFolder();
    void aTooDeepProgramFolderIsRefused();
    void onlyAnNtfsDriveCanBuild();
    void onlySaksOwnStaleMountsAreDiscarded();
    void aStaleSakMountIsDiscardedBeforeServicingAndReported();
    void everyMountGetsAFreshFolder();
    void aMountFolderChangedDuringTheMountIsDiscardedAndRefused();
    void aDismCallMayTakeSixHours();
};

void TestWindowsImageServicer::buildsParseAsUupDumpNamesThem() {
    const auto build = wi::parseBuild(QStringLiteral("26300.10066"));
    QVERIFY(build.has_value());
    QCOMPARE(build->build, 26'300);
    QCOMPARE(build->revision, 10'066);
    QCOMPARE(build->text(), QStringLiteral("26300.10066"));
    QVERIFY(!wi::parseBuild(QString()));
    QVERIFY(!wi::parseBuild(QStringLiteral("26300")));
    QVERIFY(!wi::parseBuild(QStringLiteral("10.0.26300.10066")));
}

void TestWindowsImageServicer::theSetsPackagesAreSortedByWhatTheMetadataSays() {
    const auto packages = wi::classifyUpdates(set26300(), metadata26300());
    QVERIFY2(packages, qPrintable(packages ? QString() : packages.error()));
    QVERIFY(packages->target_lcu.endsWith(QStringLiteral("KB5132057-x64.msu")));
    QCOMPARE(packages->checkpoint_lcus,
             QStringList({QStringLiteral("U:/UUPs/Windows11.0-KB5043080-x64.msu")}));
    QCOMPARE(packages->enablement,
             QStringList({QStringLiteral("U:/UUPs/Windows11.0-KB5121794-x64.cab")}));
    QVERIFY(packages->safe_os.endsWith(QStringLiteral("KB5133853-x64.cab")));
    QVERIFY(packages->setup_du.endsWith(QStringLiteral("KB5128977-x64.cab")));
    QCOMPARE(packages->dotnet,
             QStringList({QStringLiteral("U:/UUPs/Windows11.0-KB5127694-x64-NDP481.cab")}));
    QVERIFY(!packages->isEmpty());
}

void TestWindowsImageServicer::aPackageTheMetadataDoesNotExplainIsRefused() {
    QStringList files = set26300();
    files.append(QStringLiteral("U:/UUPs/Windows11.0-KB5999999-x64.cab"));
    const auto packages = wi::classifyUpdates(files, metadata26300());
    QVERIFY(!packages);
    QVERIFY2(packages.error().contains(QStringLiteral("KB5999999")), qPrintable(packages.error()));
}

void TestWindowsImageServicer::aPackageTheMetadataNamesButTheSetLacksIsRefused() {
    QStringList files = set26300();
    files.removeAll(QStringLiteral("U:/UUPs/Windows11.0-KB5132057-x64.msu"));
    const auto packages = wi::classifyUpdates(files, metadata26300());
    QVERIFY(!packages);
    QVERIFY2(packages.error().contains(QStringLiteral("KB5132057")), qPrintable(packages.error()));
}

void TestWindowsImageServicer::aBaseBuildSetHasNoPackages() {
    const auto packages = wi::classifyUpdates({QStringLiteral("U:/UUPs/professional_en-us.esd")},
                                              {});
    QVERIFY(packages);
    QVERIFY(packages->isEmpty());
}

void TestWindowsImageServicer::dismsDescriptionOfAnImageIsRead() {
    const auto image = wi::parseWimImage(
        wimInfo(1, QStringLiteral("10.0.26300"), 10'066, QStringLiteral("Professional")));
    QVERIFY(image.has_value());
    QCOMPARE(image->index, 1);
    QCOMPARE(image->name, QStringLiteral("Windows 11 Pro"));
    QCOMPARE(image->version, QStringLiteral("10.0.26300"));
    QCOMPARE(image->sp_build, 10'066);
    QCOMPARE(image->edition, QStringLiteral("Professional"));
    // DISM's own banner line "Version: 10.0.26100.5074" is not the image's version.
    QVERIFY(!wi::parseWimImage(QStringLiteral("Version: 10.0.26100.5074\r\nIndex : 1\r\n")));
    QCOMPARE(wi::parseWimIndexes(QStringLiteral("Index : 1\r\nName : A\r\n\r\nIndex : 2\r\n"
                                                "Name : B\r\n")),
             QList<int>({1, 2}));
}

// L5, v0.9.3: build 26300.10066 was chosen and the ISO's install.wim said 10.0.26100 SP Build 1.
// That ISO is refused, and the reason names what it is and what was chosen.
void TestWindowsImageServicer::aBaseOnlyIsoIsRefusedForTheChosenBuild() {
    const auto chosen = *wi::parseBuild(QStringLiteral("26300.10066"));
    const auto base = *wi::parseWimImage(
        wimInfo(1, QStringLiteral("10.0.26100"), 1, QStringLiteral("Professional")));
    const auto refused = wi::buildMatches({base}, chosen);
    QVERIFY(!refused);
    QVERIFY2(refused.error().contains(QStringLiteral("10.0.26100.1")) &&
                 refused.error().contains(QStringLiteral("10.0.26300.10066")) &&
                 refused.error().contains(QStringLiteral("not saved")),
             qPrintable(refused.error()));

    // The cumulative update without the enablement package: right revision, wrong build.
    const auto no_enablement = *wi::parseWimImage(
        wimInfo(1, QStringLiteral("10.0.26100"), 10'066, QStringLiteral("Professional")));
    QVERIFY(!wi::buildMatches({no_enablement}, chosen));
    // The right release, an older cumulative update: wrong revision.
    const auto older = *wi::parseWimImage(
        wimInfo(1, QStringLiteral("10.0.26300"), 9818, QStringLiteral("Professional")));
    QVERIFY(!wi::buildMatches({older}, chosen));

    const auto updated = *wi::parseWimImage(
        wimInfo(1, QStringLiteral("10.0.26300"), 10'066, QStringLiteral("Professional")));
    QVERIFY(wi::buildMatches({updated}, chosen));
    // Every image must be updated, not only the first.
    QVERIFY(!wi::buildMatches({updated, base}, chosen));
    QVERIFY(!wi::buildMatches({}, chosen));
}

void TestWindowsImageServicer::theChosenEditionsMustBeInTheIso() {
    const auto pro = *wi::parseWimImage(
        wimInfo(1, QStringLiteral("10.0.26300"), 10'066, QStringLiteral("Professional")));
    const auto home = *wi::parseWimImage(
        wimInfo(2, QStringLiteral("10.0.26300"), 10'066, QStringLiteral("Core")));
    QVERIFY(wi::editionsMatch({pro}, {QStringLiteral("PROFESSIONAL")}));
    QVERIFY(
        wi::editionsMatch({pro, home}, {QStringLiteral("professional"), QStringLiteral("core")}));
    const auto missing =
        wi::editionsMatch({pro}, {QStringLiteral("professional"), QStringLiteral("core")});
    QVERIFY(!missing);
    QVERIFY2(missing.error().contains(QStringLiteral("core")), qPrintable(missing.error()));

    // Without -e the converter makes every edition it can; only the chosen ones stay, removed
    // from the highest index down (DISM renumbers the images after one it deletes).
    const auto education = *wi::parseWimImage(
        wimInfo(3, QStringLiteral("10.0.26300"), 10'066, QStringLiteral("Education")));
    const auto enterprise = *wi::parseWimImage(
        wimInfo(4, QStringLiteral("10.0.26300"), 10'066, QStringLiteral("Enterprise")));
    QCOMPARE(wi::imagesToRemove({pro, home, education, enterprise},
                                {QStringLiteral("PROFESSIONAL"), QStringLiteral("CORE")}),
             QList<int>({4, 3}));
    // One edition: the converter was told it with -e, and nothing is removed.
    QVERIFY(wi::imagesToRemove({pro, education}, {QStringLiteral("PROFESSIONAL")}).isEmpty());
}

void TestWindowsImageServicer::anOlderHostDismIsRefusedWithTheReason() {
    QVERIFY(wi::hostDismCanService(26'200, 26'100));
    QVERIFY(wi::hostDismCanService(26'100, 26'100));
    const auto windows10 = wi::hostDismCanService(19'045, 26'100);
    QVERIFY(!windows10);
    QVERIFY2(windows10.error().contains(QStringLiteral("19045")) &&
                 windows10.error().contains(QStringLiteral("24H2")),
             qPrintable(windows10.error()));
    QVERIFY(!wi::hostDismCanService(0, 26'100));  // the version could not be read
    // An enablement-package release is serviced as its base image.
    QCOMPARE(wi::baseBuildOf(26'300), 26'100);
    QCOMPARE(wi::baseBuildOf(26'200), 26'100);
    QCOMPARE(wi::baseBuildOf(22'631), 22'621);
    QCOMPARE(wi::baseBuildOf(26'100), 26'100);
    QCOMPARE(wi::baseBuildOf(28'000), 28'000);
    QVERIFY(wi::hostDismCanService(26'200, wi::baseBuildOf(26'300)));
}

void TestWindowsImageServicer::scratchSpaceAndCdimageArguments() {
    constexpr qint64 kGiB = 1024LL * 1024 * 1024;
    QCOMPARE(wi::servicingScratchBytes(9 * kGiB), 30 * kGiB);
    QCOMPARE(wi::servicingScratchBytes(-1), 12 * kGiB);
    const QStringList args =
        wi::cdimageArguments(QStringLiteral("D:/SAK/data/temp/run-1/uup-service-x/media"),
                             QStringLiteral("D:/SAK/data/temp/run-1/uup-iso-y/serviced-Win11.iso"),
                             QStringLiteral("CCSA_X64FRE_EN-US_DV9"));
    QCOMPARE(args.first(),
             QStringLiteral("-bootdata:2#p0,e,bD:\\SAK\\data\\temp\\run-1\\uup-service-x\\media"
                            "\\boot\\etfsboot.com#pEF,e,bD:\\SAK\\data\\temp\\run-1\\"
                            "uup-service-x\\media\\efi\\microsoft\\boot\\efisys_noprompt.bin"));
    QVERIFY(args.contains(QStringLiteral("-udfver102")));
    QVERIFY(args.contains(QStringLiteral("-lCCSA_X64FRE_EN-US_DV9")));
    QCOMPARE(args.last(),
             QStringLiteral("D:\\SAK\\data\\temp\\run-1\\uup-iso-y\\serviced-Win11.iso"));
}

// A Windows 10 host's DISM cannot service a 24H2 image; the build's own, from Windows Setup's
// image, can. What is copied: dism.exe, its Dism folder whole, and the System32 libraries DISM
// loads; nothing else of System32.
void TestWindowsImageServicer::theBuildsOwnDismIsCopiedWithItsProviders() {
    QTemporaryDir pe;
    QTemporaryDir into;
    QVERIFY(pe.isValid() && into.isValid());
    const auto put = [](const QString& path) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write("MZ") == 2;
    };
    const QDir system32(pe.filePath(QStringLiteral("Windows/System32")));
    QVERIFY(put(system32.filePath(QStringLiteral("dism.exe"))));
    QVERIFY(put(system32.filePath(QStringLiteral("wimgapi.dll"))));
    QVERIFY(put(system32.filePath(QStringLiteral("kernel32.dll"))));
    QVERIFY(put(system32.filePath(QStringLiteral("Dism/DismCore.dll"))));
    QVERIFY(put(system32.filePath(QStringLiteral("Dism/en-US/DismCore.dll.mui"))));

    const auto copied = wi::copySetupDism(system32.path(), into.path());
    QVERIFY2(copied, qPrintable(copied ? QString() : copied.error()));
    const QDir out(into.path());
    QVERIFY(QFileInfo::exists(out.filePath(QStringLiteral("dism.exe"))));
    QVERIFY(QFileInfo::exists(out.filePath(QStringLiteral("wimgapi.dll"))));
    QVERIFY(QFileInfo::exists(out.filePath(QStringLiteral("Dism/DismCore.dll"))));
    QVERIFY(QFileInfo::exists(out.filePath(QStringLiteral("Dism/en-US/DismCore.dll.mui"))));
    QVERIFY(!QFileInfo::exists(out.filePath(QStringLiteral("kernel32.dll"))));

    QTemporaryDir bare;
    QTemporaryDir nowhere;
    QVERIFY(bare.isValid() && nowhere.isValid());
    QVERIFY(put(bare.filePath(QStringLiteral("dism.exe"))));
    const auto refused = wi::copySetupDism(bare.path(), nowhere.path());
    QVERIFY(!refused);
    QVERIFY2(refused.error().contains(QStringLiteral("Dism")), qPrintable(refused.error()));
}

namespace {
const QString kWork = QStringLiteral("W:\\l11\\data\\temp\\run-1\\uup-service-1");
const QString kSet = QStringLiteral("W:\\l11\\data\\temp\\sak_uup_1\\UUPs");
const QString kMount = QStringLiteral("W:\\l11\\data\\temp\\m1a2b");
QString inWork(const QString& relative) {
    return kWork + QLatin1Char('\\') + relative;
}
}  // namespace

// Servicing may run DISM on image files in its own folder, and nothing else: the commands it uses,
// with paths in its work folder (a package may also come from the UUP set), and a scratch folder
// there for the two that service an image. /Online, /Apply-Image, other commands, devices,
// volumes, drive roots and paths that climb out are refused before anything starts.
namespace {
/// The paths every row below uses.
struct DismRowPaths {
    QString mount = QStringLiteral("/MountDir:") + kMount;
    QString image = QStringLiteral("/Image:") + kMount;
    QString scratch = QStringLiteral("/ScratchDir:") + inWork(QStringLiteral("scratch"));
    QString wim = inWork(QStringLiteral("media\\sources\\install.wim"));
    QString lcu = QStringLiteral("/PackagePath:") + kSet + QStringLiteral("\\kb5132057.msu");
};

void addAllowedDismRows() {
    const DismRowPaths paths;
    const QString& mount = paths.mount;
    const QString& image = paths.image;
    const QString& scratch = paths.scratch;
    const QString& wim = paths.wim;
    const QString& lcu = paths.lcu;
    QTest::newRow("mount an image read-only") << QStringList{QStringLiteral("/Mount-Image"),
                                                             QStringLiteral("/ImageFile:") + wim,
                                                             QStringLiteral("/Index:1"),
                                                             mount,
                                                             QStringLiteral("/ReadOnly")}
                                              << true;
    QTest::newRow("add a package from the set")
        << QStringList{image, QStringLiteral("/Add-Package"), lcu, scratch} << true;
    QTest::newRow("clean up with ResetBase")
        << QStringList{image,
                       QStringLiteral("/Cleanup-Image"),
                       QStringLiteral("/StartComponentCleanup"),
                       QStringLiteral("/ResetBase"),
                       scratch}
        << true;
    QTest::newRow("export") << QStringList{QStringLiteral("/Export-Image"),
                                           QStringLiteral("/SourceImageFile:") + wim,
                                           QStringLiteral("/SourceIndex:2"),
                                           QStringLiteral("/DestinationImageFile:") + wim +
                                               QStringLiteral(".export"),
                                           QStringLiteral("/Compress:max")}
                            << true;
    QTest::newRow("unmount and commit")
        << QStringList{QStringLiteral("/Unmount-Image"), mount, QStringLiteral("/Commit")} << true;
    QTest::newRow("read a WIM") << QStringList{QStringLiteral("/Get-WimInfo"),
                                               QStringLiteral("/WimFile:") + wim}
                                << true;
}

void addRefusedDismCommandRows() {
    const DismRowPaths paths;
    const QString& scratch = paths.scratch;
    const QString& wim = paths.wim;
    QTest::newRow("the running Windows") << QStringList{QStringLiteral("/Online"),
                                                        QStringLiteral("/Cleanup-Image"),
                                                        QStringLiteral("/StartComponentCleanup"),
                                                        scratch}
                                         << false;
    QTest::newRow("applying an image to a disk") << QStringList{QStringLiteral("/Apply-Image"),
                                                                QStringLiteral("/ImageFile:") + wim,
                                                                QStringLiteral("/Index:1"),
                                                                QStringLiteral("/ApplyDir:D:\\")}
                                                 << false;
    QTest::newRow("a command servicing does not use")
        << QStringList{QStringLiteral("/Cleanup-Mountpoints")} << false;
    QTest::newRow("deleting an image") << QStringList{QStringLiteral("/Delete-Image"),
                                                      QStringLiteral("/ImageFile:") + wim,
                                                      QStringLiteral("/Index:2")}
                                       << false;
    QTest::newRow("two commands") << QStringList{QStringLiteral("/Get-WimInfo"),
                                                 QStringLiteral("/Export-Image"),
                                                 QStringLiteral("/WimFile:") + wim}
                                  << false;
    QTest::newRow("no command") << QStringList{QStringLiteral("/WimFile:") + wim} << false;
}

void addRefusedDismPathRows() {
    const DismRowPaths paths;
    const QString& mount = paths.mount;
    const QString& image = paths.image;
    const QString& scratch = paths.scratch;
    const QString& wim = paths.wim;
    const QString& lcu = paths.lcu;
    QTest::newRow("a package without scratch")
        << QStringList{image, QStringLiteral("/Add-Package"), lcu} << false;
    QTest::newRow("scratch outside the work folder")
        << QStringList{image,
                       QStringLiteral("/Add-Package"),
                       lcu,
                       QStringLiteral("/ScratchDir:C:\\Windows\\Temp")}
        << false;
    QTest::newRow("a mount in the set, not the work folder")
        << QStringList{QStringLiteral("/Unmount-Image"),
                       QStringLiteral("/MountDir:") + kSet + QStringLiteral("\\mount"),
                       QStringLiteral("/Discard")}
        << false;
    QTest::newRow("the system drive as the image")
        << QStringList{QStringLiteral("/Image:C:\\"), QStringLiteral("/Add-Package"), lcu, scratch}
        << false;
    QTest::newRow("a physical drive")
        << QStringList{QStringLiteral("/Get-WimInfo"),
                       QStringLiteral("/WimFile:\\\\.\\PhysicalDrive1")}
        << false;
    QTest::newRow("a volume")
        << QStringList{QStringLiteral("/Get-WimInfo"),
                       QStringLiteral("/WimFile:\\\\?\\Volume{00000000-0000-0000-0000-000000000000}"
                                      "\\sources\\install.wim")}
        << false;
    QTest::newRow("climbing out with ..")
        << QStringList{QStringLiteral("/Get-WimInfo"),
                       QStringLiteral("/WimFile:") + inWork(QStringLiteral("..\\..\\x.wim"))}
        << false;
    QTest::newRow("a folder that only starts with the work folder's name")
        << QStringList{QStringLiteral("/Get-WimInfo"),
                       QStringLiteral("/WimFile:") + kWork + QStringLiteral("-other\\x.wim")}
        << false;
    QTest::newRow("DISM's log outside the servicing folder")
        << QStringList{QStringLiteral("/Get-WimInfo"),
                       QStringLiteral("/WimFile:") + wim,
                       QStringLiteral("/LogPath:C:\\Windows\\Logs\\DISM\\dism.log")}
        << false;
    QTest::newRow("another run's mount folder")
        << QStringList{QStringLiteral("/Unmount-Image"),
                       QStringLiteral("/MountDir:W:\\l11\\data\\temp\\m9999"),
                       QStringLiteral("/Discard")}
        << false;
    QTest::newRow("a folder inside this run's mount folder")
        << QStringList{QStringLiteral("/Unmount-Image"),
                       QStringLiteral("/MountDir:") + kMount + QStringLiteral("\\x"),
                       QStringLiteral("/Discard")}
        << false;
    QTest::newRow("a relative path")
        << QStringList{QStringLiteral("/Get-WimInfo"), QStringLiteral("/WimFile:install.wim")}
        << false;
    QTest::newRow("a value on a flag")
        << QStringList{QStringLiteral("/Unmount-Image"), mount, QStringLiteral("/Commit:yes")}
        << false;
    QTest::newRow("an image number that is not one")
        << QStringList{QStringLiteral("/Get-WimInfo"),
                       QStringLiteral("/WimFile:") + wim,
                       QStringLiteral("/Index:1;2")}
        << false;
    QTest::newRow("not an option") << QStringList{QStringLiteral("/Get-WimInfo"), wim} << false;
}
}  // namespace

void TestWindowsImageServicer::servicingRunsDismOnImageFilesOnly_data() {
    QTest::addColumn<QStringList>("args");
    QTest::addColumn<bool>("allowed");
    addAllowedDismRows();
    addRefusedDismCommandRows();
    addRefusedDismPathRows();
}

void TestWindowsImageServicer::servicingRunsDismOnImageFilesOnly() {
    QFETCH(QStringList, args);
    QFETCH(bool, allowed);
    const auto line = sak::windows_image::dismArguments(args, kWork, kSet, kMount);
    QVERIFY2(line.has_value() == allowed, qPrintable(line ? line->join(' ') : line.error()));
    if (allowed) {
        QCOMPARE(*line,
                 QStringList{QStringLiteral("/English")} + args +
                     QStringList{QStringLiteral("/LogPath:") +
                                 inWork(QStringLiteral("servicing.log"))});
    } else {
        QVERIFY2(line.error().startsWith(QStringLiteral("Refused DISM")), qPrintable(line.error()));
    }
}

// testpc2's live 26300 run: DISM finished the mount and its helpers ran on after it. A tool's
// helpers may run on for helper_wait_ms; the step waits for them and goes on.
void TestWindowsImageServicer::aToolsHelperThatFinishesInTimeIsWaitedFor() {
    constexpr int kLingerMs = 1500;
    constexpr int kWaitMs = 30'000;
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(run,
                   {QStringLiteral("linger_ms=%1").arg(kLingerMs),
                    QStringLiteral("version=10.0.26300"),
                    QStringLiteral("sp=10066")},
                   false,
                   26'300);
    wi::ServicingCallbacks callbacks;
    callbacks.helper_wait_ms = kWaitMs;
    QElapsedTimer clock;
    clock.start();
    const auto report = wi::serviceIso(run.job, callbacks);
    QVERIFY2(report, qPrintable(report ? QString() : report.error()));
    QVERIFY2(clock.elapsed() >= kLingerMs, "the step must wait for the helper");
    QCOMPARE(report->images.size(), 1);
}

// A helper still running when the wait ends is stopped, and the step fails naming the tool.
void TestWindowsImageServicer::aToolsHelperThatOutlivesTheWaitFailsTheStep() {
    constexpr int kLingerMs = 60'000;
    constexpr int kWaitMs = 1000;
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(run,
                   {QStringLiteral("linger_ms=%1").arg(kLingerMs),
                    QStringLiteral("version=10.0.26300"),
                    QStringLiteral("sp=10066")},
                   false,
                   26'300);
    wi::ServicingCallbacks callbacks;
    callbacks.helper_wait_ms = kWaitMs;
    QElapsedTimer clock;
    clock.start();
    const auto refused = wi::serviceIso(run.job, callbacks);
    QVERIFY(!refused);
    const QString tool = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
    QVERIFY2(refused.error().contains(tool) &&
                 refused.error().contains(QStringLiteral("left processes running 1 s")),
             qPrintable(refused.error()));
    QVERIFY2(clock.elapsed() < kLingerMs, "the helper must be stopped, not waited out");
}

// The same run left WinRE mounted: the mount was failed after DISM had mounted it, and the
// discard ran only after a mount that succeeded. Every mount attempt is now discarded before
// serviceIso returns, while the mount folder is still there; the caller removes the work folder
// only after that.
void TestWindowsImageServicer::aMountThatReportedAFailureIsStillDiscarded_data() {
    QTest::addColumn<int>("dism_build");
    QTest::addColumn<QString>("mount_folder");
    QTest::newRow("WinRE, with this PC's DISM") << 26'100 << QString();  // the run's mount folder
    QTest::newRow("Windows Setup's image, to borrow its DISM") << 19'045 << QStringLiteral("pe");
}

void TestWindowsImageServicer::aMountThatReportedAFailureIsStillDiscarded() {
    QFETCH(int, dism_build);
    QFETCH(QString, mount_folder);
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(run,
                   {QStringLiteral("mount=fail"),
                    QStringLiteral("version=10.0.26100"),
                    QStringLiteral("sp=1")},
                   true,
                   dism_build);
    const auto failed = wi::serviceIso(run.job, {});
    QVERIFY(!failed);
    const QStringList log = run.log();
    const QString mount = QDir::toNativeSeparators(
        mount_folder.isEmpty() ? run.job.mount_folder
                               : QDir(run.job.work_folder).filePath(mount_folder));
    qsizetype mounted = -1;
    qsizetype discarded = -1;
    // The mount folder exactly ("...\m" is also the start of "...\media").
    const QString mount_dir = QStringLiteral("/MountDir:") + mount;
    for (qsizetype i = 0; i < log.size(); ++i) {
        const QStringList args = log.at(i).split(QLatin1Char(' '));
        if (args.contains(QStringLiteral("/Mount-Image")) && args.contains(mount_dir)) {
            mounted = i;
        }
        if (args.contains(QStringLiteral("/Unmount-Image")) && args.contains(mount_dir) &&
            args.contains(QStringLiteral("/Discard"))) {
            discarded = i;
        }
    }
    QVERIFY2(mounted >= 0, qPrintable(log.join(QLatin1Char('\n'))));
    QVERIFY2(discarded > mounted, qPrintable(log.join(QLatin1Char('\n'))));
    QCOMPARE(log.value(discarded + 1), QStringLiteral("mount folder there: 1"));
    QVERIFY(QDir(run.job.work_folder).exists());
}

// DISM /Mount-Image's wimserv.exe serves the image until the unmount, so a mount run lets
// dism.exe's children leave its Job: a mount server that outlives the 1 s wait does not fail the
// mount (the run goes on to the cumulative update, which this fake refuses), while any other tool's
// helper that outlives it still fails its step (aToolsHelperThatOutlivesTheWaitFailsTheStep).
void TestWindowsImageServicer::theMountServerMayOutliveDismButNothingElseMay() {
    constexpr int kServerMs = 6000;
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(run,
                   {QStringLiteral("mount_server_ms=%1").arg(kServerMs),
                    QStringLiteral("add=fail"),
                    QStringLiteral("version=10.0.26100"),
                    QStringLiteral("sp=1")},
                   true,
                   26'100);
    wi::ServicingCallbacks callbacks;
    callbacks.helper_wait_ms = 1000;
    const auto failed = wi::serviceIso(run.job, callbacks);
    QVERIFY(!failed);
    QVERIFY2(!failed.error().contains(QStringLiteral("left processes running")),
             qPrintable(failed.error()));
    QVERIFY2(failed.error().contains(QStringLiteral("0x800f081e")), qPrintable(failed.error()));
    const QStringList log = run.log();
    QVERIFY2(!log.filter(QStringLiteral("/Add-Package")).isEmpty(),
             qPrintable(log.join(QLatin1Char('\n'))));
}

// testpc2's live run: the target update with its checkpoint beside it failed in the checkpoint's
// driver staging. Into install.wim, the checkpoint goes in first and alone, from a folder of its
// own in the work folder, then the target alone; the enablement package follows (the fake refuses
// it here, which ends the run).
void TestWindowsImageServicer::eachCumulativeUpdateGoesInAloneCheckpointFirst() {
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(run,
                   {QStringLiteral("fail_kb=KB5121794"),
                    QStringLiteral("version=10.0.26100"),
                    QStringLiteral("sp=1")},
                   true,
                   26'100);
    const auto failed = wi::serviceIso(run.job, {});
    QVERIFY(!failed);
    QVERIFY2(failed.error().contains(QStringLiteral("0x800f0922")), qPrintable(failed.error()));
    const QStringList adds = run.log().filter(QStringLiteral("/Add-Package"));
    const QString work = QDir::toNativeSeparators(run.job.work_folder);
    // The last three adds are install.wim's: checkpoint, target, enablement (WinRE's come first).
    QVERIFY2(adds.size() >= 3, qPrintable(adds.join(QLatin1Char('\n'))));
    const QStringList install = adds.mid(adds.size() - 3);
    QVERIFY2(install.at(0).contains(work +
                                    QStringLiteral("\\lcu-KB5043080\\Windows11.0-KB5043080")),
             qPrintable(install.join(QLatin1Char('\n'))));
    QVERIFY2(install.at(1).contains(work +
                                    QStringLiteral("\\lcu-KB5132057\\Windows11.0-KB5132057")),
             qPrintable(install.join(QLatin1Char('\n'))));
    QVERIFY2(install.at(2).contains(QStringLiteral("KB5121794")),
             qPrintable(install.join(QLatin1Char('\n'))));
    for (const QString& folder :
         {QStringLiteral("lcu-KB5043080"), QStringLiteral("lcu-KB5132057")}) {
        QCOMPARE(QDir(QDir(run.job.work_folder).filePath(folder)).entryList(QDir::Files).size(), 1);
    }
}

// DISM's own log stays in the program's folder: every DISM call servicing makes (mounts, packages,
// cleanup, reads, unmounts, the discard of a failed mount) names /LogPath in the servicing folder,
// never C:\Windows\Logs\DISM.
void TestWindowsImageServicer::everyDismCallLogsInsideTheServicingFolder() {
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(run,
                   {QStringLiteral("fail_kb=KB5121794"),
                    QStringLiteral("version=10.0.26100"),
                    QStringLiteral("sp=1")},
                   true,
                   26'100);
    QVERIFY(!wi::serviceIso(run.job, {}));
    const QString log_path = QStringLiteral("/LogPath:") + wi::dismLogFile(run.job.work_folder);
    QVERIFY(wi::dismLogFile(run.job.work_folder)
                .startsWith(QDir::toNativeSeparators(run.job.work_folder) + QLatin1Char('\\')));
    int calls = 0;
    for (const QString& line : run.log()) {
        const QStringList args = line.split(QLatin1Char(' '));
        if (args.value(0) != QStringLiteral("/English")) {
            continue;  // 7-Zip, expand, and the fake's own notes
        }
        ++calls;
        QVERIFY2(args.contains(log_path), qPrintable(line));
    }
    // Mount-list, reads, mounts, packages, cleanup, unmounts and the final discard.
    QVERIFY2(calls >= 10, qPrintable(run.log().join(QLatin1Char('\n'))));
}

// A mounted image's update writes paths up to kLongestPathInUpdatedImage characters below the
// mount folder, so every folder servicing makes on the way is short: s<4 hex>, then m.
void TestWindowsImageServicer::servicingFoldersHaveShortNames() {
    QTemporaryDir run;
    QVERIFY(run.isValid());
    const QString folder = wi::newServicingFolder(run.path());
    QVERIFY2(QRegularExpression(QStringLiteral("^s[0-9a-f]{4}$"))
                 .match(QFileInfo(folder).fileName())
                 .hasMatch(),
             qPrintable(folder));
    QCOMPARE(QDir::cleanPath(QFileInfo(folder).absolutePath()), QDir::cleanPath(run.path()));
    QCOMPARE(wi::longestMountFolder(QStringLiteral("W:\\r")), QStringLiteral("W:\\r\\mffff"));
}

// Refused before anything is downloaded when the mount folder would be too long; the message says
// the length, the limit and the fix. The limit itself holds, one character either side.
void TestWindowsImageServicer::aTooDeepProgramFolderIsRefused() {
    constexpr int kServicingAndMountChars = 6;  // "\mffff", directly in data\temp
    const QString drive = QStringLiteral("C:\\");
    const QString fits =
        drive + QString(wi::kMaxMountPathChars - kServicingAndMountChars - drive.size(), u'a');
    QCOMPARE(wi::longestMountFolder(fits).size(), wi::kMaxMountPathChars);
    QVERIFY(wi::mountPathRefusal(fits).isEmpty());
    const QString refusal = wi::mountPathRefusal(fits + QLatin1Char('a'));
    QVERIFY2(refusal.contains(QString::number(wi::kMaxMountPathChars + 1)) &&
                 refusal.contains(QStringLiteral("%1 at most").arg(wi::kMaxMountPathChars)) &&
                 refusal.contains(QStringLiteral("D:\\SAK")),
             qPrintable(refusal));
    QVERIFY(wi::kMaxMountPathChars > 0);
}

void TestWindowsImageServicer::dismsListOfMountedImagesIsRead() {
    const QString listing = QStringLiteral(
        "Deployment Image Servicing and Management tool\r\nVersion: 10.0.26100.5074\r\n\r\n"
        "Mounted images:\r\n\r\n"
        "Mount Dir : W:\\l11\\data\\temp\\run-1\\uup-service-1\\mount\r\n"
        "Image File : W:\\l11\\data\\temp\\run-1\\uup-service-1\\winre.wim\r\nImage Index : 1\r\n"
        "Mounted Read/Write : Yes\r\nStatus : Invalid\r\n\r\n"
        "Mount Dir : C:\\Other Program\\mount\r\nImage File : C:\\x.wim\r\nImage Index : 2\r\n"
        "Mounted Read/Write : No\r\nStatus : Ok\r\n\r\nThe operation completed successfully.\r\n");
    QCOMPARE(wi::parseMountedImageFolders(listing),
             QStringList({QStringLiteral("W:\\l11\\data\\temp\\run-1\\uup-service-1\\mount"),
                          QStringLiteral("C:\\Other Program\\mount")}));
    QVERIFY(wi::parseMountedImageFolders(QStringLiteral("No mounted images found.\r\n")).isEmpty());
}

void TestWindowsImageServicer::onlySaksOwnStaleMountsAreDiscarded() {
    const QString temp = QStringLiteral("W:\\l11\\data\\temp");
    const QString work = QStringLiteral("W:\\l11\\data\\temp\\run-2\\s1234");
    const auto ours = wi::staleMountDiscardArguments(
        QStringLiteral("W:\\l11\\data\\temp\\run-1\\x\\mount"), temp, work);
    QVERIFY2(ours, qPrintable(ours ? QString() : ours.error()));
    QCOMPARE(*ours,
             QStringList(
                 {QStringLiteral("/English"),
                  QStringLiteral("/Unmount-Image"),
                  QStringLiteral("/MountDir:W:\\l11\\data\\temp\\run-1\\x\\mount"),
                  QStringLiteral("/Discard"),
                  QStringLiteral("/LogPath:W:\\l11\\data\\temp\\run-2\\s1234\\servicing.log")}));
    for (const QString& theirs : {QStringLiteral("C:\\Other Program\\mount"),
                                  QStringLiteral("W:\\l11\\data\\temp-other\\mount"),
                                  QStringLiteral("W:\\l11\\data\\temp\\..\\mount"),
                                  QStringLiteral("W:\\l11\\data\\temp")}) {
        QVERIFY2(!wi::staleMountDiscardArguments(theirs, temp, work), qPrintable(theirs));
    }
    QVERIFY(
        !wi::staleMountDiscardArguments(QStringLiteral("W:\\l11\\data\\temp\\run-1\\m"), {}, work));
}

// A crash or a power cut can leave a mount registered. Before servicing mounts anything it
// discards the mounts below the program's own data\temp, says so, and leaves other programs'
// mounts alone; /Cleanup-Mountpoints, which reaches every mount on the PC, is never run.
void TestWindowsImageServicer::aStaleSakMountIsDiscardedBeforeServicingAndReported() {
    FakeRun run;
    QVERIFY(run.root.isValid());
    const QString temp = QDir(run.root.path()).filePath(QStringLiteral("temp"));
    const QString ours =
        QDir::toNativeSeparators(temp + QStringLiteral("/run-9/uup-service-9/mount"));
    const QString theirs = QStringLiteral("C:\\Other Program\\mount");
    prepareFakeRun(run,
                   {QStringLiteral("mounted=%1|%2").arg(ours, theirs),
                    QStringLiteral("version=10.0.26300"),
                    QStringLiteral("sp=10066")},
                   false,
                   26'300);
    run.job.temp_root = temp;
    QStringList said;
    wi::ServicingCallbacks callbacks;
    callbacks.progress = [&said](const QString& status, int) {
        said.append(status);
    };
    const auto report = wi::serviceIso(run.job, callbacks);
    QVERIFY2(report, qPrintable(report ? QString() : report.error()));
    QCOMPARE(report->recovered_mounts, QStringList({ours}));
    const QStringList log = run.log();
    QVERIFY2(log.contains(
                 QStringLiteral("/English /Unmount-Image /MountDir:%1 /Discard /LogPath:%2")
                     .arg(ours, wi::dismLogFile(run.job.work_folder))),
             qPrintable(log.join(QLatin1Char('\n'))));
    QVERIFY2(log.filter(QStringLiteral("Other Program")).isEmpty(),
             qPrintable(log.join(QLatin1Char('\n'))));
    QVERIFY(log.filter(QStringLiteral("Cleanup-Mountpoints")).isEmpty());
    QVERIFY2(!said.filter(QStringLiteral("Discarded a mount an earlier S.A.K. run left behind"))
                  .isEmpty(),
             qPrintable(said.join(QLatin1Char('\n'))));
}

// The run's mount folder (app_paths::createRunMountFolder) is held while it is empty; DISM cannot
// unmount from a folder S.A.K. holds open, and its unmount of a real image leaves a new folder
// under the name (testpc2, 2026-11-17; this fake DISM does both). So the hold goes right before
// each mount, and after each unmount the folder is replaced by a new one: a whole run with updates
// mounts at a different folder every time, every DISM call names only the folder of the moment, the
// folders used are gone, and the last one is held.
void TestWindowsImageServicer::everyMountGetsAFreshFolder() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(
        run, {QStringLiteral("version=10.0.26300"), QStringLiteral("sp=10066")}, true, 26'300);
    const auto first = sak::app_paths::createRunMountFolder();
    QVERIFY2(first, qPrintable(first ? QString() : first.error()));
    QStringList folders{*first};
    const auto tidy = qScopeGuard([&] { sak::app_paths::removeRunMountFolder(folders.last()); });
    run.job.mount_folder = *first;
    run.job.temp_root = sak::app_paths::tempDirectory();
    wi::ServicingCallbacks callbacks;
    callbacks.before_mount = [](const QString& folder) {
        return sak::app_paths::releaseRunMountFolder(folder);
    };
    callbacks.after_mount = [](const QString& folder) {
        return sak::app_paths::checkRunMountFolder(folder);
    };
    callbacks.next_mount_folder = [&folders](const QString& folder) {
        auto next = sak::app_paths::replaceRunMountFolder(folder);
        if (next) {
            folders.append(*next);
        }
        return next;
    };
    const auto report = wi::serviceIso(run.job, callbacks);
    QVERIFY2(report, qPrintable(report ? QString() : report.error()));
    QStringList mounted;
    for (const QString& line : run.log().filter(QStringLiteral("/Mount-Image"))) {
        mounted.append(
            line.section(QStringLiteral("/MountDir:"), 1).section(QLatin1Char(' '), 0, 0));
    }
    QVERIFY2(mounted.size() >= 2, qPrintable(run.log().join(QLatin1Char('\n'))));
    QCOMPARE(mounted.size(), folders.size() - 1);
    for (qsizetype i = 0; i < mounted.size(); ++i) {
        QCOMPARE(mounted.at(i), QDir::toNativeSeparators(folders.at(i)));
        QVERIFY2(!QFileInfo::exists(folders.at(i)), qPrintable(folders.at(i)));
    }
    QVERIFY(mountFolderIsHeld(folders.last()));
}

// The folder is not held while DISM mounts an image there, so right after the mount it is checked
// again; a folder that changed meanwhile has its image discarded at once and the run stops.
void TestWindowsImageServicer::aMountFolderChangedDuringTheMountIsDiscardedAndRefused() {
    FakeRun run;
    QVERIFY(run.root.isValid());
    prepareFakeRun(
        run, {QStringLiteral("version=10.0.26300"), QStringLiteral("sp=10066")}, true, 26'300);
    wi::ServicingCallbacks callbacks;
    callbacks.after_mount = [](const QString& /*folder*/) -> std::expected<void, QString> {
        return std::unexpected(QStringLiteral("the mount folder changed"));
    };
    const auto report = wi::serviceIso(run.job, callbacks);
    QVERIFY(!report);
    QCOMPARE(report.error(), QStringLiteral("the mount folder changed"));
    const QStringList log = run.log();
    const QString mount_dir = QStringLiteral("/MountDir:") +
                              QDir::toNativeSeparators(run.job.mount_folder);
    qsizetype mounted = -1;
    for (qsizetype i = 0; i < log.size(); ++i) {
        if (log.at(i).contains(QStringLiteral("/Mount-Image")) && log.at(i).contains(mount_dir)) {
            mounted = i;
            break;
        }
    }
    QVERIFY2(mounted >= 0, qPrintable(log.join(QLatin1Char('\n'))));
    const QString next = log.value(mounted + 1);
    QVERIFY2(next.contains(QStringLiteral("/Unmount-Image")) && next.contains(mount_dir) &&
                 next.contains(QStringLiteral("/Discard")),
             qPrintable(log.join(QLatin1Char('\n'))));
    QCOMPARE(log.filter(QStringLiteral("/Mount-Image")).size(), 1);
}

// The converter's virtual disk and a mounted image need NTFS: a flash drive formatted FAT32 or
// exFAT (and ReFS, and a file system that cannot be read) is refused with what to do.
void TestWindowsImageServicer::onlyAnNtfsDriveCanBuild() {
    QVERIFY(wi::fileSystemRefusal(QStringLiteral("NTFS")).isEmpty());
    QVERIFY(wi::fileSystemRefusal(QStringLiteral("ntfs")).isEmpty());
    for (const QString& other : {QStringLiteral("exFAT"),
                                 QStringLiteral("FAT32"),
                                 QStringLiteral("FAT"),
                                 QStringLiteral("ReFS"),
                                 QString()}) {
        const QString refusal = wi::fileSystemRefusal(other);
        QVERIFY2(refusal.contains(QStringLiteral("needs S.A.K. on an NTFS drive")) &&
                     refusal.contains(QStringLiteral("Nothing was downloaded")),
                 qPrintable(other + QStringLiteral(": ") + refusal));
    }
}

// The limit on one DISM call guards only against a DISM that hangs. The longest call measured,
// install.wim's /Unmount-Image /Commit, took up to 85 minutes in a 4 GB VM under load, near half of
// the 3 hours the limit was; it is 6 hours, so a PC with a slow hard disk has room (2026-11-18).
void TestWindowsImageServicer::aDismCallMayTakeSixHours() {
    constexpr qint64 kMsPerMinute = 60 * 1000;
    constexpr qint64 kSixHoursMs = 6 * 60 * kMsPerMinute;
    constexpr qint64 kLongestMeasuredCallMs = 85 * kMsPerMinute;
    constexpr qint64 kRoomOverTheLongestCall = 4;
    QCOMPARE(qint64{wi::kDismCallTimeoutMs}, kSixHoursMs);
    QVERIFY(qint64{wi::kDismCallTimeoutMs} >= kRoomOverTheLongestCall * kLongestMeasuredCallMs);
}

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    if (const auto fake = runAsFakeTool(application.arguments())) {
        return *fake;
    }
    TestWindowsImageServicer tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_windows_image_servicer.moc"
