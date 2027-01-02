// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/no_follow_fs.h"
#include "sak/run_virtual_disks.h"

#include <QHash>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <utility>

namespace sak::app_paths {

[[nodiscard]] QString applicationDirectory();
[[nodiscard]] bool isPackaged();
/// The data root, decided once per process by initializeDataRoot(); empty if it failed.
[[nodiscard]] QString dataRoot();
/// Decide the data root once (thread-safe; later calls return the same answer): data/ beside
/// the program, created and write-probed once -- or, for a packaged (MSIX) install, the
/// per-user location. There is no fallback: an unwritable portable folder is an error whose
/// text tells the user what to do. main() calls this before anything touches data/.
[[nodiscard]] std::expected<QString, QString> initializeDataRoot();
/// Pure decision behind initializeDataRoot(), testable without touching the real folders.
[[nodiscard]] std::expected<QString, QString> decideDataRoot(
    bool packaged,
    const QString& app_dir,
    const QString& per_user_location,
    const std::function<bool(const QString&)>& writable);
/// The folder @p name under the data root ("logs", "temp"), created when missing, opened and held
/// without following a link: the program's own folder is the anchor, and "data" and @p name below
/// it must be ordinary folders. What an elevated process writes into its own data folder goes
/// through this, since that folder can be on a drive other accounts can write to.
[[nodiscard]] std::expected<no_follow::HeldDirectory, QString> openDataSubdirectory(
    const QString& name);
[[nodiscard]] QString configDirectory();
[[nodiscard]] QString configFilePath();
/// UI state (see sak::PortableSettings): data/config/ui_state.ini, never the registry.
[[nodiscard]] QString uiStateFilePath();
[[nodiscard]] QString logsDirectory();
/// Directory for crash minidumps + summaries (a sibling of logs under the data root).
[[nodiscard]] QString crashesDirectory();
[[nodiscard]] QString tempDirectory();
/// This run's temporary folder, data/temp/run-<pid>-<32 random hex>, or empty before
/// establishSessionTempDirectory(). TMP and TEMP point here for the whole process, so Qt's
/// QDir::tempPath() and every child process use it (owner, 2026-11-11: nothing of ours lives on the
/// PC outside the program's folder, not even temporarily).
[[nodiscard]] QString sessionTempDirectory();
/// Create this run's temporary folder (fresh random name, fail-if-exists, opened and held without
/// following a link; on a volume that keeps ACLs, a protected DACL: SYSTEM, Administrators and,
/// when not elevated, the person running it) and point TMP and TEMP at it. Called once at startup
/// by the application and the elevated helper; later calls return the same folder.
[[nodiscard]] std::expected<QString, QString> establishSessionTempDirectory();
/// @p environment with TMP and TEMP set to sessionTempDirectory() (established on demand).
[[nodiscard]] QProcessEnvironment withSessionTemp(QProcessEnvironment environment);
/// A new file @p name in this run's temporary folder holding @p bytes, held read-only
/// (no_follow::writeHeldReadOnlyFile): for a script a tool reads by name, such as diskpart /s.
/// Returns the hold and the file's path; close the hold, then remove the file.
[[nodiscard]] std::expected<std::pair<no_follow::UniqueHandle, QString>, QString>
writeHeldSessionTempFile(const QString& name, const QByteArray& bytes);
/// Remove this run's temporary folder (at exit) without following any link in it. The working
/// directory leaves the data folder first (leaveDataFolderAsWorkingDirectory): Windows does not
/// delete a folder that is a working directory.
void removeSessionTempDirectory();
/// When the working directory is the data folder or a folder below it (the web host starts
/// QtWebEngine in one, W-D7), set it back to the Windows system folder, the value an elevated
/// start hardens it to. Anything else is left as it is.
void leaveDataFolderAsWorkingDirectory();
/// Record the working directory as it is now. main() calls it once, right after
/// hardenProcessStart (System32 when elevated, the folder S.A.K. was started from otherwise);
/// later calls change nothing.
void captureChildWorkingDirectory();
/// The working directory every program S.A.K. starts is given explicitly (W-D9): the one
/// captureChildWorkingDirectory recorded, or the Windows system folder before that. Never
/// S.A.K.'s own working directory of the moment, which is the run folder's webwd while a page's
/// QtWebEngine objects are made (W-D7).
[[nodiscard]] QString childWorkingDirectory();
/// The folder @p name in this run's temporary folder (established on demand), made by the first
/// call and refused when that name is already taken there, by a link too. It gets the run folder's
/// protected DACL (SYSTEM and Administrators, plus the person running it when not elevated)
/// followed by @p extra_aces (SDDL allow entries; the caller's to keep read-only). Held for the
/// rest of the run and removed with the run folder; a later call returns the same path. Nothing of
/// it outlives the run, so a run as administrator, by another account or on another PC never
/// leaves a folder behind that this one cannot open.
[[nodiscard]] std::expected<QString, QString> establishRunSubfolder(const QString& name,
                                                                    const QStringList& extra_aces);
/// Pure: the run folders in @p entries ("run-<pid>-<hex>", and 0.9.2's "session-<pid>") whose
/// process is gone (never @p own_pid).
[[nodiscard]] QStringList staleSessionTempDirectories(const QStringList& entries,
                                                      qint64 own_pid,
                                                      const std::function<bool(qint64)>& alive);
/// A new folder for a Windows image mount, data/temp/m<4 hex>: directly in data/temp, not in the
/// run folder, so the path an image is mounted at stays short (windows_image::kMaxMountPathChars).
/// Made with the run folder's protected permissions, held until an image is mounted there
/// (releaseRunMountFolder), never used for a second mount (replaceRunMountFolder), and recorded
/// as
/// "<name>.mount" in this run's folder, which is how a later start knows whose it was.
[[nodiscard]] std::expected<QString, QString> createRunMountFolder();
inline constexpr const char* kMountFolderPrefix = "m";  ///< createRunMountFolder's name: "m" ...
inline constexpr int kMountFolderRandomHexDigits = 4;   ///< ... and 4 random hex digits
/// Let go of the hold on a mount folder createRunMountFolder made, right before DISM mounts an
/// image there: DISM cannot unmount from a folder S.A.K. holds open (0xc1420117, testpc2,
/// 2026-11-17). Refused unless the name is still the folder this run made (the same file identity,
/// read without following a link, so a junction or another folder put in its place is refused).
[[nodiscard]] std::expected<void, QString> releaseRunMountFolder(const QString& path);
/// Right after DISM mounted an image there (the folder was not held for the mount): refused unless
/// the name is still the folder this run made, by the same check.
[[nodiscard]] std::expected<void, QString> checkRunMountFolder(const QString& path);
/// After the image mounted at @p path was unmounted: remove that folder and its record, and make,
/// hold and record a new one for the next mount, whose path is returned. DISM's unmount of a real
/// image can leave a new folder under the name with an inherited DACL (testpc2, 2026-11-17), so a
/// folder an image was mounted at is never used again. Refused, and nothing removed, when the name
/// is a link or anything is in the folder.
[[nodiscard]] std::expected<QString, QString> replaceRunMountFolder(const QString& path);
/// The step at which createRunMountFolder is made to fail, by a test
/// (setMountFolderFaultForTesting).
enum class MountFolderFault : std::uint8_t {
    None,      ///< the product: nothing is made to fail
    Record,    ///< the mount folder's record in the run folder cannot be written
    Identity,  ///< the new mount folder's identity cannot be read
};

#ifdef SAK_CORE_TEST_HOOKS
/// Test-only: createRunMountFolder fails at @p fault from now on (None puts the product back), and
/// @p before_discard sees the folder it made just before it is removed again.
void setMountFolderFaultForTesting(MountFolderFault fault,
                                   std::function<void(const QString&)> before_discard = {});
#endif  // SAK_CORE_TEST_HOOKS

/// Let go of a folder createRunMountFolder made and remove it and its record.
void removeRunMountFolder(const QString& path);
/// Pure: the mount folders in @p entries (m<4 hex>) whose run is gone: @p owner_of names the run
/// folder that records each, and one no run folder records is gone with its run. Never @p
/// own_pid's.
[[nodiscard]] QStringList staleMountFolders(const QStringList& entries,
                                            const QHash<QString, QString>& owner_of,
                                            qint64 own_pid,
                                            const std::function<bool(qint64)>& alive);
/// Record that this run uses @p entry, a folder directly in data/temp (the UUP workspace), for work
/// that attaches a virtual disk (UUPMediaConverter's): "<entry>.vdisk" in this run's folder, which
/// is how a later start knows whose a disk left attached below it was.
[[nodiscard]] std::expected<void, QString> recordRunVirtualDiskUse(const QString& entry);
/// Remove recordRunVirtualDiskUse's record: the work that attached a disk there has ended.
void releaseRunVirtualDiskUse(const QString& entry);
/// Pure: whether @p entry, a name directly in data/temp, belongs to a run that is gone: a run
/// folder whose process is gone, or a folder every run that records it (@p recorded_by) is gone
/// from, or one no run records (its run, and the record, are already gone). Never @p own_pid's.
[[nodiscard]] bool entryOfGoneRun(const QString& entry,
                                  const QHash<QString, QStringList>& recorded_by,
                                  qint64 own_pid,
                                  const std::function<bool(qint64)>& alive);
/// When elevated (detaching needs it): detach the virtual disks runs that are gone left attached
/// below data/temp (run_virtual_disks::detachStaleDisks). At start, inside
/// removeStaleSessionTempDirectories, and before a build converts. Returns how many.
int detachStaleRunVirtualDisks();
/// detachStaleRunVirtualDisks() with @p windows's list and detach calls (elevated or not): the
/// runs' records decide which disks are stale.
int detachStaleRunVirtualDisks(const run_virtual_disks::Sweep& windows);
/// Remove the run folders earlier runs left behind (a crash skips the exit cleanup), without
/// following any link. Only run folders of processes that are gone, and the mount folders they
/// recorded; nothing else in data/temp. First, the virtual disks those runs left attached are
/// detached (detachStaleRunVirtualDisks), while the run folders that record them are still there.
int removeStaleSessionTempDirectories();
[[nodiscard]] bool ensureDirectory(const QString& path);

/// The folder @p path held without following a link, for S.A.K. to write in (owner ruling
/// 2026-11-11). Inside the data root it is reached through openDataSubdirectory() and descended one
/// checked component at a time, so neither "data", the folder below it nor anything further down
/// may be a link, while a portable copy reached through a junction ABOVE its own folder still
/// works. Any other path (a folder the person picked, a test's own folder) is opened with
/// HeldDirectory::open, which refuses a link anywhere on the way. With @p create, missing
/// components are created, each checked as it is made; without it a missing folder is an error,
/// except that the folder directly under the data root is always created (openDataSubdirectory).
[[nodiscard]] std::expected<no_follow::HeldDirectory, QString> holdFolder(const QString& path,
                                                                          bool create);

/// QSaveFile's job without following a link: a no_follow::StagedFile for the file @p path, in its
/// folder held by holdFolder() (which must exist). Write to device(), then publish():
/// Publish::ReplaceName replaces the name as QSaveFile::commit() did (a link there is replaced,
/// never written through); Publish::NoReplace refuses a name that someone made meanwhile.
[[nodiscard]] std::expected<no_follow::StagedFile, QString> stageFile(const QString& path);

/// Write @p bytes as the whole of the file @p path through stageFile() and publish it with
/// @p mode. A reader sees the old file or the new one, never half.
[[nodiscard]] std::expected<void, QString> saveFile(
    const QString& path,
    const QByteArray& bytes,
    no_follow::Publish mode = no_follow::Publish::ReplaceName);

}  // namespace sak::app_paths
