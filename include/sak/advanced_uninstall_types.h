// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_uninstall_types.h
/// @brief Shared data types for the Advanced Uninstall Panel

#pragma once

#include <QDateTime>
#include <QImage>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <type_traits>

namespace sak {

// -- ProgramInfo -------------------------------------------------------------

/// @brief Comprehensive information about an installed program
struct ProgramInfo {
    // Identity
    QString displayName;
    QString publisher;
    QString displayVersion;
    QString installDate;  ///< YYYYMMDD or localized

    // Paths
    QString installLocation;
    QString uninstallString;
    QString quietUninstallString;
    QString modifyPath;
    QString displayIcon;  ///< Path to icon resource

    // Registry
    QString registryKeyPath;  ///< Full registry key path

    // Metadata
    qint64 estimatedSizeKB = 0;  ///< From registry EstimatedSize
    /// Size in bytes as the installer recorded it (registry EstimatedSize); 0 when it recorded
    /// none. Enumeration never walks the install folder -- see measureFolderBytes.
    qint64 actualSizeBytes = 0;

    // Classification
    enum class Source : std::uint8_t {
        RegistryHKLM,
        RegistryHKLM_WOW64,
        RegistryHKCU,
        UWP,
        Provisioned,
        RegistryHKU,  ///< another signed-in account's hive, read through HKEY_USERS\<SID>
    };
    Source source = Source::RegistryHKLM;

    // UWP-specific
    QString packageFamilyName;
    QString packageFullName;

    // Status
    bool isSystemComponent = false;
    bool isOrphaned = false;
    bool isBloatware = false;

    // Icon cache -- stored as QImage for thread safety (QPixmap is GUI-thread only)
    QImage cachedImage;
};

// -- ScanLevel ---------------------------------------------------------------

/// @brief Scan level for leftover detection
enum class ScanLevel : std::uint8_t {
    Safe,      ///< Only obvious leftovers in known locations (fast)
    Moderate,  ///< Extended scanning with pattern matching (recommended)
    Advanced   ///< Deep scan including services, tasks, firewall rules, startup entries
};

// -- LeftoverItem ------------------------------------------------------------

/// @brief A single leftover item found after uninstallation
struct LeftoverItem {
    enum class Type : std::uint8_t {
        File,
        Folder,
        RegistryKey,
        RegistryValue,
        Service,
        ScheduledTask,
        FirewallRule,
        StartupEntry,
        ShellExtension
    };

    enum class RiskLevel : std::uint8_t {
        Safe,    ///< Green -- clearly belongs to the uninstalled app
        Review,  ///< Yellow -- likely belongs, but shared component possible
        Risky    ///< Red -- may be shared or system-related
    };

    Type type = Type::File;
    RiskLevel risk = RiskLevel::Safe;
    QString path;
    QString description;
    qint64 sizeBytes = 0;
    bool selected = false;

    /// @brief FALSE when the item is surfaced for VISIBILITY ONLY and must never be
    ///        deleted, whatever `selected` says.
    ///
    /// Set by the scanner when a path was named by untrusted input it could not tie back
    /// to the program being uninstalled -- today that is a registry InstallLocation, a
    /// value any user can write under HKCU, which would otherwise hand an admin-run
    /// cleanup recursive-delete authority over an arbitrary directory. A technician still
    /// SEES the path (that is the point of reporting it), but it cannot be checked in the
    /// table, cannot be auto-cleaned, and is refused again at CleanupWorker. Default true:
    /// every other producer yields an ordinarily deletable item.
    bool deletable = true;

    /// The account it belongs to, when that is not this one and not the machine's: a key under
    /// HKEY_USERS\<SID>, a file in that account's profile (owner ruling 2026-11-17). Deleting it
    /// needs the technician to confirm that account; CleanupWorker works the account out again
    /// from the path rather than trusting this.
    QString account_sid;
    QString account_name;  ///< for showing ("PC\name")

    // Registry-specific
    QString registryValueName;
    QString registryValueData;

    // Firewall-rule-specific -- captured at SCAN time so cleanup can narrow the
    // netsh delete (dir=/profile=/program=) to the ONE matching rule instead of
    // deleting every rule that shares this display name.
    QString firewallDirection;  ///< "in" or "out" (netsh dir=), empty if unknown
    QString firewallProfile;    ///< e.g. "Domain,Private,Public" (netsh profile=)
    QString firewallProgram;    ///< bound program path (netsh program=), empty if unbound
};

// -- UninstallReport ---------------------------------------------------------

/// @brief Result of uninstall + leftover scan + cleanup pipeline
struct UninstallReport {
    QString programName;
    QString programVersion;
    QString programPublisher;

    // Timing
    QDateTime startTime;
    QDateTime endTime;

    // Restore
    bool restorePointCreated = false;
    QString restorePointName;

    // Uninstall phase
    enum class UninstallResult : std::uint8_t {
        Success,
        Failed,
        Cancelled,
        Skipped  ///< Forced uninstall -- no native uninstaller run
    };
    UninstallResult uninstallResult = UninstallResult::Success;
    int nativeExitCode = 0;

    // What the installer recorded, captured before the native uninstaller ran
    QStringList footprint_sources;     ///< what was read ("Windows Installer ...: 41 records")
    QStringList footprint_refused;     ///< what was not used, and why
    int footprint_recorded_items = 0;  ///< recorded folders, loose files and registry entries

    // Leftover scan phase
    ScanLevel scanLevel = ScanLevel::Moderate;
    QVector<LeftoverItem> foundLeftovers;

    // Cleanup phase
    int filesDeleted = 0;
    int foldersDeleted = 0;
    int registryKeysDeleted = 0;
    int registryValuesDeleted = 0;
    int servicesRemoved = 0;
    int tasksRemoved = 0;
    int firewallRulesRemoved = 0;
    int startupEntriesRemoved = 0;
    int failedDeletions = 0;
    qint64 totalSpaceRecovered = 0;

    // Verification after the cleanup: what the installer recorded that is still there
    bool footprint_verified = false;
    int footprint_checked = 0;
    QStringList footprint_remaining;

    QStringList errorLog;
};

// -- UninstallQueueItem ------------------------------------------------------

/// @brief Batch uninstall queue item
struct UninstallQueueItem {
    ProgramInfo program;
    ScanLevel scanLevel = ScanLevel::Moderate;
    bool autoCleanSafeLeftovers = true;

    enum class Status : std::uint8_t {
        Queued,
        InProgress,
        Completed,
        Failed,
        Cancelled
    };
    Status status = Status::Queued;
    UninstallReport report;
    int errorCode = 0;     ///< Exact worker error code when status is Failed
    QString errorMessage;  ///< Exact worker error message when status is Failed
};

// -- ViewFilter --------------------------------------------------------------

/// @brief View filter presets for the program list
enum class ViewFilter : std::uint8_t {
    All = 0,
    Win32Only,
    UwpOnly,
    BloatwareOnly,
    OrphanedOnly
};

// -- Compile-Time Invariants -------------------------------------------------

static_assert(std::is_default_constructible_v<ProgramInfo>);
static_assert(std::is_copy_constructible_v<ProgramInfo>);
static_assert(std::is_default_constructible_v<LeftoverItem>);
static_assert(std::is_copy_constructible_v<LeftoverItem>);
static_assert(std::is_default_constructible_v<UninstallReport>);
static_assert(std::is_copy_constructible_v<UninstallReport>);
static_assert(std::is_default_constructible_v<UninstallQueueItem>);
static_assert(std::is_copy_constructible_v<UninstallQueueItem>);

}  // namespace sak

Q_DECLARE_METATYPE(sak::ProgramInfo)
Q_DECLARE_METATYPE(sak::LeftoverItem)
Q_DECLARE_METATYPE(sak::UninstallReport)
Q_DECLARE_METATYPE(sak::ScanLevel)
Q_DECLARE_METATYPE(QVector<sak::ProgramInfo>)
Q_DECLARE_METATYPE(QVector<sak::LeftoverItem>)
