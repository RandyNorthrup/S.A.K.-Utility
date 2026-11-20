// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file windows_image_servicer.h
/// @brief Brings a UUP-built Windows ISO up to the build that was chosen.
///
/// UUPMediaConverter builds the ISO from the base image only: it never installs the update
/// packages the UUP set carries (its desktop-convert says so, and its IntegrateUpdates flag is
/// never read). A chosen 26300.10066 therefore came out as 26100.1. This module installs those
/// packages with the host's DISM, in Microsoft's documented order (media dynamic update):
///   1. WinRE (taken from install.wim): the cumulative update, then the Safe OS update, cleaned up;
///   2. every install.wim image: the cumulative update (DISM applies its checkpoint updates from
///   the
///      same folder first), the enablement package, the serviced WinRE, cleanup, then .NET;
///   3. boot.wim images 1 and 2: the cumulative update, cleaned up;
///   4. the Setup dynamic update, expanded into sources.
/// The images are exported (which drops what the updates replaced), the ISO is mastered again with
/// the bundled cdimage, and then the build-match gate reads every install.wim image back: an ISO
/// whose images do not report the chosen build (Version 10.0.<build>, ServicePack Build
/// <revision>) or the chosen editions is refused, never placed.
///
/// Everything happens in this run's own folder (data\temp\run-*), inside the program's folder; a
/// run that fails or is cancelled discards any mounted image and leaves nothing behind.

#include "sak/app_paths.h"
#include "sak/process_runner.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>
#include <optional>

namespace sak::windows_image {

/// A Windows build as UUP dump names it: "26300.10066".
struct Build {
    int build{0};
    int revision{0};
    [[nodiscard]] QString text() const;
};

[[nodiscard]] std::optional<Build> parseBuild(const QString& text);

/// The build a release's image is before its updates: an enablement-package release shares its
/// base's image (26200 and 26300 are 26100 with an enablement package, 22631 is 22621, 19045 is
/// 19041); any other build is its own base.
[[nodiscard]] int baseBuildOf(int build);

/// The update packages a UUP set carries, by what they are (absolute paths).
struct UpdatePackages {
    QString target_lcu;           ///< The cumulative update the chosen build is (.msu)
    QStringList checkpoint_lcus;  ///< Earlier checkpoint cumulative updates (.msu)
    QStringList enablement;       ///< Enablement packages (.cab): 26300 on the 26100 base
    QString safe_os;              ///< Safe OS dynamic update (.cab), for WinRE
    QString setup_du;             ///< Setup dynamic update (.cab), expanded into sources
    QStringList dotnet;           ///< .NET cumulative updates (.cab)
    [[nodiscard]] bool isEmpty() const;
};

/// Sort the packages in a UUP set. @p uup_files are the set's file paths; @p metadata_names are
/// the names inside its AggregatedMetadata cab, which say what each KB is:
/// outer.AggregatedMetadata_KB<n>.cab (a cumulative update; the newest is the target, the others
/// its checkpoints), EKBUpdateCompDB_KB<n> (enablement), SafeOSDUCompDB_KB<n>, SetupDUCompDB_KB<n>.
/// .NET updates are named ...-NDP<version>.cab. A KB the metadata names that is not in the set,
/// or a Windows update file in the set that the metadata does not explain, fails closed.
[[nodiscard]] std::expected<UpdatePackages, QString> classifyUpdates(
    const QStringList& uup_files, const QStringList& metadata_names);

/// One image of a WIM as `DISM /Get-WimInfo /WimFile:<wim> /Index:<n>` describes it.
struct WimImage {
    int index{0};
    QString name;
    QString edition;   ///< "Professional", "Core", ...
    QString version;   ///< "10.0.26300"
    int sp_build{-1};  ///< "ServicePack Build" (the revision): 10066
};

/// Parse one /Get-WimInfo /Index:<n> report. Nothing when a field is missing.
[[nodiscard]] std::optional<WimImage> parseWimImage(const QString& dism_output);
/// The indexes a /Get-WimInfo report without /Index lists.
[[nodiscard]] QList<int> parseWimIndexes(const QString& dism_output);

/// The build-match gate: every image reports Version 10.0.<build> and ServicePack Build
/// <revision> of @p expected. The error names the first image that does not, and what it is.
[[nodiscard]] std::expected<void, QString> buildMatches(const QList<WimImage>& images,
                                                        const Build& expected);
/// The images to remove so only the chosen editions are left, highest index first (DISM renumbers
/// the images after the one it deletes). Nothing when @p chosen has one edition or none: then the
/// converter was told the edition and built only it.
[[nodiscard]] QList<int> imagesToRemove(const QList<WimImage>& images, const QStringList& chosen);
/// Every chosen edition (UUP dump's codes: "professional", "core", ...) is in the images.
[[nodiscard]] std::expected<void, QString> editionsMatch(const QList<WimImage>& images,
                                                         const QStringList& chosen);

/// Whether the host's DISM (its file version's build) can service an image of @p image_build. A
/// DISM older than the image cannot install its servicing stack (a Windows 10 host and a 24H2
/// image): servicing then copies the DISM of the build itself out of its Windows Setup image
/// (boot.wim image 2) into the run folder and uses that; only if that fails too is the build
/// refused, with this reason.
[[nodiscard]] std::expected<void, QString> hostDismCanService(int host_dism_build, int image_build);

/// The build in an executable's version resource (dism.exe 10.0.26100.5074 -> 26100); 0 when it
/// cannot be read.
[[nodiscard]] int executableBuild(const QString& path);

/// Copy the DISM of a Windows image (dism.exe, its Dism folder of providers, and the System32
/// libraries DISM loads that a host may hold older) from that image's @p system32 into @p into.
/// An image without dism.exe or its Dism folder is refused; a library it does not have is skipped.
[[nodiscard]] std::expected<void, QString> copySetupDism(const QString& system32,
                                                         const QString& into);

/// The DISM command line servicing runs for @p args, with /English first, or why it is refused.
/// Servicing works on image files and nothing else: exactly one of /Mount-Image, /Unmount-Image,
/// /Add-Package, /Cleanup-Image, /Export-Image or /Get-WimInfo, with only the options those take
/// here, and /LogPath:<work_folder>\servicing.log added to every one (DISM's log stays in the
/// program's folder, not C:\Windows\Logs\DISM); every path inside @p work_folder (the run folder's
/// servicing folder), except a package,
/// which may also come from @p uup_folder; /Add-Package and /Cleanup-Image only with a /ScratchDir
/// in @p work_folder. /Online, /Apply-Image, any other command, and any volume, device or path
/// outside those folders are refused, so a mistake here can never reach the running Windows or a
/// disk.
[[nodiscard]] std::expected<QStringList, QString> dismArguments(const QStringList& args,
                                                                const QString& work_folder,
                                                                const QString& uup_folder,
                                                                const QString& mount_folder);

/// The mount folders DISM /Get-MountedWimInfo lists ("Mount Dir : <folder>"), in its order.
[[nodiscard]] QStringList parseMountedImageFolders(const QString& dism_output);

/// The DISM command line that discards a mount an earlier S.A.K. run left behind, or why not:
/// only a mount folder below @p temp_root, the program's own data\temp, is ever touched, so other
/// programs' mounts are left alone. Never /Cleanup-Mountpoints, which reaches every mount on the
/// PC.
/// Its log goes to dismLogFile(@p work_folder).
[[nodiscard]] std::expected<QStringList, QString> staleMountDiscardArguments(
    const QString& mount_folder, const QString& temp_root, const QString& work_folder);

/// Where every DISM call servicing makes writes its log: servicing.log in @p work_folder (not
/// "dism.log": the test hardware guard refuses a command line with the word dism, and the fake-tool
/// tests run DISM's command lines through it).
[[nodiscard]] QString dismLogFile(const QString& work_folder);

/// The longest path driver staging works with inside a mounted image, relative to the mount
/// folder: 159 characters (a WinSxS driver component,
/// amd64_product-onecore__du.._avrcptransport.inf_
/// ..._10.0.26100.10066_none_...\r\Microsoft.Bluetooth.AvrcpTransport.sys), measured on testpc2
/// (2026-11-17) after KB5043080 and KB5132057 went into 26100.1's install.wim. The driver store's
/// longest is 145, \Windows\INF's 100, and the longest helloface path 154. Driver staging is the
/// step that does not take longer paths: with the mount folder at 116 characters it failed
/// (helloface.inf, 0x8007000d, "the specified image is no longer serviceable"), at 17 it did not.
/// The image's longest file overall (240, a .NET assembly) is not the limit: CBS writes it at any
/// depth (it was written in the 116-character run). A drive letter mapped onto the folder
/// (DefineDosDevice, as SUBST does) does not help either: DISM's mount service cannot see a letter
/// defined in the caller's logon session (testpc2: "RpcCommAddImage: the system cannot find the
/// path specified").
inline constexpr int kLongestPathInUpdatedImage = 159;
inline constexpr int kMountPathMarginChars = 20;    ///< Room for a later update's longer names
inline constexpr int kWindowsPathLimitChars = 259;  ///< MAX_PATH less its terminating NUL
inline constexpr int kMaxMountPathChars = kWindowsPathLimitChars - kLongestPathInUpdatedImage -
                                          kMountPathMarginChars;

/// The servicing folder made for one run in @p run_folder: "s" and 4 random hex digits, a name
/// not already there (scratch, packages and DISM's log; the image is mounted elsewhere).
[[nodiscard]] QString newServicingFolder(const QString& run_folder);

/// The mount folder servicing would use in @p temp_root (data\temp), at its longest: m and 4 hex
/// digits (app_paths::createRunMountFolder).
[[nodiscard]] QString longestMountFolder(const QString& temp_root);

/// Why a build that installs updates cannot run with @p temp_root as its data\temp, or empty: its
/// mount folder would be longer than kMaxMountPathChars. Says the length, the limit and the fix.
[[nodiscard]] QString mountPathRefusal(const QString& temp_root);

/// Why a UUP build cannot run from a data folder on a volume whose file system is @p file_system
/// (as QStorageInfo names it), or empty: only NTFS can hold the converter's virtual disk and a
/// mounted Windows image, so FAT32, exFAT, ReFS and a file system that cannot be read are refused,
/// before anything is downloaded.
[[nodiscard]] QString fileSystemRefusal(const QString& file_system);

/// Free space servicing needs on the program's drive, beyond the UUP set itself: the base ISO,
/// its unpacked media, a mounted image with DISM's scratch, the exported images and the new ISO.
[[nodiscard]] qint64 servicingScratchBytes(qint64 uup_set_bytes);

/// cdimage's command line to master @p media into @p iso, bootable on BIOS (etfsboot.com) and
/// UEFI (efisys.bin), UDF 1.02, with volume label @p label.
[[nodiscard]] QStringList cdimageArguments(const QString& media,
                                           const QString& iso,
                                           const QString& label);

/// The tools a servicing run uses, by full path.
struct Tools {
    QString dism;       ///< System32\dism.exe
    QString expand;     ///< System32\expand.exe
    QString seven_zip;  ///< The bundled 7z.exe
    QString cdimage;    ///< The bundled cdimage.exe
    int dism_build{0};  ///< dism.exe's own build (executableBuild)
};

struct ServicingJob {
    QString base_iso;     ///< UUPMediaConverter's ISO (the base build)
    QString uup_folder;   ///< The UUP set it was built from
    QString work_folder;  ///< A new folder in the run folder; removed by the caller
    /// Where the images are mounted: data\temp\m<4 hex> (app_paths::createRunMountFolder), short
    /// so driver staging stays inside Windows' path limit; made, held and removed by the caller.
    QString mount_folder;
    QString serviced_iso;  ///< Where the serviced ISO is written
    QString temp_root;     ///< The program's data\temp: where a stale S.A.K. mount can be
    Build expected;        ///< The build that was chosen
    QStringList editions;  ///< The editions that were chosen (UUP dump codes)
    Tools tools;
};

/// The most one DISM call that changes an image (an /Add-Package, a cleanup, an /Unmount-Image
/// /Commit) may take before it is stopped and the step fails. It guards only against a DISM that
/// hangs: S.A.K. puts no limit on a whole build. The longest call measured was install.wim's
/// /Unmount-Image /Commit, 64-85 minutes in a 4 GB VM under load (lane L11, 2026-11-17), which was
/// near half of the 3 hours this limit was; a PC with a slow hard disk could pass 3 hours, so it is
/// 6 hours (coordinator, 2026-11-18).
inline constexpr int kDismCallTimeoutMs = 6 * 60 * 60 * 1000;

/// How long a tool's own helpers may run on after the tool exits (DISM's, after a mount, on
/// testpc2) before they are stopped and the step fails.
inline constexpr int kToolHelperWaitMs = 2 * 60 * 1000;

/// A step on the mount folder @p folder: nothing, or why it was refused.
using MountFolderStep = std::function<std::expected<void, QString>(const QString& folder)>;
/// After the image mounted at @p folder was unmounted: the folder for the next mount, or why not.
using NextMountFolder = std::function<std::expected<QString, QString>(const QString& folder)>;

struct ServicingCallbacks {
    std::function<void(const QString& status, int percent)> progress;
    CancelCheck cancelled;
    int helper_wait_ms{kToolHelperWaitMs};  ///< kToolHelperWaitMs; a test shortens it
    /// Right before each /Mount-Image at the job's mount folder: S.A.K. lets go of its hold on the
    /// folder, after checking it is still the folder it made (app_paths::releaseRunMountFolder).
    /// DISM cannot unmount from a folder S.A.K. holds open (0xc1420117, testpc2, 2026-11-17). A
    /// refusal stops the run before anything is mounted.
    MountFolderStep before_mount;
    /// Right after each /Mount-Image there that succeeded: the folder, not held during the mount,
    /// must still be the one S.A.K. made (app_paths::checkRunMountFolder). A refusal discards the
    /// image at once and stops the run.
    MountFolderStep after_mount;
    /// After each unmount that succeeded: the folder is removed and a new one made for the next
    /// mount (app_paths::replaceRunMountFolder), since DISM's unmount of a real image can leave a
    /// new, unprotected folder under the name (testpc2, 2026-11-17). Every later DISM call may name
    /// only the new folder. A refusal stops the run.
    NextMountFolder next_mount_folder;
};

/// What the gate read from the finished ISO, for the log and the completion message.
struct ServicingReport {
    QList<WimImage> images;
    QStringList packages;          ///< The packages installed, by KB
    bool updated{false};           ///< False when the set carried no update packages (a base build)
    QStringList recovered_mounts;  ///< Mounts an earlier S.A.K. run left, discarded first
    bool remastered{false};        ///< The ISO was written again (updates, or editions not chosen
                             ///< removed); job.serviced_iso holds it. Otherwise base_iso stands.
};

/// Service @p job's ISO and write the result at job.serviced_iso. Blocking; run it off the GUI
/// thread. An ISO that fails the build-match gate is an error, never a result.
[[nodiscard]] std::expected<ServicingReport, QString> serviceIso(
    const ServicingJob& job, const ServicingCallbacks& callbacks);

}  // namespace sak::windows_image
