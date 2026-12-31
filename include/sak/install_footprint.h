// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/advanced_uninstall_types.h"
#include "sak/install_record_parsers.h"
#include "sak/system_records.h"

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>

/// @file install_footprint.h
/// @brief What a program's installer recorded it put on the PC, read BEFORE its uninstaller runs.
///
/// An uninstaller removes the records it works from (Windows Installer forgets the product, an
/// Inno Setup log is deleted with its folder), so the footprint is captured first and compared
/// with the PC afterwards: what is still there is a leftover the installer itself named, and
/// after a cleanup the same comparison says what could not be removed. Sources, each read narrow:
///
/// - Windows Installer's component database, for the ONE account the program is installed for
///   (the machine, S-1-5-18, or the account whose hive holds a per-user entry). A product that
///   account has no record of is refused; other accounts' records are never read in its place.
/// - A Burn bundle's hidden packages, from the dependency keys that name the bundle.
/// - An Inno Setup unins###.dat beside the uninstaller or in the install folder.
/// - An NSIS AdvUninstLog uninstall.log, when the uninstaller is NSIS's.
/// - App Paths entries whose program lies in the footprint's folders.
///
/// A log a machine-wide program left where an ordinary account could change it is refused. A
/// per-user program's footprint is held to that account's own profile and HKCU. Every resulting
/// item still goes through the shared-item rules before anything can delete it.
namespace sak {

/// What the installer recorded, as the PC had it before the uninstall.
struct InstallFootprint {
    QString program_name;
    QString uninstall_key_path;
    bool per_user = false;
    QString account_sid;        ///< whose records were read ("S-1-5-18" for the machine)
    QString profile_folder;     ///< a per-user program's own profile, where its footprint must be
    QStringList product_codes;  ///< the Windows Installer products read ("{GUID}")
    QStringList files;          ///< recorded files that existed when captured
    InstallRoots roots;         ///< those files reduced to folders and loose files
    QVector<RecordedRegistryEntry> registry;  ///< recorded keys and values that existed
    QStringList sources;  ///< what was read, for the report ("Windows Installer: 41 files")
    QStringList refused;  ///< what was not used, and why
    QDateTime captured_at;

    [[nodiscard]] bool isEmpty() const {
        return files.isEmpty() && roots.folders.isEmpty() && registry.isEmpty();
    }
};

/// The Windows Installer product code an Uninstall entry names: the GUID in an MsiExec uninstall
/// string, else the entry's own key name when that is a GUID (a Burn bundle's code is too).
[[nodiscard]] QString windowsInstallerProductCodeOf(const ProgramInfo& program);

/// Capture @p program's footprint from @p records. Never writes anything. Stops early, with what
/// it has and a note, when @p stopRequested is set.
[[nodiscard]] InstallFootprint captureInstallFootprint(const ProgramInfo& program,
                                                       const SystemRecords& records,
                                                       const std::atomic<bool>& stop_requested);

/// The full key path of @p entry as the 64-bit registry API reaches it: a 32-bit-view record of
/// HKLM\Software, or a Classes key WOW64 redirects (CLSID, Interface, DirectShow, Media Type,
/// MediaFoundation), gets its WOW6432Node.
[[nodiscard]] QString explicitRegistryPath(const RecordedRegistryEntry& entry);

/// What of @p footprint is still on the PC, as leftover items: each recorded folder that exists,
/// each loose file that exists, each recorded key or value that exists. Risk is left Review; the
/// scanner classifies them and the shared-item rules decide what may be deleted.
[[nodiscard]] QVector<LeftoverItem> footprintLeftovers(const InstallFootprint& footprint,
                                                       const SystemRecords& records);

/// After a cleanup: what the installer recorded that is still there.
struct FootprintVerification {
    int checked = 0;        ///< folders, loose files and registry entries looked at
    QStringList remaining;  ///< each still present, as a path or full key path (and value)
    [[nodiscard]] bool clean() const { return remaining.isEmpty(); }
};

/// Re-check every part of @p footprint against @p records and say what is still present.
[[nodiscard]] FootprintVerification verifyFootprintRemoved(const InstallFootprint& footprint,
                                                           const SystemRecords& records);

/// The footprints captured this session, so a cleanup run separately from its uninstall (the
/// headless software.clean_leftovers) can verify what it removed. Thread-safe.
class InstallFootprintStore {
public:
    static InstallFootprintStore& instance();
    void remember(const InstallFootprint& footprint);
    /// Every footprint that names one of @p items (by folder, loose file or registry entry).
    [[nodiscard]] QVector<InstallFootprint> footprintsFor(const QVector<LeftoverItem>& items) const;
    void clear();

private:
    InstallFootprintStore() = default;
    mutable QMutex m_mutex;
    QHash<QString, InstallFootprint> m_footprints;
};

}  // namespace sak
