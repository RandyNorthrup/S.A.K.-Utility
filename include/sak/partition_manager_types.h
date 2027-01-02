// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_manager_types.h
/// @brief Shared types for the Partition Manager panel and backend.

#pragma once

#include "sak/strong_index.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cstdint>
#include <optional>

namespace sak {

/// Strong index newtypes for the two partition-manager index spaces. A disk
/// number and a partition number are both uint32 and were freely interchangeable
/// at a call site; these tags make a swap a compile error (R5-G14-19). See
/// PartitionSafetyValidator::findDisk / findPartition for the enforced boundary.
struct DiskNumberTag {};
struct PartitionNumberTag {};
using DiskNumber = StrongIndex<DiskNumberTag, uint32_t>;
using PartitionNumber = StrongIndex<PartitionNumberTag, uint32_t>;

inline constexpr int kPartitionDefaultTaskTimeoutSeconds = 120;
inline constexpr int kPartitionMediumTaskTimeoutSeconds = 600;
inline constexpr int kPartitionFormatTaskTimeoutSeconds = 900;
inline constexpr int kPartitionConversionTaskTimeoutSeconds = 1800;
/// For what scales with a disk, a volume or the data on it. See kElevatedTaskMaxTimeoutSeconds,
/// which this may not exceed: the person's Cancel ends such a run, not a clock.
inline constexpr int kPartitionLongTaskTimeoutSeconds = 2'000'000;
inline constexpr int kPartitionReportOutputPreviewChars = 4000;
inline constexpr int kPartitionLayoutHashPreviewChars = 10;
inline constexpr int kPartitionCenterTableStretch = 3;

// Shared ceiling for S.A.K.-generated APFS containers (format + in-place file
// mutation). The certified writer formats and commits in place across the
// single-CIB, multi-CIB, metadata-overflow, and CAB tiers up to this size
// (Apple fsck_apfs + kernel RW mount, milestones A1/A2). Both the Partition
// Manager format/mutation gate and the File Management write-capability gate
// derive from this one value so they cannot drift apart.
// 24 TiB == 24 * 1024^4 == (24ULL << 40).
inline constexpr uint64_t kMaximumApfsGeneratedContainerBytes = 24ULL << 40U;

// Minimum S.A.K.-generated APFS container size. Single source for the UI size
// guard, the File Management write gate, and the script-builder format guard.
inline constexpr uint64_t kMinimumApfsGeneratedContainerBytes = 64ULL * 1024ULL * 1024ULL;

// Maximum payload for a single File Management raw/non-native file write (HFS+/APFS).
inline constexpr uint64_t kMaximumNonNativeFileWriteBytes = 64ULL * 1024ULL * 1024ULL;

// Single source of truth for the user-facing APFS generated-container capacity
// range, so Partition Manager, File Management, and registry messages cannot drift.
[[nodiscard]] inline QString apfsCapacityRangeText() {
    return QStringLiteral("64 MiB through 24 TiB");
}

enum class PartitionOperationType : std::uint8_t {
    Create,
    Delete,
    Format,
    SetDriveLetter,
    SetPartitionLabel,
    CheckFileSystem,
    SurfaceTest,
    PartitionRecoveryScan,
    RestoreRecoveredPartition,
    SetPartitionHidden,
    SetPartitionActive,
    SetPartitionTypeId,
    InitializeDisk,
    DeleteAllPartitions,
    Resize,
    AllocateFreeSpace,
    ConvertPartitionStyle,
    Merge,
    Split,
    ConvertFileSystem,
    ChangeClusterSize,
    CloneDisk,
    ClonePartition,
    CreateImage,
    RestoreImage,
    MigrateOs,
    RepairBoot,
    OptimizeSsd,
    DefragVolume,
    BitLockerUnlock,
    BitLockerSuspend,
    BitLockerResume,
    WipePartition,
    WipeDisk,
    WipeFreeSpace,
    MovePartition,
    ConvertPrimaryLogical,
    ChangeVolumeSerialNumber,
    ConvertDynamicDiskToBasic,
    ApfsWriteRootFile,
    ApfsPatchRootFile,
    ApfsPatchRootDirectoryFile,
    ApfsDeleteRootFile,
    ApfsWriteRootDirectoryFile,
    ApfsDeleteRootDirectoryFile,
    ApfsCreateRootDirectory,
    ApfsDeleteRootDirectory,
    ApfsChangeVolumeLabel,
    ApfsSnapshotCreate,
    ApfsSnapshotDelete,
    ApfsSnapshotRevert,
    ApfsCloneRootFile,
    ApfsHardlinkRootFile,
    ApfsResizeContainer,
    HfsOverwriteFile,
    HfsReplaceFile,
    HfsGrowFile,
    HfsTruncateFile,
    HfsReplaceResourceFork,
    HfsGrowResourceFork,
    HfsTruncateResourceFork,
    HfsCreateEmptyFile,
    HfsCreateFile,
    HfsDeleteEmptyFile,
    HfsDeleteFile,
    HfsCreateEmptyFolder,
    HfsDeleteEmptyFolder,
    HfsDeleteFolderTree,
    HfsRenameMoveCatalogEntry,
    HfsReplaceInlineAttribute,
    HfsReplaceForkAttribute,
    HfsGrowForkAttribute,
    HfsCreateSymlink,
    HfsCreateHardlink,
    HfsDeleteHardlink,
    /// An NVMe drive's own erase of all its user data (NVMe Sanitize: Block Erase or Crypto
    /// Erase), sent through Windows and followed through the drive's Sanitize Status log page.
    SanitizeDisk,
};

enum class OperationRisk : std::uint8_t {
    ReadOnly,
    Low,
    Destructive,
    SystemCritical,
};

enum class PartitionTargetKind : std::uint8_t {
    Disk,
    Partition,
    Volume,
    Unallocated,
};

enum class PartitionManagerState : std::uint8_t {
    Idle,
    RefreshingInventory,
    Ready,
    PlanningOperation,
    QueueDirty,
    PreflightRunning,
    AwaitingElevation,
    Applying,
    Verifying,
    Failed,
    Cancelled,
    /// The scan completed but at least one disk's partition enumeration FAILED, so the
    /// inventory is usable yet NOT authoritative. Reported instead of Ready so a partial
    /// picture is never presented as a complete one; operations targeting an unreadable
    /// disk are refused by the safety validator.
    ReadyPartial,
};

struct PartitionVolumeInfo {
    QString volume_guid;
    QString drive_letter;
    QString label;
    QString file_system;
    QString file_system_source;
    QStringList file_system_details;
    QString health_status;
    uint64_t total_bytes{0};
    uint64_t free_bytes{0};
    bool bitlocker_enabled{false};  ///< BitLocker protection is on
    bool bitlocker_locked{false};
    /// The volume holds BitLocker encryption, whether or not its protection is on: a volume whose
    /// protection is suspended is encrypted with protection off, and Resume is what applies to it.
    bool bitlocker_encrypted{false};
    bool dirty_bit_known{false};
    bool dirty_bit_set{false};
    QString dirty_bit_error;
    bool bitlocker_state_known{false};
    /// This scan could not read BitLocker or dirty state because it ran without administrator
    /// rights. Partition Manager reads them again in the helper when a person presses Apply, and
    /// refuses there, so this leaves nothing unchecked. Only that scan sets it.
    bool administrator_state_pending{false};
    QString bitlocker_state_error;
    /// The volume's shadow-copy storage, as Win32_ShadowStorage reports it. Windows answers an
    /// administrator only, so a scan without those rights leaves shadow_storage_known false. A
    /// maximum of UINT64_MAX means no limit.
    bool shadow_storage_known{false};
    uint64_t shadow_storage_max_bytes{0};
    uint64_t shadow_storage_used_bytes{0};

    [[nodiscard]] bool hasDriveLetter() const noexcept { return !drive_letter.isEmpty(); }
};

struct PartitionInfoEx {
    DiskNumber disk_number{};
    PartitionNumber partition_number{};
    QString partition_guid{};
    QString type_name;
    QString gpt_type;
    uint64_t offset_bytes{0};
    uint64_t size_bytes{0};
    bool is_system{false};
    bool is_boot{false};
    bool is_efi{false};
    bool is_recovery{false};
    bool is_msr{false};
    bool is_active{false};
    bool is_read_only{false};
    std::optional<PartitionVolumeInfo> volume;
    bool volume_lookup_failed{false};
    QString volume_lookup_error;

    [[nodiscard]] bool hasVolume() const noexcept { return volume.has_value(); }
};

struct UnallocatedRegion {
    DiskNumber disk_number{};
    uint64_t offset_bytes{0};
    uint64_t size_bytes{0};
};

struct PartitionDiskInfo {
    DiskNumber disk_number{};
    QString device_path;
    /// Stable MSFT_Disk identity reported by Get-Disk UniqueId.
    QString unique_id;
    QString model;
    QString serial_number;
    QString bus_type;
    QString media_type;
    /// Get-Disk's ProvisioningType: "Thin" for a virtual disk file, on which Windows allows no
    /// full format; "Fixed"; empty when the scan did not say.
    QString provisioning_type;
    /// What the drive itself reports through the bundled smartctl. Asked only when Windows says
    /// "Unspecified", and only with administrator rights. Zero means it reported none.
    int rotation_rate_rpm{0};
    /// This scan could not ask the drive, because it ran without administrator rights. Apply's own
    /// scan asks, and only that answer decides whether the drive can be defragmented.
    bool rotation_rate_pending{false};
    QString partition_style;
    QString health_status;
    QString operational_status;
    QString smart_summary;
    int temperature_celsius{-1};
    uint64_t power_on_hours{0};
    uint64_t read_errors_total{0};
    uint64_t write_errors_total{0};
    uint64_t wear_percent{0};
    uint64_t size_bytes{0};
    bool is_system{false};
    bool is_boot{false};
    bool is_removable{false};
    bool is_read_only{false};
    bool is_dynamic{false};
    /// Unknown when inventory did not provide a Boolean; never infer source availability.
    std::optional<bool> is_offline;
    bool is_storage_spaces{false};
    QVector<PartitionInfoEx> partitions;
    QVector<UnallocatedRegion> unallocated_regions;
    /// True when the OS partition enumeration for this disk FAILED. The partition list is then
    /// not authoritative, so no unallocated region is synthesized for it: a populated disk whose
    /// query failed must never be presented as entirely free space.
    bool partition_enumeration_failed{false};
    bool reliability_query_succeeded{false};  // beside the bool above: no padding between
    /// The reported reason the partition enumeration failed (empty when it succeeded).
    QString partition_enumeration_error;
    QString reliability_query_error;
    bool power_on_hours_known{false};
    bool read_errors_total_known{false};
    bool write_errors_total_known{false};
    bool wear_percent_known{false};
    /// This scan ran without administrator rights, so the drive was not asked for its NVMe
    /// Sanitize methods (nvme_sanitize_methods); a scan with them asks. Kept with the other flags:
    /// a lone bool at the end padded the struct by 7 bytes.
    bool nvme_sanitize_pending{false};
    /// The NVMe Sanitize methods the drive itself offers (its SANICAP), as the scripts name them:
    /// "block-erase", "crypto-erase", "overwrite". Read only from an NVMe drive, and only with
    /// administrator rights; empty when the drive offers none or was not asked.
    QStringList nvme_sanitize_methods;
    /// Why the drive could not be asked, when it was asked and did not answer.
    QString nvme_sanitize_error;
};

struct PartitionInventory {
    QVector<PartitionDiskInfo> disks;
    QDateTime captured_at;
    QString layout_hash;
    QStringList warnings;
    /// The scan stopped before it finished: it stopped making progress, or ran past its ceiling.
    /// It lists no disk, its warning says why, and the panel says it did not finish, not that the
    /// PC has no disks.
    bool scan_did_not_finish{false};
    /// This edition of Windows formats ReFS (PartitionFileSystemRegistry::editionFormatsRefs):
    /// Windows 11 Pro has ReFS only as a Dev Drive, and Format-Volume refuses it there. False
    /// until a scan of this PC says otherwise.
    bool refs_format_available{false};

    [[nodiscard]] bool isEmpty() const noexcept { return disks.isEmpty(); }

    /// True when ANY disk's partition enumeration failed. The inventory is then not a faithful
    /// picture of the machine's layout and must not be published as a completed scan.
    [[nodiscard]] bool hasPartitionEnumerationFailure() const noexcept {
        return std::ranges::any_of(disks, [](const auto& disk) {
            return disk.partition_enumeration_failed;
        });
    }
};

struct PartitionTarget {
    PartitionTargetKind kind{PartitionTargetKind::Disk};
    DiskNumber disk_number{};
    PartitionNumber partition_number{};
    QString partition_guid{};
    QString volume_guid{};
    QString drive_letter{};
    uint64_t offset_bytes{0};
    uint64_t size_bytes{0};
    QString disk_unique_id;
    QString disk_serial_number;
    uint64_t disk_size_bytes{0};
};

struct PartitionOperationRequest {
    PartitionOperationType type{PartitionOperationType::Create};
    PartitionTarget target;
    QJsonObject payload;
};

struct PartitionQueueReviewToken {
    quint64 revision{0};
    QString fingerprint;
    QString layout_hash;
};

struct PartitionOperation {
    QString id;
    PartitionOperationType type{PartitionOperationType::Create};
    OperationRisk risk{OperationRisk::Low};
    PartitionTarget target;
    QJsonObject payload;
    QString summary;
    QStringList warnings;
    QStringList blockers;
};

struct OperationPreview {
    QVector<PartitionOperation> operations;
    QString before_layout_hash;
    QString after_layout_description;
    QStringList blockers;
    QStringList warnings;

    [[nodiscard]] bool canApply() const noexcept { return blockers.isEmpty(); }
};

struct PartitionExecutionStep {
    QString operation_id;
    QString summary;
    bool success{false};
    bool skipped{false};
    /// The step's script ended while Windows was carrying out work Windows finishes on its own
    /// (a full format, a defrag): the step may still be running in Windows, and its result says
    /// so instead of "cancelled".
    bool may_still_run_in_windows{false};
    /// A cancel stopped the step's script: it did not fail, and its result says so.
    bool cancelled{false};
    /// What the application removed after the step's script was stopped (a shadow copy, its link,
    /// cipher's folder), and what it could not remove, each with why.
    QStringList stop_cleanup_removed;
    QStringList stop_cleanup_not_removed;
    QString stdout_text;
    QString stderr_text;
    QString error_message;
};

struct PartitionExecutionResult {
    QString batch_id;
    bool success{false};
    bool dry_run{false};
    bool cancelled{false};
    bool timed_out{false};
    /// A read-only check ran to its end and found errors, or gave no answer about a volume: the
    /// run succeeded, and its result is still shown as a warning.
    bool findings_need_attention{false};
    QString message;
    QString report_text;  ///< For the log: every step, and all of its output, as plain text
    QString report_html;
    QString report_json;
    QVector<PartitionExecutionStep> steps;
};

[[nodiscard]] QString toDisplayString(PartitionOperationType type);
/// An NVMe Sanitize method as a person reads it: "block-erase" is "Block Erase", "crypto-erase"
/// "Crypto Erase", "overwrite" "Overwrite"; anything else is returned as it is.
[[nodiscard]] QString nvmeSanitizeMethodText(const QString& method);
[[nodiscard]] QString toDisplayString(OperationRisk risk);
[[nodiscard]] QString toDisplayString(PartitionManagerState state);
[[nodiscard]] QString makePartitionOperationId();
[[nodiscard]] QString formatPartitionBytes(uint64_t bytes);
/// Windows lists the extended container that holds MBR logical partitions as a partition of its
/// own (Get-Partition's Type "Extended"), and it holds no data. A rule about a disk's data
/// partitions leaves it out through these two: the safety validator on the scan's Type, a script on
/// the disk's Type at Apply. One rule, so the two cannot disagree again (F18: the validator learned
/// it, the script did not, and every logical-to-primary conversion stopped at Apply).
[[nodiscard]] bool isExtendedPartitionContainer(const QString& type_name);
/// PowerShell, one pipeline step: passes on the Get-Partition objects isExtendedPartitionContainer
/// would not take, by the same test ("Extended" anywhere in Type, in any case).
[[nodiscard]] QString dataPartitionsOnlyPowerShell();

}  // namespace sak
