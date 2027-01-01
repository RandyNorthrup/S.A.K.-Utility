// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file test_user_profile_restore_worker.cpp
 * @brief TST-06 - Unit tests for UserProfileRestoreWorker.
 *
 * Tests: backup validation, conflict resolution modes, cancellation,
 * signal emission, directory creation, and progress tracking.
 *
 * Strategy:
 *   - Uses QTemporaryDir for both the "backup" source and the restore destination.
 *   - Overrides the SystemDrive environment variable so MergeMode::CreateNewUser
 *     writes to a temp directory instead of real C:\Users.
 *   - Uses PermissionMode::PreserveOriginal to avoid Windows ACL operations.
 *   - Tests run without admin privileges.
 */

#include "sak/process_runner.h"
#include "sak/user_profile_progress.h"
#include "sak/user_profile_restore_worker.h"
#include "sak/user_profile_types.h"

#include "../support/junction_fixture.h"
#include "../support/link_following_calls.h"

#include <QDir>
#include <QMutex>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

#include <windows.h>

namespace {

// How long a test waits for a restore to finish (its restoreComplete signal, then the worker
// thread). The restores here copy a few small files and end well inside a second; 5 s was the
// bound until a loaded hosted runner needed 5.4 s (run 46644363729, 2026-12-01). A passing run
// returns as soon as the restore ends, so the room costs it nothing.
constexpr int kRestoreFinishWaitMs = 30'000;

}  // namespace

// ---------------------------------------------------------------------------
// Helper: create a BackupManifest with one user whose backed_up_folders match
// the files we planted in the temp backup directory.
// ---------------------------------------------------------------------------
static sak::BackupManifest buildManifest(const QString& username,
                                         const QVector<sak::FolderSelection>& folders) {
    sak::BackupManifest manifest;
    manifest.version = QStringLiteral("1.0");
    manifest.source_machine = QStringLiteral("TEST-PC");
    manifest.sak_version = QStringLiteral("0.7.0");
    manifest.backup_type = QStringLiteral("full");

    sak::BackupUserData user;
    user.username = username;
    user.sid = QStringLiteral("S-1-5-21-1234-5678");
    user.profile_path = QStringLiteral("C:/Users/") + username;
    user.permissions_mode = sak::PermissionMode::PreserveOriginal;
    user.encrypted = false;
    user.compression = QStringLiteral("none");
    user.backed_up_folders = folders;

    manifest.users.append(user);
    return manifest;
}

// ---------------------------------------------------------------------------
// Helper: create a standard UserMapping using CreateNewUser (no WinAPI calls).
// ---------------------------------------------------------------------------
static sak::UserMapping makeMapping(const QString& srcUser, const QString& dstUser = {}) {
    sak::UserMapping m;
    m.source_username = srcUser;
    m.destination_username = dstUser.isEmpty() ? srcUser : dstUser;
    m.mode = sak::MergeMode::CreateNewUser;
    m.selected = true;
    return m;
}

// ---------------------------------------------------------------------------
// Helper: create a FolderSelection.
// ---------------------------------------------------------------------------
static sak::FolderSelection makeFolder(sak::FolderType type,
                                       const QString& name,
                                       const QString& relPath,
                                       qint64 sizeBytes,
                                       int fileCount) {
    sak::FolderSelection f;
    f.type = type;
    f.display_name = name;
    f.relative_path = relPath;
    f.selected = true;
    f.size_bytes = sizeBytes;
    f.file_count = fileCount;
    return f;
}

// ---------------------------------------------------------------------------
// Helper: write a text file into an existing directory tree.
// ---------------------------------------------------------------------------
static bool writeFile(const QString& path, const QByteArray& content) {
    QFileInfo info(path);
    QDir().mkpath(info.absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    f.write(content);
    f.close();
    return true;
}

static bool cancellationWasAnnounced(const QSignalSpy& logSpy) {
    return std::ranges::any_of(logSpy, [](const auto& args) {
        return args.at(0).toString() == QStringLiteral("Canceling restore...") &&
               !args.at(1).toBool();
    });
}

static bool progressNeverCompleted(const QSignalSpy& progressSpy) {
    return std::ranges::all_of(progressSpy, [](const auto& event) {
        const auto state = sak::userProfileProgressState(event.at(0).toInt(),
                                                         event.at(1).toInt(),
                                                         event.at(2).toLongLong(),
                                                         event.at(3).toLongLong());
        return state.value < sak::kPercentMax;
    });
}

// ===========================================================================
class UserProfileRestoreWorkerTests : public QObject {
    Q_OBJECT

private:
    QByteArray m_savedSystemDrive;

    /// Set up a minimal backup tree with manifest.json, returning the path.
    /// Caller must keep the QTemporaryDir alive for the duration of the test.
    void createBackupTree(QTemporaryDir& backupDir,
                          const QString& username,
                          const QStringList& relativePaths,
                          const QByteArray& fileContent = "backup-content");

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();

    // ---- Validation ----
    void invalidBackupNoManifest();
    void emptyMappingsCompleteSuccessfully();

    // ---- B7-13: manifest + per-user payload integrity checksums ----
    void manifestChecksumMismatchFailsValidation();
    void payloadChecksumMismatchFailsValidation();
    void correctChecksumsPassValidation();
    void sealedManifestMissingUserDigestFailsClosed();

    // ---- B7-21: AssignToDestination assigns ownership, not strip ----
    void assignToDestinationUsesUsername();
    void effectiveDestUserPrefersDestination();

    // ---- Core restore flow ----
    void singleFileRestoreSucceeds();
    void restoreNeverWritesThroughAJunction();    // security brief 4b B2
    void restoreCopiesWithNoLinkFollowingCall();  // security brief 4b B2
    void unselectedMappingSkipped();
    void sourceUserNotInManifest();
    void multipleFoldersRestored();

    // ---- Conflict resolution ----
    void conflictSkipDuplicate();
    void conflictRenameWithSuffix();
    void conflictKeepNewer();
    void conflictKeepLarger();
    void replaceDestinationOverwritesWhereMergeFollowsTheRule();
    void replaceDestinationLeavesOtherFilesAlone();

    // ---- Cancellation ----
    void cancelBeforeRestoreEmitsCancel();

    // ---- Signals ----
    void overallProgress_reportsExactMonotonicBytes();
    void restoreCompleteSignalEmitted();
    void logMessageSignalEmitted();

    // ---- B7-01: lifetime uses QThread state, not a late member flag ----
    void startThenImmediateDestroyIsSafe();

    // ---- B7-10: overwrite replaces via rename-aside, leaving no temp artifacts ----
    void overwriteRestoreLeavesNoTempArtifacts();
    void restoreStagingNamesCannotBePredicted();

    // ---- R3-02/R3-15: failures are counted and fail the overall result ----
    void unknownMergeModeFailsClosed();
    void missingFolderSourceFailsClosed();

    // ---- R3-03/R3-09: content verification passes a good copy ----
    void verifyGoodCopySucceeds();

    // ---- AppData source filtering + netsh path resolution (residual wiring) ----
    void appDataEmptySourcesNeverExcludes();
    void appDataUncheckedSourceExcludesSubtree();
    void appDataCheckedSourceNotExcluded();
    void appDataLongestPrefixWins();
    void appDataUnrelatedPathNotExcluded();
    void system32NetshResolvesUnderSystemRoot();
    void system32NetshEmptyWhenNoSystemRoot();

    // ---- Network settings are a step of their own ----
    void networkSettingsAreTheirOwnStep();
};

// ===========================================================================
// Setup / Teardown
// ===========================================================================

void UserProfileRestoreWorkerTests::initTestCase() {
    m_savedSystemDrive = qgetenv("SystemDrive");
}

void UserProfileRestoreWorkerTests::cleanupTestCase() {
    // Restore original SystemDrive
    if (m_savedSystemDrive.isEmpty()) {
        qunsetenv("SystemDrive");
    } else {
        qputenv("SystemDrive", m_savedSystemDrive);
    }
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::createBackupTree(QTemporaryDir& backupDir,
                                                     const QString& username,
                                                     const QStringList& relativePaths,
                                                     const QByteArray& fileContent) {
    // Write manifest.json (content doesn't matter, only existence).
    writeFile(backupDir.path() + QStringLiteral("/manifest.json"), "{}");

    // Write test files under <backupDir>/<username>/<relativePath>.
    for (const QString& rel : relativePaths) {
        const QString full = backupDir.path() + "/" + username + "/" + rel;
        QVERIFY2(writeFile(full, fileContent), qPrintable("Failed to write " + full));
    }
}

// ===========================================================================
// Tests - Validation
// ===========================================================================

void UserProfileRestoreWorkerTests::invalidBackupNoManifest() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    // No manifest.json => should fail immediately.

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    sak::BackupManifest manifest = buildManifest(QStringLiteral("User1"), {});
    sak::UserMapping mapping = makeMapping(QStringLiteral("User1"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);
    QCOMPARE(completeSpy.first().at(0).toBool(), false);  // failure
    // Failed AS a validation failure ("Invalid backup"), not by running and erroring out
    // later: the summary string is what tells those two apart.
    QCOMPARE(completeSpy.first().at(1).toString(), QStringLiteral("Invalid backup"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::emptyMappingsCompleteSuccessfully() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    writeFile(backupDir.path() + "/manifest.json", "{}");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    sak::BackupManifest manifest = buildManifest(QStringLiteral("User1"), {});
    // No mappings -> immediate success.

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);  // success
    // A restore of nothing: the summary must report zero files, not just "true". This is
    // what separates "no mappings, nothing to do" from "restored something unasked-for".
    QCOMPARE(completeSpy.first().at(1).toString(),
             QStringLiteral("Restore complete!\nFiles restored: 0\nFiles skipped: 0\nErrors: "
                            "0\nTotal size: 0 B"));
}

// ---------------------------------------------------------------------------
// B7-13: a manifest whose stored checksum does not match its content is rejected
// before any file is touched.
// ---------------------------------------------------------------------------
void UserProfileRestoreWorkerTests::manifestChecksumMismatchFailsValidation() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("TestUser"),
                     {QStringLiteral("Documents/hello.txt")});

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto manifest = buildManifest(QStringLiteral("TestUser"), {});
    manifest.manifest_checksum = QStringLiteral("deadbeefdeadbeef");  // wrong, non-empty
    auto mapping = makeMapping(QStringLiteral("TestUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);
    QCOMPARE(completeSpy.first().at(0).toBool(), false);  // integrity failure -> refuse
    // A validation refusal reports the fixed "Invalid backup" summary rather than a
    // zero-file "Restore complete!" that a caller could mistake for an empty success.
    QCOMPARE(completeSpy.first().at(1).toString(), QStringLiteral("Invalid backup"));
    // "before any file is touched" is the actual claim: validateBackup runs ahead of the
    // user loop, so the destination profile root is never even created.
    QVERIFY(!QDir(destDir.path() + "/Users").exists());
}

// ---------------------------------------------------------------------------
// A per-user payload whose recomputed digest does not match the manifest's
// checksum_sha256 is rejected (detects tampered/corrupt stored files).
// ---------------------------------------------------------------------------
void UserProfileRestoreWorkerTests::payloadChecksumMismatchFailsValidation() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("TestUser"),
                     {QStringLiteral("Documents/hello.txt")});

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto manifest = buildManifest(QStringLiteral("TestUser"), {});
    // Non-empty but wrong payload digest -> mismatch on recompute.
    manifest.users[0].checksum_sha256 = QStringLiteral("00ff00ff00ff00ff");
    manifest.manifest_checksum = manifest.computeManifestChecksum();
    auto mapping = makeMapping(QStringLiteral("TestUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);
    QCOMPARE(completeSpy.first().at(0).toBool(), false);
    QCOMPARE(completeSpy.first().at(1).toString(), QStringLiteral("Invalid backup"));
    // The refusal happens in validation, so nothing was written from the tampered payload.
    QVERIFY(!QDir(destDir.path() + "/Users").exists());
}

// ---------------------------------------------------------------------------
// Correct manifest + payload digests must NOT false-fail: the restore proceeds.
// ---------------------------------------------------------------------------
void UserProfileRestoreWorkerTests::correctChecksumsPassValidation() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("TestUser"),
                     {QStringLiteral("Documents/hello.txt")},
                     "hello from backup");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             17,
                             1);
    auto manifest = buildManifest(QStringLiteral("TestUser"), {folder});
    // Seal with the ACTUAL payload + manifest digests, as the backup worker does.
    manifest.users[0].checksum_sha256 =
        sak::BackupManifest::hashDirectoryTree(backupDir.path() + "/TestUser");
    // hashDirectoryTree is a pure content+relative-path digest of the fixture this test just
    // wrote, so the value is fixed: pinning it proves the seal covers the real payload rather
    // than merely being non-empty (an all-zero or constant digest would pass the old check).
    QCOMPARE(manifest.users[0].checksum_sha256,
             QStringLiteral("779de05d12530d405aa3d6a151b6f12ec56dfba2b7aaa584a1bf2b72aef6ffeb"));
    manifest.manifest_checksum = manifest.computeManifestChecksum();
    auto mapping = makeMapping(QStringLiteral("TestUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);  // valid integrity -> proceeds
    // Existence alone would pass on an empty or truncated file: the payload is copied
    // verbatim, so pin the restored CONTENT.
    QFile probeRestored(destDir.path() + "/Users/TestUser/Documents/hello.txt");
    QVERIFY(probeRestored.open(QIODevice::ReadOnly));
    QCOMPARE(probeRestored.readAll(), QByteArray("hello from backup"));
}

// ---------------------------------------------------------------------------
// CODEX_REVIEW_4 M-A2-12: a legacy backup (no manifest integrity checksum) is
// intentionally accepted, but a SEALED manifest (manifest_checksum present) whose
// per-user payload digest is empty is inconsistent -- an attacker stripped the digest
// and re-sealed -- and must fail closed. Independent of the verify flag.
// ---------------------------------------------------------------------------
void UserProfileRestoreWorkerTests::sealedManifestMissingUserDigestFailsClosed() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("TestUser"),
                     {QStringLiteral("Documents/hello.txt")});

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto manifest = buildManifest(QStringLiteral("TestUser"), {});
    // Leave the per-user payload digest EMPTY but SEAL the manifest, so verifyManifestChecksum
    // passes yet the payload is unauthenticated -- the stripped-digest tamper case.
    QVERIFY(manifest.users[0].checksum_sha256.isEmpty());
    manifest.manifest_checksum = manifest.computeManifestChecksum();
    QVERIFY(!manifest.manifest_checksum.isEmpty());
    auto mapping = makeMapping(QStringLiteral("TestUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    // verify=false: the fail-closed decision is about manifest consistency, not content hashing.
    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);
    QCOMPARE(completeSpy.first().at(0).toBool(), false);  // sealed manifest, no payload digest
    QCOMPARE(completeSpy.first().at(1).toString(), QStringLiteral("Invalid backup"));
    QVERIFY(!QDir(destDir.path() + "/Users").exists());
}

// ---------------------------------------------------------------------------
// B7-21: with a real destination user, AssignToDestination assigns ownership
// (the whole point of the mode); only an empty user falls back to stripping.
// Before the fix the caller always passed "", so it ALWAYS stripped.
// ---------------------------------------------------------------------------
void UserProfileRestoreWorkerTests::assignToDestinationUsesUsername() {
    using RW = sak::UserProfileRestoreWorker;
    QCOMPARE(RW::resolvePermissionAction(sak::PermissionMode::AssignToDestination,
                                         QStringLiteral("Bob")),
             RW::PermissionAction::AssignOwnership);
    QCOMPARE(RW::resolvePermissionAction(sak::PermissionMode::AssignToDestination, QString()),
             RW::PermissionAction::StripPermissions);
    QCOMPARE(RW::resolvePermissionAction(sak::PermissionMode::StripAll, QStringLiteral("Bob")),
             RW::PermissionAction::StripPermissions);
    QCOMPARE(RW::resolvePermissionAction(sak::PermissionMode::PreserveOriginal, QString()),
             RW::PermissionAction::PreserveOriginal);
    // PermissionMode::Hybrid used to be asserted here. It was removed because every path
    // that consumed it simply stripped, while four different places described it as doing
    // something else. Legacy manifests naming it now read back as StripAll, which is
    // covered by permissionModeRoundTrip in test_user_profile_types.
}

void UserProfileRestoreWorkerTests::effectiveDestUserPrefersDestination() {
    using RW = sak::UserProfileRestoreWorker;
    // An explicit destination user is used; the restore therefore passes a NON-empty
    // username into AssignToDestination (so it assigns, not strips).
    auto m1 = makeMapping(QStringLiteral("Alice"), QStringLiteral("Bob"));
    QCOMPARE(RW::effectiveDestUser(m1), QStringLiteral("Bob"));
    // A same-name restore falls back to the source username (still non-empty).
    sak::UserMapping m2;
    m2.source_username = QStringLiteral("Alice");
    m2.destination_username.clear();
    QCOMPARE(RW::effectiveDestUser(m2), QStringLiteral("Alice"));
    // Combined: an AssignToDestination restore of this mapping resolves to assign.
    QCOMPARE(RW::resolvePermissionAction(sak::PermissionMode::AssignToDestination,
                                         RW::effectiveDestUser(m1)),
             RW::PermissionAction::AssignOwnership);
}

// ===========================================================================
// Tests - Core restore flow
// ===========================================================================

void UserProfileRestoreWorkerTests::singleFileRestoreSucceeds() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("TestUser"),
                     {QStringLiteral("Documents/hello.txt")},
                     "hello from backup");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             18,
                             1);
    auto manifest = buildManifest(QStringLiteral("TestUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("TestUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // Verify file was actually copied.
    const QString destFile = destDir.path() + "/Users/TestUser/Documents/hello.txt";
    QVERIFY2(QFile::exists(destFile), qPrintable("Missing: " + destFile));
    QFile f(destFile);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), QByteArray("hello from backup"));
}

// Security brief 4b B2: a profile's owner can plant a junction in their own profile. A restore,
// run as administrator, that followed <profile>/Documents to another folder would write there; it
// is refused instead, and the folder the junction points at is untouched.
void UserProfileRestoreWorkerTests::restoreNeverWritesThroughAJunction() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("TestUser"),
                     {QStringLiteral("Documents/hello.txt")},
                     "hello from backup");
    QTemporaryDir destDir;
    QTemporaryDir outside;
    QVERIFY(destDir.isValid() && outside.isValid());
    const QByteArray canary = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(outside.path(), QStringLiteral("canary.txt"), canary));
    qputenv("SystemDrive", destDir.path().toLocal8Bit());
    QVERIFY(QDir(destDir.path()).mkpath(QStringLiteral("Users/TestUser")));
    QVERIFY(sak::test::createJunction(destDir.path() + QStringLiteral("/Users/TestUser/Documents"),
                                      outside.path()));

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             18,
                             1);
    auto manifest = buildManifest(QStringLiteral("TestUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("TestUser"));
    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());
    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);

    QVERIFY2(!QFileInfo::exists(QDir(outside.path()).filePath(QStringLiteral("hello.txt"))),
             "the restore wrote through the junction");
    QVERIFY(sak::test::canaryIntact(outside.path(), QStringLiteral("canary.txt"), canary));
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System),
             QStringList{QStringLiteral("canary.txt")});
    QCOMPARE(completeSpy.first().at(0).toBool(), false);
}

// Security brief 4b B2, the copy itself: the test above is refused before any copy (the worker
// checks the target and its folder for a link first), so it passes with a copy that follows one
// too. What is left is a link planted at the target's name between that check and the copy, which
// no test can time: the worker's copies and renames go through sak::no_follow, and its source has
// no Qt copy or rename, which would follow such a link.
void UserProfileRestoreWorkerTests::restoreCopiesWithNoLinkFollowingCall() {
    const QString source = QFINDTESTDATA("../../src/core/user_profile_restore_worker.cpp");
    QVERIFY2(!source.isEmpty(), "cannot find the worker's source from the test's");
    const QStringList calls = sak::test::linkFollowingFileCalls(source);
    QVERIFY2(calls.isEmpty(), qPrintable(calls.join(QLatin1Char('\n'))));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::unselectedMappingSkipped() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("SkippedUser"),
                     {QStringLiteral("Documents/file.txt")});

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             14,
                             1);
    auto manifest = buildManifest(QStringLiteral("SkippedUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("SkippedUser"));
    mapping.selected = false;  // NOT selected

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // Destination file should NOT exist.
    const QString destFile = destDir.path() + "/Users/SkippedUser/Documents/file.txt";
    QVERIFY2(!QFile::exists(destFile), "Unselected mapping should not be restored");
    // The unselected user is skipped by `continue` BEFORE the only mkpath, so not even the
    // profile root appears -- and the summary counts it as neither restored nor skipped.
    QVERIFY(!QDir(destDir.path() + "/Users").exists());
    QCOMPARE(completeSpy.first().at(1).toString(),
             QStringLiteral("Restore complete!\nFiles restored: 0\nFiles skipped: 0\nErrors: "
                            "0\nTotal size: 0 B"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::sourceUserNotInManifest() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    writeFile(backupDir.path() + "/manifest.json", "{}");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    // Manifest has "Alice", mapping asks for "Bob".
    auto folder = makeFolder(
        sak::FolderType::Documents, QStringLiteral("Documents"), QStringLiteral("Documents"), 0, 0);
    auto manifest = buildManifest(QStringLiteral("Alice"), {folder});
    auto mapping = makeMapping(QStringLiteral("Bob"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QSignalSpy logSpy(&worker, &sak::UserProfileRestoreWorker::logMessage);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    // Fail closed (R3-02): a requested user absent from the manifest is a real
    // failure to restore, so the overall result must be reported as failure --
    // not the previous fail-open "success" that hid an incomplete restore.
    QCOMPARE(completeSpy.first().at(0).toBool(), false);

    // Check that a warning was logged about the missing user.
    const bool foundWarning = std::ranges::any_of(logSpy, [](const auto& args) {
        // The exact message names the MISSING user; a contains() on the prefix would pass even
        // if the warning pointed at the wrong (or an empty) user name.
        return args.at(0).toString() == QStringLiteral("Source user not found in manifest: Bob") &&
               args.at(1).toBool();
    });
    QVERIFY2(foundWarning, "Expected warning about source user not in manifest");
    // The failure is COUNTED, so the summary reports the error rather than a clean zero-file run.
    QCOMPARE(completeSpy.first().at(1).toString(),
             QStringLiteral("Restore finished, but not everything was restored.\nFiles restored: "
                            "0\nFiles skipped: 0\nErrors: 1\nTotal size: 0 B"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::multipleFoldersRestored() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("MultiUser"),
                     {QStringLiteral("Documents/doc.txt"),
                      QStringLiteral("Desktop/shortcut.txt"),
                      QStringLiteral("Pictures/photo.jpg")});

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    QVector<sak::FolderSelection> folders;
    folders.append(makeFolder(sak::FolderType::Documents,
                              QStringLiteral("Documents"),
                              QStringLiteral("Documents"),
                              14,
                              1));
    folders.append(makeFolder(
        sak::FolderType::Desktop, QStringLiteral("Desktop"), QStringLiteral("Desktop"), 14, 1));
    folders.append(makeFolder(
        sak::FolderType::Pictures, QStringLiteral("Pictures"), QStringLiteral("Pictures"), 14, 1));

    auto manifest = buildManifest(QStringLiteral("MultiUser"), folders);
    auto mapping = makeMapping(QStringLiteral("MultiUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // All three files should be present at the destination.
    const QString base = destDir.path() + "/Users/MultiUser/";
    // Each of the three files is copied verbatim; existence alone would pass on empty files or
    // on content copied into the wrong folder.
    for (const QString& rel : {QStringLiteral("Documents/doc.txt"),
                               QStringLiteral("Desktop/shortcut.txt"),
                               QStringLiteral("Pictures/photo.jpg")}) {
        QFile restored(base + rel);
        QVERIFY2(restored.open(QIODevice::ReadOnly), qPrintable(rel));
        QCOMPARE(restored.readAll(), QByteArray("backup-content"));
    }
    QCOMPARE(completeSpy.first().at(1).toString(),
             QStringLiteral("Restore complete!\nFiles restored: 3\nFiles skipped: 0\nErrors: "
                            "0\nTotal size: 42 B"));
}

// ===========================================================================
// Tests - Conflict resolution
// ===========================================================================

void UserProfileRestoreWorkerTests::conflictSkipDuplicate() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("CUser"),
                     {QStringLiteral("Documents/existing.txt")},
                     "from-backup");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    // Pre-populate destination with an existing file.
    const QString destFile = destDir.path() + "/Users/CUser/Documents/existing.txt";
    QVERIFY(writeFile(destFile, "original-content"));

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             11,
                             1);
    auto manifest = buildManifest(QStringLiteral("CUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("CUser"));
    // File-level conflict resolution applies when merging INTO an existing profile; "Create New
    // User" now (correctly) refuses a name whose profile directory already exists.
    mapping.mode = sak::MergeMode::MergeIntoDestination;

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // File should be unchanged (original content, not backup content).
    QFile f(destFile);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), QByteArray("original-content"));
    // The skip is COUNTED as a skip, not silently dropped from both tallies.
    QCOMPARE(completeSpy.first().at(1).toString(),
             QStringLiteral("Restore complete!\nFiles restored: 0\nFiles skipped: 1\nErrors: "
                            "0\nTotal size: 0 B"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::conflictRenameWithSuffix() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("RUser"),
                     {QStringLiteral("Documents/report.txt")},
                     "backup-version");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    const QString destBase = destDir.path() + "/Users/RUser/Documents/";
    QVERIFY(writeFile(destBase + "report.txt", "existing-version"));

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             14,
                             1);
    auto manifest = buildManifest(QStringLiteral("RUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("RUser"));
    mapping.mode = sak::MergeMode::MergeIntoDestination;

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::RenameWithSuffix,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // Original should be untouched.
    QFile orig(destBase + "report.txt");
    QVERIFY(orig.open(QIODevice::ReadOnly));
    QCOMPARE(orig.readAll(), QByteArray("existing-version"));

    // Backup copy should exist with _backup1 suffix.
    const QString renamed = destBase + "report_backup1.txt";
    QVERIFY2(QFile::exists(renamed), qPrintable("Expected: " + renamed));
    QFile renamedFile(renamed);
    QVERIFY(renamedFile.open(QIODevice::ReadOnly));
    QCOMPARE(renamedFile.readAll(), QByteArray("backup-version"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::conflictKeepNewer() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("NUser"),
                     {QStringLiteral("Documents/data.txt")},
                     "newer-from-backup");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    const QString destFile = destDir.path() + "/Users/NUser/Documents/data.txt";
    QVERIFY(writeFile(destFile, "old-dest"));

    QFile df(destFile);
    QVERIFY(df.open(QIODevice::ReadWrite));
    df.close();
    // Backdate the destination so the backup copy is unambiguously newer. (A QFileInfo
    // and a "30 days ago" QDateTime used to be built here and never read; the SetFileTime
    // call below is what actually decides this test.)
    {
        HANDLE hFile = CreateFileW(reinterpret_cast<LPCWSTR>(destFile.utf16()),
                                   FILE_WRITE_ATTRIBUTES,
                                   FILE_SHARE_READ,
                                   nullptr,
                                   OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            FILETIME ft;
            SYSTEMTIME st = {2020, 1, 0, 1, 0, 0, 0, 0};
            SystemTimeToFileTime(&st, &ft);
            SetFileTime(hFile, nullptr, nullptr, &ft);
            CloseHandle(hFile);
        }
    }

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             17,
                             1);
    auto manifest = buildManifest(QStringLiteral("NUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("NUser"));
    mapping.mode = sak::MergeMode::MergeIntoDestination;

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::KeepNewer,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    QFile result(destFile);
    QVERIFY(result.open(QIODevice::ReadOnly));
    QCOMPARE(result.readAll(), QByteArray("newer-from-backup"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::conflictKeepLarger() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    // Backup has a LARGE file.
    createBackupTree(backupDir,
                     QStringLiteral("LUser"),
                     {QStringLiteral("Documents/big.dat")},
                     QByteArray(5000, 'X'));

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    // Dest has a SMALL file.
    const QString destFile = destDir.path() + "/Users/LUser/Documents/big.dat";
    QVERIFY(writeFile(destFile, "tiny"));

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             5000,
                             1);
    auto manifest = buildManifest(QStringLiteral("LUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("LUser"));
    mapping.mode = sak::MergeMode::MergeIntoDestination;

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::KeepLarger,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // Larger backup file should have replaced the tiny dest.
    QFile result(destFile);
    QVERIFY(result.open(QIODevice::ReadOnly));
    QByteArray data = result.readAll();
    QCOMPARE(data.size(), 5000);
    QCOMPARE(data, QByteArray(5000, 'X'));
}

// ---------------------------------------------------------------------------

// The two modes used to run the same code. The same existing file under the same conflict rule must
// come out differently: Merge keeps it because the rule says so, Replace overwrites it regardless.
void UserProfileRestoreWorkerTests::replaceDestinationOverwritesWhereMergeFollowsTheRule() {
    for (const sak::MergeMode mode :
         {sak::MergeMode::MergeIntoDestination, sak::MergeMode::ReplaceDestination}) {
        QTemporaryDir backupDir;
        QVERIFY(backupDir.isValid());
        createBackupTree(backupDir,
                         QStringLiteral("MUser"),
                         {QStringLiteral("Documents/notes.txt")},
                         "from-backup");

        QTemporaryDir destDir;
        QVERIFY(destDir.isValid());
        qputenv("SystemDrive", destDir.path().toLocal8Bit());
        const QString destFile = destDir.path() + "/Users/MUser/Documents/notes.txt";
        QVERIFY(writeFile(destFile, "already-there"));

        auto folder = makeFolder(sak::FolderType::Documents,
                                 QStringLiteral("Documents"),
                                 QStringLiteral("Documents"),
                                 11,
                                 1);
        auto manifest = buildManifest(QStringLiteral("MUser"), {folder});
        auto mapping = makeMapping(QStringLiteral("MUser"));
        mapping.mode = mode;

        sak::UserProfileRestoreWorker worker;
        QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
        QVERIFY(completeSpy.isValid());
        worker.startRestore(backupDir.path(),
                            manifest,
                            {mapping},
                            {sak::ConflictResolution::SkipDuplicate,
                             sak::PermissionMode::PreserveOriginal,
                             false,
                             false,
                             {}});
        QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
        QCOMPARE(completeSpy.first().at(0).toBool(), true);

        QFile result(destFile);
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(),
                 mode == sak::MergeMode::ReplaceDestination ? QByteArray("from-backup")
                                                            : QByteArray("already-there"));
    }
}

// "Replace" must not read as "wipe". A file the backup does not have is the destination's own.
void UserProfileRestoreWorkerTests::replaceDestinationLeavesOtherFilesAlone() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("RPUser"),
                     {QStringLiteral("Documents/notes.txt")},
                     "from-backup");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());
    const QString other = destDir.path() + "/Users/RPUser/Documents/only-here.txt";
    QVERIFY(writeFile(other, "not in the backup"));

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             11,
                             1);
    auto manifest = buildManifest(QStringLiteral("RPUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("RPUser"));
    mapping.mode = sak::MergeMode::ReplaceDestination;

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());
    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    QFile survivor(other);
    QVERIFY(survivor.open(QIODevice::ReadOnly));
    QCOMPARE(survivor.readAll(), QByteArray("not in the backup"));
}

// ===========================================================================
// Tests - Cancellation
// ===========================================================================

void UserProfileRestoreWorkerTests::cancelBeforeRestoreEmitsCancel() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    writeFile(backupDir.path() + "/manifest.json", "{}");

    // Create many files to increase the chance cancellation takes effect.
    const QString username = QStringLiteral("CancelUser");
    for (int i = 0; i < 100; ++i) {
        writeFile(backupDir.path() + "/" + username + "/Documents/file" + QString::number(i) +
                      ".txt",
                  QByteArray(1024, 'A'));
    }

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             102'400,
                             100);
    auto manifest = buildManifest(username, {folder});
    auto mapping = makeMapping(username);

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QSignalSpy logSpy(&worker, &sak::UserProfileRestoreWorker::logMessage);
    QSignalSpy progressSpy(&worker, &sak::UserProfileRestoreWorker::overallProgress);
    QVERIFY(completeSpy.isValid());
    QVERIFY(logSpy.isValid());
    QVERIFY(progressSpy.isValid());
    QObject::connect(
        &worker,
        &sak::UserProfileRestoreWorker::statusUpdate,
        &worker,
        [&worker](const QString&, const QString&) { worker.cancel(); },
        Qt::DirectConnection);

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);

    // Join before touching logSpy. QSignalSpy connects with Qt::DirectConnection, so the worker
    // thread appends to the spy's list itself, and in Qt 6.5.3 that append is not locked (the
    // mutex only arrives in 6.10.3). Observing restoreComplete is a logical ordering, not a
    // synchronization edge; wait() is one, and it also pins that a canceled run terminates.
    QVERIFY2(worker.wait(kRestoreFinishWaitMs), "restore worker did not finish after cancel");

    // The "EmitsCancel" half of the name: exact text plus non-warning severity proves cancel()
    // announced an informational status line rather than an error.
    QVERIFY2(cancellationWasAnnounced(logSpy), "cancel() did not announce the cancellation");

    // Fail closed: the direct status callback sets cancellation before the first file copy, so
    // this is deterministic on every host instead of racing an immediate caller-thread cancel.
    QCOMPARE(completeSpy.first().at(0).toBool(), false);
    QVERIFY(!completeSpy.first().at(1).toString().isEmpty());
    QVERIFY(!progressSpy.isEmpty());
    QVERIFY(progressNeverCompleted(progressSpy));
}

// ===========================================================================
// Tests - Signals
// ===========================================================================

void UserProfileRestoreWorkerTests::overallProgress_reportsExactMonotonicBytes() {
    constexpr int kFileCount = 101;
    constexpr int kFileBytes = 7;
    QTemporaryDir backupDir;
    QTemporaryDir destDir;
    QVERIFY(backupDir.isValid());
    QVERIFY(destDir.isValid());

    QStringList relativePaths;
    relativePaths.reserve(kFileCount);
    for (int index = 0; index < kFileCount; ++index) {
        relativePaths.append(QStringLiteral("Documents/progress-%1.bin").arg(index));
    }
    createBackupTree(
        backupDir, QStringLiteral("ProgressUser"), relativePaths, QByteArray(kFileBytes, 'P'));
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    const auto folder = makeFolder(sak::FolderType::Documents,
                                   QStringLiteral("Documents"),
                                   QStringLiteral("Documents"),
                                   kFileCount * kFileBytes,
                                   kFileCount);
    const auto manifest = buildManifest(QStringLiteral("ProgressUser"), {folder});
    const auto mapping = makeMapping(QStringLiteral("ProgressUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QSignalSpy progressSpy(&worker, &sak::UserProfileRestoreWorker::overallProgress);
    QVERIFY(completeSpy.isValid());
    QVERIFY(progressSpy.isValid());
    QVERIFY(worker.startRestore(backupDir.path(),
                                manifest,
                                {mapping},
                                {sak::ConflictResolution::SkipDuplicate,
                                 sak::PermissionMode::PreserveOriginal,
                                 false,
                                 false,
                                 {}}));
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QVERIFY2(worker.wait(kRestoreFinishWaitMs), "restore progress worker did not finish");
    QVERIFY(completeSpy.first().at(0).toBool());

    QVERIFY(progressSpy.count() >= 3);
    QCOMPARE(progressSpy.first().at(0).toInt(), 0);
    QCOMPARE(progressSpy.first().at(1).toInt(), 1);
    QCOMPARE(progressSpy.first().at(2).toLongLong(), 0);
    QCOMPARE(progressSpy.first().at(3).toLongLong(), qint64(kFileCount * kFileBytes));

    qint64 previousBytes = -1;
    int previousPercent = -1;
    bool sawThrottledUpdate = false;
    for (const auto& event : progressSpy) {
        const qint64 bytes = event.at(2).toLongLong();
        QVERIFY(bytes >= previousBytes);
        const auto state = sak::userProfileProgressState(
            event.at(0).toInt(), event.at(1).toInt(), bytes, event.at(3).toLongLong());
        QVERIFY(state.value >= previousPercent);
        previousBytes = bytes;
        previousPercent = state.value;
        if (event.at(0).toInt() == 0 && bytes == qint64(100 * kFileBytes)) {
            sawThrottledUpdate = true;
        }
    }
    QVERIFY(sawThrottledUpdate);
    const auto final = progressSpy.last();
    QCOMPARE(final.at(0).toInt(), 1);
    QCOMPARE(final.at(1).toInt(), 1);
    QCOMPARE(final.at(2).toLongLong(), qint64(kFileCount * kFileBytes));
    QCOMPARE(final.at(3).toLongLong(), qint64(kFileCount * kFileBytes));
}

void UserProfileRestoreWorkerTests::restoreCompleteSignalEmitted() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(
        backupDir, QStringLiteral("SigUser"), {QStringLiteral("Documents/sig.txt")}, "signal-test");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             11,
                             1);
    auto manifest = buildManifest(QStringLiteral("SigUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("SigUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QSignalSpy statusSpy(&worker, &sak::UserProfileRestoreWorker::statusUpdate);
    QVERIFY(completeSpy.isValid());
    QVERIFY(statusSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.count(), 1);

    auto args = completeSpy.first();
    QCOMPARE(args.at(0).toBool(), true);

    // The summary carries the run's real counters, not just "some text": exactly the one
    // planted file was restored, and nothing was skipped or errored. A non-empty check
    // alone passed even when the counters were wrong.
    const QString summary = args.at(1).toString();
    QCOMPARE(summary,
             QStringLiteral("Restore complete!\nFiles restored: 1\nFiles skipped: 0\nErrors: "
                            "0\nTotal size: 11 B"));

    // statusUpdate is emitted exactly twice -- once at the start and once at the end -- and
    // each carries the user it is reporting on. ">= 1" could not catch a lost final update
    // (the one that tells the UI the run is over) or a status attributed to the wrong user.
    QCOMPARE(statusSpy.count(), 2);
    QCOMPARE(statusSpy.at(0).at(0).toString(), QStringLiteral("SigUser"));
    QCOMPARE(statusSpy.at(0).at(1).toString(), QStringLiteral("Starting restore..."));
    QCOMPARE(statusSpy.at(1).at(0).toString(), QStringLiteral("SigUser"));
}

// ---------------------------------------------------------------------------

void UserProfileRestoreWorkerTests::logMessageSignalEmitted() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(
        backupDir, QStringLiteral("LogUser"), {QStringLiteral("Documents/log.txt")}, "log-test");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(
        sak::FolderType::Documents, QStringLiteral("Documents"), QStringLiteral("Documents"), 8, 1);
    auto manifest = buildManifest(QStringLiteral("LogUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("LogUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QSignalSpy logSpy(&worker, &sak::UserProfileRestoreWorker::logMessage);
    QVERIFY(completeSpy.isValid());
    QVERIFY(logSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);

    // Several log messages should have been emitted:
    // "=== Restore Started ===", "Backup: ...", "Users to restore: 1",
    // "Backup validation passed", "Calculating total size...", etc.
    // This single-user, single-file run emits an exact, fixed number of log lines; a floor
    // cannot notice log messages disappearing while five remain.
    QCOMPARE(logSpy.count(), 10);
    // The first line is the banner, emitted as an informational (non-warning) message.
    QCOMPARE(logSpy.at(0).at(0).toString(), QStringLiteral("=== Restore Started ==="));
    QCOMPARE(logSpy.at(0).at(1).toBool(), false);

    // Check for "Restore Started" message.
    const bool foundStart = std::ranges::any_of(logSpy, [](const auto& args) {
        return args.at(0).toString().contains(QStringLiteral("Restore Started"));
    });
    QVERIFY2(foundStart, "Expected '=== Restore Started ===' log message");
}

// ===========================================================================

// ===========================================================================
// Tests -- B7-01 lifetime
// ===========================================================================

// isRunning() now reflects QThread state (true the instant start() returns), so
// destroying a worker right after startRestore() -- with NO prior wait() -- cancels
// and joins the live thread instead of aborting with "QThread: Destroyed while
// thread is still running" (the old late-set member flag left that window open).
void UserProfileRestoreWorkerTests::startThenImmediateDestroyIsSafe() {
    for (int i = 0; i < 5; ++i) {
        QTemporaryDir backupDir;
        QVERIFY(backupDir.isValid());
        const QString username = QStringLiteral("DestroyUser");
        for (int f = 0; f < 40; ++f) {
            writeFile(backupDir.path() + "/" + username + "/Documents/f" + QString::number(f) +
                          ".txt",
                      QByteArray(4096, 'Z'));
        }
        writeFile(backupDir.path() + "/manifest.json", "{}");

        QTemporaryDir destDir;
        QVERIFY(destDir.isValid());
        qputenv("SystemDrive", destDir.path().toLocal8Bit());

        auto folder = makeFolder(sak::FolderType::Documents,
                                 QStringLiteral("Documents"),
                                 QStringLiteral("Documents"),
                                 40 * 4096,
                                 40);
        auto manifest = buildManifest(username, {folder});
        auto mapping = makeMapping(username);

        sak::UserProfileRestoreWorker worker;
        worker.startRestore(backupDir.path(),
                            manifest,
                            {mapping},
                            {sak::ConflictResolution::SkipDuplicate,
                             sak::PermissionMode::PreserveOriginal,
                             false,
                             false,
                             {}});
        // worker destructs here at end of scope, WITHOUT a prior wait(): must not abort.
    }
    // Reaching this line IS the assertion. A regressed lifetime does not return a wrong
    // value, it kills the process inside the loop above: QThread's destructor calls
    // qFatal("QThread: Destroyed while thread is still running"), which aborts before any
    // QCOMPARE could run. There is no observable to compare.
    QVERIFY(true);
}

// ===========================================================================
// B7-10: replacing an existing file must move the original aside by RENAME and
// only remove it once the replacement is swapped in -- so no failure loses the
// destination -- and the success path must leave no .sakold.tmp/.sakrestore.tmp
// artifacts behind (with create_backup, a .sakbak recovery copy is kept).
// ===========================================================================

void UserProfileRestoreWorkerTests::overwriteRestoreLeavesNoTempArtifacts() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("OUser"),
                     {QStringLiteral("Documents/data.txt")},
                     QByteArray(5000, 'X'));  // large -> KeepLarger replaces the small dest

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    const QString destBase = destDir.path() + "/Users/OUser/Documents/";
    QVERIFY(writeFile(destBase + "data.txt", "tiny"));  // small existing file

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             5000,
                             1);
    auto manifest = buildManifest(QStringLiteral("OUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("OUser"));
    mapping.mode = sak::MergeMode::MergeIntoDestination;

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    // create_backup = true (4th field) so the original is preserved to .sakbak.
    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::KeepLarger,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         true,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // The larger backup replaced the small original.
    QFile result(destBase + "data.txt");
    QVERIFY(result.open(QIODevice::ReadOnly));
    // Size alone would pass on 5000 bytes of the WRONG content (or a zero-filled file); the
    // replace path copies the backup payload verbatim.
    const QByteArray probeData = result.readAll();
    QCOMPARE(probeData.size(), 5000);
    QCOMPARE(probeData, QByteArray(5000, 'X'));

    // No swap temporaries left behind. The real staging/rename temp is
    // "data.txt.sak-<tag>-<random-hex>.tmp" (makeRestoreTempPath), so the two fixed names the
    // code never produces asserted nothing; scan for any surviving match of the real pattern.
    const QStringList swapLeftovers =
        QDir(destBase).entryList({QStringLiteral("data.txt.sak-*.tmp")}, QDir::Files);
    QVERIFY2(swapLeftovers.isEmpty(), qPrintable(swapLeftovers.join(QLatin1Char(','))));

    // The pre-overwrite original was preserved to a recovery copy (holds "tiny").
    QFile recovery(destBase + "data.txt.sakbak");
    QVERIFY(recovery.open(QIODevice::ReadOnly));
    QCOMPARE(recovery.readAll(), QByteArray("tiny"));
}

// ===========================================================================
// The staging names of a replace come from the operating system's random generator. This plays
// the attacker who knows the state of the process's shared seeded generator: a copy of it gives
// the next names it would make, and a folder waits at each one. A restore that took its names
// from that generator would meet a folder at its staging path and fail.
// ===========================================================================
void UserProfileRestoreWorkerTests::restoreStagingNamesCannotBePredicted() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("PUser"),
                     {QStringLiteral("Documents/data.txt")},
                     QByteArray(5000, 'X'));

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    const QString destBase = destDir.path() + "/Users/PUser/Documents/";
    QVERIFY(writeFile(destBase + "data.txt", "tiny"));

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             5000,
                             1);
    auto manifest = buildManifest(QStringLiteral("PUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("PUser"));
    mapping.mode = sak::MergeMode::MergeIntoDestination;

    // Two copies one 32-bit step apart: a name takes two steps, and anything else in the process
    // may have taken an odd number of them first.
    constexpr int kPredictedNames = 64;
    constexpr int kHex = 16;
    QRandomGenerator even(*QRandomGenerator::global());
    QRandomGenerator odd(even);
    odd.generate();
    const QDir dest(destBase);
    for (int i = 0; i < kPredictedNames; ++i) {
        for (const quint64 token : {even.generate64(), odd.generate64()}) {
            for (const auto* tag : {"restore", "old"}) {
                QVERIFY(dest.mkdir(QStringLiteral("data.txt.sak-%1-%2.tmp")
                                       .arg(QLatin1String(tag), QString::number(token, kHex))));
            }
        }
    }

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());
    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::KeepLarger,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         true,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    QFile result(destBase + "data.txt");
    QVERIFY(result.open(QIODevice::ReadOnly));
    QCOMPARE(result.readAll(), QByteArray(5000, 'X'));
}

// ===========================================================================
// R3-15: an unknown/out-of-range merge mode must fail closed (no silent success
// with an unset destination). resolveDestinationProfilePath now returns false for
// it, restoreUser fails, and the overall result is failure.
// ===========================================================================
void UserProfileRestoreWorkerTests::unknownMergeModeFailsClosed() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(
        backupDir, QStringLiteral("UmmUser"), {QStringLiteral("Documents/file.txt")}, "content");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(
        sak::FolderType::Documents, QStringLiteral("Documents"), QStringLiteral("Documents"), 7, 1);
    auto manifest = buildManifest(QStringLiteral("UmmUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("UmmUser"));
    mapping.mode = static_cast<sak::MergeMode>(999);  // out of range

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), false);

    // Closed BEFORE anything was touched: the mode is rejected in
    // resolveDestinationProfilePath, which runs before the profile directory is created,
    // so no destination tree exists at all. A failure reported after a half-built profile
    // would satisfy the flag check above but not this one.
    QVERIFY(!QDir(destDir.path() + "/Users/UmmUser").exists());
}

// ===========================================================================
// R3-02: a selected folder whose source directory is absent is a real failure
// and must be counted -> overall result is failure (not fail-open success).
// ===========================================================================
void UserProfileRestoreWorkerTests::missingFolderSourceFailsClosed() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    // Only a manifest is written; the "Documents" source folder is never created.
    writeFile(backupDir.path() + "/manifest.json", "{}");
    QDir().mkpath(backupDir.path() + "/MfsUser");  // user dir exists, folder does not

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(
        sak::FolderType::Documents, QStringLiteral("Documents"), QStringLiteral("Documents"), 0, 0);
    auto manifest = buildManifest(QStringLiteral("MfsUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("MfsUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QSignalSpy logSpy(&worker, &sak::UserProfileRestoreWorker::logMessage);
    QVERIFY(completeSpy.isValid());
    QVERIFY(logSpy.isValid());

    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         false,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), false);

    // ...and it failed for THIS reason: the missing source folder is reported as a
    // warning, and the destination folder is never created (restoreFolder bails before
    // its mkpath). Without these, any unrelated failure would satisfy the flag check.
    const bool reported = std::ranges::any_of(logSpy, [&backupDir](const auto& args) {
        // "naming the missing source folder" is the claim -- so assert the NAME, not just the
        // prefix. The path is the manifest-composed source, built by buildSafePath.
        return args.at(0).toString() ==
                   QStringLiteral("Source folder does not exist: ") +
                       QDir(backupDir.path()).filePath(QStringLiteral("MfsUser/Documents")) &&
               args.at(1).toBool();
    });
    QVERIFY2(reported, "Expected a warning naming the missing source folder");
    QVERIFY(!QDir(destDir.path() + "/Users/MfsUser/Documents").exists());
    // Counted as an error, so the summary reports it rather than a clean empty run.
    QCOMPARE(completeSpy.first().at(1).toString(),
             QStringLiteral("Restore finished, but not everything was restored.\nFiles restored: "
                            "0\nFiles skipped: 0\nErrors: 1\nTotal size: 0 B"));
}

// ===========================================================================
// R3-03/R3-09: with verify enabled, a correctly copied file (content matches the
// source) must still verify as success -- the content-hash check must not
// false-fail a good restore.
// ===========================================================================
void UserProfileRestoreWorkerTests::verifyGoodCopySucceeds() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    createBackupTree(backupDir,
                     QStringLiteral("VUser"),
                     {QStringLiteral("Documents/verify.txt")},
                     "verify-this-content");

    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());

    auto folder = makeFolder(sak::FolderType::Documents,
                             QStringLiteral("Documents"),
                             QStringLiteral("Documents"),
                             19,
                             1);
    auto manifest = buildManifest(QStringLiteral("VUser"), {folder});
    auto mapping = makeMapping(QStringLiteral("VUser"));

    sak::UserProfileRestoreWorker worker;
    QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
    QVERIFY(completeSpy.isValid());

    // verify = true (3rd field): the post-copy SHA-256 must match the source.
    worker.startRestore(backupDir.path(),
                        manifest,
                        {mapping},
                        {sak::ConflictResolution::SkipDuplicate,
                         sak::PermissionMode::PreserveOriginal,
                         true,
                         false,
                         {}});

    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, kRestoreFinishWaitMs);
    QCOMPARE(completeSpy.first().at(0).toBool(), true);

    // Verification passing is only meaningful if the bytes are actually there: assert the
    // content, not just existence (an empty file exists too).
    const QString destFile = destDir.path() + "/Users/VUser/Documents/verify.txt";
    QVERIFY2(QFile::exists(destFile), qPrintable("Missing: " + destFile));
    QFile restored(destFile);
    QVERIFY(restored.open(QIODevice::ReadOnly));
    QCOMPARE(restored.readAll(), QByteArray("verify-this-content"));
}

// ===========================================================================
// Tests - AppData source filtering (honoring the restore AppData page)
// ===========================================================================

namespace {
sak::AppDataSourceInfo makeSource(const QString& relPath, bool selected) {
    sak::AppDataSourceInfo s;
    s.relative_path = relPath;
    s.selected = selected;
    return s;
}
}  // namespace

void UserProfileRestoreWorkerTests::appDataEmptySourcesNeverExcludes() {
    using RW = sak::UserProfileRestoreWorker;
    // No selection forwarded (legacy backup / page never shown) restores everything.
    QVERIFY(!RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/Chrome"), {}));
}

void UserProfileRestoreWorkerTests::appDataUncheckedSourceExcludesSubtree() {
    using RW = sak::UserProfileRestoreWorker;
    QVector<sak::AppDataSourceInfo> sources{
        makeSource(QStringLiteral("AppData/Local/Google/Chrome"), false)};
    // The source root and everything beneath it are excluded; separators and case
    // are normalized.
    QVERIFY(RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/Chrome"), sources));
    QVERIFY(RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/Chrome/User Data/x"),
                                      sources));
    QVERIFY(RW::isAppDataPathExcluded(QStringLiteral("appdata\\local\\google\\chrome\\Default"),
                                      sources));
}

void UserProfileRestoreWorkerTests::appDataCheckedSourceNotExcluded() {
    using RW = sak::UserProfileRestoreWorker;
    QVector<sak::AppDataSourceInfo> sources{
        makeSource(QStringLiteral("AppData/Local/Google/Chrome"), true)};
    QVERIFY(!RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/Chrome/User Data"),
                                       sources));
}

void UserProfileRestoreWorkerTests::appDataLongestPrefixWins() {
    using RW = sak::UserProfileRestoreWorker;
    // A checked child under an unchecked parent path: the most specific (longest)
    // matching source decides, so the child is restored.
    QVector<sak::AppDataSourceInfo> sources{
        makeSource(QStringLiteral("AppData/Local/Google"), false),
        makeSource(QStringLiteral("AppData/Local/Google/Chrome"), true)};
    QVERIFY(RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/Earth"), sources));
    QVERIFY(
        !RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/Chrome/Default"), sources));
}

void UserProfileRestoreWorkerTests::appDataUnrelatedPathNotExcluded() {
    using RW = sak::UserProfileRestoreWorker;
    QVector<sak::AppDataSourceInfo> sources{
        makeSource(QStringLiteral("AppData/Local/Google/Chrome"), false)};
    // A path that only shares a partial segment name must NOT be excluded (segment
    // aware: "Chrome" != "ChromeBeta").
    QVERIFY(!RW::isAppDataPathExcluded(QStringLiteral("AppData/Local/Google/ChromeBeta"), sources));
    QVERIFY(!RW::isAppDataPathExcluded(QStringLiteral("Documents/report.docx"), sources));
}

void UserProfileRestoreWorkerTests::system32NetshResolvesUnderSystemRoot() {
    using RW = sak::UserProfileRestoreWorker;
    const QByteArray saved = qgetenv("SystemRoot");
    qputenv("SystemRoot", QByteArrayLiteral("C:\\Windows"));
    const QString netsh = RW::resolveSystem32Netsh();
    if (saved.isEmpty()) {
        qunsetenv("SystemRoot");
    } else {
        qputenv("SystemRoot", saved);
    }
    // Fully qualified under System32 (no bare "netsh.exe" search-order exposure).
    const QString normalized = QDir::fromNativeSeparators(netsh).toLower();
    // The env var was set to exactly "C:\Windows" above, so the WHOLE resolved path is
    // deterministic; endsWith() would also accept a path rooted somewhere else entirely.
    QCOMPARE(normalized, QStringLiteral("c:/windows/system32/netsh.exe"));
}

void UserProfileRestoreWorkerTests::system32NetshEmptyWhenNoSystemRoot() {
    using RW = sak::UserProfileRestoreWorker;
    const QByteArray saved = qgetenv("SystemRoot");
    qunsetenv("SystemRoot");
    const QString netsh = RW::resolveSystem32Netsh();
    if (!saved.isEmpty()) {
        qputenv("SystemRoot", saved);
    }
    // Fail closed: no guessed path when %SystemRoot% is unavailable.
    QVERIFY(netsh.isEmpty());
}


// A static Ethernet setting as a backup records one.
sak::EthernetConfigInfo staticTestNic() {
    sak::EthernetConfigInfo nic;
    nic.adapter_name = QStringLiteral("SakTestNic");
    nic.dhcp_enabled = false;
    nic.ip_address = QStringLiteral("10.0.2.15");
    nic.subnet_mask = QStringLiteral("255.255.255.0");
    nic.default_gateway = QStringLiteral("10.0.2.2");
    nic.selected = true;
    return nic;
}

// What netsh answers: success, or its own words on standard output with exit code 1.
sak::ProcessResult netshAnswer(bool works) {
    sak::ProcessResult result;
    result.exit_status = 0;
    result.exit_code = works ? 0 : 1;
    if (!works) {
        result.std_out = QStringLiteral("The object already exists.\r\n\r\n");
    }
    return result;
}

QString loggedLines(const QSignalSpy& log_spy) {
    QStringList lines;
    for (const auto& args : log_spy) {
        lines.append(args.at(0).toString());
    }
    return lines.join(QLatin1Char('\n'));
}

// Review 3: a restore that brought back every file read "Restore failed" for one netsh call. The
// summary counted that call as a file error ("Errors: 1") and the log left out what netsh said,
// which it writes to standard output. A network setting is now its own line in the summary, the
// worker says it ran to the end, and netsh's words reach the log.
void UserProfileRestoreWorkerTests::networkSettingsAreTheirOwnStep() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());
    writeFile(backupDir.path() + "/manifest.json", "{}");
    QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    qputenv("SystemDrive", destDir.path().toLocal8Bit());
    const sak::BackupManifest manifest = buildManifest(QStringLiteral("User1"), {});

    const sak::EthernetConfigInfo nic = staticTestNic();

    for (const bool netsh_works : {false, true}) {
        QMutex guard;
        QStringList launched;
        // No netsh runs: every launch is answered here.
        sak::ScopedProcessFaultInjector fake(
            [&guard, &launched, netsh_works](const QString& program, const QStringList& args)
                -> std::optional<sak::ProcessResult> {
                const QMutexLocker lock(&guard);
                launched.append(QFileInfo(program).fileName() + QLatin1Char(' ') +
                                args.join(QLatin1Char(' ')));
                return netshAnswer(netsh_works);
            });
        sak::UserProfileRestoreWorker worker;
        QSignalSpy completeSpy(&worker, &sak::UserProfileRestoreWorker::restoreComplete);
        QSignalSpy ranSpy(&worker, &sak::UserProfileRestoreWorker::restoreRanToEnd);
        QSignalSpy logSpy(&worker, &sak::UserProfileRestoreWorker::logMessage);
        QVERIFY(worker.startRestore(backupDir.path(),
                                    manifest,
                                    {},
                                    {sak::ConflictResolution::SkipDuplicate,
                                     sak::PermissionMode::PreserveOriginal,
                                     false,
                                     false,
                                     {}},
                                    {{}, {nic}, {}, {}}));
        QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 10'000);
        QVERIFY(worker.wait(kRestoreFinishWaitMs));
        {
            const QMutexLocker lock(&guard);
            QCOMPARE(launched.size(), 1);
            QVERIFY2(launched.first().startsWith(
                         QStringLiteral("netsh.exe interface ip set address")),
                     qPrintable(launched.first()));
        }
        const QString summary = completeSpy.first().at(1).toString();
        QCOMPARE(ranSpy.count(), 1);
        QCOMPARE(ranSpy.first().at(0).toInt(), 0);
        QVERIFY2(summary.contains(QStringLiteral("\nErrors: 0\n")), qPrintable(summary));
        if (netsh_works) {
            QCOMPARE(completeSpy.first().at(0).toBool(), true);
            QCOMPARE(ranSpy.first().at(1).toInt(), 0);
            QVERIFY2(summary.contains(QStringLiteral("Network settings applied: 1 of 1")),
                     qPrintable(summary));
            QVERIFY(!summary.contains(QStringLiteral("Not applied:")));
        } else {
            QCOMPARE(completeSpy.first().at(0).toBool(), false);
            QCOMPARE(ranSpy.first().at(1).toInt(), 1);
            QVERIFY2(summary.contains(QStringLiteral("Network settings applied: 0 of 1")),
                     qPrintable(summary));
            QVERIFY2(summary.contains(
                         QStringLiteral("Not applied: network settings for 'SakTestNic'")),
                     qPrintable(summary));
            const QString joined = loggedLines(logSpy);
            QVERIFY2(joined.contains(QStringLiteral("(exit code 1): The object already exists.")),
                     qPrintable(joined));
        }
    }
}

QTEST_MAIN(UserProfileRestoreWorkerTests)
#include "test_user_profile_restore_worker.moc"
