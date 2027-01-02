// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_safety_validator.cpp
/// @brief Safety rule implementation for Partition Manager operations.

#include "sak/partition_safety_validator.h"

#include "sak/partition_file_system_registry.h"
#include "sak/partition_os_migration.h"
#include "sak/partition_raw_device_io.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QStringList>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>

#include <windows.h>

namespace sak {

PartitionPathVolumeIdentity resolvePartitionPathVolumeIdentity(const QString& path) {
    constexpr DWORD kPathBufferChars = 32'768;
    QString native_path = QDir::toNativeSeparators(path.trimmed());
    if (native_path.isEmpty()) {
        return {.volume_guid = {}, .error = QStringLiteral("Backup path is empty")};
    }
    while (!QFileInfo::exists(native_path)) {
        const QString parent = QFileInfo(native_path).dir().absolutePath();
        if (parent == native_path || parent.isEmpty()) {
            return {.volume_guid = {},
                    .error = QStringLiteral("No existing backup-path ancestor was found")};
        }
        native_path = QDir::toNativeSeparators(parent);
    }
    std::wstring volume_root(kPathBufferChars, L'\0');
    if (!GetVolumePathNameW(
            reinterpret_cast<LPCWSTR>(native_path.utf16()), volume_root.data(), kPathBufferChars)) {
        return {.volume_guid = {},
                .error = QStringLiteral("GetVolumePathNameW failed (%1)").arg(GetLastError())};
    }
    std::wstring volume_name(kPathBufferChars, L'\0');
    if (!GetVolumeNameForVolumeMountPointW(
            volume_root.c_str(), volume_name.data(), kPathBufferChars)) {
        return {.volume_guid = {},
                .error = QStringLiteral("GetVolumeNameForVolumeMountPointW failed (%1)")
                             .arg(GetLastError())};
    }
    return {.volume_guid = QString::fromWCharArray(volume_name.c_str()).trimmed().toUpper(),
            .error = {}};
}

namespace {

constexpr uint64_t kAllocationUnitDefaultBytes = 0;
constexpr uint64_t kAllocationUnit512Bytes = 512;
constexpr uint64_t kAllocationUnit1KbBytes = 1024;
constexpr uint64_t kAllocationUnit2KbBytes = 2ULL * 1024;
constexpr uint64_t kAllocationUnit4KbBytes = 4ULL * 1024;
constexpr uint64_t kAllocationUnit8KbBytes = 8ULL * 1024;
constexpr uint64_t kAllocationUnit16KbBytes = 16ULL * 1024;
constexpr uint64_t kAllocationUnit32KbBytes = 32ULL * 1024;
constexpr uint64_t kAllocationUnit64KbBytes = 64ULL * 1024;
constexpr uint64_t kAllocateFreeSpaceMinimumRemainderBytes = 64ULL * 1024ULL * 1024ULL;
// Windows aligns the first partition at 1 MiB, which covers the protective MBR, the GPT
// header and the GPT entry array; the same span at the tail of the disk holds the backup GPT.
// A raw region write inside either span destroys the target disk's partition table.
constexpr uint64_t kPartitionTableReserveBytes = 1024ULL * 1024ULL;
constexpr auto kApfsRootFileNamePayload = "apfs_root_file_name";
constexpr auto kApfsRootDirectoryNamePayload = "apfs_root_directory_name";
constexpr auto kApfsRootFilePayloadBase64 = "apfs_root_file_payload_base64";
constexpr auto kApfsRootFilePayloadText = "apfs_root_file_payload_text";
constexpr auto kApfsRootFilePatchOffsetPayload = "apfs_root_file_patch_offset_bytes";
constexpr auto kApfsCowMutationCertifiedPayload = "apfs_cow_mutation_certified";
constexpr auto kApfsEncryptVolumePayload = "apfs_encrypt_volume";
constexpr uint64_t kMaximumApfsEncryptedFormatBytes = 128ULL * 1024ULL * 1024ULL;
constexpr auto kApfsVolumePasswordPayload = "apfs_volume_password";
constexpr qsizetype kApfsVolumeLabelMaxChars = 255;
constexpr qsizetype kApfsVolumeLabelFieldBytes = 256;
// A raw "\\.\X:" volume alias's tail is a drive letter plus ':', i.e. exactly two characters.
constexpr qsizetype kDriveLetterAliasLength = 2;
constexpr auto kHfsPathPayload = "hfs_path";
constexpr auto kHfsDestinationPathPayload = "hfs_destination_path";
constexpr auto kHfsPayloadBase64 = "hfs_payload_base64";
constexpr auto kHfsPayloadText = "hfs_payload_text";
constexpr auto kHfsFileIdPayload = "hfs_file_id";
constexpr auto kHfsAttributeNamePayload = "hfs_attribute_name";
constexpr auto kHfsSecureWipeReleasedBlocksPayload = "hfs_secure_wipe_released_blocks";
// MBR types that would break the partition table: 00 an empty entry; 05, 0F and 85 an extended
// partition, which holds logical ones; EE a GPT disk's protective partition.
constexpr int kTableBreakingMbrTypes[] = {0x00, 0x05, 0x0F, 0x85, 0xEE};

// One byte in hex, as a technician writes an MBR type: "83", "0x83" or "83h".
std::optional<int> mbrTypeByte(const QString& typed) {
    constexpr int kHexBase = 16;
    constexpr uint kLargestByte = 0xFF;
    const QString hex_prefix = QStringLiteral("0x");
    QString digits = typed.trimmed();
    if (digits.startsWith(hex_prefix, Qt::CaseInsensitive)) {
        digits = digits.mid(hex_prefix.size());
    } else if (digits.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        digits.chop(1);
    }
    bool ok = false;
    const uint value = digits.toUInt(&ok, kHexBase);
    if (!ok || digits.isEmpty() || value > kLargestByte) {
        return std::nullopt;
    }
    return static_cast<int>(value);
}

bool isDestructiveDiskOperation(PartitionOperationType type) {
    static const QSet<int> kTypes = {
        static_cast<int>(PartitionOperationType::ConvertPartitionStyle),
        static_cast<int>(PartitionOperationType::InitializeDisk),
        static_cast<int>(PartitionOperationType::DeleteAllPartitions),
        static_cast<int>(PartitionOperationType::CloneDisk),
        static_cast<int>(PartitionOperationType::RestoreRecoveredPartition),
        static_cast<int>(PartitionOperationType::RestoreImage),
        static_cast<int>(PartitionOperationType::MigrateOs),
        static_cast<int>(PartitionOperationType::WipeDisk),
        static_cast<int>(PartitionOperationType::ConvertDynamicDiskToBasic),
        static_cast<int>(PartitionOperationType::SanitizeDisk),
    };
    return kTypes.contains(static_cast<int>(type));
}

bool isDestructivePartitionOperation(PartitionOperationType type) {
    static const QSet<int> kTypes = {
        static_cast<int>(PartitionOperationType::Delete),
        static_cast<int>(PartitionOperationType::Format),
        static_cast<int>(PartitionOperationType::Resize),
        static_cast<int>(PartitionOperationType::AllocateFreeSpace),
        static_cast<int>(PartitionOperationType::Merge),
        static_cast<int>(PartitionOperationType::Split),
        static_cast<int>(PartitionOperationType::ConvertFileSystem),
        static_cast<int>(PartitionOperationType::ChangeClusterSize),
        static_cast<int>(PartitionOperationType::ClonePartition),
        static_cast<int>(PartitionOperationType::RestoreImage),
        static_cast<int>(PartitionOperationType::MovePartition),
        static_cast<int>(PartitionOperationType::ConvertPrimaryLogical),
        static_cast<int>(PartitionOperationType::ChangeVolumeSerialNumber),
        static_cast<int>(PartitionOperationType::SetPartitionActive),
        static_cast<int>(PartitionOperationType::SetPartitionHidden),
        static_cast<int>(PartitionOperationType::SetPartitionTypeId),
        static_cast<int>(PartitionOperationType::WipePartition),
        static_cast<int>(PartitionOperationType::WipeFreeSpace),
        static_cast<int>(PartitionOperationType::ApfsWriteRootFile),
        static_cast<int>(PartitionOperationType::ApfsPatchRootFile),
        static_cast<int>(PartitionOperationType::ApfsPatchRootDirectoryFile),
        static_cast<int>(PartitionOperationType::ApfsDeleteRootFile),
        static_cast<int>(PartitionOperationType::ApfsWriteRootDirectoryFile),
        static_cast<int>(PartitionOperationType::ApfsDeleteRootDirectoryFile),
        static_cast<int>(PartitionOperationType::ApfsCreateRootDirectory),
        static_cast<int>(PartitionOperationType::ApfsDeleteRootDirectory),
        static_cast<int>(PartitionOperationType::ApfsChangeVolumeLabel),
        static_cast<int>(PartitionOperationType::ApfsSnapshotCreate),
        static_cast<int>(PartitionOperationType::ApfsSnapshotDelete),
        static_cast<int>(PartitionOperationType::ApfsSnapshotRevert),
        static_cast<int>(PartitionOperationType::ApfsCloneRootFile),
        static_cast<int>(PartitionOperationType::ApfsHardlinkRootFile),
        static_cast<int>(PartitionOperationType::ApfsResizeContainer),
        static_cast<int>(PartitionOperationType::HfsOverwriteFile),
        static_cast<int>(PartitionOperationType::HfsReplaceFile),
        static_cast<int>(PartitionOperationType::HfsGrowFile),
        static_cast<int>(PartitionOperationType::HfsTruncateFile),
        static_cast<int>(PartitionOperationType::HfsReplaceResourceFork),
        static_cast<int>(PartitionOperationType::HfsGrowResourceFork),
        static_cast<int>(PartitionOperationType::HfsTruncateResourceFork),
        static_cast<int>(PartitionOperationType::HfsCreateEmptyFile),
        static_cast<int>(PartitionOperationType::HfsCreateFile),
        static_cast<int>(PartitionOperationType::HfsDeleteEmptyFile),
        static_cast<int>(PartitionOperationType::HfsDeleteFile),
        static_cast<int>(PartitionOperationType::HfsCreateEmptyFolder),
        static_cast<int>(PartitionOperationType::HfsDeleteEmptyFolder),
        static_cast<int>(PartitionOperationType::HfsDeleteFolderTree),
        static_cast<int>(PartitionOperationType::HfsRenameMoveCatalogEntry),
        static_cast<int>(PartitionOperationType::HfsReplaceInlineAttribute),
        static_cast<int>(PartitionOperationType::HfsReplaceForkAttribute),
        static_cast<int>(PartitionOperationType::HfsGrowForkAttribute),
        static_cast<int>(PartitionOperationType::HfsCreateSymlink),
        static_cast<int>(PartitionOperationType::HfsCreateHardlink),
        static_cast<int>(PartitionOperationType::HfsDeleteHardlink),
    };
    return kTypes.contains(static_cast<int>(type));
}

bool isSystemAllowedOperation(PartitionOperationType type) {
    static const QSet<int> kTypes = {
        static_cast<int>(PartitionOperationType::ConvertPartitionStyle),
        static_cast<int>(PartitionOperationType::CloneDisk),
        static_cast<int>(PartitionOperationType::CreateImage),
        static_cast<int>(PartitionOperationType::MigrateOs),
        static_cast<int>(PartitionOperationType::RepairBoot),
        static_cast<int>(PartitionOperationType::OptimizeSsd),
        static_cast<int>(PartitionOperationType::DefragVolume),
        static_cast<int>(PartitionOperationType::BitLockerUnlock),
        static_cast<int>(PartitionOperationType::BitLockerSuspend),
        static_cast<int>(PartitionOperationType::BitLockerResume),
    };
    return kTypes.contains(static_cast<int>(type));
}

void addBlockerIf(PartitionValidationResult* result, bool blocked, const QString& message) {
    if (blocked) {
        result->blockers.append(message);
    }
}

void addWarningIf(PartitionValidationResult* result, bool warned, const QString& message) {
    if (warned) {
        result->warnings.append(message);
    }
}

bool blocksCurrentOsDiskMutation(const PartitionDiskInfo& disk, PartitionOperationType type) {
    // Block destructive mutation of BOTH the system (ESP) disk and the boot (OS)
    // disk. On a multi-disk boot config these are different disks: the OS lives
    // on the is_boot disk while the ESP is on the is_system disk, so guarding
    // is_system alone would let a WipeDisk destroy the running OS disk.
    return (disk.is_system || disk.is_boot) && isDestructiveDiskOperation(type) &&
           !isSystemAllowedOperation(type);
}

bool blocksCurrentOsDiskPartitionMutation(const PartitionDiskInfo& disk,
                                          PartitionOperationType type) {
    // Partition-scoped mirror of blocksCurrentOsDiskMutation: a destructive partition op that
    // MUTATES a partition on the current OS disk (system/boot) is blocked in v1 even when that
    // specific partition is not itself flagged protected. Without this an OS-disk DATA partition
    // slips past blocksProtectedPartition (which guards only system/boot/efi/msr/recovery
    // partitions) while blocksCurrentOsDiskMutation covers only whole-disk ops. ClonePartition
    // READS the selected partition (its write target is a separate, independently validated
    // disk), so it is excluded here.
    return (disk.is_system || disk.is_boot) && isDestructivePartitionOperation(type) &&
           type != PartitionOperationType::ClonePartition;
}

bool allowsDynamicDiskOperation(PartitionOperationType type) {
    return type == PartitionOperationType::ConvertDynamicDiskToBasic;
}

// A disk-scoped destructive operation (WipeDisk, InitializeDisk, CloneDisk,
// ConvertPartitionStyle, DeleteAllPartitions, ...) MUST carry a whole-disk
// target. validate() dispatches guards by target.kind, so a disk-scoped op
// smuggled in with a Partition/Volume target would route to
// validatePartitionOperation and skip every disk-state guard (OS-disk / wipe /
// read-only / dynamic) while buildScript still keys on operation.type and emits
// a whole-disk Clear-Disk against target.disk_number -- wiping the OS disk with
// no guard. Reject any scope mismatch fail-closed. RestoreImage is legitimately
// dual-scope (whole-disk or partition restore), so it is excluded by the
// partition-scoped test; Unallocated targets are left to their own path.
bool operationTargetScopeMismatch(const PartitionOperation& operation) {
    const PartitionOperationType type = operation.type;
    const PartitionTargetKind kind = operation.target.kind;
    const bool diskScoped = isDestructiveDiskOperation(type);
    const bool partitionScoped = isDestructivePartitionOperation(type);
    if (diskScoped && !partitionScoped && kind != PartitionTargetKind::Disk) {
        return true;
    }
    if (partitionScoped && !diskScoped && kind == PartitionTargetKind::Disk) {
        return true;
    }
    return false;
}

bool blocksDataDiskStyleConversion(const PartitionDiskInfo& disk, PartitionOperationType type) {
    // Windows puts a Microsoft Reserved partition on a GPT disk as it initializes it. It holds no
    // files, and a disk with only that on it is what a person calls empty.
    const bool holds_data = std::ranges::any_of(
        disk.partitions, [](const PartitionInfoEx& partition) { return !partition.is_msr; });
    return type == PartitionOperationType::ConvertPartitionStyle && holds_data && !disk.is_system;
}

bool blocksUnsafeSystemStyleConversion(const PartitionDiskInfo& disk,
                                       const PartitionOperation& operation) {
    const QString mode = operation.payload.value(QStringLiteral("mode")).toString();
    const QString target_style =
        operation.payload.value(QStringLiteral("target_style")).toString().toUpper();
    return disk.is_system && operation.type == PartitionOperationType::ConvertPartitionStyle &&
           (mode != QStringLiteral("mbr2gpt") || target_style != QStringLiteral("GPT"));
}

bool requiresTargetOverwriteConfirmation(const PartitionOperation& operation) {
    return (operation.type == PartitionOperationType::CloneDisk ||
            operation.type == PartitionOperationType::MigrateOs ||
            operation.type == PartitionOperationType::RestoreImage) &&
           !operation.payload.value(QStringLiteral("target_wipe_confirmed")).toBool(false);
}

bool requiresRecoveryRestoreAcknowledgement(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::RestoreRecoveredPartition &&
           !operation.payload.value(QStringLiteral("restore_acknowledged")).toBool(false);
}

bool requiresDriveLetter(PartitionOperationType type) {
    static const QSet<int> kTypes = {
        static_cast<int>(PartitionOperationType::CheckFileSystem),
        static_cast<int>(PartitionOperationType::SurfaceTest),
        static_cast<int>(PartitionOperationType::ConvertFileSystem),
        static_cast<int>(PartitionOperationType::ChangeClusterSize),
        static_cast<int>(PartitionOperationType::WipeFreeSpace),
        static_cast<int>(PartitionOperationType::OptimizeSsd),
        static_cast<int>(PartitionOperationType::DefragVolume),
        static_cast<int>(PartitionOperationType::BitLockerUnlock),
        static_cast<int>(PartitionOperationType::BitLockerSuspend),
        static_cast<int>(PartitionOperationType::BitLockerResume),
    };
    return kTypes.contains(static_cast<int>(type));
}

bool blocksProtectedPartition(const PartitionInfoEx& partition, PartitionOperationType type) {
    return PartitionSafetyValidator::isSystemProtectedPartition(partition) &&
           isDestructivePartitionOperation(type);
}

bool hasLockedBitLockerVolume(const PartitionInfoEx& partition) {
    return partition.volume && partition.volume->bitlocker_locked;
}

bool isBitLockerManagementOperation(PartitionOperationType type) {
    return type == PartitionOperationType::BitLockerUnlock ||
           type == PartitionOperationType::BitLockerSuspend ||
           type == PartitionOperationType::BitLockerResume;
}

bool hasUnlockedBitLockerVolume(const PartitionInfoEx& partition) {
    return partition.volume && partition.volume->bitlocker_enabled &&
           !partition.volume->bitlocker_locked;
}

bool hasUnknownBitLockerState(const PartitionInfoEx& partition) {
    // Pending means Apply reads it in the helper and comes back here before anything is written.
    // A volume the scan identified as ext, HFS+, APFS or swap has no BitLocker to read (a
    // BitLocker volume reads as BitLocker); refusing it stopped every operation on a lettered
    // Linux or Mac volume, ext repair included (VM proof, 2026-11-11).
    return partition.volume && !partition.volume->bitlocker_state_known &&
           !partition.volume->administrator_state_pending &&
           !partition.volume->bitlocker_state_error.trimmed().isEmpty() &&
           !PartitionFileSystemRegistry::identifiedNonWindowsVolume(*partition.volume);
}

bool hasDirtyVolume(const PartitionInfoEx& partition, PartitionOperationType type) {
    return partition.volume && partition.volume->dirty_bit_known &&
           partition.volume->dirty_bit_set && type != PartitionOperationType::RepairBoot;
}

bool hasUnknownDirtyVolume(const PartitionInfoEx& partition, PartitionOperationType type) {
    return partition.volume && partition.volume->hasDriveLetter() &&
           !partition.volume->dirty_bit_known && !partition.volume->administrator_state_pending &&
           !partition.volume->bitlocker_locked && type != PartitionOperationType::RepairBoot &&
           !PartitionFileSystemRegistry::identifiedNonWindowsVolume(*partition.volume);
}

QString unknownDirtyVolumeWarning(const PartitionInfoEx& partition) {
    const QString reason = partition.volume ? partition.volume->dirty_bit_error.trimmed()
                                            : QString();
    return reason.isEmpty()
               ? QStringLiteral("File system dirty state could not be determined")
               : QStringLiteral("File system dirty state could not be determined: %1").arg(reason);
}

uint64_t payloadUInt64(const PartitionOperation& operation, const QString& key) {
    const auto value = operation.payload.value(key);
    if (value.isDouble()) {
        // Casting a non-finite, negative, or >= 2^64 JSON number straight to uint64 is
        // undefined behavior; accept only a finite value in [0, 2^64) and treat anything else
        // as absent so the validator never reasons about a garbage size/offset.
        const double number = value.toDouble();
        if (std::isfinite(number) && number >= 0.0 &&
            number < static_cast<double>(std::numeric_limits<uint64_t>::max())) {
            return static_cast<uint64_t>(number);
        }
        return 0;
    }
    bool ok = false;
    const auto parsed = value.toString().toULongLong(&ok);
    return ok ? parsed : 0;
}

bool payloadBool(const PartitionOperation& operation, const QString& key) {
    // Fail closed on type: a confirmation/marker flag counts only when supplied as a real
    // JSON bool. A stringly-typed "true"/"1"/"yes" is a wrong-typed input and must never be
    // coerced into authorizing a destructive operation; anything but a genuine bool reads
    // false so absent/malformed confirmations block rather than proceed.
    const auto value = operation.payload.value(key);
    return value.isBool() && value.toBool();
}

bool isNonNativeFileSystemToolOperation(const PartitionOperation& operation) {
    return payloadBool(operation, QStringLiteral("non_native_file_system_tool"));
}

bool isExtFileSystemToken(const QString& fileSystem) {
    const QString token = fileSystem.trimmed().toLower();
    return token == QStringLiteral("ext2") || token == QStringLiteral("ext3") ||
           token == QStringLiteral("ext4");
}

bool isLinuxSwapFileSystemToken(const QString& fileSystem) {
    const QString token = fileSystem.trimmed().toLower();
    return token == QStringLiteral("linux swap") || token == QStringLiteral("linux-swap") ||
           token == QStringLiteral("swap");
}

bool isHfsFileSystemToken(const QString& fileSystem) {
    const QString token = fileSystem.trimmed().toLower();
    return token == QStringLiteral("hfs+") || token == QStringLiteral("hfsplus") ||
           token == QStringLiteral("hfsx");
}

bool isApfsFileSystemToken(const QString& fileSystem) {
    return fileSystem.trimmed().compare(QStringLiteral("apfs"), Qt::CaseInsensitive) == 0;
}

bool isSupportedNonNativeFileSystemToolOperation(const PartitionOperation& operation) {
    constexpr PartitionOperationType kSupportedTypes[] = {
        PartitionOperationType::Create,
        PartitionOperationType::Format,
        PartitionOperationType::CheckFileSystem,
        PartitionOperationType::Resize,
        PartitionOperationType::ApfsWriteRootFile,
        PartitionOperationType::ApfsPatchRootFile,
        PartitionOperationType::ApfsPatchRootDirectoryFile,
        PartitionOperationType::ApfsDeleteRootFile,
        PartitionOperationType::ApfsWriteRootDirectoryFile,
        PartitionOperationType::ApfsDeleteRootDirectoryFile,
        PartitionOperationType::ApfsCreateRootDirectory,
        PartitionOperationType::ApfsDeleteRootDirectory,
        PartitionOperationType::ApfsChangeVolumeLabel,
        PartitionOperationType::ApfsSnapshotCreate,
        PartitionOperationType::ApfsSnapshotDelete,
        PartitionOperationType::ApfsSnapshotRevert,
        PartitionOperationType::ApfsCloneRootFile,
        PartitionOperationType::ApfsHardlinkRootFile,
        PartitionOperationType::ApfsResizeContainer,
        PartitionOperationType::HfsOverwriteFile,
        PartitionOperationType::HfsReplaceFile,
        PartitionOperationType::HfsGrowFile,
        PartitionOperationType::HfsTruncateFile,
        PartitionOperationType::HfsReplaceResourceFork,
        PartitionOperationType::HfsGrowResourceFork,
        PartitionOperationType::HfsTruncateResourceFork,
        PartitionOperationType::HfsCreateEmptyFile,
        PartitionOperationType::HfsCreateFile,
        PartitionOperationType::HfsDeleteEmptyFile,
        PartitionOperationType::HfsDeleteFile,
        PartitionOperationType::HfsCreateEmptyFolder,
        PartitionOperationType::HfsDeleteEmptyFolder,
        PartitionOperationType::HfsDeleteFolderTree,
        PartitionOperationType::HfsRenameMoveCatalogEntry,
        PartitionOperationType::HfsReplaceInlineAttribute,
        PartitionOperationType::HfsReplaceForkAttribute,
        PartitionOperationType::HfsGrowForkAttribute,
        PartitionOperationType::HfsCreateSymlink,
        PartitionOperationType::HfsCreateHardlink,
        PartitionOperationType::HfsDeleteHardlink,
    };
    return std::ranges::find(kSupportedTypes, operation.type) != std::end(kSupportedTypes);
}

// APFS operations that act on the CONTAINER or on whole objects rather than on a root file's
// bytes: snapshot create/delete/revert, clone, hardlink, and the container grow. They are listed
// in isSupportedNonNativeFileSystemToolOperation above, so they must also be recognized by the
// filesystem-pairing table below; otherwise the two tables disagree and every one of them is
// blocked unconditionally no matter which filesystem is selected.
bool isApfsContainerToolOperation(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsSnapshotCreate ||
           type == PartitionOperationType::ApfsSnapshotDelete ||
           type == PartitionOperationType::ApfsSnapshotRevert ||
           type == PartitionOperationType::ApfsCloneRootFile ||
           type == PartitionOperationType::ApfsHardlinkRootFile ||
           type == PartitionOperationType::ApfsResizeContainer;
}

bool isApfsRootFileMutationOperation(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsWriteRootFile ||
           type == PartitionOperationType::ApfsPatchRootFile ||
           type == PartitionOperationType::ApfsPatchRootDirectoryFile ||
           type == PartitionOperationType::ApfsDeleteRootFile ||
           type == PartitionOperationType::ApfsWriteRootDirectoryFile ||
           type == PartitionOperationType::ApfsDeleteRootDirectoryFile ||
           type == PartitionOperationType::ApfsCreateRootDirectory ||
           type == PartitionOperationType::ApfsDeleteRootDirectory ||
           type == PartitionOperationType::ApfsChangeVolumeLabel;
}

bool apfsRootFileMutationWritesPayload(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsWriteRootFile ||
           type == PartitionOperationType::ApfsWriteRootDirectoryFile ||
           type == PartitionOperationType::ApfsPatchRootDirectoryFile ||
           type == PartitionOperationType::ApfsPatchRootFile;
}

bool apfsRootDirectoryMutation(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsCreateRootDirectory ||
           type == PartitionOperationType::ApfsDeleteRootDirectory;
}

bool apfsRootDirectoryFileMutation(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsWriteRootDirectoryFile ||
           type == PartitionOperationType::ApfsPatchRootDirectoryFile ||
           type == PartitionOperationType::ApfsDeleteRootDirectoryFile;
}

bool apfsRootDirectoryNameRequired(PartitionOperationType type) {
    return apfsRootDirectoryMutation(type) || apfsRootDirectoryFileMutation(type);
}

bool apfsRootFileNameRequired(PartitionOperationType type) {
    return isApfsRootFileMutationOperation(type) && !apfsRootDirectoryMutation(type);
}

bool isHfsFileMutationOperation(PartitionOperationType type) {
    static const QSet<int> kTypes = {
        static_cast<int>(PartitionOperationType::HfsOverwriteFile),
        static_cast<int>(PartitionOperationType::HfsReplaceFile),
        static_cast<int>(PartitionOperationType::HfsGrowFile),
        static_cast<int>(PartitionOperationType::HfsTruncateFile),
        static_cast<int>(PartitionOperationType::HfsReplaceResourceFork),
        static_cast<int>(PartitionOperationType::HfsGrowResourceFork),
        static_cast<int>(PartitionOperationType::HfsTruncateResourceFork),
        static_cast<int>(PartitionOperationType::HfsCreateEmptyFile),
        static_cast<int>(PartitionOperationType::HfsCreateFile),
        static_cast<int>(PartitionOperationType::HfsDeleteEmptyFile),
        static_cast<int>(PartitionOperationType::HfsDeleteFile),
        static_cast<int>(PartitionOperationType::HfsCreateEmptyFolder),
        static_cast<int>(PartitionOperationType::HfsDeleteEmptyFolder),
        static_cast<int>(PartitionOperationType::HfsDeleteFolderTree),
        static_cast<int>(PartitionOperationType::HfsRenameMoveCatalogEntry),
        static_cast<int>(PartitionOperationType::HfsReplaceInlineAttribute),
        static_cast<int>(PartitionOperationType::HfsReplaceForkAttribute),
        static_cast<int>(PartitionOperationType::HfsGrowForkAttribute),
        static_cast<int>(PartitionOperationType::HfsCreateSymlink),
        static_cast<int>(PartitionOperationType::HfsCreateHardlink),
        static_cast<int>(PartitionOperationType::HfsDeleteHardlink),
    };
    return kTypes.contains(static_cast<int>(type));
}

bool hfsFileMutationWritesPayload(PartitionOperationType type) {
    return type == PartitionOperationType::HfsOverwriteFile ||
           type == PartitionOperationType::HfsReplaceFile ||
           type == PartitionOperationType::HfsGrowFile ||
           type == PartitionOperationType::HfsCreateFile ||
           type == PartitionOperationType::HfsReplaceResourceFork ||
           type == PartitionOperationType::HfsGrowResourceFork ||
           type == PartitionOperationType::HfsReplaceInlineAttribute ||
           type == PartitionOperationType::HfsReplaceForkAttribute ||
           type == PartitionOperationType::HfsGrowForkAttribute;
}

bool hfsFileMutationNeedsPath(PartitionOperationType type) {
    return type != PartitionOperationType::HfsReplaceInlineAttribute &&
           type != PartitionOperationType::HfsReplaceForkAttribute &&
           type != PartitionOperationType::HfsGrowForkAttribute;
}

QString normalizedTargetPath(const PartitionOperation& operation) {
    QString path = operation.payload.value(QStringLiteral("target_path")).toString().trimmed();
    path.replace('/', '\\');
    return path;
}

QString canonicalRawPartitionTargetPath(const PartitionOperation& operation) {
    if (operation.target.partition_number.value() == 0) {
        return {};
    }
    return QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk%1\\Partition%2")
        .arg(operation.target.disk_number.value())
        .arg(operation.target.partition_number.value());
}

bool targetPathMatchesSelectedRawPartition(const PartitionOperation& operation) {
    const QString targetPath = normalizedTargetPath(operation);
    if (targetPath.isEmpty()) {
        return false;
    }
    const QString expected = canonicalRawPartitionTargetPath(operation);
    return !expected.isEmpty() && targetPath.compare(expected, Qt::CaseInsensitive) == 0;
}

QString normalizedBackupDirectory(const PartitionOperation& operation) {
    QString path = operation.payload.value(QStringLiteral("backup_directory")).toString().trimmed();
    path.replace('/', '\\');
    return path;
}

QString normalizedBackupVolumeGuid(const PartitionOperation& operation) {
    return operation.payload.value(QStringLiteral("backup_volume_guid"))
        .toString()
        .trimmed()
        .toUpper();
}

bool backupVolumeMatches(const PartitionOperation& operation, const PartitionVolumeInfo& volume) {
    return !volume.volume_guid.trimmed().isEmpty() &&
           normalizedBackupVolumeGuid(operation) == volume.volume_guid.trimmed().toUpper();
}

// Raw-device classification is ONE authority (sak::isWindowsRawDevicePath in
// partition_raw_device_io.cpp) shared by the plan-time validator, the raw I/O layer and the
// clone/image script builder. Accepting a \\?\ device spelling here while the executor
// recognized only \\.\ is what let a validator-approved target skip the executor's
// take-offline / IsBoot re-check, so no caller re-derives the rule locally.
bool targetPathIsRawDevice(const PartitionOperation& operation) {
    return isWindowsRawDevicePath(normalizedTargetPath(operation));
}

std::optional<uint32_t> physicalDriveNumberFromPath(const QString& targetPath) {
    return rawDevicePhysicalDriveNumber(targetPath);
}

std::optional<uint32_t> targetPhysicalDriveNumber(const PartitionOperation& operation) {
    return physicalDriveNumberFromPath(normalizedTargetPath(operation));
}

// A raw "\\.\X:" volume alias resolves to a drive letter; unlike \\.\PhysicalDriveN it still
// writes to a real disk but is not caught by targetPhysicalDriveNumber.
std::optional<QString> rawVolumeAliasLetter(const QString& targetPath) {
    QString path = targetPath.trimmed();
    path.replace('/', '\\');
    const QString prefix = QStringLiteral("\\\\.\\");
    if (!path.startsWith(prefix, Qt::CaseInsensitive)) {
        return std::nullopt;
    }
    const QString rest = path.mid(prefix.size());
    if (rest.size() == kDriveLetterAliasLength && rest.at(0).isLetter() &&
        rest.at(1) == QLatin1Char(':')) {
        return rest.left(1).toUpper();
    }
    return std::nullopt;
}

const PartitionDiskInfo* diskForDriveLetter(const PartitionInventory& inventory,
                                            const QString& letter) {
    for (const auto& disk : inventory.disks) {
        const bool hasMatchingVolume =
            std::ranges::any_of(disk.partitions, [&](const auto& partition) {
                return partition.volume &&
                       partition.volume->drive_letter.compare(letter, Qt::CaseInsensitive) == 0;
            });
        if (hasMatchingVolume) {
            return &disk;
        }
    }
    return nullptr;
}

// Disk number a raw device target addresses. Covers \\.\ and \\?\ PhysicalDriveN plus the
// app's own canonical raw target \\?\GLOBALROOT\Device\HarddiskN\PartitionM (built from
// target.disk_number). Lets the disk-safety checks resolve a raw GLOBALROOT/PhysicalDrive
// write to a known disk by NUMBER (not only a \\.\X: drive letter); an unparseable/unknown
// target still fails closed at the call site.
std::optional<uint32_t> rawTargetDiskNumber(const QString& targetPath) {
    if (const auto physical = physicalDriveNumberFromPath(targetPath)) {
        return physical;
    }
    QString path = targetPath.trimmed();
    path.replace('/', '\\');
    const QString marker = QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk");
    if (!path.startsWith(marker, Qt::CaseInsensitive)) {
        return std::nullopt;
    }
    QString digits;
    for (const QChar c : path.mid(marker.size())) {
        if (!c.isDigit()) {
            break;
        }
        digits.append(c);
    }
    bool ok = false;
    const uint value = digits.toUInt(&ok);
    return ok ? std::optional<uint32_t>(static_cast<uint32_t>(value)) : std::nullopt;
}

bool targetPathIsPhysicalDrive(const PartitionOperation& operation) {
    return targetPhysicalDriveNumber(operation).has_value();
}

bool targetPathStartsWithDrive(const QString& targetPath, const QString& driveLetter) {
    const QString letter = driveLetter.left(1).toUpper();
    if (letter.isEmpty()) {
        return false;
    }
    const QString drivePrefix = letter + QStringLiteral(":");
    return targetPath.startsWith(drivePrefix, Qt::CaseInsensitive);
}

// A "\\?\Volume{GUID}\" alias names a volume without a drive letter. Match the stable {GUID}
// token so a volume-GUID target path is recognized as the same volume despite path-form
// differences (trailing slash, \\?\ vs \\.\).
bool targetPathReferencesVolumeGuid(const QString& targetPath, const QString& volumeGuid) {
    if (volumeGuid.isEmpty()) {
        return false;
    }
    const int open = static_cast<int>(volumeGuid.indexOf(QLatin1Char('{')));
    const int close = static_cast<int>(volumeGuid.indexOf(QLatin1Char('}'), open + 1));
    if (open >= 0 && close > open) {
        return targetPath.contains(volumeGuid.mid(open, close - open + 1), Qt::CaseInsensitive);
    }
    return targetPath.contains(volumeGuid, Qt::CaseInsensitive);
}

bool targetPathReferencesVolume(const QString& targetPath, const PartitionVolumeInfo& volume) {
    return targetPathStartsWithDrive(targetPath, volume.drive_letter) ||
           targetPathReferencesVolumeGuid(targetPath, volume.volume_guid);
}

bool createImageTargetsRawDevice(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::CreateImage &&
           targetPathIsRawDevice(operation);
}

bool createImageTargetsSourcePartition(const PartitionInfoEx& partition,
                                       const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::CreateImage && partition.volume &&
           targetPathReferencesVolume(normalizedTargetPath(operation), *partition.volume);
}

bool createImageTargetsSourceDisk(const PartitionDiskInfo& disk,
                                  const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::CreateImage) {
        return false;
    }
    const QString targetPath = normalizedTargetPath(operation);
    return std::ranges::any_of(disk.partitions,

                               [&targetPath](const auto& p) {
                                   return p.volume &&
                                          targetPathReferencesVolume(targetPath, *p.volume);
                               });
}

bool isSupportedAllocationUnitSize(uint64_t value) {
    return value == kAllocationUnitDefaultBytes || value == kAllocationUnit512Bytes ||
           value == kAllocationUnit1KbBytes || value == kAllocationUnit2KbBytes ||
           value == kAllocationUnit4KbBytes || value == kAllocationUnit8KbBytes ||
           value == kAllocationUnit16KbBytes || value == kAllocationUnit32KbBytes ||
           value == kAllocationUnit64KbBytes;
}

bool isSupportedExplicitChangeClusterUnit(const PartitionOperation& operation) {
    const uint64_t value = payloadUInt64(operation, QStringLiteral("allocation_unit_bytes"));
    return value != kAllocationUnitDefaultBytes && isSupportedAllocationUnitSize(value);
}

bool changeClusterMissingBackup(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ChangeClusterSize &&
           (normalizedBackupDirectory(operation).isEmpty() ||
            normalizedBackupVolumeGuid(operation).isEmpty());
}

bool changeClusterBackupOnTargetVolume(const PartitionInfoEx& partition,
                                       const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ChangeClusterSize && partition.volume &&
           backupVolumeMatches(operation, *partition.volume);
}

bool changeClusterMissingConfirmation(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ChangeClusterSize &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool isSupportedGptCreateType(const QString& value) {
    return value.isEmpty() || QStringList{QStringLiteral("{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}"),
                                          QStringLiteral("{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"),
                                          QStringLiteral("{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}")}
                                  .contains(value.toUpper());
}

bool isSupportedMbrCreateType(const QString& value) {
    return value.isEmpty() ||
           QStringList{QStringLiteral("IFS"), QStringLiteral("FAT32")}.contains(value.toUpper());
}

bool hasMixedCreateTypes(const PartitionOperation& operation) {
    return !operation.payload.value(QStringLiteral("gpt_type")).toString().trimmed().isEmpty() &&
           !operation.payload.value(QStringLiteral("mbr_type")).toString().trimmed().isEmpty();
}

bool createTypeMatchesFileSystem(const PartitionOperation& operation) {
    const QString fs = operation.payload.value(QStringLiteral("file_system"))
                           .toString(QStringLiteral("NTFS"))
                           .toUpper();
    const QString gptType =
        operation.payload.value(QStringLiteral("gpt_type")).toString().trimmed().toUpper();
    const QString mbrType =
        operation.payload.value(QStringLiteral("mbr_type")).toString().trimmed().toUpper();
    if (gptType == QStringLiteral("{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}") ||
        mbrType == QStringLiteral("FAT32")) {
        return fs == QStringLiteral("FAT32");
    }
    if (gptType == QStringLiteral("{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}") ||
        mbrType == QStringLiteral("IFS")) {
        return fs == QStringLiteral("NTFS");
    }
    return true;
}

// Fit is checked against the queued region (operation.target). Detecting a layout change
// between preview and apply is the app layer's job via confirm_layout_hash drift detection
// plus the recovery-candidate overlap/exceeds guards; this validator intentionally reasons
// only about the region the operation was queued against.
bool createFitsSelectedRegion(const PartitionOperation& operation) {
    const uint64_t requestedSize = payloadUInt64(operation, QStringLiteral("size_bytes"));
    const uint64_t relativeOffset = payloadUInt64(operation,
                                                  QStringLiteral("relative_offset_bytes"));
    return relativeOffset <= operation.target.size_bytes &&
           requestedSize <= operation.target.size_bytes - relativeOffset;
}

void validateCreateUnallocatedPayload(const PartitionOperation& operation,
                                      PartitionValidationResult* result) {
    const auto requested_size = payloadUInt64(operation, QStringLiteral("size_bytes"));
    addBlockerIf(result,
                 requested_size == 0 || !createFitsSelectedRegion(operation),
                 QStringLiteral("Create size must fit inside the selected unallocated region"));

    const QString gptType =
        operation.payload.value(QStringLiteral("gpt_type")).toString().trimmed();
    const QString mbrType =
        operation.payload.value(QStringLiteral("mbr_type")).toString().trimmed();
    addBlockerIf(result,
                 !isSupportedAllocationUnitSize(
                     payloadUInt64(operation, QStringLiteral("allocation_unit_bytes"))),
                 QStringLiteral("Create uses an unsupported allocation unit size"));
    addBlockerIf(result,
                 hasMixedCreateTypes(operation) || !isSupportedGptCreateType(gptType) ||
                     !isSupportedMbrCreateType(mbrType),
                 QStringLiteral("Create uses an unsupported partition type"));
    addBlockerIf(result,
                 !createTypeMatchesFileSystem(operation),
                 QStringLiteral("Create partition type is incompatible with the file system"));
}

// What a full-formatting operation is called in the refusal, or empty for one that does not
// full-format: Wipe Partition and Wipe Disk always, Format and Create when asked to.
QString fullFormatSubject(const PartitionOperation& operation) {
    switch (operation.type) {
    case PartitionOperationType::WipePartition:
        return QStringLiteral("Wiping a partition");
    case PartitionOperationType::WipeDisk:
        return QStringLiteral("Wipe Disk");
    case PartitionOperationType::Format:
        return payloadBool(operation, QStringLiteral("full_format")) ? QStringLiteral("This format")
                                                                     : QString();
    case PartitionOperationType::Create:
        return payloadBool(operation, QStringLiteral("full_format"))
                   ? QStringLiteral("This new partition")
                   : QString();
    default:
        return {};
    }
}

// Windows allows no full format on a thin-provisioned disk (a VHD or VHDX file), and the script
// refused only at Apply (operation proof, 2026-11-11). Refused at queue time when the scan says
// the disk is thin; when it did not say, the script's own check stays the backstop.
void validateFullFormatOnThinDisk(const PartitionDiskInfo& disk,
                                  const PartitionOperation& operation,
                                  PartitionValidationResult* result) {
    const QString subject = fullFormatSubject(operation);
    addBlockerIf(result,
                 !subject.isEmpty() && disk.provisioning_type.compare(QStringLiteral("Thin"),
                                                                      Qt::CaseInsensitive) == 0,
                 PartitionSafetyValidator::thinDiskFullFormatRefusal(subject));
}

// Create makes a partition with a Windows file system only, whatever its payload asks for; a
// bundled tool's file system is made by Formatting it afterwards (an assistant's ext4 Create
// reached the builder's "Unsupported file system", operation proof, 2026-11-11).
bool createAsksForABundledToolFileSystem(const PartitionOperation& operation,
                                         PartitionValidationResult* result) {
    if (operation.type != PartitionOperationType::Create) {
        return false;
    }
    const QString blocker = PartitionFileSystemRegistry::createFileSystemBlocker(
        operation.payload.value(QStringLiteral("file_system")).toString());
    addBlockerIf(result, !blocker.isEmpty(), blocker);
    return !blocker.isEmpty();
}

// A Windows format a queued operation asks for (Create, Format, Change Cluster Size), against
// what Format-Volume does (PartitionFileSystemRegistry::windowsFormatBlocker): it writes the
// start of the volume before it refuses a FAT32 cluster size, and drops a label it cannot use.
void validateWindowsFormatChoice(const PartitionInventory& inventory,
                                 const PartitionDiskInfo& disk,
                                 const PartitionOperation& operation,
                                 PartitionValidationResult* result) {
    const bool create = operation.type == PartitionOperationType::Create;
    if (createAsksForABundledToolFileSystem(operation, result)) {
        return;
    }
    if ((!create && operation.type != PartitionOperationType::Format &&
         operation.type != PartitionOperationType::ChangeClusterSize) ||
        (!create && isNonNativeFileSystemToolOperation(operation))) {
        return;
    }
    uint64_t partition_bytes = payloadUInt64(operation, QStringLiteral("size_bytes"));
    if (!create) {
        const auto* partition =
            PartitionSafetyValidator::findPartition(disk, operation.target.partition_number);
        partition_bytes = partition == nullptr ? 0 : partition->size_bytes;
    }
    if (partition_bytes == 0) {
        return;  // the operation's own checks say what is missing
    }
    const QString blocker = PartitionFileSystemRegistry::windowsFormatBlocker(
        {.file_system = operation.payload.value(QStringLiteral("file_system"))
                            .toString(QStringLiteral("NTFS")),
         .partition_bytes = partition_bytes,
         .allocation_unit_bytes = payloadUInt64(operation, QStringLiteral("allocation_unit_bytes")),
         .label = operation.payload.value(QStringLiteral("label")).toString(QStringLiteral("Data")),
         .refs_available = inventory.refs_format_available});
    addBlockerIf(result, !blocker.isEmpty(), blocker);
}

bool resizeTargetMissing(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::Resize &&
           payloadUInt64(operation, QStringLiteral("target_size_bytes")) == 0;
}

bool resizeTargetIsNoop(const PartitionInfoEx& partition, const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::Resize &&
           payloadUInt64(operation, QStringLiteral("target_size_bytes")) == partition.size_bytes;
}

bool resizeShrinksBelowUsedBytes(const PartitionInfoEx& partition,
                                 const PartitionOperation& operation) {
    const uint64_t targetSize = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    const uint64_t currentUsedBytes = usedBytes(partition);
    return operation.type == PartitionOperationType::Resize && targetSize != 0 &&
           currentUsedBytes != 0 && targetSize < currentUsedBytes;
}

bool resizeExtendsBeyondAdjacentFreeSpace(const PartitionDiskInfo& disk,
                                          const PartitionInfoEx& partition,
                                          const PartitionOperation& operation) {
    const uint64_t targetSize = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    if (operation.type != PartitionOperationType::Resize || targetSize <= partition.size_bytes) {
        return false;
    }
    return targetSize - partition.size_bytes > adjacentFreeBytesAfter(disk, partition);
}

// The file system the scan found on the partition: what Windows reports, or what S.A.K.'s own
// probe identified. Empty, "RAW" and "Unknown" say nobody identified it.
QString scannedFileSystem(const PartitionInfoEx& partition) {
    const QString found = partition.volume ? partition.volume->file_system.trimmed() : QString();
    return found.compare(QStringLiteral("RAW"), Qt::CaseInsensitive) == 0 ||
                   found.compare(QStringLiteral("Unknown"), Qt::CaseInsensitive) == 0
               ? QString()
               : found;
}

// Nothing is resized unless S.A.K. knows what the partition holds and resizes that file system
// with it. A Resize queued from a scan that could not identify an ext4 partition reached
// Resize-Partition with no file-system tool, and cut a 128 MiB ext4 file system to 64 MiB
// (operation proof, 2026-11-11). Checked again on Apply's own scan, and the script checks the
// partition once more before it resizes.
QString resizeFileSystemBlocker(const PartitionInfoEx& partition,
                                const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::Resize) {
        return {};
    }
    const QString held = scannedFileSystem(partition);
    const uint64_t target_bytes = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    if (held.isEmpty()) {
        return PartitionFileSystemRegistry::windowsResizeBlocker(held,
                                                                 partition.size_bytes,
                                                                 target_bytes);
    }
    const QString queued =
        operation.payload.value(QStringLiteral("file_system")).toString().trimmed();
    if (!queued.isEmpty() && queued.compare(held, Qt::CaseInsensitive) != 0) {
        return QStringLiteral(
                   "This resize was queued for %1, but the partition holds %2. Scan Disks again, "
                   "then queue the resize again.")
            .arg(queued, held);
    }
    if (isExtFileSystemToken(held)) {
        return isNonNativeFileSystemToolOperation(operation)
                   ? QString()
                   : QStringLiteral(
                         "This would resize the ext partition without resizing its file system. "
                         "Resize it from Resize/Move Partition, which resizes ext2, ext3 and ext4 "
                         "with S.A.K.'s bundled tools.");
    }
    return PartitionFileSystemRegistry::windowsResizeBlocker(held,
                                                             partition.size_bytes,
                                                             target_bytes);
}

bool resizeRequestsStartMove(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::Resize &&
           operation.payload.contains(QStringLiteral("target_offset_bytes"));
}

bool resizeRequestsDonorSpace(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::Resize &&
           operation.payload.contains(QStringLiteral("donor_partition_number"));
}

bool nonNativeToolUnsupportedOperation(const PartitionOperation& operation) {
    return isNonNativeFileSystemToolOperation(operation) &&
           !isSupportedNonNativeFileSystemToolOperation(operation);
}

bool isCreateOrFormatOperation(PartitionOperationType type) {
    return type == PartitionOperationType::Create || type == PartitionOperationType::Format;
}

bool isCreateFormatOrCheckOperation(PartitionOperationType type) {
    return isCreateOrFormatOperation(type) || type == PartitionOperationType::CheckFileSystem;
}

// ext supports exactly what the refusal message advertises -- create, format, repair (the check
// operation carries the repair mode) and resize.
bool isExtSupportedOperation(PartitionOperationType type) {
    return isCreateFormatOrCheckOperation(type) || type == PartitionOperationType::Resize;
}

// Every APFS-only operation: the root-file/directory mutations plus the container-level work
// (snapshot create/delete/revert, clone, hard link, container grow).
bool isApfsOnlyToolOperation(PartitionOperationType type) {
    return isApfsRootFileMutationOperation(type) || isApfsContainerToolOperation(type);
}

bool nonNativeFileSystemSupportedForOperation(PartitionOperationType type,
                                              const QString& fileSystem) {
    // A blanket "ext supports everything" here granted an ext payload EVERY operation type,
    // including the APFS- and HFS-specific mutations that have no ext implementation, so the
    // gate failed OPEN for those pairings.
    if (isExtFileSystemToken(fileSystem)) {
        return isExtSupportedOperation(type);
    }
    if (isLinuxSwapFileSystemToken(fileSystem)) {
        return isCreateOrFormatOperation(type);
    }
    // The container operations previously had no branch at all and fell through to the
    // create/format/check tail below, which reported them unsupported for EVERY filesystem --
    // so the APFS Container dialog could queue an operation the validator then always blocked.
    if (isApfsOnlyToolOperation(type)) {
        return isApfsFileSystemToken(fileSystem);
    }
    if (isHfsFileMutationOperation(type)) {
        return isHfsFileSystemToken(fileSystem);
    }
    return isCreateFormatOrCheckOperation(type) &&
           (isHfsFileSystemToken(fileSystem) || isApfsFileSystemToken(fileSystem));
}

bool nonNativeToolUnsupportedFileSystem(const PartitionOperation& operation) {
    if (!isNonNativeFileSystemToolOperation(operation)) {
        return false;
    }
    const QString fileSystem = operation.payload.value(QStringLiteral("file_system")).toString();
    return !nonNativeFileSystemSupportedForOperation(operation.type, fileSystem);
}

bool nonNativeToolMissingTarget(const PartitionOperation& operation) {
    return isNonNativeFileSystemToolOperation(operation) &&
           operation.type != PartitionOperationType::Create &&
           !targetPathMatchesSelectedRawPartition(operation);
}

// A read-only check changes nothing, so there is nothing to confirm (F25).
bool nonNativeToolMissingConfirmation(const PartitionOperation& operation) {
    const bool read_only_check = operation.type == PartitionOperationType::CheckFileSystem &&
                                 payloadBool(operation, QStringLiteral("read_only_check"));
    return isNonNativeFileSystemToolOperation(operation) && !read_only_check &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool apfsRootFileMutationMissingToolMarker(const PartitionOperation& operation) {
    return isApfsRootFileMutationOperation(operation.type) &&
           !isNonNativeFileSystemToolOperation(operation);
}

bool apfsRootFileMutationUnsupportedFileSystem(const PartitionOperation& operation) {
    return isApfsRootFileMutationOperation(operation.type) &&
           !isApfsFileSystemToken(
               operation.payload.value(QStringLiteral("file_system")).toString());
}

bool apfsRootFileMutationMissingTarget(const PartitionOperation& operation) {
    return isApfsRootFileMutationOperation(operation.type) &&
           !targetPathMatchesSelectedRawPartition(operation);
}

bool apfsRootFileMutationMissingConfirmation(const PartitionOperation& operation) {
    return isApfsRootFileMutationOperation(operation.type) &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool apfsRootFileMutationMissingCowCertification(const PartitionOperation& operation) {
    return isApfsRootFileMutationOperation(operation.type) &&
           !payloadBool(operation, QString::fromLatin1(kApfsCowMutationCertifiedPayload));
}

bool apfsRootFileMutationMissingFileName(const PartitionOperation& operation) {
    if (!isApfsRootFileMutationOperation(operation.type)) {
        return false;
    }
    if (operation.type == PartitionOperationType::ApfsChangeVolumeLabel) {
        return false;
    }
    const QString directoryName = operation.payload
                                      .value(QString::fromLatin1(kApfsRootDirectoryNamePayload))
                                      .toString()
                                      .trimmed();
    const QString fileName =
        operation.payload.value(QString::fromLatin1(kApfsRootFileNamePayload)).toString().trimmed();
    if (apfsRootDirectoryMutation(operation.type)) {
        return directoryName.isEmpty() && fileName.isEmpty();
    }
    if (apfsRootDirectoryNameRequired(operation.type) && directoryName.isEmpty()) {
        return true;
    }
    return apfsRootFileNameRequired(operation.type) && fileName.isEmpty();
}

QString apfsRootMutationMissingNameMessage(PartitionOperationType type) {
    if (apfsRootDirectoryFileMutation(type)) {
        return QStringLiteral(
            "APFS root-directory file mutation requires a root directory name and child file name");
    }
    return apfsRootDirectoryMutation(type)
               ? QStringLiteral("APFS root-directory mutation requires a root directory name")
               : QStringLiteral("APFS root-file mutation requires a root file name");
}

bool apfsRootFileMutationMissingPayload(const PartitionOperation& operation) {
    if (!apfsRootFileMutationWritesPayload(operation.type)) {
        return false;
    }
    const QString payloadBase64 = operation.payload
                                      .value(QString::fromLatin1(kApfsRootFilePayloadBase64))
                                      .toString()
                                      .trimmed();
    const bool hasText =
        operation.payload.contains(QString::fromLatin1(kApfsRootFilePayloadText)) &&
        !operation.payload.value(QString::fromLatin1(kApfsRootFilePayloadText))
             .toString()
             .isEmpty();
    return payloadBase64.isEmpty() && !hasText;
}

bool apfsVolumeLabelMutationMissingLabel(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ApfsChangeVolumeLabel &&
           operation.payload.value(QStringLiteral("label")).toString().trimmed().isEmpty();
}

bool apfsVolumeLabelMutationInvalidLabel(const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::ApfsChangeVolumeLabel) {
        return false;
    }
    const QString label = operation.payload.value(QStringLiteral("label")).toString().trimmed();
    return label.size() > kApfsVolumeLabelMaxChars ||
           label.toUtf8().size() >= kApfsVolumeLabelFieldBytes ||
           label.contains(QLatin1Char('/')) || label.contains(QLatin1Char('\\')) ||
           label.contains(QLatin1Char(':'));
}

bool apfsRootFilePatchMissingOffset(const PartitionOperation& operation) {
    return (operation.type == PartitionOperationType::ApfsPatchRootFile ||
            operation.type == PartitionOperationType::ApfsPatchRootDirectoryFile) &&
           !operation.payload.contains(QString::fromLatin1(kApfsRootFilePatchOffsetPayload));
}

bool hfsFileMutationMissingToolMarker(const PartitionOperation& operation) {
    return isHfsFileMutationOperation(operation.type) &&
           !isNonNativeFileSystemToolOperation(operation);
}

bool hfsFileMutationUnsupportedFileSystem(const PartitionOperation& operation) {
    return isHfsFileMutationOperation(operation.type) &&
           !isHfsFileSystemToken(operation.payload.value(QStringLiteral("file_system")).toString());
}

bool hfsFileMutationMissingTarget(const PartitionOperation& operation) {
    return isHfsFileMutationOperation(operation.type) &&
           !targetPathMatchesSelectedRawPartition(operation);
}

bool hfsFileMutationMissingConfirmation(const PartitionOperation& operation) {
    return isHfsFileMutationOperation(operation.type) &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool hfsFileMutationMissingPath(const PartitionOperation& operation) {
    return isHfsFileMutationOperation(operation.type) && hfsFileMutationNeedsPath(operation.type) &&
           operation.payload.value(QString::fromLatin1(kHfsPathPayload))
               .toString()
               .trimmed()
               .isEmpty();
}

bool hfsRenameMoveMissingDestinationPath(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::HfsRenameMoveCatalogEntry &&
           operation.payload.value(QString::fromLatin1(kHfsDestinationPathPayload))
               .toString()
               .trimmed()
               .isEmpty();
}

bool hfsFileMutationMissingPayload(const PartitionOperation& operation) {
    if (!hfsFileMutationWritesPayload(operation.type)) {
        return false;
    }
    const QString payloadBase64 =
        operation.payload.value(QString::fromLatin1(kHfsPayloadBase64)).toString().trimmed();
    const bool hasText =
        operation.payload.contains(QString::fromLatin1(kHfsPayloadText)) &&
        !operation.payload.value(QString::fromLatin1(kHfsPayloadText)).toString().isEmpty();
    return payloadBase64.isEmpty() && !hasText;
}

bool hfsAttributeMutationMissingIdentity(const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::HfsReplaceInlineAttribute &&
        operation.type != PartitionOperationType::HfsReplaceForkAttribute &&
        operation.type != PartitionOperationType::HfsGrowForkAttribute) {
        return false;
    }
    return payloadUInt64(operation, QString::fromLatin1(kHfsFileIdPayload)) == 0 ||
           operation.payload.value(QString::fromLatin1(kHfsAttributeNamePayload))
               .toString()
               .trimmed()
               .isEmpty();
}

bool hfsSecureWipeUnsupported(const PartitionOperation& operation) {
    if (!isHfsFileMutationOperation(operation.type) ||
        !payloadBool(operation, QString::fromLatin1(kHfsSecureWipeReleasedBlocksPayload))) {
        return false;
    }
    return operation.type != PartitionOperationType::HfsDeleteFile &&
           operation.type != PartitionOperationType::HfsDeleteFolderTree;
}

bool nonNativeResizeShrinkNeedsUsageMetadata(const PartitionInfoEx& partition,
                                             const PartitionOperation& operation) {
    return isNonNativeFileSystemToolOperation(operation) &&
           operation.type == PartitionOperationType::Resize &&
           payloadUInt64(operation, QStringLiteral("target_size_bytes")) < partition.size_bytes &&
           (!partition.volume || partition.volume->total_bytes == 0 ||
            partition.volume->total_bytes < partition.volume->free_bytes);
}

bool blocksTooSmallCloneTarget(const PartitionOperation& operation) {
    const bool cloneOperation = operation.type == PartitionOperationType::CloneDisk ||
                                operation.type == PartitionOperationType::RestoreImage;
    const uint64_t sourceSize = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    const uint64_t targetSize = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    return cloneOperation && sourceSize != 0 && targetSize != 0 && sourceSize > targetSize;
}

bool restoreImageMissingKnownSizes(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::RestoreImage &&
           (payloadUInt64(operation, QStringLiteral("source_size_bytes")) == 0 ||
            payloadUInt64(operation, QStringLiteral("target_size_bytes")) == 0);
}

// Clone/Migrate must know both source and target sizes before touching the target: an
// unknown (zero) size can neither be range-checked against the target nor bounded during
// the byte copy, so the operation fails closed rather than proceed with an unbounded write.
bool cloneOrMigrateMissingKnownSizes(const PartitionOperation& operation) {
    return (operation.type == PartitionOperationType::CloneDisk ||
            operation.type == PartitionOperationType::MigrateOs) &&
           (payloadUInt64(operation, QStringLiteral("source_size_bytes")) == 0 ||
            payloadUInt64(operation, QStringLiteral("target_size_bytes")) == 0);
}

bool clonePartitionTargetsRawDevice(const PartitionOperation& operation) {
    // Use the shared raw-device classifier so an extended-length \\?\ device spelling is
    // recognized here too and still requires the target-wipe confirmation below.
    return operation.type == PartitionOperationType::ClonePartition &&
           targetPathIsRawDevice(operation);
}

bool clonePartitionTargetsRegion(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ClonePartition &&
           (operation.payload.contains(QStringLiteral("target_disk_number")) ||
            operation.payload.contains(QStringLiteral("target_offset_bytes")));
}

bool clonePartitionRegionMissingFields(const PartitionOperation& operation) {
    if (!clonePartitionTargetsRegion(operation)) {
        return false;
    }
    // target_offset_bytes must be supplied explicitly AND be non-zero: an absent offset
    // defaults to 0 in the builder and an explicit 0 seeks the target device to sector 0,
    // either of which writes the source over the target disk's partition table (GPT/MBR)
    // instead of into the intended region. The target must also resolve to a physical drive
    // through the shared classifier -- the same set of spellings the builder normalizes -- so
    // the disk-number match and region-bounds proofs below always have a disk to check.
    return !operation.payload.contains(QStringLiteral("target_disk_number")) ||
           payloadUInt64(operation, QStringLiteral("target_offset_bytes")) == 0 ||
           !targetPathIsPhysicalDrive(operation) ||
           payloadUInt64(operation, QStringLiteral("target_size_bytes")) == 0;
}

// A partition clone copies source_size_bytes bytes into the target region. With an unknown
// (zero) source size the executor derives the byte count from the source stream at run time,
// so the too-small-target guard below has nothing to compare against and the write is
// unbounded. An unknown size is not a size: refuse rather than discover it mid-copy.
bool clonePartitionMissingKnownSourceSize(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ClonePartition &&
           payloadUInt64(operation, QStringLiteral("source_size_bytes")) == 0;
}

// Byte span a partition-clone region occupies on the target disk. The declared region size and
// the source size are both authoritative (the too-small guard keeps source <= target), so the
// larger of the two is the span that must be proven to fit.
uint64_t clonePartitionRegionSpan(const PartitionOperation& operation) {
    return std::max(payloadUInt64(operation, QStringLiteral("source_size_bytes")),
                    payloadUInt64(operation, QStringLiteral("target_size_bytes")));
}

// Unallocated regions are derived from the live partition table, so containment in one is a
// positive proof that the span holds no existing partition -- not merely an absence of a
// known overlap.
bool clonePartitionRegionIsUnallocated(const PartitionDiskInfo& targetDisk,
                                       uint64_t offset,
                                       uint64_t span) {
    const uint64_t end = offset + span;
    return std::ranges::any_of(targetDisk.unallocated_regions,

                               [offset, end](const auto& region) {
                                   return offset >= region.offset_bytes &&
                                          end <= region.offset_bytes + region.size_bytes;
                               });
}

// The region a partition clone writes is proven against the LIVE target disk before any byte
// leaves the source: it must fit inside the disk, clear the partition-table reserve at both
// ends (the protective MBR/GPT header and entry array at the head, the backup GPT at the
// tail), and land in space the inventory reports as unallocated. A region that cannot be
// proven free is refused -- never clamped or trimmed to fit.
void validateClonePartitionRegionBounds(const PartitionDiskInfo& targetDisk,
                                        const PartitionOperation& operation,
                                        PartitionValidationResult* result) {
    if (!clonePartitionTargetsRegion(operation)) {
        return;
    }
    const uint64_t offset = payloadUInt64(operation, QStringLiteral("target_offset_bytes"));
    const uint64_t span = clonePartitionRegionSpan(operation);
    if (offset == 0 || span == 0) {
        return;  // Already refused by the region payload-shape blockers.
    }
    if (offset >= targetDisk.size_bytes || span > targetDisk.size_bytes - offset) {
        result->blockers.append(
            QStringLiteral("Partition clone target region does not fit within the target disk"));
        return;
    }
    const uint64_t tailReserveStart = targetDisk.size_bytes > kPartitionTableReserveBytes
                                          ? targetDisk.size_bytes - kPartitionTableReserveBytes
                                          : 0;
    addBlockerIf(result,
                 offset < kPartitionTableReserveBytes || offset + span > tailReserveStart,
                 QStringLiteral("Partition clone target region overlaps the target disk's "
                                "partition-table reserve"));
    addBlockerIf(result,
                 !clonePartitionRegionIsUnallocated(targetDisk, offset, span),
                 QStringLiteral("Partition clone target region must be free unallocated space "
                                "on the target disk"));
}

bool clonePartitionPhysicalTargetMissingRegion(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ClonePartition &&
           targetPathIsPhysicalDrive(operation) && !clonePartitionTargetsRegion(operation);
}

bool blocksTooSmallPartitionCloneTarget(const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::ClonePartition) {
        return false;
    }
    const uint64_t sourceSize = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    const uint64_t targetSize = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    return sourceSize != 0 && targetSize != 0 && sourceSize > targetSize;
}

bool requiresPartitionCloneTargetConfirmation(const PartitionOperation& operation) {
    return (clonePartitionTargetsRawDevice(operation) || clonePartitionTargetsRegion(operation)) &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool recoveryCandidateOverlapsExistingPartition(const PartitionDiskInfo& disk,
                                                const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::RestoreRecoveredPartition) {
        return false;
    }
    const uint64_t start = payloadUInt64(operation, QStringLiteral("offset_bytes"));
    const uint64_t size = payloadUInt64(operation, QStringLiteral("size_bytes"));
    if (start == 0 || size == 0) {
        return false;
    }
    // Saturated, so a size typed past the end of the range cannot wrap round to an end before
    // the partition it covers.
    constexpr uint64_t kMax = std::numeric_limits<uint64_t>::max();
    const uint64_t end = size > kMax - start ? kMax : start + size;
    return std::ranges::any_of(disk.partitions, [start, end](const auto& p) {
        const uint64_t partition_end =
            p.size_bytes > kMax - p.offset_bytes ? kMax : p.offset_bytes + p.size_bytes;
        return start < partition_end && end > p.offset_bytes;
    });
}

bool recoveryCandidateExceedsDisk(const PartitionDiskInfo& disk,
                                  const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::RestoreRecoveredPartition) {
        return false;
    }
    const uint64_t start = payloadUInt64(operation, QStringLiteral("offset_bytes"));
    const uint64_t size = payloadUInt64(operation, QStringLiteral("size_bytes"));
    return start != 0 && size != 0 && (start > disk.size_bytes || size > disk.size_bytes - start);
}

bool missingRecoveryCandidateFields(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::RestoreRecoveredPartition &&
           (payloadUInt64(operation, QStringLiteral("offset_bytes")) == 0 ||
            payloadUInt64(operation, QStringLiteral("size_bytes")) == 0 ||
            operation.payload.value(QStringLiteral("type_id")).toString().trimmed().isEmpty());
}

bool restoreOrMigrateMissingPhysicalTarget(const PartitionOperation& operation) {
    return (operation.type == PartitionOperationType::RestoreImage ||
            operation.type == PartitionOperationType::MigrateOs) &&
           !targetPathIsPhysicalDrive(operation);
}

bool payloadTargetDiskMustExist(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::CloneDisk ||
           operation.type == PartitionOperationType::MigrateOs ||
           operation.type == PartitionOperationType::RestoreImage ||
           operation.type == PartitionOperationType::ClonePartition;
}

bool isUnsafeRawWriteTargetDisk(const PartitionDiskInfo& disk) {
    return disk.is_system || disk.is_boot || disk.is_read_only || disk.is_dynamic ||
           disk.is_storage_spaces;
}

bool isFatToNtfsConversion(const PartitionInfoEx& partition, PartitionOperationType type) {
    if (type != PartitionOperationType::ConvertFileSystem || !partition.volume) {
        return true;
    }
    const QString fs = partition.volume->file_system.toUpper();
    return fs == QStringLiteral("FAT") || fs == QStringLiteral("FAT32");
}

bool mergeSourceIsAdjacentAfterTarget(const PartitionDiskInfo& disk,
                                      const PartitionInfoEx& target,
                                      uint32_t source_partition_number) {
    const auto* source =
        PartitionSafetyValidator::findPartition(disk, PartitionNumber{source_partition_number});
    return (source != nullptr) && source->offset_bytes == target.offset_bytes + target.size_bytes;
}

const PartitionInfoEx* allocateDonorPartition(const PartitionDiskInfo& disk,
                                              const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::AllocateFreeSpace) {
        return nullptr;
    }
    const auto sourcePartition =
        static_cast<uint32_t>(payloadUInt64(operation, QStringLiteral("source_partition_number")));
    return PartitionSafetyValidator::findPartition(disk, PartitionNumber{sourcePartition});
}

bool allocationDonorSizeMismatch(const PartitionInfoEx* donor,
                                 const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::AllocateFreeSpace || (donor == nullptr)) {
        return false;
    }
    const uint64_t sourceSize = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    return sourceSize == 0 || sourceSize != donor->size_bytes;
}

bool allocationDonorIsAdjacentAfterTarget(const PartitionInfoEx& target,
                                          const PartitionInfoEx* donor,
                                          const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::AllocateFreeSpace && (donor != nullptr) &&
           donor->offset_bytes == target.offset_bytes + target.size_bytes;
}

bool allocationDonorIsProtected(const PartitionInfoEx* donor, const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::AllocateFreeSpace && (donor != nullptr) &&
           (PartitionSafetyValidator::isSystemProtectedPartition(*donor) || donor->is_read_only);
}

bool allocationDonorMissingMountedVolume(const PartitionInfoEx* donor,
                                         const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::AllocateFreeSpace && (donor != nullptr) &&
           (!donor->volume || donor->volume->drive_letter.isEmpty());
}

bool allocationDonorVolumePayloadMismatch(const PartitionInfoEx* donor,
                                          const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::AllocateFreeSpace || (donor == nullptr) ||
        !donor->volume) {
        return false;
    }
    const QString payloadDrive =
        operation.payload.value(QStringLiteral("source_drive_letter")).toString().left(1).toUpper();
    const QString payloadFileSystem = operation.payload.value(QStringLiteral("source_file_system"))
                                          .toString()
                                          .trimmed()
                                          .toUpper();
    return payloadDrive != donor->volume->drive_letter.left(1).toUpper() ||
           payloadFileSystem != donor->volume->file_system.trimmed().toUpper();
}

bool allocationAmountMissing(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::AllocateFreeSpace &&
           payloadUInt64(operation, QStringLiteral("bytes_to_allocate")) == 0;
}

bool allocationLeavesDonorTooSmall(const PartitionInfoEx* donor,
                                   const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::AllocateFreeSpace || (donor == nullptr)) {
        return false;
    }
    const uint64_t bytes = payloadUInt64(operation, QStringLiteral("bytes_to_allocate"));
    if (bytes == 0 || bytes >= donor->size_bytes) {
        return bytes >= donor->size_bytes;
    }
    const uint64_t remainingBytes = donor->size_bytes - bytes;
    return remainingBytes <
           saturatingAdd(usedBytes(*donor), kAllocateFreeSpaceMinimumRemainderBytes);
}

bool allocationMissingBackup(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::AllocateFreeSpace &&
           (normalizedBackupDirectory(operation).isEmpty() ||
            normalizedBackupVolumeGuid(operation).isEmpty());
}

bool allocationBackupOnTargetOrDonor(const PartitionInfoEx& target,
                                     const PartitionInfoEx* donor,
                                     const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::AllocateFreeSpace) {
        return false;
    }
    return (target.volume && backupVolumeMatches(operation, *target.volume)) ||
           ((donor != nullptr) && donor->volume && backupVolumeMatches(operation, *donor->volume));
}

bool allocationMissingConfirmation(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::AllocateFreeSpace &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool isSupportedBackupRestoreFileSystem(const QString& fs) {
    const QString normalized = fs.trimmed().toUpper();
    return normalized == QStringLiteral("NTFS") || normalized == QStringLiteral("FAT32") ||
           normalized == QStringLiteral("EXFAT");
}

QString payloadFileSystem(const PartitionOperation& operation, const PartitionInfoEx& partition) {
    return operation.payload.value(QStringLiteral("file_system"))
        .toString(partition.volume ? partition.volume->file_system : QStringLiteral("NTFS"))
        .trimmed();
}

bool backupRestorePartitionOperation(PartitionOperationType type) {
    return type == PartitionOperationType::MovePartition ||
           type == PartitionOperationType::ConvertPrimaryLogical ||
           type == PartitionOperationType::ChangeVolumeSerialNumber;
}

bool backupRestoreMissingMountedVolume(const PartitionInfoEx& partition,
                                       const PartitionOperation& operation) {
    return backupRestorePartitionOperation(operation.type) &&
           (!partition.volume || partition.volume->drive_letter.isEmpty());
}

bool backupRestoreMissingBackup(const PartitionOperation& operation) {
    return backupRestorePartitionOperation(operation.type) &&
           (normalizedBackupDirectory(operation).isEmpty() ||
            normalizedBackupVolumeGuid(operation).isEmpty());
}

bool backupRestoreBackupOnTargetVolume(const PartitionInfoEx& partition,
                                       const PartitionOperation& operation) {
    return backupRestorePartitionOperation(operation.type) && partition.volume &&
           backupVolumeMatches(operation, *partition.volume);
}

bool backupRestoreMissingConfirmation(const PartitionOperation& operation) {
    return backupRestorePartitionOperation(operation.type) &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool backupRestoreUnsupportedFileSystem(const PartitionInfoEx& partition,
                                        const PartitionOperation& operation) {
    return backupRestorePartitionOperation(operation.type) &&
           !isSupportedBackupRestoreFileSystem(payloadFileSystem(operation, partition));
}

bool movePartitionMissingTarget(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::MovePartition &&
           (payloadUInt64(operation, QStringLiteral("target_offset_bytes")) == 0 ||
            payloadUInt64(operation, QStringLiteral("target_size_bytes")) == 0);
}

bool movePartitionIsNoop(const PartitionInfoEx& partition, const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::MovePartition &&
           payloadUInt64(operation, QStringLiteral("target_offset_bytes")) ==
               partition.offset_bytes &&
           payloadUInt64(operation, QStringLiteral("target_size_bytes")) == partition.size_bytes;
}

bool movePartitionShrinksBelowUsedBytes(const PartitionInfoEx& partition,
                                        const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::MovePartition &&
           payloadUInt64(operation, QStringLiteral("target_size_bytes")) < usedBytes(partition);
}

bool movePartitionExceedsDisk(const PartitionDiskInfo& disk, const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::MovePartition) {
        return false;
    }
    const uint64_t start = payloadUInt64(operation, QStringLiteral("target_offset_bytes"));
    const uint64_t size = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    return start == 0 || size == 0 || start > disk.size_bytes || size > disk.size_bytes - start;
}

bool movePartitionOverlapsOtherPartitions(const PartitionDiskInfo& disk,
                                          const PartitionInfoEx& partition,
                                          const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::MovePartition ||
        movePartitionExceedsDisk(disk, operation)) {
        return false;
    }
    const uint64_t start = payloadUInt64(operation, QStringLiteral("target_offset_bytes"));
    const uint64_t end = start + payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    return std::ranges::any_of(disk.partitions, [&](const auto& candidate) {
        if (candidate.partition_number == partition.partition_number) {
            return false;
        }
        const uint64_t candidateEnd = candidate.offset_bytes + candidate.size_bytes;
        return start < candidateEnd && end > candidate.offset_bytes;
    });
}

bool primaryLogicalTargetLayoutInvalid(const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::ConvertPrimaryLogical) {
        return false;
    }
    const QString targetLayout =
        operation.payload.value(QStringLiteral("target_layout")).toString().trimmed().toLower();
    return targetLayout != QStringLiteral("primary") && targetLayout != QStringLiteral("logical");
}

bool primaryLogicalRequiresMbrDisk(const PartitionDiskInfo& disk,
                                   const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ConvertPrimaryLogical &&
           disk.partition_style.compare(QStringLiteral("MBR"), Qt::CaseInsensitive) != 0;
}

bool primaryLogicalRequiresSingleVolumeDisk(const PartitionDiskInfo& disk,
                                            const PartitionOperation& operation) {
    // A logical partition lives in an extended container, which Windows lists as a partition of
    // its own (Type "Extended"). Counted, it refused every logical-to-primary conversion
    // (operation proof, 2026-11-12); the rule is about the data partitions, and the script asks
    // the same rule of the disk at Apply (dataPartitionsOnlyPowerShell).
    const auto data_partitions =
        std::ranges::count_if(disk.partitions, [](const PartitionInfoEx& partition) {
            return !isExtendedPartitionContainer(partition.type_name);
        });
    return operation.type == PartitionOperationType::ConvertPrimaryLogical && data_partitions != 1;
}

bool dynamicToBasicMissingPayload(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ConvertDynamicDiskToBasic &&
           (payloadUInt64(operation, QStringLiteral("source_size_bytes")) == 0 ||
            operation.payload.value(QStringLiteral("drive_letter"))
                .toString()
                .trimmed()
                .isEmpty() ||
            operation.payload.value(QStringLiteral("file_system")).toString().trimmed().isEmpty() ||
            normalizedBackupDirectory(operation).isEmpty() ||
            normalizedBackupVolumeGuid(operation).isEmpty());
}

bool dynamicToBasicMissingConfirmation(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ConvertDynamicDiskToBasic &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool dynamicToBasicUnsupportedFileSystem(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ConvertDynamicDiskToBasic &&
           !isSupportedBackupRestoreFileSystem(
               operation.payload.value(QStringLiteral("file_system")).toString());
}

bool dynamicToBasicBackupOnSourceVolume(const PartitionDiskInfo& disk,
                                        const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::ConvertDynamicDiskToBasic) {
        return false;
    }
    return disk.partitions.size() == 1 && disk.partitions.first().volume &&
           backupVolumeMatches(operation, *disk.partitions.first().volume);
}

bool dynamicToBasicUnsupportedDisk(const PartitionDiskInfo& disk,
                                   const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ConvertDynamicDiskToBasic &&
           (!disk.is_dynamic || disk.partitions.size() != 1);
}

// Drive letter of the single live volume a whole-disk backup/recreate destroys and rebuilds.
QString singleVolumeDriveLetter(const PartitionDiskInfo& disk) {
    if (disk.partitions.size() != 1 || !disk.partitions.first().volume) {
        return {};
    }
    return disk.partitions.first().volume->drive_letter.left(1).toUpper();
}

// The recreate size and drive letter arrive in the payload, but the volume being wiped and
// rebuilt is the live one the validator approved. A declared size that does not match the live
// volume recreates the wrong geometry -- and a size too small to hold the backup is only
// discovered after the source has already been destroyed -- so both are bound to inventory
// here and any mismatch fails closed rather than being trusted.
bool dynamicToBasicSourceIdentityMismatch(const PartitionDiskInfo& disk,
                                          const PartitionOperation& operation) {
    if (operation.type != PartitionOperationType::ConvertDynamicDiskToBasic ||
        disk.partitions.size() != 1) {
        return false;  // Disk shape is already refused by dynamicToBasicUnsupportedDisk.
    }
    const QString letter = operation.payload.value(QStringLiteral("drive_letter"))
                               .toString()
                               .trimmed()
                               .left(1)
                               .toUpper();
    const QString liveLetter = singleVolumeDriveLetter(disk);
    return liveLetter.isEmpty() || letter != liveLetter ||
           payloadUInt64(operation, QStringLiteral("source_size_bytes")) !=
               disk.partitions.first().size_bytes;
}

// Same binding for the primary/logical rebuild: the partition the validator approved is the
// one diskpart deletes and recreates, so the declared source size must be that partition's
// live size and never a caller-declared value.
bool primaryLogicalSourceSizeMismatch(const PartitionInfoEx& partition,
                                      const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::ConvertPrimaryLogical &&
           payloadUInt64(operation, QStringLiteral("source_size_bytes")) != partition.size_bytes;
}

void validatePartitionTargetState(const PartitionDiskInfo& disk,
                                  const PartitionInfoEx& partition,
                                  const PartitionOperation& operation,
                                  PartitionValidationResult* result) {
    addBlockerIf(result,
                 partition.volume_lookup_failed,
                 QStringLiteral("Mounted volume metadata is unknown because its lookup failed"));
    addBlockerIf(result,
                 hasUnknownBitLockerState(partition),
                 QStringLiteral("BitLocker protection and lock state could not be determined"));
    addBlockerIf(result,
                 (disk.is_read_only || partition.is_read_only) &&
                     operation.type != PartitionOperationType::CreateImage &&
                     operation.type != PartitionOperationType::ClonePartition,
                 QStringLiteral("Target partition is read-only"));
    addBlockerIf(result,
                 disk.is_dynamic || disk.is_storage_spaces,
                 QStringLiteral("Dynamic disks and Storage Spaces are read-only in v1"));
    addBlockerIf(result,
                 blocksProtectedPartition(partition, operation.type),
                 QStringLiteral(
                     "System, boot, EFI, MSR, and recovery partitions are protected in v1"));
    addBlockerIf(
        result,
        blocksCurrentOsDiskPartitionMutation(disk, operation.type),
        QStringLiteral(
            "Destructive changes to a partition on the current OS disk are blocked in v1"));
    addBlockerIf(result,
                 hasLockedBitLockerVolume(partition) &&
                     operation.type != PartitionOperationType::BitLockerUnlock,
                 QStringLiteral("BitLocker volume is locked"));
    // Deliberate warning-level policy (not a blocker): this is a technician tool, so an
    // unlocked-BitLocker or dirty-volume state advises suspend/repair but does not force it
    // -- the technician may knowingly proceed. The fail-closed guards above (read-only,
    // locked BitLocker, protected partitions) still hard-block; these two stay advisory.
    addWarningIf(
        result,
        hasUnlockedBitLockerVolume(partition) && !isBitLockerManagementOperation(operation.type),
        QStringLiteral("BitLocker is enabled; suspend protection before applying changes"));
    addWarningIf(result,
                 hasDirtyVolume(partition, operation.type),
                 QStringLiteral("File system dirty bit is set; run repair first"));
    addWarningIf(result,
                 hasUnknownDirtyVolume(partition, operation.type),
                 unknownDirtyVolumeWarning(partition));
}

void validatePartitionMetadataOperation(const PartitionDiskInfo& disk,
                                        const PartitionInfoEx& partition,
                                        const PartitionOperation& operation,
                                        PartitionValidationResult* result) {
    addBlockerIf(
        result,
        requiresDriveLetter(operation.type) && !isNonNativeFileSystemToolOperation(operation) &&
            (!partition.volume || partition.volume->drive_letter.isEmpty()),
        QStringLiteral("Selected operation requires a mounted volume with a drive letter"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::SetPartitionActive &&
                     disk.partition_style.compare(QStringLiteral("MBR"), Qt::CaseInsensitive) != 0,
                 QStringLiteral("Active flag is only valid on MBR disks"));
    const QString type_blocker =
        operation.type == PartitionOperationType::SetPartitionTypeId
            ? PartitionSafetyValidator::partitionTypeBlocker(
                  disk.partition_style,
                  operation.payload.value(QStringLiteral("type_id")).toString())
            : QString();
    addBlockerIf(result, !type_blocker.isEmpty(), type_blocker);
    addBlockerIf(result,
                 operation.type == PartitionOperationType::DefragVolume && diskLooksSsd(disk),
                 QStringLiteral("HDD defrag is blocked on SSD/NVMe media"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::DefragVolume && !diskLooksHdd(disk) &&
                     !diskMediaUnknownUntilApply(disk),
                 QStringLiteral("HDD defrag requires media reported as HDD"));
    addBlockerIf(result,
                 backupRestoreMissingMountedVolume(partition, operation),
                 QStringLiteral("Operation requires a mounted volume with a drive letter"));
    addBlockerIf(result,
                 backupRestoreUnsupportedFileSystem(partition, operation),
                 QStringLiteral("Backup/recreate operation supports NTFS, FAT32, and exFAT only"));
    addBlockerIf(result,
                 backupRestoreMissingBackup(operation),
                 QStringLiteral("Operation requires an off-volume backup directory"));
    addBlockerIf(result,
                 backupRestoreBackupOnTargetVolume(partition, operation),
                 QStringLiteral("Backup directory must not be on the selected volume"));
    addBlockerIf(result,
                 backupRestoreMissingConfirmation(operation),
                 QStringLiteral("Operation requires destructive backup/restore confirmation"));
    addBlockerIf(result,
                 primaryLogicalRequiresMbrDisk(disk, operation),
                 QStringLiteral("Primary/logical conversion requires an MBR data disk"));
    addBlockerIf(result,
                 primaryLogicalRequiresSingleVolumeDisk(disk, operation),
                 QStringLiteral(
                     "Primary/logical conversion requires a single mounted data partition"));
    addBlockerIf(result,
                 primaryLogicalTargetLayoutInvalid(operation),
                 QStringLiteral(
                     "Primary/logical conversion requires primary or logical target layout"));
    addBlockerIf(result,
                 primaryLogicalSourceSizeMismatch(partition, operation),
                 QStringLiteral(
                     "Primary/logical source size must match the live selected partition"));
}

void validateImageRestoreContentBlockers(const PartitionInfoEx& partition,
                                         const PartitionOperation& operation,
                                         PartitionValidationResult* result) {
    addBlockerIf(result,
                 createImageTargetsRawDevice(operation),
                 QStringLiteral("Create Image destination must be a file path, not a raw device"));
    addBlockerIf(result,
                 requiresTargetOverwriteConfirmation(operation),
                 QStringLiteral("Target partition overwrite confirmation is required"));
    addBlockerIf(result,
                 restoreImageMissingKnownSizes(operation),
                 QStringLiteral("Restore Image requires known image and target sizes"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::RestoreImage &&
                     blocksTooSmallCloneTarget(operation),
                 QStringLiteral("Target partition is smaller than the image"));
    addBlockerIf(result,
                 createImageTargetsSourcePartition(partition, operation),
                 QStringLiteral("Create Image destination cannot be on the source partition"));
}

// A6: a Format that opts into FileVault encryption must carry a non-empty password and target
// APFS; otherwise the operation fails closed rather than emitting an inconsistent format.
bool apfsEncryptedFormatRequested(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::Format &&
           payloadBool(operation, QString::fromLatin1(kApfsEncryptVolumePayload));
}

bool apfsEncryptedFormatMissingPassword(const PartitionOperation& operation) {
    return apfsEncryptedFormatRequested(operation) &&
           operation.payload.value(QString::fromLatin1(kApfsVolumePasswordPayload))
               .toString()
               .isEmpty();
}

// The writer refuses an APFS volume without a name ("APFS format requires a non-empty volume
// name"), and the Format dialog starts from the partition's current label, which a RAW or
// unlabeled volume does not have: the VM proof (2026-11-11) failed at Apply with only "APFS
// writer helper failed with exit code 1". Refused at Add to Queue instead, saying what to do.
bool apfsFormatWithoutVolumeName(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::Format &&
           isApfsFileSystemToken(
               operation.payload.value(QStringLiteral("file_system")).toString()) &&
           operation.payload.contains(QStringLiteral("label")) &&
           operation.payload.value(QStringLiteral("label")).toString().trimmed().isEmpty();
}

bool apfsEncryptedFormatWrongFileSystem(const PartitionOperation& operation) {
    return apfsEncryptedFormatRequested(operation) &&
           !isApfsFileSystemToken(
               operation.payload.value(QStringLiteral("file_system")).toString());
}

void validateNonNativeToolContentBlockers(const PartitionInfoEx& partition,
                                          const PartitionOperation& operation,
                                          PartitionValidationResult* result) {
    addBlockerIf(result,
                 operation.type == PartitionOperationType::Format &&
                     operation.target.partition_number.value() == 0,
                 QStringLiteral("Format requires a partition identity"));
    addBlockerIf(result,
                 apfsFormatWithoutVolumeName(operation),
                 QStringLiteral("An APFS volume needs a name: type one in Volume label"));
    addBlockerIf(
        result,
        nonNativeToolUnsupportedOperation(operation),
        QStringLiteral(
            "Non-Windows filesystem tool support is limited to format, repair, resize, APFS "
            "copy-on-write root-file/root-directory mutation, and HFS+ staged file mutation"));
    addBlockerIf(
        result,
        nonNativeToolUnsupportedFileSystem(operation),
        QStringLiteral(
            "Non-Windows write support is limited to ext2/ext3/ext4 create/format/repair/resize, "
            "HFS+/HFSX create/format/repair/staged file mutation, Linux swap create/format, and "
            "APFS generated create/format/repair and copy-on-write root-file/root-directory "
            "mutation"));
    addBlockerIf(result,
                 nonNativeToolMissingTarget(operation),
                 QStringLiteral(
                     "Non-Windows filesystem tool target must match the selected raw partition"));
    addBlockerIf(result,
                 nonNativeToolMissingConfirmation(operation),
                 QStringLiteral(
                     "Non-Windows filesystem tool operation requires destructive confirmation"));
    addBlockerIf(result,
                 nonNativeResizeShrinkNeedsUsageMetadata(partition, operation),
                 QStringLiteral("Ext shrink requires detected filesystem usage metadata"));
    addBlockerIf(result,
                 apfsEncryptedFormatMissingPassword(operation),
                 QStringLiteral("APFS encrypted format requires a volume password"));
    addBlockerIf(result,
                 apfsEncryptedFormatWrongFileSystem(operation),
                 QStringLiteral("Volume encryption is only supported for APFS format"));
    addBlockerIf(result,
                 apfsEncryptedFormatRequested(operation) &&
                     operation.target.size_bytes > kMaximumApfsEncryptedFormatBytes,
                 QStringLiteral("APFS encryption is limited to containers up to 128 MiB; format "
                                "this partition without encryption, or use a smaller one"));
}

void validateApfsRootMutationContentBlockers(const PartitionOperation& operation,
                                             PartitionValidationResult* result) {
    addBlockerIf(result,
                 apfsRootFileMutationMissingToolMarker(operation),
                 QStringLiteral("APFS COW mutation must use non-Windows tool payload"));
    addBlockerIf(result,
                 apfsRootFileMutationUnsupportedFileSystem(operation),
                 QStringLiteral("APFS COW mutation requires APFS file system"));
    addBlockerIf(result,
                 apfsRootFileMutationMissingTarget(operation),
                 QStringLiteral("APFS COW mutation target must match selected raw partition"));
    addBlockerIf(result,
                 apfsRootFileMutationMissingConfirmation(operation),
                 QStringLiteral("APFS COW mutation requires destructive confirmation"));
    addBlockerIf(result,
                 apfsRootFileMutationMissingCowCertification(operation),
                 QStringLiteral("APFS root mutation requires the copy-on-write write engine"));
    addBlockerIf(result,
                 apfsRootFileMutationMissingFileName(operation),
                 apfsRootMutationMissingNameMessage(operation.type));
    addBlockerIf(result,
                 apfsRootFileMutationMissingPayload(operation),
                 QStringLiteral("APFS root or child-file write/patch requires a payload"));
    addBlockerIf(result,
                 apfsVolumeLabelMutationMissingLabel(operation),
                 QStringLiteral("APFS volume-label mutation requires a label"));
    addBlockerIf(result,
                 apfsVolumeLabelMutationInvalidLabel(operation),
                 QStringLiteral("APFS volume-label mutation label must fit APFS UTF-8 field and "
                                "not contain path separators"));
    addBlockerIf(result,
                 apfsRootFilePatchMissingOffset(operation),
                 QStringLiteral("APFS root or child-file patch requires a byte offset"));
}

void validateHfsFileMutationContentBlockers(const PartitionOperation& operation,
                                            PartitionValidationResult* result) {
    addBlockerIf(result,
                 hfsFileMutationMissingToolMarker(operation),
                 QStringLiteral("HFS+ file mutation must use non-Windows tool payload"));
    addBlockerIf(result,
                 hfsFileMutationUnsupportedFileSystem(operation),
                 QStringLiteral("HFS+ file mutation requires HFS+ or HFSX file system"));
    addBlockerIf(result,
                 hfsFileMutationMissingTarget(operation),
                 QStringLiteral("HFS+ file mutation target must match selected raw partition"));
    addBlockerIf(result,
                 hfsFileMutationMissingConfirmation(operation),
                 QStringLiteral("HFS+ file mutation requires destructive confirmation"));
    addBlockerIf(result,
                 hfsFileMutationMissingPath(operation),
                 QStringLiteral("HFS+ file mutation requires an HFS path"));
    addBlockerIf(result,
                 hfsRenameMoveMissingDestinationPath(operation),
                 QStringLiteral("HFS+ rename/move requires a destination HFS path"));
    addBlockerIf(result,
                 hfsFileMutationMissingPayload(operation),
                 QStringLiteral("HFS+ write/replace mutation requires a payload"));
    addBlockerIf(result,
                 hfsAttributeMutationMissingIdentity(operation),
                 QStringLiteral("HFS+ attribute mutation requires file ID and attribute name"));
    addBlockerIf(result,
                 hfsSecureWipeUnsupported(operation),
                 QStringLiteral("HFS+ secure block wipe is supported only for delete-file or "
                                "delete-folder-tree mutations"));
}

void validateNonNativeContentBlockers(const PartitionInfoEx& partition,
                                      const PartitionOperation& operation,
                                      PartitionValidationResult* result) {
    validateNonNativeToolContentBlockers(partition, operation, result);
    validateApfsRootMutationContentBlockers(operation, result);
    validateHfsFileMutationContentBlockers(operation, result);
}

void validateResizeContentBlockers(const PartitionInfoEx& partition,
                                   const PartitionOperation& operation,
                                   PartitionValidationResult* result) {
    const QString file_system_blocker = resizeFileSystemBlocker(partition, operation);
    addBlockerIf(result, !file_system_blocker.isEmpty(), file_system_blocker);
    addBlockerIf(result,
                 resizeTargetMissing(operation),
                 QStringLiteral("Resize target size is required"));
    addBlockerIf(result,
                 resizeTargetIsNoop(partition, operation),
                 QStringLiteral("Resize target must change the selected partition size"));
    addBlockerIf(result,
                 resizeShrinksBelowUsedBytes(partition, operation),
                 QStringLiteral("Resize target is smaller than used volume space"));
    addBlockerIf(result,
                 resizeRequestsStartMove(operation),
                 QStringLiteral("Moving partition starts requires an offline move engine"));
    addBlockerIf(result,
                 resizeRequestsDonorSpace(operation),
                 QStringLiteral(
                     "Donor-space extend requires an offline move engine, which this version "
                     "does not have"));
}

void validateConversionAndClusterBlockers(const PartitionInfoEx& partition,
                                          const PartitionOperation& operation,
                                          PartitionValidationResult* result) {
    addBlockerIf(result,
                 operation.type == PartitionOperationType::ConvertFileSystem &&
                     !isFatToNtfsConversion(partition, operation.type),
                 QStringLiteral("File-system conversion supports FAT/FAT32 to NTFS only"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::ChangeClusterSize &&
                     !isSupportedExplicitChangeClusterUnit(operation),
                 QStringLiteral(
                     "Cluster-size change requires an explicit supported allocation unit size"));
    addBlockerIf(result,
                 changeClusterMissingBackup(operation),
                 QStringLiteral("Cluster-size change requires an off-volume backup directory"));
    addBlockerIf(result,
                 changeClusterBackupOnTargetVolume(partition, operation),
                 QStringLiteral("Backup directory must not be on the selected volume"));
    addBlockerIf(result,
                 changeClusterMissingConfirmation(operation),
                 QStringLiteral("Cluster-size change requires destructive reformat confirmation"));
}

void validatePartitionCloneRegionBlockers(const PartitionOperation& operation,
                                          PartitionValidationResult* result) {
    addBlockerIf(result,
                 clonePartitionRegionMissingFields(operation),
                 QStringLiteral("Partition clone target region requires a physical disk path, "
                                "target disk, target offset, and target size"));
    addBlockerIf(result,
                 clonePartitionPhysicalTargetMissingRegion(operation),
                 QStringLiteral("Partition clone raw physical disk targets require an explicit "
                                "target disk and offset"));
    addBlockerIf(result,
                 clonePartitionMissingKnownSourceSize(operation),
                 QStringLiteral("Partition clone requires a known source partition size"));
    addBlockerIf(result,
                 blocksTooSmallPartitionCloneTarget(operation),
                 QStringLiteral("Target partition region is smaller than the source partition"));
    addBlockerIf(
        result,
        requiresPartitionCloneTargetConfirmation(operation),
        QStringLiteral(
            "Partition clone to a raw device or target region requires overwrite confirmation"));
}

void validateSplitMoveContentBlockers(const PartitionInfoEx& partition,
                                      const PartitionOperation& operation,
                                      PartitionValidationResult* result) {
    const auto split_size = payloadUInt64(operation, QStringLiteral("first_size_bytes"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::Split &&
                     (split_size == 0 || split_size >= partition.size_bytes),
                 QStringLiteral("Split size must be smaller than the selected partition"));
    addBlockerIf(result,
                 movePartitionMissingTarget(operation),
                 QStringLiteral("Move Partition requires target offset and size"));
    addBlockerIf(result,
                 movePartitionIsNoop(partition, operation),
                 QStringLiteral("Move Partition target must change offset or size"));
    addBlockerIf(result,
                 movePartitionShrinksBelowUsedBytes(partition, operation),
                 QStringLiteral("Move Partition target is smaller than used volume space"));
}

void validatePartitionContentOperation(const PartitionInfoEx& partition,
                                       const PartitionOperation& operation,
                                       PartitionValidationResult* result) {
    validateImageRestoreContentBlockers(partition, operation, result);
    validateNonNativeContentBlockers(partition, operation, result);
    validateResizeContentBlockers(partition, operation, result);
    validateConversionAndClusterBlockers(partition, operation, result);
    validatePartitionCloneRegionBlockers(operation, result);
    validateSplitMoveContentBlockers(partition, operation, result);
}

void validatePartitionCompositeOperation(const PartitionDiskInfo& disk,
                                         const PartitionInfoEx& partition,
                                         const PartitionOperation& operation,
                                         PartitionValidationResult* result) {
    const auto merge_source =
        static_cast<uint32_t>(payloadUInt64(operation, QStringLiteral("source_partition_number")));
    const auto* allocationDonor = allocateDonorPartition(disk, operation);
    addBlockerIf(result,
                 operation.type == PartitionOperationType::Merge &&
                     !mergeSourceIsAdjacentAfterTarget(disk, partition, merge_source),
                 QStringLiteral(
                     "Merge source must be an existing adjacent partition after target"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::AllocateFreeSpace &&
                     (allocationDonor == nullptr),
                 QStringLiteral("Allocate Free Space requires an existing donor partition"));
    addBlockerIf(result,
                 allocationDonorSizeMismatch(allocationDonor, operation),
                 QStringLiteral("Allocate Free Space donor identity is missing or stale"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::AllocateFreeSpace &&
                     (allocationDonor != nullptr) &&
                     !allocationDonorIsAdjacentAfterTarget(partition, allocationDonor, operation),
                 QStringLiteral(
                     "Allocate Free Space donor must be directly after the target partition"));
    addBlockerIf(result,
                 allocationDonorIsProtected(allocationDonor, operation),
                 QStringLiteral("Allocate Free Space donor partition is protected or read-only"));
    addBlockerIf(result,
                 allocationDonorMissingMountedVolume(allocationDonor, operation),
                 QStringLiteral("Allocate Free Space donor requires a mounted drive letter"));
    addBlockerIf(result,
                 allocationDonorVolumePayloadMismatch(allocationDonor, operation),
                 QStringLiteral("Allocate Free Space donor volume identity is missing or stale"));
    addBlockerIf(result,
                 allocationAmountMissing(operation),
                 QStringLiteral("Allocate Free Space amount is required"));
    addBlockerIf(result,
                 allocationLeavesDonorTooSmall(allocationDonor, operation),
                 QStringLiteral(
                     "Allocate Free Space donor must retain existing data plus safety reserve"));
    addBlockerIf(result,
                 allocationMissingBackup(operation),
                 QStringLiteral("Allocate Free Space requires an off-volume backup directory"));
    addBlockerIf(result,
                 allocationBackupOnTargetOrDonor(partition, allocationDonor, operation),
                 QStringLiteral("Backup directory must not be on the target or donor volume"));
    addBlockerIf(result,
                 allocationMissingConfirmation(operation),
                 QStringLiteral("Allocate Free Space requires destructive backup confirmation"));
    addBlockerIf(result,
                 resizeExtendsBeyondAdjacentFreeSpace(disk, partition, operation),
                 QStringLiteral("Resize target exceeds contiguous free space after the partition"));
    addBlockerIf(result,
                 movePartitionExceedsDisk(disk, operation),
                 QStringLiteral("Move Partition target exceeds disk bounds"));
    addBlockerIf(result,
                 movePartitionOverlapsOtherPartitions(disk, partition, operation),
                 QStringLiteral("Move Partition target overlaps another partition"));
    addWarningIf(result,
                 (operation.type == PartitionOperationType::WipePartition ||
                  operation.type == PartitionOperationType::WipeFreeSpace) &&
                     disk.media_type.contains(QStringLiteral("SSD"), Qt::CaseInsensitive),
                 QStringLiteral(
                     "SSD wipe uses software clear; vendor secure erase is required for purge"));
}

}  // namespace

uint64_t jsonUInt64(const QJsonObject& object, const QString& key) {
    const auto value = object.value(key);
    if (value.isDouble()) {
        // Clamped at zero: a negative cast straight to uint64_t wraps to ~1.8e19, and this reads
        // partition offsets and sizes.
        return static_cast<uint64_t>(std::max(0.0, value.toDouble()));
    }
    bool ok = false;
    const uint64_t parsed = value.toString().toULongLong(&ok);
    return ok ? parsed : 0;
}

uint64_t saturatingAdd(uint64_t left, uint64_t right) {
    if (std::numeric_limits<uint64_t>::max() - left < right) {
        return std::numeric_limits<uint64_t>::max();
    }
    return left + right;
}

uint64_t usedBytes(const PartitionInfoEx& partition) {
    if (!partition.volume || partition.volume->total_bytes < partition.volume->free_bytes) {
        return 0;
    }
    return partition.volume->total_bytes - partition.volume->free_bytes;
}

uint64_t adjacentFreeBytesAfter(const PartitionDiskInfo& disk, const PartitionInfoEx& partition) {
    const uint64_t partitionEnd = saturatingAdd(partition.offset_bytes, partition.size_bytes);
    const auto it = std::ranges::find_if(disk.unallocated_regions,

                                         [partitionEnd](const auto& region) {
                                             return region.offset_bytes == partitionEnd;
                                         });
    return it == disk.unallocated_regions.cend() ? 0 : it->size_bytes;
}


bool diskLooksSsd(const PartitionDiskInfo& disk) {
    const QString media =
        QStringLiteral("%1 %2 %3").arg(disk.media_type, disk.bus_type, disk.model).toUpper();
    return media.contains(QStringLiteral("SSD")) || media.contains(QStringLiteral("NVME"));
}

bool diskMediaIsUnspecified(const PartitionDiskInfo& disk) {
    return disk.media_type.compare(QStringLiteral("Unspecified"), Qt::CaseInsensitive) == 0;
}

bool diskLooksHdd(const PartitionDiskInfo& disk) {
    const QString media = QStringLiteral("%1 %2").arg(disk.media_type, disk.model).toUpper();
    if (media.contains(QStringLiteral("HDD")) || media.contains(QStringLiteral("HARD"))) {
        return true;
    }
    return diskMediaIsUnspecified(disk) && disk.rotation_rate_rpm > 0 && !diskLooksSsd(disk);
}

bool diskMediaUnknownUntilApply(const PartitionDiskInfo& disk) {
    return disk.rotation_rate_pending && !diskLooksSsd(disk) && !diskLooksHdd(disk);
}


const PartitionDiskInfo* PartitionSafetyValidator::findDisk(const PartitionInventory& inventory,
                                                            DiskNumber disk_number) {
    auto it = std::ranges::find_if(inventory.disks, [disk_number](const auto& d) {
        return d.disk_number == disk_number;
    });
    return it == inventory.disks.end() ? nullptr : &(*it);
}

const PartitionInfoEx* PartitionSafetyValidator::findPartition(const PartitionDiskInfo& disk,
                                                               PartitionNumber partition_number) {
    auto it = std::ranges::find_if(disk.partitions, [partition_number](const auto& p) {
        return p.partition_number == partition_number;
    });
    return it == disk.partitions.end() ? nullptr : &(*it);
}

std::optional<int> PartitionSafetyValidator::mbrPartitionType(const QString& typed) {
    const auto value = mbrTypeByte(typed);
    if (!value ||
        std::ranges::find(kTableBreakingMbrTypes, *value) != std::end(kTableBreakingMbrTypes)) {
        return std::nullopt;
    }
    return value;
}

QString PartitionSafetyValidator::partitionTypeBlocker(const QString& partition_style,
                                                       const QString& typed) {
    const QString table = partition_style.trimmed().toUpper();
    if (table == QStringLiteral("MBR")) {
        if (mbrPartitionType(typed)) {
            return {};
        }
        return mbrTypeByte(typed)
                   ? QStringLiteral(
                         "That MBR partition type would break the disk's partition table: 00 marks "
                         "an empty entry, 05, 0F and 85 an extended partition, and EE a GPT disk's "
                         "protective partition.")
                   : QStringLiteral(
                         "An MBR partition type is one byte in hex, such as 07 or 83 "
                         "(83, 0x83 and 83h all mean 83).");
    }
    if (table == QStringLiteral("GPT")) {
        const QUuid type(typed.trimmed());
        if (type.isNull()) {
            return QStringLiteral(
                "A GPT partition type is a GUID other than all zeros, such as "
                "{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}.");
        }
        return {};
    }
    return QStringLiteral("Changing a partition type needs an MBR or GPT disk.");
}

QString PartitionSafetyValidator::thinDiskFullFormatRefusal(const QString& what) {
    return what + QStringLiteral(
                      " needs a full format, and Windows does not allow one on a thin-provisioned "
                      "disk, such as a virtual disk file. Nothing was changed.");
}

bool PartitionSafetyValidator::isSystemProtectedPartition(const PartitionInfoEx& partition) {
    return partition.is_system || partition.is_boot || partition.is_efi || partition.is_msr ||
           partition.is_recovery;
}

static void validateImageCaptureSourceState(const PartitionDiskInfo& disk,
                                            const PartitionOperation& operation,
                                            PartitionValidationResult* result) {
    const QString source = operation.payload.value(QStringLiteral("source_path")).toString();
    if (operation.type != PartitionOperationType::CreateImage || !isWindowsRawDevicePath(source)) {
        return;
    }
    if (!disk.is_offline.has_value()) {
        result->blockers.append(
            QStringLiteral("Create Image source online/offline state is unknown"));
        return;
    }
    const QString mode = operation.payload.value(QStringLiteral("source_capture_mode")).toString();
    if (mode == QStringLiteral("LockedVolumes")) {
        addBlockerIf(result,
                     *disk.is_offline,
                     QStringLiteral("LockedVolumes capture requires an online source disk"));
        return;
    }
    if (mode != QStringLiteral("OfflineDisk")) {
        result->blockers.append(
            QStringLiteral("Create Image requires an explicit source capture mode"));
        return;
    }
    addBlockerIf(result,
                 !*disk.is_offline,
                 QStringLiteral("OfflineDisk capture requires an already-offline source disk"));
    addBlockerIf(result,
                 disk.is_system || disk.is_boot,
                 QStringLiteral("Offline capture cannot target the current OS disk"));
}

PartitionValidationResult PartitionSafetyValidator::validate(const PartitionInventory& inventory,
                                                             const PartitionOperation& operation) {
    PartitionValidationResult result;
    const PartitionDiskInfo* disk = findDisk(inventory, operation.target.disk_number);
    if (disk == nullptr) {
        result.blockers.append(QStringLiteral("Target disk was not found in current inventory"));
        return result;
    }
    if (disk->partition_enumeration_failed) {
        // The disk's partition table could not be read, so NOTHING about it can be validated:
        // an "empty" partition list, an absent system/boot partition and an apparently free
        // region are all unknowns, not facts. Refuse every operation on it rather than let a
        // destructive one run against a layout we never saw.
        result.blockers.append(
            QStringLiteral("Partition enumeration failed for disk %1, so its layout is unknown "
                           "and no operation can be validated against it; refresh the inventory "
                           "first")
                .arg(disk->disk_number.value()));
        return result;
    }

    validateImageCaptureSourceState(*disk, operation, &result);
    addCommonDiskWarnings(*disk, &result);

    if (operationTargetScopeMismatch(operation)) {
        result.blockers.append(QStringLiteral(
            "Operation scope does not match its target kind: a disk-scoped operation "
            "requires a whole-disk target"));
        return result;
    }

    switch (operation.target.kind) {
    case PartitionTargetKind::Disk:
        validateDiskOperation(inventory, *disk, operation, &result);
        break;
    case PartitionTargetKind::Partition:
    case PartitionTargetKind::Volume: {
        const PartitionInfoEx* partition = findPartition(*disk, operation.target.partition_number);
        if (partition == nullptr) {
            result.blockers.append(QStringLiteral("Target partition was not found"));
            break;
        }
        validatePartitionOperation(inventory, *disk, *partition, operation, &result);
        break;
    }
    case PartitionTargetKind::Unallocated:
        validateUnallocatedOperation(*disk, operation, &result);
        break;
    default:
        // An out-of-range target.kind (corrupted/forged) must never fall through with
        // only warnings and leave allowed() true. Fail closed.
        result.blockers.append(QStringLiteral("Unknown partition target kind"));
        break;
    }
    validateWindowsFormatChoice(inventory, *disk, operation, &result);
    validateFullFormatOnThinDisk(*disk, operation, &result);

    return result;
}

static void validateDiskStateBlockers(const PartitionDiskInfo& disk,
                                      const PartitionOperation& operation,
                                      PartitionValidationResult* result) {
    addBlockerIf(result,
                 disk.is_read_only && operation.type != PartitionOperationType::CreateImage,
                 QStringLiteral("Target disk is read-only"));
    addBlockerIf(result,
                 (disk.is_dynamic && !allowsDynamicDiskOperation(operation.type)) ||
                     disk.is_storage_spaces,
                 QStringLiteral("Dynamic disks and Storage Spaces are read-only in v1"));
    addBlockerIf(result,
                 blocksCurrentOsDiskMutation(disk, operation.type),
                 QStringLiteral("Current OS disk destructive mutation is blocked in v1"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::WipeDisk &&
                     (disk.is_system || disk.is_boot),
                 QStringLiteral("Current OS disk wipe is blocked"));
}

static void validateDynamicToBasicBlockers(const PartitionDiskInfo& disk,
                                           const PartitionOperation& operation,
                                           PartitionValidationResult* result) {
    addBlockerIf(result,
                 dynamicToBasicUnsupportedDisk(disk, operation),
                 QStringLiteral(
                     "Dynamic-to-basic conversion requires one mounted simple dynamic volume"));
    addBlockerIf(
        result,
        dynamicToBasicMissingPayload(operation),
        QStringLiteral(
            "Dynamic-to-basic conversion requires source volume, size, file system, and backup"));
    addBlockerIf(result,
                 dynamicToBasicSourceIdentityMismatch(disk, operation),
                 QStringLiteral("Dynamic-to-basic source volume and size must match the live "
                                "volume on the selected disk"));
    addBlockerIf(result,
                 dynamicToBasicUnsupportedFileSystem(operation),
                 QStringLiteral(
                     "Dynamic-to-basic conversion supports NTFS, FAT32, and exFAT only"));
    addBlockerIf(result,
                 dynamicToBasicBackupOnSourceVolume(disk, operation),
                 QStringLiteral("Backup directory must not be on the dynamic source volume"));
    addBlockerIf(
        result,
        dynamicToBasicMissingConfirmation(operation),
        QStringLiteral(
            "Dynamic-to-basic conversion requires destructive backup/restore confirmation"));
}

static void validateDiskStyleBlockers(const PartitionDiskInfo& disk,
                                      const PartitionOperation& operation,
                                      PartitionValidationResult* result) {
    addBlockerIf(result,
                 blocksDataDiskStyleConversion(disk, operation.type),
                 QStringLiteral(
                     "Data disk partition-style conversion requires an empty disk in v1"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::InitializeDisk &&
                     !disk.partitions.isEmpty(),
                 QStringLiteral("Initialize Disk requires an empty/raw disk"));
    addBlockerIf(result,
                 operation.type == PartitionOperationType::DeleteAllPartitions &&
                     disk.partitions.isEmpty(),
                 QStringLiteral("Disk has no partitions to delete"));
    addBlockerIf(result,
                 blocksUnsafeSystemStyleConversion(disk, operation),
                 QStringLiteral("System disk conversion must use MBR2GPT to GPT"));
}

// The plan is worked out again from the live disk: this is what stops a target too small for the
// data, and BitLocker on the source, before anything is written. The script checks both once more.
static void validateOsMigrationPlan(const PartitionDiskInfo& disk,
                                    const PartitionOperation& operation,
                                    PartitionValidationResult* result) {
    if (operation.type != PartitionOperationType::MigrateOs) {
        return;
    }
    const OsMigrationPlan live =
        planOsMigration(disk, payloadUInt64(operation, QStringLiteral("target_size_bytes")));
    result->blockers.append(live.blockers);
    const auto reviewed = osMigrationPlanFromJson(
        operation.payload.value(QStringLiteral("migration_plan")).toObject());
    addBlockerIf(result,
                 !reviewed.has_value(),
                 QStringLiteral("Migrate OS was queued with no plan worked out for its target"));
    addBlockerIf(result,
                 reviewed.has_value() && !osMigrationPlansAgree(*reviewed, live),
                 QStringLiteral("The source disk's layout or the target's size changed since "
                                "Migrate OS was planned"));
    addWarningIf(result,
                 operation.payload.value(QStringLiteral("allow_no_snapshot")).toBool(false),
                 QStringLiteral(
                     "If Windows cannot take a snapshot, this copies the running disk "
                     "anyway. Files that change during the copy can then be inconsistent "
                     "on the target, and it may not start."));
}

// One repairs the Windows that is running, and the other a Windows on a disk that is not running.
static void validateBootRepairScope(const PartitionDiskInfo& disk,
                                    const PartitionOperation& operation,
                                    PartitionValidationResult* result) {
    if (operation.type != PartitionOperationType::RepairBoot) {
        return;
    }
    const bool attached = operation.payload.value(QStringLiteral("repair_scope")).toString() ==
                          QStringLiteral("attached");
    const bool running_disk = disk.is_system || disk.is_boot;
    addBlockerIf(result,
                 attached && running_disk,
                 QStringLiteral("This is the disk Windows is running from, so a repair meant for "
                                "an attached disk does not run on it"));
    addBlockerIf(result,
                 !attached && !running_disk,
                 QStringLiteral("A repair of the running Windows was queued on a disk Windows is "
                                "not running from"));
}

static void validateDiskCloneImageBlockers(const PartitionDiskInfo& disk,
                                           const PartitionOperation& operation,
                                           PartitionValidationResult* result) {
    addBlockerIf(result,
                 operation.type == PartitionOperationType::MigrateOs &&
                     !(disk.is_system || disk.is_boot),
                 QStringLiteral("OS migration source must be the running OS (system/boot) disk"));
    addBlockerIf(result,
                 restoreOrMigrateMissingPhysicalTarget(operation),
                 QStringLiteral("Restore Image and OS migration require a physical target disk"));
    addBlockerIf(result,
                 requiresTargetOverwriteConfirmation(operation),
                 QStringLiteral("Target disk overwrite confirmation is required"));
    addBlockerIf(result,
                 restoreImageMissingKnownSizes(operation),
                 QStringLiteral("Restore Image requires known image and target sizes"));
    addBlockerIf(result,
                 cloneOrMigrateMissingKnownSizes(operation),
                 QStringLiteral("Disk clone and OS migration require known source and "
                                "target sizes"));
    addBlockerIf(result,
                 blocksTooSmallCloneTarget(operation),
                 QStringLiteral("Target disk is smaller than the source disk"));
    addBlockerIf(result,
                 createImageTargetsRawDevice(operation),
                 QStringLiteral("Create Image destination must be a file path, not a raw device"));
    addBlockerIf(result,
                 createImageTargetsSourceDisk(disk, operation),
                 QStringLiteral("Create Image destination cannot be on the source disk"));
}

namespace {

// The volumes on @p disk the scan found mounted at a drive letter (Apply's script also reads the
// folder paths Windows mounts them at).
QStringList mountedPaths(const PartitionDiskInfo& disk) {
    QStringList paths;
    for (const PartitionInfoEx& partition : disk.partitions) {
        if (partition.volume && partition.volume->hasDriveLetter()) {
            paths.append(partition.volume->drive_letter.left(1).toUpper() + QStringLiteral(":"));
        }
    }
    return paths;
}

// Why @p method cannot be asked of @p disk: the scan could not ask the drive what it offers, the
// drive did not answer, Windows' request cannot send the method, or the drive does not offer it.
QString sanitizeMethodRefusal(const PartitionDiskInfo& disk, const QString& method) {
    const uint32_t number = disk.disk_number.value();
    if (disk.nvme_sanitize_pending) {
        return QStringLiteral(
                   "The disk scan ran without administrator rights, so it did not ask "
                   "Disk %1 which sanitize methods it offers: scan the disks again as "
                   "administrator")
            .arg(number);
    }
    if (!disk.nvme_sanitize_error.isEmpty()) {
        return QStringLiteral("Disk %1 did not say which sanitize methods it offers: %2")
            .arg(number)
            .arg(disk.nvme_sanitize_error);
    }
    if (method != QStringLiteral("block-erase") && method != QStringLiteral("crypto-erase")) {
        return QStringLiteral(
            "Sanitize needs Block Erase or Crypto Erase; Windows' request has no other method");
    }
    if (disk.nvme_sanitize_methods.contains(method)) {
        return {};
    }
    QStringList offered;
    for (const QString& name : disk.nvme_sanitize_methods) {
        offered.append(nvmeSanitizeMethodText(name));
    }
    return QStringLiteral("Disk %1 does not offer %2 (it offers: %3)")
        .arg(number)
        .arg(nvmeSanitizeMethodText(method))
        .arg(offered.isEmpty() ? QStringLiteral("none") : offered.join(QStringLiteral(", ")));
}

}  // namespace

QStringList PartitionSafetyValidator::sanitizeRefusals(const PartitionDiskInfo& disk,
                                                       const PartitionOperation& operation) {
    const uint32_t number = disk.disk_number.value();
    const QString method =
        operation.payload.value(QStringLiteral("sanitize_method")).toString().trimmed();
    QStringList refusals;
    if (disk.bus_type.compare(QStringLiteral("NVMe"), Qt::CaseInsensitive) != 0) {
        refusals.append(
            QStringLiteral("Disk %1 is not an NVMe drive (Windows says %2): Sanitize "
                           "is an NVMe command")
                .arg(number)
                .arg(disk.bus_type.isEmpty() ? QStringLiteral("no bus type") : disk.bus_type));
        return refusals;
    }
    const QStringList mounted = mountedPaths(disk);
    if (!mounted.isEmpty()) {
        refusals.append(QStringLiteral("Disk %1 has mounted volumes (%2): remove their drive "
                                       "letters and folder paths before it is sanitized")
                            .arg(number)
                            .arg(mounted.join(QStringLiteral(", "))));
    }
    const QString method_refusal = sanitizeMethodRefusal(disk, method);
    if (!method_refusal.isEmpty()) {
        refusals.append(method_refusal);
    }
    if (!operation.payload.value(QStringLiteral("sanitize_confirmed")).toBool()) {
        refusals.append(QStringLiteral("Sanitize needs its typed confirmation"));
    }
    return refusals;
}

static void validateDiskRecoveryBlockers(const PartitionDiskInfo& disk,
                                         const PartitionOperation& operation,
                                         PartitionValidationResult* result) {
    addBlockerIf(result,
                 requiresRecoveryRestoreAcknowledgement(operation),
                 QStringLiteral("Recovered partition restore acknowledgment is required"));
    addBlockerIf(result,
                 missingRecoveryCandidateFields(operation),
                 QStringLiteral("Recovered partition restore requires offset, size, and type ID"));
    // The type goes on as the disk's table holds it: one hex byte on MBR, a GUID on GPT.
    const QString type_id = operation.payload.value(QStringLiteral("type_id")).toString();
    const QString payload_table =
        operation.payload.value(QStringLiteral("partition_style")).toString();
    if (operation.type == PartitionOperationType::RestoreRecoveredPartition &&
        !type_id.trimmed().isEmpty()) {
        addBlockerIf(result,
                     payload_table.compare(disk.partition_style, Qt::CaseInsensitive) != 0,
                     QStringLiteral("The recovered partition's table style does not match the "
                                    "disk's; scan the disk again"));
        const QString type_blocker =
            PartitionSafetyValidator::partitionTypeBlocker(disk.partition_style, type_id);
        addBlockerIf(result, !type_blocker.isEmpty(), type_blocker);
    }
    addBlockerIf(result,
                 recoveryCandidateOverlapsExistingPartition(disk, operation),
                 QStringLiteral("Recovered partition candidate overlaps an existing partition"));
    addBlockerIf(result,
                 recoveryCandidateExceedsDisk(disk, operation),
                 QStringLiteral("Recovered partition candidate exceeds disk bounds"));
}

void PartitionSafetyValidator::validateDiskOperation(const PartitionInventory& inventory,
                                                     const PartitionDiskInfo& disk,
                                                     const PartitionOperation& operation,
                                                     PartitionValidationResult* result) {
    if (operation.type == PartitionOperationType::SanitizeDisk) {
        for (const QString& refusal : sanitizeRefusals(disk, operation)) {
            result->blockers.append(refusal);
        }
        // What the review says of it, beside the other warnings.
        result->warnings.append(
            QStringLiteral("Sanitize Disk %1: the drive erases all of its data at the firmware "
                           "level, and once it has started it cannot be canceled, even by turning "
                           "the PC off")
                .arg(disk.disk_number.value()));
    }
    validatePayloadRawWriteTarget(inventory, disk, operation, result);
    validateDiskStateBlockers(disk, operation, result);
    validateDynamicToBasicBlockers(disk, operation, result);
    validateDiskStyleBlockers(disk, operation, result);
    validateDiskCloneImageBlockers(disk, operation, result);
    validateOsMigrationPlan(disk, operation, result);
    validateBootRepairScope(disk, operation, result);
    validateDiskRecoveryBlockers(disk, operation, result);
    addWarningIf(result,
                 operation.type == PartitionOperationType::WipeDisk &&
                     disk.media_type.contains(QStringLiteral("SSD"), Qt::CaseInsensitive),
                 QStringLiteral(
                     "SSD wipe uses software clear; vendor secure erase is required for purge"));
}

void PartitionSafetyValidator::validatePayloadRawWriteTarget(const PartitionInventory& inventory,
                                                             const PartitionDiskInfo& selectedDisk,
                                                             const PartitionOperation& operation,
                                                             PartitionValidationResult* result) {
    if (restoreOrMigrateMissingPhysicalTarget(operation)) {
        return;
    }

    const auto targetDiskNumber = targetPhysicalDriveNumber(operation);
    if (!targetDiskNumber.has_value()) {
        // Not a \\.\PhysicalDriveN path. A raw "\\.\X:" volume alias still writes to a disk
        // and must be validated (or blocked); an image-file target is left to other checks.
        validateRawVolumeAliasWriteTarget(inventory, selectedDisk, operation, result);
        return;
    }

    const PartitionDiskInfo* targetDisk = findDisk(inventory, DiskNumber{*targetDiskNumber});
    addBlockerIf(result,
                 payloadTargetDiskMustExist(operation) && targetDisk == nullptr,
                 QStringLiteral("Payload target disk was not found in current inventory"));
    if (targetDisk == nullptr) {
        return;
    }

    addCommonDiskWarnings(*targetDisk, result);
    addBlockerIf(result,
                 isUnsafeRawWriteTargetDisk(*targetDisk),
                 QStringLiteral(
                     "Payload target disk is system, boot, read-only, dynamic, or Storage Spaces"));

    if (operation.type == PartitionOperationType::CloneDisk ||
        operation.type == PartitionOperationType::MigrateOs) {
        addBlockerIf(result,
                     targetDisk->disk_number == selectedDisk.disk_number,
                     QStringLiteral("Source and payload target disk must be different"));
    }

    if (operation.type == PartitionOperationType::RestoreImage) {
        addBlockerIf(result,
                     targetDisk->disk_number != selectedDisk.disk_number,
                     QStringLiteral("Restore Image payload target must match the selected disk"));
    }

    if (operation.type == PartitionOperationType::ClonePartition &&
        operation.payload.contains(QStringLiteral("target_disk_number"))) {
        const uint32_t payloadDisk =
            static_cast<uint32_t>(payloadUInt64(operation, QStringLiteral("target_disk_number")));
        addBlockerIf(result,
                     DiskNumber{payloadDisk} != targetDisk->disk_number,
                     QStringLiteral(
                         "Partition clone target disk number must match the physical target path"));
    }
    validateClonePartitionRegionBounds(*targetDisk, operation, result);
}

void PartitionSafetyValidator::validateRawVolumeAliasWriteTarget(
    const PartitionInventory& inventory,
    const PartitionDiskInfo& selectedDisk,
    const PartitionOperation& operation,
    PartitionValidationResult* result) {
    if (!targetPathIsRawDevice(operation)) {
        return;  // An image-file target: covered by the image-destination checks.
    }
    const QString rawPath = normalizedTargetPath(operation);
    const auto letter = rawVolumeAliasLetter(rawPath);
    const PartitionDiskInfo* targetDisk =
        letter.has_value() ? diskForDriveLetter(inventory, *letter) : nullptr;
    // A \\.\X: alias resolves by drive letter; a PhysicalDriveN / GLOBALROOT\HarddiskN raw
    // target (incl. the app's own canonical target) resolves by disk number.
    if (targetDisk == nullptr) {
        if (const auto diskNo = rawTargetDiskNumber(rawPath)) {
            targetDisk = findDisk(inventory, DiskNumber{*diskNo});
        }
    }
    // A raw device target we cannot resolve to a known disk must fail closed rather than
    // slip past every disk-safety check below.
    addBlockerIf(result,
                 targetDisk == nullptr,
                 QStringLiteral("Raw device target could not be resolved to a known disk; use a "
                                "\\\\.\\PhysicalDriveN path"));
    if (targetDisk == nullptr) {
        return;
    }
    addCommonDiskWarnings(*targetDisk, result);
    addBlockerIf(result,
                 isUnsafeRawWriteTargetDisk(*targetDisk),
                 QStringLiteral(
                     "Payload target disk is system, boot, read-only, dynamic, or Storage Spaces"));
    const bool cloneLike = operation.type == PartitionOperationType::CloneDisk ||
                           operation.type == PartitionOperationType::MigrateOs ||
                           operation.type == PartitionOperationType::ClonePartition;
    addBlockerIf(result,
                 cloneLike && targetDisk->disk_number == selectedDisk.disk_number,
                 QStringLiteral("Source and payload target disk must be different"));
}

void PartitionSafetyValidator::validatePartitionOperation(const PartitionInventory& inventory,
                                                          const PartitionDiskInfo& disk,
                                                          const PartitionInfoEx& partition,
                                                          const PartitionOperation& operation,
                                                          PartitionValidationResult* result) {
    validatePayloadRawWriteTarget(inventory, disk, operation, result);
    validatePartitionTargetState(disk, partition, operation, result);
    validatePartitionMetadataOperation(disk, partition, operation, result);
    validatePartitionContentOperation(partition, operation, result);
    validatePartitionCompositeOperation(disk, partition, operation, result);
}

void PartitionSafetyValidator::validateUnallocatedOperation(const PartitionDiskInfo& disk,
                                                            const PartitionOperation& operation,
                                                            PartitionValidationResult* result) {
    if (operation.type != PartitionOperationType::Create) {
        result->blockers.append(QStringLiteral("Only create is valid for unallocated space"));
    }
    if (operation.type == PartitionOperationType::Create) {
        // Its file system is checked with every Windows format (validateWindowsFormatChoice).
        validateCreateUnallocatedPayload(operation, result);
    }
    if (disk.is_system || disk.is_boot) {
        // On a split-boot config the OS lives on the is_boot disk while the ESP is on the
        // is_system disk; guarding is_system alone would let a create land on the running
        // OS (is_boot) disk. Block both.
        result->blockers.append(
            QStringLiteral("Creating partitions on current OS disk is blocked in v1"));
    }
    if (disk.is_read_only) {
        result->blockers.append(QStringLiteral("Target disk is read-only"));
    }
    if (disk.is_dynamic || disk.is_storage_spaces) {
        result->blockers.append(
            QStringLiteral("Dynamic disks and Storage Spaces are read-only in v1"));
    }
}

void PartitionSafetyValidator::addCommonDiskWarnings(const PartitionDiskInfo& disk,
                                                     PartitionValidationResult* result) {
    if (disk.is_removable) {
        result->warnings.append(QStringLiteral("Target disk is removable"));
    }
    if (disk.health_status.compare(QStringLiteral("Healthy"), Qt::CaseInsensitive) != 0 &&
        !disk.health_status.isEmpty()) {
        result->warnings.append(QStringLiteral("Disk health is %1").arg(disk.health_status));
    }
}

}  // namespace sak
