// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/uup_iso_builder.h"
#include "sak/windows_image_servicer.h"

#include "../support/bundled_aria2c.h"
#include "../support/junction_fixture.h"
#include "../support/loopback_http_server.h"
#include "../support/temp_dir_check.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTest>

#include <limits>
#include <optional>

/**
 * @brief Unit tests for UupIsoBuilder.
 *
 * Covers construction defaults, phase queries, and
 * running state. Actual ISO building requires network
 * access and external tools; not tested here.
 */
class TestUupIsoBuilder : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();

    // -- The workspace (security brief 4a) --------------------
    void workspaceThatIsAJunctionIsRemovedNotFollowed();
    void foreignWorkspaceIsNotReused();
    // -- Construction defaults -------------------------------
    void testInitialPhase();
    void testNotRunningInitially();

    // -- Cancel when idle ------------------------------------
    void testCancelWhenIdle();

    // -- Download-set completeness (B10-21) ------------------
    void missingFiles_allPresentComplete_returnsEmpty();
    void missingFiles_absentOrTruncated_reported();

    // -- The download list ------------------------------------
    void downloadList_namesTheSha256OfEveryFile();
    void downloadList_withoutASha256IsNotWritten();

    // -- Convert-then-replace (B10-21) -----------------------
    void replaceFinalIso_movesOverExisting();
    void replaceFinalIso_leavesNoBackupArtifact();
    void replaceFinalIso_refusesNonRegularPathsAndLeavesPriorImage();
    void conversionWorkPath_isInTheRunFolderNotBesideTheOutput();
    void startBuild_withoutTheChosenBuildDownloadsNothing();
    void roomForABuild_isCheckedBeforeAnythingIsDownloaded();
    void aTooDeepProgramFolderIsRefusedBeforeAnythingIsDownloaded();
    void aRunFolderNotOnNtfsIsRefusedBeforeAnythingIsDownloaded();

    // -- Metadata size accumulation (R3-14) ------------------
    void computeTotalDownloadBytes_sumsValidSizes();
    void computeTotalDownloadBytes_rejectsNegativeSize();
    void computeTotalDownloadBytes_rejectsOverflow();

    // -- ISO 9660 structural signature (R3-05) ---------------
    void hasIso9660Signature_acceptsValidPvd();
    void hasIso9660Signature_rejectsNonIso();

    // -- What aria2c and the converter say (SAK_CORE_TEST_HOOKS) ---
    void aria2sSpeedIsReadInBytesOrInHumanUnits();
    void theConvertersStagesMapOntoTheBuildsProgress();
    void aConverterFailureIsExplainedByWhatItSaid_data();
    void aConverterFailureIsExplainedByWhatItSaid();
    void aConverterThatCrashedOrFailedEndsTheBuildOnce();
    void aria2cThatCrashedOrFailedEndsTheBuild();
    void aZeroExitIsNotTakenOnTrust();

    // -- The aria2c that ships, from a loopback server -------
    void theBundledAria2cDownloadsTheListWhateverTheUsersConfigSays();
    void theBundledAria2cRefusesAFileWithAnotherChecksum();

private:
    /// The workspace tests' folders: removed as a standard user after each test.
    sak::test::TempDirCheck m_temp_dirs;
};

// Each workspace test's folders are removed as a standard user would remove them: openUupWorkspace
// makes a folder for SYSTEM and Administrators only, which an unelevated run cannot remove until
// the test gives it back. Before that, every unelevated run left two folders in %TEMP%.
void TestUupIsoBuilder::cleanup() {
    const QStringList left = m_temp_dirs.check();
    QVERIFY2(left.isEmpty(), qPrintable(left.join(QStringLiteral("; "))));
}

// ============================================================================
// Construction
// ============================================================================

void TestUupIsoBuilder::testInitialPhase() {
    UupIsoBuilder builder;
    QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Idle);
}

void TestUupIsoBuilder::testNotRunningInitially() {
    UupIsoBuilder builder;
    QVERIFY(!builder.isRunning());
}

// ============================================================================
// Cancel
// ============================================================================

void TestUupIsoBuilder::testCancelWhenIdle() {
    UupIsoBuilder builder;
    QSignalSpy phaseSpy(&builder, &UupIsoBuilder::phaseChanged);
    QVERIFY(phaseSpy.isValid());

    builder.cancel();

    // cancel() on a never-started builder must stay SILENT. The Failed transition and
    // its "Build cancelled by user" announcement live inside the phase fence at
    // src/core/uup_iso_builder.cpp:284-287; phaseChanged is the only way the panel
    // learns of a cancellation, and ~UupIsoBuilder() calls cancel() unconditionally
    // (:180-182), so hoisting that emission out of the fence would make every
    // destroyed-but-never-started builder announce a bogus cancellation.
    QCOMPARE(phaseSpy.count(), 0);
    QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Idle);
}

// ============================================================================
// Download-set completeness (B10-21)
// ============================================================================

static void writeFile(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(bytes);
    f.close();
}

void TestUupIsoBuilder::missingFiles_allPresentComplete_returnsEmpty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    UupDumpApi::FileInfo a;
    a.fileName = "core.esd";
    a.size = 5;
    UupDumpApi::FileInfo b;
    b.fileName = "boot.wim";
    b.size = 3;
    writeFile(QDir(dir.path()).filePath(a.fileName), QByteArrayLiteral("hello"));  // 5 bytes
    writeFile(QDir(dir.path()).filePath(b.fileName), QByteArrayLiteral("abc"));    // 3 bytes

    QVERIFY(UupIsoBuilder::missingFiles({a, b}, dir.path()).isEmpty());
}

void TestUupIsoBuilder::missingFiles_absentOrTruncated_reported() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    UupDumpApi::FileInfo present;
    present.fileName = "ok.esd";
    present.size = 4;
    writeFile(QDir(dir.path()).filePath(present.fileName), QByteArrayLiteral("data"));  // 4 bytes

    UupDumpApi::FileInfo truncated;
    truncated.fileName = "short.wim";
    truncated.size = 100;                  // declared 100 ...
    writeFile(QDir(dir.path()).filePath(truncated.fileName),
              QByteArrayLiteral("tiny"));  // ...only 4

    UupDumpApi::FileInfo absent;
    absent.fileName = "gone.esd";
    absent.size = 10;

    // A DIRECTORY named like an expected file is not the payload. Declared size stays 0 so
    // the `file.size > 0` size compare cannot mask the isFile() arm -- only isFile() can
    // report this entry.
    UupDumpApi::FileInfo folder;
    folder.fileName = "folder.esd";
    folder.size = 0;
    QVERIFY(QDir(dir.path()).mkdir(folder.fileName));

    // An OVER-LONG file is not the artifact aria2 was told to fetch: the size compare is
    // EXACT, not a >= floor.
    UupDumpApi::FileInfo overlong;
    overlong.fileName = "long.wim";
    overlong.size = 2;                        // declared 2 ...
    writeFile(QDir(dir.path()).filePath(overlong.fileName),
              QByteArrayLiteral("toolong"));  // ...actually 7

    // A REAL, COMPLETE file whose API metadata omitted a size (FileInfo::size defaults to 0,
    // uup_dump_api.h:61) is NOT missing: the `file.size > 0` guard at uup_iso_builder.cpp:1282
    // stops an UNDECLARED size being read as "expected exactly 0 bytes". Drop that guard and
    // every size-less entry is reported, so onAria2Finished (:874-882) aborts a set that
    // downloaded perfectly. Unlike folder.esd above, this one IS a regular file, so it reaches
    // the size compare instead of short-circuiting at isFile().
    UupDumpApi::FileInfo undeclaredSize;
    undeclaredSize.fileName = "nosize.esd";      // size deliberately left at its 0 default
    writeFile(QDir(dir.path()).filePath(undeclaredSize.fileName),
              QByteArrayLiteral("real bytes"));  // 10 bytes on disk vs 0 declared

    // An unnamed API entry cannot be checked at all, so it is reported, never skipped.
    UupDumpApi::FileInfo unnamed;  // fileName deliberately left empty
    unnamed.size = 7;

    const QStringList missing = UupIsoBuilder::missingFiles(
        {present, truncated, absent, folder, overlong, undeclaredSize, unnamed}, dir.path());
    // missingFiles preserves input order and appends one entry per refusal arm it reaches:
    // truncated (short), absent, non-regular-file, over-long (exact compare), unnamed.
    // ok.esd (present, exact size) and nosize.esd (no size declared) are the entries excluded.
    QCOMPARE(missing,
             QStringList(
                 {"short.wim", "gone.esd", "folder.esd", "long.wim", "<unnamed UUP file entry>"}));
}

// ============================================================================
// Convert-then-replace (B10-21); the work file in the run folder (v0.9.4 L11)
// ============================================================================

/// The names in @p dir, sorted: what a user browsing the chosen folder would see.
static QStringList namesIn(const QString& dir) {
    QStringList names =
        QDir(dir).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    names.sort();
    return names;
}

static QByteArray contentsOf(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void TestUupIsoBuilder::replaceFinalIso_movesOverExisting() {
    // The converter's work file sits in its own folder (production: the run folder); the user's
    // folder holds only the ISO, before and after.
    QTemporaryDir work;
    QTemporaryDir chosen;
    QVERIFY(work.isValid() && chosen.isValid());

    const QString finalPath = QDir(chosen.path()).filePath("win.iso");
    const QString tempPath = QDir(work.path()).filePath("win.iso");
    writeFile(finalPath, QByteArrayLiteral("OLD-ISO"));         // a prior good ISO
    writeFile(tempPath, QByteArrayLiteral("FRESH-ISO-BYTES"));  // freshly converted

    const auto replaced = UupIsoBuilder::replaceFinalIso(tempPath, finalPath);
    QVERIFY2(replaced, qPrintable(replaced ? QString() : replaced.error()));
    QVERIFY(!QFile::exists(tempPath));  // the work file was consumed by the move
    QCOMPARE(contentsOf(finalPath), QByteArrayLiteral("FRESH-ISO-BYTES"));
    QCOMPARE(namesIn(chosen.path()), QStringList({"win.iso"}));

    // FIRST-EVER build: nothing at the chosen path yet, the common production case.
    const QString firstBuildPath = QDir(chosen.path()).filePath("first.iso");
    const QString firstTempPath = QDir(work.path()).filePath("first.iso");
    writeFile(firstTempPath, QByteArrayLiteral("FIRST-ISO-BYTES"));
    QVERIFY(UupIsoBuilder::replaceFinalIso(firstTempPath, firstBuildPath));
    QVERIFY(!QFile::exists(firstTempPath));
    QCOMPARE(contentsOf(firstBuildPath), QByteArrayLiteral("FIRST-ISO-BYTES"));
    QCOMPARE(namesIn(chosen.path()), QStringList({"first.iso", "win.iso"}));
}

void TestUupIsoBuilder::replaceFinalIso_leavesNoBackupArtifact() {
    // 0.9.3 moved the prior ISO aside to "<final>.prev" and wrote "<final>.partial" beside the
    // user's file. Neither name may appear in the chosen folder now, at any point a test can see.
    QTemporaryDir work;
    QTemporaryDir chosen;
    QVERIFY(work.isValid() && chosen.isValid());
    const QString finalPath = QDir(chosen.path()).filePath("win.iso");
    const QString tempPath = QDir(work.path()).filePath("win.iso");
    writeFile(finalPath, QByteArrayLiteral("OLD-ISO"));
    writeFile(tempPath, QByteArrayLiteral("FRESH-ISO-BYTES"));

    QVERIFY(UupIsoBuilder::replaceFinalIso(tempPath, finalPath));
    QCOMPARE(namesIn(chosen.path()), QStringList({"win.iso"}));
    QVERIFY(namesIn(work.path()).isEmpty());
}

void TestUupIsoBuilder::replaceFinalIso_refusesNonRegularPathsAndLeavesPriorImage() {
    // Only a real regular file may be promoted, and only a real regular file may be replaced. A
    // non-regular path at either end is refused BEFORE anything moves, so the prior good image
    // survives untouched and nothing is left beside it.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir root(dir.path());

    // -- Guard 1: the work file is a directory, not a regular file ---------------
    const QString finalPath = root.filePath("win.iso");
    QVERIFY(root.mkpath("work/win.iso"));
    const QString tempDirPath = root.filePath("work/win.iso");
    writeFile(finalPath, QByteArrayLiteral("OLD-ISO"));  // the prior good ISO

    const auto refused = UupIsoBuilder::replaceFinalIso(tempDirPath, finalPath);
    QVERIFY(!refused);
    QVERIFY(refused.error().contains("not a regular file"));
    QVERIFY(QDir(tempDirPath).exists());  // the directory was not consumed
    QCOMPARE(contentsOf(finalPath), QByteArrayLiteral("OLD-ISO"));
    QCOMPARE(namesIn(root.path()), QStringList({"win.iso", "work"}));

    // -- Guard 2: the chosen path exists but is a directory ----------------------
    const QString finalDirPath = root.filePath("out.iso");
    const QString tempPath = root.filePath("work/out.iso");
    QVERIFY(root.mkdir("out.iso"));
    writeFile(tempPath, QByteArrayLiteral("FRESH-ISO-BYTES"));

    QVERIFY(!UupIsoBuilder::replaceFinalIso(tempPath, finalDirPath));
    QVERIFY(QDir(finalDirPath).exists());  // still a directory, not overwritten
    QCOMPARE(contentsOf(tempPath), QByteArrayLiteral("FRESH-ISO-BYTES"));  // not consumed
    QCOMPARE(namesIn(root.path()), QStringList({"out.iso", "win.iso", "work"}));
}

void TestUupIsoBuilder::conversionWorkPath_isInTheRunFolderNotBesideTheOutput() {
    // The converter writes in a new folder of the run folder (QDir::tempPath(), which the app
    // points at data\temp\run-*), under the ISO's own name, and never beside the user's file.
    QTemporaryDir chosen;
    QVERIFY(chosen.isValid());
    const QString finalIso = QDir(chosen.path()).filePath("Win11_26300.iso");

    const QString first = UupIsoBuilder::conversionWorkPath(finalIso);
    const QString second = UupIsoBuilder::conversionWorkPath(finalIso);
    const QFileInfo work(first);
    QCOMPARE(work.fileName(), QStringLiteral("Win11_26300.iso"));
    QCOMPARE(QFileInfo(work.absolutePath()).absolutePath(),
             QFileInfo(QDir::tempPath()).absoluteFilePath());
    QVERIFY(work.absolutePath() != QFileInfo(finalIso).absolutePath());
    QVERIFY(QFileInfo(work.absolutePath()).fileName().startsWith("uup-iso-"));
    QVERIFY(QFileInfo(first).absolutePath() != QFileInfo(second).absolutePath());  // one per build
    QVERIFY(!first.endsWith(".partial"));
}


namespace {

const QByteArray kPayload = QByteArrayLiteral("what Microsoft published");

QString sha256Of(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

UupDumpApi::FileInfo listed(const QString& name) {
    UupDumpApi::FileInfo file;
    file.fileName = name;
    file.url = QStringLiteral("http://dl.delivery.mp.microsoft.com/") + name;
    file.sha256 = sha256Of(kPayload);
    file.size = kPayload.size();
    return file;
}

/// The list aria2c is given for @p files, or nothing when none is written.
std::optional<QString> downloadList(const QList<UupDumpApi::FileInfo>& files,
                                    const QString& work_dir) {
    const QString path = QDir(work_dir).filePath(QStringLiteral("list.txt"));
    UupIsoBuilder builder;
    if (!builder.writeDownloadListForTesting(files, work_dir, path)) {
        return std::nullopt;
    }
    QFile list(path);
    if (!list.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return std::nullopt;
    }
    return QString::fromUtf8(list.readAll());
}

}  // namespace

// Microsoft's CDN answers over plain HTTP: aria2c is told the SHA-256 of each file, and a file
// from an earlier run is kept only when it has it. A changed file of the right size is fetched
// again.
void TestUupIsoBuilder::downloadList_namesTheSha256OfEveryFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir uups(QDir(dir.path()).filePath(QStringLiteral("UUPs")));
    QVERIFY(QDir().mkpath(uups.path()));
    writeFile(uups.filePath(QStringLiteral("kept.esd")), kPayload);
    QByteArray changed = kPayload;
    changed[0] = 'W';
    writeFile(uups.filePath(QStringLiteral("changed.esd")), changed);

    const auto list = downloadList({listed(QStringLiteral("kept.esd")),
                                    listed(QStringLiteral("changed.esd")),
                                    listed(QStringLiteral("absent.esd"))},
                                   dir.path());
    QVERIFY(list.has_value());
    QVERIFY2(!list->contains(QStringLiteral("kept.esd")), qPrintable(*list));
    for (const QString& name : {QStringLiteral("changed.esd"), QStringLiteral("absent.esd")}) {
        const QString entry = QStringLiteral(
                                  "http://dl.delivery.mp.microsoft.com/%1\n  out=%1\n"
                                  "  checksum=sha-256=%2\n")
                                  .arg(name, sha256Of(kPayload));
        QVERIFY2(list->contains(entry), qPrintable(*list));
    }
}

// Without a SHA-256 nothing says a file is the one Microsoft published, so no list is written, and
// the size of a file already there does not stand in for it.
void TestUupIsoBuilder::downloadList_withoutASha256IsNotWritten() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir uups(QDir(dir.path()).filePath(QStringLiteral("UUPs")));
    QVERIFY(QDir().mkpath(uups.path()));
    writeFile(uups.filePath(QStringLiteral("there.esd")), kPayload);

    for (const QString& name : {QStringLiteral("there.esd"), QStringLiteral("absent.esd")}) {
        for (const QString& sha256 : {QString(), sha256Of(kPayload).left(40)}) {
            UupDumpApi::FileInfo file = listed(name);
            file.sha256 = sha256;
            QVERIFY2(!downloadList({file}, dir.path()).has_value(), qPrintable(name));
        }
    }
}

// The finished ISO is checked against the build UUP dump says the set is. Without it there is
// nothing to check against, so the build is refused before anything is downloaded.
void TestUupIsoBuilder::startBuild_withoutTheChosenBuildDownloadsNothing() {
    UupIsoBuilder builder;
    QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
    UupDumpApi::FileInfo file;
    file.fileName = QStringLiteral("professional_en-us.esd");
    file.url = QStringLiteral("https://example.invalid/professional_en-us.esd");
    file.size = 1;
    for (const QString& build : {QString(), QStringLiteral("26300")}) {
        builder.startBuild({{file},
                            QDir::temp().filePath(QStringLiteral("never.iso")),
                            QStringLiteral("PROFESSIONAL"),
                            QStringLiteral("en-us"),
                            QStringLiteral("0344497f"),
                            build});
    }
    QCOMPARE(errors.count(), 2);
    QVERIFY2(errors.first().first().toString().contains(QStringLiteral("which build")),
             qPrintable(errors.first().first().toString()));
    QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Idle);
}

// A set with updates is serviced in a mounted image below the run folder (TMP): from a folder too
// deep for the update's paths it is refused at once, not after an hour of download and conversion.
// A set with no update is never mounted, so it is not refused for that.
// The run folder's drive is read before anything is downloaded: one whose file system is not NTFS
// (here a path on no drive at all) is refused with what to do; this PC's NTFS is not.
void TestUupIsoBuilder::aRunFolderNotOnNtfsIsRefusedBeforeAnythingIsDownloaded() {
    UupDumpApi::FileInfo esd;
    esd.fileName = QStringLiteral("professional_en-us.esd");
    const UupIsoBuilder::BuildRequest request{{esd},
                                              QStringLiteral("C:\\out.iso"),
                                              QStringLiteral("PROFESSIONAL"),
                                              QStringLiteral("en-us"),
                                              QStringLiteral("0344497f"),
                                              QStringLiteral("26300.10066")};
    const QString refusal = UupIsoBuilder::refusalToStart(
        request,
        QStringLiteral("|:\\run-1-0123abcd"));  // no drive: its file system cannot be read
    QVERIFY2(refusal.contains(QStringLiteral("needs S.A.K. on an NTFS drive")),
             qPrintable(refusal));
    QTemporaryDir ntfs;
    QVERIFY(ntfs.isValid());
    QCOMPARE(QString::fromLatin1(QStorageInfo(ntfs.path()).fileSystemType()),
             QStringLiteral("NTFS"));
    QVERIFY2(UupIsoBuilder::refusalToStart(request, ntfs.path()).isEmpty(),
             qPrintable(UupIsoBuilder::refusalToStart(request, ntfs.path())));
}

void TestUupIsoBuilder::aTooDeepProgramFolderIsRefusedBeforeAnythingIsDownloaded() {
    // A run folder in a data\temp padded so that the mount folder servicing makes there (m and 4
    // hex digits, directly in data\temp) is exactly one character over
    // windows_image::kMaxMountPathChars, then exactly at it. The padding starts from the temporary
    // folder, so that folder must leave room for it: a short name, under the folder ctest gives
    // each test as its TEMP (SAK_TEST_TEMP_ROOT/NNN, tests/CMakeLists.txt).
    QTemporaryDir base(QDir(QDir::tempPath()).filePath(QStringLiteral("u-XXXXXX")));
    QVERIFY(base.isValid());
    const QString base_root = QDir::toNativeSeparators(base.path());
    // root + "\p" + "\mffff" with no padding at all: the longest root that still fits.
    const qsizetype longest_root =
        sak::windows_image::kMaxMountPathChars -
        (sak::windows_image::longestMountFolder(base_root).size() - base_root.size()) - 2;
    QVERIFY2(base_root.size() <= longest_root,
             qPrintable(QStringLiteral("temp base is %1 characters; this test needs at most %2; "
                                       "set SAK_TEST_TEMP_ROOT shorter: %3")
                            .arg(base_root.size())
                            .arg(longest_root)
                            .arg(base_root)));
    const auto paddedRunFolder = [&base](qsizetype mount_chars) {
        const QString root = QDir::toNativeSeparators(base.path());
        const qsizetype mount_name = sak::windows_image::longestMountFolder(root).size() -
                                     root.size();
        // root + "\p<pad>" (the padded data\temp) + "\mffff" is the length asked for.
        const QString temp =
            QDir(base.path())
                .filePath(QStringLiteral("p") +
                          QString(mount_chars - root.size() - mount_name - 2, u'x'));
        const QString run = QDir(temp).filePath(QStringLiteral("run-1-0123abcd"));
        return QDir().mkpath(run) ? QDir::toNativeSeparators(run) : QString();
    };
    const auto mountFolderFor = [](const QString& run) {
        return sak::windows_image::longestMountFolder(QFileInfo(run).absolutePath());
    };
    const QString over = paddedRunFolder(sak::windows_image::kMaxMountPathChars + 1);
    const QString at = paddedRunFolder(sak::windows_image::kMaxMountPathChars);
    QVERIFY(!over.isEmpty() && !at.isEmpty());
    QCOMPARE(mountFolderFor(over).size(), sak::windows_image::kMaxMountPathChars + 1);
    QCOMPARE(mountFolderFor(at).size(), sak::windows_image::kMaxMountPathChars);
    UupDumpApi::FileInfo esd;
    esd.fileName = QStringLiteral("professional_en-us.esd");
    UupDumpApi::FileInfo lcu;
    lcu.fileName = QStringLiteral("Windows11.0-KB5132057-x64.msu");
    UupIsoBuilder::BuildRequest request{{esd, lcu},
                                        QStringLiteral("C:\\out.iso"),
                                        QStringLiteral("PROFESSIONAL"),
                                        QStringLiteral("en-us"),
                                        QStringLiteral("0344497f"),
                                        QStringLiteral("26300.10066")};
    const QString refusal = UupIsoBuilder::refusalToStart(request, over);
    QVERIFY2(refusal.contains(QStringLiteral("D:\\SAK")) &&
                 refusal.contains(QStringLiteral("Nothing was downloaded")),
             qPrintable(refusal));
    QVERIFY2(UupIsoBuilder::refusalToStart(request, at).isEmpty(),
             qPrintable(UupIsoBuilder::refusalToStart(request, at)));
    // Without a run folder in the data folder nothing starts: never the PC's own TEMP.
    QVERIFY(
        UupIsoBuilder::refusalToStart(request, QString()).contains(QStringLiteral("run folder")));
    // A set with no update is never mounted, so a deep folder does not refuse it.
    request.files = {esd};
    QVERIFY2(UupIsoBuilder::refusalToStart(request, over).isEmpty(),
             qPrintable(UupIsoBuilder::refusalToStart(request, over)));
}

// The download, the conversion and the update servicing all happen in the program's folder,
// which may be on a USB stick: a drive without room for all of it is refused up front with the
// amount, never halfway.
void TestUupIsoBuilder::roomForABuild_isCheckedBeforeAnythingIsDownloaded() {
    constexpr qint64 kGiB = 1024LL * 1024 * 1024;
    // 9 GB set, nothing downloaded yet: the set plus 30 GB of scratch.
    QCOMPARE(UupIsoBuilder::requiredFreeBytes(9 * kGiB, 0), 39 * kGiB);
    // A resumed build needs only what is still to come.
    QCOMPARE(UupIsoBuilder::requiredFreeBytes(9 * kGiB, 9 * kGiB), 30 * kGiB);
    QVERIFY(UupIsoBuilder::roomRefusal(39 * kGiB, 40 * kGiB, QStringLiteral("E:/")).isEmpty());
    const QString refused = UupIsoBuilder::roomRefusal(39 * kGiB, 20 * kGiB, QStringLiteral("E:/"));
    QVERIFY2(refused.contains(QStringLiteral("needs about 39.00 GB free on E:\\")) &&
                 refused.contains(QStringLiteral("20.00 GB is free")) &&
                 refused.contains(QStringLiteral("Nothing was downloaded")),
             qPrintable(refused));
}

// ============================================================================
// Metadata size accumulation (R3-14): reject negative and overflowing totals.
// ============================================================================

void TestUupIsoBuilder::computeTotalDownloadBytes_sumsValidSizes() {
    UupDumpApi::FileInfo a;
    a.size = 100;
    UupDumpApi::FileInfo b;
    b.size = 250;
    const auto total = UupIsoBuilder::computeTotalDownloadBytes({a, b});
    QVERIFY(total.has_value());
    QCOMPARE(*total, qint64{350});
}

void TestUupIsoBuilder::computeTotalDownloadBytes_rejectsNegativeSize() {
    UupDumpApi::FileInfo a;
    a.size = 10;
    UupDumpApi::FileInfo bad;
    bad.size = -1;
    QVERIFY(!UupIsoBuilder::computeTotalDownloadBytes({a, bad}).has_value());

    // Accept side of the SAME sign boundary: 0 is FileInfo's default (uup_dump_api.h:61), it
    // survives the API parser (uup_dump_api.cpp:610 rejects only `size < 0`), and the rest of
    // the builder reads it as "no size declared" (the `size > 0` guards at
    // uup_iso_builder.cpp:483 and :1282). So `file.size < 0` (uup_iso_builder.cpp:192) must stay
    // strict: a `<= 0` there would refuse a legal metadata set with the bogus "negative or
    // overflowing size total" error at uup_iso_builder.cpp:243-248.
    UupDumpApi::FileInfo undeclared;  // size deliberately left at its 0 default
    const auto withUndeclared = UupIsoBuilder::computeTotalDownloadBytes({a, undeclared});
    QVERIFY(withUndeclared.has_value());
    QCOMPARE(*withUndeclared, qint64{10});  // the 0 entry contributes nothing, it does not abort

    const auto loneUndeclared = UupIsoBuilder::computeTotalDownloadBytes({undeclared});
    QVERIFY(loneUndeclared.has_value());
    QCOMPARE(*loneUndeclared, qint64{0});
}

void TestUupIsoBuilder::computeTotalDownloadBytes_rejectsOverflow() {
    UupDumpApi::FileInfo a;
    a.size = std::numeric_limits<qint64>::max();
    UupDumpApi::FileInfo b;
    b.size = 1;
    QVERIFY(!UupIsoBuilder::computeTotalDownloadBytes({a, b}).has_value());

    // Accept side of the same boundary: a total landing EXACTLY on qint64 max is a legal
    // sum, not an overflow, so `total > max - file.size` (uup_iso_builder.cpp:195) must stay
    // strict. A `>=` there would abort the build with a bogus "negative or overflowing size
    // total" (uup_iso_builder.cpp:243-248) instead of returning the sum.
    UupDumpApi::FileInfo lone;
    lone.size = std::numeric_limits<qint64>::max();
    const auto atMaxAlone = UupIsoBuilder::computeTotalDownloadBytes({lone});  // zero running total
    QVERIFY(atMaxAlone.has_value());
    QCOMPARE(*atMaxAlone, std::numeric_limits<qint64>::max());

    UupDumpApi::FileInfo justUnder;
    justUnder.size = std::numeric_limits<qint64>::max() - 1;
    UupDumpApi::FileInfo one;
    one.size = 1;
    const auto atMaxSummed =
        UupIsoBuilder::computeTotalDownloadBytes({justUnder, one});  // non-zero running total
    QVERIFY(atMaxSummed.has_value());
    QCOMPARE(*atMaxSummed, std::numeric_limits<qint64>::max());
}

// ============================================================================
// ISO 9660 structural signature (R3-05): "CD001" at byte offset 0x8001.
// ============================================================================

void TestUupIsoBuilder::hasIso9660Signature_acceptsValidPvd() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath("valid.iso");

    QByteArray image(0x8006, '\0');
    image[0x8001] = 'C';
    image[0x8002] = 'D';
    image[0x8003] = '0';
    image[0x8004] = '0';
    image[0x8005] = '1';
    writeFile(path, image);

    QVERIFY(UupIsoBuilder::hasIso9660Signature(path));
}

void TestUupIsoBuilder::hasIso9660Signature_rejectsNonIso() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // A short, non-ISO payload (a zero-exit converter that produced garbage).
    const QString shortPath = QDir(dir.path()).filePath("garbage.iso");
    writeFile(shortPath, QByteArrayLiteral("not-an-iso"));
    QVERIFY(!UupIsoBuilder::hasIso9660Signature(shortPath));

    // Right length but wrong signature bytes at the PVD offset.
    const QString wrongPath = QDir(dir.path()).filePath("wrongsig.iso");
    writeFile(wrongPath, QByteArray(0x8006, 'X'));
    QVERIFY(!UupIsoBuilder::hasIso9660Signature(wrongPath));

    // The identifier must sit at exactly 0x8001 -- an arbitrary payload that merely CONTAINS
    // "CD001" elsewhere is not an ISO and must not be promoted by the gate at
    // src/core/uup_iso_builder.cpp:1515.
    const QString strayPath = QDir(dir.path()).filePath("straysig.iso");
    QByteArray stray(0x8006, 'X');
    stray[0x1000] = 'C';
    stray[0x1001] = 'D';
    stray[0x1002] = '0';
    stray[0x1003] = '0';
    stray[0x1004] = '1';
    writeFile(strayPath, stray);
    QVERIFY(!UupIsoBuilder::hasIso9660Signature(strayPath));

    // One byte early (0x8000 is the volume-descriptor TYPE field, not the identifier):
    // still not a PVD, so an off-by-one seek must not be accepted either.
    const QString offByOnePath = QDir(dir.path()).filePath("offbyone.iso");
    QByteArray early(0x8006, 'X');
    early[0x8000] = 'C';
    early[0x8001] = 'D';
    early[0x8002] = '0';
    early[0x8003] = '0';
    early[0x8004] = '1';
    writeFile(offByOnePath, early);
    QVERIFY(!UupIsoBuilder::hasIso9660Signature(offByOnePath));

    // Missing file entirely.
    QVERIFY(!UupIsoBuilder::hasIso9660Signature(QDir(dir.path()).filePath("nope.iso")));
}

// The workspace keeps its deterministic name so a download can resume, and an administrator's build
// writes and deletes in it: a junction planted under that name is removed as itself, and what it
// points at is never touched.
void TestUupIsoBuilder::workspaceThatIsAJunctionIsRemovedNotFollowed() {
    QTemporaryDir temp;
    QTemporaryDir outside;
    QVERIFY(temp.isValid() && outside.isValid());
    m_temp_dirs.record(temp);
    m_temp_dirs.record(outside);
    const QByteArray canary = QByteArrayLiteral("not a download");
    QVERIFY(sak::test::createCanary(outside.path(), QStringLiteral("keep.esd"), canary));
    const QString name = QStringLiteral("sak_uup_0123456789ab");
    QVERIFY(sak::test::createJunction(QDir(temp.path()).filePath(name), outside.path()));
    const auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY(root);

    // Unelevated, the new SYSTEM-and-Administrators folder cannot be opened again; elevated, it
    // can. Either way the junction is gone and its target is untouched.
    (void)UupIsoBuilder::openUupWorkspace(*root, name);
    QVERIFY(sak::no_follow::entryKind(QDir(temp.path()).filePath(name)) !=
            sak::no_follow::EntryKind::Link);
    QVERIFY(sak::test::canaryIntact(outside.path(), QStringLiteral("keep.esd"), canary));
    // The new folder is for SYSTEM and Administrators only: the test gives it back to its user.
    QVERIFY(sak::test::grantCurrentUserFullControl(QDir(temp.path()).filePath(name)));
}

// A workspace S.A.K. did not make for itself (on NTFS: not owned by Administrators or SYSTEM with
// a protected DACL) is never reused: what another account put in it is removed.
void TestUupIsoBuilder::foreignWorkspaceIsNotReused() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    m_temp_dirs.record(temp);
    const QString name = QStringLiteral("sak_uup_ba9876543210");
    const QString planted = QDir(temp.path()).filePath(name + QStringLiteral("/UUPs/planted.esd"));
    QVERIFY(QDir().mkpath(QFileInfo(planted).absolutePath()));
    QVERIFY(sak::test::createCanary(QFileInfo(planted).absolutePath(),
                                    QStringLiteral("planted.esd"),
                                    QByteArrayLiteral("someone else's")));
    const auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY(root);
    if (!sak::no_follow::volumeKeepsAcls(root->handle())) {
        return;  // FAT keeps no owner to tell ours from another's; every file is re-hashed instead
    }
    (void)UupIsoBuilder::openUupWorkspace(*root, name);
    QVERIFY2(!QFileInfo::exists(planted), "a workspace S.A.K. did not make was reused");
    // The fresh folder is for SYSTEM and Administrators only: given back to its user, as above.
    QVERIFY(sak::test::grantCurrentUserFullControl(QDir(temp.path()).filePath(name)));
}

// ============================================================================
// What aria2c and the converter say. The suite is compiled with SAK_CORE_TEST_HOOKS, whose two
// test-only members hand the builder output as its process readers would: no process is started.
// ============================================================================

namespace {

/// Every progressUpdated a builder sends, as "<overall>|<detail>".
QStringList progressOf(const QSignalSpy& spy) {
    QStringList seen;
    for (const QList<QVariant>& args : spy) {
        seen.append(QStringLiteral("%1|%2").arg(args.at(0).toInt()).arg(args.at(1).toString()));
    }
    return seen;
}

/// The one buildError a builder sent, or why there was not exactly one.
QString onlyError(const QSignalSpy& spy) {
    if (spy.count() != 1) {
        return QStringLiteral("<%1 buildError signals>").arg(spy.count());
    }
    return spy.first().first().toString();
}

/// A file of @p bytes zeroes with the ISO 9660 "CD001" identifier at sector 16; when @p catalog
/// is not empty, an El Torito boot record in sector 17 points at sector 20, which holds it.
QByteArray isoImage(qint64 bytes, const QByteArray& catalog) {
    constexpr qint64 kSector = 2048;
    QByteArray image(bytes, '\0');
    image.replace(16 * kSector + 1, 5, "CD001");
    if (!catalog.isEmpty()) {
        const qint64 record = 17 * kSector;
        image[record] = '\0';
        image.replace(record + 1, 5, "CD001");
        image.replace(record + 7, 23, "EL TORITO SPECIFICATION");
        image[record + 0x47] = 20;  // the catalog's sector, little-endian
        image.replace(20 * kSector, catalog.size(), catalog);
    }
    return image;
}

/// A boot catalog: the validation entry, then one entry whose first byte is @p indicator (0x88
/// is bootable).
QByteArray bootCatalog(char indicator) {
    QByteArray catalog(64, '\0');
    catalog[0] = 0x01;
    catalog[30] = 0x55;
    catalog[31] = static_cast<char>(0xAA);
    catalog[32] = indicator;
    return catalog;
}

}  // namespace

// aria2c reports its speed in bytes ("[DL:52428800]") or, human readable, in KiB, MiB or GiB; each
// is shown in MB/s. Lines that only report (a finished file, an error) change nothing shown.
void TestUupIsoBuilder::aria2sSpeedIsReadInBytesOrInHumanUnits() {
    UupIsoBuilder builder;
    QSignalSpy speeds(&builder, &UupIsoBuilder::speedUpdated);
    builder.readAria2OutputForTesting(
        QStringLiteral("[DL:52428800]\r[#2089b0 600MiB/2.0GiB(29%) CN:8 DL:12.5MiB ETA:2m]\r"
                       "[#2089b0 601MiB/2.0GiB(29%) CN:8 DL:512KiB]\r\n"
                       "[#2089b0 1.9GiB/2.0GiB(95%) CN:8 DL:1.5GiB]\n"
                       "Download complete: W:/UUPs/core.esd\n"
                       "Exception caught: errorCode=1 Network problem has occurred. code=1\n"
                       "[#2089b0 2.0GiB/2.0GiB(100%) CN:1]\n"));
    QCOMPARE(speeds.count(), 4);
    QCOMPARE(speeds.at(0).first().toDouble(), 50.0);
    QCOMPARE(speeds.at(1).first().toDouble(), 12.5);
    QCOMPARE(speeds.at(2).first().toDouble(), 0.5);
    QCOMPARE(speeds.at(3).first().toDouble(), 1536.0);
}

// The converter's stage percentages and its other milestones map onto the conversion's share of
// the bar (65 to 100), which never goes back and shows 99 until the ISO is checked. A line that is
// none of them moves nothing.
void TestUupIsoBuilder::theConvertersStagesMapOntoTheBuildsProgress() {
    UupIsoBuilder builder;
    QSignalSpy progress(&builder, &UupIsoBuilder::progressUpdated);
    builder.readConverterOutputForTesting(QStringLiteral(
                                              "[ReadingMetadata] Reading build metadata\r\n"
                                              "Copying files\r\n"
                                              "[CreatingWindowsInstaller][50%]\r\n"
                                              "Exporting image 2 of 4\r\n"
                                              "[PreparingFiles][50%]\r\n"
                                              "[CreatingWindowsInstaller][10%]\r\n"
                                              "[ApplyingImage] install.wim\r\n"
                                              "Applying image\r\n"
                                              "Exporting image 1 of 0\r\n"
                                              "[CreatingISO][100%]\r\n"
                                              "Done\r\n"),
                                          QString());
    QCOMPARE(progressOf(progress),
             (QStringList{
                 QStringLiteral("66|Analyzing Windows build metadata..."),
                 QStringLiteral("74|Applying Windows image (50%)..."),
                 QStringLiteral("77|Processing Windows image 2 of 4"),
                 QStringLiteral("89|Integrating updates and components (50%)..."),
                 QStringLiteral("89|Applying Windows image (10%)..."),
                 QStringLiteral("89|Applying Windows installation image..."),
                 QStringLiteral("89|Preparing Windows installation images..."),
                 QStringLiteral("89|Processing Windows image 1 of 0"),
                 QStringLiteral("99|Writing bootable ISO file (100%)..."),
                 QStringLiteral("99|Finalizing ISO image..."),
             }));
}

// A conversion that exits 0 without an ISO is explained by what the converter said: an edition,
// DISM or disk-space problem gets its own advice; other errors are listed; with none, the end of
// its output is shown. "errorlevel" and "if error" lines of its scripts are not errors.
void TestUupIsoBuilder::aConverterFailureIsExplainedByWhatItSaid_data() {
    QTest::addColumn<QString>("output");
    QTest::addColumn<QString>("starts");
    QTest::addColumn<QString>("ends");
    QTest::newRow("edition") << QStringLiteral("Error: edition plan could not be built\r\n")
                             << QStringLiteral(
                                    "The converter could not process the selected "
                                    "Windows edition.")
                             << QStringLiteral(
                                    "Detected errors:\nError: edition plan could not be built");
    QTest::newRow("dism") << QStringLiteral("Error: DISM failed with 0x800f081f\r\n")
                          << QStringLiteral(
                                 "The converter encountered a DISM (Deployment Image "
                                 "Servicing) error.")
                          << QStringLiteral("Detected errors:\nError: DISM failed with 0x800f081f");
    QTest::newRow("disk space") << QStringLiteral("ERROR: Not enough disk space\r\n")
                                << QStringLiteral("The converter ran out of disk space.")
                                << QStringLiteral("Detected errors:\nERROR: Not enough disk space");
    QTest::newRow("other") << QStringLiteral("Error: the payload is damaged\r\nDone\r\n")
                           << QStringLiteral(
                                  "The converter exited without creating an ISO file. "
                                  "Errors were detected during conversion:\n\n")
                           << QStringLiteral("Error: the payload is damaged");
    QTest::newRow("none") << QStringLiteral("if errorlevel 1 goto end\r\nCopying files\r\n")
                          << QStringLiteral(
                                 "The converter exited without creating an ISO file "
                                 "and no specific error was detected.")
                          << QStringLiteral(
                                 "Last output:\nif errorlevel 1 goto end\r\nCopying files");
}

void TestUupIsoBuilder::aConverterFailureIsExplainedByWhatItSaid() {
    QFETCH(QString, output);
    QFETCH(QString, starts);
    QFETCH(QString, ends);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    UupIsoBuilder builder;
    QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
    builder.readConverterOutputForTesting(output,
                                          dir.filePath(QStringLiteral("never-written.iso")));
    builder.converterFinishedForTesting(0, QProcess::NormalExit);
    const QString said = onlyError(errors);
    QVERIFY2(said.startsWith(starts), qPrintable(said));
    QVERIFY2(said.endsWith(ends), qPrintable(said));
    QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Failed);
}

// A crash or a non-zero exit fails the build with the converter's own last words; a second report
// of the same exit (the watchdog's and the process's) changes nothing.
void TestUupIsoBuilder::aConverterThatCrashedOrFailedEndsTheBuildOnce() {
    {
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.converterFinishedForTesting(0, QProcess::CrashExit);
        builder.converterFinishedForTesting(0, QProcess::NormalExit);
        QCOMPARE(onlyError(errors), QStringLiteral("Converter process crashed unexpectedly"));
        QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Failed);
    }
    {
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.readConverterOutputForTesting(
            QStringLiteral("Mounting the image\nCannot mount: access denied\n"), QString());
        builder.converterFinishedForTesting(3, QProcess::NormalExit);
        QCOMPARE(onlyError(errors),
                 QStringLiteral("Converter failed with exit code 3. Mounting the image\nCannot "
                                "mount: access denied"));
    }
    {
        // Only the end of a long output is shown.
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.readConverterOutputForTesting(
            QString(3000, QLatin1Char('x')) + QStringLiteral("\nthe last line"), QString());
        builder.converterFinishedForTesting(1, QProcess::NormalExit);
        const QString said = onlyError(errors);
        QVERIFY2(said.endsWith(QStringLiteral("\nthe last line")), qPrintable(said.right(40)));
        QCOMPARE(said.size(), QStringLiteral("Converter failed with exit code 1. ").size() + 2000);
    }
}

void TestUupIsoBuilder::aria2cThatCrashedOrFailedEndsTheBuild() {
    {
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.aria2FinishedForTesting(0, QProcess::CrashExit);
        QCOMPARE(onlyError(errors), QStringLiteral("aria2c crashed unexpectedly during download"));
        QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Failed);
    }
    {
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.aria2FinishedForTesting(9, QProcess::NormalExit);
        QCOMPARE(onlyError(errors), QStringLiteral("Download failed (aria2c exit code 9). "));
    }
    {
        // A canceled build ignores the late exit of the aria2c it stopped.
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.cancel();
        builder.aria2FinishedForTesting(9, QProcess::NormalExit);
        QCOMPARE(errors.count(), 0);
    }
}

// Exit code 0 is not proof of an ISO: the work file must be a real ISO 9660 image, the converter
// must not have reported that the ISO could not be made, and the image must carry a bootable El
// Torito catalog; anything else fails the build, saying which.
void TestUupIsoBuilder::aZeroExitIsNotTakenOnTrust() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr qint64 kImageBytes = 64 * 1024;
    const struct {
        const char* name = nullptr;
        QByteArray image;
        QString output;
        QString starts;
    } cases[] = {
        {"plain.iso",
         QByteArray(kImageBytes, '\0'),
         QString(),
         QStringLiteral("The converter exited successfully but produced a file with no ISO 9660 "
                        "volume descriptor signature (not a valid ISO): ")},
        {"failed.iso",
         isoImage(kImageBytes, bootCatalog(static_cast<char>(0x88))),
         QStringLiteral("ERROR: ISO creation failed: not enough space\r\n"),
         QStringLiteral("The converter ran out of disk space.")},
        {"no-boot-record.iso",
         isoImage(kImageBytes, {}),
         QString(),
         QStringLiteral("The converter exited successfully but produced an ISO with no valid El "
                        "Torito boot catalog (it would not boot): ")},
        {"not-bootable.iso",
         isoImage(kImageBytes, bootCatalog('\0')),
         QString(),
         QStringLiteral("The converter exited successfully but produced an ISO with no valid El "
                        "Torito boot catalog (it would not boot): ")},
    };
    for (const auto& one : cases) {
        const QString work_iso = dir.filePath(QString::fromLatin1(one.name));
        writeFile(work_iso, one.image);
        UupIsoBuilder builder;
        QSignalSpy errors(&builder, &UupIsoBuilder::buildError);
        builder.readConverterOutputForTesting(one.output, work_iso);
        builder.converterFinishedForTesting(0, QProcess::NormalExit);
        const QString said = onlyError(errors);
        QVERIFY2(said.startsWith(one.starts),
                 qPrintable(QString::fromLatin1(one.name) + ": " + said));
        QCOMPARE(builder.currentPhase(), UupIsoBuilder::Phase::Failed);
    }
}

// ============================================================================
// The aria2c that ships
// ============================================================================

namespace {

/// One entry of the download list, as UupIsoBuilder writes it.
QByteArray listEntry(const QUrl& url, const QString& name, const QByteArray& content) {
    return url.toEncoded() + "\n  out=" + name.toLatin1() + "\n  checksum=sha-256=" +
           QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex() + "\n\n";
}

}  // namespace

// The builder's own arguments and a list of three files with checksums. The server calls each one a
// Metalink, which names a fourth file: aria2c used to follow it and put that file, which no list
// names and nothing checks, beside the others. The user's aria2.conf would stop every download.
void TestUupIsoBuilder::theBundledAria2cDownloadsTheListWhateverTheUsersConfigSays() {
    const sak::test::PlantedAria2Config planted;
    QVERIFY(planted.ready());
    const sak::test::ScriptedLoopbackHttpServer server([](quint16 port) {
        const auto reply = sak::test::metalinkReply(sak::test::metalinkNamingAnotherFile(port));
        return std::vector<sak::test::LoopbackHttpReply>(6, reply);
    });
    QVERIFY(server.listening());
    const QByteArray content = sak::test::metalinkNamingAnotherFile(server.port());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList names{"core_en-us.esd", "professional_en-us.esd", "update.cab"};
    QByteArray list;
    for (const QString& name : names) {
        list += listEntry(server.url("/" + name), name, content);
    }
    writeFile(dir.filePath("list.txt"), list);
    const QStringList args = UupIsoBuilder().aria2ArgumentsForTesting(dir.filePath("list.txt"),
                                                                      dir.filePath("UUPs"));
    QVERIFY(args.contains("--no-conf=true"));
    QVERIFY(args.contains("--check-certificate=true"));
    const QString refused = sak::test::bundledAria2cRefuses(args);
    QVERIFY2(refused.isEmpty(), qPrintable(refused));

    const sak::ProcessResult run =
        sak::runProcess(sak::test::bundledAria2cPath(), args, sak::test::kAria2cCheckTimeoutMs);
    QVERIFY2(run.exit_code == 0, qPrintable(run.std_out + run.std_err));
    const QDir saved(dir.filePath("UUPs"));
    QCOMPARE(saved.entryList(QDir::Files, QDir::Name), names);
    for (const QString& name : names) {
        QFile file(saved.filePath(name));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));
        QCOMPARE(file.readAll(), content);
    }
}

void TestUupIsoBuilder::theBundledAria2cRefusesAFileWithAnotherChecksum() {
    constexpr int kChecksumExitCode = 32;
    const QByteArray content(300'000, 'u');
    const sak::test::ScriptedLoopbackHttpServer server(
        std::vector<sak::test::LoopbackHttpReply>{sak::test::metalinkReply(content)});
    QVERIFY(server.listening());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    writeFile(dir.filePath("list.txt"), listEntry(server.url("/a.esd"), "a.esd", content + 'x'));
    const sak::ProcessResult run = sak::runProcess(
        sak::test::bundledAria2cPath(),
        UupIsoBuilder().aria2ArgumentsForTesting(dir.filePath("list.txt"), dir.filePath("UUPs")),
        sak::test::kAria2cCheckTimeoutMs);
    QVERIFY2(run.exit_code == kChecksumExitCode, qPrintable(run.std_out + run.std_err));
}

QTEST_MAIN(TestUupIsoBuilder)
#include "test_uup_iso_builder.moc"
