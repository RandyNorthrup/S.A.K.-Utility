// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file run_virtual_disks.h
/// @brief Detaches a virtual disk an S.A.K. run that is gone left attached below data\temp.
///
/// UUPMediaConverter attaches a virtual disk backed by a file in its work folder
/// (data\temp\sak_uup_<id>\c\<number>, a VHD with no extension) while it builds the ISO. When
/// S.A.K. is killed during the conversion, the converter goes with it (kill-on-close Job) but the
/// disk stays attached, holds its file, and the next build cannot clear the folder (Windows error
/// 32). So at start, and before a build converts, a disk is detached when, and only when:
///  - the file behind it, opened and resolved through a handle with every link followed
///    (no_follow::finalPathOfHandle), is below THIS install's data\temp, compared without case and
///    only at a separator ("data\temp2" is not below "data\temp"), so a junction under data\temp
///    that points elsewhere leads to a path outside it and is refused;
///  - the run that used it is gone (app_paths::entryOfGoneRun): never a live run's disk;
///  - every folder from data\temp down to the file opens strictly (no link on the way, held while
///    the disk is detached), and the file itself is not a link;
///  - Windows opens it as a VHD, the only kind S.A.K.'s tools attach (another kind is refused).
/// A disk backed anywhere else (a VM's, another tool's, the person's own) is never touched.

#include "sak/no_follow_fs.h"

#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace sak::run_virtual_disks {

/// Pure: @p real_path relative to @p real_root ("sak_uup_x\c\3", '\' separated) when it is strictly
/// below it, or empty. Both are real paths (finalPathOfHandle); case is ignored, and the root ends
/// only at a separator.
[[nodiscard]] QString relativeBelow(const QString& real_path, const QString& real_root);

/// The file behind every virtual disk (VHD, VHDX, ISO) attached on this PC, as Windows names it
/// (GetAllAttachedVirtualDiskPhysicalPaths, which, measured on testpc2 on 2026-11-17, lists the
/// backing files, such as "W:\l11\vprobe\c\3", not \\.\PhysicalDriveN). A PC that has attached
/// none since it started has an empty list (listFailure).
[[nodiscard]] std::expected<QStringList, QString> attachedVirtualDiskFiles();

/// Pure: what GetAllAttachedVirtualDiskPhysicalPaths failing with the Windows error @p result
/// means. Windows' virtual disk driver (the vhdmp service) starts on demand, at the first attach,
/// and until then the call fails with ERROR_PATH_NOT_FOUND (3; GitHub's Windows Server 2022
/// runner, 2026-11-28). No virtual disk can be attached while that driver is stopped, so that
/// failure is an empty list when @p driver_stopped says it is stopped. Any other failure, or that
/// one while the driver runs or its state could not be read (nullopt), is the error.
[[nodiscard]] std::expected<QStringList, QString> listFailure(std::uint32_t result,
                                                              std::optional<bool> driver_stopped);

/// Detach the virtual disk backed by the file @p path: OpenVirtualDisk as a VHD (the type given,
/// since the converter's file has no extension; Windows refuses to open another kind of disk so),
/// then DetachVirtualDisk.
[[nodiscard]] std::expected<void, QString> detachVhd(const QString& path);

/// What a sweep needs: who used what (app_paths), and the Windows calls, which tests replace.
struct Sweep {
    /// True when the entry directly in data\temp that holds a disk's file belongs to a run that is
    /// gone (app_paths::entryOfGoneRun with the runs' records).
    std::function<bool(const QString& entry)> gone;
    std::function<std::expected<QStringList, QString>()> list = attachedVirtualDiskFiles;
    std::function<std::expected<void, QString>(const QString& path)> detach = detachVhd;
};

/// Detach every virtual disk a gone run left attached below @p temp_root (data\temp, held), as the
/// file comment says. Each detach is logged with the file's path relative to data\temp. Returns
/// those relative paths; a disk that cannot be listed or detached is logged and left.
[[nodiscard]] QStringList detachStaleDisks(const no_follow::HeldDirectory& temp_root,
                                           const Sweep& sweep);

}  // namespace sak::run_virtual_disks
