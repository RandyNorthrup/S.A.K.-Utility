// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/hive_lease.h"
#include "sak/system_records.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <memory>

/// @file offline_windows.h
/// @brief What is installed on a Windows that is not running (a dead PC's drive): read, reported,
///        never changed.
///
/// Owner ruling, 2026-11-17: S.A.K. copies the drive's registry hives (SOFTWARE, and each
/// profile's NTUSER.DAT, each with its .LOG1 and .LOG2) into its own data folder, in a folder only
/// Administrators and SYSTEM can open, loads the copies under leases (hive_lease.h), reads them,
/// unloads them and deletes the copies. Only from NTFS: on FAT32 or exFAT no protected folder is
/// possible, so it refuses with a plain message. The drive is only ever read; it is an inventory
/// and report, never a deletion.
namespace sak {

/// One program the offline Windows has registered.
struct OfflineProgram {
    QString account;  ///< the profile folder's name for a per-user program; empty: the machine's
    QString display_name;
    QString display_version;
    QString publisher;
    QString install_location;
    bool wow32 = false;  ///< from the 32-bit view (WOW6432Node)
};

/// What was found on the drive.
struct OfflineInventory {
    QString windows_root;           ///< the drive or folder holding Windows ("E:\\")
    QString file_system;            ///< "NTFS"
    bool read_only_volume = false;  ///< the volume was attached read-only
    QStringList accounts;           ///< the profile folders whose hives were read
    QVector<OfflineProgram> programs;
    QStringList notes;              ///< what could not be read, and why
};

/// What reading an offline Windows needs from this PC. The live one is makeLiveOfflineHost();
/// tests hand in their own.
class OfflineWindowsHost {
public:
    OfflineWindowsHost() = default;
    virtual ~OfflineWindowsHost() = default;
    OfflineWindowsHost(const OfflineWindowsHost&) = delete;
    OfflineWindowsHost& operator=(const OfflineWindowsHost&) = delete;
    OfflineWindowsHost(OfflineWindowsHost&&) = delete;
    OfflineWindowsHost& operator=(OfflineWindowsHost&&) = delete;

    /// The file system of the volume @p root is on ("NTFS", "FAT32", "exFAT"), or empty.
    [[nodiscard]] virtual QString fileSystemOf(const QString& root) const = 0;
    /// Whether that volume is attached read-only.
    [[nodiscard]] virtual bool readOnlyVolume(const QString& root) const = 0;
    /// This Windows' own folder (C:\\Windows): the offline one must not be it.
    [[nodiscard]] virtual QString runningWindowsDirectory() const = 0;
    [[nodiscard]] virtual bool isFile(const QString& path) const = 0;
    /// The names of the folders in @p folder.
    [[nodiscard]] virtual QStringList subfolders(const QString& folder) const = 0;
    /// A new folder in S.A.K.'s data folder only Administrators and SYSTEM can open.
    [[nodiscard]] virtual std::expected<QString, QString> createWorkFolder() = 0;
    /// Copy @p source (read only) to @p target. Empty on success, otherwise why not.
    [[nodiscard]] virtual QString copyFile(const QString& source, const QString& target) = 0;
    /// Delete @p folder and everything in it. Empty on success, otherwise why not.
    [[nodiscard]] virtual QString removeFolder(const QString& folder) = 0;
    [[nodiscard]] virtual HiveLoader& loader() = 0;
    [[nodiscard]] virtual const SystemRecords& records() const = 0;
};

/// The live host (Win32, S.A.K.'s data folder, the live hive loader and registry).
[[nodiscard]] std::unique_ptr<OfflineWindowsHost> makeLiveOfflineHost();

/// Inventory the Windows at @p windowsRoot (a drive "E:\\" or a folder holding "Windows"). Refuses,
/// with why, a root that is not an offline Windows, the running Windows, or one not on NTFS.
/// The copies are deleted and the hives unloaded before it returns, whatever happened.
[[nodiscard]] std::expected<OfflineInventory, QString> inventoryOfflineWindows(
    const QString& windows_root, OfflineWindowsHost& host);

}  // namespace sak
