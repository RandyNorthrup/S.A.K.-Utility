// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_cleanup_worker.cpp
/// @brief Unit tests for CleanupWorker

#include "sak/advanced_uninstall_types.h"
#include "sak/cleanup_worker.h"
#include "sak/leftover_cleanup_item_guard.h"
#include "sak/process_runner.h"

#include "../support/shell_shortcut_fixture.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <windows.h>

#include <winioctl.h>

using namespace sak;
using sak::test::saveShellShortcut;

class TestCleanupWorker : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void construction_emptyItems();
    void construction_nonCopyable();
    void construction_isWorkerBase();
    void construction_withRecycleBin();
    void leftoverItem_type_values();
    void leftoverItem_riskLevel_values();

    // Recycle-fallback surfacing (B10-23)
    void permanentMode_deletesAndEmitsNoRecycleFallback();
    void permanentMode_deletesNestedFolderTree();
    void permanentMode_shortcutsAreFilesNotLinks();
    void deletionScreen_refusesEveryReparseLeafButNotAShortcut();
    void permanentMode_lockedFileFailsClosedWithReason();
    void verifiedDelete_rejectsTargetKindSwap();
    void verifiedDelete_unlinksJunctionOnly();
    void verifiedDelete_preservesHardLinkPeer();
    void requireRecoverable_neverPermanentlyDeletes();
    // R5 p8_appaction-3: recycle mode implies recoverable-only unless opted out
    void recycleMode_defaultsToRecoverableOnly();
    // R5-G23-7 invariant 3 "recycle means recycle" as an exhaustive property test
    void decideRecycle_recoverableModeNeverPermanentlyDeletes();

    // Cancellation is not success (B10-30)
    void cancelledBeforeStart_emitsCancelledNotComplete();

    // Anti-hijack: destructive CLI tools resolved by absolute System32 path (Codex-3)
    void systemToolPath_absoluteUnderSystemRootOrFailClosed();
    void systemTools_resolveThroughTheOsNotTheEnvironment();

    // Defense-in-depth: worker re-screens each item against the cleanup denylist (Codex-3)
    void deniedTargets_refusedWithoutDeletion();
    void itemCleanupRefusal_screensEachType();
    void anotherAccountsLeftoverWaitsForItsAccount();
    void anotherAccountsKeyIsJudgedAsItsOwnHkcuKey();

    // One identity-bound removal seam; every historical weaker fallback stays absent.
    void verifiedDelete_hasNoLegacyDispositionFallback();
    void verifiedDelete_hasNoByPathFileFallback();
    void verifiedDelete_hasNoByPathDirectoryFallback();
    void verifiedDelete_hasNoWritableRetryFallback();
    void verifiedDelete_hasNoRebootPathFallback();
    void verifiedDelete_requiresSameHandleIdentityAndType();
    void verifiedDelete_failureIsSurfacedToCallers();

    // Shared items: what another installed program still uses is kept, by name or by record.
    void sharedItems_installerFileKeptByWorker();
    void sharedItems_incompleteEvidenceKeepsEveryFile();
    void sharedItems_uninstallKeyInBatchIsTheProgramItself();
    // Record before every change: what cannot be journaled first is left in place.
    void journal_unopenableJournalLeavesEveryItem();
    void journal_recordsEachChangeBeforeIt();

private:
    // One row of the exhaustive recycle-decision property test. Nested inside the test class
    // because RecycleOutcome is private to CleanupWorker and only this class is its friend.
    struct RecycleDecisionRow {
        bool useRecycle{};
        bool requireRecov{};
        bool recoverAllowed{};
        bool redirectSafe{};
        bool recycleSucceeds{};
        CleanupWorker::RecycleOutcome outcome{};
        bool fallback{};
        int recoverCalls{};
        int redirectCalls{};
        int doRecycleCalls{};
        QByteArray tag;
    };
    // Which of the three probes decideRecycle is expected to have run for this row, and whether
    // the run escalated a failed recycle to a permanent delete.
    struct RecycleProbes {
        bool recover = false;
        bool redirect = false;
        bool recycle = false;
        bool escalated = false;
    };
    static RecycleProbes recycleProbesFor(const RecycleDecisionRow& row);
    static void verifyRecycleDecisionRow(const RecycleDecisionRow& row);
};

namespace {

class ScopedNativeHandle {
public:
    explicit ScopedNativeHandle(HANDLE handle) : m_handle(handle) {}
    ~ScopedNativeHandle() {
        if (m_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_handle);
        }
    }
    ScopedNativeHandle(const ScopedNativeHandle&) = delete;
    ScopedNativeHandle& operator=(const ScopedNativeHandle&) = delete;
    [[nodiscard]] bool valid() const { return m_handle != INVALID_HANDLE_VALUE; }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
};

QString readRepoSource(const QString& relative_path) {
    const QDir repo_root(QStringLiteral(SAK_REPO_ROOT));
    QFile file(repo_root.filePath(relative_path));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

bool writeTestFile(const QString& path, const QByteArray& contents = QByteArrayLiteral("payload")) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

ProcessResult createJunction(const QString& junction, const QString& target) {
    return runProcess(CleanupWorker::launchableSystemTool(QStringLiteral("cmd.exe")),
                      {QStringLiteral("/d"),
                       QStringLiteral("/c"),
                       QStringLiteral("mklink"),
                       QStringLiteral("/J"),
                       QDir::toNativeSeparators(junction),
                       QDir::toNativeSeparators(target)},
                      10'000);
}

// Evidence that nothing else installed uses anything: complete, and empty.
SharedItemEvidence nothingShared(const SharedEvidenceExclusions& /*exclusions*/,
                                 const std::atomic<bool>& /*stop*/) {
    SharedItemEvidence evidence;
    evidence.installer_records_complete = true;
    evidence.shared_dlls_complete = true;
    evidence.programs_complete = true;
    return evidence;
}

// A journal folder for this suite's runs (a worker refuses every change it cannot record first).
const QString& journalParent() {
    static QTemporaryDir dir;
    static const QString path = QFileInfo(dir.path()).canonicalFilePath();
    return path;
}

// Fixed evidence and a journal in the suite's own folder: a run here depends on nothing installed.
void prepareWorker(CleanupWorker& worker) {
    worker.setSharedEvidenceProvider(nothingShared);
    worker.setJournalFolder(journalParent());
}

// Run @p worker to its end and return the reasons it gave for each item it left in place.
QStringList runAndCollectErrors(CleanupWorker& worker) {
    QStringList reasons;
    QObject::connect(
        &worker,
        &CleanupWorker::itemCleanupError,
        &worker,
        [&reasons](const QString&, const QString& reason) { reasons.append(reason); },
        Qt::DirectConnection);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    worker.start();
    [&completeSpy] {
        QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 10'000);
    }();
    return reasons;
}

}  // namespace

void TestCleanupWorker::construction_emptyItems() {
    QVector<LeftoverItem> empty_items;
    CleanupWorker worker(empty_items, false);
    prepareWorker(worker);
    // The dynamic_cast to a compile-time base was a tautology; pin the observable construction
    // state: useRecycleBin=false means recoverable-only is OFF.
    QCOMPARE(worker.requireRecoverable(), false);
}

void TestCleanupWorker::construction_nonCopyable() {
    QVERIFY(!std::is_copy_constructible_v<CleanupWorker>);
    QVERIFY(!std::is_move_constructible_v<CleanupWorker>);
}

void TestCleanupWorker::construction_isWorkerBase() {
    QVector<LeftoverItem> empty_items;
    CleanupWorker worker(empty_items);
    prepareWorker(worker);
    // Single-arg ctor defaults useRecycleBin=false -> recoverable-only OFF. The cast was a
    // tautology.
    QCOMPARE(worker.requireRecoverable(), false);
}

void TestCleanupWorker::construction_withRecycleBin() {
    QVector<LeftoverItem> items;
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = QStringLiteral("C:\\test\\file.txt");
    items.append(item);

    CleanupWorker worker(items, true);
    prepareWorker(worker);
    // useRecycleBin=true turns recoverable-only ON; the cast asserted nothing about that path.
    QVERIFY(worker.requireRecoverable());
}

void TestCleanupWorker::leftoverItem_type_values() {
    QCOMPARE(static_cast<int>(LeftoverItem::Type::File), 0);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::Folder), 1);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::RegistryKey), 2);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::RegistryValue), 3);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::Service), 4);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::ScheduledTask), 5);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::FirewallRule), 6);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::StartupEntry), 7);
    QCOMPARE(static_cast<int>(LeftoverItem::Type::ShellExtension), 8);
}

void TestCleanupWorker::leftoverItem_riskLevel_values() {
    QCOMPARE(static_cast<int>(LeftoverItem::RiskLevel::Safe), 0);
    QCOMPARE(static_cast<int>(LeftoverItem::RiskLevel::Review), 1);
    QCOMPARE(static_cast<int>(LeftoverItem::RiskLevel::Risky), 2);
}

void TestCleanupWorker::permanentMode_deletesAndEmitsNoRecycleFallback() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Use the canonical (long-form) temp path: the worker's defense-in-depth denylist screen
    // refuses 8.3 short-name components (e.g. a CI "RUNNER~1" temp dir), and real scanned leftovers
    // are always long-form. Canonicalizing keeps the test representative of the production input.
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    QVERIFY(!base.isEmpty());
    const QString path = QDir(base).filePath("leftover.txt");
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
    }

    QVector<LeftoverItem> items;
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    items.append(item);

    CleanupWorker worker(items, /*useRecycleBin=*/false);
    prepareWorker(worker);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    QSignalSpy fallbackSpy(&worker, &CleanupWorker::recycleFallbackItems);

    worker.start();
    // QTRY, not completeSpy.wait(): the worker runs on its own QThread and QSignalSpy records
    // via DirectConnection, so a fast run can finish before the main thread reaches the wait --
    // wait() would then block for a second emission that never comes and fail a correct worker.
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 5000);

    QVERIFY(!QFile::exists(path));     // permanently deleted
    QCOMPARE(fallbackSpy.count(), 0);  // recycle-fallback signal only fires in recycle mode
    const auto args = completeSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 1);   // one succeeded
}

void TestCleanupWorker::permanentMode_deletesNestedFolderTree() {
    // Happy-path coverage for the handle-verified recursive folder delete: a nested tree with files
    // in subdirectories is fully removed (files deleted by handle, subdirs recursed, dirs removed).
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    // Canonical (long-form) base -- the worker's denylist screen refuses 8.3 short-name components.
    const QString tmpBase = QFileInfo(tmp.path()).canonicalFilePath();
    QVERIFY(!tmpBase.isEmpty());
    const QString root = QDir(tmpBase).filePath("AcmeLeftover");
    QDir().mkpath(QDir(root).filePath("sub/deeper"));
    const QStringList files = {QDir(root).filePath("a.txt"),
                               QDir(root).filePath("sub/b.txt"),
                               QDir(root).filePath("sub/deeper/c.txt")};
    for (const QString& f : files) {
        QFile fh(f);
        QVERIFY(fh.open(QIODevice::WriteOnly));
        fh.write("x");
        fh.close();
    }
    QVERIFY(QDir(root).exists());

    QVector<LeftoverItem> items;
    LeftoverItem item;
    item.type = LeftoverItem::Type::Folder;
    item.path = root;
    item.selected = true;
    items.append(item);

    CleanupWorker worker(items, /*useRecycleBin=*/false);
    prepareWorker(worker);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    worker.start();
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 5000);

    QVERIFY(!QDir(root).exists());    // whole tree gone
    const auto args = completeSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 1);  // one folder item succeeded
    QCOMPARE(args.at(1).toInt(), 0);  // zero failed
}

void TestCleanupWorker::permanentMode_shortcutsAreFilesNotLinks() {
    // A Start Menu folder of .lnk shortcuts (found live: VS Code's, whose program was already
    // removed). Qt takes a shortcut's type and existence from its TARGET and calls it a symlink;
    // a shortcut is an ordinary file. Judged as a link its delete was refused ("target type
    // changed"), and one whose program is gone looked "already gone", so it stayed.
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString base = QDir::toNativeSeparators(QFileInfo(tmp.path()).canonicalFilePath());
    QVERIFY(!base.isEmpty());
    const QString kept = base + QStringLiteral("\\acme.exe");
    const QString gone = base + QStringLiteral("\\acme-removed.exe");
    for (const QString& f : {kept, gone}) {
        QFile fh(f);
        QVERIFY(fh.open(QIODevice::WriteOnly));
        fh.write("MZ");
    }
    const QString folder = base + QStringLiteral("\\AcmeMenu");
    QVERIFY(QDir().mkpath(folder));
    const QString toKept = folder + QStringLiteral("\\Acme.lnk");
    const QString toGone = folder + QStringLiteral("\\Acme Removed.lnk");
    const QString alone = base + QStringLiteral("\\Acme Help.lnk");
    QVERIFY(saveShellShortcut(toKept, kept));
    QVERIFY(saveShellShortcut(toGone, gone));
    QVERIFY(saveShellShortcut(alone, gone));
    QVERIFY(QFile::remove(gone));  // the uninstaller removed the program the shortcuts open
    QVERIFY(QFileInfo(toKept).isShortcut());

    QVector<LeftoverItem> items;
    LeftoverItem folderItem;
    folderItem.type = LeftoverItem::Type::Folder;
    folderItem.path = folder;
    folderItem.selected = true;
    items.append(folderItem);
    LeftoverItem fileItem;
    fileItem.type = LeftoverItem::Type::File;
    fileItem.path = alone;
    fileItem.selected = true;
    items.append(fileItem);

    CleanupWorker worker(items, /*useRecycleBin=*/false);
    prepareWorker(worker);
    const QStringList reasons = runAndCollectErrors(worker);
    const QByteArray why = reasons.join(QStringLiteral(" | ")).toUtf8();
    const auto present = [](const QString& path) {
        return GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16())) !=
               INVALID_FILE_ATTRIBUTES;
    };
    QVERIFY2(!present(folder), why.constData());
    QVERIFY2(!present(alone), why.constData());
    QVERIFY2(reasons.isEmpty(), why.constData());
    QVERIFY(present(kept));  // a shortcut's program is never touched through it
}

// The first app execution alias (an IO_REPARSE_TAG_APPEXECLINK reparse point, neither a symbolic
// link nor a junction) in the account's WindowsApps folder, or empty when it has none.
QString findAppExecutionAlias() {
    const QString folder = QDir::toNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) +
                           QStringLiteral("\\Microsoft\\WindowsApps");
    WIN32_FIND_DATAW data{};
    const QString pattern = folder + QStringLiteral("\\*.exe");
    HANDLE find = FindFirstFileW(reinterpret_cast<LPCWSTR>(pattern.utf16()), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return {};
    }
    QString found;
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
            data.dwReserved0 == IO_REPARSE_TAG_APPEXECLINK) {
            found = folder + QLatin1Char('\\') + QString::fromWCharArray(data.cFileName);
        }
    } while (found.isEmpty() && FindNextFileW(find, &data) != 0);
    FindClose(find);
    return found;
}

// Set a reparse point on the existing file @p path: @p header is the buffer up to its data (a
// REPARSE_DATA_BUFFER's tag, length and reserved word, or a REPARSE_GUID_DATA_BUFFER's with its
// GUID), @p data what follows. Empty on success, otherwise the Win32 error.
QString setReparsePoint(const QString& path, const QByteArray& header, const QByteArray& data) {
    HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                              GENERIC_READ | GENERIC_WRITE,
                              0,
                              nullptr,
                              OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return QStringLiteral("open: Win32 error %1").arg(GetLastError());
    }
    QByteArray buffer = header;
    buffer.append(data);
    DWORD returned = 0;
    const BOOL set = DeviceIoControl(file,
                                     FSCTL_SET_REPARSE_POINT,
                                     buffer.data(),
                                     static_cast<DWORD>(buffer.size()),
                                     nullptr,
                                     0,
                                     &returned,
                                     nullptr);
    const DWORD error = set != 0 ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    return set != 0 ? QString()
                    : QStringLiteral("FSCTL_SET_REPARSE_POINT: Win32 error %1").arg(error);
}

template <typename T>
void appendRaw(QByteArray& out, const T& value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

// An app execution alias reparse point (IO_REPARSE_TAG_APPEXECLINK, a Microsoft tag: a version
// and three strings) on @p path. Empty on success, otherwise why not.
QString makeAppExecutionAlias(const QString& path) {
    QByteArray data;
    appendRaw(data, DWORD{3});
    const wchar_t strings[] = L"a\0b\0c\0";
    data.append(reinterpret_cast<const char*>(strings), sizeof(strings));
    QByteArray header;
    appendRaw(header, DWORD{IO_REPARSE_TAG_APPEXECLINK});
    appendRaw(header, static_cast<WORD>(data.size()));
    appendRaw(header, WORD{0});
    return setReparsePoint(path, header, data);
}

// A third-party reparse point (a non-Microsoft tag with its GUID, REPARSE_GUID_DATA_BUFFER) on
// @p path. Empty on success, otherwise why not.
QString makeThirdPartyReparsePoint(const QString& path) {
    constexpr DWORD kThirdPartyTag = 0x00'00'1A'10;  // no Microsoft bit, not a name surrogate
    constexpr GUID kGuid = {
        0x6b'1f'4a'5e, 0x2c3d, 0x4e8f, {0x9a, 0x10, 0x5d, 0x7c, 0x3b, 0x2e, 0x1f, 0x04}};
    const QByteArray data("S.A.K. test reparse point");
    QByteArray header;
    appendRaw(header, kThirdPartyTag);
    appendRaw(header, static_cast<WORD>(data.size()));
    appendRaw(header, WORD{0});
    appendRaw(header, kGuid);
    return setReparsePoint(path, header, data);
}

void TestCleanupWorker::deletionScreen_refusesEveryReparseLeafButNotAShortcut() {
    // Every reparse point is refused as a leaf, whatever its tag (coordinator, 2026-11-17): a
    // junction and an app execution alias. A volume mount point would need administrator. A .lnk
    // shortcut carries no reparse point and is screened as the ordinary file it is. Nothing here
    // is deleted.
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString base = QDir::toNativeSeparators(QFileInfo(tmp.path()).canonicalFilePath());
    const QString target = base + QStringLiteral("\\target");
    QVERIFY(QDir().mkpath(target));
    const QString junction = base + QStringLiteral("\\junction");
    const ProcessResult linked = createJunction(junction, target);
    QVERIFY2(linked.succeeded(), qPrintable(linked.std_err));
    QVERIFY(!filePathDeletionRefusal(junction).isEmpty());

    const QString program = base + QStringLiteral("\\acme.exe");
    QVERIFY(writeTestFile(program, QByteArrayLiteral("MZ")));
    const QString shortcut = base + QStringLiteral("\\Acme.lnk");
    QVERIFY(saveShellShortcut(shortcut, program));
    const QString shortcutRefusal = filePathDeletionRefusal(shortcut);
    QVERIFY2(shortcutRefusal.isEmpty(), qPrintable(shortcutRefusal));

    // A non-link reparse point the test makes itself, required: an app execution alias, or where
    // NTFS wants privilege for a Microsoft tag, a third-party tag with its GUID. The log names the
    // kind made and why the other was not; with neither, the test fails.
    const QString made = base + QStringLiteral("\\reparse-made-here.exe");
    QVERIFY(writeTestFile(made, QByteArrayLiteral("MZ")));
    const QString aliasError = makeAppExecutionAlias(made);
    QString madeKind = QStringLiteral("app execution alias");
    QString guidError;
    if (!aliasError.isEmpty()) {
        guidError = makeThirdPartyReparsePoint(made);
        madeKind = QStringLiteral("third-party tag with a GUID");
    }
    QVERIFY2(aliasError.isEmpty() || guidError.isEmpty(),
             qPrintable(QStringLiteral("no reparse point could be made: alias (%1), GUID tag (%2)")
                            .arg(aliasError, guidError)));
    QVERIFY(ownEntryIsReparsePoint(made));
    QVERIFY2(!filePathDeletionRefusal(made).isEmpty(), qPrintable(made));
    qInfo("made and refused: %s%s",
          qPrintable(madeKind),
          qPrintable(aliasError.isEmpty()
                         ? QString()
                         : QStringLiteral(" (the alias tag: %1)").arg(aliasError)));

    // An extra case where the account has them: Windows' own aliases are refused too.
    const QString found = findAppExecutionAlias();
    if (!found.isEmpty()) {
        QVERIFY2(!filePathDeletionRefusal(found).isEmpty(), qPrintable(found));
        qInfo("the account's alias %s refused too", qPrintable(QFileInfo(found).fileName()));
    }
}

void TestCleanupWorker::permanentMode_lockedFileFailsClosedWithReason() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    QVERIFY(!base.isEmpty());
    const QString path = QDir(base).filePath(QStringLiteral("locked-leftover.txt"));
    QVERIFY(writeTestFile(path));

    // Deny FILE_SHARE_DELETE so CleanupWorker cannot obtain the verified DELETE handle. The item
    // must remain, fail, and surface an actionable reason -- never fall through to QFile/remove,
    // chmod, RemoveDirectory, or reboot scheduling by pathname.
    ScopedNativeHandle blocker(CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                           GENERIC_READ,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr,
                                           OPEN_EXISTING,
                                           FILE_ATTRIBUTE_NORMAL,
                                           nullptr));
    QVERIFY2(blocker.valid(), "failed to open the disposable sharing-violation fixture");

    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    CleanupWorker worker({item}, /*useRecycleBin=*/false);
    prepareWorker(worker);
    QSignalSpy errorSpy(&worker, &CleanupWorker::itemCleanupError);
    QSignalSpy itemSpy(&worker, &CleanupWorker::itemCleaned);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    worker.start();
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 5000);

    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(errorSpy.count(), 1);
    QCOMPARE(errorSpy.at(0).at(0).toString(), path);
    const QString reason = errorSpy.at(0).at(1).toString();
    QVERIFY(reason.contains(QStringLiteral("target identity")));
    QVERIFY(reason.contains(QStringLiteral("Close applications")));
    QVERIFY(reason.contains(QStringLiteral("no pathname fallback")));
    QCOMPARE(itemSpy.count(), 1);
    QCOMPARE(itemSpy.at(0).at(1).toBool(), false);
    const auto summary = completeSpy.takeFirst();
    QCOMPARE(summary.at(0).toInt(), 0);
    QCOMPARE(summary.at(1).toInt(), 1);
}

void TestCleanupWorker::verifiedDelete_rejectsTargetKindSwap() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("changed-kind"));
    QVERIFY(QDir().mkpath(path));

    CleanupWorker worker({});
    prepareWorker(worker);
    QVERIFY(
        !worker.deletePathByVerifiedHandle(path, CleanupWorker::VerifiedDeleteKind::RegularFile));
    QVERIFY(QDir(path).exists());
    QVERIFY(worker.m_currentItemError.contains(QStringLiteral("Target type changed")));
}

void TestCleanupWorker::verifiedDelete_unlinksJunctionOnly() {
    QTemporaryDir tree;
    QTemporaryDir outside;
    QVERIFY(tree.isValid());
    QVERIFY(outside.isValid());
    const QString root = QDir(tree.path()).filePath(QStringLiteral("leftover-tree"));
    QVERIFY(QDir().mkpath(root));
    const QString marker = QDir(outside.path()).filePath(QStringLiteral("keep.txt"));
    QVERIFY(writeTestFile(marker, QByteArrayLiteral("outside")));
    const QString junction = QDir(root).filePath(QStringLiteral("outside-link"));
    const ProcessResult linked = createJunction(junction, outside.path());
    QVERIFY2(linked.succeeded(),
             qPrintable(
                 QStringLiteral("mklink /J failed: %1 %2").arg(linked.std_out, linked.std_err)));
    QVERIFY(QFileInfo(junction).isJunction());

    QVERIFY(CleanupWorker::deleteFolderTreeVerified(root));
    QVERIFY(!QFileInfo::exists(root));
    QVERIFY(QFileInfo::exists(marker));
    QFile kept(marker);
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), QByteArrayLiteral("outside"));
}

void TestCleanupWorker::verifiedDelete_preservesHardLinkPeer() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString peer = QDir(dir.path()).filePath(QStringLiteral("keep-peer.txt"));
    const QString selected = QDir(dir.path()).filePath(QStringLiteral("remove-link.txt"));
    QVERIFY(writeTestFile(peer, QByteArrayLiteral("shared")));
    QVERIFY2(CreateHardLinkW(reinterpret_cast<LPCWSTR>(selected.utf16()),
                             reinterpret_cast<LPCWSTR>(peer.utf16()),
                             nullptr) != 0,
             "failed to create disposable hard-link fixture");

    CleanupWorker worker({});
    prepareWorker(worker);
    QVERIFY(worker.deletePathByVerifiedHandle(selected,
                                              CleanupWorker::VerifiedDeleteKind::RegularFile));
    QVERIFY(!QFileInfo::exists(selected));
    QVERIFY(QFileInfo::exists(peer));
    QFile kept(peer);
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), QByteArrayLiteral("shared"));
}

void TestCleanupWorker::requireRecoverable_neverPermanentlyDeletes() {
    // Recycle-only (auto-clean) mode must NEVER permanently delete: with recycle unavailable the
    // item is left in place and reported failed, rather than destroyed. (Uses useRecycleBin=false
    // so the outcome is deterministic without depending on a real Recycle Bin in the test host.)
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Canonical (long-form) base so the denylist screen allows it and the requireRecoverable path
    // -- not a short-name refusal -- is what leaves the file in place.
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    QVERIFY(!base.isEmpty());
    const QString path = QDir(base).filePath("keep_me.txt");
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
    }

    QVector<LeftoverItem> items;
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    items.append(item);

    CleanupWorker worker(items, /*useRecycleBin=*/false);
    prepareWorker(worker);
    worker.setRequireRecoverable(true);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    worker.start();
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 5000);

    QVERIFY(QFile::exists(path));     // NOT permanently deleted -- recoverable-only refused
    const auto args = completeSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 0);  // zero succeeded
    QCOMPARE(args.at(1).toInt(), 1);  // one failed (left for review)
}

void TestCleanupWorker::recycleMode_defaultsToRecoverableOnly() {
    // R5 p8_appaction-3: software.clean_leftovers builds the worker with the 2-arg ctor and
    // (before this fix) never asked for recoverable-only, so a Recycle Bin failure fell through
    // to a PERMANENT delete even though the caller had chosen recycle. Choosing the Recycle Bin
    // is a choice for recoverability, so the invariant now lives in the worker itself.
    QVector<LeftoverItem> items;
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = QStringLiteral("C:\\Vendor\\App\\leftover.txt");
    items.append(item);

    CleanupWorker recycling(items, /*useRecycleBin=*/true);
    QVERIFY2(recycling.requireRecoverable(),
             "recycle mode must never silently escalate to a permanent delete");

    // Permanent mode is unchanged: it never claimed recoverability in the first place.
    CleanupWorker permanent(items, /*useRecycleBin=*/false);
    QVERIFY(!permanent.requireRecoverable());

    // A caller whose contract allows permanent deletion (the GUI manual clean, where a human
    // reviewed each item) can still opt out explicitly.
    recycling.setRequireRecoverable(false);
    QVERIFY(!recycling.requireRecoverable());
}

// Every assertion in the caller used to be ONE-WAY (an implication behind an if), so a
// decideRecycle that simply refused EVERYTHING -- never Recycled, never FallThrough -- satisfied
// all of them, and recoverCalls/redirectCalls were counted but never read. This pins the EXACT
// outcome, the escalation flag and every probe count.
TestCleanupWorker::RecycleProbes TestCleanupWorker::recycleProbesFor(
    const RecycleDecisionRow& row) {
    RecycleProbes p;
    p.recover = row.useRecycle && row.requireRecov;
    p.redirect = row.useRecycle && (!row.requireRecov || row.recoverAllowed);
    p.recycle = p.redirect && row.redirectSafe;
    p.escalated = p.recycle && !row.recycleSucceeds && !row.requireRecov;
    return p;
}

void TestCleanupWorker::verifyRecycleDecisionRow(const RecycleDecisionRow& row) {
    using RO = CleanupWorker::RecycleOutcome;
    const RecycleProbes p = recycleProbesFor(row);
    RO expected = RO::FallThrough;
    if (p.recycle && row.recycleSucceeds) {
        expected = RO::Recycled;
    } else if (p.redirect && !row.redirectSafe) {
        expected = RO::RefusedRedirected;  // the redirect refusal, NOT the recoverable one
    } else if (row.requireRecov) {
        expected = RO::RefusedRecoverable;
    }
    QVERIFY2(row.outcome == expected, row.tag.constData());
    // recycleFallback is the ONLY thing that surfaces a recycle -> permanent escalation through
    // recycleFallbackItems; nothing anywhere asserted it is ever SET.
    QVERIFY2(row.fallback == p.escalated, row.tag.constData());
    const int recoverExpected = p.recover ? 1 : 0;
    const int redirectExpected = p.redirect ? 1 : 0;
    const int recycleExpected = p.recycle ? 1 : 0;
    QVERIFY2(row.recoverCalls == recoverExpected, row.tag.constData());
    QVERIFY2(row.redirectCalls == redirectExpected, row.tag.constData());
    QVERIFY2(row.doRecycleCalls == recycleExpected, row.tag.constData());
}

void TestCleanupWorker::decideRecycle_recoverableModeNeverPermanentlyDeletes() {
    // R5-G23-7 invariant 3 "recycle means recycle" as a PROPERTY test: exhaustively drive the pure
    // recycle decision over ALL 32 combinations of its five boolean inputs and assert the invariant
    // on every one. The probes count their own calls so laziness (the shell recycle is attempted at
    // most once and never after an earlier refusal) is asserted too -- that laziness is what makes
    // the callback refactor behavior-identical to the inline code decideRecycle replaced.
    // Non-vacuous (G18-4): removing either requireRecoverable guard before a FallThrough lets a
    // recoverable-mode recycle failure escalate to permanent, turning the first assertion red.
    using RO = CleanupWorker::RecycleOutcome;
    for (int bits = 0; bits < 32; ++bits) {
        const bool useRecycle = (bits & 1) != 0;
        const bool requireRecov = (bits & 2) != 0;
        const bool recoverAllowed = (bits & 4) != 0;
        const bool redirectSafe = (bits & 8) != 0;
        const bool recycleSucceeds = (bits & 16) != 0;
        int recoverCalls = 0;
        int redirectCalls = 0;
        int doRecycleCalls = 0;
        bool fallback = false;
        CleanupWorker::RecycleProbes probes{[&] {
                                                ++recoverCalls;
                                                return recoverAllowed;
                                            },
                                            [&] {
                                                ++redirectCalls;
                                                return redirectSafe;
                                            },
                                            [&] {
                                                ++doRecycleCalls;
                                                return recycleSucceeds;
                                            }};
        const RO outcome = CleanupWorker::decideRecycle(
            QStringLiteral("C:/probe/item.tmp"), useRecycle, requireRecov, probes, fallback);
        const QByteArray tag = QStringLiteral("bits=%1").arg(bits).toUtf8();

        if (requireRecov) {
            QVERIFY2(outcome != RO::FallThrough, tag.constData());  // recoverable NEVER permanent
            QVERIFY2(!fallback, tag.constData());
        }
        verifyRecycleDecisionRow({useRecycle,
                                  requireRecov,
                                  recoverAllowed,
                                  redirectSafe,
                                  recycleSucceeds,
                                  outcome,
                                  fallback,
                                  recoverCalls,
                                  redirectCalls,
                                  doRecycleCalls,
                                  tag});
        if (outcome == RO::Recycled) {
            QVERIFY2(recycleSucceeds, tag.constData());  // Recycled claimed only on real success
        }
        if (outcome == RO::FallThrough) {
            QVERIFY2(!requireRecov, tag.constData());    // permanent only when NOT recoverable-only
        }
        QVERIFY2(doRecycleCalls <= 1, tag.constData());  // shell recycle attempted at most once
        if (!useRecycle) {
            QVERIFY2(doRecycleCalls == 0, tag.constData());  // no recycle probe when disabled
        }
    }
}

void TestCleanupWorker::cancelledBeforeStart_emitsCancelledNotComplete() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath("keep.txt");
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
    }

    QVector<LeftoverItem> items;
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    items.append(item);

    CleanupWorker worker(items, /*useRecycleBin=*/false);
    prepareWorker(worker);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    QSignalSpy cancelledSpy(&worker, &WorkerBase::cancelled);

    // Stop requested before the loop processes any item -- WorkerBase preserves a
    // pre-start stop request, so execute() bails on the first checkStop().
    worker.requestStop();
    worker.start();
    QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 1, 3000);

    // A cancelled run must NOT emit the success-shaped cleanupComplete...
    QCOMPARE(completeSpy.count(), 0);
    // ...and nothing was deleted.
    QVERIFY(QFile::exists(path));
}

void TestCleanupWorker::systemToolPath_absoluteUnderSystemRootOrFailClosed() {
    // Empty SystemRoot -> fail closed (never launch a bare sc.exe/schtasks.exe/netsh.exe that a
    // planted binary in the app dir/CWD/PATH could satisfy).
    QVERIFY(CleanupWorker::systemToolPath(QString(), QStringLiteral("sc.exe")).isEmpty());

    // A known root -> an absolute, rooted System32 path, not a bare executable name.
    const QString sc = CleanupWorker::systemToolPath(QStringLiteral("C:\\Windows"),
                                                     QStringLiteral("sc.exe"));
    QVERIFY(!sc.isEmpty());
    QVERIFY(sc.endsWith(QStringLiteral("System32/sc.exe")));
    QVERIFY(QDir::isAbsolutePath(sc));
    QCOMPARE(sc,
             QStringLiteral("C:/Windows/System32/sc.exe"));  // exact rooted path, not a bare name

    const QString netsh = CleanupWorker::systemToolPath(QStringLiteral("C:/Windows"),
                                                        QStringLiteral("netsh.exe"));
    QVERIFY(netsh.endsWith(QStringLiteral("System32/netsh.exe")));

    // R5 CRITICAL: the three production callers used to pass qEnvironmentVariable("SystemRoot"),
    // which a same-user attacker sets via HKCU\Environment as the classic UAC-bypass primitive.
    // The elevated worker then ran the attacker's sc.exe / schtasks.exe / netsh.exe. They now use
    // sak::system32Path() (GetSystemDirectoryW), and this seam refuses a root that could not be
    // the local Windows directory even if some future caller hands it one.
    QVERIFY2(CleanupWorker::systemToolPath(QStringLiteral("\\\\attacker\\share"),
                                           QStringLiteral("sc.exe"))
                 .isEmpty(),
             "a UNC root must never compose into a system tool path");
    QVERIFY2(CleanupWorker::systemToolPath(QStringLiteral("//attacker/share"),
                                           QStringLiteral("sc.exe"))
                 .isEmpty(),
             "a forward-slash UNC root must be refused too");
    QVERIFY2(CleanupWorker::systemToolPath(QStringLiteral("windows"), QStringLiteral("sc.exe"))
                 .isEmpty(),
             "a relative root resolves against the CWD and must be refused");
    QVERIFY2(CleanupWorker::systemToolPath(QStringLiteral("../../tmp/evil"),
                                           QStringLiteral("sc.exe"))
                 .isEmpty(),
             "a traversal root must be refused");
}

void TestCleanupWorker::systemTools_resolveThroughTheOsNotTheEnvironment() {
    // The real defence is that the callers ask the OS. Proving it here without launching anything:
    // poison %SystemRoot% the way the attack does, and confirm sak::system32Path -- the resolver
    // those callers now use -- is unmoved by it.
    const QString saved = qEnvironmentVariable("SystemRoot");
    qputenv("SystemRoot", QByteArrayLiteral("C:\\Users\\Public\\attacker"));

    // launchableSystemTool is the single resolver the three destructive callers use, so asserting
    // on it pins the CALLERS' choice of root -- not merely that some correct resolver exists
    // elsewhere in the tree. Reverting any of them to %SystemRoot% fails here.
    for (const QString& exe :
         {QStringLiteral("sc.exe"), QStringLiteral("schtasks.exe"), QStringLiteral("netsh.exe")}) {
        const QString resolved = CleanupWorker::launchableSystemTool(exe);
        QVERIFY2(!resolved.isEmpty(), "the OS-derived system directory must still resolve");
        QVERIFY2(!resolved.contains(QStringLiteral("attacker"), Qt::CaseInsensitive),
                 "the poisoned environment variable must not reach the resolved tool path");
        // endsWith(exe) alone is satisfied by ANY absolute path ending in the tool's name --
        // including QDir::currentPath() + "/netsh.exe", i.e. exactly the CWD hijack this test
        // exists to refuse. Require the System32 directory component; case-insensitive because
        // the OS returns its system directory in whatever case it stores it.
        QVERIFY2(resolved.endsWith(QStringLiteral("/System32/") + exe, Qt::CaseInsensitive),
                 "the destructive tools must resolve under the real System32 directory");
        QVERIFY(QDir::isAbsolutePath(resolved));
    }

    if (saved.isEmpty()) {
        qunsetenv("SystemRoot");
    } else {
        qputenv("SystemRoot", saved.toLocal8Bit());
    }
}

void TestCleanupWorker::deniedTargets_refusedWithoutDeletion() {
    // A caller that bypasses AdvancedUninstallController and hands the worker OS-critical targets
    // must be refused by the worker's own denylist re-screen -- BEFORE any destructive syscall runs
    // (no sc.exe launch, no filesystem touch). Both items are protected, so both fail with nothing
    // deleted.
    QVector<LeftoverItem> items;
    LeftoverItem svc;
    svc.type = LeftoverItem::Type::Service;
    svc.path = QStringLiteral("RpcSs");  // critical Windows service
    svc.selected = true;
    items.append(svc);

    LeftoverItem sys;
    sys.type = LeftoverItem::Type::File;
    sys.path = QStringLiteral("C:\\Windows");  // Windows system directory
    sys.selected = true;
    items.append(sys);

    CleanupWorker worker(items, /*useRecycleBin=*/false);
    prepareWorker(worker);
    QSignalSpy completeSpy(&worker, &CleanupWorker::cleanupComplete);
    QSignalSpy itemSpy(&worker, &CleanupWorker::itemCleaned);
    worker.start();
    QTRY_COMPARE_WITH_TIMEOUT(completeSpy.count(), 1, 5000);

    const auto args = completeSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 0);  // zero succeeded -- both refused by the guard
    QCOMPARE(args.at(1).toInt(), 2);  // both failed
    // Pin WHICH item each report belongs to, and in what order: a loop over sig.at(1) alone stays
    // green if the worker reports the same item twice, swaps the two, or emits a rewritten path.
    // The path argument is what the panel shows beside each failure.
    QCOMPARE(itemSpy.count(), 2);
    QCOMPARE(itemSpy.at(0).at(0).toString(), QStringLiteral("RpcSs"));
    QCOMPARE(itemSpy.at(0).at(1).toBool(), false);
    QCOMPARE(itemSpy.at(1).at(0).toString(), QStringLiteral("C:\\Windows"));
    QCOMPARE(itemSpy.at(1).at(1).toBool(), false);
}

void TestCleanupWorker::itemCleanupRefusal_screensEachType() {
    // The per-type screen refuses a protected target for every leftover type and allows a benign
    // vendor target -- so the defense-in-depth layer covers the whole dispatch surface.
    const auto refusal = [](LeftoverItem::Type t, const QString& path, const QString& value = {}) {
        LeftoverItem item;
        item.type = t;
        item.path = path;
        item.registryValueName = value;
        return CleanupWorker::itemCleanupRefusal(item);
    };
    QVERIFY(!refusal(LeftoverItem::Type::RegistryKey, QStringLiteral("HKLM\\SYSTEM")).isEmpty());
    QVERIFY(!refusal(LeftoverItem::Type::Service, QStringLiteral("DcomLaunch")).isEmpty());
    // ScheduledTask had no positive control, so ANY non-empty refusal satisfied it -- including
    // one produced by a completely different screen. Pin the reason and the allow case.
    QCOMPARE(refusal(LeftoverItem::Type::ScheduledTask,
                     QStringLiteral("\\Microsoft\\Windows\\Foo")),
             QStringLiteral("refusing to delete a Windows/Microsoft scheduled task"));
    QVERIFY(refusal(LeftoverItem::Type::ScheduledTask, QStringLiteral("AcmeUpdateTask")).isEmpty());
    QVERIFY(!refusal(LeftoverItem::Type::FirewallRule, QStringLiteral("all")).isEmpty());
    // ShellExtension had NO positive control either, so any non-empty refusal from any screen
    // satisfied this -- e.g. splitting it onto registryValueDeletionRefusal yields "empty registry
    // value name" here and ships green, while a shell_extension item that DOES carry a
    // registry_value_name then reaches the VALUE screen, which has no shared-root check:
    // RegDeleteTreeW over the whole HKCR\CLSID tree. Pin the registry-KEY screen's own reason, and
    // allow a specific vendor CLSID subkey.
    QCOMPARE(refusal(LeftoverItem::Type::ShellExtension, QStringLiteral("HKCR\\CLSID")),
             QStringLiteral("refusing to delete a shared registry root key; delete a specific "
                            "subkey instead"));
    QVERIFY(refusal(LeftoverItem::Type::ShellExtension,
                    QStringLiteral("HKCR\\CLSID\\{11111111-2222-3333-4444-555555555555}"))
                .isEmpty());
    // A specific vendor leftover of each kind is allowed (empty refusal).
    QVERIFY(refusal(LeftoverItem::Type::RegistryKey, QStringLiteral("HKLM\\SOFTWARE\\Acme\\App"))
                .isEmpty());
    QVERIFY(refusal(LeftoverItem::Type::Service, QStringLiteral("AcmeUpdater")).isEmpty());
    QVERIFY(refusal(LeftoverItem::Type::FirewallRule, QStringLiteral("Acme App Rule")).isEmpty());
    // RegistryValue and StartupEntry were absent from a catalog that claims to cover every
    // leftover type, and StartupEntry is a TWO-ARM dispatch (registry value when named, else the
    // on-disk file) whose arms nothing reached -- so `case StartupEntry: return {};` ships green.
    // Pin both arms by their exact reason: with the arms inverted the value case would report the
    // file screen's message and the file case the value screen's "empty registry value name".
    QCOMPARE(refusal(LeftoverItem::Type::RegistryValue,
                     QStringLiteral("HKLM\\SYSTEM"),
                     QStringLiteral("Start")),
             QStringLiteral("refusing to modify a protected system registry subtree (system)"));
    QVERIFY(refusal(LeftoverItem::Type::RegistryValue,
                    QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"),
                    QStringLiteral("AcmeUpdater"))
                .isEmpty());
    QCOMPARE(refusal(LeftoverItem::Type::StartupEntry,
                     QStringLiteral("HKLM\\SYSTEM"),
                     QStringLiteral("Run")),
             QStringLiteral("refusing to modify a protected system registry subtree (system)"));
    QCOMPARE(refusal(LeftoverItem::Type::StartupEntry,
                     QStringLiteral("\\\\server\\share\\Acme\\run.exe")),
             QStringLiteral("path must be an absolute drive-letter path"));
}

void TestCleanupWorker::verifiedDelete_hasNoLegacyDispositionFallback() {
    const QString source = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    QVERIFY2(!source.isEmpty(), "cleanup_worker.cpp could not be read");
    QVERIFY(source.contains(QStringLiteral("FileDispositionInfoEx")));
    const QRegularExpression legacy(QStringLiteral(R"(FileDispositionInfo\s*,)"));
    QVERIFY2(!legacy.match(source).hasMatch(),
             "legacy FileDispositionInfo delete-on-close fallback returned");
}

void TestCleanupWorker::verifiedDelete_hasNoByPathFileFallback() {
    const QString source = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    QVERIFY2(!source.isEmpty(), "cleanup_worker.cpp could not be read");
    QVERIFY2(!source.contains(QStringLiteral("QFile::remove(")),
             "pathname QFile deletion fallback returned");
}

void TestCleanupWorker::verifiedDelete_hasNoByPathDirectoryFallback() {
    const QString source = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    QVERIFY2(!source.isEmpty(), "cleanup_worker.cpp could not be read");
    QVERIFY2(!source.contains(QStringLiteral("RemoveDirectoryW(")),
             "pathname Win32 directory fallback returned");
    QVERIFY2(!source.contains(QStringLiteral("QDir().rmdir(")),
             "pathname Qt directory fallback returned");
}

void TestCleanupWorker::verifiedDelete_hasNoWritableRetryFallback() {
    const QString source = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    QVERIFY2(!source.isEmpty(), "cleanup_worker.cpp could not be read");
    QVERIFY2(!source.contains(QStringLiteral("setPermissions(")),
             "pathname permission mutation/retry fallback returned");
    QVERIFY(source.contains(QStringLiteral("FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE")));
}

void TestCleanupWorker::verifiedDelete_hasNoRebootPathFallback() {
    const QString source = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    const QString header = readRepoSource(QStringLiteral("include/sak/cleanup_worker.h"));
    QVERIFY2(!source.isEmpty() && !header.isEmpty(), "CleanupWorker sources could not be read");
    for (const QString& forbidden : {QStringLiteral("MoveFileExW("),
                                     QStringLiteral("MOVEFILE_DELAY_UNTIL_REBOOT"),
                                     QStringLiteral("scheduleRebootRemoval"),
                                     QStringLiteral("rebootPendingItems")}) {
        QVERIFY2(!source.contains(forbidden) && !header.contains(forbidden),
                 qPrintable(
                     QStringLiteral("pathname reboot fallback returned: %1").arg(forbidden)));
    }
}

void TestCleanupWorker::verifiedDelete_requiresSameHandleIdentityAndType() {
    const QString source = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    QVERIFY2(!source.isEmpty(), "cleanup_worker.cpp could not be read");
    const qsizetype verifyBegin =
        source.indexOf(QStringLiteral("QString verifiedDeleteHandleRefusal"));
    const qsizetype deleteBegin =
        source.indexOf(QStringLiteral("QString deleteVerifiedHandleFailure"), verifyBegin);
    const qsizetype helperEnd = source.indexOf(QStringLiteral("bool registryLeafComponentIsLink"),
                                               deleteBegin);
    const qsizetype seamBegin =
        source.indexOf(QStringLiteral("bool CleanupWorker::deletePathByVerifiedHandle"));
    const qsizetype seamEnd =
        source.indexOf(QStringLiteral("bool CleanupWorker::removeFilePermanent"), seamBegin);
    QVERIFY(verifyBegin >= 0 && deleteBegin > verifyBegin && helperEnd > deleteBegin);
    QVERIFY(seamBegin >= 0 && seamEnd > seamBegin);
    const QString verification = source.mid(verifyBegin, deleteBegin - verifyBegin);
    const QString deletionHelper = source.mid(deleteBegin, helperEnd - deleteBegin);
    const QString seam = source.mid(seamBegin, seamEnd - seamBegin);
    const qsizetype open = seam.indexOf(QStringLiteral("openForVerifiedDelete(path)"));
    const qsizetype verificationCall = seam.indexOf(QStringLiteral("verifiedDeleteHandleRefusal("));
    const qsizetype deletionCall = seam.indexOf(QStringLiteral("deleteVerifiedHandleFailure("));
    QVERIFY(open >= 0);
    QVERIFY(verificationCall > open);
    QVERIFY(deletionCall > verificationCall);
    QVERIFY(verification.contains(QStringLiteral("finalPathOfHandle(handle)")));
    QVERIFY(verification.contains(QStringLiteral("cleanupHandleRedirectRefusal(")));
    QVERIFY(verification.contains(QStringLiteral("GetFileInformationByHandle(")));
    QVERIFY(deletionHelper.contains(QStringLiteral("SetFileInformationByHandle(")));
    QCOMPARE(source.count(QStringLiteral("SetFileInformationByHandle(")), 1);
    QVERIFY(seam.contains(QStringLiteral("expectedKind == VerifiedDeleteKind::ReparsePoint")));
}

void TestCleanupWorker::verifiedDelete_failureIsSurfacedToCallers() {
    const QString workerHeader = readRepoSource(QStringLiteral("include/sak/cleanup_worker.h"));
    const QString workerSource = readRepoSource(QStringLiteral("src/core/cleanup_worker.cpp"));
    const QString controller =
        readRepoSource(QStringLiteral("src/core/advanced_uninstall_controller.cpp"));
    const QString controllerHeader =
        readRepoSource(QStringLiteral("include/sak/advanced_uninstall_controller.h"));
    const QString panel = readRepoSource(QStringLiteral("src/gui/advanced_uninstall_panel.cpp"));
    const QString action = readRepoSource(QStringLiteral("src/core/app_mutating_actions.cpp"));
    QVERIFY2(!workerHeader.isEmpty() && !workerSource.isEmpty() && !controller.isEmpty() &&
                 !controllerHeader.isEmpty() && !panel.isEmpty() && !action.isEmpty(),
             "Cleanup error consumer sources could not be read");
    QVERIFY(workerHeader.contains(QStringLiteral("void itemCleanupError(")));
    QVERIFY(workerSource.contains(QStringLiteral("Q_EMIT itemCleanupError(")));
    QVERIFY(controllerHeader.contains(QStringLiteral("void itemCleanupError(")));
    QVERIFY(controller.contains(QStringLiteral("&CleanupWorker::itemCleanupError")));
    QVERIFY(controller.contains(QStringLiteral("Q_EMIT itemCleanupError(item")));
    QVERIFY(panel.contains(QStringLiteral("&AdvancedUninstallPanel::onItemCleanupError")));
    QVERIFY(panel.contains(QStringLiteral("tr(\"Cleanup Incomplete\")")));
    QVERIFY(panel.contains(QStringLiteral("the cleanup log, and retry.")));
    QVERIFY(action.contains(QStringLiteral("QStringLiteral(\"error_count\")")));
    QVERIFY(action.contains(QStringLiteral("QStringLiteral(\"errors\")")));
    QVERIFY(action.contains(QStringLiteral("&CleanupWorker::itemCleanupError")));
}

// ---------------------------------------------------------------------------------------------
// Shared items
// ---------------------------------------------------------------------------------------------

void TestCleanupWorker::sharedItems_installerFileKeptByWorker() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    const QString path = QDir::toNativeSeparators(QDir(base).filePath("shared.dll"));
    QVERIFY(writeTestFile(path));

    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    CleanupWorker worker({item}, /*useRecycleBin=*/false);
    worker.setJournalFolder(journalParent());
    // Windows Installer lists the very file for a product that is still installed.
    worker.setSharedEvidenceProvider(
        [path](const SharedEvidenceExclusions& exclusions, const std::atomic<bool>& stop) {
            SharedItemEvidence evidence = nothingShared(exclusions, stop);
            evidence.files_of_other_products = {comparableRecordPath(path)};
            return evidence;
        });
    const QStringList reasons = runAndCollectErrors(worker);

    QVERIFY(QFile::exists(path));
    QCOMPARE(reasons.size(), 1);
    QVERIFY2(reasons.first().contains(QStringLiteral("Windows Installer")),
             qPrintable(reasons.first()));
}

void TestCleanupWorker::sharedItems_incompleteEvidenceKeepsEveryFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    const QString path = QDir::toNativeSeparators(QDir(base).filePath("plain.txt"));
    QVERIFY(writeTestFile(path));

    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    CleanupWorker worker({item}, /*useRecycleBin=*/false);
    worker.setJournalFolder(journalParent());
    // A component record could not be read: nothing can prove the file is no one else's.
    worker.setSharedEvidenceProvider(
        [](const SharedEvidenceExclusions& exclusions, const std::atomic<bool>& stop) {
            SharedItemEvidence evidence = nothingShared(exclusions, stop);
            evidence.installer_records_complete = false;
            return evidence;
        });
    const QStringList reasons = runAndCollectErrors(worker);

    QVERIFY(QFile::exists(path));
    QCOMPARE(reasons.size(), 1);
    QVERIFY2(reasons.first().contains(QStringLiteral("could be read")),
             qPrintable(reasons.first()));
}

void TestCleanupWorker::sharedItems_uninstallKeyInBatchIsTheProgramItself() {
    // A batch that deletes an Uninstall entry is removing that program: its own entry and product
    // code are not "another program's", or its leftover folder could never be cleaned.
    LeftoverItem entry;
    entry.type = LeftoverItem::Type::RegistryKey;
    entry.path = QStringLiteral(
        "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
        "{23170F69-40C1-2701-0920-000001000000}");
    LeftoverItem folder;
    folder.type = LeftoverItem::Type::Folder;
    folder.path = QStringLiteral("C:\\Program Files\\7-Zip");
    const SharedEvidenceExclusions exclusions = exclusionsFromItems({entry, folder});
    QCOMPARE(exclusions.uninstall_key_paths, QStringList{entry.path});
    QCOMPARE(exclusions.product_codes,
             QStringList{QStringLiteral("{23170F69-40C1-2701-0920-000001000000}")});
}

void TestCleanupWorker::journal_unopenableJournalLeavesEveryItem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    const QString path = QDir::toNativeSeparators(QDir(base).filePath("leftover.txt"));
    QVERIFY(writeTestFile(path));
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    CleanupWorker worker({item}, /*useRecycleBin=*/false);
    worker.setSharedEvidenceProvider(nothingShared);
    worker.setJournalFolder(QDir(base).filePath(QStringLiteral("no-such-folder")));
    const QStringList reasons = runAndCollectErrors(worker);
    QVERIFY(QFile::exists(path));
    QCOMPARE(reasons.size(), 1);
    QVERIFY2(reasons.first().contains(QStringLiteral("change journal could not be opened")),
             qPrintable(reasons.first()));
}

void TestCleanupWorker::journal_recordsEachChangeBeforeIt() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    const QString path = QDir::toNativeSeparators(QDir(base).filePath("leftover.txt"));
    QVERIFY(writeTestFile(path));
    LeftoverItem item;
    item.type = LeftoverItem::Type::File;
    item.path = path;
    item.selected = true;
    CleanupWorker worker({item}, /*useRecycleBin=*/false);
    prepareWorker(worker);
    QString journal_file;
    QObject::connect(
        &worker,
        &CleanupWorker::journalWritten,
        &worker,
        [&journal_file](const QString& file) { journal_file = file; },
        Qt::DirectConnection);
    const QStringList reasons = runAndCollectErrors(worker);
    QVERIFY2(reasons.isEmpty(), qPrintable(reasons.join(QLatin1Char('\n'))));
    QVERIFY(!QFile::exists(path));
    QFile journal(journal_file);
    QVERIFY(journal.open(QIODevice::ReadOnly));
    const QByteArray text = journal.readAll();
    QVERIFY(text.contains("\"state\": \"done\""));
    QVERIFY(text.contains("leftover.txt"));
}

// Owner ruling 2026-11-17: another account's leftover is deleted only when the technician
// confirmed that account. The worker tells whose it is from the path, not from the item.
void TestCleanupWorker::anotherAccountsLeftoverWaitsForItsAccount() {
    const QString sam = QStringLiteral("S-1-5-21-9-9-9-1005");
    LeftoverItem item;
    item.type = LeftoverItem::Type::RegistryKey;
    item.path = QStringLiteral("HKU\\") + sam + QStringLiteral("\\Software\\AcmeL10Test");
    item.selected = true;
    item.deletable = true;
    item.account_sid.clear();  // a caller that leaves it out does not get past the check
    {
        CleanupWorker worker({item}, false);
        prepareWorker(worker);
        const QStringList reasons = runAndCollectErrors(worker);
        QCOMPARE(reasons.size(), 1);
        QVERIFY2(reasons.first().contains(QStringLiteral("not confirmed")),
                 qPrintable(reasons.first()));
    }
    {
        CleanupWorker worker({item}, false);
        prepareWorker(worker);
        worker.setConfirmedAccounts({sam});
        const QStringList reasons = runAndCollectErrors(worker);
        for (const QString& reason : reasons) {
            QVERIFY2(!reason.contains(QStringLiteral("not confirmed")), qPrintable(reason));
        }
    }
}

void TestCleanupWorker::anotherAccountsKeyIsJudgedAsItsOwnHkcuKey() {
    const QString account = QStringLiteral("HKU\\S-1-5-21-9-9-9-1005");
    LeftoverItem own;
    own.type = LeftoverItem::Type::RegistryKey;
    own.path = account + QStringLiteral("\\Software\\AcmeL10Test");
    QVERIFY2(sak::cleanupItemRefusal(own).isEmpty(), qPrintable(sak::cleanupItemRefusal(own)));
    LeftoverItem shared = own;
    shared.path = account + QStringLiteral("\\Software");  // every program's, as HKCU\Software
    QVERIFY(!sak::cleanupItemRefusal(shared).isEmpty());
    for (const QString& path : {account,
                                account + QStringLiteral("_Classes\\Acme"),
                                QStringLiteral("HKU\\S-1-5-18\\Software\\Acme"),
                                QStringLiteral("HKU\\.DEFAULT\\Software\\Acme")}) {
        LeftoverItem other = own;
        other.path = path;
        QVERIFY2(!sak::cleanupItemRefusal(other).isEmpty(), qPrintable(path));
    }
}

QTEST_MAIN(TestCleanupWorker)
#include "test_cleanup_worker.moc"
