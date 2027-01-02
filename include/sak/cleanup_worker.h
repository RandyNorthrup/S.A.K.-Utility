// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file cleanup_worker.h
/// @brief WorkerBase subclass for deleting selected leftover items safely

#pragma once

#include "sak/advanced_uninstall_types.h"
#include "sak/hive_lease.h"
#include "sak/leftover_shared_item_guard.h"
#include "sak/uninstall_change_journal.h"
#include "sak/user_accounts.h"
#include "sak/worker_base.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

// Global-namespace unit-test class, befriended below so it can reach the pure static
// denylist seams. Forward-declared here so the qualified friend name resolves.
class TestCleanupWorker;

namespace sak {

/// @brief Deletes selected leftover items
///        (files, folders, registry, services, tasks)
///
/// Processes each item sequentially, reporting progress and continuing
/// on individual failures. Tracks succeeded, failed, and bytes recovered.
/// Supports recycle bin deletion. Permanent filesystem removal is handle-bound and fails closed;
/// locked objects are reported failed instead of being retried through a weaker pathname operation.
class CleanupWorker : public WorkerBase {
    Q_OBJECT

    // Unit-test seam: exercise the pure static denylist screen (itemCleanupRefusal)
    // directly without driving a full worker run. The test class
    // lives in the global namespace, so befriend ::TestCleanupWorker (not sak::TestCleanupWorker).
    friend class ::TestCleanupWorker;

public:
    /// @param selectedItems  Items to clean up
    /// @param useRecycleBin  If true, files are sent to the Recycle Bin instead
    ///                       of permanent deletion. This also turns recoverable-only mode ON
    ///                       by default (see setRequireRecoverable): asking for the Recycle
    ///                       Bin is a request for RECOVERABILITY, so a recycle failure must
    ///                       not silently escalate to a permanent delete. A caller whose
    ///                       contract allows permanent deletion (a human reviewed each item)
    ///                       opts out explicitly with setRequireRecoverable(false).
    /// @param parent         Parent QObject
    explicit CleanupWorker(const QVector<LeftoverItem>& selectedItems,
                           bool useRecycleBin = false,
                           QObject* parent = nullptr);
    // Join the worker thread while this class's members are still alive (the base
    // ~WorkerBase runs after they are destroyed). See WorkerBase::stopAndJoin.
    ~CleanupWorker() override { stopAndJoin(); }

    CleanupWorker(const CleanupWorker&) = delete;
    CleanupWorker& operator=(const CleanupWorker&) = delete;
    CleanupWorker(CleanupWorker&&) = delete;
    CleanupWorker& operator=(CleanupWorker&&) = delete;

    /// @brief Require RECOVERABLE deletion: when set, a file/folder that cannot be sent to the
    ///        Recycle Bin is reported FAILED and left in place rather than permanently deleted.
    ///        Used by AUTOMATIC (no human review) cleanup so an
    ///        auto-deleted item is always undoable. Must be paired with useRecycleBin=true.
    ///        Configure this BEFORE start(): m_requireRecoverable is read on the worker thread by
    ///        execute() and is not synchronized, so mutating it after the run begins is a data
    ///        race.
    void setRequireRecoverable(bool require) { m_requireRecoverable = require; }

    /// @brief Reads what Windows records about everything still installed (see
    ///        leftover_shared_item_guard.h), once per run, before the first item is touched.
    using SharedEvidenceProvider = std::function<SharedItemEvidence(const SharedEvidenceExclusions&,
                                                                    const std::atomic<bool>&)>;

    /// @brief Replace the live evidence reader (the unit suites hand in fixed evidence, since a
    ///        test may not depend on what is installed where it runs). Configure before start().
    void setSharedEvidenceProvider(SharedEvidenceProvider provider) {
        m_evidence_provider = std::move(provider);
    }

    /// @brief Where the run's change journal goes: a new "run-<random>" folder inside
    ///        @p parentFolder. Empty (the default) is S.A.K.'s own data\uninstall-journal.
    ///        Configure before start().
    void setJournalFolder(const QString& parent_folder) { m_journal_parent = parent_folder; }

    /// @brief The accounts the technician confirmed for this cleanup (owner ruling 2026-11-17):
    ///        another account's leftover (a key under its HKEY_USERS hive, a file in its profile)
    ///        is deleted only when its account is here; any other is left in place and reported.
    ///        Configure before start().
    void setConfirmedAccounts(const QStringList& account_sids) {
        m_confirmed_accounts.clear();
        for (const QString& sid : account_sids) {
            m_confirmed_accounts.insert(sid.toLower());
        }
    }

    /// @brief Whether recoverable-only mode is in effect (defaults to the constructor's
    ///        useRecycleBin). Exposed so a caller -- and the unit suite -- can assert the
    ///        recycle-implies-recoverable invariant rather than assume it.
    [[nodiscard]] bool requireRecoverable() const { return m_requireRecoverable; }

    /// @brief Resolve a Windows system tool (e.g. "sc.exe") to its ABSOLUTE
    ///        @p systemRoot \\System32 path so a same-named binary planted in the app dir / CWD /
    ///        PATH can never run in our stead (CreateProcess resolves a bare program name through
    ///        those first). Returns empty (fail closed) when @p systemRoot is empty; callers then
    ///        refuse to launch the destructive op. Pure; unit-testable.
    [[nodiscard]] static QString systemToolPath(const QString& systemRoot, const QString& exeName);

    /// @brief The absolute System32 path this worker will actually launch @p exeName from.
    ///
    /// Resolved from the OS (GetSystemDirectoryW), never from %SystemRoot% -- that variable is
    /// writable by an unprivileged same-user attacker via HKCU\\Environment and used to be what
    /// fed the elevated sc.exe / schtasks.exe / netsh.exe launches. Exposed so a test can pin
    /// the choice of root; empty means fail closed.
    [[nodiscard]] static QString launchableSystemTool(const QString& exeName);

    /// @brief Handle-verified recursive delete of @p path's tree, exposed as a standalone entry so
    ///        a separate manager (e.g. AiConversationStore's session pruning) can REUSE this exact
    ///        security-critical walk instead of QDir::removeRecursively's string re-resolution. On
    ///        Windows it drives the same per-node open+GetFinalPathNameByHandleW walk cleanup uses,
    ///        so an ancestor-junction swapped in mid-delete is caught at every node (fail closed).
    ///        This is the delete PRIMITIVE, not the policy gate: a caller
    ///        MUST still run the path-deletion screens (filePathDeletionRefusal, reparse re-screen)
    ///        first. Returns true only when the whole tree was removed.
    [[nodiscard]] static bool deleteFolderTreeVerified(const QString& path);

Q_SIGNALS:
    void itemCleaned(const QString& path, bool success);
    /// @brief Exact reason an item was left in place. Emitted before itemCleaned(path, false), so
    ///        GUI and headless callers can surface an actionable error instead of only a count.
    void itemCleanupError(const QString& path, const QString& reason);
    void cleanupComplete(int succeeded, int failed, qint64 bytesRecovered);

    /// @brief The run's change journal (what was recorded before each change, for undo). Emitted
    ///        before cleanupComplete when anything was recorded.
    void journalWritten(const QString& journal_file);

    /// @brief Emitted when recycle-bin mode was requested but recycling failed and
    ///        the items were removed permanently instead. Surfaces the silent
    ///        escalation so the user knows these items are NOT recoverable.
    void recycleFallbackItems(QStringList paths);

protected:
    auto execute() -> std::expected<void, sak::error_code> override;

private:
    QVector<LeftoverItem> m_items;
    SharedEvidenceProvider m_evidence_provider;
    /// What the run's shared-item screen goes by: read once, before the first item.
    SharedItemEvidence m_evidence;
    /// Parent folder of the run's change journal; empty for S.A.K.'s data folder.
    QString m_journal_parent;
    /// The run's change journal, or null with m_journalError saying why it could not be opened.
    std::unique_ptr<UninstallChangeJournal> m_journal;
    /// Whose each path is (user_accounts.h), read once per run.
    AccountPaths m_accounts;
    QSet<QString> m_confirmed_accounts;  ///< lower-case SIDs
    /// The run's hive loader, and the leases of confirmed accounts nobody is signed in to (the
    /// leases go first: they unload through the loader).
    std::unique_ptr<HiveLoader> m_hive_loader;
    std::vector<std::unique_ptr<HiveLease>> m_account_leases;
    QString m_journal_error;
    bool m_useRecycleBin = false;
    bool m_requireRecoverable = false;   ///< Recycle-only: never permanently delete on recycle fail
    QStringList m_recycleFallbackPaths;  ///< Recycle failed -> deleted permanently instead
    QString m_currentItemError;          ///< First actionable failure for the current item

    /// @brief Preserve the first actionable error for the current item and log every failure.
    void noteItemFailure(const QString& reason);

    /// @brief Record @p path as a recycle->permanent fallback when @p fallback.
    void noteRecycleFallback(bool fallback, const QString& path);

    /// Outcome of the shared recycle attempt.
    enum class RecycleOutcome : std::uint8_t {
        Recycled,            ///< Sent to the Recycle Bin (done)
        RefusedRecoverable,  ///< Recoverable-only + could not recycle -> leave in place (failed)
        RefusedRedirected,   ///< Delete-time by-handle re-verify caught a redirect -> refuse
                             ///< (failed)
        FallThrough          ///< Proceed to permanent deletion
    };

    /// Lazy I/O probes for the recycle decision. Each is invoked at most once and only if the
    /// decision actually reaches its branch, so a probe that would touch the filesystem never runs
    /// after an earlier refusal -- this is what keeps decideRecycle side-effect-ordered exactly
    /// like the inline code it replaced.
    struct RecycleProbes {
        std::function<bool()> recoverableAllowed;  ///< volume has a Recycle Bin AND item fits it
        std::function<bool()> redirectSafe;  ///< delete-time by-handle re-verify: not redirected
        std::function<bool()> doRecycle;     ///< perform the shell recycle; true on success
    };

    /// @brief PURE decision core of attemptRecycle: given the two modes and the three lazy probes,
    ///        pick the RecycleOutcome. The invariant it must uphold (R5-G23-7 "recycle means
    ///        recycle"): when @p requireRecoverable is set the result is NEVER FallThrough -- a
    ///        recycle failure leaves the item in place, never escalated to a permanent delete.
    ///        Separated out so the full decision truth table can be exhaustively tested headless
    ///        (TestCleanupWorker), which real SHFileOperation I/O cannot be.
    [[nodiscard]] static RecycleOutcome decideRecycle(const QString& path,
                                                      bool useRecycleBin,
                                                      bool requireRecoverable,
                                                      const RecycleProbes& probes,
                                                      bool& recycleFallback);

    /// @brief Try the Recycle Bin (when enabled), honoring recoverable-only mode. Sets
    ///        @p recycleFallback when a recycle failure falls through to permanent deletion.
    [[nodiscard]] RecycleOutcome attemptRecycle(const QString& path, bool& recycleFallback);

    /// @brief Delete a file through recycle mode or one identity-bound permanent-delete attempt.
    [[nodiscard]] bool deleteFile(const QString& path);

    /// @brief Recycle-or-permanent tail of deleteFile (after the reparse/redirect screens): try the
    ///        Recycle Bin honoring recoverable-only mode, else permanently remove through the
    ///        handle-bound seam. Split out to keep deleteFile within the complexity budget.
    [[nodiscard]] bool recycleOrPermanentFile(const QString& path);

    /// @brief Delete-time re-verification that @p path still resolves to exactly the validated
    ///        target. Between validate and delete, a local attacker can swap an ANCESTOR directory
    ///        into a junction so the same string resolves elsewhere; this opens a handle, reads the
    ///        object's real path (GetFinalPathNameByHandleW), and refuses (false) on a redirect or
    ///        a resolved-to-protected target. See cleanupHandleRedirectRefusal. Failure to open an
    ///        existing object is a refusal, not a license to continue with a lexical/pathname-only
    ///        check.
    [[nodiscard]] bool deleteTimeRedirectSafe(const QString& path);

    /// @brief Permanently unlink a regular file through the shared verified-handle seam.
    [[nodiscard]] bool removeFilePermanent(const QString& path);

    /// Expected identity class for the handle-bound delete. The class is captured by the caller and
    /// re-read from the SAME handle used for deletion, so a file/directory/reparse swap is refused.
    enum class VerifiedDeleteKind : std::uint8_t {
        RegularFile,
        Directory,
        ReparsePoint
    };
    /// @brief Open @p path without following a leaf reparse point, verify final path and object
    ///        class from that handle, then delete through that SAME handle using the Windows 10+
    ///        disposition API. No legacy disposition, chmod, pathname, or reboot retry exists.
    [[nodiscard]] bool deletePathByVerifiedHandle(const QString& path,
                                                  VerifiedDeleteKind expectedKind);

    /// @brief Dispatch cleanup for a single leftover item by type. Re-screens the item against the
    ///        leftover_cleanup_guard denylist FIRST (defense-in-depth) and refuses fail-closed, so
    ///        a caller that bypasses AdvancedUninstallController cannot drive a protected target
    ///        into the destructive syscalls.
    [[nodiscard]] bool cleanSingleItem(const LeftoverItem& item);
    [[nodiscard]] bool cleanStartupEntry(const LeftoverItem& item);

    /// @brief Before the first item: read the shared-item evidence and open the journal.
    void prepareRun();
    /// @brief After the last item: report the journal and the counts.
    void finishRun(int succeeded, int failed, qint64 bytes_recovered);
    /// @brief Lease the hives of the confirmed accounts Windows has not loaded.
    void leaseConfirmedAccounts();
    /// @brief Open the run's change journal (m_journal, or m_journalError).
    void openJournal();
    /// @brief Record @p item in the journal before it changes. Empty when recorded.
    [[nodiscard]] QString recordInJournal(const LeftoverItem& item);

    /// @brief Run the defense-in-depth denylist screen (itemCleanupRefusal) for @p item, then
    ///        dispatch to cleanSingleItem only when allowed; a refused item is logged and reported
    ///        failed (fail-closed) without reaching any destructive syscall.
    [[nodiscard]] bool cleanItemIfAllowed(const LeftoverItem& item);

    /// @brief Per-type denylist refusal for @p item (empty => allowed). Runs the same
    ///        leftover_cleanup_guard screen the controller applies, matched to the item's type, as
    ///        an independent second layer inside the worker.
    [[nodiscard]] static QString itemCleanupRefusal(const LeftoverItem& item);
    /// @brief itemCleanupRefusal, then the shared-item rules against @p evidence: what another
    ///        installed program still uses, by name or by Windows' records, is kept.
    [[nodiscard]] static QString itemCleanupRefusal(const LeftoverItem& item,
                                                    const SharedItemEvidence& evidence);

    /// @brief Delete a folder through recycle mode or the handle-verified recursive walk.
    [[nodiscard]] bool deleteFolder(const QString& path);

    /// @brief Recycle-or-permanent tail of deleteFolder (after the reparse/redirect screens): try
    ///        the Recycle Bin, else permanently remove. Split out to keep deleteFolder within the
    ///        complexity budget.
    [[nodiscard]] bool finishFolderDelete(const QString& path);

    /// @brief Permanently remove a (non-reparse, redirect-verified) folder through a
    ///        HANDLE-VERIFIED recursive delete (each file deleted by verified handle, each subdir
    ///        re-verified, the emptied dir removed by handle) so an ancestor-junction swap
    ///        mid-delete cannot redirect the recursion into a real target.
    [[nodiscard]] bool removeFolderPermanent(const QString& path);

    /// @brief Handle-verified recursive delete of @p path's tree (Windows). Every destructive
    ///        syscall is preceded by an immediate open+GetFinalPathNameByHandleW verification of
    ///        the exact target, so a swapped ancestor is caught at every node (fail-closed).
    [[nodiscard]] bool removeFolderTreeVerified(const QString& path, int depth = 0);
    /// @brief Remove one child during removeFolderTreeVerified: link (symbolic link or junction)
    ///        -> unlink the link only; subdir -> recurse; file -> delete by verified handle. What
    ///        the child is comes from its own directory entry, never from a link's or a .lnk
    ///        shortcut's target. @p depth carries the recursion depth so a pathologically deep tree
    ///        fails closed instead of exhausting the stack.
    [[nodiscard]] bool removeVerifiedFolderEntry(const QString& child,
                                                 bool is_link,
                                                 bool is_directory,
                                                 int depth);
    [[nodiscard]] bool deleteRegistryKey(const QString& fullKeyPath);
    [[nodiscard]] bool deleteRegistryValue(const QString& keyPath, const QString& valueName);
    [[nodiscard]] bool removeService(const QString& serviceName);
    [[nodiscard]] bool removeScheduledTask(const QString& taskName);
    [[nodiscard]] bool removeFirewallRule(const LeftoverItem& item);
};

// -- Compile-Time Invariants -------------------------------------------------

static_assert(std::is_base_of_v<WorkerBase, CleanupWorker>,
              "CleanupWorker must inherit WorkerBase.");
static_assert(!std::is_copy_constructible_v<CleanupWorker>,
              "CleanupWorker must not be copy-constructible.");

}  // namespace sak
