// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_script_builder.cpp
/// @brief PowerShell script generation for Partition Manager.

#include "sak/partition_script_builder.h"

#include "sak/partition_file_system_registry.h"
#include "sak/partition_file_system_tool_runner.h"
#include "sak/partition_os_migration.h"
#include "sak/partition_raw_device_io.h"
#include "sak/partition_safety_validator.h"
#include "sak/partition_stop_cleanup.h"
#include "sak/volume_check_outcome.h"
#include "sak/windows_continued_work.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace sak {

namespace {

constexpr uint64_t kCloneIoBufferBytes = 1024ULL * 1024ULL;
constexpr uint64_t kKilobyteBytes = 1024ULL;
constexpr uint64_t kMinimumExtShrinkTargetBytes = 16ULL * 1024ULL * 1024ULL;
constexpr uint64_t kLinuxSwapDefaultPageSize = 4ULL * kKilobyteBytes;
constexpr uint64_t kLinuxSwap8KbPageSize = 8ULL * kKilobyteBytes;
constexpr uint64_t kLinuxSwap16KbPageSize = 16ULL * kKilobyteBytes;
constexpr uint64_t kLinuxSwap64KbPageSize = 64ULL * kKilobyteBytes;
constexpr uint64_t kLinuxSwapSupportedPageSizes[] = {kLinuxSwapDefaultPageSize,
                                                     kLinuxSwap8KbPageSize,
                                                     kLinuxSwap16KbPageSize,
                                                     kLinuxSwap64KbPageSize};
constexpr uint64_t kLinuxSwapMinPages = 2ULL;
constexpr uint64_t kLinuxSwapMaxPages = 0xFF'FF'FF'FFULL;
constexpr qsizetype kLinuxSwapLabelMaxChars = 16;
constexpr uint64_t kAllocationUnitDefaultBytes = 0;
constexpr uint64_t kAllocationUnit512Bytes = 512;
constexpr uint64_t kAllocationUnit1KbBytes = 1024;
constexpr uint64_t kAllocationUnit2KbBytes = 2 * 1024;
constexpr uint64_t kAllocationUnit4KbBytes = 4 * 1024;
constexpr uint64_t kAllocationUnit8KbBytes = 8 * 1024;
constexpr uint64_t kAllocationUnit16KbBytes = 16 * 1024;
constexpr uint64_t kAllocationUnit32KbBytes = 32 * 1024;
constexpr uint64_t kAllocationUnit64KbBytes = 64 * 1024;
constexpr qsizetype kDiskPartLabelMaxChars = 32;
// Lowest printable ASCII code point (space); everything below it is a control character.
constexpr char16_t kFirstPrintableAsciiCodePoint = 0x20;
// DEL control character code point, stripped like the other control characters.
constexpr char16_t kDeleteControlCodePoint = 0x7F;
constexpr uint64_t kMinimumDiskPartSizeMb = 1;
constexpr uint64_t kHfsStagedCopyBufferBytes = 4ULL * 1024ULL * 1024ULL;
constexpr uint64_t kHfsStaleSignatureClearBytes = 16ULL * 1024ULL * 1024ULL;
// The HFS+ volume header lies this far from the start of the volume, and its alternate this far
// from the end; each is one 512-byte sector (Apple TN1150).
constexpr uint64_t kHfsVolumeHeaderOffsetBytes = 1024ULL;
// The write-back writes each header as the whole 4 KiB-aligned block that holds it: 4 KiB is the
// largest logical sector Windows supports, and a drive with 4 KiB logical sectors (4Kn) refuses
// a write to its volume that does not start and end on a sector boundary.
constexpr uint64_t kHfsHeaderWindowBytes = 4096ULL;
// The smallest target whose two header blocks neither overlap nor touch: the primary block is
// [0, 4096), and the alternate's starts at the 4 KiB boundary at or below size - 1024, which has
// to lie at 8192 or above.
constexpr uint64_t kHfsMinimumHeaderTargetBytes = kHfsHeaderWindowBytes + kHfsHeaderWindowBytes +
                                                  kHfsVolumeHeaderOffsetBytes;
constexpr auto kNonNativeFileSystemToolPayload = "non_native_file_system_tool";
constexpr auto kTargetWipeConfirmedPayload = "target_wipe_confirmed";
constexpr auto kApfsRootFileNamePayload = "apfs_root_file_name";
constexpr auto kApfsRootDirectoryNamePayload = "apfs_root_directory_name";
constexpr auto kApfsRootFilePayloadBase64 = "apfs_root_file_payload_base64";
constexpr auto kApfsRootFilePayloadText = "apfs_root_file_payload_text";
constexpr auto kApfsRootFilePatchOffsetPayload = "apfs_root_file_patch_offset_bytes";
constexpr auto kApfsCowMutationCertifiedPayload = "apfs_cow_mutation_certified";
constexpr auto kApfsAdditionalVolumeNamesPayload = "apfs_additional_volume_names";
constexpr auto kApfsCompressZlibPayload = "apfs_compress_zlib";
constexpr auto kApfsSnapshotNamePayload = "apfs_snapshot_name";
// A7: the new (clone/hard-link) name; the source file name reuses kApfsRootFileNamePayload.
constexpr auto kApfsRootFileNewNamePayload = "apfs_root_file_new_name";
// A6 (A-f): opt-in FileVault format. The encrypt flag GATES encryption so an ordinary
// format never silently encrypts; the password/recovery-key travel as PartitionScript
// credentials (locked temp file at execution), never inline in the script text.
constexpr auto kApfsEncryptVolumePayload = "apfs_encrypt_volume";
constexpr auto kApfsVolumePasswordPayload = "apfs_volume_password";
constexpr auto kApfsRecoveryKeyPayload = "apfs_recovery_key";
// Placeholder tokens the executor substitutes with each credential's locked temp-file path.
constexpr auto kApfsVolumePasswordPlaceholder = "__SAK_APFS_VOLUME_PASSWORD_FILE__";
constexpr auto kApfsRecoveryKeyPlaceholder = "__SAK_APFS_RECOVERY_KEY_FILE__";
constexpr auto kBitLockerRecoveryPlaceholder = "__SAK_BITLOCKER_RECOVERY_FILE__";
constexpr uint64_t kMinimumApfsGeneratedRawFormatBytes = 64ULL * 1024ULL * 1024ULL;
// A6 FileVault was Apple-certified only at the single-chunk tier (the encryption unit tests and
// the macOS-kernel unlock/mount cert all used 64-128 MiB volumes). The keybag reserved-prefix
// accounting has not been validated against the multi-CIB / CAB spaceman, so a production
// encrypted format stays inside that certified single-chunk ceiling and fails closed above it;
// the unencrypted format keeps the full 64 MiB - 24 TiB range.
constexpr uint64_t kMaximumApfsGeneratedEncryptedFormatBytes = 128ULL * 1024ULL * 1024ULL;
// fsck_apfs requires nx_max_file_systems == ceil(container_bytes / 512 MiB); each volume in
// an A4 multi-volume container consumes one nx_max_file_systems slot.
constexpr uint64_t kApfsVolumeSizingSpanBytes = 512ULL * 1024ULL * 1024ULL;
// A1/A2 (multi-CIB + CAB spaceman) FORMAT and in-place root-file mutation are both
// Apple-certified: the writer emits single-CIB, multi-CIB, metadata-overflow, AND the CAB
// tier (cab_count > 0, the spaceman publishes a cab-address array pointing at
// apfs_cib_addr_blocks). macOS fsck_apfs reports an 8 TiB CAB container (cab_count 2)
// "appears to be OK" and the APFS kernel extension mounts it read-write and commits to it;
// apfsprogs apfsck validates cab_count 2/3/4 clean through 24 TiB, and the in-place commit
// engine round-trips a file insert into a 4 TiB metadata-overflow container (kernel mount +
// fsck_apfs clean). The format AND in-place mutation gates both stay inside that certified
// range (below the writer's own ~48 TiB ip-bitmap-ring ceiling, the precise fail-closed
// authority), sourced from the shared sak::kMaximumApfsGeneratedContainerBytes.
constexpr uint64_t kMaximumApfsGeneratedMultiCibFormatBytes = kMaximumApfsGeneratedContainerBytes;
constexpr qsizetype kApfsVolumeLabelMaxChars = 255;
constexpr qsizetype kApfsVolumeLabelFieldBytes = 256;
constexpr auto kHfsPathPayload = "hfs_path";
constexpr auto kHfsDestinationPathPayload = "hfs_destination_path";
constexpr auto kHfsPayloadBase64 = "hfs_payload_base64";
constexpr auto kHfsPayloadText = "hfs_payload_text";
constexpr auto kHfsFileIdPayload = "hfs_file_id";
constexpr auto kHfsAttributeNamePayload = "hfs_attribute_name";
constexpr auto kHfsAllowJournaledVolumePayload = "hfs_allow_journaled_volume";
constexpr auto kHfsAllowWrappedVolumePayload = "hfs_allow_wrapped_volume";
constexpr auto kHfsSecureWipeReleasedBlocksPayload = "hfs_secure_wipe_released_blocks";

QString uintArg(uint64_t value) {
    return QString::number(value);
}

QString commonHeader(const QString& title) {
    return QStringLiteral(
               "$ErrorActionPreference = 'Stop'\n"
               "Write-Output %1\n")
        .arg(PartitionScriptBuilder::quotePowerShell(QStringLiteral("SAK Partition Manager: ") +
                                                     title));
}

// @p statement between the markers that tell the application Windows has taken the work over
// and finishes it even if this script is killed (see windows_continued_work.h), as one line.
QString windowsContinuedLine(WindowsContinuedWork work,
                             const QString& size_expression,
                             const QString& statement) {
    return windowsContinuedStatement(work, size_expression, statement) + QLatin1Char('\n');
}

// Repair-Volume -Scan starts the storage job "Repair Volume", which finishes on its own; its
// markers carry @p size_expression ("0" where the volume's size is not known). The settle after
// every online scan runs in a finally around it, passed or failed (volumeScanSettledStatement).
QString volumeScanLine(const QString& statement,
                       const QString& size_expression = QStringLiteral("0")) {
    return volumeScanSettledStatement(size_expression, statement) + QLatin1Char('\n');
}

// The scan of the volume at drive letter @p drive (a PowerShell expression), from the parts Check
// Disk Errors shares (PartitionScriptBuilder::volumeScanTargetStatement and the two after it).
// Repair-Volume -Scan reads NTFS and ReFS only, and says "The specified file system is not
// supported" on FAT32 and exFAT, which get chkdsk without /f: it only reads. Either stops the
// script on a problem (operation proof, 2026-11-12: Check File System on FAT32 and exFAT reported
// success having checked nothing, and Move of a FAT32 volume failed after moving it). Repair-
// Volume -Scan reads a snapshot, and Windows does not snapshot a removable drive: on an NTFS USB
// stick it stopped with "A snapshot error occurred while scanning this drive. Run an offline scan
// and fix." (the capture of 1db87df4; testpc1's stick). Such a volume gets the read-only chkdsk.
// Each route ends with a verdict line ("Volume check E: online scan: NoErrorsFound"), which the
// run's result reads back as a sentence (volume_check::volumeOutcomes): the finished dialog said
// only "Partition operation batch complete" (fix batch 4, C).
QString volumeScanStatement(const QString& drive, bool verbose = false) {
    return PartitionScriptBuilder::volumeScanTargetStatement(drive) +
           QStringLiteral(
               "; if (@('NTFS', 'ReFS') -contains $sakScanVolume.FileSystem -and -not "
               "$sakScanRemovableNtfs) { $sakScanResult = $null; ") +
           PartitionScriptBuilder::onlineVolumeScanStatement(QStringLiteral("$sakScanResult"),
                                                             verbose) +
           QStringLiteral("; ") +
           volume_check::verdictLineStatement(volume_check::kOnlineScanRoute,
                                              QStringLiteral("$sakScanResult")) +
           QStringLiteral(" } else { ") + PartitionScriptBuilder::readOnlyVolumeCheckStatement() +
           QStringLiteral("; ") +
           volume_check::verdictLineStatement(volume_check::kReadOnlyChkdskRoute,
                                              QStringLiteral("$sakScanVerdict")) +
           QStringLiteral(" }");
}

QString requirePartitionIdentity(const PartitionTarget& target) {
    // Runtime TOCTOU guard: pin the target between preview and apply. Size alone let a
    // deleted-then-recreated same-sized partition at the same number pass, so we also pin
    // the on-disk OFFSET (a recycled partition almost always lands at a different offset)
    // and, when the caller carries it, the GPT partition GUID (regenerated on recreate).
    // Offset/GUID checks are emitted only when known so operations that legitimately do not
    // populate them are not falsely rejected; the app-layer layout-hash drift check remains
    // the primary guard and this is the secondary runtime belt.
    QString script =
        QStringLiteral(
            "$p = Get-Partition -DiskNumber %1 -PartitionNumber %2 -ErrorAction Stop\n"
            "if ([uint64]$p.Size -ne [uint64]%3) { throw 'Partition identity mismatch' }\n")
            .arg(target.disk_number.value())
            .arg(target.partition_number.value())
            .arg(uintArg(target.size_bytes));
    if (target.offset_bytes != 0) {
        script += QStringLiteral(
                      "if ([uint64]$p.Offset -ne [uint64]%1) { throw 'Partition identity "
                      "mismatch (offset)' }\n")
                      .arg(uintArg(target.offset_bytes));
    }
    if (!target.partition_guid.trimmed().isEmpty()) {
        script +=
            QStringLiteral(
                "if (-not $p.Guid -or ($p.Guid.Trim('{}') -ne "
                "%1.Trim('{}'))) { throw 'Partition identity mismatch (GUID)' }\n")
                .arg(PartitionScriptBuilder::quotePowerShell(target.partition_guid.trimmed()));
    }
    return script;
}

QString requireDiskIdentity(const PartitionTarget& target) {
    return QStringLiteral(
               "$sakIdentityDisk = Get-Disk -Number %1 -ErrorAction Stop\n"
               "$sakActualUniqueId = \"$($sakIdentityDisk.UniqueId)\".Trim()\n"
               "if ([string]::IsNullOrWhiteSpace($sakActualUniqueId) -or "
               "-not [string]::Equals($sakActualUniqueId, %2, "
               "[System.StringComparison]::OrdinalIgnoreCase)) { "
               "throw 'Disk identity mismatch (UniqueId)' }\n"
               "$sakActualSerial = \"$($sakIdentityDisk.SerialNumber)\".Trim()\n"
               "if (-not [string]::Equals($sakActualSerial, %3, "
               "[System.StringComparison]::Ordinal)) { "
               "throw 'Disk identity mismatch (serial)' }\n"
               "if ([uint64]$sakIdentityDisk.Size -ne [uint64]%4) { "
               "throw 'Disk identity mismatch (size)' }\n")
        .arg(target.disk_number.value())
        .arg(PartitionScriptBuilder::quotePowerShell(target.disk_unique_id.trimmed()),
             PartitionScriptBuilder::quotePowerShell(target.disk_serial_number.trimmed()))
        .arg(uintArg(target.disk_size_bytes));
}

bool lineMutatesDiskNumber(const QString& line) {
    if (line.trimmed().startsWith(QStringLiteral("function "))) {
        return false;
    }
    static const QStringList kMutationCommands = {
        QStringLiteral("Clear-Disk "),
        QStringLiteral("Initialize-Disk "),
        QStringLiteral("Set-Disk "),
        QStringLiteral("New-Partition "),
        QStringLiteral("Remove-Partition "),
        QStringLiteral("Resize-Partition "),
        QStringLiteral("Set-Partition "),
    };
    const bool names_disk = line.contains(QStringLiteral("-DiskNumber")) ||
                            line.contains(QStringLiteral("-Number"));
    return names_disk && std::ranges::any_of(kMutationCommands, [&line](const QString& command) {
               return line.contains(command);
           });
}

PartitionScript addDiskIdentityGuards(PartitionScript script, const PartitionOperation& operation) {
    if (!script.blockers.isEmpty()) {
        return script;
    }
    const QStringList source_lines = script.script.split(u'\n', Qt::KeepEmptyParts);
    const bool mutates_disk_number = std::ranges::any_of(source_lines, lineMutatesDiskNumber);
    const bool requires_identity = mutates_disk_number &&
                                   operation.target.kind == PartitionTargetKind::Disk;
    if (requires_identity && (operation.target.disk_unique_id.trimmed().isEmpty() ||
                              operation.target.disk_size_bytes == 0)) {
        script.script.clear();
        script.blockers.append(QStringLiteral("Destructive disk identity was not pinned"));
        return script;
    }
    if (!mutates_disk_number || operation.target.disk_unique_id.trimmed().isEmpty()) {
        return script;
    }
    const QString guard = requireDiskIdentity(operation.target);
    QStringList guarded_lines;
    for (const auto& line : source_lines) {
        if (lineMutatesDiskNumber(line)) {
            guarded_lines.append(guard.trimmed());
        }
        guarded_lines.append(line);
    }
    script.script = guarded_lines.join(u'\n');
    return script;
}

QString payloadString(const PartitionOperation& operation,
                      const QString& key,
                      const QString& fallback = {}) {
    return operation.payload.value(key).toString(fallback);
}

uint64_t payloadUInt64(const PartitionOperation& operation, const QString& key) {
    const auto value = operation.payload.value(key);
    if (value.isDouble()) {
        // A JSON number is a double; casting a non-finite, negative, or >= 2^64 value straight
        // to uint64 is undefined behavior. Accept only a finite value in [0, 2^64) and treat
        // anything else as absent (0), rather than materializing a garbage size/offset.
        const double number = value.toDouble();
        if (std::isfinite(number) && number >= 0.0 &&
            number < static_cast<double>(std::numeric_limits<uint64_t>::max())) {
            return static_cast<uint64_t>(number);
        }
        return 0;
    }
    bool ok = false;
    const uint64_t parsed = value.toString().toULongLong(&ok);
    return ok ? parsed : 0;
}

bool payloadBool(const PartitionOperation& operation, const QString& key, bool fallback = false) {
    // STRICT, identical to PartitionSafetyValidator's bool read: only a real JSON bool counts. A
    // stringly-typed "true"/"1"/"yes" is a wrong-typed input -- coercing it here let the builder
    // read a routing marker or confirmation as TRUE while the validator (which never coerces) read
    // it FALSE, so the two authorities approved and BUILT different operations. An absent or
    // wrong-typed value takes the fallback.
    const auto value = operation.payload.value(key);
    return value.isBool() ? value.toBool() : fallback;
}

// Reads a JSON-array payload value as a trimmed, non-empty string list. Accepts an array
// of strings (the canonical form) and tolerates a single string value.
QStringList payloadStringList(const PartitionOperation& operation, const QString& key) {
    QStringList out;
    const auto value = operation.payload.value(key);
    if (value.isArray()) {
        for (const auto entry : value.toArray()) {
            const QString text = entry.toString().trimmed();
            if (!text.isEmpty()) {
                out.append(text);
            }
        }
    } else if (value.isString()) {
        const QString text = value.toString().trimmed();
        if (!text.isEmpty()) {
            out.append(text);
        }
    }
    return out;
}

bool isNonNativeFileSystemToolOperation(const PartitionOperation& operation) {
    return payloadBool(operation, QString::fromLatin1(kNonNativeFileSystemToolPayload));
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

// The partition type a file system S.A.K. formats but Windows does not mount takes: what Linux
// and macOS give it. On a GPT basic-data or MBR 0x07/0x0C partition Windows mounts a volume and,
// finding a file system it does not know there, offers "You need to format the disk in drive T:";
// with one of these types it makes no volume and gives no letter (measured on testpc1 for each of
// them, GPT and MBR, 2026-11-11).
struct NonWindowsPartitionType {
    QString gpt;
    int mbr{0};
};

constexpr int kMbrTypeLinux = 0x83;
constexpr int kMbrTypeLinuxSwap = 0x82;
constexpr int kMbrTypeApple = 0xAF;
constexpr int kMbrTypeWindowsData = 0x07;  // NTFS, exFAT and ReFS
constexpr int kMbrTypeFat32Lba = 0x0C;
constexpr int kVolumeAppearAttempts = 25;
constexpr int kVolumeAppearDelayMs = 200;

constexpr auto kGptLinuxFileSystem = "{0fc63daf-8483-4772-8e79-3d69d8477de4}";
constexpr auto kGptLinuxSwap = "{0657fd6d-a4ab-43c4-84e5-0933c84b4f4f}";
constexpr auto kGptAppleHfs = "{48465300-0000-11aa-aa11-00306543ecac}";
constexpr auto kGptApfs = "{7c3457ef-0000-11aa-aa11-00306543ecac}";

const QStringList& nonWindowsGptTypes() {
    static const QStringList types = {QString::fromLatin1(kGptLinuxFileSystem),
                                      QString::fromLatin1(kGptLinuxSwap),
                                      QString::fromLatin1(kGptAppleHfs),
                                      QString::fromLatin1(kGptApfs)};
    return types;
}

std::optional<NonWindowsPartitionType> nonWindowsPartitionType(const QString& fileSystem) {
    if (isExtFileSystemToken(fileSystem)) {
        return NonWindowsPartitionType{
            .gpt = QString::fromLatin1(kGptLinuxFileSystem),
            .mbr = kMbrTypeLinux,
        };
    }
    if (isLinuxSwapFileSystemToken(fileSystem)) {
        return NonWindowsPartitionType{
            .gpt = QString::fromLatin1(kGptLinuxSwap),
            .mbr = kMbrTypeLinuxSwap,
        };
    }
    if (isHfsFileSystemToken(fileSystem)) {
        return NonWindowsPartitionType{
            .gpt = QString::fromLatin1(kGptAppleHfs),
            .mbr = kMbrTypeApple,
        };
    }
    if (isApfsFileSystemToken(fileSystem)) {
        return NonWindowsPartitionType{.gpt = QString::fromLatin1(kGptApfs), .mbr = kMbrTypeApple};
    }
    return std::nullopt;
}

/// The letters and folder paths of the partition a non-Windows Format targets, removed before it
/// takes the partition (PartitionScriptBuilder::removePartitionAccessPathsScript).
QString accessPathsOffTarget(const PartitionOperation& operation) {
    return PartitionScriptBuilder::removePartitionAccessPathsScript(
        uintArg(operation.target.disk_number.value()),
        uintArg(operation.target.partition_number.value()));
}

/// The type step (PartitionScriptBuilder::nonWindowsPartitionTypeScript) for the partition a
/// Format targets.
QString nonWindowsTypeForTarget(const PartitionOperation& operation, const QString& fileSystem) {
    return PartitionScriptBuilder::nonWindowsPartitionTypeScript(
        fileSystem,
        uintArg(operation.target.disk_number.value()),
        uintArg(operation.target.partition_number.value()));
}

bool isSupportedLinuxSwapPageSize(uint64_t value) {
    for (const uint64_t pageSize : kLinuxSwapSupportedPageSizes) {
        if (value == pageSize) {
            return true;
        }
    }
    return false;
}

uint64_t linuxSwapPageSize(const PartitionOperation& operation) {
    const uint64_t requested = payloadUInt64(operation,
                                             QStringLiteral("linux_swap_page_size_bytes"));
    return requested == 0 ? kLinuxSwapDefaultPageSize : requested;
}

PartitionScript invalidPartitionScript(const QString& blocker) {
    PartitionScript script;
    script.blockers.append(blocker);
    return script;
}

QString optionalPartitionVolumeFunctionScript() {
    return QStringLiteral(
        "function Get-SakOptionalPartitionVolume($Partition) {\n"
        "  try { return $Partition | Get-Volume -ErrorAction Stop }\n"
        "  catch {\n"
        "    if (\"$($_.FullyQualifiedErrorId)\" -like 'CmdletizationQuery_NotFound*') {\n"
        "      return $null\n"
        "    }\n"
        "    throw\n"
        "  }\n"
        "}\n");
}

QString optionalDiskPartitionsFunctionScript() {
    return QStringLiteral(
        "function Get-SakOptionalDiskPartitions([uint32]$DiskNumber) {\n"
        "  try { return @(Get-Partition -DiskNumber $DiskNumber -ErrorAction Stop) }\n"
        "  catch {\n"
        "    if (\"$($_.FullyQualifiedErrorId)\" -like 'CmdletizationQuery_NotFound*') {\n"
        "      return @()\n"
        "    }\n"
        "    throw\n"
        "  }\n"
        "}\n");
}

QString temporaryPathCleanupFunctionScript() {
    return QStringLiteral(
        "function Remove-SakTemporaryPath([string]$Path) {\n"
        "  if (-not (Test-Path -LiteralPath $Path -ErrorAction Stop)) { return }\n"
        "  Remove-Item -LiteralPath $Path -Force -ErrorAction Stop\n"
        "  if (Test-Path -LiteralPath $Path -ErrorAction Stop) {\n"
        "    throw ('Temporary path cleanup did not remove {0}' -f $Path)\n"
        "  }\n"
        "}\n");
}

QString linuxSwapFormatBodyScript(const QString& targetPathExpression,
                                  const QString& partitionSizeExpression,
                                  QString label,
                                  uint64_t pageSize) {
    label = label.trimmed().left(kLinuxSwapLabelMaxChars);
    // The header goes through the partition taken (lock, dismount): Windows PowerShell 5.1 has
    // no Dismount-Volume, which every lettered target stopped at until 2026-11-11.
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "$targetPath = %1\n"
               "$label = %2\n"
               "$pageSize = [int]%3\n"
               "$partitionSizeBytes = [uint64](%4)\n"
               "$pageCount = [uint64][Math]::Floor($partitionSizeBytes / $pageSize)\n"
               "if ($pageCount -lt 2) { throw 'Linux swap partition is too small' }\n"
               "if ($pageCount -gt [uint64]4294967295) { throw 'Linux swap page count exceeds v1 "
               "header limit' }\n"
               "function Write-UInt32Le([byte[]]$Buffer, [int]$Offset, [uint32]$Value) {\n"
               "  $bytes = [BitConverter]::GetBytes($Value)\n"
               "  [Array]::Copy($bytes, 0, $Buffer, $Offset, 4)\n"
               "}\n"
               "$header = New-Object byte[] $pageSize\n"
               "Write-UInt32Le -Buffer $header -Offset 1024 -Value ([uint32]1)\n"
               "Write-UInt32Le -Buffer $header -Offset 1028 -Value ([uint32]($pageCount - 1))\n"
               "Write-UInt32Le -Buffer $header -Offset 1032 -Value ([uint32]0)\n"
               "$rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()\n"
               "$uuidBytes = New-Object byte[] 16\n"
               "try { $rng.GetBytes($uuidBytes) } finally { $rng.Dispose() }\n"
               "[Array]::Copy($uuidBytes, 0, $header, 1036, 16)\n"
               "$labelBytes = [System.Text.Encoding]::ASCII.GetBytes($label)\n"
               "$labelLength = [Math]::Min($labelBytes.Length, 16)\n"
               "if ($labelLength -gt 0) { [Array]::Copy($labelBytes, 0, $header, 1052, "
               "$labelLength) }\n"
               "$signatureBytes = [System.Text.Encoding]::ASCII.GetBytes('SWAPSPACE2')\n"
               "[Array]::Copy($signatureBytes, 0, $header, $pageSize - 10, 10)\n"
               "$stream = [Sak.RawPartitionWrite]::Open($targetPath)\n"
               "try {\n"
               "  [void]$stream.Seek(0, [System.IO.SeekOrigin]::Begin)\n"
               "  $stream.Write($header, 0, $header.Length)\n"
               "  $stream.Flush()\n"
               "  $verify = New-Object byte[] $pageSize\n"
               "  [void]$stream.Seek(0, [System.IO.SeekOrigin]::Begin)\n"
               "  $read = $stream.Read($verify, 0, $verify.Length)\n"
               "  if ($read -lt $pageSize) { throw 'Linux swap header verify read was short' }\n"
               "  $actualSignature = [System.Text.Encoding]::ASCII.GetString($verify, "
               "$pageSize - 10, 10)\n"
               "  if ($actualSignature -ne 'SWAPSPACE2') { throw 'Linux swap signature "
               "verification failed' }\n"
               "  $actualVersion = [BitConverter]::ToUInt32($verify, 1024)\n"
               "  if ($actualVersion -ne 1) { throw 'Linux swap version verification failed' }\n"
               "} finally {\n"
               "  $stream.Dispose()\n"
               "}\n"
               "Update-HostStorageCache -ErrorAction Stop\n"
               "Write-Output ('Linux swap header written: page_size={0}; pages={1}; label={2}' -f "
               "$pageSize, $pageCount, $label)\n")
               .arg(targetPathExpression,
                    PartitionScriptBuilder::quotePowerShell(label),
                    uintArg(pageSize),
                    partitionSizeExpression);
}

QString rawPartitionTargetPath(const PartitionOperation& operation) {
    if (operation.target.partition_number.value() == 0) {
        return {};
    }
    const QString expected = QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk%1\\Partition%2")
                                 .arg(operation.target.disk_number.value())
                                 .arg(operation.target.partition_number.value());
    QString payloadPath = payloadString(operation, QStringLiteral("target_path")).trimmed();
    payloadPath.replace('/', '\\');
    if (payloadPath.compare(expected, Qt::CaseInsensitive) != 0) {
        return {};
    }
    return expected;
}

QString rawPartitionTargetPathBlocker(const PartitionOperation& operation) {
    if (operation.target.partition_number.value() == 0 || operation.target.size_bytes == 0) {
        return QStringLiteral("Filesystem tool operation requires a partition identity");
    }
    if (payloadString(operation, QStringLiteral("target_path")).trimmed().isEmpty()) {
        return QStringLiteral("Filesystem tool operation requires a raw partition target path");
    }
    if (rawPartitionTargetPath(operation).isEmpty()) {
        return QStringLiteral("Filesystem tool target path must match the selected raw partition");
    }
    return {};
}

PartitionScript buildLinuxSwapFormatScript(const PartitionOperation& operation, QString label) {
    const QString targetPath = rawPartitionTargetPath(operation);
    const uint64_t pageSize = linuxSwapPageSize(operation);
    if (operation.target.partition_number.value() == 0 || operation.target.size_bytes == 0) {
        return invalidPartitionScript(
            QStringLiteral("Linux swap format requires a partition identity"));
    }
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return invalidPartitionScript(targetBlocker);
    }
    if (targetPath.trimmed().isEmpty()) {
        return invalidPartitionScript(
            QStringLiteral("Linux swap format requires a raw target path"));
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        return invalidPartitionScript(
            QStringLiteral("Linux swap format requires destructive confirmation"));
    }
    if (!isSupportedLinuxSwapPageSize(pageSize)) {
        return invalidPartitionScript(QStringLiteral("Unsupported Linux swap page size"));
    }
    const uint64_t pageCount = operation.target.size_bytes / pageSize;
    if (pageCount < kLinuxSwapMinPages || pageCount > kLinuxSwapMaxPages) {
        return invalidPartitionScript(
            QStringLiteral("Linux swap partition size is outside supported bounds"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Format Disk %1 Partition %2 as Linux swap")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 accessPathsOffTarget(operation) +
                 linuxSwapFormatBodyScript(PartitionScriptBuilder::quotePowerShell(targetPath),
                                           QStringLiteral("[uint64]$p.Size"),
                                           label,
                                           pageSize) +
                 nonWindowsTypeForTarget(operation, QStringLiteral("Linux swap"));
    out.dry_run_script = out.preview + QStringLiteral("\nWrite SWAPSPACE2 v1 header to ") +
                         PartitionScriptBuilder::quotePowerShell(targetPath);
    out.timeout_seconds = kPartitionFormatTaskTimeoutSeconds;
    return out;
}

QString apfsWriterCliFunctionScript();
QString takeSelectedPartitionScript(bool clearFileSystem);

struct ApfsAdditionalVolumesArg {
    QString blocker;          // non-empty => the format is invalid (e.g. container too small)
    QString powershell_list;  // PowerShell string-array literal, e.g. @('SAKVOLB','SAKVOLC')
};

// A4 multi-volume: extra volumes share the one space manager. fsck_apfs requires
// nx_max_file_systems == ceil(container_bytes / 512 MiB), so the container must be large
// enough that ceil(bytes / 512 MiB) covers the total volume count (2 volumes need > 512 MiB).
ApfsAdditionalVolumesArg resolveApfsAdditionalVolumes(const PartitionOperation& operation) {
    ApfsAdditionalVolumesArg result;
    const QStringList names =
        payloadStringList(operation, QString::fromLatin1(kApfsAdditionalVolumeNamesPayload));
    const qsizetype totalVolumeCount = names.size() + 1;
    if (totalVolumeCount > 1) {
        const uint64_t maxFileSystems =
            (operation.target.size_bytes + kApfsVolumeSizingSpanBytes - 1) /
            kApfsVolumeSizingSpanBytes;
        if (maxFileSystems < static_cast<uint64_t>(totalVolumeCount)) {
            result.blocker = QStringLiteral(
                                 "APFS multi-volume format needs a container large enough that "
                                 "ceil(size / 512 MiB) covers all %1 volumes; grow the partition "
                                 "or remove additional volumes")
                                 .arg(totalVolumeCount);
            return result;
        }
    }
    QString literal = QStringLiteral("@(");
    for (qsizetype i = 0; i < names.size(); ++i) {
        if (i > 0) {
            literal += QLatin1Char(',');
        }
        literal += PartitionScriptBuilder::quotePowerShell(names.at(i));
    }
    literal += QLatin1Char(')');
    result.powershell_list = literal;
    return result;
}

// A6: resolve the opt-in FileVault encryption arguments for a raw format. When the encrypt
// flag is unset the format stays plaintext (no args, no credentials). When set, the password
// (and optional recovery key) become PartitionScript credentials passed by locked temp-file
// path, so no secret is ever written into the generated script text.
struct ApfsFormatEncryptionArg {
    QString blocker;
    QString powershell_args;
    QList<PartitionScriptCredential> credentials;
};

ApfsFormatEncryptionArg resolveApfsFormatEncryption(const PartitionOperation& operation) {
    ApfsFormatEncryptionArg out;
    if (!payloadBool(operation, QString::fromLatin1(kApfsEncryptVolumePayload))) {
        return out;
    }
    const QString password = payloadString(operation,
                                           QString::fromLatin1(kApfsVolumePasswordPayload));
    if (password.isEmpty()) {
        out.blocker = QStringLiteral("APFS encrypted format requires a volume password");
        return out;
    }
    out.credentials.append(
        {.placeholder = QString::fromLatin1(kApfsVolumePasswordPlaceholder), .secret = password});
    out.powershell_args = QStringLiteral(" -VolumePasswordFile '%1'")
                              .arg(QString::fromLatin1(kApfsVolumePasswordPlaceholder));
    const QString recoveryKey = payloadString(operation,
                                              QString::fromLatin1(kApfsRecoveryKeyPayload));
    if (!recoveryKey.isEmpty()) {
        out.credentials.append({
            .placeholder = QString::fromLatin1(kApfsRecoveryKeyPlaceholder),
            .secret = recoveryKey,
        });
        out.powershell_args += QStringLiteral(" -RecoveryKeyFile '%1'")
                                   .arg(QString::fromLatin1(kApfsRecoveryKeyPlaceholder));
    }
    return out;
}

PartitionScript buildApfsRawFormatScript(const PartitionOperation& operation,
                                         const QString& label) {
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return invalidPartitionScript(targetBlocker);
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        return invalidPartitionScript(
            QStringLiteral("APFS format requires destructive confirmation"));
    }
    if (operation.target.size_bytes < kMinimumApfsGeneratedRawFormatBytes ||
        operation.target.size_bytes > kMaximumApfsGeneratedMultiCibFormatBytes) {
        return invalidPartitionScript(QStringLiteral(
            "APFS generated raw format supports single-CIB, multi-CIB, metadata-overflow, and "
            "CAB-tier targets from 64 MiB through 24 TiB; larger targets remain blocked"));
    }

    const ApfsAdditionalVolumesArg extraVolumes = resolveApfsAdditionalVolumes(operation);
    if (!extraVolumes.blocker.isEmpty()) {
        return invalidPartitionScript(extraVolumes.blocker);
    }

    const ApfsFormatEncryptionArg encryption = resolveApfsFormatEncryption(operation);
    if (!encryption.blocker.isEmpty()) {
        return invalidPartitionScript(encryption.blocker);
    }
    if (!encryption.credentials.isEmpty() &&
        operation.target.size_bytes > kMaximumApfsGeneratedEncryptedFormatBytes) {
        return invalidPartitionScript(QStringLiteral(
            "APFS FileVault-encrypted format is limited to single-chunk containers up to "
            "128 MiB; format a larger partition without encryption"));
    }

    const QString targetPath = rawPartitionTargetPath(operation);
    PartitionScript out;
    out.preview = QStringLiteral("Format Disk %1 Partition %2 as %3 APFS with S.A.K. APFS writer")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(encryption.credentials.isEmpty()
                               ? QStringLiteral("plaintext")
                               : QStringLiteral("FileVault-encrypted"));
    out.credential_files = encryption.credentials;
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 accessPathsOffTarget(operation) + takeSelectedPartitionScript(false) +
                 apfsWriterCliFunctionScript() +
                 QStringLiteral(
                     "$targetPath = %1\n"
                     "$targetSizeBytes = [uint64]$p.Size\n"
                     "Invoke-SakApfsWriterCli -Command 'format-raw' -TargetPath $targetPath "
                     "-SizeBytes $targetSizeBytes -VolumeName %2 -AdditionalVolumeNames %3 "
                     "-EvidenceId 'ui.apfs-generated-raw-format'%4\n"
                     "Update-HostStorageCache -ErrorAction Stop\n")
                     .arg(PartitionScriptBuilder::quotePowerShell(targetPath),
                          PartitionScriptBuilder::quotePowerShell(label),
                          extraVolumes.powershell_list,
                          encryption.powershell_args) +
                 nonWindowsTypeForTarget(operation, QStringLiteral("APFS"));
    out.dry_run_script = out.preview + QStringLiteral("\nRun sak_apfs_writer_cli.exe format-raw ") +
                         PartitionScriptBuilder::quotePowerShell(targetPath);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript buildApfsRawRepairScript(const PartitionOperation& operation,
                                         const QString& fileSystem) {
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return invalidPartitionScript(targetBlocker);
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        return invalidPartitionScript(
            QStringLiteral("APFS repair requires destructive confirmation"));
    }
    if (operation.target.size_bytes < kMinimumApfsGeneratedRawFormatBytes ||
        operation.target.size_bytes > kMaximumApfsGeneratedMultiCibFormatBytes) {
        return invalidPartitionScript(QStringLiteral(
            "APFS generated raw repair supports single-CIB, multi-CIB, metadata-overflow, and "
            "CAB-tier targets from 64 MiB through 24 TiB; larger targets remain blocked"));
    }

    const QString targetPath = rawPartitionTargetPath(operation);
    PartitionScript out;
    out.preview =
        QStringLiteral(
            "Repair Disk %1 Partition %2 %3 generated metadata checksums with S.A.K. APFS writer")
            .arg(operation.target.disk_number.value())
            .arg(operation.target.partition_number.value())
            .arg(fileSystem.toUpper());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 takeSelectedPartitionScript(false) + apfsWriterCliFunctionScript() +
                 QStringLiteral(
                     "$targetPath = %1\n"
                     "$targetSizeBytes = [uint64]$p.Size\n"
                     "Invoke-SakApfsWriterCli -Command 'repair-raw' -TargetPath $targetPath "
                     "-SizeBytes $targetSizeBytes -VolumeName '' -EvidenceId "
                     "'ui.apfs-generated-raw-repair'\n"
                     "Update-HostStorageCache -ErrorAction Stop\n")
                     .arg(PartitionScriptBuilder::quotePowerShell(targetPath));
    out.dry_run_script = out.preview + QStringLiteral("\nRun sak_apfs_writer_cli.exe repair-raw ") +
                         PartitionScriptBuilder::quotePowerShell(targetPath);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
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

// A5: inline zlib transparent compression (com.apple.decmpfs) is stored only on a brand-new
// file write (commit-raw-file-write / commit-raw-directory-child-write), never on a patch.
bool apfsRootFileMutationSupportsCompression(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsWriteRootFile ||
           type == PartitionOperationType::ApfsWriteRootDirectoryFile;
}

bool isHfsFileMutationOperation(PartitionOperationType type) {
    static const QHash<int, bool> kTypes{
        {static_cast<int>(PartitionOperationType::HfsOverwriteFile), true},
        {static_cast<int>(PartitionOperationType::HfsReplaceFile), true},
        {static_cast<int>(PartitionOperationType::HfsGrowFile), true},
        {static_cast<int>(PartitionOperationType::HfsTruncateFile), true},
        {static_cast<int>(PartitionOperationType::HfsReplaceResourceFork), true},
        {static_cast<int>(PartitionOperationType::HfsGrowResourceFork), true},
        {static_cast<int>(PartitionOperationType::HfsTruncateResourceFork), true},
        {static_cast<int>(PartitionOperationType::HfsCreateEmptyFile), true},
        {static_cast<int>(PartitionOperationType::HfsCreateFile), true},
        {static_cast<int>(PartitionOperationType::HfsDeleteEmptyFile), true},
        {static_cast<int>(PartitionOperationType::HfsDeleteFile), true},
        {static_cast<int>(PartitionOperationType::HfsCreateEmptyFolder), true},
        {static_cast<int>(PartitionOperationType::HfsDeleteEmptyFolder), true},
        {static_cast<int>(PartitionOperationType::HfsDeleteFolderTree), true},
        {static_cast<int>(PartitionOperationType::HfsRenameMoveCatalogEntry), true},
        {static_cast<int>(PartitionOperationType::HfsReplaceInlineAttribute), true},
        {static_cast<int>(PartitionOperationType::HfsReplaceForkAttribute), true},
        {static_cast<int>(PartitionOperationType::HfsGrowForkAttribute), true},
        {static_cast<int>(PartitionOperationType::HfsCreateSymlink), true},
        {static_cast<int>(PartitionOperationType::HfsCreateHardlink), true},
        {static_cast<int>(PartitionOperationType::HfsDeleteHardlink), true},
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

// H5: a second HFS path argument (--destination-hfs-path) -- the move target for rename, the
// link target for a symlink, the existing file for a hardlink.
bool hfsMutationUsesDestination(PartitionOperationType type) {
    return type == PartitionOperationType::HfsRenameMoveCatalogEntry ||
           type == PartitionOperationType::HfsCreateSymlink ||
           type == PartitionOperationType::HfsCreateHardlink;
}

bool hfsFileMutationIsAttribute(PartitionOperationType type) {
    return type == PartitionOperationType::HfsReplaceInlineAttribute ||
           type == PartitionOperationType::HfsReplaceForkAttribute ||
           type == PartitionOperationType::HfsGrowForkAttribute;
}

bool hfsFileMutationSupportsSecureWipe(PartitionOperationType type) {
    return type == PartitionOperationType::HfsDeleteFile ||
           type == PartitionOperationType::HfsDeleteFolderTree;
}

QString apfsRootFileMutationCommand(PartitionOperationType type) {
    switch (type) {
    // File/directory create/delete/patch route onto the certified crash-safe COW engine
    // (commit-raw-*); the COW patch is a true in-place byte-range patch that preserves the
    // file's object id. Volume-label change is not a checkpoint mutation, so it stays on
    // the legacy raw writer.
    case PartitionOperationType::ApfsWriteRootFile:
        return QStringLiteral("commit-raw-file-write");
    case PartitionOperationType::ApfsPatchRootFile:
    case PartitionOperationType::ApfsPatchRootDirectoryFile:
        return QStringLiteral("commit-raw-file-patch");
    case PartitionOperationType::ApfsDeleteRootFile:
        return QStringLiteral("commit-raw-file-delete");
    case PartitionOperationType::ApfsWriteRootDirectoryFile:
        return QStringLiteral("commit-raw-directory-child-write");
    case PartitionOperationType::ApfsDeleteRootDirectoryFile:
        return QStringLiteral("commit-raw-directory-child-delete");
    case PartitionOperationType::ApfsCreateRootDirectory:
        return QStringLiteral("commit-raw-directory-create");
    case PartitionOperationType::ApfsDeleteRootDirectory:
        return QStringLiteral("commit-raw-directory-delete");
    case PartitionOperationType::ApfsChangeVolumeLabel:
        return QStringLiteral("change-raw-volume-label");
    default:
        return {};
    }
}

QString apfsRootFileMutationEvidenceId(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsWriteRootFile:
        return QStringLiteral("ui.apfs-cow-raw-root-file-write");
    case PartitionOperationType::ApfsPatchRootFile:
        return QStringLiteral("ui.apfs-cow-raw-root-file-patch");
    case PartitionOperationType::ApfsPatchRootDirectoryFile:
        return QStringLiteral("ui.apfs-cow-raw-root-directory-file-patch");
    case PartitionOperationType::ApfsDeleteRootFile:
        return QStringLiteral("ui.apfs-cow-raw-root-file-delete");
    case PartitionOperationType::ApfsWriteRootDirectoryFile:
        return QStringLiteral("ui.apfs-cow-raw-root-directory-file-write");
    case PartitionOperationType::ApfsDeleteRootDirectoryFile:
        return QStringLiteral("ui.apfs-cow-raw-root-directory-file-delete");
    case PartitionOperationType::ApfsCreateRootDirectory:
        return QStringLiteral("ui.apfs-cow-raw-root-directory-create");
    case PartitionOperationType::ApfsDeleteRootDirectory:
        return QStringLiteral("ui.apfs-cow-raw-root-directory-delete");
    case PartitionOperationType::ApfsChangeVolumeLabel:
        return QStringLiteral("ui.apfs-cow-raw-volume-label-change");
    default:
        return {};
    }
}

QString apfsRootFileMutationVerb(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsWriteRootFile:
        return QStringLiteral("Write");
    case PartitionOperationType::ApfsPatchRootFile:
        return QStringLiteral("Patch");
    case PartitionOperationType::ApfsPatchRootDirectoryFile:
        return QStringLiteral("Patch directory file");
    case PartitionOperationType::ApfsDeleteRootFile:
        return QStringLiteral("Delete");
    case PartitionOperationType::ApfsWriteRootDirectoryFile:
        return QStringLiteral("Write directory file");
    case PartitionOperationType::ApfsDeleteRootDirectoryFile:
        return QStringLiteral("Delete directory file");
    case PartitionOperationType::ApfsCreateRootDirectory:
        return QStringLiteral("Create directory");
    case PartitionOperationType::ApfsDeleteRootDirectory:
        return QStringLiteral("Delete directory");
    case PartitionOperationType::ApfsChangeVolumeLabel:
        return QStringLiteral("Change volume label");
    default:
        return {};
    }
}

bool apfsVolumeLabelMutation(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsChangeVolumeLabel;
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
    return isApfsRootFileMutationOperation(type) && !apfsRootDirectoryMutation(type) &&
           !apfsVolumeLabelMutation(type);
}

struct HfsFileMutationSpec {
    QString command;
    QString evidence_id;
    QString verb;
};

void appendHfsFileForkMutationSpecs(QHash<int, HfsFileMutationSpec>& specs) {
    specs.insert(static_cast<int>(PartitionOperationType::HfsOverwriteFile),
                 {
                     .command = QStringLiteral("overwrite-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-file-overwrite"),
                     .verb = QStringLiteral("Overwrite"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsReplaceFile),
                 {
                     .command = QStringLiteral("replace-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-file-replace"),
                     .verb = QStringLiteral("Replace"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsGrowFile),
                 {
                     .command = QStringLiteral("grow-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-file-allocation-growth"),
                     .verb = QStringLiteral("Grow file"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsTruncateFile),
                 {
                     .command = QStringLiteral("truncate-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-file-truncate"),
                     .verb = QStringLiteral("Truncate"),
                 });
}

void appendHfsResourceForkMutationSpecs(QHash<int, HfsFileMutationSpec>& specs) {
    specs.insert(static_cast<int>(PartitionOperationType::HfsReplaceResourceFork),
                 {
                     .command = QStringLiteral("replace-resource-fork-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-resource-fork-replace"),
                     .verb = QStringLiteral("Replace resource fork"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsGrowResourceFork),
                 {
                     .command = QStringLiteral("grow-resource-fork-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-resource-fork-allocation-growth"),
                     .verb = QStringLiteral("Grow resource fork"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsTruncateResourceFork),
                 {
                     .command = QStringLiteral("truncate-resource-fork-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-resource-fork-truncate"),
                     .verb = QStringLiteral("Truncate resource fork"),
                 });
}

void appendHfsFileLifecycleMutationSpecs(QHash<int, HfsFileMutationSpec>& specs) {
    specs.insert(static_cast<int>(PartitionOperationType::HfsCreateEmptyFile),
                 {
                     .command = QStringLiteral("create-empty-file-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-empty-file-create"),
                     .verb = QStringLiteral("Create empty file"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsCreateFile),
                 {
                     .command = QStringLiteral("create-file-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-file-create"),
                     .verb = QStringLiteral("Create file"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsDeleteEmptyFile),
                 {
                     .command = QStringLiteral("delete-empty-file-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-empty-file-delete"),
                     .verb = QStringLiteral("Delete empty file"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsDeleteFile),
                 {
                     .command = QStringLiteral("delete-file-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-file-delete"),
                     .verb = QStringLiteral("Delete file"),
                 });
}

void appendHfsFolderMutationSpecs(QHash<int, HfsFileMutationSpec>& specs) {
    specs.insert(static_cast<int>(PartitionOperationType::HfsCreateEmptyFolder),
                 {
                     .command = QStringLiteral("create-empty-folder-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-empty-folder-create"),
                     .verb = QStringLiteral("Create empty folder"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsDeleteEmptyFolder),
                 {
                     .command = QStringLiteral("delete-empty-folder-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-empty-folder-delete"),
                     .verb = QStringLiteral("Delete empty folder"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsDeleteFolderTree),
                 {
                     .command = QStringLiteral("delete-folder-tree-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-folder-tree-delete"),
                     .verb = QStringLiteral("Delete folder tree"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsRenameMoveCatalogEntry),
                 {
                     .command = QStringLiteral("rename-catalog-entry-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-catalog-rename-move"),
                     .verb = QStringLiteral("Rename/move catalog entry"),
                 });
}

void appendHfsAttributeMutationSpecs(QHash<int, HfsFileMutationSpec>& specs) {
    specs.insert(static_cast<int>(PartitionOperationType::HfsReplaceInlineAttribute),
                 {
                     .command = QStringLiteral("replace-inline-attribute-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-inline-attribute-replace"),
                     .verb = QStringLiteral("Replace inline attribute"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsReplaceForkAttribute),
                 {
                     .command = QStringLiteral("replace-fork-attribute-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-fork-attribute-replace"),
                     .verb = QStringLiteral("Replace fork attribute"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsGrowForkAttribute),
                 {
                     .command = QStringLiteral("grow-fork-attribute-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-fork-attribute-allocation-growth"),
                     .verb = QStringLiteral("Grow fork attribute"),
                 });
}

void appendHfsLinkMutationSpecs(QHash<int, HfsFileMutationSpec>& specs) {
    specs.insert(static_cast<int>(PartitionOperationType::HfsCreateSymlink),
                 {
                     .command = QStringLiteral("create-symlink-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-symlink-create"),
                     .verb = QStringLiteral("Create symlink"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsCreateHardlink),
                 {
                     .command = QStringLiteral("create-hardlink-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-hardlink-create"),
                     .verb = QStringLiteral("Create hardlink"),
                 });
    specs.insert(static_cast<int>(PartitionOperationType::HfsDeleteHardlink),
                 {
                     .command = QStringLiteral("delete-hardlink-image"),
                     .evidence_id = QStringLiteral("ui.hfs.raw-hardlink-delete"),
                     .verb = QStringLiteral("Delete hardlink"),
                 });
}

const QHash<int, HfsFileMutationSpec>& hfsFileMutationSpecs() {
    static const QHash<int, HfsFileMutationSpec> kSpecs = [] {
        QHash<int, HfsFileMutationSpec> specs;
        appendHfsFileForkMutationSpecs(specs);
        appendHfsResourceForkMutationSpecs(specs);
        appendHfsFileLifecycleMutationSpecs(specs);
        appendHfsFolderMutationSpecs(specs);
        appendHfsAttributeMutationSpecs(specs);
        appendHfsLinkMutationSpecs(specs);
        return specs;
    }();
    return kSpecs;
}

QString hfsFileMutationCommand(PartitionOperationType type) {
    return hfsFileMutationSpecs().value(static_cast<int>(type)).command;
}

QString hfsFileMutationEvidenceId(PartitionOperationType type) {
    return hfsFileMutationSpecs().value(static_cast<int>(type)).evidence_id;
}

QString hfsFileMutationVerb(PartitionOperationType type) {
    return hfsFileMutationSpecs().value(static_cast<int>(type)).verb;
}

std::optional<QString> apfsRootFilePayloadBase64(const PartitionOperation& operation,
                                                 QString* blocker) {
    if (!apfsRootFileMutationWritesPayload(operation.type)) {
        return QString();
    }

    const QString explicitBase64 =
        payloadString(operation, QString::fromLatin1(kApfsRootFilePayloadBase64)).trimmed();
    if (!explicitBase64.isEmpty()) {
        const QByteArray decoded = QByteArray::fromBase64(explicitBase64.toLatin1());
        if (decoded.isEmpty()) {
            *blocker = QStringLiteral("APFS root-file payload_base64 is empty or invalid");
            return std::nullopt;
        }
        return QString::fromLatin1(decoded.toBase64());
    }

    if (operation.payload.contains(QString::fromLatin1(kApfsRootFilePayloadText))) {
        const QByteArray bytes =
            payloadString(operation, QString::fromLatin1(kApfsRootFilePayloadText)).toUtf8();
        if (bytes.isEmpty()) {
            *blocker = QStringLiteral("APFS root-file payload text must not be empty");
            return std::nullopt;
        }
        return QString::fromLatin1(bytes.toBase64());
    }

    *blocker = QStringLiteral("APFS root-file payload is required");
    return std::nullopt;
}

std::optional<uint64_t> apfsRootFilePatchOffset(const PartitionOperation& operation,
                                                QString* blocker) {
    if (operation.type != PartitionOperationType::ApfsPatchRootFile &&
        operation.type != PartitionOperationType::ApfsPatchRootDirectoryFile) {
        return 0ULL;
    }
    if (!operation.payload.contains(QString::fromLatin1(kApfsRootFilePatchOffsetPayload))) {
        *blocker = QStringLiteral("APFS root-file patch offset is required");
        return std::nullopt;
    }
    return payloadUInt64(operation, QString::fromLatin1(kApfsRootFilePatchOffsetPayload));
}

std::optional<QString> hfsMutationPayloadBase64(const PartitionOperation& operation,
                                                QString* blocker) {
    if (!hfsFileMutationWritesPayload(operation.type)) {
        return QString();
    }

    const QString explicitBase64 =
        payloadString(operation, QString::fromLatin1(kHfsPayloadBase64)).trimmed();
    if (!explicitBase64.isEmpty()) {
        const QByteArray decoded = QByteArray::fromBase64(explicitBase64.toLatin1());
        if (decoded.isEmpty()) {
            *blocker = QStringLiteral("HFS+ payload_base64 is empty or invalid");
            return std::nullopt;
        }
        return QString::fromLatin1(decoded.toBase64());
    }

    if (operation.payload.contains(QString::fromLatin1(kHfsPayloadText))) {
        const QByteArray bytes =
            payloadString(operation, QString::fromLatin1(kHfsPayloadText)).toUtf8();
        if (bytes.isEmpty()) {
            *blocker = QStringLiteral("HFS+ payload text must not be empty");
            return std::nullopt;
        }
        return QString::fromLatin1(bytes.toBase64());
    }

    *blocker = QStringLiteral("HFS+ payload is required");
    return std::nullopt;
}

QString apfsRootFilePayloadScript(const QString& payloadBase64) {
    if (payloadBase64.isEmpty()) {
        return {};
    }
    // The hold is a type from the program's DLL, loaded first.
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "$payloadPath = Join-Path ([System.IO.Path]::GetTempPath()) "
               "('sak-apfs-root-file-' + [guid]::NewGuid().ToString('N') + '.bin')\n"
               "$payloadOwned = $false\n"
               "$payloadHold = $null\n"
               "$payloadBytes = [Convert]::FromBase64String(%1)\n"
               // Security brief 4a: written new, then held read-only until the writer has read it,
               // so nobody can change it in between, even on a drive with no ACLs.
               "$payloadHold = [Sak.SafeFiles]::WriteHeldReadOnly($payloadPath, $payloadBytes)\n"
               "$payloadOwned = $true\n")
               .arg(PartitionScriptBuilder::quotePowerShell(payloadBase64));
}

QString hfsPayloadScript(const QString& payloadBase64) {
    if (payloadBase64.isEmpty()) {
        return {};
    }
    // The hold is a type from the program's DLL, loaded first.
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "$payloadPath = Join-Path ([System.IO.Path]::GetTempPath()) "
               "('sak-hfs-payload-' + [guid]::NewGuid().ToString('N') + '.bin')\n"
               "$payloadOwned = $false\n"
               "$payloadHold = $null\n"
               "$payloadBytes = [Convert]::FromBase64String(%1)\n"
               // Security brief 4a: written new, then held read-only until the writer has read it,
               // so nobody can change it in between, even on a drive with no ACLs.
               "$payloadHold = [Sak.SafeFiles]::WriteHeldReadOnly($payloadPath, $payloadBytes)\n"
               "$payloadOwned = $true\n")
               .arg(PartitionScriptBuilder::quotePowerShell(payloadBase64));
}

QString apfsRootFileCleanupScript(const QString& payloadBase64) {
    if (payloadBase64.isEmpty()) {
        return {};
    }
    return QStringLiteral(
        "} finally {\n"
        "  if ($payloadHold) { $payloadHold.Dispose() }\n"
        "  if ($payloadOwned) { Remove-SakTemporaryPath $payloadPath }\n"
        "}\n");
}

QString hfsPayloadCleanupScript(const QString& payloadBase64) {
    if (payloadBase64.isEmpty()) {
        return {};
    }
    return QStringLiteral(
        "  if ($payloadHold) { $payloadHold.Dispose() }\n"
        "  if ($payloadOwned) { Remove-SakTemporaryPath $payloadPath }\n");
}

struct ApfsRootFileMutationScriptInput {
    QString blocker;
    QString file_name;
    QString directory_name;
    QString volume_name;
    QString payload_base64;
    uint64_t patch_offset_bytes{0};
    QString command;
    QString evidence_id;
    bool compress_zlib{false};
};

QString apfsRootFileMutationPrerequisiteBlocker(const PartitionOperation& operation) {
    if (!isApfsRootFileMutationOperation(operation.type)) {
        return QStringLiteral("Unsupported APFS root-file mutation");
    }
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return targetBlocker;
    }
    const QString fs =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("APFS"));
    if (!isApfsFileSystemToken(fs)) {
        return QStringLiteral("APFS root-file mutation requires APFS file system");
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        return QStringLiteral("APFS root-file mutation requires confirmation");
    }
    if (!payloadBool(operation, QString::fromLatin1(kApfsCowMutationCertifiedPayload))) {
        return QStringLiteral("APFS root-file mutation requires the copy-on-write write engine");
    }
    if (operation.target.size_bytes < kMinimumApfsGeneratedRawFormatBytes ||
        operation.target.size_bytes > kMaximumApfsGeneratedMultiCibFormatBytes) {
        return QStringLiteral(
            "APFS COW raw mutation supports single-CIB, multi-CIB, metadata-overflow, and "
            "CAB-tier targets from 64 MiB through 24 TiB; larger targets remain blocked");
    }
    return {};
}

QString apfsSnapshotCommand(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsSnapshotDelete:
        return QStringLiteral("commit-raw-snapshot-delete");
    case PartitionOperationType::ApfsSnapshotRevert:
        return QStringLiteral("commit-raw-snapshot-revert");
    default:
        return QStringLiteral("commit-raw-snapshot-create");
    }
}

QString apfsSnapshotEvidenceId(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsSnapshotDelete:
        return QStringLiteral("ui.apfs-cow-raw-snapshot-delete");
    case PartitionOperationType::ApfsSnapshotRevert:
        return QStringLiteral("ui.apfs-cow-raw-snapshot-revert");
    default:
        return QStringLiteral("ui.apfs-cow-raw-snapshot-create");
    }
}

QString apfsSnapshotVerb(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsSnapshotDelete:
        return QStringLiteral("Delete");
    case PartitionOperationType::ApfsSnapshotRevert:
        return QStringLiteral("Revert to");
    default:
        return QStringLiteral("Create");
    }
}

// Snapshot create/delete/revert share the format/mutation prerequisites (raw APFS target,
// destructive + certified-COW confirmation, certified size range) plus a snapshot name.
QString apfsSnapshotPrerequisiteBlocker(const PartitionOperation& operation,
                                        const QString& snapshotName) {
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return targetBlocker;
    }
    const QString fs =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("APFS"));
    if (!isApfsFileSystemToken(fs)) {
        return QStringLiteral("APFS snapshot mutation requires APFS file system");
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        return QStringLiteral("APFS snapshot mutation requires confirmation");
    }
    if (!payloadBool(operation, QString::fromLatin1(kApfsCowMutationCertifiedPayload))) {
        return QStringLiteral("APFS snapshot mutation requires the copy-on-write write engine");
    }
    if (operation.target.size_bytes < kMinimumApfsGeneratedRawFormatBytes ||
        operation.target.size_bytes > kMaximumApfsGeneratedMultiCibFormatBytes) {
        return QStringLiteral(
            "APFS COW snapshot mutation supports single-CIB, multi-CIB, "
            "metadata-overflow, and CAB-tier targets from 64 MiB through 24 TiB");
    }
    if (snapshotName.isEmpty()) {
        return QStringLiteral("APFS snapshot mutation requires a snapshot name");
    }
    return {};
}

// A7: clone + hard link take a source file name and a new (clone/link) name; resize grows the
// container to fill the partition (no file arguments). All three ride the certified COW commit.
bool apfsA7IsLinkOp(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsCloneRootFile ||
           type == PartitionOperationType::ApfsHardlinkRootFile;
}

QString apfsA7Command(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsCloneRootFile:
        return QStringLiteral("commit-raw-file-clone");
    case PartitionOperationType::ApfsHardlinkRootFile:
        return QStringLiteral("commit-raw-file-hardlink");
    default:
        return QStringLiteral("commit-raw-resize");
    }
}

QString apfsA7EvidenceId(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsCloneRootFile:
        return QStringLiteral("ui.apfs-cow-raw-file-clone");
    case PartitionOperationType::ApfsHardlinkRootFile:
        return QStringLiteral("ui.apfs-cow-raw-file-hardlink");
    default:
        return QStringLiteral("ui.apfs-cow-raw-resize");
    }
}

QString apfsA7Verb(PartitionOperationType type) {
    switch (type) {
    case PartitionOperationType::ApfsCloneRootFile:
        return QStringLiteral("Clone");
    case PartitionOperationType::ApfsHardlinkRootFile:
        return QStringLiteral("Hard link");
    default:
        return QStringLiteral("Resize");
    }
}

// Clone/hard link/resize share the raw-APFS mutation prerequisites; clone + hard link also
// require a source file name and a new (clone/link) name.
QString apfsA7PrerequisiteBlocker(const PartitionOperation& operation,
                                  const QString& sourceName,
                                  const QString& newName) {
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return targetBlocker;
    }
    if (!isApfsFileSystemToken(
            payloadString(operation, QStringLiteral("file_system"), QStringLiteral("APFS")))) {
        return QStringLiteral("APFS clone/hard link/resize requires APFS file system");
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        return QStringLiteral("APFS clone/hard link/resize requires confirmation");
    }
    if (!payloadBool(operation, QString::fromLatin1(kApfsCowMutationCertifiedPayload))) {
        return QStringLiteral(
            "APFS clone/hard link/resize requires the copy-on-write write engine");
    }
    if (operation.target.size_bytes < kMinimumApfsGeneratedRawFormatBytes ||
        operation.target.size_bytes > kMaximumApfsGeneratedMultiCibFormatBytes) {
        return QStringLiteral(
            "APFS COW clone/hard link/resize supports single-CIB, multi-CIB, "
            "metadata-overflow, and CAB-tier targets from 64 MiB through 24 TiB");
    }
    if (apfsA7IsLinkOp(operation.type) && (sourceName.isEmpty() || newName.isEmpty())) {
        return QStringLiteral("APFS clone/hard link requires a source file name and a new name");
    }
    return {};
}

QString apfsRootMutationDirectoryName(const PartitionOperation& operation) {
    const QString directoryName =
        payloadString(operation, QString::fromLatin1(kApfsRootDirectoryNamePayload)).trimmed();
    if (!directoryName.isEmpty()) {
        return directoryName;
    }
    return apfsRootDirectoryMutation(operation.type)
               ? payloadString(operation, QString::fromLatin1(kApfsRootFileNamePayload)).trimmed()
               : QString();
}

QString apfsRootMutationFileName(const PartitionOperation& operation) {
    return payloadString(operation, QString::fromLatin1(kApfsRootFileNamePayload)).trimmed();
}

QString apfsRootMutationMissingNameBlocker(PartitionOperationType type) {
    if (apfsRootDirectoryFileMutation(type)) {
        return QStringLiteral(
            "APFS root-directory file mutation requires a directory name and file name");
    }
    return apfsRootDirectoryMutation(type)
               ? QStringLiteral("APFS root-directory mutation requires a directory name")
               : QStringLiteral("APFS root-file mutation requires a file name");
}

QString apfsVolumeLabel(const PartitionOperation& operation) {
    return payloadString(operation, QStringLiteral("label")).trimmed();
}

bool apfsVolumeLabelInvalid(const QString& label) {
    return label.size() > kApfsVolumeLabelMaxChars ||
           label.toUtf8().size() >= kApfsVolumeLabelFieldBytes ||
           label.contains(QLatin1Char('/')) || label.contains(QLatin1Char('\\')) ||
           label.contains(QLatin1Char(':'));
}

QString apfsVolumeLabelBlocker(PartitionOperationType type, const QString& label) {
    if (!apfsVolumeLabelMutation(type)) {
        return {};
    }
    if (label.isEmpty()) {
        return QStringLiteral("APFS volume-label mutation requires a label");
    }
    if (apfsVolumeLabelInvalid(label)) {
        return QStringLiteral(
            "APFS volume-label mutation label must fit APFS UTF-8 field and not contain path "
            "separators");
    }
    return {};
}

QString apfsRootMutationNameBlocker(const PartitionOperation& operation,
                                    const ApfsRootFileMutationScriptInput& input) {
    if ((apfsRootFileNameRequired(operation.type) && input.file_name.isEmpty()) ||
        (apfsRootDirectoryNameRequired(operation.type) && input.directory_name.isEmpty())) {
        return apfsRootMutationMissingNameBlocker(operation.type);
    }
    return {};
}

ApfsRootFileMutationScriptInput apfsRootFileMutationScriptInput(
    const PartitionOperation& operation) {
    ApfsRootFileMutationScriptInput input;
    input.blocker = apfsRootFileMutationPrerequisiteBlocker(operation);
    if (!input.blocker.isEmpty()) {
        return input;
    }

    input.file_name = apfsRootMutationFileName(operation);
    input.directory_name = apfsRootMutationDirectoryName(operation);
    // The writer takes a volume name only to relabel; any other command would drop it.
    input.volume_name = apfsVolumeLabelMutation(operation.type) ? apfsVolumeLabel(operation)
                                                                : QString();

    input.blocker = apfsVolumeLabelBlocker(operation.type, input.volume_name);
    if (!input.blocker.isEmpty()) {
        return input;
    }

    input.blocker = apfsRootMutationNameBlocker(operation, input);
    if (!input.blocker.isEmpty()) {
        return input;
    }

    QString blocker;
    const auto payloadBase64 = apfsRootFilePayloadBase64(operation, &blocker);
    if (!payloadBase64.has_value()) {
        input.blocker = blocker;
        return input;
    }
    const auto patchOffset = apfsRootFilePatchOffset(operation, &blocker);
    if (!patchOffset.has_value()) {
        input.blocker = blocker;
        return input;
    }

    input.payload_base64 = payloadBase64.value();
    input.patch_offset_bytes = patchOffset.value();
    input.command = apfsRootFileMutationCommand(operation.type);
    input.evidence_id = apfsRootFileMutationEvidenceId(operation.type);
    input.compress_zlib = payloadBool(operation, QString::fromLatin1(kApfsCompressZlibPayload)) &&
                          apfsRootFileMutationSupportsCompression(operation.type);
    return input;
}

QString apfsRootFileMutationInvoke(const PartitionOperation& operation,
                                   const ApfsRootFileMutationScriptInput& input) {
    QString invoke = QStringLiteral(
                         "Invoke-SakApfsWriterCli -Command %1 -TargetPath $targetPath "
                         "-SizeBytes $targetSizeBytes -VolumeName %2 -EvidenceId %3")
                         .arg(PartitionScriptBuilder::quotePowerShell(input.command),
                              PartitionScriptBuilder::quotePowerShell(input.volume_name),
                              PartitionScriptBuilder::quotePowerShell(input.evidence_id));
    if (apfsRootDirectoryNameRequired(operation.type)) {
        invoke += QStringLiteral(" -DirectoryName %1")
                      .arg(PartitionScriptBuilder::quotePowerShell(input.directory_name));
    }
    if (apfsRootFileNameRequired(operation.type)) {
        invoke += QStringLiteral(" -FileName %1")
                      .arg(PartitionScriptBuilder::quotePowerShell(input.file_name));
    }
    if (apfsRootFileMutationWritesPayload(operation.type)) {
        invoke += QStringLiteral(" -PayloadFile $payloadPath");
    }
    if (input.compress_zlib) {
        invoke += QStringLiteral(" -CompressZlib");
    }
    if (operation.type == PartitionOperationType::ApfsPatchRootFile ||
        operation.type == PartitionOperationType::ApfsPatchRootDirectoryFile) {
        invoke += QStringLiteral(" -PatchOffsetBytes %1").arg(uintArg(input.patch_offset_bytes));
    }
    return invoke + QLatin1Char('\n');
}

QString apfsRootFileMutationDisplayName(const ApfsRootFileMutationScriptInput& input) {
    if (!input.volume_name.isEmpty()) {
        return input.volume_name;
    }
    if (!input.directory_name.isEmpty() && !input.file_name.isEmpty()) {
        return QStringLiteral("%1/%2").arg(input.directory_name, input.file_name);
    }
    return input.directory_name.isEmpty() ? input.file_name : input.directory_name;
}

QString apfsRootFilePayloadTryPrefix(const QString& payloadScript) {
    if (payloadScript.isEmpty()) {
        return {};
    }
    return QStringLiteral("try {\n");
}

struct HfsFileMutationScriptInput {
    QString blocker;
    QString hfs_path;
    QString destination_hfs_path;
    QString payload_base64;
    uint64_t file_id{0};
    QString attribute_name;
    QString command;
    QString evidence_id;
    QString file_system;
    bool allow_journaled{false};
    bool allow_wrapped{false};
    bool secure_wipe_released_blocks{false};
};

bool populateHfsMutationBaseInput(const PartitionOperation& operation,
                                  HfsFileMutationScriptInput* input) {
    if (!isHfsFileMutationOperation(operation.type)) {
        input->blocker = QStringLiteral("Unsupported HFS+ file mutation");
        return false;
    }
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        input->blocker = targetBlocker;
        return false;
    }
    input->file_system =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("HFS+"));
    if (!isHfsFileSystemToken(input->file_system)) {
        input->blocker = QStringLiteral("HFS+ file mutation requires HFS+ or HFSX file system");
        return false;
    }
    if (!payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload))) {
        input->blocker = QStringLiteral("HFS+ file mutation requires confirmation");
        return false;
    }
    return true;
}

bool populateHfsMutationPathInput(const PartitionOperation& operation,
                                  HfsFileMutationScriptInput* input) {
    if (hfsFileMutationNeedsPath(operation.type)) {
        input->hfs_path = payloadString(operation, QString::fromLatin1(kHfsPathPayload)).trimmed();
        if (input->hfs_path.isEmpty()) {
            input->blocker = QStringLiteral("HFS+ file mutation requires an HFS path");
            return false;
        }
    }
    if (hfsMutationUsesDestination(operation.type)) {
        input->destination_hfs_path =
            payloadString(operation, QString::fromLatin1(kHfsDestinationPathPayload)).trimmed();
        if (input->destination_hfs_path.isEmpty()) {
            input->blocker = QStringLiteral("HFS+ rename/move requires a destination HFS path");
            return false;
        }
    }
    return true;
}

bool populateHfsMutationPayloadInput(const PartitionOperation& operation,
                                     HfsFileMutationScriptInput* input) {
    QString blocker;
    const auto payloadBase64 = hfsMutationPayloadBase64(operation, &blocker);
    if (!payloadBase64.has_value()) {
        input->blocker = blocker;
        return false;
    }
    input->payload_base64 = payloadBase64.value();
    return true;
}

bool populateHfsMutationAttributeInput(const PartitionOperation& operation,
                                       HfsFileMutationScriptInput* input) {
    if (hfsFileMutationIsAttribute(operation.type)) {
        input->file_id = payloadUInt64(operation, QString::fromLatin1(kHfsFileIdPayload));
        input->attribute_name =
            payloadString(operation, QString::fromLatin1(kHfsAttributeNamePayload)).trimmed();
        if (input->file_id == 0 || input->attribute_name.isEmpty()) {
            input->blocker =
                QStringLiteral("HFS+ attribute mutation requires file ID and attribute name");
            return false;
        }
    }
    return true;
}

bool populateHfsMutationSecureWipeInput(const PartitionOperation& operation,
                                        HfsFileMutationScriptInput* input) {
    const bool requested = payloadBool(operation,
                                       QString::fromLatin1(kHfsSecureWipeReleasedBlocksPayload));
    if (requested && !hfsFileMutationSupportsSecureWipe(operation.type)) {
        input->blocker = QStringLiteral(
            "HFS+ secure block wipe is supported only for delete-file or delete-folder-tree "
            "mutations");
        return false;
    }
    input->secure_wipe_released_blocks = requested;
    return true;
}

void populateHfsMutationCommandInput(const PartitionOperation& operation,
                                     HfsFileMutationScriptInput* input) {
    input->command = hfsFileMutationCommand(operation.type);
    input->evidence_id = hfsFileMutationEvidenceId(operation.type);
    input->allow_journaled = payloadBool(operation,
                                         QString::fromLatin1(kHfsAllowJournaledVolumePayload));
    input->allow_wrapped = payloadBool(operation,
                                       QString::fromLatin1(kHfsAllowWrappedVolumePayload));
}

HfsFileMutationScriptInput hfsFileMutationScriptInput(const PartitionOperation& operation) {
    HfsFileMutationScriptInput input;
    if (!populateHfsMutationBaseInput(operation, &input) ||
        !populateHfsMutationPathInput(operation, &input) ||
        !populateHfsMutationPayloadInput(operation, &input) ||
        !populateHfsMutationAttributeInput(operation, &input) ||
        !populateHfsMutationSecureWipeInput(operation, &input)) {
        return input;
    }
    populateHfsMutationCommandInput(operation, &input);
    return input;
}

QString hfsFileMutationInvoke(const PartitionOperation& operation,
                              const HfsFileMutationScriptInput& input) {
    QString invoke =
        QStringLiteral(
            "Invoke-SakHfsWriterCli -Command %1 -ImagePath $stagedImagePath "
            "-EvidenceId %2 -AllowJournaled $%3 -AllowWrapped $%4")
            .arg(PartitionScriptBuilder::quotePowerShell(input.command),
                 PartitionScriptBuilder::quotePowerShell(input.evidence_id),
                 input.allow_journaled ? QStringLiteral("true") : QStringLiteral("false"),
                 input.allow_wrapped ? QStringLiteral("true") : QStringLiteral("false"));
    if (hfsFileMutationIsAttribute(operation.type)) {
        invoke += QStringLiteral(" -FileId %1 -AttributeName %2")
                      .arg(uintArg(input.file_id),
                           PartitionScriptBuilder::quotePowerShell(input.attribute_name));
    } else {
        invoke += QStringLiteral(" -HfsPath %1")
                      .arg(PartitionScriptBuilder::quotePowerShell(input.hfs_path));
    }
    if (hfsMutationUsesDestination(operation.type)) {
        invoke += QStringLiteral(" -DestinationHfsPath %1")
                      .arg(PartitionScriptBuilder::quotePowerShell(input.destination_hfs_path));
    }
    if (hfsFileMutationWritesPayload(operation.type)) {
        invoke += QStringLiteral(" -PayloadFile $payloadPath");
    }
    if (input.secure_wipe_released_blocks) {
        invoke += QStringLiteral(" -SecureWipeReleasedBlocks $true");
    }
    return invoke + QLatin1Char('\n');
}

QString runtimeFilesystemManifestPath() {
    // Root of trust for the elevated filesystem tools: resolve only from the trusted
    // application directory, never a CWD-relative manifest an attacker could plant.
    // Shared with the controller.
    return PartitionFileSystemToolManifest::resolveRuntimeManifestPath();
}

QString runtimeApfsWriterCliPath() {
    // Resolve the elevated helper strictly from the trusted (code-signed) application
    // directory -- same root of trust as the running exe. Fail CLOSED if the app dir is
    // unknown instead of falling back to a CWD-relative path an attacker could plant; the
    // emitted script rejects an empty path before running anything.
    const QString appDir = QCoreApplication::applicationDirPath().trimmed();
    if (appDir.isEmpty()) {
        return {};
    }
    return QDir(appDir).filePath(QStringLiteral("sak_apfs_writer_cli.exe"));
}

QString runtimeHfsWriterCliPath() {
    // See runtimeApfsWriterCliPath: trusted application directory only, no CWD fallback.
    const QString appDir = QCoreApplication::applicationDirPath().trimmed();
    if (appDir.isEmpty()) {
        return {};
    }
    return QDir(appDir).filePath(QStringLiteral("sak_hfs_writer_cli.exe"));
}

// The volume-name arguments of Invoke-SakApfsWriterCli: a format's volumes and a relabel's new
// name. No format placeholders.
QString apfsWriterCliVolumeArgConditionals() {
    return QStringLiteral(
        "  if ($Command -eq 'format-raw') {\n"
        "    $cliArgs += @('--volume-name', $VolumeName)\n"
        "    foreach ($extraVolume in $AdditionalVolumeNames) {\n"
        "      if (-not [string]::IsNullOrWhiteSpace($extraVolume)) {\n"
        "        $cliArgs += @('--additional-volume-name', $extraVolume)\n"
        "      }\n"
        "    }\n"
        "    if (-not [string]::IsNullOrWhiteSpace($VolumePasswordFile)) {\n"
        "      $cliArgs += @('--volume-password-file', $VolumePasswordFile)\n"
        "    }\n"
        "    if (-not [string]::IsNullOrWhiteSpace($RecoveryKeyFile)) {\n"
        "      $cliArgs += @('--recovery-key-file', $RecoveryKeyFile)\n"
        "    }\n"
        "  }\n"
        // Without it the writer names the volume "SAK APFS", its default, and reports success
        // (operation proof, 2026-11-12).
        "  if ($Command -eq 'change-raw-volume-label') {\n"
        "    if ([string]::IsNullOrWhiteSpace($VolumeName)) { throw 'APFS volume name is "
        "required' }\n"
        "    $cliArgs += @('--volume-name', $VolumeName)\n"
        "  }\n");
}

// The per-command argument conditionals of Invoke-SakApfsWriterCli (split out to keep each
// function within the length gate). No format placeholders.
QString apfsWriterCliArgConditionals() {
    return apfsWriterCliVolumeArgConditionals() +
           QStringLiteral(
               "  if ($Command -in @('write-raw-root-file', 'patch-raw-root-file', "
               "'patch-raw-root-directory-file', "
               "'delete-raw-root-file', 'write-raw-root-directory-file', "
               "'delete-raw-root-directory-file', 'commit-raw-file-write', "
               "'commit-raw-file-delete', 'commit-raw-directory-child-write', "
               "'commit-raw-directory-child-delete', 'commit-raw-file-patch', "
               "'commit-raw-file-clone', 'commit-raw-file-hardlink')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($FileName)) { throw 'APFS root file name is "
               "required' }\n"
               "    $cliArgs += @('--file-name', $FileName)\n"
               "  }\n"
               "  if ($Command -in @('commit-raw-file-clone', 'commit-raw-file-hardlink')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($NewFileName)) { throw 'APFS clone/hard link "
               "new "
               "name is required' }\n"
               "    $cliArgs += @('--new-file-name', $NewFileName)\n"
               "  }\n"
               "  if ($Command -eq 'commit-raw-file-patch' -and "
               "-not [string]::IsNullOrWhiteSpace($DirectoryName)) {\n"
               "    $cliArgs += @('--directory-name', $DirectoryName)\n"
               "  }\n"
               "  if ($Command -in @('create-raw-root-directory', 'delete-raw-root-directory', "
               "'write-raw-root-directory-file', 'patch-raw-root-directory-file', "
               "'delete-raw-root-directory-file', 'commit-raw-directory-create', "
               "'commit-raw-directory-delete', 'commit-raw-directory-child-write', "
               "'commit-raw-directory-child-delete')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($DirectoryName)) { throw 'APFS root directory "
               "name is "
               "required' }\n"
               "    $cliArgs += @('--directory-name', $DirectoryName)\n"
               "  }\n"
               "  if ($Command -in @('write-raw-root-file', 'patch-raw-root-file', "
               "'patch-raw-root-directory-file', 'write-raw-root-directory-file', "
               "'commit-raw-file-write', 'commit-raw-directory-child-write', "
               "'commit-raw-file-patch')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($PayloadFile)) { throw 'APFS root file "
               "payload "
               "is required' }\n"
               "    $cliArgs += @('--payload-file', $PayloadFile)\n"
               "  }\n"
               "  if ($CompressZlib -and $Command -in @('commit-raw-file-write', "
               "'commit-raw-directory-child-write')) {\n"
               "    $cliArgs += '--compress-zlib'\n"
               "  }\n"
               "  if ($Command -in @('commit-raw-snapshot-create', 'commit-raw-snapshot-delete', "
               "'commit-raw-snapshot-revert')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($SnapshotName)) { throw 'APFS snapshot name "
               "is "
               "required' }\n"
               "    $cliArgs += @('--snapshot-name', $SnapshotName)\n"
               "  }\n"
               "  if ($Command -in @('patch-raw-root-file', 'patch-raw-root-directory-file', "
               "'commit-raw-file-patch')) {\n"
               "    $cliArgs += @('--patch-offset-bytes', ([string]$PatchOffsetBytes))\n"
               "  }\n");
}

QString apfsWriterCliFunctionScript() {
    return QStringLiteral(
               "function Invoke-SakApfsWriterCli {\n"
               "  param([string]$Command, [string]$TargetPath, [uint64]$SizeBytes, "
               "[string]$VolumeName, [string]$EvidenceId, [string]$FileName = '', "
               "[string]$DirectoryName = '', [string]$PayloadFile = '', "
               "[uint64]$PatchOffsetBytes = 0, [string[]]$AdditionalVolumeNames = @(), "
               "[switch]$CompressZlib, [string]$SnapshotName = '', "
               "[string]$VolumePasswordFile = '', [string]$RecoveryKeyFile = '', "
               "[string]$NewFileName = '')\n"
               "  $cliPath = %1\n"
               "  if ([string]::IsNullOrWhiteSpace($cliPath) -or -not (Test-Path -LiteralPath "
               "$cliPath -PathType Leaf)) {\n"
               "    throw ('APFS writer helper missing or unresolved: {0}' -f $cliPath)\n"
               "  }\n"
               "  $cliArgs = @($Command, '--target', $TargetPath, '--size-bytes', "
               "([string]$SizeBytes), '--block-size-bytes', '4096', '--evidence-id', "
               "$EvidenceId, '--confirm-target', '--allow-raw-target')\n")
               .arg(PartitionScriptBuilder::quotePowerShell(
                   QDir::toNativeSeparators(runtimeApfsWriterCliPath()))) +
           apfsWriterCliArgConditionals() +
           QStringLiteral(
               "  Write-Output ('Running S.A.K. APFS writer helper: {0} {1}' -f $cliPath, "
               "($cliArgs -join ' '))\n"
               // Stop turns the helper's first stderr line into NativeCommandError, so its
               // output and exit code never reached the log (audit e5): relaxed here only.
               "  $oldPreference = $ErrorActionPreference\n"
               "  $ErrorActionPreference = 'Continue'\n"
               "  try { $output = & $cliPath @cliArgs 2>&1; $exitCode = [int]$LASTEXITCODE } "
               "finally { $ErrorActionPreference = $oldPreference }\n"
               "  $output | ForEach-Object { Write-Output ([string]$_) }\n"
               "  if ($exitCode -ne 0) { throw ('APFS writer helper failed with exit code {0}' "
               "-f $exitCode) }\n"
               "}\n");
}

QString hfsWriterCliFunctionScript() {
    return QStringLiteral(
               "function Invoke-SakHfsWriterCli {\n"
               "  param([string]$Command, [string]$ImagePath, [string]$HfsPath = '', "
               "[string]$DestinationHfsPath = '', "
               "[string]$PayloadFile = '', [uint64]$FileId = 0, [string]$AttributeName = '', "
               "[string]$EvidenceId, [bool]$AllowJournaled = $false, [bool]$AllowWrapped = $false, "
               "[bool]$SecureWipeReleasedBlocks = $false)\n"
               "  $cliPath = %1\n"
               "  if ([string]::IsNullOrWhiteSpace($cliPath) -or -not (Test-Path -LiteralPath "
               "$cliPath -PathType Leaf)) {\n"
               "    throw ('HFS writer helper missing or unresolved: {0}' -f $cliPath)\n"
               "  }\n"
               "  $cliArgs = @($Command, '--target', $ImagePath, '--evidence-id', $EvidenceId, "
               "'--confirm-target')\n"
               "  if ($Command -in @('replace-inline-attribute-image', "
               "'replace-fork-attribute-image', 'grow-fork-attribute-image')) {\n"
               "    if ($FileId -eq 0 -or [string]::IsNullOrWhiteSpace($AttributeName)) { "
               "throw 'HFS attribute identity is required' }\n"
               "    $cliArgs += @('--file-id', ([string]$FileId), '--attribute-name', "
               "$AttributeName)\n"
               "  } else {\n"
               "    if ([string]::IsNullOrWhiteSpace($HfsPath)) { throw 'HFS path is required' }\n"
               "    $cliArgs += @('--hfs-path', $HfsPath)\n"
               "  }\n"
               "  if ($Command -in @('rename-catalog-entry-image', 'create-symlink-image', "
               "'create-hardlink-image')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($DestinationHfsPath)) { "
               "throw 'HFS destination path is required' }\n"
               "    $cliArgs += @('--destination-hfs-path', $DestinationHfsPath)\n"
               "  }\n"
               "  if ($Command -notin @('truncate-image', 'truncate-resource-fork-image', "
               "'create-empty-file-image', 'delete-empty-file-image', "
               "'delete-file-image', "
               "'create-empty-folder-image', 'delete-empty-folder-image', "
               "'delete-folder-tree-image', 'rename-catalog-entry-image', "
               "'create-symlink-image', 'create-hardlink-image', 'delete-hardlink-image')) {\n"
               "    if ([string]::IsNullOrWhiteSpace($PayloadFile)) { throw 'HFS payload file is "
               "required' }\n"
               "    $cliArgs += @('--payload-file', $PayloadFile)\n"
               "  }\n"
               "  if ($AllowJournaled) { $cliArgs += '--allow-journaled-volume' }\n"
               "  if ($AllowWrapped) { $cliArgs += '--allow-wrapped-volume' }\n"
               "  if ($SecureWipeReleasedBlocks) { $cliArgs += '--secure-wipe-released-blocks' }\n"
               "  Write-Output ('Running S.A.K. HFS writer helper: {0} {1}' -f $cliPath, "
               "($cliArgs -join ' '))\n"
               // Stop turns the helper's first stderr line into NativeCommandError, so its
               // output and exit code never reached the log (audit e5): relaxed here only.
               "  $oldPreference = $ErrorActionPreference\n"
               "  $ErrorActionPreference = 'Continue'\n"
               "  try { $output = & $cliPath @cliArgs 2>&1; $exitCode = [int]$LASTEXITCODE } "
               "finally { $ErrorActionPreference = $oldPreference }\n"
               "  $output | ForEach-Object { Write-Output ([string]$_) }\n"
               "  if ($exitCode -ne 0) { throw ('HFS writer helper failed with exit code {0}' "
               "-f $exitCode) }\n"
               "}\n")
        .arg(PartitionScriptBuilder::quotePowerShell(
            QDir::toNativeSeparators(runtimeHfsWriterCliPath())));
}

QString powerShellArrayLiteral(const QStringList& values) {
    QStringList quoted;
    quoted.reserve(values.size());
    for (const auto& value : values) {
        quoted.append(PartitionScriptBuilder::quotePowerShell(value));
    }
    return QStringLiteral("@(%1)").arg(quoted.join(QStringLiteral(", ")));
}

QString powerShellArrayLiteralWithTrailingExpression(const QStringList& values,
                                                     const QString& trailingExpression) {
    QStringList quoted;
    const qsizetype prefixSize = std::max<qsizetype>(0, values.size() - 1);
    quoted.reserve(prefixSize + 1);
    for (qsizetype index = 0; index < prefixSize; ++index) {
        quoted.append(PartitionScriptBuilder::quotePowerShell(values.at(index)));
    }
    quoted.append(trailingExpression);
    return QStringLiteral("@(%1)").arg(quoted.join(QStringLiteral(", ")));
}

QString filesystemToolFunctionScript() {
    return QStringLiteral(
               "function Invoke-SakFilesystemTool([string]$Name, [string]$ToolPath, "
               "[string]$ExpectedHash, [string[]]$ToolArgs, [int[]]$AcceptedExitCodes) {\n"
               "  $actualHash = (Get-FileHash -LiteralPath $ToolPath -Algorithm SHA256).Hash."
               "ToLowerInvariant()\n"
               "  if ($actualHash -ne $ExpectedHash) { throw \"Filesystem tool hash mismatch: "
               "$Name\" }\n"
               "  Write-Output ('Running approved filesystem tool: {0} {1}' -f $ToolPath, "
               "($ToolArgs -join ' '))\n"
               // e2fsprogs print their version banner to stderr (resize2fs always, e2fsck and
               // mke2fs mostly); under Stop that first line threw NativeCommandError and ext
               // format, grow, shrink and repair stopped there (audit e1). Stop is relaxed for the
               // call only.
               "  $oldPreference = $ErrorActionPreference\n"
               "  $ErrorActionPreference = 'Continue'\n"
               "  try { $toolOutput = & $ToolPath @ToolArgs 2>&1; $toolExitCode = "
               "[int]$LASTEXITCODE "
               "} finally { $ErrorActionPreference = $oldPreference }\n"
               "  $toolOutput | ForEach-Object { Write-Output ([string]$_) }\n"
               "  Write-Output ('Filesystem tool exit code: {0}' -f $toolExitCode)\n"
               // A tool that could not open the partition says so, never as damage to a file
               // system it never read (F25, 2026-11-12).
               "  $openFailure = Get-SakToolOpenFailure (($toolOutput | ForEach-Object { "
               "[string]$_ }) -join \"`n\")\n"
               "  if ($openFailure) { throw $openFailure }\n"
               // e2fsck's answer is its output as well as its exit code: a check exits 0 after
               // answering no to "Abort?" on a file system larger than its partition (2026-11-11).
               "  if ([System.IO.Path]::GetFileNameWithoutExtension($ToolPath) -ieq 'e2fsck') {\n"
               "    $problem = Get-SakE2fsckProblem $toolExitCode (($toolOutput | ForEach-Object { "
               "[string]$_ }) -join \"`n\") $AcceptedExitCodes\n"
               "    if ($problem) { throw ('{0}: {1}' -f $Name, $problem) }\n"
               "  }\n"
               "  if ($AcceptedExitCodes -notcontains $toolExitCode) { exit $toolExitCode }\n"
               "}\n") +
           PartitionFileSystemToolRunner::e2fsckProblemFunctionScript();
}

// What an e2fsck repair (-p) may end with: 0 clean, 1 corrected, 2 corrected and the system should
// be rebooted (e2fsck(8)). 4 and up are errors left, an operational error, or a cancel.
QStringList e2fsckRepairExitCodes() {
    return {QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("2")};
}

QString filesystemToolCallScript(const QString& name,
                                 const PartitionFileSystemToolResolution& resolution,
                                 const QStringList& arguments,
                                 const QStringList& acceptedExitCodes) {
    return QStringLiteral(
               "Invoke-SakFilesystemTool -Name %1 -ToolPath %2 -ExpectedHash %3 "
               "-ToolArgs %4 -AcceptedExitCodes @(%5)\n")
        .arg(PartitionScriptBuilder::quotePowerShell(name),
             PartitionScriptBuilder::quotePowerShell(
                 QDir::toNativeSeparators(resolution.tool_path)),
             PartitionScriptBuilder::quotePowerShell(resolution.tool.binary_sha256.toLower()),
             powerShellArrayLiteral(arguments),
             acceptedExitCodes.join(QStringLiteral(", ")));
}

// Before a bundled tool or the APFS writer opens the selected partition itself, S.A.K. takes it
// (Sak.RawPartitionWrite: refused, with a plain message, while anything else has it open) and
// Windows lets go of its file system; for a format, the old file system's first and last MiB are
// cleared too, so Windows does not mount it again under the tool. This replaces Dismount-Volume,
// which Windows PowerShell 5.1 does not have: every lettered target stopped there until
// 2026-11-11, and an unlettered one was written with its file system still mounted.
QString takeSelectedPartitionScript(bool clearFileSystem) {
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "$sakTakenPartition = '\\\\?\\GLOBALROOT\\Device\\Harddisk{0}\\Partition{1}' -f "
               "$p.DiskNumber, $p.PartitionNumber\n") +
           (clearFileSystem
                ? QStringLiteral("[Sak.RawPartitionWrite]::ClearFileSystem("
                                 "$sakTakenPartition, [int64]$p.Size)\n")
                : QStringLiteral("[Sak.RawPartitionWrite]::Release($sakTakenPartition)\n"));
}

// What Format-Volume would refuse (PartitionFileSystemRegistry::windowsFormatBlocker), found
// before the script is made: the file system, the cluster size for the partition's size, and
// the label. The edition (ReFS) is the script's to check, on the PC that runs it.
QString windowsFormatChoiceBlocker(const QString& file_system,
                                   uint64_t partition_bytes,
                                   uint64_t allocation_unit,
                                   const QString& label) {
    return PartitionFileSystemRegistry::windowsFormatBlocker({
        .file_system = file_system,
        .partition_bytes = partition_bytes,
        .allocation_unit_bytes = allocation_unit,
        .label = label,
        .refs_available = true,
    });
}

// The script's own check, just before it writes: the same rules on the partition as it is then,
// with this PC's edition and the disk's physical sector size.
QString windowsFormatCheckScript(const QString& disk,
                                 const QString& size_expression,
                                 const QString& file_system,
                                 uint64_t allocation_unit) {
    return PartitionFileSystemRegistry::windowsFormatCheckFunctionScript() +
           QStringLiteral("Assert-SakWindowsFormatChoice %1 %2 %3 %4\n")
               .arg(disk,
                    size_expression,
                    PartitionScriptBuilder::quotePowerShell(file_system.trimmed()),
                    uintArg(allocation_unit));
}

// Create is all or nothing: when Windows cannot format the partition it has just made, the
// partition is removed again and the disk is as it was. A failed ReFS or FAT32 format left a RAW,
// lettered partition behind (operation proof, 2026-11-11).
QString createdPartitionFormatScript(const PartitionOperation& operation, const QString& format) {
    return QStringLiteral(
               "try {\n"
               "%1"
               "} catch {\n"
               "  $sakFormatError = $_.Exception.Message\n"
               "  $sakUndo = 'The new partition was removed, so the disk is as it was.'\n"
               "  try {\n"
               "Remove-Partition -DiskNumber %2 -PartitionNumber $p.PartitionNumber "
               "-Confirm:$false -ErrorAction Stop\n"
               "  } catch {\n"
               "    $sakUndo = ('The new partition could not be removed ({0}): delete Disk %2 "
               "Partition {1} before you use the disk.' -f $_.Exception.Message, "
               "$p.PartitionNumber)\n"
               "  }\n"
               "  throw ('Windows could not format the new partition: {0} {1}' -f $sakFormatError, "
               "$sakUndo)\n"
               "}\n")
        .arg(format, uintArg(operation.target.disk_number.value()));
}

// Hide: every drive letter and folder path the partition has is removed while it is visible, then
// it is hidden, and Windows is asked afterwards that it is hidden with no access path left.
// Set-Partition -IsHidden drops the access paths itself on Windows 11 25H2, so the removal that
// came after it failed with "The access path is not valid" and Hide failed on every lettered
// partition (operation proof, 2026-11-11; on testpc1 the same on GPT and MBR, and a partition
// hidden that way got its letter and folder path back on Unhide). The volume's own \\?\Volume{...}
// path is not an access path to remove.
// The MBR types S.A.K. hides, each with its hidden form: FAT12, FAT16 (small and large), NTFS or
// exFAT, FAT32 (CHS and LBA) and FAT16 LBA.
QString mbrHiddenTypeMapScript() {
    return QStringLiteral(
        "$sakMbrHiddenType = @{ 0x01 = 0x11; 0x04 = 0x14; 0x06 = 0x16; 0x07 = 0x17; 0x0B = 0x1B; "
        "0x0C = 0x1C; 0x0E = 0x1E }\n");
}

QString hidePartitionScript(const PartitionOperation& operation) {
    const QString disk = uintArg(operation.target.disk_number.value());
    const QString number = uintArg(operation.target.partition_number.value());
    // The same removal a non-Windows Format runs before it takes the partition (merge round,
    // 2026-11-12: one function, not two copies of the loop).
    // On MBR the hidden and no-default-letter attributes are the whole disk's: Set-Partition
    // -IsHidden on one partition hid every partition on the disk and took their letters (testpc2,
    // merged build 9170b149, F30). One MBR partition is hidden by its own type byte, the hidden
    // variant of its type (0x07 -> 0x17), which Windows reports as hidden for that one alone. A
    // type with no hidden form is refused before anything changes.
    return mbrHiddenTypeMapScript() +
           QStringLiteral(
               "$sakHideMbr = \"$((Get-Disk -Number %1 -ErrorAction Stop).PartitionStyle)\" -eq "
               "'MBR'\n"
               "if ($sakHideMbr) {\n"
               "  $sakType = [int](Get-Partition -DiskNumber %1 -PartitionNumber %2 -ErrorAction "
               "Stop).MbrType\n"
               "  if (-not $sakMbrHiddenType.ContainsKey($sakType)) { throw ('S.A.K. hides an MBR "
               "partition by its type, and type {0:X2} has no hidden form, so nothing was "
               "changed' -f $sakType) }\n"
               "}\n")
               .arg(disk, number) +
           PartitionScriptBuilder::removePartitionAccessPathsScript(disk, number) +
           QStringLiteral(
               "if ($sakHideMbr) {\n"
               "  Set-Partition -DiskNumber %1 -PartitionNumber %2 -MbrType "
               "$sakMbrHiddenType[$sakType] -ErrorAction Stop\n"
               "} else {\n"
               "  Set-Partition -DiskNumber %1 -PartitionNumber %2 -IsHidden $true "
               "-NoDefaultDriveLetter $true -ErrorAction Stop\n"
               "}\n"
               "Update-HostStorageCache -ErrorAction Stop\n"
               "$sakHidden = Get-Partition -DiskNumber %1 -PartitionNumber %2 -ErrorAction Stop\n"
               "if (-not $sakHidden.IsHidden) { throw 'Windows did not hide the partition' }\n"
               "$sakLeft = @($sakHidden.AccessPaths | Where-Object { $_ -and -not "
               "([string]$_).StartsWith('\\\\?\\Volume{') })\n"
               "if ($sakLeft.Count -gt 0) { throw ('The partition is hidden, but can still be "
               "reached at {0}' -f ($sakLeft -join ', ')) }\n"
               "Write-Output 'The partition is hidden, with no drive letter or folder path'\n")
               .arg(disk, number);
}

// Unhide, and a drive letter back when Windows reads the volume's file system: one that Hide took
// the paths from comes back with none (testpc1, 2026-11-11), and a person unhiding a partition
// expects to open it. A partition with no file system Windows reads gets none, which would only
// have Windows offer to format it.
QString unhidePartitionScript(const PartitionOperation& operation) {
    return mbrHiddenTypeMapScript() +
           QStringLiteral(
               "$sakShowDisk = [uint32]%1\n"
               "$sakShowNumber = [uint32]%2\n"
               "if (\"$((Get-Disk -Number %1 -ErrorAction Stop).PartitionStyle)\" -eq 'MBR') {\n"
               "  $sakType = [int](Get-Partition -DiskNumber %1 -PartitionNumber %2 -ErrorAction "
               "Stop).MbrType\n"
               "  $sakShownType = @($sakMbrHiddenType.Keys | Where-Object { "
               "$sakMbrHiddenType[$_] -eq $sakType }) | Select-Object -First 1\n"
               "  if ($null -ne $sakShownType) { Set-Partition -DiskNumber %1 -PartitionNumber %2 "
               "-MbrType $sakShownType -ErrorAction Stop }\n"
               "} else {\n"
               "  Set-Partition -DiskNumber %1 -PartitionNumber %2 -IsHidden $false "
               "-NoDefaultDriveLetter $false -ErrorAction Stop\n"
               "}\n"
               "Update-HostStorageCache -ErrorAction Stop\n"
               "$sakShown = Get-Partition -DiskNumber $sakShowDisk -PartitionNumber "
               "$sakShowNumber -ErrorAction Stop\n"
               "if ($sakShown.IsHidden) { throw 'Windows did not unhide the partition' }\n"
               "$sakShownFileSystem = ''\n"
               "try { $sakShownFileSystem = [string]($sakShown | Get-Volume -ErrorAction "
               "Stop).FileSystem } catch { $sakShownFileSystem = '' }\n"
               "if (-not $sakShown.DriveLetter -and $sakShownFileSystem) {\n"
               "  Add-PartitionAccessPath -DiskNumber $sakShowDisk -PartitionNumber $sakShowNumber "
               "-AssignDriveLetter -ErrorAction Stop\n"
               "  Update-HostStorageCache -ErrorAction Stop\n"
               "  $sakShown = Get-Partition -DiskNumber $sakShowDisk -PartitionNumber "
               "$sakShowNumber -ErrorAction Stop\n"
               "  if (-not $sakShown.DriveLetter) { throw 'Windows unhid the partition but gave it "
               "no drive letter' }\n"
               "}\n"
               "Write-Output ('The partition is visible{0}' -f $(if ($sakShown.DriveLetter) { ' "
               "as ' + $sakShown.DriveLetter + ':' } else { ', with no file system Windows reads, "
               "so "
               "no drive letter' }))\n")
               .arg(uintArg(operation.target.disk_number.value()),
                    uintArg(operation.target.partition_number.value()));
}

// Format-Volume can write the start of a volume and then refuse (a FAT32 cluster size, measured
// on testpc1, 2026-11-11), and the old file system is then gone: the message says it may be. The
// partition is taken before the format (Sak.RawPartitionWrite: refused while anything has it
// open, and Windows lets go of the old file system), and let go of again after a failure, so a
// half-written volume is not left mounted.
QString windowsFormatOrReportScript(const QString& format) {
    return QStringLiteral(
               "try {\n"
               "%1"
               "} catch {\n"
               "  $sakFormatError = $_.Exception.Message\n"
               "  $sakLetGo = ''\n"
               "  try { [Sak.RawPartitionWrite]::Release($sakTakenPartition) } catch { $sakLetGo = "
               "' Windows would not let go of the partition afterwards either: ' + "
               "$_.Exception.Message }\n"
               "  throw ('Windows could not format the partition: {0} Format-Volume can write the "
               "start of the partition before it refuses, so the old file system may already be "
               "gone.{1}' -f $sakFormatError, $sakLetGo)\n"
               "}\n")
        .arg(format);
}

QString diskPartLabel(QString label) {
    // A diskpart label is a single-line command token. Strip every control
    // character (< 0x20 and DEL) as well as the wrapping double-quote: an
    // embedded CR/LF would otherwise be parsed as an additional diskpart
    // command line (e.g. select/clean another disk).
    QString cleaned;
    cleaned.reserve(label.size());
    for (const QChar ch : label) {
        if (ch.unicode() >= kFirstPrintableAsciiCodePoint &&
            ch.unicode() != kDeleteControlCodePoint && ch != QLatin1Char('"')) {
            cleaned.append(ch);
        }
    }
    cleaned = cleaned.trimmed().left(kDiskPartLabelMaxChars);
    return cleaned.isEmpty() ? QStringLiteral("SAKDATA") : cleaned;
}

QString sizeMbArg(uint64_t bytes) {
    // DiskPart sizes are whole MiB. Round UP so a destructive recreate never rebuilds a
    // partition smaller than the source it just deleted (flooring could shave off up to
    // <1MiB and leave the restore unable to fit). Ceiling only ever grows the request.
    //
    // The ceiling is computed WITHOUT the usual (bytes + divisor - 1) bias: that addition
    // wraps for a byte count within one MiB of UINT64_MAX and collapses to a tiny megabyte
    // count, which would recreate a wiped volume as a 1 MiB partition. Dividing first cannot
    // overflow, and the +1 is bounded by UINT64_MAX / kCloneIoBufferBytes.
    const uint64_t whole = bytes / kCloneIoBufferBytes;
    const uint64_t megabytes = (bytes % kCloneIoBufferBytes == 0) ? whole : whole + 1;
    return QString::number(std::max<uint64_t>(kMinimumDiskPartSizeMb, megabytes));
}

QString sakVolumeGuidFunctionScript() {
    // Resolves any path to its underlying volume GUID (\\?\Volume{...}\) so backup-root
    // safety checks compare volume IDENTITY instead of path text. Without this a junction,
    // directory symlink, folder mount, or volume-GUID path on an affected volume text-differs
    // from the source root and slips past a StartsWith prefix test -- letting the backup land on
    // the very volume about to be reformatted. Both APIs are unprivileged.
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "function Get-SakVolumeGuid([string]$path) {\n"
               "  $full = [System.IO.Path]::GetFullPath($path)\n"
               "  $mount = New-Object System.Text.StringBuilder 260\n"
               "  if (-not [Sak.VolApi]::GetVolumePathName($full, $mount, 260)) { throw ('Cannot "
               "resolve "
               "volume for {0}' -f $path) }\n"
               "  $guid = New-Object System.Text.StringBuilder 260\n"
               "  if (-not [Sak.VolApi]::GetVolumeNameForVolumeMountPoint($mount.ToString(), "
               "$guid, 260)) "
               "{ throw ('Cannot resolve volume GUID for {0}' -f $path) }\n"
               "  return $guid.ToString()\n"
               "}\n");
}

// Makes the shadow copy. Its ID is written as a marker the moment Create returns it, before
// anything else that could be interrupted (see sakShadowBackupFunctionScript).
QString sakShadowCreateScript() {
    return QStringLiteral(
               "  $shadow = $null\n"
               "  $shadowFailure = ''\n"
               "  try {\n"
               "    $result = Invoke-CimMethod -ClassName Win32_ShadowCopy -MethodName Create "
               "-Arguments @{ Volume = $volume; Context = 'ClientAccessible' } -ErrorAction Stop\n"
               "    if ($result.ReturnValue -ne 0) {\n"
               "      $shadowFailure = ('Win32_ShadowCopy.Create returned {0}' -f "
               "$result.ReturnValue)\n"
               "    } else {\n"
               "      $sakShadowId = [string]$result.ShadowID\n"
               "      ") +
           stopLeftoverCreatedStatement(StopLeftoverKind::ShadowCopy,
                                        QStringLiteral("$sakShadowId")) +
           QStringLiteral(
               "\n"
               "      $shadow = Get-CimInstance Win32_ShadowCopy -Filter "
               "(\"ID='{0}'\" -f $sakShadowId) -ErrorAction Stop\n"
               "      if (-not $shadow) { $shadowFailure = 'created shadow could not be resolved' "
               "}\n"
               "    }\n"
               "  } catch { $shadowFailure = $_.Exception.Message; $shadow = $null }\n");
}

// Copies through a drive letter mapped to the shadow copy, then removes the mapping and the copy.
// Security brief 4a (owner, 2026-11-11): the mapping is DefineDosDevice's, in this logon session
// only, instead of a directory link in the temporary folder. It is written as a marker the moment
// it exists, and each is released only once it is gone; a mapping a killed run left is removed by
// the stop cleanup, or at the helper's next start.
QString sakShadowLinkedCopyScript() {
    return QStringLiteral(
               "  if ($shadow -and $shadow.DeviceObject) {\n"
               "    $shadowLetter = [Sak.ShadowMapping]::Map($shadow.DeviceObject)\n"
               "    $shadowLink = ('{0}={1}' -f $shadowLetter.TrimEnd(':'), "
               "[Sak.ShadowMapping]::NtDevice($shadow.DeviceObject))\n"
               "    ") +
           stopLeftoverCreatedStatement(StopLeftoverKind::ShadowLink,
                                        QStringLiteral("$shadowLink")) +
           QStringLiteral(
               "\n"
               "    try {\n"
               "      Invoke-SakRobocopy ($shadowLetter + '\\') $backupPath\n"
               "    } finally {\n"
               "      [void][Sak.ShadowMapping]::Unmap($shadowLetter, $shadow.DeviceObject)\n"
               "      ") +
           stopLeftoverReleasedStatement(StopLeftoverKind::ShadowLink,
                                         QStringLiteral("$shadowLink")) +
           QStringLiteral(
               "\n"
               "      Remove-CimInstance -InputObject $shadow -ErrorAction Stop\n"
               "      ") +
           stopLeftoverReleasedStatement(StopLeftoverKind::ShadowCopy,
                                         QStringLiteral("$sakShadowId")) +
           QStringLiteral(
               "\n"
               "    }\n");
}

QString sakShadowBackupFunctionScript() {
    // P03-11: copy the SOURCE via a VSS shadow so the backup is point-in-time
    // consistent even while apps hold files open. Partition ops run elevated, so
    // NTFS/ReFS sources get a real read-only snapshot. If VSS is unavailable the
    // fallback FAILS CLOSED for VSS-capable filesystems (NTFS/ReFS/unknown) rather
    // than destroying the source after only a torn live copy; only FAT/FAT32/exFAT
    // (genuinely no VSS support) fall back to a warned live copy.
    //
    // robocopy cannot open a \\?\GLOBALROOT device path: it stops with error 67, "the network name
    // cannot be found". So it reads the snapshot through a drive letter mapped to it in this logon
    // session (DefineDosDevice). The mapping goes before the snapshot does.
    //
    // A cancel or a close kills this script's process tree, and the finally that removes the link
    // and the snapshot never runs. So the shadow copy's ID and the link's path are written as
    // markers the moment each exists, and again once each is removed: the application removes, by
    // ID, exactly what is left (partition_stop_cleanup.h).
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "function Invoke-SakBackupViaShadow([string]$sourceRoot, [string]$backupPath) {\n"
               "  $volume = "
               "[System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($sourceRoot))\n") +
           sakShadowCreateScript() + sakShadowLinkedCopyScript() +
           QStringLiteral(
               "  } else {\n"
               "    $fsFormat = [System.IO.DriveInfo]::new($volume).DriveFormat\n"
               "    if ($fsFormat -notmatch '^(FAT|FAT32|exFAT)$') { throw ('VSS shadow copy "
               "unavailable for {0} (filesystem {1}); refusing to reformat without a "
               "point-in-time-consistent backup. Enable the Volume Shadow Copy service and run "
               "elevated, then retry. VSS failure: {2}' -f $volume, $fsFormat, $shadowFailure) }\n"
               "    Write-Output ('WARNING: VSS shadow copy unavailable for {0} ({1}); backing up "
               "the live volume (not point-in-time consistent). VSS failure: {2}' -f $volume, "
               "$fsFormat, $shadowFailure)\n"
               "    Invoke-SakRobocopy $sourceRoot $backupPath\n"
               // The live (non-point-in-time) copy has no snapshot, so verify the backup actually
               // matches the source before the caller destroys the source. If a file changed or
               // could not be read during the copy the manifests differ and we fail closed rather
               // than accept a torn backup as the baseline.
               "    $srcManifest = @(Get-SakFileManifest $sourceRoot)\n"
               "    $bakManifest = @(Get-SakFileManifest $backupPath)\n"
               "    $diff = @(Compare-Object -ReferenceObject $srcManifest -DifferenceObject "
               "$bakManifest -Property RelativePath,Length,Hash)\n"
               "    if ($diff.Count -gt 0) { $diff | Format-Table | Out-String | Write-Output; "
               "throw 'Live backup is incomplete or the source changed during copy; refusing to "
               "reformat without a consistent backup' }\n"
               "  }\n"
               "}\n");
}

QString fileManifestFunctionScript() {
    return QStringLiteral(
        "function Get-SakFileManifest([string]$root) {\n"
        "  $rootFull = [System.IO.Path]::GetFullPath($root)\n"
        // Every NTFS root holds System Volume Information, which an administrator may not
        // list, and which belongs to the volume and not to the files it is moving. Listing
        // it stopped each of these scripts, so the two folders Windows keeps there are left
        // out.
        "  @(Get-ChildItem -LiteralPath $rootFull -Force | Where-Object { @('System Volume "
        "Information', '$RECYCLE.BIN') -notcontains $_.Name } | ForEach-Object { if "
        "($_.PSIsContainer) { Get-ChildItem -LiteralPath $_.FullName -Recurse -Force -File "
        "} "
        "else { $_ } } | ForEach-Object {\n"
        "    $relative = $_.FullName.Substring($rootFull.Length).TrimStart('\\')\n"
        "    $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash\n"
        "    [pscustomobject]@{ RelativePath = $relative; Length = [uint64]$_.Length; Hash "
        "= "
        "$hash }\n"
        "  } | Sort-Object RelativePath)\n"
        "}\n");
}

// New-SakBackupFolder and Invoke-SakRobocopy: what every backup that copies a volume's files uses.
QString backupCopyFunctionsScript() {
    return QStringLiteral(
        // Security brief 4b B4: the backup folder under the chosen root is made new
        // (New-Item without -Force refuses a name already there, a planted link included)
        // and held, so it cannot be swapped for a link while robocopy fills it.
        "function New-SakBackupFolder([string]$path) {\n"
        "  New-Item -ItemType Directory -Path $path -ErrorAction Stop | Out-Null\n"
        "  if ($null -eq $script:sakBackupFolderHolds) { $script:sakBackupFolderHolds = "
        "@() }\n"
        "  $script:sakBackupFolderHolds += ,([Sak.SafeFiles]::HoldDirectory($path))\n"
        "}\n"
        "function Invoke-SakRobocopy([string]$from, [string]$to) {\n"
        // What Get-SakFileManifest leaves out, and at the root only: System Volume Information
        // belongs to the volume, and Windows writes WPSettings.dat there, readable by SYSTEM only,
        // so copying it stopped every Merge with exit 9 (operation proof, 2026-11-11).
        "  robocopy.exe $from $to /E /COPYALL /DCOPY:DAT /XJ /R:1 /W:1 /XD (Join-Path $from "
        "'System Volume Information') (Join-Path $from '$RECYCLE.BIN')\n"
        "  $code = $LASTEXITCODE\n"
        // Robocopy exit is a bitmask: 1=copied, 2=extra, 4=MISMATCH, 8=some files
        // could not be copied, 16=fatal. A clean mirror to a fresh target is only
        // ever 0-3; any code >= 4 is a mismatch or copy failure and MUST fail closed
        // before the source is destroyed. The old `> 7` gate accepted codes 4-7.
        "  if ($code -ge 4) { Write-Output ('robocopy reported mismatch/failure exit "
        "code {0}' -f $code); exit $code }\n"
        "}\n");
}

QString backupRestoreHelpersScript() {
    return sakVolumeGuidFunctionScript() + sakShadowBackupFunctionScript() +
           backupCopyFunctionsScript() + fileManifestFunctionScript() +
           QStringLiteral(
               "function Assert-SakBackupRoot([string]$backupRoot, [string[]]$blockedRoots) {\n"
               "  $full = [System.IO.Path]::GetFullPath($backupRoot)\n"
               "  if (-not (Test-Path -LiteralPath $full -PathType Container)) { throw 'Backup "
               "directory does not exist' }\n"
               "  $backupGuid = Get-SakVolumeGuid $full\n"
               "  foreach ($root in $blockedRoots) {\n"
               "    if (-not $root) { continue }\n"
               "    if ($full.StartsWith($root, [System.StringComparison]::OrdinalIgnoreCase)) { "
               "throw 'Backup directory must be outside affected volumes' }\n"
               "    if ($backupGuid -eq (Get-SakVolumeGuid $root)) { throw 'Backup directory must "
               "be outside affected volumes' }\n"
               "  }\n"
               "  return $full\n"
               "}\n"
               "function Assert-SakManifestMatch($expected, $actual) {\n"
               "  $diff = @(Compare-Object -ReferenceObject $expected -DifferenceObject $actual "
               "-Property "
               "RelativePath,Length,Hash)\n"
               "  if ($diff.Count -gt 0) { $diff | Format-Table | Out-String | Write-Output; throw "
               "'Restored file manifest differs from backup' }\n"
               "}\n");
}

// Invoke-SakDiskPart: runs diskpart /s on a script written new and held read-only (security brief
// 4a), and fails on a failure marker in its output as well as on its exit code.
QString diskPartInvokeFunctionScript() {
    return QStringLiteral(
        "function Invoke-SakDiskPart([string[]]$lines) {\n"
        "  $scriptPath = Join-Path $env:TEMP ('sak-diskpart-{0}.txt' -f "
        "[guid]::NewGuid().ToString('N'))\n"
        // Security brief 4a: written new and held read-only until diskpart is done (it
        // reads with _wfopen, which shares writing, so it opens through the hold), so
        // nobody can change it before diskpart runs it. /s, not stdin: /s stops at the
        // first failed command, interactive input does not.
        "  $scriptHold = $null\n"
        "  try {\n"
        "    $scriptHold = [Sak.SafeFiles]::WriteHeldReadOnly($scriptPath, "
        "[System.Text.Encoding]::ASCII.GetBytes((($lines | ForEach-Object { $_ }) -join "
        "\"`r`n\") + \"`r`n\"))\n"
        // 2>&1 under $ErrorActionPreference='Stop' would turn any stderr line into a
        // terminating error before the markers below can be inspected, so the preference is
        // relaxed for the capture only and restored immediately.
        "    $oldPreference = $ErrorActionPreference\n"
        "    $ErrorActionPreference = 'Continue'\n"
        "    try { $output = (& diskpart.exe /s $scriptPath 2>&1 | Out-String); $code = "
        "[int]$LASTEXITCODE } finally { $ErrorActionPreference = $oldPreference }\n"
        "    Write-Output $output\n"
        "    if ($code -ne 0) { exit $code }\n"
        "    if ([string]::IsNullOrWhiteSpace($output)) { throw 'DiskPart produced no "
        "output; the "
        "script was not executed' }\n"
        "    if ($output -match 'DiskPart has encountered an error|Virtual Disk Service "
        "error|"
        "Access is denied|There is no (disk|volume|partition) selected|is not valid|"
        "DiskPart failed|could not complete the operation|write protected|not convertible|"
        "not enough usable space|The operation is not supported') { throw ('DiskPart "
        "reported a "
        "failure despite exit code 0: {0}' -f $output.Trim()) }\n"
        "  }\n"
        "  finally { if ($scriptHold) { $scriptHold.Dispose() }; Remove-SakTemporaryPath "
        "$scriptPath }\n"
        "}\n");
}

// diskpart.exe commonly exits 0 even when an individual script command failed, printing a
// hard-failure marker to stdout instead. The exit code alone is therefore not proof of success:
// the output is captured, echoed for the operation log, and scanned for failure markers, and an
// empty output (diskpart never ran the script) is failure too. Success is then established
// POSITIVELY -- and language-independently -- by Assert-SakDiskPartVolume below, which proves
// the recreated volume actually exists at the expected size before the restore continues.
QString diskPartRunnerScript() {
    return temporaryPathCleanupFunctionScript() +
           QStringLiteral(
               "function Get-SakOptionalVolumeByDriveLetter([string]$DriveLetter) {\n"
               "  try { return Get-Volume -DriveLetter $DriveLetter -ErrorAction Stop }\n"
               "  catch {\n"
               "    if (\"$($_.FullyQualifiedErrorId)\" -like 'CmdletizationQuery_NotFound*') {\n"
               "      return $null\n"
               "    }\n"
               "    throw\n"
               "  }\n"
               "}\n") +
           diskPartInvokeFunctionScript() +
           QStringLiteral(
               "function Get-SakManifestBytes($manifest) {\n"
               "  $sum = ($manifest | Measure-Object -Property Length -Sum).Sum\n"
               "  if ($null -eq $sum) { return [uint64]0 }\n"
               "  return [uint64]$sum\n"
               "}\n"
               "function Assert-SakDiskPartVolume([string]$driveLetter, [uint64]$minimumBytes) {\n"
               "  Update-HostStorageCache -ErrorAction Stop\n"
               "  $volume = $null\n"
               "  for ($attempt = 0; $attempt -lt 20 -and $null -eq $volume; $attempt++) {\n"
               "    $volume = Get-SakOptionalVolumeByDriveLetter $driveLetter\n"
               "    if ($null -eq $volume) { Start-Sleep -Milliseconds 500 }\n"
               "  }\n"
               "  if ($null -eq $volume) { throw ('DiskPart did not leave a usable volume on {0}; "
               "the "
               "recreate failed' -f $driveLetter) }\n"
               // The recreate size comes from a payload-declared byte count, so prove the new
               // volume can actually hold the backup before the restore is attempted. This catches
               // an undersized recreate (e.g. a wrapped size collapsing to the 1 MiB floor)
               // immediately instead of part-way through the robocopy that would otherwise surface
               // it.
               "  if ([uint64]$volume.Size -lt $minimumBytes) { throw ('Recreated volume {0} is "
               "{1} "
               "bytes, smaller than the {2} bytes of backed-up data it must hold' -f $driveLetter, "
               "$volume.Size, $minimumBytes) }\n"
               "}\n");
}

// Raw-device classification is ONE authority (sak::isWindowsRawDevicePath /
// sak::rawDevicePhysicalDriveNumber) shared with the plan-time validator and the raw I/O
// layer. The builder previously matched only \\.\ while the validator also accepted the
// equivalent \\?\ spellings, so a validator-approved \\?\PhysicalDriveN target was emitted
// as a plain file write with no take-offline / IsBoot re-check.
bool isRawDevicePath(const QString& path) {
    return isWindowsRawDevicePath(path);
}

bool isPhysicalDrivePath(const QString& path) {
    return rawDevicePhysicalDriveNumber(path).has_value();
}

// The emitted PowerShell recognizes a raw device only by the \\.\ prefix: that is what makes
// Get-SakPhysicalDriveNumber resolve the disk (so Assert-SakRawWriteTarget takes it offline and
// re-checks IsBoot/IsSystem at run time) and what makes Open-SakWrite open the target with
// device rather than file (FileMode::Create) semantics. Rewrite an equivalent \\?\ device
// spelling to its \\.\ form before it reaches the script so those guards cannot be skipped by
// spelling the target differently. A non-device path -- including an extended-length
// \\?\C:\dir\x.img image file -- is left exactly as supplied.
QString canonicalCloneTransferPath(const QString& path) {
    const QString canonical = canonicalRawDevicePath(path);
    return canonical.isEmpty() ? path : canonical;
}

bool isSupportedAllocationUnitSize(uint64_t value) {
    return value == kAllocationUnitDefaultBytes || value == kAllocationUnit512Bytes ||
           value == kAllocationUnit1KbBytes || value == kAllocationUnit2KbBytes ||
           value == kAllocationUnit4KbBytes || value == kAllocationUnit8KbBytes ||
           value == kAllocationUnit16KbBytes || value == kAllocationUnit32KbBytes ||
           value == kAllocationUnit64KbBytes;
}

bool isSupportedGptCreateType(const QString& value) {
    return value.isEmpty() ||
           QStringList{
               QStringLiteral("{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}"),
               QStringLiteral("{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"),
               QStringLiteral("{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}"),
           }
               .contains(value.toUpper());
}

bool isSupportedMbrCreateType(const QString& value) {
    return value.isEmpty() ||
           QStringList{QStringLiteral("IFS"), QStringLiteral("FAT32")}.contains(value.toUpper());
}

bool hasMixedCreatePartitionTypes(const PartitionOperation& operation) {
    return !payloadString(operation, QStringLiteral("gpt_type")).trimmed().isEmpty() &&
           !payloadString(operation, QStringLiteral("mbr_type")).trimmed().isEmpty();
}

bool createTypeMatchesFileSystem(const PartitionOperation& operation, const QString& fs) {
    const QString gptType =
        payloadString(operation, QStringLiteral("gpt_type")).trimmed().toUpper();
    const QString mbrType =
        payloadString(operation, QStringLiteral("mbr_type")).trimmed().toUpper();
    if (gptType == QStringLiteral("{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}") ||
        mbrType == QStringLiteral("FAT32")) {
        return fs.compare(QStringLiteral("FAT32"), Qt::CaseInsensitive) == 0;
    }
    if (gptType == QStringLiteral("{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}") ||
        mbrType == QStringLiteral("IFS")) {
        return fs.compare(QStringLiteral("NTFS"), Qt::CaseInsensitive) == 0;
    }
    return true;
}

bool createFitsSelectedRegion(const PartitionOperation& operation, uint64_t size) {
    const uint64_t relativeOffset = payloadUInt64(operation,
                                                  QStringLiteral("relative_offset_bytes"));
    return operation.target.size_bytes == 0 ||
           (relativeOffset <= operation.target.size_bytes &&
            size <= operation.target.size_bytes - relativeOffset);
}

QString allocationUnitArg(const PartitionOperation& operation) {
    const uint64_t value = payloadUInt64(operation, QStringLiteral("allocation_unit_bytes"));
    return value == kAllocationUnitDefaultBytes
               ? QString()
               : QStringLiteral(" -AllocationUnitSize %1").arg(uintArg(value));
}

QString createOffsetArg(const PartitionOperation& operation) {
    const uint64_t relativeOffset = payloadUInt64(operation,
                                                  QStringLiteral("relative_offset_bytes"));
    const uint64_t selectedOffset = operation.target.offset_bytes + relativeOffset;
    return selectedOffset == 0 ? QString()
                               : QStringLiteral(" -Offset %1").arg(uintArg(selectedOffset));
}

QString partitionTypeArg(const PartitionOperation& operation) {
    const QString gptType = payloadString(operation, QStringLiteral("gpt_type")).trimmed();
    if (!gptType.isEmpty()) {
        return QStringLiteral(" -GptType %1").arg(PartitionScriptBuilder::quotePowerShell(gptType));
    }
    const QString mbrType =
        payloadString(operation, QStringLiteral("mbr_type")).trimmed().toUpper();
    return mbrType.isEmpty() ? QString() : QStringLiteral(" -MbrType %1").arg(mbrType);
}

struct CloneTransferSpec {
    QString source;
    QString target;
    uint64_t source_size{0};
    uint64_t target_size{0};
    QString verify_mode;
    uint64_t source_offset{0};
    uint64_t target_offset{0};
};

CloneTransferSpec cloneTransferSpec(const PartitionOperation& operation) {
    CloneTransferSpec spec;
    spec.source =
        canonicalCloneTransferPath(payloadString(operation, QStringLiteral("source_path")));
    spec.target =
        canonicalCloneTransferPath(payloadString(operation, QStringLiteral("target_path")));
    spec.source_size = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    spec.target_size = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    spec.verify_mode = payloadString(operation, QStringLiteral("verify_mode"));
    spec.source_offset = payloadUInt64(operation, QStringLiteral("source_offset_bytes"));
    spec.target_offset = payloadUInt64(operation, QStringLiteral("target_offset_bytes"));
    return spec;
}

bool missingClonePaths(const CloneTransferSpec& spec) {
    return spec.source.isEmpty() || spec.target.isEmpty();
}

bool createImageTargetsRawDevice(const PartitionOperation& operation,
                                 const CloneTransferSpec& spec) {
    return operation.type == PartitionOperationType::CreateImage && isRawDevicePath(spec.target);
}

bool restoreImageMissingConfirmation(const PartitionOperation& operation) {
    return operation.type == PartitionOperationType::RestoreImage &&
           !payloadBool(operation, QStringLiteral("target_wipe_confirmed"));
}

bool restoreImageMissingSizes(const PartitionOperation& operation, const CloneTransferSpec& spec) {
    const bool missingSizes = spec.source_size == 0 || spec.target_size == 0;
    return operation.type == PartitionOperationType::RestoreImage && missingSizes;
}

bool restoreMissingPhysicalTarget(const PartitionOperation& operation,
                                  const CloneTransferSpec& spec) {
    return operation.type == PartitionOperationType::RestoreImage &&
           !isPhysicalDrivePath(spec.target);
}

bool cloneTargetTooSmall(const CloneTransferSpec& spec) {
    if (spec.source_size == 0 || spec.target_size == 0) {
        return false;
    }
    return spec.source_size > spec.target_size;
}

QString createImageSourceRangeError(const PartitionTarget& target,
                                    const CloneTransferSpec& spec,
                                    bool offline) {
    const uint64_t size = target.kind == PartitionTargetKind::Disk ? target.disk_size_bytes
                                                                   : target.size_bytes;
    const uint64_t expected_offset =
        offline && target.kind != PartitionTargetKind::Disk ? target.offset_bytes : 0;
    if (size == 0 || spec.source_size != size || spec.source_offset != expected_offset) {
        return QStringLiteral(
            "Create Image requires the complete pinned source size and selected capture offset");
    }
    if (expected_offset > target.disk_size_bytes ||
        size > target.disk_size_bytes - expected_offset) {
        return QStringLiteral("Create Image selected source range exceeds the pinned disk");
    }
    return {};
}

QString createImageSourceIdentityError(const PartitionTarget& target,
                                       const CloneTransferSpec& spec,
                                       bool offline) {
    if (target.disk_unique_id.trimmed().isEmpty() || target.disk_size_bytes == 0) {
        return QStringLiteral("Create Image source disk identity was not pinned");
    }
    const bool partition = target.kind == PartitionTargetKind::Partition ||
                           target.kind == PartitionTargetKind::Volume;
    if (target.kind != PartitionTargetKind::Disk &&
        (!partition || target.partition_number.value() == 0)) {
        return QStringLiteral("Create Image source must match the selected volume");
    }
    return createImageSourceRangeError(target, spec, offline);
}

QString createImageVolumeGuidPath(QString guid) {
    // Inventory supplies a root path; opening the volume requires its bare device spelling.
    if (guid.endsWith(QLatin1Char('\\'))) {
        guid.chop(1);
    }
    return canonicalRawDevicePath(guid);
}

QString createImageVolumeSourceError(const PartitionTarget& target, const CloneTransferSpec& spec) {
    const bool partition = target.kind == PartitionTargetKind::Partition ||
                           target.kind == PartitionTargetKind::Volume;
    if (!partition || isPhysicalDrivePath(spec.source) || target.partition_number.value() == 0) {
        return QStringLiteral("Create Image source must match the selected volume");
    }
    const QString letter_path = QStringLiteral("\\\\.\\%1:").arg(target.drive_letter.toUpper());
    const QString guid_path = createImageVolumeGuidPath(target.volume_guid);
    if ((!PartitionScriptBuilder::isValidDriveLetter(target.drive_letter) ||
         spec.source.compare(letter_path, Qt::CaseInsensitive) != 0) &&
        (guid_path.isEmpty() || spec.source.compare(guid_path, Qt::CaseInsensitive) != 0)) {
        return QStringLiteral("Create Image source must match the selected volume");
    }
    return {};
}

QString createImageSourceSpecError(const PartitionOperation& operation,
                                   const CloneTransferSpec& spec) {
    if (operation.type != PartitionOperationType::CreateImage) {
        return {};
    }
    if (spec.verify_mode != QStringLiteral("Full")) {
        return QStringLiteral("Create Image requires Full verification");
    }
    if (!isRawDevicePath(spec.source)) {
        return {};
    }
    const QString mode = payloadString(operation, QStringLiteral("source_capture_mode"));
    if (!QStringList{QStringLiteral("LockedVolumes"), QStringLiteral("OfflineDisk")}.contains(
            mode)) {
        return QStringLiteral(
            "Create Image requires an explicit LockedVolumes or OfflineDisk mode");
    }
    const bool offline = mode == QStringLiteral("OfflineDisk");
    const auto& target = operation.target;
    if (const QString blocker = createImageSourceIdentityError(target, spec, offline);
        !blocker.isEmpty()) {
        return blocker;
    }
    if (target.kind == PartitionTargetKind::Disk || offline) {
        const auto disk = rawDevicePhysicalDriveNumber(spec.source);
        return disk && *disk == target.disk_number.value()
                   ? QString()
                   : QStringLiteral("Create Image source must match the selected disk");
    }
    return createImageVolumeSourceError(target, spec);
}

// A partition clone writes raw bytes at an explicit target offset. A zero offset seeks the
// target device to sector 0 and lays the source over the target disk's partition table instead
// of the intended region, and an unknown source size makes the copied byte count come from the
// source stream at run time instead of the size the safety validator approved. Both fail closed
// here as well as in the validator, so neither entry point can dispatch the write alone.
QString clonePartitionSpecError(const PartitionOperation& operation,
                                const CloneTransferSpec& spec) {
    if (operation.type != PartitionOperationType::ClonePartition) {
        return {};
    }
    if (spec.source_size == 0) {
        return QStringLiteral("Partition clone requires a known source size");
    }
    if (isPhysicalDrivePath(spec.target) && spec.target_offset == 0) {
        return QStringLiteral(
            "Partition clone to a physical disk requires a non-zero target offset");
    }
    return {};
}

QString validateCloneOrImageScript(const PartitionOperation& operation,
                                   const CloneTransferSpec& spec) {
    if (missingClonePaths(spec)) {
        return QStringLiteral("Clone/image operation requires source_path and target_path");
    }
    if (createImageTargetsRawDevice(operation, spec)) {
        return QStringLiteral("Create Image destination must be a file path");
    }
    if (restoreImageMissingConfirmation(operation)) {
        return QStringLiteral("Restore Image requires target overwrite confirmation");
    }
    if (restoreImageMissingSizes(operation, spec)) {
        return QStringLiteral("Restore Image requires known image and target sizes");
    }
    if (restoreMissingPhysicalTarget(operation, spec)) {
        return QStringLiteral("Restore Image and OS migration require a physical target disk");
    }
    if (cloneTargetTooSmall(spec)) {
        return QStringLiteral("Target is smaller than source");
    }
    if (const QString blocker = createImageSourceSpecError(operation, spec); !blocker.isEmpty()) {
        return blocker;
    }
    if (const QString blocker = clonePartitionSpecError(operation, spec); !blocker.isEmpty()) {
        return blocker;
    }
    return {};
}

struct CreateScriptSpec {
    uint64_t size{0};
    QString file_system;
    QString label;
    QString drive_letter;
    QString full_format_arg;
    uint64_t allocation_unit{0};
    QString gpt_type;
    QString mbr_type;
};

// The safety validator approves operation.target: a specific disk, partition and volume.
// Volume-scoped builders then read a drive_letter out of the operation PAYLOAD, which is
// caller-supplied and was never bound to what validation approved. A payload naming a
// different volume was therefore formatted, relabeled or converted while validation had
// approved another one -- the validator and the builder disagreed about the target.
//
// A payload letter may restate the validated target; it may never redirect to a different
// volume. On mismatch this returns an empty letter, which every caller's existing
// isValidDriveLetter guard turns into an invalid script, so the operation fails closed
// rather than running against an unvalidated volume.
//
// Note this is deliberately NOT used by createScriptSpec below: there the letter is the one
// to ASSIGN to a newly created partition, which by definition has no existing volume to
// match against.
QString validatedDriveLetter(const PartitionOperation& operation) {
    const QString target = operation.target.drive_letter.left(1).toUpper();
    const QString payloadRaw = payloadString(operation, QStringLiteral("drive_letter"));
    const QString payload = payloadRaw.left(1).toUpper();
    // A multi-character payload ("EF") is malformed; refuse rather than silently truncate it to its
    // first letter and act on that (possibly different) volume. Checked first so it holds whether
    // or not there is a target letter to bind against.
    if (payloadRaw.trimmed().size() > 1) {
        return {};
    }
    if (target.isEmpty()) {
        // No target VOLUME letter to bind against. This is a disk-level operation (e.g.
        // dynamic-to-basic convert, whose target is a whole disk): the payload letter names the
        // volume to preserve within the already-confirmed disk and is the sole authority, still
        // format-gated by the caller's isValidDriveLetter. It cannot OVERRIDE a partition letter
        // here because there is none, so the arbitrary-volume-override hazard does not arise.
        return payload;
    }
    if (payload.isEmpty()) {
        return target;
    }
    if (payload != target) {
        return {};
    }
    return payload;
}

CreateScriptSpec createScriptSpec(const PartitionOperation& operation) {
    CreateScriptSpec spec;
    spec.size = payloadUInt64(operation, QStringLiteral("size_bytes"));
    spec.file_system =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("NTFS"));
    spec.label = payloadString(operation, QStringLiteral("label"), QStringLiteral("Data"));
    spec.drive_letter = payloadString(operation, QStringLiteral("drive_letter")).left(1).toUpper();
    spec.full_format_arg = payloadBool(operation, QStringLiteral("full_format"))
                               ? QStringLiteral(" -Full")
                               : QString();
    spec.allocation_unit = payloadUInt64(operation, QStringLiteral("allocation_unit_bytes"));
    spec.gpt_type = payloadString(operation, QStringLiteral("gpt_type")).trimmed();
    spec.mbr_type = payloadString(operation, QStringLiteral("mbr_type")).trimmed();
    return spec;
}

// Create makes a partition with a Windows file system only; a bundled tool's file system is made
// by Formatting it afterwards (PartitionFileSystemRegistry::createFileSystemBlocker).
QString validateCreateFileSystemSupport(const CreateScriptSpec& spec) {
    if (const QString blocker =
            PartitionFileSystemRegistry::createFileSystemBlocker(spec.file_system);
        !blocker.isEmpty()) {
        return blocker;
    }
    if (!PartitionScriptBuilder::isSupportedFileSystem(spec.file_system)) {
        return QStringLiteral("Unsupported file system");
    }
    if (!isSupportedAllocationUnitSize(spec.allocation_unit)) {
        return QStringLiteral("Unsupported allocation unit size");
    }
    return {};
}

QString validateCreatePartitionType(const PartitionOperation& operation,
                                    const CreateScriptSpec& spec) {
    if (hasMixedCreatePartitionTypes(operation)) {
        return QStringLiteral("Create requires either gpt_type or mbr_type, not both");
    }
    if (!isSupportedGptCreateType(spec.gpt_type) || !isSupportedMbrCreateType(spec.mbr_type)) {
        return QStringLiteral("Unsupported create partition type");
    }
    if (!createTypeMatchesFileSystem(operation, spec.file_system)) {
        return QStringLiteral("Selected partition type is incompatible with file system");
    }
    return {};
}

QString validateCreateScriptSpec(const PartitionOperation& operation,
                                 const CreateScriptSpec& spec) {
    if (spec.size == 0) {
        return QStringLiteral("Create requires size_bytes");
    }
    if (const QString blocker = validateCreateFileSystemSupport(spec); !blocker.isEmpty()) {
        return blocker;
    }
    if (const QString blocker = validateCreatePartitionType(operation, spec); !blocker.isEmpty()) {
        return blocker;
    }
    if (!createFitsSelectedRegion(operation, spec.size)) {
        return QStringLiteral("Create size and offset must fit selected unallocated region");
    }
    return {};
}

QString cloneTransferPreludeScript(const CloneTransferSpec& spec) {
    return QStringLiteral(
               "$src = %1\n"
               "$dst = %2\n"
               "$expectedBytes = [uint64]%3\n"
               "$targetBytes = [uint64]%4\n"
               "$sourceOffset = [uint64]%5\n"
               "$targetOffset = [uint64]%6\n"
               "$verifyMode = %7\n"
               "$bufferBytes = %8\n"
               "if ($targetBytes -gt 0 -and $expectedBytes -gt $targetBytes) { throw 'Target is "
               "smaller than source' }\n")
        .arg(PartitionScriptBuilder::quotePowerShell(QDir::toNativeSeparators(spec.source)),
             PartitionScriptBuilder::quotePowerShell(QDir::toNativeSeparators(spec.target)),
             uintArg(spec.source_size),
             uintArg(spec.target_size),
             uintArg(spec.source_offset),
             uintArg(spec.target_offset),
             PartitionScriptBuilder::quotePowerShell(spec.verify_mode),
             uintArg(kCloneIoBufferBytes));
}

QString cloneTransferOpenFunctionsScript() {
    return QStringLiteral(
        "function Open-SakRead([string]$p) { return [System.IO.File]::Open($p, "
        "[System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, "
        "[System.IO.FileShare]::Read) }\n"
        "function Open-SakVerifyRead([string]$p) { return New-Object Sak.MediaReadStream "
        "-ArgumentList $p, $p.StartsWith('\\\\.\\') }\n"
        "function Open-SakWrite([string]$p) { if ($p.StartsWith('\\\\.\\')) { return "
        "[System.IO.File]::Open($p, [System.IO.FileMode]::Open, "
        "[System.IO.FileAccess]::Write, [System.IO.FileShare]::None) }; "
        // Security brief 4b B6: the chosen folder is held without following a link, an ordinary
        // file already at the name is replaced by name, and a link there refuses.
        "$script:sakImageTargetFolder = [Sak.SafeFiles]::HoldDirectory("
        "[System.IO.Path]::GetDirectoryName([System.IO.Path]::GetFullPath($p))); return "
        "[Sak.SafeFiles]::CreateReplacing($p) }\n"
        "function Read-SakExact($stream, [int]$count) { $buf = New-Object byte[] $count; "
        "$off = 0; while ($off -lt $count) { $read = $stream.Read($buf, $off, $count - "
        "$off); if ($read -le 0) { throw 'Unexpected end of stream during verification' }; "
        "$off += $read }; return ,$buf }\n"
        "function Copy-SakBytes($from, $to, [uint64]$bytes) { if ($bytes -eq 0) { "
        "throw 'Clone source size could not be established; aborting before writing target' }; "
        "$buf = New-Object byte[] $bufferBytes; "
        "$left = $bytes; while ($left -gt 0) { $take = "
        "[int][Math]::Min([uint64]$bufferBytes, $left); $read = $from.Read($buf, 0, $take); "
        "if ($read -le 0) { throw 'Source ended before expected byte count' }; "
        "$to.Write($buf, 0, $read); $left -= [uint64]$read } }\n");
}

// Sak.MediaReadStream (sak_script_types.dll) is what the clone and image verification reads the
// target through. A FileStream on an image file the copy has just written is answered from
// Windows' file cache, which proves what was written and not what the drive holds; this one opens
// the target with FILE_FLAG_NO_BUFFERING. Sak.CloneByteComparer reports the first mismatch exactly.
QString cloneTransferVerificationFunctionsScript() {
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(
               "function Assert-SakFullCopy($from, $to, [uint64]$bytes, [uint64]$sourceStart, "
               "[uint64]$targetStart) { $left = $bytes; $pos = [uint64]0; $from.Position = "
               "[int64]$sourceStart; $to.Position = [int64]$targetStart; while ($left -gt 0) { "
               "$take = [int][Math]::Min([uint64]$bufferBytes, $left); $a = Read-SakExact $from "
               "$take; $b = Read-SakExact $to $take; $mismatch = "
               "[Sak.CloneByteComparer]::FirstMismatch($a, $b, $take); if ($mismatch -ge 0) { "
               "throw \"Full verification mismatch at byte $($pos + [uint64]$mismatch)\" }; "
               "$pos += [uint64]$take; $left -= [uint64]$take } }\n"
               "function Assert-SakSampleCopy($from, $to, [uint64]$bytes, [uint64]$sourceStart, "
               "[uint64]$targetStart) { $sample = [int][Math]::Min([uint64]$bufferBytes, $bytes); "
               "$middle = [uint64]([Math]::Max([int64]0, [int64]($bytes / 2) - [int64]($sample / "
               "2))); $tail = [uint64]([Math]::Max([int64]0, [int64]$bytes - [int64]$sample)); "
               "foreach ($point in @([uint64]0, $middle, $tail) | Select-Object -Unique) { "
               "$from.Position = [int64]($sourceStart + $point); $to.Position = "
               "[int64]($targetStart + $point); $a = Read-SakExact $from $sample; $b = "
               "Read-SakExact $to $sample; $mismatch = "
               "[Sak.CloneByteComparer]::FirstMismatch($a, $b, $sample); if ($mismatch -ge 0) { "
               "throw \"Sample verification mismatch at byte $($point + [uint64]$mismatch)\" } "
               "} }\n");
}

// Windows does not allow a full format on a thin-provisioned disk, which is how it reports a
// virtual disk file, and says only "Not Supported". Say why, before anything has changed.
QString fullFormatAllowedScript(uint32_t disk_number, const QString& what) {
    return QStringLiteral(
               "if (\"$((Get-Disk -Number %1 -ErrorAction Stop).ProvisioningType)\" -eq 'Thin') { "
               "throw %2 }\n")
        .arg(disk_number)
        .arg(PartitionScriptBuilder::quotePowerShell(
            PartitionSafetyValidator::thinDiskFullFormatRefusal(what)));
}

QString cloneTransferRawTargetFunctionsScript(const PartitionOperation& operation) {
    return QStringLiteral(
               "$sakExpectedTargetUniqueId = %1\n"
               "$sakExpectedTargetSerial = %2\n"
               "$sakExpectedTargetSize = [uint64]%3\n"
               "function Get-SakPhysicalDriveNumber([string]$p) { if (-not "
               "$p.StartsWith('\\\\.\\PhysicalDrive', "
               "[System.StringComparison]::OrdinalIgnoreCase)) { "
               "return $null }; $suffix = "
               "$p.Substring('\\\\.\\PhysicalDrive'.Length); $n = -1; if (-not "
               "[int]::TryParse($suffix, [ref]$n)) { throw 'Invalid physical target disk path' }; "
               "return $n }\n"
               "function Assert-SakRawWriteTarget([string]$p) { $n = Get-SakPhysicalDriveNumber "
               "$p; if ($null -eq $n) { return $null }; $disk = Get-Disk -Number $n -ErrorAction "
               "Stop; if (-not $sakExpectedTargetUniqueId -or $sakExpectedTargetSize -eq 0) { "
               "throw 'Raw target disk identity was not pinned' }; "
               "$sakActualTargetUniqueId = \"$($disk.UniqueId)\".Trim(); "
               "$sakActualTargetSerial = \"$($disk.SerialNumber)\".Trim(); "
               "if (-not [string]::Equals($sakActualTargetUniqueId, $sakExpectedTargetUniqueId, "
               "[System.StringComparison]::OrdinalIgnoreCase) -or "
               "-not [string]::Equals($sakActualTargetSerial, $sakExpectedTargetSerial, "
               "[System.StringComparison]::Ordinal) -or [uint64]$disk.Size -ne "
               "$sakExpectedTargetSize) { throw 'Raw target disk identity mismatch' }; "
               "if ($disk.IsBoot -or $disk.IsSystem) { throw 'Target disk is current OS "
               "disk' }; if ($disk.IsReadOnly) { throw 'Target disk is read-only' }; if "
               "($disk.BusType -eq 'Spaces') { throw 'Storage Spaces target disks are blocked' }; "
               "Set-Disk -Number $n -IsOffline $true -ErrorAction Stop; $verify = "
               "Get-Disk -Number $n -ErrorAction Stop; if (-not $verify.IsOffline) { throw "
               "'Could not take target disk offline (locked/pagefile); aborting to avoid "
               "corrupting mounted volumes' }; return $n }\n"
               "function Restore-SakRawWriteTarget($n) { if ($null -ne $n) { Set-Disk -Number $n "
               "-IsOffline $false -ErrorAction Stop } }\n")
        .arg(PartitionScriptBuilder::quotePowerShell(
                 payloadString(operation, QStringLiteral("target_disk_unique_id")).trimmed()),
             PartitionScriptBuilder::quotePowerShell(
                 payloadString(operation, QStringLiteral("target_disk_serial_number")).trimmed()),
             uintArg(payloadUInt64(operation, QStringLiteral("target_disk_size_bytes"))));
}

QString cloneTransferCopyBodyScript() {
    return QStringLiteral(
        "if ($expectedBytes -eq 0) { $expectedBytes = [uint64]$in.Length "
        "- $sourceOffset }; [void]$in.Seek([int64]$sourceOffset, "
        "[System.IO.SeekOrigin]::Begin); $out = Open-SakWrite $dst; try { "
        "[void]$out.Seek([int64]$targetOffset, [System.IO.SeekOrigin]::Begin); "
        "Copy-SakBytes $in $out $expectedBytes; $out.Flush($true) } finally { $out.Dispose() }\n");
}

// The verification runs while the target disk is still held offline (inside the outer
// try that Restore-SakRawWriteTarget closes), so Windows cannot mount or modify the disk
// between the byte copy and the compare.
QString cloneTransferVerifyBodyScript() {
    return QStringLiteral(
        "if (-not [string]::IsNullOrWhiteSpace($verifyMode)) { if ($expectedBytes -eq 0) { "
        "throw 'Verification requires known source size' }; $dstVerify = Open-SakVerifyRead $dst; "
        "try { if ($verifyMode -like 'Full*') { "
        "Write-Output 'Running full clone verification'; Assert-SakFullCopy $in "
        "$dstVerify $expectedBytes $sourceOffset $targetOffset } else { Write-Output "
        "'Running sample clone verification'; Assert-SakSampleCopy $in $dstVerify "
        "$expectedBytes $sourceOffset $targetOffset } } finally { $dstVerify.Dispose(); "
        "} }\n");
}

QString cloneTransferExecutionScript(bool source_already_open, const QString& post_verification) {
    const QString open_source = source_already_open ? QString()
                                                    : QStringLiteral("$in = Open-SakRead $src\n");
    return open_source +
           QStringLiteral(
               "if ($expectedBytes -gt 0 -and $sourceOffset -eq 0 -and -not "
               "$src.StartsWith('\\\\.\\') -and [uint64]$in.Length -ne $expectedBytes) { "
               "$actualSourceBytes = [uint64]$in.Length; $in.Dispose(); throw \"Source image "
               "changed since it was queued (expected $expectedBytes bytes, found "
               "$actualSourceBytes); aborting before touching the "
               "target disk\" }\n"
               "try {\n"
               "$sakRawTargetDisk = Assert-SakRawWriteTarget $dst\n"
               "try {\n") +
           cloneTransferCopyBodyScript() + cloneTransferVerifyBodyScript() + post_verification +
           QStringLiteral(
               "}\nfinally { Restore-SakRawWriteTarget $sakRawTargetDisk }\n"
               "}\nfinally { $in.Dispose() }\n");
}

// Runtime authoritative guard for Create Image: the validator's textual
// destination checks (drive-letter / volume-GUID prefix) cannot resolve a
// junction, mount point, or directory symlink, so a redirected destination could
// still land on the source disk. This emitted PowerShell resolves the real volume
// identity of the destination (Get-SakVolumeGuid follows reparse points) and
// throws if it matches any volume on the source disk, before any device is opened.
QString createImageDestinationGuardScript(const QString& target,
                                          uint32_t sourceDiskNumber,
                                          bool overwriteConfirmed) {
    return sakVolumeGuidFunctionScript() + optionalDiskPartitionsFunctionScript() +
           optionalPartitionVolumeFunctionScript() +
           QStringLiteral(
               "$imgDest = %1\n"
               "$srcDiskNumber = %2\n"
               "$allowOverwrite = %3\n"
               "$imgAlreadyExists = $false\n"
               "try { $imgAlreadyExists = [System.IO.File]::Exists($imgDest) } catch { throw "
               "('Create Image cannot stat the destination file {0}: {1}' -f $imgDest, "
               "$_.Exception.Message) }\n"
               "if ($imgAlreadyExists -and -not $allowOverwrite) { throw ('Create Image "
               "destination file {0} already exists; pass overwrite_confirmed to replace it' "
               "-f $imgDest) }\n"
               "$destGuid = $null\n"
               "try { $destGuid = (Get-SakVolumeGuid $imgDest).TrimEnd('\\') } catch "
               "{ throw ('Create Image cannot resolve the destination volume identity for {0}: "
               "{1}; refusing to proceed without the off-source-disk guard' -f $imgDest, "
               "$_.Exception.Message) }\n"
               "if (-not $destGuid) { throw ('Create Image destination volume identity for {0} "
               "resolved empty; refusing to proceed without the off-source-disk guard' -f "
               "$imgDest) }\n"
               "$srcPartitions = @(Get-SakOptionalDiskPartitions -DiskNumber $srcDiskNumber)\n"
               "$srcVolGuids = @($srcPartitions | ForEach-Object { "
               "$volume = Get-SakOptionalPartitionVolume $_; "
               "if ($volume -and $volume.UniqueId) { $volume.UniqueId.TrimEnd('\\') } })\n"
               "if ($srcVolGuids -contains $destGuid) { throw 'Create Image destination "
               "resolves onto the source disk; choose an off-disk destination' }\n")
               .arg(PartitionScriptBuilder::quotePowerShell(QDir::toNativeSeparators(target)),
                    QString::number(sourceDiskNumber),
                    overwriteConfirmed ? QStringLiteral("$true") : QStringLiteral("$false"));
}

// Runtime authoritative guard for Restore Image (symmetric to createImageDestinationGuardScript):
// reject a UNC/network source (which cannot be proven off the target disk -- a \\localhost\C$ or
// \\127.0.0.1\C$ alias could name the target volume), and resolve the source image file's real
// volume identity (Get-SakVolumeGuid follows reparse points) and throw if it maps onto the TARGET
// disk being restored, since restoring would overwrite the source mid-copy.
// Re-verify the approved image's CONTENT immediately before the copy. The queue guard pins the
// source SIZE, so a source that changed size is already caught -- but a same-size content swap
// between approval and execution was accepted, and that window is human-scale: it spans an
// approval dialog, an Apply, a UAC prompt and restore-point creation, i.e. minutes.
//
// A FULL SHA-256, deliberately, not an offset-sampled fingerprint. This gates a raw whole-disk
// overwrite, and a sampled digest is only probabilistic against an attacker who chooses the
// content and can read the sampling offsets out of this very script. The cost is a second read
// of the image at execution time; the program already pins bundled filesystem-tool binaries the
// same way (Invoke-SakFilesystemTool), so this is the established shape rather than a new one.
//
// Empty expected_sha256 means the queue did not pin a digest, which must FAIL rather than skip:
// a restore that silently drops its content check is exactly the gap being closed (M-B3-1 A).
QString restoreImageContentPinScript(const QString& source, const QString& expected_sha256) {
    return QStringLiteral(
               "$imgPin = %1\n"
               "$expectedImgHash = %2\n"
               "if (-not $expectedImgHash) { throw 'Restore Image was queued without a content "
               "fingerprint; refusing to restore without verifying the approved image' }\n"
               "$in = [System.IO.File]::Open($imgPin, [System.IO.FileMode]::Open, "
               "[System.IO.FileAccess]::Read, [System.IO.FileShare]::Read)\n"
               "$sakLockedPathBuffer = New-Object System.Text.StringBuilder 32768\n"
               "$sakLockedPathLength = [SakLockedFilePath]::GetFinalPathNameByHandle("
               "$in.SafeFileHandle.DangerousGetHandle(), $sakLockedPathBuffer, 32768, 0)\n"
               "if ($sakLockedPathLength -eq 0 -or $sakLockedPathLength -ge 32768) { "
               "$in.Dispose(); throw 'Restore Image could not resolve the locked source handle' "
               "}\n"
               "$imgLockedPath = $sakLockedPathBuffer.ToString()\n"
               "try { $sha256 = [System.Security.Cryptography.SHA256]::Create(); try { "
               "$actualImgHash = ([System.BitConverter]::ToString("
               "$sha256.ComputeHash($in))).Replace('-', '').ToLowerInvariant() } finally { "
               "$sha256.Dispose() } } catch { $in.Dispose(); throw }\n"
               "if ($actualImgHash -ne $expectedImgHash) { $in.Dispose(); throw ('Restore Image "
               "content changed "
               "since it was approved (expected {0}, found {1}); refusing to write an image the "
               "operator did not approve' -f $expectedImgHash, $actualImgHash) }\n"
               "$in.Position = 0\n"
               "Write-Output 'Restore Image content fingerprint verified'\n")
        .arg(PartitionScriptBuilder::quotePowerShell(QDir::toNativeSeparators(source)),
             PartitionScriptBuilder::quotePowerShell(expected_sha256.toLower()));
}

QString restoreImageSourceAdmissionScript(const QString& source) {
    return QStringLiteral(
               "$imgSrc = %1\n"
               "if ($imgSrc.StartsWith('\\\\?\\UNC\\', "
               "[System.StringComparison]::OrdinalIgnoreCase) -or "
               "($imgSrc.StartsWith('\\\\') -and -not $imgSrc.StartsWith('\\\\.\\') -and -not "
               "$imgSrc.StartsWith('\\\\?\\Volume{', "
               "[System.StringComparison]::OrdinalIgnoreCase))) { throw 'Restore Image source "
               "must be a local, resolvable path; UNC/network sources are not supported for raw "
               "restore' }\n")
        .arg(PartitionScriptBuilder::quotePowerShell(QDir::toNativeSeparators(source)));
}

QString restoreImageSourceGuardScript(uint32_t target_disk_number) {
    return sakVolumeGuidFunctionScript() + optionalDiskPartitionsFunctionScript() +
           optionalPartitionVolumeFunctionScript() +
           QStringLiteral(
               "$imgSrc = $imgLockedPath\n"
               "$tgtDiskNumber = %1\n"
               "try {\n"
               "$srcGuid = $null\n"
               "try { $srcGuid = (Get-SakVolumeGuid $imgSrc).TrimEnd('\\') } catch "
               "{ throw ('Restore Image cannot resolve the source volume identity for {0}: {1}; "
               "refusing to proceed without the off-target-disk guard' -f $imgSrc, "
               "$_.Exception.Message) }\n"
               "if (-not $srcGuid) { throw ('Restore Image source volume identity for {0} resolved "
               "empty; refusing to proceed without the off-target-disk guard' -f $imgSrc) }\n"
               "$tgtPartitions = @(Get-SakOptionalDiskPartitions -DiskNumber $tgtDiskNumber)\n"
               "$tgtVolGuids = @($tgtPartitions | ForEach-Object { "
               "$volume = Get-SakOptionalPartitionVolume $_; "
               "if ($volume -and $volume.UniqueId) { $volume.UniqueId.TrimEnd('\\') } })\n"
               "if ($tgtVolGuids -contains $srcGuid) { throw 'Restore Image source resides on the "
               "target disk; it would be overwritten mid-restore' }\n"
               "} catch { $in.Dispose(); throw }\n")
               .arg(target_disk_number);
}

QString imageVolumeLockNativeScript() {
    // Sak.ImageVolumeLock (sak_script_types.dll): FSCTL_LOCK_VOLUME flushes cached data and holds
    // the filesystem quiescent until its handle closes. A read-sharing physical-disk handle alone
    // does not stop NTFS writes.
    return PartitionScriptBuilder::scriptTypesLoaderScript() + QStringLiteral(R"PS(
function Open-SakImageVolumeLock([string]$Path) { return [Sak.ImageVolumeLock]::Acquire($Path) }
function Assert-SakImageDevice($Handle, [uint32]$PartitionNumber, [bool]$CheckPartition) {
    [Sak.ImageVolumeLock]::Verify($Handle, $sakImageSourceDisk, $PartitionNumber, $CheckPartition)
}
function Open-SakImageDiskControl([string]$Path) {
    return [Sak.ImageVolumeLock]::OpenDiskControl($Path, $sakImageSourceDisk)
}
function Get-SakImageDiskAttributes($Handle) {
    return [Sak.ImageVolumeLock]::ReadDiskAttributes($Handle)
}
function Open-SakImageLockedRead($Handle) {
    [Sak.ImageVolumeLock]::AllowExtendedRead($Handle)
    return [System.IO.FileStream]::new($Handle, [System.IO.FileAccess]::Read)
}
)PS");
}

QString imageSourceVolumePathScript() {
    // Get-Volume hides a volume locked by another process; fresh partition access paths
    // still identify it. Always acquire our own native lock on that primary identity.
    return QStringLiteral(R"PS(function Get-SakImageVolumePath($Partition) {
    $guidPrefix = '\\?\Volume{'
    $guidCharacters = 36
    $guids = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $hasPathHint = $false
    foreach ($path in @($Partition.AccessPaths)) {
        if ($null -eq $path -or ($path -is [string] -and $path.Length -eq 0)) { continue }
        if ($path -isnot [string]) { throw 'Create Image source access path is not a string' }
        $hasPathHint = $true
        if ($path -match '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$') {
            $parsed = [guid]::Empty
            if (-not [guid]::TryParse($path.Substring($guidPrefix.Length, $guidCharacters),
                [ref]$parsed)) {
                throw 'Create Image source volume GUID is invalid'
            }
            [void]$guids.Add($path.TrimEnd('\').ToLowerInvariant())
        }
    }
    if ($guids.Count -gt 1) { throw 'Create Image source volume identity is ambiguous' }
    if ($guids.Count -eq 1) { return @($guids)[0] }
    $drive = [string]$Partition.DriveLetter
    $noDrive = $drive.Length -eq 0 -or $drive -eq [string][char]0
    $type = ([string]$Partition.GptType).Trim().Trim('{}').ToLowerInvariant()
    $msr = $type -eq 'e3c9e316-0b5c-4db8-817d-f92df00215ae'
    if ($msr -and -not $hasPathHint -and $noDrive) { return '' }
    throw ('Create Image cannot resolve an exclusive source volume identity. ' +
        'The source may be locked, hidden, or use a filesystem Windows cannot mount; ' +
        'use explicit OfflineDisk capture only after taking the source offline.')
}
function Assert-SakImagePartitionCount($Disk, [int]$Actual) {
    $count = $Disk.NumberOfPartitions
    $integer = $count -is [int] -or $count -is [uint32] -or
        $count -is [long] -or $count -is [uint64]
    if (-not $integer -or $count -lt 0 -or [uint64]$count -ne [uint64]$Actual) {
        throw 'Create Image source partition count is unknown or disagrees with enumeration'
    }
}
)PS");
}

QString imageSourceLayoutScript() {
    return imageSourceVolumePathScript() + QStringLiteral(R"PS(
function Get-SakImageSourceLayout([bool]$ResolveVolumes) {
    if (-not $PSBoundParameters.ContainsKey('ResolveVolumes')) {
        throw 'Create Image source layout query requires an explicit volume-resolution phase'
    }
    $parts = @(Get-SakOptionalDiskPartitions -DiskNumber $sakImageSourceDisk)
    $disk = Get-Disk -Number $sakImageSourceDisk -ErrorAction Stop
    Assert-SakImagePartitionCount $disk $parts.Count
    if ($sakImageSourcePartition -ne 0) {
        $parts = @($parts | Where-Object { $_.PartitionNumber -eq $sakImageSourcePartition })
        if ($parts.Count -ne 1) { throw 'Create Image selected source partition is absent or ambiguous' }
    }
    $numbers = [System.Collections.Generic.HashSet[uint32]]::new()
    $volumes = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($part in ($parts | Sort-Object PartitionNumber)) {
        if ($null -eq $part.DiskNumber -or $part.DiskNumber -ne $sakImageSourceDisk -or
            $null -eq $part.PartitionNumber -or $part.PartitionNumber -le 0 -or
            -not $numbers.Add([uint32]$part.PartitionNumber)) {
            throw 'Create Image source partition identity is incomplete or ambiguous'
        }
        if ($null -eq $part.Offset -or $null -eq $part.Size -or $part.Offset -lt 0 -or
            $part.Size -le 0 -or [uint64]$part.Offset -gt $sakImageSourceSize -or
            [uint64]$part.Size -gt ($sakImageSourceSize - [uint64]$part.Offset)) {
            throw 'Create Image source partition geometry is invalid'
        }
        $volumePath = ''
        if ($ResolveVolumes) {
            $volumePath = Get-SakImageVolumePath $part
            if ($volumePath -and -not $volumes.Add($volumePath)) {
                throw 'Create Image source volume identity repeats'
            }
        }
        [pscustomobject][ordered]@{ PartitionNumber = [uint32]$part.PartitionNumber
            Offset = [uint64]$part.Offset; Size = [uint64]$part.Size
            Guid = ([string]$part.Guid).Trim().Trim('{}').ToLowerInvariant()
            GptType = ([string]$part.GptType).Trim().Trim('{}').ToLowerInvariant()
            MbrType = ([string]$part.MbrType).ToLowerInvariant(); VolumePath = $volumePath }
    }
}
function Get-SakImageLayoutKey($Layout) {
    $identity = @($Layout | Select-Object PartitionNumber, Offset, Size, Guid, GptType, MbrType)
    return ConvertTo-Json -InputObject $identity -Depth 4 -Compress
}
function Close-SakImageSourceLocks($Resources) {
    for ($index = $Resources.Count - 1; $index -ge 0; $index--) {
        try { $Resources[$index].Dispose() }
        catch { Write-Output $_.Exception.Message }
    }
}
)PS");
}

QString imageSourceIdentityScript(const PartitionOperation& operation) {
    const auto& target = operation.target;
    const uint32_t partition =
        target.kind == PartitionTargetKind::Disk ? 0 : target.partition_number.value();
    QString partition_guard = partition == 0 ? QString() : requirePartitionIdentity(target);
    const QString mode = payloadString(operation, QStringLiteral("source_capture_mode"));
    if (partition != 0 && mode == QStringLiteral("OfflineDisk") && target.offset_bytes == 0) {
        partition_guard += QStringLiteral(
            "if ([uint64]$p.Offset -ne 0) { throw 'Partition identity mismatch (offset)' }\n");
    }
    return QStringLiteral(
               "$sakImageSourceDisk = [uint32]%1\n"
               "$sakImageSourcePartition = [uint32]%2\n"
               "$sakImageSourceSize = [uint64]%3\n"
               "$sakImageCaptureMode = %4\n"
               "$sakImageExpectedOffline = ($sakImageCaptureMode -eq 'OfflineDisk')\n"
               "$sakImageDiskPath = '\\\\.\\PhysicalDrive%1'\n"
               "function Assert-SakImageSourceIdentity {\n")
               .arg(target.disk_number.value())
               .arg(partition)
               .arg(uintArg(target.disk_size_bytes),
                    PartitionScriptBuilder::quotePowerShell(mode)) +
           requireDiskIdentity(target) + partition_guard + QStringLiteral(R"PS(
    if ($sakIdentityDisk.IsOffline -isnot [bool]) {
        throw 'Create Image source offline state is unknown'
    }
    if ($sakIdentityDisk.IsOffline -ne $sakImageExpectedOffline) {
        throw 'Create Image capture mode does not match the current source offline state'
    }
    if ($sakIdentityDisk.IsBoot -isnot [bool] -or $sakIdentityDisk.IsSystem -isnot [bool]) {
        throw 'Create Image source system identity is unknown'
    }
    if ($sakImageExpectedOffline -and ($sakIdentityDisk.IsBoot -or $sakIdentityDisk.IsSystem)) {
        throw 'Create Image OfflineDisk mode refuses the current OS source disk'
    }
}
function Assert-SakImageAttributeMode([uint64]$Attributes) {
    $offlineFlag = [uint64]1
    $offline = ($Attributes -band $offlineFlag) -ne 0
    if ($offline -ne $sakImageExpectedOffline) {
        throw 'Create Image native source offline state does not match the capture mode'
    }
}
)PS");
}

QString imageSourceAcquireScript(const PartitionOperation& operation) {
    return imageSourceIdentityScript(operation) + QStringLiteral(R"PS(
$sakImageResources = [System.Collections.Generic.List[System.IDisposable]]::new()
$sakImageLocks = @()
$sakImageFailure = $null
$sakImageCleanupErrors = @()
try {
    Assert-SakImageSourceIdentity
    $sakImageDiskHandle = Open-SakImageDiskControl $sakImageDiskPath
    $sakImageResources.Add($sakImageDiskHandle)
    $sakImageOriginalAttributes = Get-SakImageDiskAttributes $sakImageDiskHandle
    Assert-SakImageAttributeMode $sakImageOriginalAttributes
    $sakImageLayout = @(Get-SakImageSourceLayout -ResolveVolumes (-not $sakImageExpectedOffline))
    $sakImageLayoutKey = Get-SakImageLayoutKey $sakImageLayout
    foreach ($volume in $sakImageLayout) {
        if (-not $volume.VolumePath) { continue }
        $handle = Open-SakImageVolumeLock $volume.VolumePath
        $sakImageResources.Add($handle)
        Assert-SakImageDevice $handle $volume.PartitionNumber $true
        $sakImageLocks += [pscustomobject]@{ PartitionNumber = $volume.PartitionNumber; Handle = $handle }
    }
    Assert-SakImageSourceIdentity
    $sakImageLockedLayout = @(Get-SakImageSourceLayout -ResolveVolumes $false)
    $sakImageLockedLayoutKey = Get-SakImageLayoutKey $sakImageLockedLayout
    if ($sakImageLayoutKey -cne $sakImageLockedLayoutKey) {
        $sakImageDiagnosticLimit = 4096
        $beforeKey = $sakImageLayoutKey.Substring(0,
            [Math]::Min($sakImageDiagnosticLimit, $sakImageLayoutKey.Length))
        $afterKey = $sakImageLockedLayoutKey.Substring(0,
            [Math]::Min($sakImageDiagnosticLimit, $sakImageLockedLayoutKey.Length))
        throw (('Create Image source layout changed while acquiring volume locks. ' +
            'Layout keys (up to {0} characters each): Before ({1} characters): {2}; ' +
            'After ({3} characters): {4}') -f $sakImageDiagnosticLimit, $sakImageLayoutKey.Length,
            $beforeKey, $sakImageLockedLayoutKey.Length, $afterKey)
    }
    foreach ($held in $sakImageLocks) {
        Assert-SakImageDevice $held.Handle $held.PartitionNumber $true
    }
)PS");
}

QString imageSourceOpenScript() {
    return QStringLiteral(R"PS(
    $physicalRead = $sakImageSourcePartition -eq 0 -or $sakImageExpectedOffline
    if ($physicalRead) {
        $in = Open-SakRead $src
    } else {
        if ($sakImageLocks.Count -ne 1) { throw 'Create Image source volume could not be locked' }
        $in = Open-SakImageLockedRead $sakImageLocks[0].Handle
    }
    $sakImageResources.Add($in)
    Assert-SakImageDevice $in.SafeFileHandle $sakImageSourcePartition (-not $physicalRead)
    Assert-SakImageSourceIdentity
)PS");
}

QString imageSourcePostVerificationScript() {
    return QStringLiteral(R"PS(
    Assert-SakImageSourceIdentity
    Assert-SakImageDevice $sakImageDiskHandle 0 $false
    $sakImageFinalAttributes = Get-SakImageDiskAttributes $sakImageDiskHandle
    Assert-SakImageAttributeMode $sakImageFinalAttributes
    if ($sakImageFinalAttributes -ne $sakImageOriginalAttributes) {
        throw 'Create Image source disk attributes changed during capture'
    }
    $sakImageFinalLayout = @(Get-SakImageSourceLayout -ResolveVolumes $false)
    if ((Get-SakImageLayoutKey $sakImageFinalLayout) -cne $sakImageLayoutKey) {
        throw 'Create Image source partition identity changed during capture'
    }
    foreach ($held in $sakImageLocks) {
        Assert-SakImageDevice $held.Handle $held.PartitionNumber $true
    }
)PS");
}

QString imageSourceReleaseScript() {
    return QStringLiteral(R"PS(} catch { $sakImageFailure = $_ }
finally { $sakImageCleanupErrors = @(Close-SakImageSourceLocks $sakImageResources) }
if ($sakImageFailure) {
    if ($sakImageCleanupErrors.Count -gt 0) {
        throw ($sakImageFailure.Exception.Message + '; Source lock cleanup: ' +
            ($sakImageCleanupErrors -join '; '))
    }
    throw $sakImageFailure
}
if ($sakImageCleanupErrors.Count -gt 0) {
    throw ('Create Image source lock cleanup failed: ' + ($sakImageCleanupErrors -join '; '))
}
)PS");
}

bool isVolumeDevicePath(const QString& path) {
    static const QRegularExpression pattern(QStringLiteral("^\\\\\\\\\\.\\\\[A-Za-z]:$"));
    return pattern.match(path).hasMatch();
}

// A mounted volume opened with a plain read gives a live view, and stops before the partition
// ends: a file system does not expose the last sectors (NTFS keeps a boot sector copy there), so
// copying the partition's full size always ran out of source. Create Image already holds its
// volume still and reads it whole. This is that same lock, under its own type and words, so a copy
// that cannot have it stops rather than copying a volume that is changing.
QString partitionCopySourceScript() {
    // Sak.CopyVolumeLock (sak_script_types.dll) is ImageVolumeLock in Copy Partition's words.
    return imageVolumeLockNativeScript()
               .replace(QStringLiteral("Sak.ImageVolumeLock"), QStringLiteral("Sak.CopyVolumeLock"))
               .replace(QStringLiteral("Create Image"), QStringLiteral("Copy Partition")) +
           QStringLiteral(
               "$sakCopyLock = Open-SakImageVolumeLock $src\n"
               "$in = Open-SakImageLockedRead $sakCopyLock\n");
}

QString cloneTransferScript(const CloneTransferSpec& spec,
                            const PartitionOperation& operation,
                            bool source_already_open = false) {
    QString script = cloneTransferPreludeScript(spec) + cloneTransferOpenFunctionsScript() +
                     cloneTransferVerificationFunctionsScript() +
                     cloneTransferRawTargetFunctionsScript(operation);
    if (operation.type == PartitionOperationType::CreateImage && isRawDevicePath(spec.source)) {
        return script + imageVolumeLockNativeScript() + imageSourceLayoutScript() +
               imageSourceAcquireScript(operation) + imageSourceOpenScript() +
               cloneTransferExecutionScript(true, imageSourcePostVerificationScript()) +
               imageSourceReleaseScript();
    }
    if (operation.type == PartitionOperationType::ClonePartition &&
        isVolumeDevicePath(spec.source)) {
        return script + partitionCopySourceScript() + cloneTransferExecutionScript(true, QString());
    }
    return script + cloneTransferExecutionScript(source_already_open, QString());
}

struct PrimaryLogicalScriptPayload {
    QString target_layout;
    bool make_logical{false};
    uint64_t source_size{0};
    QString drive;
    QString file_system;
    QString label;
    QString backup_directory;
};

PrimaryLogicalScriptPayload primaryLogicalScriptPayload(const PartitionOperation& operation) {
    PrimaryLogicalScriptPayload payload;
    payload.target_layout =
        payloadString(operation, QStringLiteral("target_layout"), QStringLiteral("logical"))
            .trimmed()
            .toLower();
    payload.make_logical = payload.target_layout == QStringLiteral("logical");
    payload.source_size = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    payload.drive = validatedDriveLetter(operation).left(1).toUpper();
    payload.file_system =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("NTFS"))
            .trimmed()
            .toLower();
    payload.label = diskPartLabel(payloadString(
        operation,
        QStringLiteral("label"),
        payload.make_logical ? QStringLiteral("SAKLOGICAL") : QStringLiteral("SAKPRIMARY")));
    payload.backup_directory =
        payloadString(operation, QStringLiteral("backup_directory")).trimmed();
    return payload;
}

QString primaryLogicalPayloadError(const PrimaryLogicalScriptPayload& payload,
                                   const PartitionOperation& operation) {
    if (!payload.make_logical && payload.target_layout != QStringLiteral("primary")) {
        return QStringLiteral("Primary/logical conversion requires target_layout");
    }
    if (payload.source_size == 0 || !PartitionScriptBuilder::isValidDriveLetter(payload.drive)) {
        return QStringLiteral("Primary/logical conversion requires source size and drive letter");
    }
    if (!PartitionScriptBuilder::isSupportedFileSystem(payload.file_system)) {
        return QStringLiteral("Unsupported file system");
    }
    if (payload.backup_directory.isEmpty()) {
        return QStringLiteral("Primary/logical conversion requires backup_directory");
    }
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return QStringLiteral("Primary/logical conversion requires destructive confirmation");
    }
    return {};
}

struct MovePartitionScriptPayload {
    uint64_t target_offset{0};
    uint64_t target_size{0};
    QString drive;
    QString file_system;
    QString label;
    QString backup_directory;
};

MovePartitionScriptPayload movePartitionScriptPayload(const PartitionOperation& operation) {
    MovePartitionScriptPayload payload;
    payload.target_offset = payloadUInt64(operation, QStringLiteral("target_offset_bytes"));
    payload.target_size = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    payload.drive = validatedDriveLetter(operation).left(1).toUpper();
    // No "NTFS"/"Data" default on a destructive recreate: the validator validates the volume's LIVE
    // filesystem, so a silent NTFS default here would reformat a FAT32/exFAT volume to a filesystem
    // the approving authority never checked. Require the caller to state it -- an empty file_system
    // then fails movePartitionPayloadError's isSupportedFileSystem gate.
    payload.file_system =
        payloadString(operation, QStringLiteral("file_system")).trimmed().toUpper();
    payload.label = payloadString(operation, QStringLiteral("label"));
    payload.backup_directory =
        payloadString(operation, QStringLiteral("backup_directory")).trimmed();
    return payload;
}

QString movePartitionPayloadError(const MovePartitionScriptPayload& payload,
                                  const PartitionOperation& operation) {
    if (payload.target_offset == 0 || payload.target_size == 0) {
        return QStringLiteral("Move Partition requires target offset and size");
    }
    if (!PartitionScriptBuilder::isValidDriveLetter(payload.drive)) {
        return QStringLiteral("Move Partition requires a mounted drive letter");
    }
    if (!PartitionScriptBuilder::isSupportedFileSystem(payload.file_system)) {
        return QStringLiteral("Unsupported file system");
    }
    if (payload.backup_directory.isEmpty()) {
        return QStringLiteral("Move Partition requires backup_directory");
    }
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return QStringLiteral("Move Partition requires destructive confirmation");
    }
    return {};
}

}  // namespace

QString boundedProgramFunctionScript() {
    // A program that does not answer in time is stopped, and the caller decides what that means
    // for the drive or volume it asked about. Nothing here waits without a limit.
    return QStringLiteral(R"PS(
function Invoke-SakBoundedProgram {
  param([string]$Path, [string]$Arguments, [int]$Seconds, [scriptblock]$OnWait = $null, [int]$WaitSeconds = 5)
  $result = [pscustomobject]@{ Started = $false; Finished = $false; ExitCode = -1; StdOut = ''; StdErr = '' }
  if ([string]::IsNullOrEmpty($Path) -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $result }
  $start = New-Object System.Diagnostics.ProcessStartInfo
  $start.FileName = $Path
  $start.Arguments = $Arguments
  $start.UseShellExecute = $false
  $start.CreateNoWindow = $true
  $start.RedirectStandardOutput = $true
  $start.RedirectStandardError = $true
  $process = $null
  try {
    $process = [System.Diagnostics.Process]::Start($start)
    $result.Started = $true
    $out = $process.StandardOutput.ReadToEndAsync()
    $err = $process.StandardError.ReadToEndAsync()
    # A caller that watches for silence is told every few seconds that this is still waiting.
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    while (-not $process.WaitForExit($WaitSeconds * 1000)) {
      if ($clock.Elapsed.TotalSeconds -ge $Seconds) {
        $process.Kill()
        return $result
      }
      if ($null -ne $OnWait) { & $OnWait ([int]$clock.Elapsed.TotalSeconds) }
    }
    $process.WaitForExit()
    $result.Finished = $true
    $result.ExitCode = $process.ExitCode
    $result.StdOut = "$($out.Result)"
    $result.StdErr = "$($err.Result)"
    return $result
  } catch {
    return $result
  } finally {
    if ($null -ne $process) { $process.Dispose() }
  }
}
)PS");
}

QString driveRotationRateFunctionScript(const QString& tool_path) {
    // Bounded, because a drive behind a USB bridge can sit on a query while a person waits for
    // Apply. Anything but a rate is not a rate, and the caller then does not call it a hard disk.
    return boundedProgramFunctionScript() +
           QStringLiteral(R"PS(
$sakDriveToolPath = %1
function Get-SakRotationRateRpm {
  param([int]$DiskNumber, [scriptblock]$OnWait = $null)
  $run = Invoke-SakBoundedProgram -Path $sakDriveToolPath -Arguments "-i --json=c /dev/pd$DiskNumber" -Seconds %2 -OnWait $OnWait
  if (-not $run.Finished) { return 0 }
  try {
    $reported = ($run.StdOut | ConvertFrom-Json).rotation_rate
    if ($null -ne $reported -and [int]$reported -gt 0) { return [int]$reported }
    return 0
  } catch {
    return 0
  }
}
)PS")
               .arg(PartitionScriptBuilder::quotePowerShell(tool_path),
                    QString::number(kDriveQuerySeconds));
}

QString bundledDriveRotationRateFunctionScript() {
    // The trusted application directory only, as for the file-system writers: no CWD fallback.
    const QString appDir = QCoreApplication::applicationDirPath().trimmed();
    return driveRotationRateFunctionScript(
        appDir.isEmpty() ? QString()
                         : QDir::toNativeSeparators(QDir(appDir).filePath(
                               QStringLiteral("tools/smartmontools/smartctl.exe"))));
}

struct ExternalFileSystemToolScriptRequest {
    QString operation_name;
    QString preview;
    QStringList accepted_exit_codes;
    QString pre_tool_script;
    PartitionFileSystemToolCommand command;
};

namespace {

// Just before a resize, the partition is asked again what it holds, and the resize stops, with
// nothing changed, unless it is the file system the resize was queued for. A Resize queued from a
// scan that could not identify an ext4 partition reached Resize-Partition and cut the file system
// in half (operation proof, 2026-11-11); the queue refuses that now, and this is the check that
// does not depend on any scan.
QString windowsFileSystemCheckScript(const PartitionOperation& operation,
                                     const QString& queued_file_system) {
    return QStringLiteral(R"PS(
function Assert-SakWindowsFileSystem([uint32]$Disk, [uint32]$Number, [string]$Queued) {
  $found = ''
  $why = ''
  try {
    $found = [string](Get-Partition -DiskNumber $Disk -PartitionNumber $Number -ErrorAction Stop | Get-Volume -ErrorAction Stop).FileSystem
  } catch {
    $why = $_.Exception.Message
  }
  if ($found -ne $Queued) {
    $what = $(if ([string]::IsNullOrWhiteSpace($found)) { 'no file system Windows can read' } else { $found })
    if ($why) { $what = '{0} ({1})' -f $what, $why }
    throw ('Nothing was changed: this resize was queued for a {0} partition, but the partition holds {1} now. Run Scan Disks as administrator, then queue the resize again.' -f $Queued, $what)
  }
  Write-Output ('The partition still holds {0}, as queued' -f $found)
}
Assert-SakWindowsFileSystem %1 %2 %3
)PS")
        .arg(uintArg(operation.target.disk_number.value()),
             uintArg(operation.target.partition_number.value()),
             PartitionScriptBuilder::quotePowerShell(queued_file_system));
}

// The same check for an ext resize: the ext superblock's magic, read through the partition taken
// as the tools take it (Sak.RawPartitionWrite), since Windows has no volume on a Linux partition.
QString extFileSystemCheckScript(const QString& target_path, const QString& queued_file_system) {
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(R"PS(
function Assert-SakExtFileSystem([string]$Path, [string]$Queued) {
  $head = New-Object byte[] 4096
  $have = 0
  $stream = [Sak.RawPartitionWrite]::Open($Path)
  try {
    [void]$stream.Seek(0, [System.IO.SeekOrigin]::Begin)
    while ($have -lt $head.Length) {
      $read = $stream.Read($head, $have, $head.Length - $have)
      if ($read -le 0) { break }
      $have += $read
    }
  } finally {
    $stream.Dispose()
  }
  # The superblock starts 1024 bytes in, and its magic (0xEF53, little-endian) 56 bytes into it.
  if ($have -lt 1082 -or $head[1080] -ne 0x53 -or $head[1081] -ne 0xEF) {
    throw ('Nothing was changed: this resize was queued for an {0} partition, but the partition holds no ext file system now. Run Scan Disks as administrator, then queue the resize again.' -f $Queued)
  }
  Write-Output ('The partition still holds an ext file system, as queued ({0})' -f $Queued)
}
Assert-SakExtFileSystem %1 %2
)PS")
               .arg(PartitionScriptBuilder::quotePowerShell(target_path),
                    PartitionScriptBuilder::quotePowerShell(queued_file_system));
}

// Windows' Resize-Partition takes a data partition only ("This operation is only supported on data
// partitions", StorageWMI 42011): GPT basic data, or MBR 07 or 0C. An ext partition carries the
// Linux type once S.A.K. has formatted it, so every ext resize failed there (operation proof,
// 2026-11-12, F24). A partition of another type is resized as a data partition and given its own
// type and attributes back in a finally, so the type comes back when the resize fails too. Its
// letters are held off while it has the data type: GPT's no-default-letter attribute, which
// Windows sets on a data partition only, so it is set after the data type and put back before the
// partition's own type (on the merged build every GPT ext resize stopped there, F27); and on MBR,
// which has none, any path Windows gives it is removed. Afterwards it is read back: its own type,
// no path it did not have, and the new size.
// The two steps it repeats: removing the access paths Windows gave the partition while it had the
// data type, and setting its type with the attribute in the order Windows takes them.
QString resizeAsDataPartitionHelpersScript() {
    return QStringLiteral(R"PS(
function Remove-SakNewAccessPaths([uint32]$Disk, [uint32]$Number, [string[]]$Keep) {
  Update-HostStorageCache -ErrorAction Stop
  $now = Get-Partition -DiskNumber $Disk -PartitionNumber $Number -ErrorAction Stop
  foreach ($path in @($now.AccessPaths)) {
    if (-not $path -or "$path".StartsWith('\\?\Volume{') -or @($Keep) -contains "$path") { continue }
    Remove-PartitionAccessPath -DiskNumber $Disk -PartitionNumber $Number -AccessPath $path -ErrorAction Stop
    Write-Output ('Removed {0}, which Windows gave the partition while it had the data type' -f $path)
  }
}
function Set-SakPartitionType([uint32]$Disk, [uint32]$Number, [bool]$Gpt, $Type, [bool]$NoLetter) {
  if ($Gpt) {
    # Windows sets the no-default-letter attribute on a data partition only (StorageWMI 42011),
    # so it goes back while the partition still has the data type, and the type after it.
    $now = Get-Partition -DiskNumber $Disk -PartitionNumber $Number -ErrorAction Stop
    if ("$($now.GptType)" -eq '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}') {
      Set-Partition -DiskNumber $Disk -PartitionNumber $Number -NoDefaultDriveLetter $NoLetter -ErrorAction Stop
    }
    Set-Partition -DiskNumber $Disk -PartitionNumber $Number -GptType $Type -ErrorAction Stop
  } else {
    Set-Partition -DiskNumber $Disk -PartitionNumber $Number -MbrType $Type -ErrorAction Stop
  }
}
)PS");
}

}  // namespace

QString PartitionScriptBuilder::resizeAsDataPartitionFunctionScript() {
    return resizeAsDataPartitionHelpersScript() + QStringLiteral(R"PS(
function Invoke-SakResizeAsDataPartition([uint32]$Disk, [uint32]$Number, [uint64]$Size) {
  $basicData = '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}'
  $before = Get-Partition -DiskNumber $Disk -PartitionNumber $Number -ErrorAction Stop
  $gpt = "$((Get-Disk -Number $Disk -ErrorAction Stop).PartitionStyle)" -eq 'GPT'
  $type = if ($gpt) { "$($before.GptType)" } else { [int]$before.MbrType }
  if (($gpt -and $type -eq $basicData) -or (-not $gpt -and @(7, 12) -contains $type)) {
    Resize-Partition -DiskNumber $Disk -PartitionNumber $Number -Size $Size -ErrorAction Stop
    return
  }
  $noLetter = [bool]$before.NoDefaultDriveLetter
  $paths = @(@($before.AccessPaths) | Where-Object { $_ -and -not "$_".StartsWith('\\?\Volume{') } | ForEach-Object { "$_" })
  $shown = if ($gpt) { $type } else { '{0:X2}' -f $type }
  Write-Output ('Windows resizes data partitions only, so this one has the data type for the resize, then its own ({0}) back' -f $shown)
  $failure = $null
  $restoreError = ''
  try {
    if ($gpt) {
      Set-Partition -DiskNumber $Disk -PartitionNumber $Number -GptType $basicData -ErrorAction Stop
      Set-Partition -DiskNumber $Disk -PartitionNumber $Number -NoDefaultDriveLetter $true -ErrorAction Stop
    } else {
      Set-Partition -DiskNumber $Disk -PartitionNumber $Number -MbrType 7 -ErrorAction Stop
    }
    Remove-SakNewAccessPaths $Disk $Number $paths
    Resize-Partition -DiskNumber $Disk -PartitionNumber $Number -Size $Size -ErrorAction Stop
  } catch {
    $failure = $_
  } finally {
    try {
      Set-SakPartitionType $Disk $Number $gpt $type $noLetter
      Remove-SakNewAccessPaths $Disk $Number $paths
    } catch { $restoreError = $_.Exception.Message }
  }
  if ($restoreError) {
    $current = Get-Partition -DiskNumber $Disk -PartitionNumber $Number -ErrorAction SilentlyContinue
    $typeBack = if ($gpt) { "$($current.GptType)" } else { [int]$current.MbrType }
    if ($current -and $typeBack -eq $type) {
      if ($failure) { throw $failure }
      throw ('The partition has its own type ({0}) again, but its attributes could not be set back: {1}' -f $shown, $restoreError)
    }
    $how = if ($gpt) { "-GptType '$type'" } else { "-MbrType 0x$shown" }
    throw ('Windows did not give the partition its type back ({0}): {1} Set it back before the disk is used: Set-Partition -DiskNumber {2} -PartitionNumber {3} {4}' -f $shown, $restoreError, $Disk, $Number, $how)
  }
  if ($failure) { throw $failure }
  $after = Get-Partition -DiskNumber $Disk -PartitionNumber $Number -ErrorAction Stop
  $typeNow = if ($gpt) { "$($after.GptType)" } else { [int]$after.MbrType }
  if ($typeNow -ne $type) { throw ('The partition was resized, but its type reads {0}, not its own {1}' -f $typeNow, $shown) }
  $added = @(@($after.AccessPaths) | Where-Object { $_ -and -not "$_".StartsWith('\\?\Volume{') -and $paths -notcontains "$_" })
  if ($added.Count -gt 0) { throw ('The partition was resized, but Windows left it reachable at {0}' -f ($added -join ', ')) }
  if ($gpt -and [bool]$after.NoDefaultDriveLetter -ne $noLetter) { throw 'The partition was resized, but its no-default-letter attribute did not come back' }
  if ([uint64]$after.Size -ne $Size) { throw 'Partition resize did not reach target size' }
  Write-Output ('Resized, and its type is its own again ({0})' -f $shown)
}
)PS");
}

namespace {

// The F7 check for an APFS grow: the container superblock's magic, "NXSB" 32 bytes into the
// partition, read through the partition as the writer reads it, since Windows has no volume there.
QString apfsContainerCheckScript(const PartitionOperation& operation) {
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           QStringLiteral(R"PS(
function Assert-SakApfsContainer([string]$Path) {
  $head = New-Object byte[] 4096
  $have = 0
  $stream = [Sak.RawPartitionWrite]::Open($Path)
  try {
    [void]$stream.Seek(0, [System.IO.SeekOrigin]::Begin)
    while ($have -lt $head.Length) {
      $read = $stream.Read($head, $have, $head.Length - $have)
      if ($read -le 0) { break }
      $have += $read
    }
  } finally {
    $stream.Dispose()
  }
  if ($have -lt 36 -or [Text.Encoding]::ASCII.GetString($head, 32, 4) -cne 'NXSB') {
    throw 'Nothing was changed: this resize was queued for an APFS partition, but the partition holds no APFS container now. Run Scan Disks as administrator, then queue the resize again.'
  }
  Write-Output 'The partition still holds an APFS container, as queued'
}
Assert-SakApfsContainer %1
)PS")
               .arg(PartitionScriptBuilder::quotePowerShell(
                   QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk%1\\Partition%2")
                       .arg(operation.target.disk_number.value())
                       .arg(operation.target.partition_number.value())));
}

// An APFS partition grows into the free space after it, as a data partition for the moment of the
// resize, with its Apple type back afterwards. The container does not grow with it: APFS container
// actions > Resize container to fill partition does that.
PartitionScript buildApfsGrowScript(const PartitionOperation& operation, uint64_t target_size) {
    PartitionScript out;
    out.preview = QStringLiteral("Grow Disk %1 Partition %2 (APFS) to %3. %4")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(formatPartitionBytes(target_size),
                           PartitionFileSystemRegistry::apfsGrowNote());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 apfsContainerCheckScript(operation) +
                 PartitionScriptBuilder::resizeAsDataPartitionFunctionScript() +
                 QStringLiteral(
                     "Invoke-SakResizeAsDataPartition -Disk %1 -Number %2 -Size %3\n"
                     "Update-HostStorageCache -ErrorAction Stop\n"
                     "Write-Output %4\n")
                     .arg(operation.target.disk_number.value())
                     .arg(operation.target.partition_number.value())
                     .arg(uintArg(target_size),
                          PartitionScriptBuilder::quotePowerShell(
                              PartitionFileSystemRegistry::apfsGrowNote()));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript buildNativeResizeScript(const PartitionOperation& operation,
                                        uint64_t target_size,
                                        const QString& queued_file_system) {
    PartitionScript out;
    out.preview = QStringLiteral("Resize Disk %1 Partition %2 to %3")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(formatPartitionBytes(target_size));
    const QString resize =
        QStringLiteral("Invoke-SakResizeAsDataPartition -Disk %1 -Number %2 -Size %3")
            .arg(operation.target.disk_number.value())
            .arg(operation.target.partition_number.value())
            .arg(uintArg(target_size));
    // A shrink hands the data move to defragsvc, which finishes it even if this script is killed.
    // An extend ends at once.
    const bool shrinks = target_size < operation.target.size_bytes;
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 windowsFileSystemCheckScript(operation, queued_file_system) +
                 PartitionScriptBuilder::resizeAsDataPartitionFunctionScript() +
                 QStringLiteral(
                     "$s = Get-PartitionSupportedSize -DiskNumber %1 -PartitionNumber %2\n"
                     "if ([uint64]%3 -lt [uint64]$s.SizeMin -or [uint64]%3 -gt [uint64]$s.SizeMax) "
                     "{ throw 'Target size outside supported range' }\n")
                     .arg(operation.target.disk_number.value())
                     .arg(operation.target.partition_number.value())
                     .arg(uintArg(target_size)) +
                 (shrinks ? windowsContinuedLine(WindowsContinuedWork::PartitionShrink,
                                                 uintArg(operation.target.size_bytes),
                                                 resize)
                          : resize + QLatin1Char('\n'));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

QString growExtResizePreToolScript(const PartitionOperation& operation,
                                   const QString& fs,
                                   const QString& target_path,
                                   uint64_t target_size) {
    return extFileSystemCheckScript(target_path, fs) +
           PartitionScriptBuilder::resizeAsDataPartitionFunctionScript() +
           QStringLiteral(
               "$targetSizeBytes = [uint64]%1\n"
               "Invoke-SakResizeAsDataPartition -Disk %2 -Number %3 -Size $targetSizeBytes\n"
               "Update-HostStorageCache -ErrorAction Stop\n"
               "$p = Get-Partition -DiskNumber %2 -PartitionNumber %3 -ErrorAction Stop\n"
               "if ([uint64]$p.Size -ne $targetSizeBytes) { throw 'Partition resize did not reach "
               "target size' }\n")
               .arg(uintArg(target_size))
               .arg(operation.target.disk_number.value())
               .arg(operation.target.partition_number.value());
}

ExternalFileSystemToolScriptRequest growExtResizeRequest(const PartitionOperation& operation,
                                                         const QString& fs,
                                                         const QString& targetPath,
                                                         uint64_t target_size) {
    ExternalFileSystemToolScriptRequest request;
    request.operation_name = PartitionFileSystemToolRunner::resizeOperation();
    request.preview =
        QStringLiteral("Grow Disk %1 Partition %2 %3 file system with bundled resize2fs")
            .arg(operation.target.disk_number.value())
            .arg(operation.target.partition_number.value())
            .arg(fs.toLower());
    request.accepted_exit_codes = {QStringLiteral("0")};
    request.pre_tool_script = growExtResizePreToolScript(operation, fs, targetPath, target_size);
    request.command = PartitionFileSystemToolRunner::buildResizeCommand(
        fs, targetPath, payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload)));
    return request;
}

}  // namespace

static QString extShrinkPreToolScript(uint64_t targetSize) {
    return QStringLiteral("$targetSizeBytes = [uint64]%1\n").arg(uintArg(targetSize));
}

namespace {

QString extShrinkPartitionScript(const PartitionOperation& operation) {
    // Always a shrink: defragsvc moves the data and finishes even if this script is killed.
    return (windowsContinuedLine(WindowsContinuedWork::PartitionShrink,
                                 uintArg(operation.target.size_bytes),
                                 QStringLiteral(
                                     "Invoke-SakResizeAsDataPartition -Disk %1 -Number %2 -Size "
                                     "$targetSizeBytes")) +
            QStringLiteral(
                "Update-HostStorageCache -ErrorAction Stop\n"
                "$p = Get-Partition -DiskNumber %1 -PartitionNumber %2 -ErrorAction Stop\n"
                "if ([uint64]$p.Size -ne $targetSizeBytes) { throw 'Partition shrink did not "
                "reach target size' }\n"))
        .arg(operation.target.disk_number.value())
        .arg(operation.target.partition_number.value());
}

PartitionScript buildExtShrinkResizeScript(const PartitionOperation& operation,
                                           const QString& fs,
                                           const QString& targetPath,
                                           uint64_t target_size) {
    if (target_size < kMinimumExtShrinkTargetBytes) {
        return invalidPartitionScript(QStringLiteral("Ext shrink target is too small"));
    }
    const QString manifestPath = runtimeFilesystemManifestPath();
    const QString toolsRoot = QFileInfo(manifestPath).absolutePath();
    const auto e2fsck = PartitionFileSystemToolRunner::resolveApprovedTool(
        manifestPath,
        toolsRoot,
        QStringLiteral("e2fsck"),
        PartitionFileSystemToolRunner::repairOperation(),
        fs.toLower());
    if (!e2fsck.ok) {
        return invalidPartitionScript(e2fsck.blockers.join(QStringLiteral("; ")));
    }
    const auto resize2fs = PartitionFileSystemToolRunner::resolveApprovedTool(
        manifestPath,
        toolsRoot,
        QStringLiteral("resize2fs"),
        PartitionFileSystemToolRunner::resizeOperation(),
        fs.toLower());
    if (!resize2fs.ok) {
        return invalidPartitionScript(resize2fs.blockers.join(QStringLiteral("; ")));
    }

    const QString resize_size_arg =
        QStringLiteral("%1K").arg(uintArg(target_size / kKilobyteBytes));
    PartitionScript out;
    out.preview =
        QStringLiteral("Shrink Disk %1 Partition %2 %3 file system with bundled resize2fs")
            .arg(operation.target.disk_number.value())
            .arg(operation.target.partition_number.value())
            .arg(fs.toLower());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 extFileSystemCheckScript(targetPath, fs) + filesystemToolFunctionScript() +
                 extShrinkPreToolScript(target_size) + takeSelectedPartitionScript(false) +
                 filesystemToolCallScript(QStringLiteral("e2fsck pre-shrink repair"),
                                          e2fsck,
                                          {QStringLiteral("-p"), QStringLiteral("-f"), targetPath},
                                          e2fsckRepairExitCodes()) +
                 filesystemToolCallScript(QStringLiteral("resize2fs shrink"),
                                          resize2fs,
                                          {QStringLiteral("-p"), targetPath, resize_size_arg},
                                          {QStringLiteral("0")}) +
                 PartitionScriptBuilder::resizeAsDataPartitionFunctionScript() +
                 extShrinkPartitionScript(operation) +
                 filesystemToolCallScript(QStringLiteral("e2fsck post-shrink read-only check"),
                                          e2fsck,
                                          {QStringLiteral("-n"), QStringLiteral("-f"), targetPath},
                                          {QStringLiteral("0")}) +
                 QStringLiteral("Update-HostStorageCache -ErrorAction Stop\n");
    out.dry_run_script =
        out.preview + QStringLiteral("\n") +
        PartitionScriptBuilder::quotePowerShell(QDir::toNativeSeparators(resize2fs.tool_path)) +
        QStringLiteral(" -p ") + PartitionScriptBuilder::quotePowerShell(targetPath) +
        QStringLiteral(" ") + PartitionScriptBuilder::quotePowerShell(resize_size_arg);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

QString robocopyManifestFunctionsScript() {
    return sakShadowBackupFunctionScript() + backupCopyFunctionsScript() +
           fileManifestFunctionScript();
}

struct AllocateFreeSpacePayload {
    uint32_t source_partition{0};
    uint64_t source_size{0};
    uint64_t bytes_to_allocate{0};
    QString source_letter;
    QString source_file_system;
    QString source_label;
    QString backup_directory;
};

AllocateFreeSpacePayload allocateFreeSpacePayload(const PartitionOperation& operation) {
    AllocateFreeSpacePayload payload;
    payload.source_partition =
        static_cast<uint32_t>(payloadUInt64(operation, QStringLiteral("source_partition_number")));
    payload.source_size = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    payload.bytes_to_allocate = payloadUInt64(operation, QStringLiteral("bytes_to_allocate"));
    payload.source_letter =
        payloadString(operation, QStringLiteral("source_drive_letter")).left(1).toUpper();
    payload.source_file_system =
        payloadString(operation, QStringLiteral("source_file_system"), QStringLiteral("NTFS"))
            .trimmed()
            .toUpper();
    payload.source_label =
        payloadString(operation, QStringLiteral("source_label"), QStringLiteral("Data"));
    payload.backup_directory =
        payloadString(operation, QStringLiteral("backup_directory")).trimmed();
    return payload;
}

QString allocateFreeSpacePayloadError(const AllocateFreeSpacePayload& payload,
                                      const PartitionOperation& operation) {
    if (payload.source_partition == 0 || payload.source_size == 0 ||
        payload.bytes_to_allocate == 0) {
        return QStringLiteral("Allocate Free Space requires source partition, size, and bytes");
    }
    if (payload.bytes_to_allocate >= payload.source_size) {
        return QStringLiteral("Allocate Free Space must leave donor partition space");
    }
    if (!PartitionScriptBuilder::isValidDriveLetter(payload.source_letter)) {
        return QStringLiteral("Allocate Free Space requires donor drive letter");
    }
    if (!PartitionScriptBuilder::isSupportedFileSystem(payload.source_file_system)) {
        return QStringLiteral("Unsupported donor file system");
    }
    if (payload.backup_directory.isEmpty()) {
        return QStringLiteral("Allocate Free Space requires backup_directory");
    }
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return QStringLiteral("Allocate Free Space requires destructive confirmation");
    }
    return {};
}

QString allocateSetupScript(const PartitionOperation& operation,
                            const AllocateFreeSpacePayload& payload,
                            uint64_t targetSize,
                            uint64_t donorRemainingBytes) {
    return QStringLiteral(
               "$target = $p\n"
               "$source = Get-Partition -DiskNumber %1 -PartitionNumber %2 -ErrorAction Stop\n"
               "if ([uint64]$source.Size -ne [uint64]%3) { throw 'Donor partition identity "
               "mismatch' "
               "}\n"
               "if ([uint64]$source.Offset -ne ([uint64]$target.Offset + [uint64]$target.Size)) { "
               "throw 'Donor partition must be directly after target partition' }\n"
               "$sourceDrive = %4\n"
               "$sourceFileSystem = %5\n"
               "$sourceLabel = %6\n"
               "$bytesToAllocate = [uint64]%7\n"
               "$targetSizeBytes = [uint64]%8\n"
               "$donorRemainingBytes = [uint64]%9\n"
               "$backupRoot = %10\n"
               "$sourceRoot = ('{0}:\\' -f $sourceDrive)\n"
               "$backupRootFull = [System.IO.Path]::GetFullPath($backupRoot)\n"
               "$targetVolume = Get-SakOptionalPartitionVolume $target\n"
               "$targetRoot = if ($targetVolume -and $targetVolume.DriveLetter) { ('{0}:\\' -f "
               "$targetVolume.DriveLetter) } else { '' }\n"
               "if ($backupRootFull.StartsWith($sourceRoot, "
               "[System.StringComparison]::OrdinalIgnoreCase)) { throw 'Backup directory must not "
               "be "
               "on the donor volume' }\n"
               "if ($targetRoot -and $backupRootFull.StartsWith($targetRoot, "
               "[System.StringComparison]::OrdinalIgnoreCase)) { throw 'Backup directory must not "
               "be "
               "on the target volume' }\n"
               "if (-not (Test-Path -LiteralPath $backupRootFull -PathType Container)) { throw "
               "'Backup directory does not exist' }\n"
               "$backupGuid = Get-SakVolumeGuid $backupRootFull\n"
               "if ($backupGuid -eq (Get-SakVolumeGuid $sourceRoot)) { throw 'Backup directory "
               "must not be on the donor volume' }\n"
               "if ($targetRoot -and ($backupGuid -eq (Get-SakVolumeGuid $targetRoot))) { throw "
               "'Backup directory must not be on the target volume' }\n"
               "$backupPath = Join-Path $backupRootFull ('sak-allocate-backup-{0}' -f "
               "[guid]::NewGuid().ToString('N'))\n"
               "New-SakBackupFolder $backupPath\n")
        .arg(operation.target.disk_number.value())
        .arg(payload.source_partition)
        .arg(uintArg(payload.source_size))
        .arg(PartitionScriptBuilder::quotePowerShell(payload.source_letter),
             PartitionScriptBuilder::quotePowerShell(payload.source_file_system),
             PartitionScriptBuilder::quotePowerShell(payload.source_label),
             uintArg(payload.bytes_to_allocate),
             uintArg(targetSize),
             uintArg(donorRemainingBytes),
             PartitionScriptBuilder::quotePowerShell(
                 QDir::toNativeSeparators(payload.backup_directory)));
}

QString allocateExecutionScript(const PartitionOperation& operation,
                                const AllocateFreeSpacePayload& payload) {
    return (QStringLiteral(
                "Write-Output ('Backing up donor {0} to {1}' -f $sourceRoot, $backupPath)\n"
                "Invoke-SakBackupViaShadow $sourceRoot $backupPath\n"
                "$backupManifest = @(Get-SakFileManifest $backupPath)\n"
                "Remove-Partition -DiskNumber %1 -PartitionNumber %2 -Confirm:$false\n"
                "Resize-Partition -DiskNumber %1 -PartitionNumber %3 -Size $targetSizeBytes\n"
                "$newDonor = New-Partition -DiskNumber %1 -Size $donorRemainingBytes -DriveLetter "
                "$sourceDrive\n"
                "Format-Volume -Partition $newDonor -FileSystem $sourceFileSystem "
                "-NewFileSystemLabel "
                "$sourceLabel -Confirm:$false -Force\n"
                "Invoke-SakRobocopy $backupPath $sourceRoot\n"
                "$restoredManifest = @(Get-SakFileManifest $sourceRoot)\n"
                "$diff = @(Compare-Object -ReferenceObject $backupManifest -DifferenceObject "
                "$restoredManifest -Property RelativePath,Length,Hash)\n"
                "if ($diff.Count -gt 0) { $diff | Format-Table | Out-String | Write-Output; throw "
                "'Restored donor manifest differs from backup' }\n"
                "if ($targetVolume -and $targetVolume.DriveLetter) { ") +
            volumeScanSettledStatement(QStringLiteral("0"),
                                       volumeScanStatement(
                                           QStringLiteral("$targetVolume.DriveLetter"))) +
            QStringLiteral(" }\n") +
            volumeScanLine(volumeScanStatement(QStringLiteral("$sourceDrive"))) +
            QStringLiteral("Get-Partition -DiskNumber %1 | Sort-Object Offset | Format-Table "
                           "DiskNumber,PartitionNumber,DriveLetter,Offset,Size,Type -AutoSize\n"))
        .arg(operation.target.disk_number.value())
        .arg(payload.source_partition)
        .arg(operation.target.partition_number.value());
}

struct ClusterSizePayload {
    QString drive;
    QString file_system;
    QString label;
    uint64_t allocation_unit{0};
    QString backup_directory;
};

ClusterSizePayload clusterSizePayload(const PartitionOperation& operation) {
    ClusterSizePayload payload;
    payload.drive = validatedDriveLetter(operation).left(1);
    payload.file_system =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("NTFS"))
            .trimmed()
            .toUpper();
    payload.label = payloadString(operation, QStringLiteral("label"), QStringLiteral("Data"));
    payload.allocation_unit = payloadUInt64(operation, QStringLiteral("allocation_unit_bytes"));
    payload.backup_directory =
        payloadString(operation, QStringLiteral("backup_directory")).trimmed();
    return payload;
}

QString clusterSizePayloadError(const ClusterSizePayload& payload,
                                const PartitionOperation& operation) {
    if (!PartitionScriptBuilder::isValidDriveLetter(payload.drive)) {
        return QStringLiteral("Cluster-size change requires a drive letter");
    }
    if (!PartitionScriptBuilder::isSupportedFileSystem(payload.file_system)) {
        return QStringLiteral("Unsupported file system");
    }
    if (payload.allocation_unit == kAllocationUnitDefaultBytes ||
        !isSupportedAllocationUnitSize(payload.allocation_unit)) {
        return QStringLiteral(
            "Cluster-size change requires an explicit supported allocation unit size");
    }
    if (payload.backup_directory.isEmpty()) {
        return QStringLiteral("Cluster-size change requires backup_directory");
    }
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return QStringLiteral("Cluster-size change requires destructive confirmation");
    }
    return {};
}

QString clusterSetupScript(const ClusterSizePayload& payload) {
    return QStringLiteral(
               "$drive = %1\n"
               "$fileSystem = %2\n"
               "$allocationUnitBytes = [uint32]%3\n"
               "$label = %4\n"
               "$backupRoot = %5\n"
               "$targetRoot = ('{0}:\\' -f $drive)\n"
               "$targetDrive = ('{0}:' -f $drive)\n"
               "$backupRootFull = [System.IO.Path]::GetFullPath($backupRoot)\n"
               "$backupRootDrive = [System.IO.Path]::GetPathRoot($backupRootFull)\n"
               "if ([string]::IsNullOrWhiteSpace($backupRootDrive)) { throw 'Backup directory must "
               "be "
               "on a mounted volume' }\n"
               "if ($backupRootFull.StartsWith($targetRoot, "
               "[System.StringComparison]::OrdinalIgnoreCase)) { throw 'Backup directory must not "
               "be "
               "on the target volume' }\n"
               "if (-not (Test-Path -LiteralPath $backupRootFull -PathType Container)) { throw "
               "'Backup directory does not exist' }\n"
               "$backupGuid = Get-SakVolumeGuid $backupRootFull\n"
               "if ($backupGuid -eq (Get-SakVolumeGuid $targetRoot)) { throw 'Backup directory "
               "must not be on the target volume' }\n"
               "$backupPath = Join-Path $backupRootFull ('sak-cluster-backup-{0}' -f "
               "[guid]::NewGuid().ToString('N'))\n"
               "New-SakBackupFolder $backupPath\n")
        .arg(PartitionScriptBuilder::quotePowerShell(payload.drive.toUpper()),
             PartitionScriptBuilder::quotePowerShell(payload.file_system),
             uintArg(payload.allocation_unit),
             PartitionScriptBuilder::quotePowerShell(payload.label),
             PartitionScriptBuilder::quotePowerShell(
                 QDir::toNativeSeparators(payload.backup_directory)));
}

QString clusterExecutionScript() {
    return QStringLiteral(
               "Write-Output ('Backing up {0} to {1}' -f $targetRoot, $backupPath)\n"
               "Invoke-SakBackupViaShadow $targetRoot $backupPath\n"
               "$backupManifest = @(Get-SakFileManifest $backupPath)\n"
               "Format-Volume -DriveLetter $drive -FileSystem $fileSystem -NewFileSystemLabel "
               "$label "
               "-AllocationUnitSize $allocationUnitBytes -Confirm:$false -Force\n"
               "Invoke-SakRobocopy $backupPath $targetRoot\n"
               "$restoredManifest = @(Get-SakFileManifest $targetRoot)\n"
               "$diff = @(Compare-Object -ReferenceObject $backupManifest -DifferenceObject "
               "$restoredManifest -Property RelativePath,Length,Hash)\n"
               "if ($diff.Count -gt 0) { $diff | Format-Table | Out-String | Write-Output; throw "
               "'Restored file manifest differs from backup' }\n") +
           volumeScanLine(volumeScanStatement(QStringLiteral("$drive"))) +
           QStringLiteral(
               "fsutil.exe fsinfo volumeinfo $targetDrive\n"
               "if ($fileSystem -eq 'NTFS') { fsutil.exe fsinfo ntfsinfo $targetDrive }\n");
}

bool isNativeRawDevicePath(const QString& path) {
    const QString trimmed = path.trimmed();
    return trimmed.startsWith(QStringLiteral("\\\\?\\")) ||
           trimmed.startsWith(QStringLiteral("\\\\.\\"));
}

}  // namespace

static bool isHfsToolFileSystem(const QString& fileSystem) {
    return fileSystem.compare(QStringLiteral("hfs+"), Qt::CaseInsensitive) == 0 ||
           fileSystem.compare(QStringLiteral("hfsx"), Qt::CaseInsensitive) == 0;
}

namespace {

QString hfsCheckedToolFunctionScript() {
    return QStringLiteral(
        "function Invoke-SakCheckedHfsTool {\n"
        "  param([string]$Name, [string]$FilePath, [string]$ExpectedHash, "
        "[string[]]$Arguments, [int[]]$AcceptedExitCodes)\n"
        "  $actualHash = (Get-FileHash -LiteralPath $FilePath -Algorithm "
        "SHA256).Hash.ToLowerInvariant()\n"
        "  if ($actualHash -ne $ExpectedHash) { throw \"Filesystem tool hash mismatch: $Name\" }\n"
        // What the tool says goes straight to the log (stdout), so that the one thing this
        // function returns is its exit code. Written to the pipeline, the lines came back with it
        // as an array, and Invoke-SakHfsRepairUntilClean's [int] of that array threw: every HFS+
        // format and repair through the app stopped there (found on the VM, 2026-11-11).
        "  [Console]::Out.WriteLine(('Running approved filesystem tool: {0} {1}' -f $FilePath, "
        "($Arguments -join ' ')))\n"
        "  $oldPreference = $ErrorActionPreference\n"
        "  $ErrorActionPreference = 'Continue'\n"
        "  try {\n"
        "    $output = & $FilePath @Arguments 2>&1\n"
        "    $toolExitCode = [int]$LASTEXITCODE\n"
        "  } finally {\n"
        "    $ErrorActionPreference = $oldPreference\n"
        "  }\n"
        "  $output | ForEach-Object { [Console]::Out.WriteLine([string]$_) }\n"
        "  [Console]::Out.WriteLine(('Filesystem tool exit code: {0}' -f $toolExitCode))\n"
        "  if ($AcceptedExitCodes -notcontains $toolExitCode) { exit $toolExitCode }\n"
        "  return $toolExitCode\n"
        "}\n");
}

QString hfsSparseFileFunctionsScript() {
    return QStringLiteral(
        // The image lives in the program's own data folder (owner ruling 2026-11-11: nothing on
        // the PC), and only NTFS and ReFS hold a sparse file: on a FAT32 or exFAT program drive,
        // or one without room for the partition's data, the operation stops here, before the
        // target is read or written. There is no fallback to %TEMP% or the Windows folder.
        "function Assert-SakStagingVolume {\n"
        "  param([string]$Path, [uint64]$RequiredBytes)\n"
        "  $root = [System.IO.Path]::GetPathRoot($Path)\n"
        "  $drive = $null\n"
        "  try { $drive = New-Object System.IO.DriveInfo $root } catch { $drive = $null }\n"
        "  $format = if ($null -ne $drive) { [string]$drive.DriveFormat } else { 'unknown' }\n"
        "  if (@('NTFS', 'ReFS') -notcontains $format) {\n"
        "    $cap = if ($format -eq 'FAT32') { ', and FAT32 caps a file at 4 GiB' } else { '' }\n"
        "    throw ('S.A.K. stages HFS+ format, check, repair and file changes as an image of the "
        "partition in its own data folder, and the drive it runs from ({0}, {1}) cannot hold "
        "that image: {1} has no sparse files{2}. Run S.A.K. from an NTFS-formatted drive for "
        "HFS+ format, check, repair and file changes.' -f $root.TrimEnd('\\'), $format, $cap)\n"
        "  }\n"
        "  if ([uint64]$drive.AvailableFreeSpace -lt $RequiredBytes) {\n"
        "    throw ('Staging this HFS+ partition needs about {0:N0} MiB on the drive S.A.K. runs "
        "from ({1}), and it has {2:N0} MiB free. Free space there, or run S.A.K. from an "
        "NTFS-formatted drive with more room.' -f [math]::Ceiling($RequiredBytes / 1MB), "
        "$root.TrimEnd('\\'), [math]::Floor($drive.AvailableFreeSpace / 1MB))\n"
        "  }\n"
        "}\n"
        "function New-SakSparseImageFile {\n"
        // No caller ever passed the [ref]$Owned this had (2026-08-31 to 2026-11-11): assigning
        // through it threw, and a [ref] parameter with a $null default fails to bind instead
        // (measured in Windows PowerShell 5.1). Each caller's finally removes the image.
        "  param([string]$Path, [uint64]$SizeBytes, [uint64]$RequiredBytes = 0)\n"
        "  Assert-SakStagingVolume -Path $Path -RequiredBytes $RequiredBytes\n"
        "  if (Test-Path -LiteralPath $Path -ErrorAction Stop) {\n"
        "    throw 'Staged HFS image path already exists; refusing to overwrite'\n"
        "  }\n"
        "  New-Item -ItemType File -Path $Path -ErrorAction Stop | Out-Null\n"
        // The file system itself, not fsutil (audit e5, e7).
        "  [Sak.SparseFiles]::SetSparse($Path)\n"
        "  $stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, "
        "[System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)\n"
        "  try { $stream.SetLength([int64]$SizeBytes) } finally { $stream.Dispose() }\n"
        "}\n"
        // Flush a staged image to disk (FlushFileBuffers), holding it alone: right after cached
        // writes extend a run of a sparse file into a fresh 64 KiB unit, Windows has been seen
        // to leave that unit out of FSCTL_QUERY_ALLOCATED_RANGES (docs/APFS_HFS_FIELD_NOTES.md).
        // A tool that still has the image open, or a flush that fails, stops the operation.
        "function Sync-SakFileToDisk {\n"
        "  param([string]$Path)\n"
        "  $stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, "
        "[System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)\n"
        "  try { $stream.Flush($true) } finally { $stream.Dispose() }\n"
        "}\n"
        // FSCTL_QUERY_ALLOCATED_RANGES through the DLL: fsutil printed the ranges with labels
        // Windows translates, so a non-English Windows could not be read (audit e7).
        "function Get-SakSparseAllocatedRanges {\n"
        "  param([string]$Path)\n"
        "  $flat = [Sak.SparseFiles]::AllocatedRanges($Path)\n"
        "  $ranges = @()\n"
        "  for ($i = 0; $i + 1 -lt $flat.Length; $i += 2) {\n"
        "    $ranges += [pscustomobject]@{ offset = [uint64]$flat[$i]; length = [uint64]$flat[$i + "
        "1] }\n"
        "  }\n"
        "  if ($ranges.Count -eq 0) { throw 'No allocated sparse ranges found after staged HFS "
        "operation.' }\n"
        "  return $ranges\n"
        "}\n");
}

QString hfsVolumeEndianFunctionScript() {
    return QStringLiteral(
        "function Read-SakBigEndianUInt16 {\n"
        "  param([byte[]]$Buffer, [int]$Offset)\n"
        "  return [uint16]((([uint16]$Buffer[$Offset]) -shl 8) -bor "
        "([uint16]$Buffer[$Offset + 1]))\n"
        "}\n"
        "function Read-SakBigEndianUInt32 {\n"
        "  param([byte[]]$Buffer, [int]$Offset)\n"
        "  return [uint32]((([uint32]$Buffer[$Offset]) -shl 24) -bor "
        "(([uint32]$Buffer[$Offset + 1]) -shl 16) -bor "
        "(([uint32]$Buffer[$Offset + 2]) -shl 8) -bor "
        "([uint32]$Buffer[$Offset + 3]))\n"
        "}\n"
        "function Test-SakPowerOfTwoUInt32 {\n"
        "  param([uint32]$Value)\n"
        "  return $Value -ne 0 -and (($Value -band ($Value - 1)) -eq 0)\n"
        "}\n");
}

QString hfsVolumeHeaderStagingFunctionScript() {
    return QStringLiteral(
        "function Get-SakHfsStagingSizeFromHeader {\n"
        "  param([System.IO.FileStream]$Stream, [uint64]$HeaderOffset, "
        "[uint64]$VolumeOffset, [uint64]$PartitionSizeBytes)\n"
        "  if ($HeaderOffset -gt [uint64]([int64]::MaxValue - 512)) { "
        "throw 'HFS volume header offset overflow.' }\n"
        "  [void]$Stream.Seek([int64]$HeaderOffset, [System.IO.SeekOrigin]::Begin)\n"
        "  $header = New-Object byte[] 512\n"
        "  $read = $Stream.Read($header, 0, $header.Length)\n"
        "  if ($read -ne $header.Length) { throw 'Unable to read complete HFS volume "
        "header.' }\n"
        "  $signature = [System.Text.Encoding]::ASCII.GetString($header, 0, 2)\n"
        "  if ($signature -ne 'H+' -and $signature -ne 'HX') { return $null }\n"
        "  $blockSize = Read-SakBigEndianUInt32 -Buffer $header -Offset 40\n"
        "  $totalBlocks = Read-SakBigEndianUInt32 -Buffer $header -Offset 44\n"
        "  $freeBlocks = Read-SakBigEndianUInt32 -Buffer $header -Offset 48\n"
        "  if ($blockSize -lt 512 -or $blockSize -gt 1048576 -or "
        "-not (Test-SakPowerOfTwoUInt32 -Value $blockSize) -or $totalBlocks -eq 0) { "
        "throw 'Invalid HFS volume geometry in volume header.' }\n"
        "  if ([uint64]$blockSize -gt ([uint64]::MaxValue / [uint64]$totalBlocks)) { "
        "throw 'HFS volume geometry overflows 64-bit size.' }\n"
        "  $volumeBytes = [uint64]$blockSize * [uint64]$totalBlocks\n"
        "  if ($VolumeOffset -gt ([uint64]::MaxValue - $volumeBytes)) { "
        "throw 'HFS wrapped volume size overflows 64-bit size.' }\n"
        "  $stagingBytes = $VolumeOffset + $volumeBytes\n"
        "  if ($stagingBytes -lt 2048 -or $stagingBytes -gt $PartitionSizeBytes) { "
        "throw ('HFS logical staging size {0} is outside partition size {1}.' -f "
        "$stagingBytes, $PartitionSizeBytes) }\n"
        "  $usedBlocks = if ($freeBlocks -lt $totalBlocks) { [uint64]($totalBlocks - "
        "$freeBlocks) } else { [uint64]0 }\n"
        "  return [pscustomobject]@{ size = [uint64]$stagingBytes; signature = "
        "$signature; block_size = [uint64]$blockSize; total_blocks = "
        "[uint64]$totalBlocks; volume_offset = [uint64]$VolumeOffset; allocated = "
        "[uint64]($VolumeOffset + $usedBlocks * [uint64]$blockSize) }\n"
        "}\n");
}

QString hfsVolumeStagingResolverFunctionScript() {
    return QStringLiteral(
        "function Get-SakHfsVolumeStagingSizeBytes {\n"
        "  param([string]$RawTarget, [uint64]$PartitionSizeBytes)\n"
        "  return [uint64](Get-SakHfsVolumeGeometry -RawTarget $RawTarget "
        "-PartitionSizeBytes $PartitionSizeBytes).size\n"
        "}\n"
        // What the staging image will hold: the volume's allocated blocks (the copy also keeps any
        // free block that is not zero, so this is a floor). 0 when the header cannot be read: a
        // repair target may be damaged, and running out of room still stops before the write-back.
        "function Get-SakHfsAllocatedBytes {\n"
        "  param([string]$RawTarget, [uint64]$PartitionSizeBytes)\n"
        "  try {\n"
        "    return [uint64](Get-SakHfsVolumeGeometry -RawTarget $RawTarget "
        "-PartitionSizeBytes $PartitionSizeBytes).allocated\n"
        "  } catch {\n"
        // A header it cannot read (a damaged volume is what a repair is for) asks for room for
        // the whole partition, never for none: 0 turned the free-space check off (audit e6).
        "    [Console]::Out.WriteLine(('HFS+ volume size unreadable ({0}); asking for room for the "
        "whole partition' -f $_.Exception.Message))\n"
        "    return [uint64]$PartitionSizeBytes\n"
        "  }\n"
        "}\n"
        "function Get-SakHfsVolumeGeometry {\n"
        "  param([string]$RawTarget, [uint64]$PartitionSizeBytes)\n"
        "  if ($PartitionSizeBytes -lt 2048) { throw 'HFS partition is too small.' }\n"
        "  $stream = [System.IO.File]::Open($RawTarget, [System.IO.FileMode]::Open, "
        "[System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)\n"
        "  try {\n"
        "    $direct = Get-SakHfsStagingSizeFromHeader -Stream $stream -HeaderOffset "
        "1024 -VolumeOffset 0 -PartitionSizeBytes $PartitionSizeBytes\n"
        "    if ($null -ne $direct) {\n"
        "      return $direct\n"
        "    }\n"
        "    [void]$stream.Seek(1024, [System.IO.SeekOrigin]::Begin)\n"
        "    $mdb = New-Object byte[] 512\n"
        "    $read = $stream.Read($mdb, 0, $mdb.Length)\n"
        "    if ($read -ne $mdb.Length) { throw 'Unable to read HFS wrapper header.' }\n"
        "    $mdbSignature = [System.Text.Encoding]::ASCII.GetString($mdb, 0, 2)\n"
        "    $embeddedSignature = [System.Text.Encoding]::ASCII.GetString($mdb, 0x7c, 2)\n"
        "    if ($mdbSignature -eq 'BD' -and "
        "($embeddedSignature -eq 'H+' -or $embeddedSignature -eq 'HX')) {\n"
        "      $allocationBlockSize = Read-SakBigEndianUInt32 -Buffer $mdb -Offset 0x14\n"
        "      $allocationStartSector = Read-SakBigEndianUInt16 -Buffer $mdb -Offset 0x1c\n"
        "      $extentStartBlock = Read-SakBigEndianUInt16 -Buffer $mdb -Offset 0x7e\n"
        "      $extentBlockCount = Read-SakBigEndianUInt16 -Buffer $mdb -Offset 0x80\n"
        "      if ($extentBlockCount -eq 0 -or $allocationBlockSize -lt 512 -or "
        "-not (Test-SakPowerOfTwoUInt32 -Value $allocationBlockSize)) { throw "
        "'Invalid HFS wrapper geometry.' }\n"
        "      $volumeOffset = ([uint64]$allocationStartSector * 512) + "
        "([uint64]$extentStartBlock * [uint64]$allocationBlockSize)\n"
        "      $wrapped = Get-SakHfsStagingSizeFromHeader -Stream $stream -HeaderOffset "
        "($volumeOffset + 1024) -VolumeOffset $volumeOffset "
        "-PartitionSizeBytes $PartitionSizeBytes\n"
        "      if ($null -eq $wrapped) { throw 'HFS wrapper points to missing HFS+ "
        "volume header.' }\n"
        "      return $wrapped\n"
        "    }\n"
        "    throw 'Unable to locate a direct or wrapped HFS+/HFSX volume header on "
        "selected raw target.'\n"
        "  } finally {\n"
        "    $stream.Dispose()\n"
        "  }\n"
        "}\n");
}

QString hfsVolumeStagingSizeFunctionScript() {
    return hfsVolumeEndianFunctionScript() + hfsVolumeHeaderStagingFunctionScript() +
           hfsVolumeStagingResolverFunctionScript();
}

QString hfsRangeCopyFunctionsScript() {
    return QStringLiteral(
               "function Test-SakZeroBuffer {\n"
               "  param([byte[]]$Buffer, [int]$Count)\n"
               "  for ($i = 0; $i -lt $Count; $i += 1) {\n"
               "    if ($Buffer[$i] -ne 0) { return $false }\n"
               "  }\n"
               "  return $true\n"
               "}\n"
               "function Write-SakZeroRange {\n"
               "  param([System.IO.FileStream]$TargetStream, [uint64]$Offset, "
               "[uint64]$Length)\n"
               "  $zero = New-Object byte[] ([int][Math]::Min([uint64]%1, $Length))\n"
               "  [void]$TargetStream.Seek([int64]$Offset, [System.IO.SeekOrigin]::Begin)\n"
               "  $remaining = $Length\n"
               "  while ($remaining -gt 0) {\n"
               "    $chunk = [int][Math]::Min([uint64]$zero.Length, $remaining)\n"
               "    $TargetStream.Write($zero, 0, $chunk)\n"
               "    $remaining -= [uint64]$chunk\n"
               "  }\n"
               "}\n"
               "function Copy-SakFileRange {\n"
               "  param([System.IO.FileStream]$SourceStream, [System.IO.FileStream]$TargetStream, "
               "[uint64]$Offset, [uint64]$Length)\n"
               "  $buffer = New-Object byte[] ([int]%1)\n"
               "  [void]$SourceStream.Seek([int64]$Offset, [System.IO.SeekOrigin]::Begin)\n"
               "  [void]$TargetStream.Seek([int64]$Offset, [System.IO.SeekOrigin]::Begin)\n"
               "  $remaining = $Length\n"
               "  while ($remaining -gt 0) {\n"
               "    $chunk = [int][Math]::Min([uint64]$buffer.Length, $remaining)\n"
               "    $read = $SourceStream.Read($buffer, 0, $chunk)\n"
               "    if ($read -le 0) { throw 'Staged HFS image read ended before range copy "
               "completed.' }\n"
               "    $TargetStream.Write($buffer, 0, $read)\n"
               "    $remaining -= [uint64]$read\n"
               "  }\n"
               "}\n"
               "function Read-SakExactInto {\n"
               "  param([System.IO.FileStream]$Stream, [byte[]]$Buffer, [int]$Count)\n"
               "  $off = 0\n"
               "  while ($off -lt $Count) {\n"
               "    $read = $Stream.Read($Buffer, $off, $Count - $off)\n"
               "    if ($read -le 0) { throw 'Read-back ended before expected byte count' }\n"
               "    $off += $read\n"
               "  }\n"
               "}\n"
               "function Assert-SakFileRangeReadBack {\n"
               "  param([System.IO.FileStream]$SourceStream, [System.IO.FileStream]$TargetStream, "
               "[uint64]$Offset, [uint64]$Length)\n"
               "  $srcBuffer = New-Object byte[] ([int]%1)\n"
               "  $dstBuffer = New-Object byte[] ([int]%1)\n"
               "  [void]$SourceStream.Seek([int64]$Offset, [System.IO.SeekOrigin]::Begin)\n"
               "  [void]$TargetStream.Seek([int64]$Offset, [System.IO.SeekOrigin]::Begin)\n"
               "  $remaining = $Length\n"
               "  while ($remaining -gt 0) {\n"
               "    $chunk = [int][Math]::Min([uint64]$srcBuffer.Length, $remaining)\n"
               "    Read-SakExactInto -Stream $SourceStream -Buffer $srcBuffer -Count $chunk\n"
               "    Read-SakExactInto -Stream $TargetStream -Buffer $dstBuffer -Count $chunk\n"
               "    for ($i = 0; $i -lt $chunk; $i += 1) {\n"
               "      if ($srcBuffer[$i] -ne $dstBuffer[$i]) { throw ('Post-copy read-back "
               "mismatch at raw-target offset {0}' -f ($Offset + ($Length - $remaining) + "
               "[uint64]$i)) }\n"
               "    }\n"
               "    $remaining -= [uint64]$chunk\n"
               "  }\n"
               "}\n")
        .arg(uintArg(kHfsStagedCopyBufferBytes));
}

// Issue #9 (power-cut safety): the HFS+ volume header and its alternate point at everything
// else on the volume (catalog, extents, allocation file, journal). The write-back copies every
// other byte first and flushes it to the device, and only then writes the two headers (the
// alternate first), behind a second flush: a power cut or a failed write before that leaves
// a partition with no HFS+ header at all (its edges were zeroed), never headers that point at
// half-written structures.
QString hfsHeaderWindowFunctionsScript() {
    return QStringLiteral(
               // The 4 KiB-aligned blocks that hold the volume header and the alternate volume
               // header, in ascending order; a target too small to keep them apart is refused.
               "function Get-SakHfsHeaderWindows {\n"
               "  param([uint64]$TargetSizeBytes)\n"
               "  if ($TargetSizeBytes -lt [uint64]%3) { throw ('The raw target is {0} bytes, "
               "too small to hold the HFS+ volume header and its alternate in separate {1}-byte "
               "blocks; it needs at least {2} bytes.' -f $TargetSizeBytes, %2, %3) }\n"
               "  $alternateHeader = $TargetSizeBytes - [uint64]%1\n"
               "  $alternate = $alternateHeader - ($alternateHeader % [uint64]%2)\n"
               "  return @([pscustomobject]@{ offset = [uint64]0; length = [uint64]%2 }, "
               "[pscustomobject]@{ offset = $alternate; length = [uint64][Math]::Min([uint64]%2, "
               "$TargetSizeBytes - $alternate) })\n"
               "}\n"
               // Copies [Offset, Offset + Length) except the header windows, which
               // Write-SakHfsVolumeHeaders writes last.
               "function Copy-SakFileRangeExceptHeaders {\n"
               "  param([System.IO.FileStream]$SourceStream, [System.IO.FileStream]$TargetStream, "
               "[uint64]$Offset, [uint64]$Length, [object[]]$Windows)\n"
               "  $cursor = $Offset\n"
               "  $end = [uint64]($Offset + $Length)\n"
               "  foreach ($window in $Windows) {\n"
               "    $pieceEnd = [uint64][Math]::Min($end, [uint64]$window.offset)\n"
               "    if ($cursor -lt $pieceEnd) { Copy-SakFileRange -SourceStream $SourceStream "
               "-TargetStream $TargetStream -Offset $cursor -Length ($pieceEnd - $cursor) }\n"
               "    $cursor = [uint64][Math]::Max($cursor, [uint64]($window.offset + "
               "$window.length))\n"
               "  }\n"
               "  if ($cursor -lt $end) { Copy-SakFileRange -SourceStream $SourceStream "
               "-TargetStream $TargetStream -Offset $cursor -Length ($end - $cursor) }\n"
               "}\n"
               // Both header windows, from the staged image (a hole there reads as zeros), the
               // alternate first; the checked flush throws when the device did not take them.
               "function Write-SakHfsVolumeHeaders {\n"
               "  param([System.IO.FileStream]$SourceStream, [System.IO.FileStream]$TargetStream, "
               "[object[]]$Windows)\n"
               "  Copy-SakFileRange -SourceStream $SourceStream -TargetStream $TargetStream "
               "-Offset $Windows[1].offset -Length $Windows[1].length\n"
               "  Copy-SakFileRange -SourceStream $SourceStream -TargetStream $TargetStream "
               "-Offset $Windows[0].offset -Length $Windows[0].length\n"
               "  $TargetStream.Flush($true)\n"
               "}\n")
        .arg(uintArg(kHfsVolumeHeaderOffsetBytes),
             uintArg(kHfsHeaderWindowBytes),
             uintArg(kHfsMinimumHeaderTargetBytes));
}

QString hfsSparseImageWritebackCopyScript() {
    return QStringLiteral(
               "function Copy-SakSparseImageToRawTarget {\n"
               "  param([string]$ImagePath, [string]$RawTarget, [uint64]$TargetSizeBytes)\n"
               "  $windows = @(Get-SakHfsHeaderWindows -TargetSizeBytes $TargetSizeBytes)\n"
               // newfs_hfs, fsck_hfs, the staging copy and the file writer all leave the image
               // unflushed; a range the query then misses would keep the partition's old bytes,
               // and the read-back below checks only the ranges it was given.
               "  Sync-SakFileToDisk -Path $ImagePath\n"
               "  $ranges = @(Get-SakSparseAllocatedRanges -Path $ImagePath)\n"
               "  $source = [System.IO.File]::Open($ImagePath, [System.IO.FileMode]::Open, "
               "[System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)\n"
               // The partition is taken (locked, its file system dismounted) before the copy:
               // through the file system Windows mounts when a partition is opened, the last
               // sectors are out of reach and that file system could write over the copy.
               "  try { $target = [Sak.RawPartitionWrite]::Open($RawTarget) } "
               "catch { $source.Dispose(); throw }\n"
               "  $copiedBytes = [uint64]0\n"
               "  try {\n"
               "    $edgeBytes = [uint64][Math]::Min([uint64]%1, $TargetSizeBytes)\n"
               "    Write-SakZeroRange -TargetStream $target -Offset 0 -Length $edgeBytes\n"
               "    if ($TargetSizeBytes -gt $edgeBytes) { Write-SakZeroRange -TargetStream "
               "$target -Offset ($TargetSizeBytes - $edgeBytes) -Length $edgeBytes }\n"
               // The staging image is sized from the raw-target size, so no allocated range
               // can legitimately extend past it. A range that does indicates corruption or a
               // sizing bug: fail CLOSED instead of silently clipping (the old code just
               // counted $clippedRanges and continued, dropping filesystem data).
               "    foreach ($range in $ranges) {\n"
               "      if ([uint64]$range.offset -ge $TargetSizeBytes) { throw ('Staged HFS "
               "allocated range at offset {0} lies beyond raw target size {1}; refusing to "
               "clip filesystem data' -f $range.offset, $TargetSizeBytes) }\n"
               "      $rangeLength = [uint64]$range.length\n"
               "      $maxLength = $TargetSizeBytes - [uint64]$range.offset\n"
               "      if ($rangeLength -gt $maxLength) { throw ('Staged HFS allocated range at "
               "offset {0} length {1} exceeds raw target size {2}; refusing to clip filesystem "
               "data' -f $range.offset, $rangeLength, $TargetSizeBytes) }\n"
               "      if ($rangeLength -eq 0) { continue }\n"
               "      Copy-SakFileRangeExceptHeaders -SourceStream $source -TargetStream $target "
               "-Offset $range.offset -Length $rangeLength -Windows $windows\n"
               "      $copiedBytes += $rangeLength\n"
               "    }\n")
        .arg(uintArg(kHfsStaleSignatureClearBytes));
}

QString hfsSparseImageWritebackFinishScript() {
    return QStringLiteral(
        // The write barrier: everything but the headers reaches the device before either header
        // is written. Flush($true) throws when it fails, and nothing here catches it, so no
        // header is written after a failed flush.
        "    $target.Flush($true)\n"
        "    Write-SakHfsVolumeHeaders -SourceStream $source -TargetStream $target -Windows "
        "$windows\n"
        // Post-copy read-back: re-read every written range from the raw target and
        // compare it against the staged image so a torn/short write fails closed. This
        // is the verification the surrounding flow's comments assert must pass.
        "    foreach ($range in $ranges) {\n"
        "      $verifyLength = [uint64]$range.length\n"
        "      if ($verifyLength -eq 0) { continue }\n"
        "      Assert-SakFileRangeReadBack -SourceStream $source -TargetStream $target "
        "-Offset $range.offset -Length $verifyLength\n"
        "    }\n"
        "  } finally {\n"
        "    $source.Dispose()\n"
        "    $target.Dispose()\n"
        "  }\n"
        "  Write-Output ('Copied staged HFS image to raw target and verified read-back: "
        "ranges={0}; bytes={1}' -f $ranges.Count, $copiedBytes)\n"
        "}\n");
}

QString hfsSparseImageWritebackFunctionScript() {
    return hfsHeaderWindowFunctionsScript() + hfsSparseImageWritebackCopyScript() +
           hfsSparseImageWritebackFinishScript();
}

QString hfsRawTargetStagingFunctionScript() {
    return QStringLiteral(
               "function Copy-SakRawTargetToImage {\n"
               "  param([string]$RawTarget, [string]$ImagePath, [uint64]$SizeBytes)\n"
               "  $source = [System.IO.File]::Open($RawTarget, [System.IO.FileMode]::Open, "
               "[System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)\n"
               "  $target = [System.IO.File]::Open($ImagePath, [System.IO.FileMode]::Open, "
               "[System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::ReadWrite)\n"
               "  $buffer = New-Object byte[] ([int]%1)\n"
               "  $copiedBytes = [uint64]0\n"
               "  try {\n"
               "    $remaining = $SizeBytes\n"
               "    while ($remaining -gt 0) {\n"
               "      $chunk = [int][Math]::Min([uint64]$buffer.Length, $remaining)\n"
               "      $read = $source.Read($buffer, 0, $chunk)\n"
               "      if ($read -le 0) { throw 'Raw HFS target read ended before staged copy "
               "completed.' }\n"
               "      if (-not (Test-SakZeroBuffer -Buffer $buffer -Count $read)) {\n"
               "        $target.Write($buffer, 0, $read)\n"
               "        $copiedBytes += [uint64]$read\n"
               "      } else {\n"
               "        [void]$target.Seek([int64]$read, [System.IO.SeekOrigin]::Current)\n"
               "      }\n"
               "      $remaining -= [uint64]$read\n"
               "    }\n"
               "    $target.Flush()\n"
               "  } finally {\n"
               "    $source.Dispose()\n"
               "    $target.Dispose()\n"
               "  }\n"
               "  Write-Output ('Copied raw HFS target into sparse staging image: "
               "nonzero_bytes={0}' "
               "-f $copiedBytes)\n"
               "}\n")
        .arg(uintArg(kHfsStagedCopyBufferBytes));
}

QString hfsRepairFunctionScript() {
    return QStringLiteral(
        "function Invoke-SakHfsRepairUntilClean {\n"
        "  param([string]$FsckPath, [string]$ExpectedHash, [string]$ImagePath, "
        "[string]$FileSystem, [switch]$AllowJournaledIncomplete)\n"
        "  $isHfsx = $FileSystem -ieq 'hfsx'\n"
        "  $allowIncomplete = $isHfsx -or [bool]$AllowJournaledIncomplete\n"
        "  $repairCodes = if ($allowIncomplete) { @(0, 8) } else { @(0) }\n"
        "  $checkCodes = if ($allowIncomplete) { @(0, 8) } else { @(0) }\n"
        "  [void](Invoke-SakCheckedHfsTool -Name 'fsck_hfs repair' -FilePath $FsckPath "
        "-ExpectedHash $ExpectedHash -Arguments @('-p', '-f', $ImagePath) "
        "-AcceptedExitCodes $repairCodes)\n"
        "  $checkExit = Invoke-SakCheckedHfsTool -Name 'fsck_hfs final check' "
        "-FilePath $FsckPath -ExpectedHash $ExpectedHash -Arguments @('-n', '-f', $ImagePath) "
        "-AcceptedExitCodes $checkCodes\n"
        "  if ($isHfsx -and [int]$checkExit -ne 0) {\n"
        "    [void](Invoke-SakCheckedHfsTool -Name 'fsck_hfs repair retry' -FilePath $FsckPath "
        "-ExpectedHash $ExpectedHash -Arguments @('-p', '-f', $ImagePath) "
        "-AcceptedExitCodes @(0))\n"
        "    [void](Invoke-SakCheckedHfsTool -Name 'fsck_hfs final retry check' "
        "-FilePath $FsckPath -ExpectedHash $ExpectedHash -Arguments @('-n', '-f', $ImagePath) "
        "-AcceptedExitCodes @(0))\n"
        "  } elseif ($AllowJournaledIncomplete -and [int]$checkExit -eq 8) {\n"
        "    Write-Output 'fsck_hfs returned journaled/incomplete verification code 8; "
        "continuing because HFS file mutation explicitly allowed journaled staging and "
        "post-copy read-back must still pass.'\n"
        "  } elseif ([int]$checkExit -ne 0) {\n"
        "    exit ([int]$checkExit)\n"
        "  }\n"
        "}\n");
}

QString hfsStagedFunctionsScript() {
    // The write-back opens the partition with [Sak.RawPartitionWrite], from the program's DLL.
    return PartitionScriptBuilder::scriptTypesLoaderScript() +
           temporaryPathCleanupFunctionScript() + hfsCheckedToolFunctionScript() +
           hfsSparseFileFunctionsScript() + hfsVolumeStagingSizeFunctionScript() +
           hfsRangeCopyFunctionsScript() + hfsSparseImageWritebackFunctionScript() +
           hfsRawTargetStagingFunctionScript() + hfsRepairFunctionScript();
}

QString hfsStagedImagePathScript(const QString& prefix) {
    return QStringLiteral(
               "$stagedImagePath = Join-Path ([System.IO.Path]::GetTempPath()) "
               "('%1-' + [guid]::NewGuid().ToString('N') + '.img')\n"
               "$stagedImageOwned = $false\n")
        .arg(prefix);
}

PartitionScript buildStagedHfsFormatScript(
    const PartitionOperation& operation,
    const ExternalFileSystemToolScriptRequest& request,
    const PartitionFileSystemToolResolution& formatResolution,
    const PartitionFileSystemToolResolution& fsckResolution,
    const QString& rawTargetPath) {
    PartitionScript out;
    out.preview = request.preview + QStringLiteral(" using sparse staging");
    const QStringList formatArgs = request.command.arguments;
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 accessPathsOffTarget(operation) + hfsStagedFunctionsScript() +
                 QStringLiteral(
                     "$targetPath = %1\n"
                     "$targetSizeBytes = [uint64]$p.Size\n")
                     .arg(PartitionScriptBuilder::quotePowerShell(rawTargetPath)) +
                 hfsStagedImagePathScript(QStringLiteral("sak-hfs-format")) +
                 QStringLiteral(
                     "try {\n"
                     "  New-SakSparseImageFile -Path $stagedImagePath -SizeBytes $targetSizeBytes\n"
                     "  $formatArgs = %1\n"
                     "  [void](Invoke-SakCheckedHfsTool -Name 'newfs_hfs format' -FilePath %2 "
                     "-ExpectedHash %3 -Arguments $formatArgs -AcceptedExitCodes @(0))\n"
                     "  Invoke-SakHfsRepairUntilClean -FsckPath %4 -ExpectedHash %5 "
                     "-ImagePath $stagedImagePath -FileSystem %6\n"
                     "  Copy-SakSparseImageToRawTarget -ImagePath $stagedImagePath -RawTarget "
                     "$targetPath -TargetSizeBytes $targetSizeBytes\n"
                     "} finally {\n"
                     "  Remove-SakTemporaryPath $stagedImagePath\n"
                     "}\n"
                     "Update-HostStorageCache -ErrorAction Stop\n")
                     .arg(powerShellArrayLiteralWithTrailingExpression(
                              formatArgs, QStringLiteral("$stagedImagePath")),
                          PartitionScriptBuilder::quotePowerShell(
                              QDir::toNativeSeparators(formatResolution.tool_path)),
                          PartitionScriptBuilder::quotePowerShell(
                              formatResolution.tool.binary_sha256.toLower()),
                          PartitionScriptBuilder::quotePowerShell(
                              QDir::toNativeSeparators(fsckResolution.tool_path)),
                          PartitionScriptBuilder::quotePowerShell(
                              fsckResolution.tool.binary_sha256.toLower()),
                          PartitionScriptBuilder::quotePowerShell(request.command.file_system)) +
                 nonWindowsTypeForTarget(operation, request.command.file_system);
    out.dry_run_script = out.preview + QStringLiteral("\nStage HFS image with ") +
                         PartitionScriptBuilder::quotePowerShell(formatResolution.tool_path) +
                         QStringLiteral("; copy sparse ranges to ") +
                         PartitionScriptBuilder::quotePowerShell(rawTargetPath);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript buildStagedHfsRepairScript(const PartitionOperation& operation,
                                           const ExternalFileSystemToolScriptRequest& request,
                                           const PartitionFileSystemToolResolution& fsckResolution,
                                           const QString& rawTargetPath) {
    PartitionScript out;
    out.preview = request.preview + QStringLiteral(" using sparse staging");
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        hfsStagedFunctionsScript() +
        QStringLiteral(
            "$targetPath = %1\n"
            "$targetSizeBytes = [uint64]$p.Size\n")
            .arg(PartitionScriptBuilder::quotePowerShell(rawTargetPath)) +
        hfsStagedImagePathScript(QStringLiteral("sak-hfs-repair")) +
        QStringLiteral(
            "$stagingRequiredBytes = Get-SakHfsAllocatedBytes -RawTarget $targetPath "
            "-PartitionSizeBytes $targetSizeBytes\n"
            "try {\n"
            "  New-SakSparseImageFile -Path $stagedImagePath -SizeBytes $targetSizeBytes "
            "-RequiredBytes $stagingRequiredBytes\n"
            "  Copy-SakRawTargetToImage -RawTarget $targetPath -ImagePath $stagedImagePath "
            "-SizeBytes $targetSizeBytes\n"
            "  Invoke-SakHfsRepairUntilClean -FsckPath %1 -ExpectedHash %2 "
            "-ImagePath $stagedImagePath -FileSystem %3\n"
            "  Copy-SakSparseImageToRawTarget -ImagePath $stagedImagePath -RawTarget "
            "$targetPath -TargetSizeBytes $targetSizeBytes\n"
            "} finally {\n"
            "  Remove-SakTemporaryPath $stagedImagePath\n"
            "}\n"
            "Update-HostStorageCache -ErrorAction Stop\n")
            .arg(PartitionScriptBuilder::quotePowerShell(
                     QDir::toNativeSeparators(fsckResolution.tool_path)),
                 PartitionScriptBuilder::quotePowerShell(
                     fsckResolution.tool.binary_sha256.toLower()),
                 PartitionScriptBuilder::quotePowerShell(request.command.file_system));
    out.dry_run_script = out.preview + QStringLiteral("\nStage raw HFS target, repair with ") +
                         PartitionScriptBuilder::quotePowerShell(fsckResolution.tool_path) +
                         QStringLiteral(", copy sparse ranges back to ") +
                         PartitionScriptBuilder::quotePowerShell(rawTargetPath);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

bool isHfsFormatRequest(const ExternalFileSystemToolScriptRequest& request) {
    return request.operation_name == PartitionFileSystemToolRunner::formatOperation() &&
           request.command.tool_id == QStringLiteral("newfs_hfs");
}

bool isHfsRepairRequest(const ExternalFileSystemToolScriptRequest& request) {
    return request.operation_name == PartitionFileSystemToolRunner::repairOperation() &&
           request.command.tool_id == QStringLiteral("fsck_hfs");
}

bool isHfsReadOnlyCheckRequest(const ExternalFileSystemToolScriptRequest& request) {
    return request.operation_name == PartitionFileSystemToolRunner::readOnlyCheckOperation() &&
           request.command.tool_id == QStringLiteral("fsck_hfs");
}

// fsck_hfs opens a block device or a file, nothing else: given the partition's Windows path it
// says "Device is not a block device" and exits 8, so every read-only HFS+ and HFSX check failed
// on a healthy volume (operation proof, merged build 9170b149, F28). The check reads the partition
// into a sparse image, as the repair does, checks the image with fsck_hfs -n -f, and writes
// nothing back. The image is in the run folder (TEMP, which S.A.K. sets to it), and a run folder
// on a FAT32 or exFAT drive is refused before anything is read (Assert-SakStagingVolume).
PartitionScript buildStagedHfsReadOnlyCheckScript(
    const PartitionOperation& operation,
    const ExternalFileSystemToolScriptRequest& request,
    const PartitionFileSystemToolResolution& fsck_resolution,
    const QString& raw_target_path) {
    PartitionScript out;
    out.preview = request.preview + QStringLiteral(" using sparse staging");
    const QString fsck_path = PartitionScriptBuilder::quotePowerShell(
        QDir::toNativeSeparators(fsck_resolution.tool_path));
    const QString fsck_hash =
        PartitionScriptBuilder::quotePowerShell(fsck_resolution.tool.binary_sha256.toLower());
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        hfsStagedFunctionsScript() +
        QStringLiteral(
            "$targetPath = %1\n"
            "$targetSizeBytes = [uint64]$p.Size\n")
            .arg(PartitionScriptBuilder::quotePowerShell(raw_target_path)) +
        hfsStagedImagePathScript(QStringLiteral("sak-hfs-check")) +
        QStringLiteral(
            "$stagingRequiredBytes = Get-SakHfsAllocatedBytes -RawTarget $targetPath "
            "-PartitionSizeBytes $targetSizeBytes\n"
            "try {\n"
            "  New-SakSparseImageFile -Path $stagedImagePath -SizeBytes $targetSizeBytes "
            "-RequiredBytes $stagingRequiredBytes\n"
            "  Copy-SakRawTargetToImage -RawTarget $targetPath -ImagePath $stagedImagePath "
            "-SizeBytes $targetSizeBytes\n"
            "  [void](Invoke-SakCheckedHfsTool -Name 'fsck_hfs read-only check' -FilePath %1 "
            "-ExpectedHash %2 -Arguments @('-n', '-f', $stagedImagePath) "
            "-AcceptedExitCodes @(0))\n"
            "} finally {\n"
            "  Remove-SakTemporaryPath $stagedImagePath\n"
            "}\n")
            .arg(fsck_path, fsck_hash);
    out.dry_run_script = out.preview + QStringLiteral("\nStage raw HFS target, check with ") +
                         PartitionScriptBuilder::quotePowerShell(fsck_resolution.tool_path) +
                         QStringLiteral(" -n -f on the staged image; nothing is written to ") +
                         PartitionScriptBuilder::quotePowerShell(raw_target_path);
    // Staging reads the partition's whole data, as the repair's does.
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

}  // namespace

static PartitionFileSystemToolResolution resolveFsckHfsTool(const QString& manifestPath,
                                                            const QString& toolsRoot,
                                                            const QString& fileSystem) {
    return PartitionFileSystemToolRunner::resolveApprovedTool(
        manifestPath,
        toolsRoot,
        QStringLiteral("fsck_hfs"),
        PartitionFileSystemToolRunner::repairOperation(),
        fileSystem);
}

namespace {

struct StagedRawHfsScriptRequest {
    const PartitionOperation* operation{nullptr};
    const ExternalFileSystemToolScriptRequest* request{nullptr};
    QString manifest_path;
    QString tools_root;
    const PartitionFileSystemToolResolution* resolution{nullptr};
    QString raw_target_path;
};

std::optional<PartitionScript> maybeBuildStagedRawHfsScript(
    const StagedRawHfsScriptRequest& input) {
    const auto& request = *input.request;
    if (!isNativeRawDevicePath(input.raw_target_path) ||
        !isHfsToolFileSystem(request.command.file_system)) {
        return std::nullopt;
    }
    if (isHfsRepairRequest(request)) {
        return buildStagedHfsRepairScript(
            *input.operation, request, *input.resolution, input.raw_target_path);
    }
    if (isHfsReadOnlyCheckRequest(request)) {
        return buildStagedHfsReadOnlyCheckScript(
            *input.operation, request, *input.resolution, input.raw_target_path);
    }
    if (!isHfsFormatRequest(request)) {
        return std::nullopt;
    }

    const auto repairResolution =
        resolveFsckHfsTool(input.manifest_path, input.tools_root, request.command.file_system);
    if (!repairResolution.ok) {
        return invalidPartitionScript(repairResolution.blockers.join(QStringLiteral("; ")));
    }
    return buildStagedHfsFormatScript(
        *input.operation, request, *input.resolution, repairResolution, input.raw_target_path);
}

struct ExternalToolPostScript {
    QString script{};
    QStringList blockers{};
};

ExternalToolPostScript hfsPostFormatRepairScript(const ExternalFileSystemToolScriptRequest& request,
                                                 const QString& manifestPath,
                                                 const QString& toolsRoot) {
    if (!isHfsFormatRequest(request) || request.command.arguments.isEmpty()) {
        return {};
    }

    const auto repairResolution =
        resolveFsckHfsTool(manifestPath, toolsRoot, request.command.file_system);
    if (!repairResolution.ok) {
        return {.blockers = repairResolution.blockers};
    }

    const QStringList repairArguments = {QStringLiteral("-p"),
                                         QStringLiteral("-f"),
                                         request.command.arguments.constLast()};
    return {
        .script =
            QStringLiteral(
                "$postToolPath = %1\n"
                "$postExpectedHash = %2\n"
                "$postActualHash = (Get-FileHash -LiteralPath $postToolPath -Algorithm "
                "SHA256).Hash."
                "ToLowerInvariant()\n"
                "if ($postActualHash -ne $postExpectedHash) { throw 'Filesystem post-format tool "
                "hash mismatch' }\n"
                "$postToolArgs = %3\n"
                "Write-Output ('Running approved post-format filesystem tool: {0} {1}' -f "
                "$postToolPath, ($postToolArgs -join ' '))\n"
                // Stop relaxed for the native call only, as in Invoke-SakFilesystemTool.
                "$oldPreference = $ErrorActionPreference\n"
                "$ErrorActionPreference = 'Continue'\n"
                "try { $postOutput = & $postToolPath @postToolArgs 2>&1; $postToolExitCode = "
                "[int]$LASTEXITCODE } finally { $ErrorActionPreference = $oldPreference }\n"
                "$postOutput | ForEach-Object { Write-Output ([string]$_) }\n"
                "Write-Output ('Post-format filesystem tool exit code: {0}' -f $postToolExitCode)\n"
                "if ($postToolExitCode -ne 0) { exit $postToolExitCode }\n")
                .arg(PartitionScriptBuilder::quotePowerShell(
                         QDir::toNativeSeparators(repairResolution.tool_path)),
                     PartitionScriptBuilder::quotePowerShell(
                         repairResolution.tool.binary_sha256.toLower()),
                     powerShellArrayLiteral(repairArguments)),
    };
}

QString newPartitionCommandScript(const PartitionOperation& operation,
                                  const CreateScriptSpec& spec,
                                  const QString& driveArg) {
    return QStringLiteral("$p = New-Partition -DiskNumber %1 -Size %2%3%4%5\n")
        .arg(operation.target.disk_number.value())
        .arg(uintArg(spec.size))
        .arg(driveArg, partitionTypeArg(operation), createOffsetArg(operation));
}

}  // namespace

QHash<int, PartitionScriptBuilder::Builder> PartitionScriptBuilder::buildOperationDispatchTable() {
    QHash<int, Builder> builders;
    appendCoreBuilders(&builders);
    appendLayoutBuilders(&builders);
    appendCloneAndMaintenanceBuilders(&builders);
    appendAdvancedBuilders(&builders);
    return builders;
}

void PartitionScriptBuilder::appendCoreBuilders(QHash<int, Builder>* builders) {
    builders->insert(static_cast<int>(PartitionOperationType::Create),
                     &PartitionScriptBuilder::buildCreateScript);
    builders->insert(static_cast<int>(PartitionOperationType::Delete),
                     &PartitionScriptBuilder::buildDeleteScript);
    builders->insert(static_cast<int>(PartitionOperationType::Format),
                     &PartitionScriptBuilder::buildFormatScript);
    builders->insert(static_cast<int>(PartitionOperationType::SetDriveLetter),
                     &PartitionScriptBuilder::buildSetDriveLetterScript);
    builders->insert(static_cast<int>(PartitionOperationType::SetPartitionLabel),
                     &PartitionScriptBuilder::buildSetPartitionLabelScript);
    builders->insert(static_cast<int>(PartitionOperationType::CheckFileSystem),
                     &PartitionScriptBuilder::buildCheckFileSystemScript);
    builders->insert(static_cast<int>(PartitionOperationType::SurfaceTest),
                     &PartitionScriptBuilder::buildSurfaceTestScript);
}

void PartitionScriptBuilder::appendLayoutBuilders(QHash<int, Builder>* builders) {
    builders->insert(static_cast<int>(PartitionOperationType::PartitionRecoveryScan),
                     &PartitionScriptBuilder::buildPartitionRecoveryScanScript);
    builders->insert(static_cast<int>(PartitionOperationType::RestoreRecoveredPartition),
                     &PartitionScriptBuilder::buildRestoreRecoveredPartitionScript);
    builders->insert(static_cast<int>(PartitionOperationType::SetPartitionHidden),
                     &PartitionScriptBuilder::buildSetPartitionHiddenScript);
    builders->insert(static_cast<int>(PartitionOperationType::SetPartitionActive),
                     &PartitionScriptBuilder::buildSetPartitionActiveScript);
    builders->insert(static_cast<int>(PartitionOperationType::SetPartitionTypeId),
                     &PartitionScriptBuilder::buildSetPartitionTypeIdScript);
    builders->insert(static_cast<int>(PartitionOperationType::InitializeDisk),
                     &PartitionScriptBuilder::buildInitializeDiskScript);
    builders->insert(static_cast<int>(PartitionOperationType::DeleteAllPartitions),
                     &PartitionScriptBuilder::buildDeleteAllPartitionsScript);
    builders->insert(static_cast<int>(PartitionOperationType::Resize),
                     &PartitionScriptBuilder::buildResizeScript);
    builders->insert(static_cast<int>(PartitionOperationType::AllocateFreeSpace),
                     &PartitionScriptBuilder::buildAllocateFreeSpaceScript);
    builders->insert(static_cast<int>(PartitionOperationType::ConvertPartitionStyle),
                     &PartitionScriptBuilder::buildConvertStyleScript);
    builders->insert(static_cast<int>(PartitionOperationType::Merge),
                     &PartitionScriptBuilder::buildMergeScript);
    builders->insert(static_cast<int>(PartitionOperationType::Split),
                     &PartitionScriptBuilder::buildSplitScript);
}

void PartitionScriptBuilder::appendCloneAndMaintenanceBuilders(QHash<int, Builder>* builders) {
    builders->insert(static_cast<int>(PartitionOperationType::MigrateOs),
                     &PartitionScriptBuilder::buildOsMigrationScript);
    for (const auto type : {
             PartitionOperationType::CloneDisk,
             PartitionOperationType::ClonePartition,
             PartitionOperationType::CreateImage,
             PartitionOperationType::RestoreImage,
         }) {
        builders->insert(static_cast<int>(type), &PartitionScriptBuilder::buildCloneOrImageScript);
    }
    builders->insert(static_cast<int>(PartitionOperationType::RepairBoot),
                     &PartitionScriptBuilder::buildBootRepairScript);
    builders->insert(static_cast<int>(PartitionOperationType::OptimizeSsd),
                     &PartitionScriptBuilder::buildOptimizeSsdScript);
    builders->insert(static_cast<int>(PartitionOperationType::DefragVolume),
                     &PartitionScriptBuilder::buildDefragVolumeScript);
    builders->insert(static_cast<int>(PartitionOperationType::ConvertFileSystem),
                     &PartitionScriptBuilder::buildConvertFileSystemScript);
    builders->insert(static_cast<int>(PartitionOperationType::ChangeClusterSize),
                     &PartitionScriptBuilder::buildChangeClusterSizeScript);
}

void PartitionScriptBuilder::appendAdvancedBuilders(QHash<int, Builder>* builders) {
    for (const auto type : {PartitionOperationType::BitLockerUnlock,
                            PartitionOperationType::BitLockerSuspend,
                            PartitionOperationType::BitLockerResume}) {
        builders->insert(static_cast<int>(type), &PartitionScriptBuilder::buildBitLockerScript);
    }
    for (const auto type : {PartitionOperationType::WipePartition,
                            PartitionOperationType::WipeDisk,
                            PartitionOperationType::WipeFreeSpace}) {
        builders->insert(static_cast<int>(type), &PartitionScriptBuilder::buildWipeScript);
    }
    builders->insert(static_cast<int>(PartitionOperationType::MovePartition),
                     &PartitionScriptBuilder::buildMovePartitionScript);
    builders->insert(static_cast<int>(PartitionOperationType::ConvertPrimaryLogical),
                     &PartitionScriptBuilder::buildConvertPrimaryLogicalScript);
    builders->insert(static_cast<int>(PartitionOperationType::ChangeVolumeSerialNumber),
                     &PartitionScriptBuilder::buildChangeVolumeSerialNumberScript);
    builders->insert(static_cast<int>(PartitionOperationType::ConvertDynamicDiskToBasic),
                     &PartitionScriptBuilder::buildConvertDynamicDiskToBasicScript);
    builders->insert(static_cast<int>(PartitionOperationType::SanitizeDisk),
                     &PartitionScriptBuilder::buildSanitizeDiskScript);
    for (const auto type : {PartitionOperationType::ApfsWriteRootFile,
                            PartitionOperationType::ApfsPatchRootFile,
                            PartitionOperationType::ApfsPatchRootDirectoryFile,
                            PartitionOperationType::ApfsDeleteRootFile,
                            PartitionOperationType::ApfsWriteRootDirectoryFile,
                            PartitionOperationType::ApfsDeleteRootDirectoryFile,
                            PartitionOperationType::ApfsCreateRootDirectory,
                            PartitionOperationType::ApfsDeleteRootDirectory,
                            PartitionOperationType::ApfsChangeVolumeLabel}) {
        builders->insert(static_cast<int>(type),
                         &PartitionScriptBuilder::buildApfsRootFileMutationScript);
    }
    for (const auto type : {PartitionOperationType::ApfsSnapshotCreate,
                            PartitionOperationType::ApfsSnapshotDelete,
                            PartitionOperationType::ApfsSnapshotRevert}) {
        builders->insert(static_cast<int>(type), &PartitionScriptBuilder::buildApfsSnapshotScript);
    }
    for (const auto type : {PartitionOperationType::ApfsCloneRootFile,
                            PartitionOperationType::ApfsHardlinkRootFile,
                            PartitionOperationType::ApfsResizeContainer}) {
        builders->insert(static_cast<int>(type),
                         &PartitionScriptBuilder::buildApfsCloneHardlinkResizeScript);
    }
    for (const auto type : {PartitionOperationType::HfsOverwriteFile,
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
                            PartitionOperationType::HfsDeleteHardlink}) {
        builders->insert(static_cast<int>(type),
                         &PartitionScriptBuilder::buildHfsFileMutationScript);
    }
}

PartitionScript PartitionScriptBuilder::buildScript(const PartitionOperation& operation) const {
    static const QHash<int, Builder> kBuilders = buildOperationDispatchTable();
    const auto builder = kBuilders.constFind(static_cast<int>(operation.type));
    auto script = builder == kBuilders.constEnd()
                      ? invalidScript(QStringLiteral("Unsupported partition operation"))
                      : (this->*builder.value())(operation);
    return addDiskIdentityGuards(std::move(script), operation);
}

QString PartitionScriptBuilder::scriptTypesLoaderScript() {
    const QString dll =
        QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath())
                                     .filePath(QStringLiteral("sak_script_types.dll")));
    return QStringLiteral(
               "if (-not ('Sak.SafeFiles' -as [type])) { "
               "[void][System.Reflection.Assembly]::Load("
               "[System.IO.File]::ReadAllBytes(%1)) }\n")
        .arg(quotePowerShell(dll));
}

QString PartitionScriptBuilder::removePartitionAccessPathsScript(const QString& disk,
                                                                 const QString& partition) {
    return QStringLiteral(
               "$sakTypeDisk = [uint32](%1)\n"
               "$sakTypeNumber = [uint32](%2)\n"
               "$sakTyped = Get-Partition -DiskNumber $sakTypeDisk -PartitionNumber "
               "$sakTypeNumber -ErrorAction Stop\n"
               "foreach ($sakAccessPath in @($sakTyped.AccessPaths)) {\n"
               "  if (-not [string]::IsNullOrWhiteSpace($sakAccessPath) -and "
               "-not ([string]$sakAccessPath).StartsWith('\\\\?\\Volume{')) {\n"
               "    Remove-PartitionAccessPath -DiskNumber $sakTypeDisk -PartitionNumber "
               "$sakTypeNumber -AccessPath $sakAccessPath -ErrorAction Stop\n"
               "    Write-Output ('Removed the partition''s access path {0}' -f $sakAccessPath)\n"
               "  }\n"
               "}\n")
        .arg(disk, partition);
}

QString PartitionScriptBuilder::nonWindowsPartitionTypeScript(const QString& file_system,
                                                              const QString& disk,
                                                              const QString& partition) {
    const auto type = nonWindowsPartitionType(file_system);
    if (!type) {
        return {};
    }
    // Letters and folder paths first (again: the format may have brought one back), while
    // Windows still has the volume they name; the type change then takes the volume away
    // (Windows would otherwise keep the letter for it).
    return removePartitionAccessPathsScript(disk, partition) +
           QStringLiteral(
               "$sakPartitionTable = [string](Get-Disk -Number $sakTypeDisk -ErrorAction "
               "Stop).PartitionStyle\n"
               "if ($sakPartitionTable -eq 'GPT') {\n"
               "  Set-Partition -DiskNumber $sakTypeDisk -PartitionNumber $sakTypeNumber -GptType "
               "%1 -ErrorAction Stop\n"
               "} elseif ($sakPartitionTable -eq 'MBR') {\n"
               "  Set-Partition -DiskNumber $sakTypeDisk -PartitionNumber $sakTypeNumber -MbrType "
               "%2 -ErrorAction Stop\n"
               "} else {\n"
               "  throw ('Disk {0} has no partition table ({1}), so the partition type could not "
               "be set' -f $sakTypeDisk, $sakPartitionTable)\n"
               "}\n"
               "Write-Output ('Partition type set for %3 ({0} {1}), so Windows does not offer to "
               "format it' -f $sakPartitionTable, $(if ($sakPartitionTable -eq 'GPT') { %1 } else "
               "{ %2 }))\n")
               .arg(quotePowerShell(type->gpt))
               .arg(type->mbr)
               .arg(QString(file_system).replace(QLatin1Char('\''), QStringLiteral("''")));
}

QString PartitionScriptBuilder::windowsDataPartitionTypeScript(const QString& file_system,
                                                               const QString& disk,
                                                               const QString& partition) {
    QStringList gptTypes;
    for (const QString& type : nonWindowsGptTypes()) {
        gptTypes.append(quotePowerShell(type));
    }
    const bool fat32 = file_system.trimmed().compare(QStringLiteral("FAT32"),
                                                     Qt::CaseInsensitive) == 0;
    return QStringLiteral(
               "$sakTypeDisk = [uint32](%1)\n"
               "$sakTypeNumber = [uint32](%2)\n"
               "$sakTyped = Get-Partition -DiskNumber $sakTypeDisk -PartitionNumber "
               "$sakTypeNumber -ErrorAction Stop\n"
               "$sakTypeSet = $false\n"
               "if (@(%3) -contains ([string]$sakTyped.GptType).ToLowerInvariant()) {\n"
               "  Set-Partition -DiskNumber $sakTypeDisk -PartitionNumber $sakTypeNumber -GptType "
               "'{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}' -ErrorAction Stop\n"
               "  $sakTypeSet = $true\n"
               "} elseif (@(%4, %5, %6) -contains [int]$sakTyped.MbrType) {\n"
               "  Set-Partition -DiskNumber $sakTypeDisk -PartitionNumber $sakTypeNumber -MbrType "
               "%7 -ErrorAction Stop\n"
               "  $sakTypeSet = $true\n"
               "}\n"
               "if ($sakTypeSet) {\n"
               "  Write-Output 'The partition had a Linux or Apple partition type, so Windows had "
               "no volume to format on it: set it back to a Windows data partition'\n"
               "  $sakTypeVolume = $null\n"
               "  for ($sakTry = 0; $sakTry -lt %8 -and -not $sakTypeVolume; $sakTry++) {\n"
               "    if ($sakTry -gt 0) { Start-Sleep -Milliseconds %9 }\n"
               "    Update-HostStorageCache -ErrorAction Stop\n"
               "    try { $sakTypeVolume = Get-Partition -DiskNumber $sakTypeDisk -PartitionNumber "
               "$sakTypeNumber -ErrorAction Stop | Get-Volume -ErrorAction Stop } catch { "
               "$sakTypeVolume = $null }\n"
               "  }\n"
               "  if (-not $sakTypeVolume) { throw 'Windows made no volume on the partition after "
               "its type was set back to a Windows data partition, so it cannot format it' }\n"
               "}\n")
        .arg(disk, partition, gptTypes.join(QStringLiteral(", ")))
        .arg(kMbrTypeLinux)
        .arg(kMbrTypeLinuxSwap)
        .arg(kMbrTypeApple)
        .arg(fat32 ? kMbrTypeFat32Lba : kMbrTypeWindowsData)
        .arg(kVolumeAppearAttempts)
        .arg(kVolumeAppearDelayMs);
}

// The drive is held in a variable, since @p drive may be $_ of an enclosing pipeline.
QString PartitionScriptBuilder::volumeScanTargetStatement(const QString& drive) {
    return QStringLiteral(
               "$sakScanDrive = %1; $sakScanVerdict = $null; $sakScanVolume = Get-Volume "
               "-DriveLetter $sakScanDrive -ErrorAction Stop; $sakScanRemovableNtfs = "
               "$sakScanVolume.FileSystem -eq 'NTFS' -and [string]$sakScanVolume.DriveType -eq "
               "'Removable'")
        .arg(drive);
}

// A Storage cmdlet given -Verbose no longer stops on $ErrorActionPreference, so the scan says
// -ErrorAction Stop itself. Windows' own words for a snapshot it could not take end "Run an
// offline scan and fix.", advice a read-only check does not pass on as its own.
QString PartitionScriptBuilder::onlineVolumeScanStatement(const QString& result_variable,
                                                          bool verbose) {
    return QStringLiteral(
               "try { %1Repair-Volume -DriveLetter $sakScanDrive -Scan%2 -ErrorAction Stop } "
               "catch { if (\"$($_.FullyQualifiedErrorId)\" -like 'StorageWMI 43012*') { throw "
               "('Windows could not take the snapshot it reads {0}: through, so {0}: was not "
               "checked. Nothing was changed.' -f $sakScanDrive) }; throw }")
        .arg(result_variable.isEmpty() ? QString() : result_variable + QStringLiteral(" = "),
             verbose ? QStringLiteral(" -Verbose") : QString());
}

// The lock's refusal is Sak.ScanVolumeLock's own sentence, unwrapped from PowerShell's account of
// the call ("Exception calling ..."). chkdsk's output is captured with Stop relaxed for the call,
// as the bundled tools' is: under Stop a line on stderr would be a NativeCommandError, and the
// exit code is read before anything else runs. Read only, it ends "Errors found.  CHKDSK cannot
// continue in read-only mode." on a damaged volume (testpc1's stick, 2026-11-13).
QString PartitionScriptBuilder::readOnlyVolumeCheckStatement() {
    return QStringLiteral(
               "$sakScanVerdict = 'NotChecked'; if ($sakScanRemovableNtfs) { %1; try { "
               "[void][Sak.ScanVolumeLock]::LockAndDismount($sakScanDrive) } catch { throw $(if "
               "($_.Exception.InnerException) { $_.Exception.InnerException.Message } else { "
               "$_.Exception.Message }) } }; $sakScanPreference = $ErrorActionPreference; "
               "$ErrorActionPreference = 'Continue'; try { $sakScanOutput = & "
               "([Environment]::SystemDirectory + '\\chkdsk.exe') ('{0}:' -f $sakScanDrive) 2>&1; "
               "$sakScanExit = [int]$LASTEXITCODE } finally { $ErrorActionPreference = "
               "$sakScanPreference }; $sakScanLines = @($sakScanOutput | ForEach-Object { "
               "([string]$_).Trim() } | Where-Object { $_ }); $sakScanLines | ForEach-Object { "
               "Write-Output $_ }; if ($sakScanExit -ne 0) { if (($sakScanLines -join ' ') -match "
               "'found problems|found errors|errors found|is corrupt') { $sakScanVerdict = "
               "'Problems'; throw ('chkdsk found problems on {0}: Reading only, it fixed none of "
               "them (exit {1}).' -f $sakScanDrive, $sakScanExit) }; throw ('chkdsk could not "
               "check {0}: (exit {1}): {2}' -f $sakScanDrive, $sakScanExit, ($sakScanLines | "
               "Select-Object -Last 1)) }; $sakScanVerdict = 'None'")
        .arg(scriptTypesLoaderScript().trimmed());
}

QString PartitionScriptBuilder::quotePowerShell(const QString& value) {
    return QStringLiteral("'") + QString(value).replace(QStringLiteral("'"), QStringLiteral("''")) +
           QStringLiteral("'");
}

bool PartitionScriptBuilder::isValidDriveLetter(const QString& value) {
    // A Windows drive letter is strictly an ASCII A-Z. QChar::isLetter() would also
    // accept Unicode letters (e.g. Cyrillic Ye, U+0415), which are not valid mount points and
    // could smuggle a homoglyph past letter-based gates; reject anything non-ASCII.
    if (value.size() != 1) {
        return false;
    }
    const char16_t code = value.at(0).unicode();
    return (code >= u'A' && code <= u'Z') || (code >= u'a' && code <= u'z');
}

bool PartitionScriptBuilder::isSupportedFileSystem(const QString& value) {
    const QString fs = value.trimmed().toUpper();
    return fs == QStringLiteral("NTFS") || fs == QStringLiteral("FAT32") ||
           fs == QStringLiteral("EXFAT") || fs == QStringLiteral("REFS");
}

PartitionScript PartitionScriptBuilder::invalidScript(const QString& blocker) {
    PartitionScript script;
    script.blockers.append(blocker);
    return script;
}

PartitionScript PartitionScriptBuilder::buildCreateScript(
    const PartitionOperation& operation) const {
    const CreateScriptSpec spec = createScriptSpec(operation);
    const QString blocker = validateCreateScriptSpec(operation, spec);
    if (!blocker.isEmpty()) {
        return invalidScript(blocker);
    }

    // What Format-Volume would refuse is refused here, before anything is created (the edition
    // and the disk's sector size are checked by the script).
    if (const QString format_blocker = windowsFormatChoiceBlocker(
            spec.file_system, spec.size, spec.allocation_unit, spec.label);
        !format_blocker.isEmpty()) {
        return invalidScript(format_blocker);
    }

    const QString driveArg = isValidDriveLetter(spec.drive_letter)
                                 ? QStringLiteral("-DriveLetter %1").arg(spec.drive_letter)
                                 : QStringLiteral("-AssignDriveLetter");
    PartitionScript out;
    out.preview = QStringLiteral("Create %1 %2 partition on Disk %3")
                      .arg(formatPartitionBytes(spec.size),
                           spec.file_system,
                           QString::number(operation.target.disk_number.value()));
    const QString format =
        QStringLiteral(
            "Format-Volume -Partition $p -FileSystem %1 -NewFileSystemLabel %2%3%4 -Confirm:$false")
            .arg(spec.file_system.toUpper(),
                 quotePowerShell(spec.label),
                 spec.full_format_arg,
                 allocationUnitArg(operation));
    // A full format is a storage job Windows finishes even if this script is killed; a quick one
    // ends at once.
    out.script =
        commonHeader(out.preview) +
        windowsFormatCheckScript(uintArg(operation.target.disk_number.value()),
                                 uintArg(spec.size),
                                 spec.file_system,
                                 spec.allocation_unit) +
        (spec.full_format_arg.isEmpty()
             ? QString()
             : fullFormatAllowedScript(operation.target.disk_number.value(),
                                       QStringLiteral("This new partition"))) +
        newPartitionCommandScript(operation, spec, QStringLiteral(" ") + driveArg) +
        createdPartitionFormatScript(operation,
                                     spec.full_format_arg.isEmpty()
                                         ? format + QLatin1Char('\n')
                                         : windowsContinuedLine(WindowsContinuedWork::FullFormat,
                                                                QStringLiteral("$p.Size"),
                                                                format));
    return out;
}

PartitionScript PartitionScriptBuilder::buildDeleteScript(
    const PartitionOperation& operation) const {
    PartitionScript out;
    out.preview = QStringLiteral("Delete Disk %1 Partition %2")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 QStringLiteral(
                     "Remove-Partition -DiskNumber %1 -PartitionNumber %2 "
                     "-Confirm:$false\n")
                     .arg(operation.target.disk_number.value())
                     .arg(operation.target.partition_number.value());
    return out;
}

namespace {

// Format-Volume, for the file systems Windows formats itself.
PartitionScript buildWindowsFormatScript(const PartitionOperation& operation,
                                         const QString& fs,
                                         const QString& label) {
    const QString fullArg = payloadBool(operation, QStringLiteral("full_format"))
                                ? QStringLiteral(" -Full")
                                : QString();
    const uint64_t allocationUnit = payloadUInt64(operation,
                                                  QStringLiteral("allocation_unit_bytes"));
    if (operation.target.partition_number.value() == 0 || operation.target.size_bytes == 0) {
        return invalidPartitionScript(QStringLiteral("Format requires a partition identity"));
    }
    if (!PartitionScriptBuilder::isSupportedFileSystem(fs)) {
        return invalidPartitionScript(QStringLiteral("Unsupported file system"));
    }
    if (!isSupportedAllocationUnitSize(allocationUnit)) {
        return invalidPartitionScript(QStringLiteral("Unsupported allocation unit size"));
    }
    // What Format-Volume would refuse is refused before the script exists: it writes the start of
    // the volume before it refuses a FAT32 cluster size (testpc1, 2026-11-11).
    if (const QString blocker =
            windowsFormatChoiceBlocker(fs, operation.target.size_bytes, allocationUnit, label);
        !blocker.isEmpty()) {
        return invalidPartitionScript(blocker);
    }

    PartitionScript out;
    out.preview = QStringLiteral("Format Disk %1 Partition %2 as %3")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(fs.toUpper());
    const QString format =
        QStringLiteral(
            "$p | Format-Volume -FileSystem %1 -NewFileSystemLabel %2%3%4 -Confirm:$false")
            .arg(fs.toUpper(),
                 PartitionScriptBuilder::quotePowerShell(label),
                 fullArg,
                 allocationUnitArg(operation));
    // A full format is a storage job Windows finishes even if this script is killed; a quick one
    // ends at once.
    const QString format_line = fullArg.isEmpty()
                                    ? format + QLatin1Char('\n')
                                    : windowsContinuedLine(WindowsContinuedWork::FullFormat,
                                                           uintArg(operation.target.size_bytes),
                                                           format);
    // A partition S.A.K. gave a Linux or Apple type (or a Linux or Mac disk brought in) has no
    // Windows volume until its type is a Windows data partition again. Then the choices are
    // checked on the partition as it is, and the partition is taken before Format-Volume.
    const QString disk = uintArg(operation.target.disk_number.value());
    const QString number = uintArg(operation.target.partition_number.value());
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        PartitionScriptBuilder::windowsDataPartitionTypeScript(fs, disk, number) +
        QStringLiteral(
            "$p = Get-Partition -DiskNumber %1 -PartitionNumber %2 "
            "-ErrorAction Stop\n")
            .arg(disk, number) +
        windowsFormatCheckScript(disk, QStringLiteral("([uint64]$p.Size)"), fs, allocationUnit) +
        (fullArg.isEmpty() ? QString()
                           : fullFormatAllowedScript(operation.target.disk_number.value(),
                                                     QStringLiteral("This format"))) +
        takeSelectedPartitionScript(false) + windowsFormatOrReportScript(format_line);
    out.timeout_seconds = fullArg.isEmpty() ? kPartitionFormatTaskTimeoutSeconds
                                            : kPartitionLongTaskTimeoutSeconds;
    return out;
}

}  // namespace

PartitionScript PartitionScriptBuilder::buildFormatScript(
    const PartitionOperation& operation) const {
    const QString fs =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("NTFS"));
    const QString label = payloadString(operation, QStringLiteral("label"), QStringLiteral("Data"));
    if (!isNonNativeFileSystemToolOperation(operation)) {
        return buildWindowsFormatScript(operation, fs, label);
    }
    const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
    if (!targetBlocker.isEmpty()) {
        return invalidScript(targetBlocker);
    }
    if (isLinuxSwapFileSystemToken(fs)) {
        return buildLinuxSwapFormatScript(operation, label);
    }
    if (isApfsFileSystemToken(fs)) {
        return buildApfsRawFormatScript(operation, label);
    }
    const QString targetPath = rawPartitionTargetPath(operation);
    const auto command = PartitionFileSystemToolRunner::buildFormatCommand(
        fs,
        targetPath,
        label,
        payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload)));
    ExternalFileSystemToolScriptRequest request;
    request.operation_name = PartitionFileSystemToolRunner::formatOperation();
    request.preview = QStringLiteral("Format Disk %1 Partition %2 as %3 with bundled %4")
                          .arg(operation.target.disk_number.value())
                          .arg(operation.target.partition_number.value())
                          .arg(fs.toLower(), command.tool_id);
    request.accepted_exit_codes = {QStringLiteral("0")};
    request.command = command;
    return buildExternalFileSystemToolScript(operation, request);
}

PartitionScript PartitionScriptBuilder::buildSetDriveLetterScript(
    const PartitionOperation& operation) const {
    const QString letter = payloadString(operation, QStringLiteral("new_drive_letter")).left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("Set drive letter requires new_drive_letter"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Set Disk %1 Partition %2 drive letter to %3:")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(letter.toUpper());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 QStringLiteral(
                     "Set-Partition -DiskNumber %1 -PartitionNumber %2 "
                     "-NewDriveLetter %3\n")
                     .arg(operation.target.disk_number.value())
                     .arg(operation.target.partition_number.value())
                     .arg(letter.toUpper());
    return out;
}

PartitionScript PartitionScriptBuilder::buildSetPartitionLabelScript(
    const PartitionOperation& operation) const {
    const QString label = payloadString(operation, QStringLiteral("label"));
    const QString letter = operation.target.drive_letter.left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("Set label requires a mounted drive letter"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Set Disk %1 Partition %2 label to %3")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(label.isEmpty() ? QStringLiteral("(blank)") : label);
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 QStringLiteral("Set-Volume -DriveLetter %1 -NewFileSystemLabel %2\n")
                     .arg(letter.toUpper(), quotePowerShell(label));
    return out;
}

namespace {

// The read-only check of a non-Windows file system, run in the elevated helper: only an
// administrator can open \\?\GLOBALROOT\Device\HarddiskN\PartitionM, and e2fsck run in the
// standard-user app reported that refusal as an unreadable superblock (operation proof,
// 2026-11-12, F25). It changes nothing: e2fsck -n, fsck_hfs -n, xfs_repair -n, btrfs check
// --readonly, and only exit code 0 passes.
ExternalFileSystemToolScriptRequest readOnlyToolCheckRequest(const PartitionOperation& operation,
                                                             const QString& fs,
                                                             const QString& target_path) {
    ExternalFileSystemToolScriptRequest request;
    request.operation_name = PartitionFileSystemToolRunner::readOnlyCheckOperation();
    request.command = PartitionFileSystemToolRunner::buildReadOnlyCheckCommand(fs, target_path);
    request.preview = QStringLiteral(
                          "Check Disk %1 Partition %2 %3 file system (read-only) with "
                          "bundled %4")
                          .arg(operation.target.disk_number.value())
                          .arg(operation.target.partition_number.value())
                          .arg(fs.toLower(), request.command.tool_id);
    request.accepted_exit_codes = {QStringLiteral("0")};
    return request;
}

}  // namespace

PartitionScript PartitionScriptBuilder::buildCheckFileSystemScript(
    const PartitionOperation& operation) const {
    if (isNonNativeFileSystemToolOperation(operation)) {
        const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
        if (!targetBlocker.isEmpty()) {
            return invalidScript(targetBlocker);
        }
        const QString fs =
            payloadString(operation, QStringLiteral("file_system"), QStringLiteral("ext4"));
        const QString target_path = rawPartitionTargetPath(operation);
        if (payloadBool(operation, QStringLiteral("read_only_check"))) {
            return buildExternalFileSystemToolScript(
                operation, readOnlyToolCheckRequest(operation, fs, target_path));
        }
        if (isApfsFileSystemToken(fs)) {
            return buildApfsRawRepairScript(operation, fs);
        }
        const auto command = PartitionFileSystemToolRunner::buildRepairCommand(
            fs,
            target_path,
            payloadBool(operation, QString::fromLatin1(kTargetWipeConfirmedPayload)));
        ExternalFileSystemToolScriptRequest request;
        request.operation_name = PartitionFileSystemToolRunner::repairOperation();
        request.preview =
            QStringLiteral("Repair Disk %1 Partition %2 %3 file system with bundled %4")
                .arg(operation.target.disk_number.value())
                .arg(operation.target.partition_number.value())
                .arg(fs.toLower(), command.tool_id);
        request.accepted_exit_codes = command.tool_id == QStringLiteral("e2fsck")
                                          ? e2fsckRepairExitCodes()
                                          : QStringList{QStringLiteral("0")};
        request.command = command;
        return buildExternalFileSystemToolScript(operation, request);
    }
    const QString letter = operation.target.drive_letter.left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("File-system check requires a drive letter"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Check file system on %1:").arg(letter.toUpper());
    out.script = commonHeader(out.preview) +
                 volumeScanLine(volumeScanStatement(quotePowerShell(letter.toUpper()), true),
                                uintArg(operation.target.size_bytes));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildApfsRootFileMutationScript(
    const PartitionOperation& operation) const {
    const auto input = apfsRootFileMutationScriptInput(operation);
    if (!input.blocker.isEmpty()) {
        return invalidScript(input.blocker);
    }

    const QString payloadScript = apfsRootFilePayloadScript(input.payload_base64);
    PartitionScript out;
    const QString targetNoun =
        apfsVolumeLabelMutation(operation.type)
            ? QStringLiteral("volume label")
            : (apfsRootDirectoryFileMutation(operation.type)
                   ? QStringLiteral("root directory file")
                   : (apfsRootDirectoryMutation(operation.type) ? QStringLiteral("root directory")
                                                                : QStringLiteral("root file")));
    out.preview = QStringLiteral("%1 APFS COW %2 %3 on Disk %4 Partition %5")
                      .arg(apfsRootFileMutationVerb(operation.type),
                           targetNoun,
                           apfsRootFileMutationDisplayName(input),
                           QString::number(operation.target.disk_number.value()),
                           QString::number(operation.target.partition_number.value()));
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 takeSelectedPartitionScript(false) + apfsWriterCliFunctionScript() +
                 QStringLiteral(
                     "$targetPath = %1\n"
                     "$targetSizeBytes = [uint64]$p.Size\n")
                     .arg(quotePowerShell(rawPartitionTargetPath(operation))) +
                 (payloadScript.isEmpty() ? QString() : temporaryPathCleanupFunctionScript()) +
                 apfsRootFilePayloadTryPrefix(payloadScript) + payloadScript +
                 apfsRootFileMutationInvoke(operation, input) +
                 apfsRootFileCleanupScript(input.payload_base64) +
                 QStringLiteral("Update-HostStorageCache -ErrorAction Stop\n");
    out.dry_run_script = out.preview + QStringLiteral("\nRun sak_apfs_writer_cli.exe ") +
                         input.command + QStringLiteral(" ") +
                         quotePowerShell(rawPartitionTargetPath(operation));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildApfsSnapshotScript(
    const PartitionOperation& operation) const {
    const QString snapshotName =
        payloadString(operation, QString::fromLatin1(kApfsSnapshotNamePayload)).trimmed();
    const QString blocker = apfsSnapshotPrerequisiteBlocker(operation, snapshotName);
    if (!blocker.isEmpty()) {
        return invalidScript(blocker);
    }

    const QString command = apfsSnapshotCommand(operation.type);
    const QString evidenceId = apfsSnapshotEvidenceId(operation.type);
    PartitionScript out;
    out.preview = QStringLiteral("%1 APFS snapshot %2 on Disk %3 Partition %4")
                      .arg(apfsSnapshotVerb(operation.type),
                           snapshotName,
                           QString::number(operation.target.disk_number.value()),
                           QString::number(operation.target.partition_number.value()));
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 takeSelectedPartitionScript(false) + apfsWriterCliFunctionScript() +
                 QStringLiteral(
                     "$targetPath = %1\n"
                     "$targetSizeBytes = [uint64]$p.Size\n"
                     "Invoke-SakApfsWriterCli -Command %2 -TargetPath $targetPath "
                     "-SizeBytes $targetSizeBytes -VolumeName '' -EvidenceId %3 "
                     "-SnapshotName %4\n"
                     "Update-HostStorageCache -ErrorAction Stop\n")
                     .arg(quotePowerShell(rawPartitionTargetPath(operation)),
                          quotePowerShell(command),
                          quotePowerShell(evidenceId),
                          quotePowerShell(snapshotName));
    out.dry_run_script = out.preview + QStringLiteral("\nRun sak_apfs_writer_cli.exe ") + command +
                         QStringLiteral(" ") + quotePowerShell(rawPartitionTargetPath(operation));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildApfsCloneHardlinkResizeScript(
    const PartitionOperation& operation) const {
    const QString sourceName =
        payloadString(operation, QString::fromLatin1(kApfsRootFileNamePayload)).trimmed();
    const QString newName =
        payloadString(operation, QString::fromLatin1(kApfsRootFileNewNamePayload)).trimmed();
    const QString blocker = apfsA7PrerequisiteBlocker(operation, sourceName, newName);
    if (!blocker.isEmpty()) {
        return invalidScript(blocker);
    }

    const QString command = apfsA7Command(operation.type);
    // Clone/hard link carry a source file name and a new (clone/link) name; resize grows the
    // container to fill the partition ($p.Size) and takes no file arguments.
    const QString nameArgs = apfsA7IsLinkOp(operation.type)
                                 ? QStringLiteral(" -FileName %1 -NewFileName %2")
                                       .arg(quotePowerShell(sourceName), quotePowerShell(newName))
                                 : QString();
    PartitionScript out;
    out.preview = QStringLiteral("%1 on Disk %2 Partition %3 with S.A.K. APFS writer")
                      .arg(apfsA7Verb(operation.type),
                           QString::number(operation.target.disk_number.value()),
                           QString::number(operation.target.partition_number.value()));
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 takeSelectedPartitionScript(false) + apfsWriterCliFunctionScript() +
                 QStringLiteral(
                     "$targetPath = %1\n"
                     "$targetSizeBytes = [uint64]$p.Size\n"
                     "Invoke-SakApfsWriterCli -Command %2 -TargetPath $targetPath "
                     "-SizeBytes $targetSizeBytes -VolumeName '' -EvidenceId %3%4\n"
                     "Update-HostStorageCache -ErrorAction Stop\n")
                     .arg(quotePowerShell(rawPartitionTargetPath(operation)),
                          quotePowerShell(command),
                          quotePowerShell(apfsA7EvidenceId(operation.type)),
                          nameArgs);
    out.dry_run_script = out.preview + QStringLiteral("\nRun sak_apfs_writer_cli.exe ") + command +
                         QStringLiteral(" ") + quotePowerShell(rawPartitionTargetPath(operation));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildHfsFileMutationScript(
    const PartitionOperation& operation) const {
    const auto input = hfsFileMutationScriptInput(operation);
    if (!input.blocker.isEmpty()) {
        return invalidScript(input.blocker);
    }

    const QString manifestPath = runtimeFilesystemManifestPath();
    const QString toolsRoot = QFileInfo(manifestPath).absolutePath();
    const auto fsckResolution = resolveFsckHfsTool(manifestPath, toolsRoot, input.file_system);
    if (!fsckResolution.ok) {
        return invalidScript(fsckResolution.blockers.join(QStringLiteral("; ")));
    }

    const QString payloadScript = hfsPayloadScript(input.payload_base64);
    PartitionScript out;
    out.preview = QStringLiteral("%1 HFS+ staged file mutation on Disk %2 Partition %3")
                      .arg(hfsFileMutationVerb(operation.type),
                           QString::number(operation.target.disk_number.value()),
                           QString::number(operation.target.partition_number.value()));
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        hfsStagedFunctionsScript() + hfsWriterCliFunctionScript() +
        QStringLiteral(
            "$targetPath = %1\n"
            "$targetPartitionSizeBytes = [uint64]$p.Size\n"
            "$targetSizeBytes = Get-SakHfsVolumeStagingSizeBytes -RawTarget $targetPath "
            "-PartitionSizeBytes $targetPartitionSizeBytes\n"
            "Write-Output ('HFS file mutation staging bytes: {0}; partition bytes: {1}' "
            "-f $targetSizeBytes, $targetPartitionSizeBytes)\n"
            "$stagingRequiredBytes = Get-SakHfsAllocatedBytes -RawTarget $targetPath "
            "-PartitionSizeBytes $targetPartitionSizeBytes\n")
            .arg(quotePowerShell(rawPartitionTargetPath(operation))) +
        hfsStagedImagePathScript(QStringLiteral("sak-hfs-file-mutation")) +
        QStringLiteral("try {\n") + payloadScript +
        QStringLiteral(
            "  New-SakSparseImageFile -Path $stagedImagePath -SizeBytes $targetSizeBytes "
            "-RequiredBytes $stagingRequiredBytes\n"
            "  Copy-SakRawTargetToImage -RawTarget $targetPath -ImagePath $stagedImagePath "
            "-SizeBytes $targetSizeBytes\n") +
        hfsFileMutationInvoke(operation, input) +
        QStringLiteral(
            "  Invoke-SakHfsRepairUntilClean -FsckPath %1 -ExpectedHash %2 "
            "-ImagePath $stagedImagePath -FileSystem %3%4\n"
            "  Copy-SakSparseImageToRawTarget -ImagePath $stagedImagePath -RawTarget "
            "$targetPath -TargetSizeBytes $targetSizeBytes\n"
            "} finally {\n")
            .arg(quotePowerShell(QDir::toNativeSeparators(fsckResolution.tool_path)),
                 quotePowerShell(fsckResolution.tool.binary_sha256.toLower()),
                 quotePowerShell(input.file_system),
                 input.allow_journaled ? QStringLiteral(" -AllowJournaledIncomplete") : QString()) +
        hfsPayloadCleanupScript(input.payload_base64) +
        QStringLiteral(
            "  Remove-SakTemporaryPath $stagedImagePath\n"
            "}\n"
            "Update-HostStorageCache -ErrorAction Stop\n");
    out.dry_run_script =
        out.preview + QStringLiteral("\nStage raw HFS target, run sak_hfs_writer_cli.exe ") +
        input.command + QStringLiteral(", repair/check, copy sparse ranges back to ") +
        quotePowerShell(rawPartitionTargetPath(operation));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildExternalFileSystemToolScript(
    const PartitionOperation& operation, const ExternalFileSystemToolScriptRequest& request) {
    if (operation.target.partition_number.value() == 0 || operation.target.size_bytes == 0) {
        return invalidScript(
            QStringLiteral("Filesystem tool operation requires a partition identity"));
    }
    if (!request.command.ok()) {
        return invalidScript(request.command.blockers.join(QStringLiteral("; ")));
    }

    const QString manifestPath = runtimeFilesystemManifestPath();
    const QString toolsRoot = QFileInfo(manifestPath).absolutePath();
    const auto resolution =
        PartitionFileSystemToolRunner::resolveApprovedTool(manifestPath,
                                                           toolsRoot,
                                                           request.command.tool_id,
                                                           request.operation_name,
                                                           request.command.file_system);
    if (!resolution.ok) {
        return invalidScript(resolution.blockers.join(QStringLiteral("; ")));
    }

    const QString rawTargetPath = payloadString(operation, QStringLiteral("target_path")).trimmed();
    if (const auto hfsScript = maybeBuildStagedRawHfsScript({.operation = &operation,
                                                             .request = &request,
                                                             .manifest_path = manifestPath,
                                                             .tools_root = toolsRoot,
                                                             .resolution = &resolution,
                                                             .raw_target_path = rawTargetPath})) {
        return *hfsScript;
    }

    const auto postTool = hfsPostFormatRepairScript(request, manifestPath, toolsRoot);
    if (!postTool.blockers.isEmpty()) {
        return invalidScript(postTool.blockers.join(QStringLiteral("; ")));
    }

    PartitionScript out;
    out.preview = request.preview;
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 request.pre_tool_script + filesystemToolFunctionScript() +
                 // A format clears the old file system first, its letters gone so Explorer has no
                 // RAW volume to hold open; a check or resize only takes it.
                 (operation.type == PartitionOperationType::Format ? accessPathsOffTarget(operation)
                                                                   : QString()) +
                 takeSelectedPartitionScript(operation.type == PartitionOperationType::Format) +
                 filesystemToolCallScript(request.command.tool_id,
                                          resolution,
                                          request.command.arguments,
                                          request.accepted_exit_codes) +
                 postTool.script + QStringLiteral("Update-HostStorageCache -ErrorAction Stop\n") +
                 (operation.type == PartitionOperationType::Format
                      ? nonWindowsTypeForTarget(operation, request.command.file_system)
                      : QString());
    out.dry_run_script = out.preview + QStringLiteral("\n") +
                         quotePowerShell(resolution.tool_path) + QStringLiteral(" ") +
                         request.command.arguments.join(QLatin1Char(' '));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildSurfaceTestScript(
    const PartitionOperation& operation) const {
    PartitionScript out;
    // Named for what runs: the storage reliability counters plus a read-only file-system scan of
    // each lettered volume. Nothing here reads the disk surface sector by sector. Disk-level
    // only (owner decision 2026-10-25): scanning one partition is Check File System.
    if (operation.target.kind != PartitionTargetKind::Disk) {
        return invalidScript(QStringLiteral(
            "Scan File Systems needs a disk target; use Check File System for one partition"));
    }
    out.preview =
        QStringLiteral("Read reliability counters and scan file systems on Disk %1 (read-only)")
            .arg(operation.target.disk_number.value());
    out.script =
        commonHeader(out.preview) +
        QStringLiteral(
            "$disk = Get-Disk -Number %1 -ErrorAction Stop\n"
            "$physical = Get-PhysicalDisk -ErrorAction Stop | Where-Object { "
            "$_.DeviceId -eq $disk.Number } | Select-Object -First 1\n"
            "if (-not $physical) { throw 'Storage reliability target mapping unavailable' }\n"
            "$reliability = $physical | Get-StorageReliabilityCounter -ErrorAction Stop\n"
            "if ($null -eq $reliability) { throw 'Storage reliability query returned no data' }\n"
            "$reliability | Format-List | Out-String | Write-Output\n"
            "Get-Partition -DiskNumber %1 | Where-Object DriveLetter | ForEach-Object {\n"
            "  Write-Output \"Scanning volume $($_.DriveLetter):\"\n"
            "  ")
            .arg(operation.target.disk_number.value()) +
        volumeScanLine(volumeScanStatement(QStringLiteral("$_.DriveLetter"), true),
                       QStringLiteral("$_.Size")) +
        QStringLiteral("}\n");
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

QString PartitionScriptBuilder::bootSectorKindFunctionScript() {
    return QStringLiteral(
        "function Get-SakBootSectorKind([byte[]]$s) {\n"
        "  if ($s.Length -lt 512 -or $s[510] -ne 0x55 -or $s[511] -ne 0xAA) { return $null }\n"
        "  $ascii = [System.Text.Encoding]::ASCII\n"
        "  $oem = $ascii.GetString($s, 3, 8)\n"
        "  if ($oem -ceq 'NTFS    ') { return 'NTFS' }\n"
        // BitLocker writes a FAT32-shaped boot sector, FAT32 at offset 82 included, so that older
        // Windows sees a volume; its name is in the OEM field. The live E: of a capture rig, NTFS
        // under BitLocker, was logged as FAT32.
        "  if ($oem -ceq '-FVE-FS-') { return 'BitLocker' }\n"
        "  if ($oem -ceq 'EXFAT   ') { return 'exFAT' }\n"
        "  if ($ascii.GetString($s, 82, 8) -ceq 'FAT32   ') { return 'FAT32' }\n"
        "  $fat = $ascii.GetString($s, 54, 8)\n"
        "  if ($fat -ceq 'FAT16   ' -or $fat -ceq 'FAT12   ' -or $fat -ceq 'FAT     ') { "
        "return $fat.Trim() }\n"
        "  return $null\n"
        "}\n");
}

QString PartitionScriptBuilder::recoveryScanFunctionScript() {
    return bootSectorKindFunctionScript() +
           QStringLiteral(
               // The size a boot sector gives its volume, or 0 when it gives none that can be
               // trusted. NTFS counts every sector but the backup boot sector at the end.
               "function Get-SakBootSectorBytes([byte[]]$s, [string]$kind) {\n"
               "  if ($kind -eq 'exFAT') {\n"
               "    if ($s[108] -lt 9 -or $s[108] -gt 12) { return [uint64]0 }\n"
               "    return ([uint64]1 -shl $s[108]) * [BitConverter]::ToUInt64($s, 72)\n"
               "  }\n"
               "  $bps = [uint64][BitConverter]::ToUInt16($s, 11)\n"
               "  if (@(512, 1024, 2048, 4096) -notcontains $bps) { return [uint64]0 }\n"
               "  if ($kind -eq 'NTFS') {\n"
               "    $n = [BitConverter]::ToUInt64($s, 40)\n"
               "    if ($n -eq 0 -or $n -gt [uint64]281474976710656) { return [uint64]0 }\n"
               "    return $bps * ($n + 1)\n"
               "  }\n"
               "  if ($kind -like 'FAT*') {\n"
               "    $n = [uint64][BitConverter]::ToUInt16($s, 19)\n"
               "    if ($n -eq 0) { $n = [uint64][BitConverter]::ToUInt32($s, 32) }\n"
               "    return $bps * $n\n"
               "  }\n"
               "  return [uint64]0\n"
               "}\n"
               // A boot sector at, inside or running into a partition that is there now is that
               // partition's, or something stored in it, and is not a lost one: writing it back
               // would lay a second partition over a live one.
               "function Get-SakRecoveryFinding([uint64]$offset, [string]$kind, [uint64]$bytes, "
               "$live) {\n"
               "  foreach ($p in $live) { if ($offset -eq $p.Start) { return \"Partition "
               "$($p.Number) is at byte offset $offset ($kind) and is not lost\" } }\n"
               "  foreach ($p in $live) { if ($offset -gt $p.Start -and $offset -lt $p.End) { "
               "return \"Boot sector at byte offset $offset ($kind) is inside Partition "
               "$($p.Number), which is not lost: not a candidate\" } }\n"
               "  if ($bytes -eq 0) { return \"Candidate partition boot sector at byte offset "
               "$offset ($kind, size unknown)\" }\n"
               "  $end = $offset + $bytes\n"
               "  foreach ($p in $live) { if ($offset -lt $p.End -and $end -gt $p.Start) { "
               "return \"Boot sector at byte offset $offset ($kind, $bytes bytes) runs into "
               "Partition $($p.Number), which is not lost: not a candidate\" } }\n"
               "  return \"Candidate partition boot sector at byte offset $offset ($kind, size "
               "$bytes bytes)\"\n"
               "}\n"
               // A short read ends the scan: the bytes left in the buffer are the last sector's,
               // and reading them again would report its boot sector at the next offset too.
               "function Invoke-SakRecoveryScan($stream, [uint64]$limit, $live) {\n"
               "  $step = [uint64]1048576\n"
               "  $buffer = New-Object byte[] 512\n"
               "  for ($offset = [uint64]0; $offset -lt $limit; $offset += $step) {\n"
               "    [void]$stream.Seek([int64]$offset, [System.IO.SeekOrigin]::Begin)\n"
               "    $have = 0\n"
               "    while ($have -lt $buffer.Length) {\n"
               "      $n = $stream.Read($buffer, $have, $buffer.Length - $have)\n"
               "      if ($n -le 0) { break }\n"
               "      $have += $n\n"
               "    }\n"
               "    if ($have -lt $buffer.Length) { break }\n"
               "    $kind = Get-SakBootSectorKind $buffer\n"
               "    if ($kind) { Get-SakRecoveryFinding $offset $kind "
               "(Get-SakBootSectorBytes $buffer $kind) $live }\n"
               "  }\n"
               "}\n");
}

QString PartitionScriptBuilder::recoveredPartitionFitFunctionScript() {
    return QStringLiteral(
        "function Assert-SakRecoveredPartitionFits([uint64]$start, [uint64]$size, "
        "[uint64]$diskSize, $parts) {\n"
        "  if ($start -ge $diskSize -or $size -gt ($diskSize - $start)) { throw 'Candidate "
        "exceeds disk bounds' }\n"
        "  $end = $start + $size\n"
        "  foreach ($p in $parts) {\n"
        "    $pStart = [uint64]$p.Offset\n"
        "    $pEnd = $pStart + [uint64]$p.Size\n"
        "    if ($start -lt $pEnd -and $end -gt $pStart) { throw \"Candidate overlaps existing "
        "partition $($p.PartitionNumber) at byte offset $pStart\" }\n"
        "  }\n"
        "}\n");
}

PartitionScript PartitionScriptBuilder::buildPartitionRecoveryScanScript(
    const PartitionOperation& operation) const {
    if (operation.target.kind != PartitionTargetKind::Disk) {
        return invalidScript(QStringLiteral("Partition recovery scan requires a disk target"));
    }
    const QString mode =
        payloadString(operation, QStringLiteral("scan_mode"), QStringLiteral("Quick"))
            .trimmed()
            .toLower();
    const bool fullScan = mode == QStringLiteral("full");

    PartitionScript out;
    out.preview = QStringLiteral("%1 partition recovery scan on Disk %2")
                      .arg(fullScan ? QStringLiteral("Full") : QStringLiteral("Quick"))
                      .arg(operation.target.disk_number.value());
    out.script =
        commonHeader(out.preview) + recoveryScanFunctionScript() +
        QStringLiteral(
            "$disk = Get-Disk -Number %1 -ErrorAction Stop\n"
            // The partitions there now are not lost ones: the first "candidate" every scan
            // reported was the disk's own first partition, at 16 MiB.
            "try { $sakParts = @(Get-Partition -DiskNumber %1 -ErrorAction Stop) } catch { "
            "if (\"$($_.FullyQualifiedErrorId)\" -notlike 'CmdletizationQuery_NotFound*') "
            "{ throw }; $sakParts = @() }\n"
            "$sakLive = @($sakParts | ForEach-Object { [pscustomobject]@{ Number = "
            "$_.PartitionNumber; Start = [uint64]$_.Offset; End = [uint64]$_.Offset + "
            "[uint64]$_.Size } })\n"
            "$path = '\\\\.\\PhysicalDrive%1'\n"
            "$limit = [uint64]$disk.Size\n"
            "if (-not %2) { $limit = [Math]::Min([uint64]$disk.Size, [uint64]137438953472) }\n"
            "$stream = [System.IO.File]::Open($path, [System.IO.FileMode]::Open, "
            "[System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)\n"
            "try { Invoke-SakRecoveryScan $stream $limit $sakLive } finally { "
            "$stream.Dispose() }\n")
            .arg(operation.target.disk_number.value())
            .arg(fullScan ? QStringLiteral("$true") : QStringLiteral("$false"));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

namespace {
// More than Windows blanks of a partition it creates, measured at about 33 KB.
constexpr uint64_t kRecoveredPartitionHeadBytes = 1024ULL * 1024ULL;

/// An MBR partition type as Set-Partition -MbrType has to have it: a number, written in hex
/// (0x83). A quoted "83" reached it as decimal 83, which is 0x53 (operation proof, 2026-11-11).
/// Empty when @p typed is no MBR type PartitionSafetyValidator accepts.
QString mbrTypeLiteral(const QString& typed);

struct RecoveredPartitionType {
    QString new_partition_argument;
    QString set_mbr_type;
};

// What Restore Recovered Partition needs before it writes: where, how large, and a type the
// disk's table holds (PartitionSafetyValidator::partitionTypeBlocker).
QString recoveredPartitionBlocker(const PartitionOperation& operation) {
    const QString type_id = payloadString(operation, QStringLiteral("type_id")).trimmed();
    if (operation.target.kind != PartitionTargetKind::Disk ||
        payloadUInt64(operation, QStringLiteral("offset_bytes")) == 0 ||
        payloadUInt64(operation, QStringLiteral("size_bytes")) == 0 || type_id.isEmpty()) {
        return QStringLiteral(
            "Recovered partition restore requires disk, offset, size, and type_id");
    }
    return PartitionSafetyValidator::partitionTypeBlocker(
        payloadString(operation, QStringLiteral("partition_style")), type_id);
}

// New-Partition's -MbrType is an enum of six named types: it read "0x07" as none of them and has
// no Linux byte at all. So an MBR partition is made, then given its byte by Set-Partition, which
// takes any; a GPT partition is made with its type.
RecoveredPartitionType recoveredPartitionType(const PartitionOperation& operation,
                                              const QString& type_id,
                                              bool gpt) {
    if (gpt) {
        return {
            .new_partition_argument =
                QStringLiteral("-GptType %1").arg(PartitionScriptBuilder::quotePowerShell(type_id)),
            .set_mbr_type = {},
        };
    }
    return {
        .new_partition_argument = {},
        .set_mbr_type = QStringLiteral("Set-Partition -DiskNumber %1 -PartitionNumber "
                                       "$sakNew.PartitionNumber -MbrType %2 -ErrorAction Stop\n")
                            .arg(uintArg(operation.target.disk_number.value()),
                                 mbrTypeLiteral(type_id)),
    };
}

QString mbrTypeLiteral(const QString& typed) {
    constexpr int kHexBase = 16;
    constexpr int kMbrTypeDigits = 2;
    const auto value = PartitionSafetyValidator::mbrPartitionType(typed);
    if (!value) {
        return {};
    }
    const QString hex = QString::number(*value, kHexBase).toUpper();
    return QStringLiteral("0x%1").arg(hex.rightJustified(kMbrTypeDigits, QLatin1Char('0')));
}
}  // namespace

PartitionScript PartitionScriptBuilder::buildRestoreRecoveredPartitionScript(
    const PartitionOperation& operation) const {
    if (const QString blocker = recoveredPartitionBlocker(operation); !blocker.isEmpty()) {
        return invalidScript(blocker);
    }
    const uint64_t offset = payloadUInt64(operation, QStringLiteral("offset_bytes"));
    const uint64_t size = payloadUInt64(operation, QStringLiteral("size_bytes"));
    const QString typeId = payloadString(operation, QStringLiteral("type_id")).trimmed();
    const bool gpt = payloadString(operation, QStringLiteral("partition_style"))
                         .compare(QStringLiteral("GPT"), Qt::CaseInsensitive) == 0;
    const auto [type_arg, set_mbr_type] = recoveredPartitionType(operation, typeId, gpt);
    PartitionScript out;
    out.preview = QStringLiteral("Restore recovered partition on Disk %1 at %2")
                      .arg(operation.target.disk_number.value())
                      .arg(formatPartitionBytes(offset));
    out.script =
        commonHeader(out.preview) + recoveredPartitionFitFunctionScript() +
        QStringLiteral(
            "$disk = Get-Disk -Number %1 -ErrorAction Stop\n"
            "if ($disk.IsReadOnly) { throw 'Target disk is read-only' }\n"
            // Asked again in the helper, from the disk as it is now: the queue checked the
            // inventory it was shown, which can be older.
            "try { $existing = @(Get-Partition -DiskNumber %1 -ErrorAction Stop) } catch { "
            "if (\"$($_.FullyQualifiedErrorId)\" -notlike 'CmdletizationQuery_NotFound*') "
            "{ throw }; $existing = @() }\n"
            "$start = [uint64]%2\n"
            "Assert-SakRecoveredPartitionFits $start ([uint64]%3) ([uint64]$disk.Size) "
            "$existing\n"
            // Windows blanks the start of a partition it creates, about 33 KB, and a boot
            // sector is there. So a restored partition read as an empty one, and its files
            // were out of reach. The start goes back as it was, and the volume is dismounted
            // so that Windows looks at it again.
            "$sakHeadBytes = [int][Math]::Min([uint64]%5, [uint64]%3)\n"
            "$sakHead = New-Object byte[] $sakHeadBytes\n"
            "$sakDiskPath = '\\\\.\\PhysicalDrive%1'\n"
            "$sakRaw = [System.IO.File]::Open($sakDiskPath, 'Open', 'Read', 'ReadWrite')\n"
            "try {\n"
            "  $sakRaw.Position = [int64]$start\n"
            "  $sakHave = 0\n"
            "  while ($sakHave -lt $sakHeadBytes) {\n"
            "    $sakRead = $sakRaw.Read($sakHead, $sakHave, $sakHeadBytes - $sakHave)\n"
            "    if ($sakRead -le 0) { throw 'Could not read the start of the candidate' }\n"
            "    $sakHave += $sakRead\n"
            "  }\n"
            "} finally { $sakRaw.Dispose() }\n"
            "$sakNew = New-Partition -DiskNumber %1 -Offset %2 -Size %3 %4 -ErrorAction "
            "Stop\n"
            "%6"
            "$sakRaw = [System.IO.File]::Open($sakDiskPath, 'Open', 'ReadWrite', "
            "'ReadWrite')\n"
            "try {\n"
            "  $sakRaw.Position = [int64]$start\n"
            "  $sakRaw.Write($sakHead, 0, $sakHeadBytes)\n"
            "  $sakRaw.Flush()\n"
            "} finally { $sakRaw.Dispose() }\n"
            "foreach ($sakPath in @($sakNew.AccessPaths | Where-Object { $_ -like "
            "'\\\\?\\Volume*' })) { & fsutil.exe volume dismount $sakPath.TrimEnd('\\') "
            "| Out-Null }\n"
            "Update-HostStorageCache -ErrorAction Stop\n")
            .arg(operation.target.disk_number.value())
            .arg(uintArg(offset),
                 uintArg(size),
                 type_arg,
                 uintArg(kRecoveredPartitionHeadBytes),
                 set_mbr_type);
    out.timeout_seconds = kPartitionMediumTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildSetPartitionHiddenScript(
    const PartitionOperation& operation) const {
    const bool hidden = payloadBool(operation, QStringLiteral("hidden"));
    PartitionScript out;
    out.preview = QStringLiteral("%1 Disk %2 Partition %3")
                      .arg(hidden ? QStringLiteral("Hide") : QStringLiteral("Unhide"))
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 (hidden ? hidePartitionScript(operation) : unhidePartitionScript(operation));
    return out;
}

PartitionScript PartitionScriptBuilder::buildSetPartitionActiveScript(
    const PartitionOperation& operation) const {
    const bool active = payloadBool(operation, QStringLiteral("active"));
    PartitionScript out;
    out.preview = QStringLiteral("Set Disk %1 Partition %2 active flag to %3")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(active ? QStringLiteral("active") : QStringLiteral("inactive"));
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 QStringLiteral("Set-Partition -DiskNumber %1 -PartitionNumber %2 -IsActive $%3\n")
                     .arg(operation.target.disk_number.value())
                     .arg(operation.target.partition_number.value())
                     .arg(active ? QStringLiteral("true") : QStringLiteral("false"));
    return out;
}

PartitionScript PartitionScriptBuilder::buildSetPartitionTypeIdScript(
    const PartitionOperation& operation) const {
    const QString typeId = payloadString(operation, QStringLiteral("type_id")).trimmed();
    if (typeId.isEmpty()) {
        return invalidScript(QStringLiteral("Partition type change requires type_id"));
    }
    // The disk's style is read when the script runs, so text that is no type for it (a GPT GUID
    // on an MBR disk, a byte on a GPT one) stops it there, before Set-Partition.
    const QString mbr_type = mbrTypeLiteral(typeId);
    const QString mbr_refusal =
        PartitionSafetyValidator::partitionTypeBlocker(QStringLiteral("MBR"), typeId);
    const QString gpt_refusal =
        PartitionSafetyValidator::partitionTypeBlocker(QStringLiteral("GPT"), typeId);

    PartitionScript out;
    out.preview = QStringLiteral("Change Disk %1 Partition %2 type ID to %3")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(typeId);
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 QStringLiteral(
                     "$d = Get-Disk -Number %1 -ErrorAction Stop\n"
                     "$typeId = %2\n"
                     "$mbrType = %4\n"
                     "if ($d.PartitionStyle -eq 'GPT') {\n"
                     "  if (%6) { throw %6 }\n"
                     "  Set-Partition -DiskNumber %1 -PartitionNumber %3 -GptType $typeId\n"
                     "} elseif ($d.PartitionStyle -eq 'MBR') {\n"
                     "  if ($null -eq $mbrType) { throw %5 }\n"
                     "  Set-Partition -DiskNumber %1 -PartitionNumber %3 -MbrType $mbrType\n"
                     "} else { throw 'Partition type ID requires MBR or GPT disk' }\n")
                     // One pass, so a %n in the typed text is never read as a placeholder.
                     .arg(QString::number(operation.target.disk_number.value()),
                          quotePowerShell(typeId),
                          QString::number(operation.target.partition_number.value()),
                          mbr_type.isEmpty() ? QStringLiteral("$null") : mbr_type,
                          quotePowerShell(mbr_refusal),
                          quotePowerShell(gpt_refusal));
    return out;
}

PartitionScript PartitionScriptBuilder::buildInitializeDiskScript(
    const PartitionOperation& operation) const {
    const QString style =
        payloadString(operation, QStringLiteral("target_style"), QStringLiteral("GPT"))
            .trimmed()
            .toUpper();
    if (style != QStringLiteral("GPT") && style != QStringLiteral("MBR")) {
        return invalidScript(QStringLiteral("Initialize disk requires GPT or MBR target_style"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Initialize Disk %1 as %2")
                      .arg(operation.target.disk_number.value())
                      .arg(style);
    out.script = commonHeader(out.preview) +
                 QStringLiteral(
                     "Set-Disk -Number %1 -IsOffline $false -ErrorAction Stop\n"
                     "Set-Disk -Number %1 -IsReadOnly $false -ErrorAction Stop\n"
                     "Initialize-Disk -Number %1 -PartitionStyle %2\n")
                     .arg(operation.target.disk_number.value())
                     .arg(style);
    out.timeout_seconds = kPartitionMediumTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildDeleteAllPartitionsScript(
    const PartitionOperation& operation) const {
    PartitionScript out;
    out.preview = QStringLiteral("Delete all partitions on Disk %1")
                      .arg(operation.target.disk_number.value());
    out.script = commonHeader(out.preview) +
                 QStringLiteral(
                     "$parts = Get-Partition -DiskNumber %1 -ErrorAction Stop | "
                     "Sort-Object PartitionNumber -Descending\n"
                     "foreach ($part in $parts) {\n"
                     "  Remove-Partition -DiskNumber %1 -PartitionNumber $part.PartitionNumber "
                     "-Confirm:$false\n"
                     "}\n")
                     .arg(operation.target.disk_number.value());
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildResizeScript(
    const PartitionOperation& operation) const {
    const uint64_t targetSize = payloadUInt64(operation, QStringLiteral("target_size_bytes"));
    if (targetSize == 0) {
        return invalidScript(QStringLiteral("Resize requires target_size_bytes"));
    }
    // The file system the resize was queued for: the script checks the partition still holds it.
    const QString fs = payloadString(operation, QStringLiteral("file_system")).trimmed();
    if (fs.isEmpty()) {
        return invalidScript(QStringLiteral("Resize requires the file system it was queued for"));
    }
    if (isNonNativeFileSystemToolOperation(operation)) {
        const QString targetBlocker = rawPartitionTargetPathBlocker(operation);
        if (!targetBlocker.isEmpty()) {
            return invalidScript(targetBlocker);
        }
        if (!isExtFileSystemToken(fs)) {
            return invalidScript(
                QStringLiteral("Non-Windows resize currently supports ext2/ext3/ext4 only"));
        }
        const QString targetPath = rawPartitionTargetPath(operation);
        if (targetSize < operation.target.size_bytes) {
            return buildExtShrinkResizeScript(operation, fs, targetPath, targetSize);
        }
        const auto request = growExtResizeRequest(operation, fs, targetPath, targetSize);
        return buildExternalFileSystemToolScript(operation, request);
    }
    if (const QString blocker = PartitionFileSystemRegistry::windowsResizeBlocker(
            fs, operation.target.size_bytes, targetSize);
        !blocker.isEmpty()) {
        return invalidScript(blocker);
    }
    if (PartitionFileSystemRegistry::isApfs(fs)) {
        return buildApfsGrowScript(operation, targetSize);
    }
    return buildNativeResizeScript(operation, targetSize, fs);
}

PartitionScript PartitionScriptBuilder::buildAllocateFreeSpaceScript(
    const PartitionOperation& operation) const {
    const auto payload = allocateFreeSpacePayload(operation);
    if (const QString blocker = allocateFreeSpacePayloadError(payload, operation);
        !blocker.isEmpty()) {
        return invalidScript(blocker);
    }

    const uint64_t targetSize = operation.target.size_bytes + payload.bytes_to_allocate;
    const uint64_t donorRemainingBytes = payload.source_size - payload.bytes_to_allocate;
    PartitionScript out;
    out.preview = QStringLiteral("Allocate %1 from Disk %2 Partition %3 to Partition %4")
                      .arg(formatPartitionBytes(payload.bytes_to_allocate))
                      .arg(operation.target.disk_number.value())
                      .arg(payload.source_partition)
                      .arg(operation.target.partition_number.value());
    // The functions go first: the setup ends by calling New-SakBackupFolder, and PowerShell
    // knows a function only once its definition has run.
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 sakVolumeGuidFunctionScript() + optionalPartitionVolumeFunctionScript() +
                 robocopyManifestFunctionsScript() +
                 allocateSetupScript(operation, payload, targetSize, donorRemainingBytes) +
                 allocateExecutionScript(operation, payload);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildConvertStyleScript(
    const PartitionOperation& operation) const {
    const QString target_style =
        payloadString(operation, QStringLiteral("target_style"), QStringLiteral("GPT")).toUpper();
    // target_style is substituted unquoted into Initialize-Disk -PartitionStyle
    // (a GPT/MBR enum argument). Allowlist it so a crafted value cannot inject
    // additional PowerShell after the enum token.
    if (target_style != QStringLiteral("GPT") && target_style != QStringLiteral("MBR")) {
        return invalidScript(QStringLiteral("Convert requires target_style of GPT or MBR"));
    }
    PartitionScript out;
    out.preview = QStringLiteral("Convert Disk %1 to %2")
                      .arg(operation.target.disk_number.value())
                      .arg(target_style);
    if (payloadString(operation, QStringLiteral("mode")) == QStringLiteral("mbr2gpt")) {
        out.script = commonHeader(out.preview) +
                     QStringLiteral(
                         "mbr2gpt.exe /validate /disk:%1 /allowFullOS\n"
                         "if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n"
                         "mbr2gpt.exe /convert /disk:%1 /allowFullOS\n"
                         "exit $LASTEXITCODE\n")
                         .arg(operation.target.disk_number.value());
    } else {
        out.script = commonHeader(out.preview) + optionalDiskPartitionsFunctionScript() +
                     QStringLiteral(
                         "Set-Disk -Number %1 -IsOffline $false -ErrorAction Stop\n"
                         "Set-Disk -Number %1 -IsReadOnly $false -ErrorAction Stop\n"
                         "$disk = Get-Disk -Number %1 -ErrorAction Stop\n"
                         "if ($disk.IsBoot -or $disk.IsSystem) { throw 'System disk conversion "
                         "must use MBR2GPT' }\n"
                         // A RAW disk has no partitions by definition, so only a
                         // non-RAW disk is enumerated. An initialized MBR disk with no
                         // partitions is normal and Get-Partition calls that not-found,
                         // so the helper turns only that into an empty list. Any other
                         // enumeration FAILURE still aborts instead of being swallowed
                         // into an empty list that passes the empty-disk gate and wipes
                         // a disk that actually holds data.
                         "if ($disk.PartitionStyle -ne 'RAW') {\n"
                         "  $parts = @(Get-SakOptionalDiskPartitions -DiskNumber %1 | "
                         "Where-Object { \"$($_.Type)\" -ne 'Reserved' })\n"
                         "  if ($parts.Count -gt 0) { throw 'Data disk partition-style "
                         "conversion requires an empty disk' }\n"
                         "  Clear-Disk -Number %1 -RemoveData -Confirm:$false\n"
                         "}\n"
                         "Initialize-Disk -Number %1 -PartitionStyle %2\n")
                         .arg(operation.target.disk_number.value())
                         .arg(target_style);
    }
    out.timeout_seconds = kPartitionConversionTaskTimeoutSeconds;
    return out;
}

namespace {

// target_folder is a bare folder name created directly under the target volume root.
// quotePowerShell only escapes quotes, so a value containing '..' or a path separator would let
// the merged data escape the intended folder. An empty / whitespace / "." / ".." value is worse
// still: it resolves $destination to the target volume ROOT, so robocopy /E overwrites the
// surviving volume's own tree before the source partition is deleted. Return the rejection message
// for anything that is not a plain name, or an empty string when 'folder' is acceptable.
QString mergeFolderRejectReason(const QString& folder) {
    bool bare = !folder.isEmpty() && folder != QStringLiteral(".") &&
                folder != QStringLiteral("..") && !folder.contains(QStringLiteral(".."));
    for (const QChar reserved : QStringLiteral("/\\:<>\"|?*")) {
        if (folder.contains(reserved)) {
            bare = false;
        }
    }
    if (bare) {
        return {};
    }
    return QStringLiteral(
        "Merge target_folder must be a bare folder name (no path separators, '..', drive "
        "qualifier, reserved characters, or an empty/'.'/'..' value that resolves to the "
        "volume root)");
}

}  // namespace

PartitionScript PartitionScriptBuilder::buildMergeScript(
    const PartitionOperation& operation) const {
    const uint32_t source_partition =
        static_cast<uint32_t>(payloadUInt64(operation, QStringLiteral("source_partition_number")));
    const QString target_folder = payloadString(operation,
                                                QStringLiteral("target_folder"),
                                                QStringLiteral("MergedPartition"));
    if (source_partition == 0) {
        return invalidScript(QStringLiteral("Merge requires source_partition_number"));
    }
    const QString folder = target_folder.trimmed();
    const QString folder_reject = mergeFolderRejectReason(folder);
    if (!folder_reject.isEmpty()) {
        return invalidScript(folder_reject);
    }

    PartitionScript out;
    out.preview = QStringLiteral("Merge Disk %1 Partition %2 into Partition %3")
                      .arg(operation.target.disk_number.value())
                      .arg(source_partition)
                      .arg(operation.target.partition_number.value());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 PartitionScriptBuilder::scriptTypesLoaderScript() + backupCopyFunctionsScript() +
                 QStringLiteral(
                     "$target = $p\n"
                     "$source = Get-Partition -DiskNumber %1 -PartitionNumber %2 "
                     "-ErrorAction Stop\n"
                     "if ([uint64]$source.Offset -ne ([uint64]$target.Offset + "
                     "[uint64]$target.Size)) { throw 'Source partition must be directly after "
                     "target partition' }\n"
                     "$targetVolume = $target | Get-Volume -ErrorAction Stop\n"
                     "$sourceVolume = $source | Get-Volume -ErrorAction Stop\n"
                     "if (-not $targetVolume.DriveLetter -or -not $sourceVolume.DriveLetter) "
                     "{ throw 'Merge requires drive letters on both partitions' }\n"
                     "$mergeFolder = %3\n"
                     "$destination = ('{0}:\\{1}' -f $targetVolume.DriveLetter, $mergeFolder)\n"
                     // The destination name is predictable, so an unprivileged user can pre-plant
                     // it as a junction. Security brief 4b (audit e9): it is made new (refusing a
                     // name already there, a planted link included) and held while robocopy fills
                     // it, as Partition Manager's backups are; robocopy exits on a code >= 4
                     // before the source is deleted.
                     "New-SakBackupFolder $destination\n"
                     "Invoke-SakRobocopy ('{0}:\\' -f $sourceVolume.DriveLetter) $destination\n"
                     // The merged partition ends where the source ended: growing it to its
                     // supported maximum also took the free space after the source (testpc2,
                     // merged build 9170b149, F31: 1008 MiB from two of 256 MiB).
                     "$mergedSize = [uint64]$source.Offset + [uint64]$source.Size - "
                     "[uint64]$target.Offset\n"
                     "Remove-Partition -DiskNumber %1 -PartitionNumber %2 -Confirm:$false\n"
                     "Resize-Partition -DiskNumber %1 -PartitionNumber %4 -Size $mergedSize\n")
                     .arg(operation.target.disk_number.value())
                     .arg(source_partition)
                     .arg(quotePowerShell(folder))
                     .arg(operation.target.partition_number.value());
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildSplitScript(
    const PartitionOperation& operation) const {
    const uint64_t first_size = payloadUInt64(operation, QStringLiteral("first_size_bytes"));
    const QString fs =
        payloadString(operation, QStringLiteral("new_file_system"), QStringLiteral("NTFS"));
    if (first_size == 0) {
        return invalidScript(QStringLiteral("Split requires first_size_bytes"));
    }
    // fs is substituted unquoted into Format-Volume -FileSystem (an enum
    // argument). Allowlist it so a crafted new_file_system cannot inject
    // additional PowerShell after the enum token.
    if (!isSupportedFileSystem(fs)) {
        return invalidScript(QStringLiteral(
            "Split requires a supported new_file_system (NTFS, FAT32, exFAT, ReFS)"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Split Disk %1 Partition %2")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value());
    // The first half is a shrink: defragsvc moves the data and finishes even if this script is
    // killed.
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        (QStringLiteral("$sakSplitEnd = [uint64]$p.Offset + [uint64]$p.Size\n") +
         windowsContinuedLine(WindowsContinuedWork::PartitionShrink,
                              uintArg(operation.target.size_bytes),
                              QStringLiteral(
                                  "Resize-Partition -DiskNumber %1 -PartitionNumber %2 -Size %3")) +
         QStringLiteral("$sakFirst = Get-Partition -DiskNumber %1 -PartitionNumber %2 "
                        "-ErrorAction Stop\n"
                        "$sakAlign = [uint64]1048576\n"
                        "$sakNewOffset = [uint64]$sakFirst.Offset + [uint64]$sakFirst.Size + "
                        "$sakAlign - 1\n"
                        "$sakNewOffset = $sakNewOffset - ($sakNewOffset % $sakAlign)\n"
                        "if ($sakNewOffset -ge $sakSplitEnd) { throw 'Split leaves no room for a "
                        "second partition' }\n"
                        "$new = New-Partition -DiskNumber %1 -Offset $sakNewOffset -Size "
                        "($sakSplitEnd - $sakNewOffset) -AssignDriveLetter\n"
                        "Format-Volume -Partition $new -FileSystem %4 -Confirm:$false\n"))
            .arg(operation.target.disk_number.value())
            .arg(operation.target.partition_number.value())
            .arg(uintArg(first_size), fs.toUpper());
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildConvertFileSystemScript(
    const PartitionOperation& operation) const {
    const QString letter = operation.target.drive_letter.left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("File-system conversion requires a drive letter"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Convert %1: to NTFS").arg(letter.toUpper());
    out.script = commonHeader(out.preview) +
                 QStringLiteral(
                     "$sakLabel = \"$((Get-Volume -DriveLetter %1 -ErrorAction "
                     "Stop).FileSystemLabel)\"\n"
                     "$sakLabel | convert.exe %1: /FS:NTFS /NoSecurity /X\n"
                     "exit $LASTEXITCODE\n")
                     .arg(letter.toUpper());
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildChangeClusterSizeScript(
    const PartitionOperation& operation) const {
    const auto payload = clusterSizePayload(operation);
    if (const QString blocker = clusterSizePayloadError(payload, operation); !blocker.isEmpty()) {
        return invalidScript(blocker);
    }

    PartitionScript out;
    out.preview = QStringLiteral("Change %1: cluster size to %2 bytes")
                      .arg(payload.drive.toUpper())
                      .arg(uintArg(payload.allocation_unit));
    // The functions go first: the setup ends by calling New-SakBackupFolder.
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 sakVolumeGuidFunctionScript() + robocopyManifestFunctionsScript() +
                 clusterSetupScript(payload) + clusterExecutionScript();
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildCloneOrImageScript(
    const PartitionOperation& operation) const {
    const CloneTransferSpec spec = cloneTransferSpec(operation);
    const QString blocker = validateCloneOrImageScript(operation, spec);
    if (!blocker.isEmpty()) {
        return invalidScript(blocker);
    }
    if (rawDevicePhysicalDriveNumber(spec.target).has_value() &&
        (payloadString(operation, QStringLiteral("target_disk_unique_id")).trimmed().isEmpty() ||
         payloadUInt64(operation, QStringLiteral("target_disk_size_bytes")) == 0)) {
        return invalidScript(QStringLiteral("Raw target disk identity was not pinned"));
    }

    PartitionScript out;
    out.preview = toDisplayString(operation.type) + QStringLiteral(" from ") + spec.source +
                  QStringLiteral(" to ") + spec.target;
    out.script = commonHeader(out.preview);
    if (operation.type == PartitionOperationType::CreateImage) {
        out.script += createImageDestinationGuardScript(
            spec.target,
            operation.target.disk_number.value(),
            payloadBool(operation, QStringLiteral("overwrite_confirmed")));
    }
    if (operation.type == PartitionOperationType::RestoreImage) {
        // The content pin names [SakLockedFilePath], which sak_script_types.dll defines since
        // 19b982d1: without the DLL loaded first every Restore Image stopped on "Unable to find
        // type" (operation proof, 2026-11-12).
        out.script += PartitionScriptBuilder::scriptTypesLoaderScript();
        out.script += restoreImageSourceAdmissionScript(spec.source);
        out.script += restoreImageContentPinScript(
            spec.source, payloadString(operation, QStringLiteral("source_sha256")));
        out.script += restoreImageSourceGuardScript(operation.target.disk_number.value());
    }
    out.script += cloneTransferScript(spec,
                                      operation,
                                      operation.type == PartitionOperationType::RestoreImage);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildOsMigrationScript(
    const PartitionOperation& operation) const {
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return invalidScript(QStringLiteral("Migrate OS requires target overwrite confirmation"));
    }
    const auto plan = osMigrationPlanFromJson(
        operation.payload.value(QStringLiteral("migration_plan")).toObject());
    if (!plan) {
        return invalidScript(QStringLiteral("Migrate OS has no plan worked out for its target"));
    }
    QString blocker;
    const QString text = buildOsMigrationScriptText(operation, *plan, &blocker);
    if (!blocker.isEmpty()) {
        return invalidScript(blocker);
    }
    PartitionScript out;
    out.preview = QStringLiteral("Migrate OS from Disk %1 to %2, %3")
                      .arg(operation.target.disk_number.value())
                      .arg(payloadString(operation, QStringLiteral("target_path")),
                           plan->route == OsMigrationRoute::Image
                               ? QStringLiteral("through a temporary image")
                               : QStringLiteral("block by block from a snapshot"));
    out.script = commonHeader(out.preview) + text;
    out.dry_run_script = osMigrationPlanSummary(*plan);
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

QString PartitionScriptBuilder::freeBootLetterFunctionScript() {
    return QStringLiteral(
        "function Get-SakFreeBootLetter([string]$preferred) {\n"
        "  $used = @([System.IO.DriveInfo]::GetDrives() | ForEach-Object { "
        "$_.Name.Substring(0, 1).ToUpperInvariant() })\n"
        "  $used += @(Get-Partition -ErrorAction Stop | Where-Object { "
        "[char]::IsLetter($_.DriveLetter) } | ForEach-Object { "
        "([string]$_.DriveLetter).ToUpperInvariant() })\n"
        "  foreach ($candidate in @($preferred) + @(90..68 | ForEach-Object { [string][char]$_ })) "
        "{\n"
        "    if ($used -notcontains $candidate) { return $candidate }\n"
        "  }\n"
        "  throw 'Boot repair found no free drive letter for the boot partition'\n"
        "}\n");
}

namespace {

QString biosBootRepairBody(const QString& windows_path, const QString& preferred_letter) {
    // bcdboot writes to the partition the firmware starts from, which seldom has a letter, so
    // this gives it one for the repair and takes it away again. bootsect writes the BIOS boot
    // code; Windows 10 and 11 have it, a Windows Server need not (GitHub's runner has none), so
    // its absence is a plain refusal before anything changes, never a failure halfway through.
    return QStringLiteral(
               "$sakBootsect = Join-Path ([Environment]::SystemDirectory) 'bootsect.exe'\n"
               "if (-not (Test-Path -LiteralPath $sakBootsect -PathType Leaf)) {\n"
               "  throw ('This Windows has no bootsect.exe ({0}), which BIOS boot repair needs to "
               "write the boot code, so nothing was changed.' -f $sakBootsect)\n"
               "}\n"
               "$sakBootDisk = @(Get-Disk | Where-Object { $_.IsBoot }) | Select-Object -First 1\n"
               "if (-not $sakBootDisk) { throw 'Boot repair could not find the disk this Windows "
               "started from' }\n"
               "$sakSystem = @(Get-Partition -DiskNumber $sakBootDisk.Number | Where-Object { "
               "$_.IsActive }) | Select-Object -First 1\n"
               "if (-not $sakSystem) { throw 'BIOS boot repair needs an active partition on the "
               "disk this Windows started from, and there is none' }\n"
               "$sakLettered = $false\n"
               "if ([char]::IsLetter($sakSystem.DriveLetter)) { $sakBootLetter = "
               "[string]$sakSystem.DriveLetter } else {\n"
               "  $sakBootLetter = Get-SakFreeBootLetter %2\n"
               "  Add-PartitionAccessPath -DiskNumber $sakSystem.DiskNumber -PartitionNumber "
               "$sakSystem.PartitionNumber -AccessPath \"${sakBootLetter}:\\\"\n"
               "  $sakLettered = $true\n"
               "}\n"
               "$code = 1\n"
               "try {\n"
               "  bcdboot.exe %1 /s \"${sakBootLetter}:\" /f BIOS\n"
               "  $code = $LASTEXITCODE\n"
               "  & $sakBootsect /nt60 \"${sakBootLetter}:\" /mbr\n"
               "  if ($LASTEXITCODE -ne 0 -and $code -eq 0) { $code = $LASTEXITCODE }\n"
               "} finally {\n"
               "  if ($sakLettered) { Remove-PartitionAccessPath -DiskNumber "
               "$sakSystem.DiskNumber -PartitionNumber $sakSystem.PartitionNumber -AccessPath "
               "\"${sakBootLetter}:\\\" }\n"
               "}\n"
               "reagentc.exe /info\n"
               "exit $code\n")
        .arg(PartitionScriptBuilder::quotePowerShell(windows_path),
             PartitionScriptBuilder::quotePowerShell(preferred_letter));
}

QString uefiBootRepairBody(const QString& windows_path, const QString& preferred_letter) {
    // Never a letter something else holds: mountvol would fail, bcdboot would write its files
    // to that drive, and the clean-up would take that drive's letter away.
    return QStringLiteral(
               "$sakBootLetter = Get-SakFreeBootLetter %2\n"
               "mountvol \"${sakBootLetter}:\" /S\n"
               "if ($LASTEXITCODE -ne 0) { throw \"Boot repair could not mount the EFI System "
               "Partition as ${sakBootLetter}:\" }\n"
               "$code = 1\n"
               "try { bcdboot.exe %1 /s \"${sakBootLetter}:\" /f UEFI; $code = $LASTEXITCODE }\n"
               "finally { mountvol \"${sakBootLetter}:\" /D }\n"
               "reagentc.exe /info\n"
               "exit $code\n")
        .arg(PartitionScriptBuilder::quotePowerShell(windows_path),
             PartitionScriptBuilder::quotePowerShell(preferred_letter));
}

}  // namespace

PartitionScript PartitionScriptBuilder::buildBootRepairScript(
    const PartitionOperation& operation) const {
    // No guessed C:\Windows: the caller names the installation whose boot files are rebuilt
    // (the panel passes the running system's Windows folder, which is not always on C:).
    if (payloadString(operation, QStringLiteral("repair_scope")) == QStringLiteral("attached")) {
        return buildAttachedBootRepairScript(operation);
    }
    const QString windows_path = payloadString(operation, QStringLiteral("windows_path")).trimmed();
    const QString esp_letter =
        payloadString(operation, QStringLiteral("esp_letter"), QStringLiteral("S")).left(1);
    const QString boot_mode =
        payloadString(operation, QStringLiteral("boot_mode"), QStringLiteral("UEFI"))
            .trimmed()
            .toUpper();
    if (windows_path.isEmpty()) {
        return invalidScript(QStringLiteral("Boot repair requires windows_path"));
    }
    if (!isValidDriveLetter(esp_letter)) {
        return invalidScript(QStringLiteral("Boot repair requires valid esp_letter"));
    }
    if (boot_mode != QStringLiteral("UEFI") && boot_mode != QStringLiteral("BIOS")) {
        return invalidScript(QStringLiteral("Boot repair requires UEFI or BIOS boot_mode"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Repair %1 boot files for %2").arg(boot_mode, windows_path);
    out.script = commonHeader(out.preview) + freeBootLetterFunctionScript();
    out.script += boot_mode == QStringLiteral("BIOS")
                      ? biosBootRepairBody(windows_path, esp_letter.toUpper())
                      : uefiBootRepairBody(windows_path, esp_letter.toUpper());
    out.timeout_seconds = kPartitionMediumTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildAttachedBootRepairScript(
    const PartitionOperation& operation) {
    const QString boot_mode =
        payloadString(operation, QStringLiteral("boot_mode")).trimmed().toUpper();
    if (boot_mode != QStringLiteral("UEFI") && boot_mode != QStringLiteral("BIOS")) {
        return invalidScript(QStringLiteral("Boot repair requires UEFI or BIOS boot_mode"));
    }
    if (operation.target.disk_unique_id.trimmed().isEmpty() ||
        operation.target.disk_size_bytes == 0) {
        return invalidScript(QStringLiteral("Boot repair of an attached disk needs its identity"));
    }
    PartitionScript out;
    out.preview = QStringLiteral("Repair %1 boot files for the Windows on Disk %2")
                      .arg(boot_mode)
                      .arg(operation.target.disk_number.value());
    out.script = commonHeader(out.preview) + requireDiskIdentity(operation.target) +
                 buildAttachedBootRepairScriptText(operation.target.disk_number.value(), boot_mode);
    out.timeout_seconds = kPartitionMediumTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildOptimizeSsdScript(
    const PartitionOperation& operation) const {
    const QString letter = validatedDriveLetter(operation).left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("SSD optimization requires a drive letter"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Run SSD ReTrim on %1:").arg(letter.toUpper());
    // ReTrim is an "Optimize Volume" storage job, which Windows finishes even if this script is
    // killed.
    out.script =
        commonHeader(out.preview) + QStringLiteral("fsutil behavior query DisableDeleteNotify\n") +
        windowsContinuedLine(
            WindowsContinuedWork::Retrim,
            uintArg(operation.target.size_bytes),
            QStringLiteral("Optimize-Volume -DriveLetter %1 -ReTrim -Verbose -ErrorAction Stop")
                .arg(letter.toUpper()));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildDefragVolumeScript(
    const PartitionOperation& operation) const {
    const QString letter = validatedDriveLetter(operation).left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("HDD defrag requires a drive letter"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Run HDD defrag on %1:").arg(letter.toUpper());
    out.script =
        commonHeader(out.preview) + bundledDriveRotationRateFunctionScript() +
        QStringLiteral(
            "$driveLetter = %1\n"
            "$partition = Get-Partition -DriveLetter $driveLetter -ErrorAction Stop\n"
            "$disk = Get-Disk -Number $partition.DiskNumber -ErrorAction Stop\n"
            "$mediaText = \"$($disk.FriendlyName) $($disk.BusType) $($disk.MediaType)\"\n"
            "$physical = Get-PhysicalDisk -ErrorAction Stop |\n"
            "    Where-Object { $_.DeviceId -eq \"$($disk.Number)\" } |\n"
            "    Select-Object -First 1\n"
            "if ($physical) { $mediaText = \"$mediaText $($physical.MediaType)\" }\n"
            "if ($mediaText -match '(?i)SSD|NVMe') {\n"
            "    throw \"Refusing HDD defrag on SSD/NVMe media: $mediaText\"\n"
            "}\n"
            "$hddText = \"$($disk.FriendlyName) $($disk.Model) $($disk.MediaType)\"\n"
            "if ($physical) { $hddText = \"$hddText $($physical.MediaType)\" }\n"
            "if ($hddText -notmatch '(?i)HDD|HARD') {\n"
            // Windows could not say, so the drive may. Windows saying SSD stopped above.
            "    $reportedNoMedia = $physical -and "
            "\"$($physical.MediaType)\" -ceq 'Unspecified'\n"
            "    if (-not $reportedNoMedia -or "
            "(Get-SakRotationRateRpm -DiskNumber $disk.Number) -le 0) {\n"
            "        throw \"Could not confirm HDD media classification: $mediaText\"\n"
            "    }\n"
            "}\n"
            "Optimize-Volume -DriveLetter $driveLetter -Analyze -Verbose -ErrorAction Stop\n")
            .arg(quotePowerShell(letter.toUpper())) +
        // The defrag and the scan are storage jobs Windows finishes even if this script
        // is killed; the analysis ends too quickly to matter.
        windowsContinuedLine(WindowsContinuedWork::Defragment,
                             uintArg(operation.target.size_bytes),
                             QStringLiteral(
                                 "Optimize-Volume -DriveLetter $driveLetter -Defrag -Verbose "
                                 "-ErrorAction Stop")) +
        volumeScanLine(volumeScanStatement(QStringLiteral("$driveLetter")),
                       uintArg(operation.target.size_bytes));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildBitLockerScript(
    const PartitionOperation& operation) const {
    const QString letter = validatedDriveLetter(operation).left(1);
    if (!isValidDriveLetter(letter)) {
        return invalidScript(QStringLiteral("BitLocker mutation requires a drive letter"));
    }

    const QString mountPoint = letter.toUpper() + QStringLiteral(":");
    const QString recoveryPassword =
        payloadString(operation, QStringLiteral("recovery_password")).trimmed();
    PartitionScript out;
    out.preview = toDisplayString(operation.type) + QStringLiteral(" ") + mountPoint;
    out.script = commonHeader(out.preview) + QStringLiteral(
                                                 "$mountPoint = %1\n"
                                                 "manage-bde.exe -status $mountPoint\n")
                                                 .arg(quotePowerShell(mountPoint));

    if (operation.type == PartitionOperationType::BitLockerUnlock) {
        if (recoveryPassword.isEmpty()) {
            return invalidScript(QStringLiteral("BitLocker unlock requires recovery_password"));
        }
        // Keep the recovery password out of the script text AND off every process command
        // line: the executor materializes it to a locked temp file, the script reads it into
        // a variable, and the in-process Unlock-BitLocker cmdlet consumes it (unlike
        // manage-bde.exe -RecoveryPassword, which exposes the value as a child-process argv).
        out.credential_files.append({
            .placeholder = QString::fromLatin1(kBitLockerRecoveryPlaceholder),
            .secret = recoveryPassword,
        });
        out.script += QStringLiteral(
                          "$recoveryPassword = (Get-Content -Raw -LiteralPath '%1').Trim()\n"
                          "Unlock-BitLocker -MountPoint $mountPoint "
                          "-RecoveryPassword $recoveryPassword -ErrorAction Stop | Out-Null\n")
                          .arg(QString::fromLatin1(kBitLockerRecoveryPlaceholder));
        // The script text now holds only the placeholder path, not the secret.
        out.dry_run_script = out.script;
    } else if (operation.type == PartitionOperationType::BitLockerSuspend) {
        out.script += QStringLiteral(
            "manage-bde.exe -protectors -disable $mountPoint\n"
            "if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n");
    } else {
        out.script += QStringLiteral(
            "manage-bde.exe -protectors -enable $mountPoint\n"
            "if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n");
    }

    out.script += QStringLiteral(
        "$state = Get-BitLockerVolume -MountPoint $mountPoint -ErrorAction Stop\n"
        "$state | Select-Object MountPoint,VolumeStatus,ProtectionStatus,LockStatus,"
        "EncryptionMethod | Format-List | Out-String | Write-Output\n");
    out.timeout_seconds = kPartitionMediumTaskTimeoutSeconds;
    return out;
}

namespace {

// Removes a folder tree without following a link: a junction or symbolic link inside it, or the
// folder itself being one, is removed as the link, never what it points to. Windows PowerShell
// 5.1's Remove-Item -Recurse goes through a junction and deletes what is behind it.
QString noFollowTreeRemovalFunctionScript() {
    return QStringLiteral(
        "function Remove-SakTreeNoFollow([string]$Path) {\n"
        "  $item = Get-Item -LiteralPath $Path -Force -ErrorAction Stop\n"
        "  if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {\n"
        "    if ($item.PSIsContainer) { [IO.Directory]::Delete($item.FullName, $false) } else { "
        "[IO.File]::Delete($item.FullName) }\n"
        "    return\n"
        "  }\n"
        "  if ($item.PSIsContainer) {\n"
        "    foreach ($child in @(Get-ChildItem -LiteralPath $item.FullName -Force -ErrorAction "
        "Stop)) { Remove-SakTreeNoFollow $child.FullName }\n"
        "    $item.Attributes = [IO.FileAttributes]::Normal\n"
        "    [IO.Directory]::Delete($item.FullName, $false)\n"
        "  } else {\n"
        "    $item.Attributes = [IO.FileAttributes]::Normal\n"
        "    [IO.File]::Delete($item.FullName)\n"
        "  }\n"
        "}\n");
}

// cipher /w fills the free space through files in an EFSTMPWP folder at the volume's root and
// removes them as it finishes; a killed cipher leaves them. The marker claims the folder for the
// application's cleanup only when it was not there before cipher started.
QString wipeFreeSpaceCommandScript(const QString& letter) {
    const QString drive = PartitionScriptBuilder::quotePowerShell(letter);
    // cipher finished and the free space was wiped, yet its EFSTMPWP folder stayed at the root
    // (testpc2, merged build 9170b149, F32): one this run made goes once cipher has exited 0,
    // without following a link (Remove-SakTreeNoFollow); one that was there before stays.
    return noFollowTreeRemovalFunctionScript() +
           QStringLiteral(
               "$sakCipherFolder = ('{0}:\\EFSTMPWP' -f %1)\n"
               "$sakCipherFolderWasThere = Test-Path -LiteralPath $sakCipherFolder\n"
               "if (-not $sakCipherFolderWasThere) { ")
               .arg(drive) +
           stopLeftoverCreatedStatement(StopLeftoverKind::CipherFolder, drive) +
           QStringLiteral(" }\ncipher.exe /w:%1:\\\n$sakCipherExit = $LASTEXITCODE\n").arg(letter) +
           QStringLiteral(
               "if ($sakCipherExit -eq 0 -and -not $sakCipherFolderWasThere -and "
               "(Test-Path -LiteralPath $sakCipherFolder)) { try { "
               "Remove-SakTreeNoFollow $sakCipherFolder } catch { Write-Output "
               "('WARNING: the free space was wiped, but cipher''s work folder {0} "
               "could not be removed: {1}' -f $sakCipherFolder, "
               "$_.Exception.Message) } }\n") +
           stopLeftoverReleasedStatement(StopLeftoverKind::CipherFolder, drive) +
           QStringLiteral("\nexit $sakCipherExit\n");
}

// The SSD ReTrim that goes before a Wipe Disk's clear, for every lettered volume on the disk. A
// disk with no partition table has no volumes, and is not asked for its partitions.
QString wipeDiskSsdPreludeScript(uint32_t disk_number) {
    return optionalDiskPartitionsFunctionScript() + optionalPartitionVolumeFunctionScript() +
           QStringLiteral(
               "$trimPartitions = @(if (\"$($sakWipeDisk.PartitionStyle)\" -ne 'RAW') { "
               "Get-SakOptionalDiskPartitions -DiskNumber %1 })\n"
               "$trimVolumes = @($trimPartitions | ForEach-Object { "
               "Get-SakOptionalPartitionVolume $_ } | Where-Object { $_.DriveLetter })\n"
               "foreach ($volume in $trimVolumes) { ")
               .arg(disk_number) +
           // Each ReTrim is a storage job Windows finishes even if this script is killed.
           windowsContinuedStatement(WindowsContinuedWork::Retrim,
                                     QStringLiteral("$volume.Size"),
                                     QStringLiteral("Optimize-Volume -DriveLetter "
                                                    "$volume.DriveLetter -ReTrim -Verbose "
                                                    "-ErrorAction Stop")) +
           QStringLiteral(" }\n");
}

// Clear, initialize as GPT, full format one partition across the disk, then clear again. A new
// drive has no partition table: Clear-Disk refuses it ("The disk has not been initialized"), and
// there is nothing on it to clear, so the first clear is skipped for it and the wipe goes on
// from Initialize-Disk.
QString wipeDiskCommandScript(const PartitionOperation& operation) {
    const uint32_t disk_number = operation.target.disk_number.value();
    return QStringLiteral("$sakWipeDisk = Get-Disk -Number %1 -ErrorAction Stop\n")
               .arg(disk_number) +
           (payloadBool(operation, QStringLiteral("ssd_secure_erase"))
                ? wipeDiskSsdPreludeScript(disk_number)
                : QString()) +
           (QStringLiteral("if (\"$($sakWipeDisk.PartitionStyle)\" -ne 'RAW') { Clear-Disk "
                           "-Number %1 -RemoveData -RemoveOEM -Confirm:$false }\n"
                           "Initialize-Disk -Number %1 -PartitionStyle GPT\n"
                           "$p = New-Partition -DiskNumber %1 -UseMaximumSize\n") +
            // The full format is the storage job that kept writing for half an hour after the
            // application and its helper were killed.
            windowsContinuedLine(WindowsContinuedWork::FullFormat,
                                 QStringLiteral("$p.Size"),
                                 QStringLiteral("$p | Format-Volume -FileSystem NTFS -Full "
                                                "-NewFileSystemLabel 'SAK_WIPE' -Confirm:$false")) +
            QStringLiteral("Remove-Partition -DiskNumber %1 -PartitionNumber $p.PartitionNumber "
                           "-Confirm:$false\n"
                           "Clear-Disk -Number %1 -RemoveData -RemoveOEM -Confirm:$false\n"))
               .arg(disk_number);
}

}  // namespace

PartitionScript PartitionScriptBuilder::buildWipeScript(const PartitionOperation& operation) const {
    PartitionScript out;
    if (operation.type == PartitionOperationType::WipeFreeSpace) {
        const QString letter = operation.target.drive_letter.left(1);
        if (!isValidDriveLetter(letter)) {
            return invalidScript(QStringLiteral("Free-space wipe requires a drive letter"));
        }
        out.preview = QStringLiteral("Wipe free space on %1:").arg(letter.toUpper());
        out.script = commonHeader(out.preview) + wipeFreeSpaceCommandScript(letter.toUpper());
        out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
        return out;
    }
    if (operation.type == PartitionOperationType::WipeDisk) {
        out.preview = QStringLiteral("Wipe Disk %1").arg(operation.target.disk_number.value());
        out.script = commonHeader(out.preview) +
                     fullFormatAllowedScript(operation.target.disk_number.value(),
                                             QStringLiteral("Wipe Disk")) +
                     wipeDiskCommandScript(operation);
        out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
        return out;
    }
    out.preview = QStringLiteral("Full format Disk %1 Partition %2")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value());
    out.script = commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
                 fullFormatAllowedScript(operation.target.disk_number.value(),
                                         QStringLiteral("Wiping a partition")) +
                 windowsContinuedLine(
                     WindowsContinuedWork::FullFormat,
                     uintArg(operation.target.size_bytes),
                     QStringLiteral("$p | Format-Volume -FileSystem NTFS -Full -Confirm:$false"));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildMovePartitionScript(
    const PartitionOperation& operation) const {
    const auto payload = movePartitionScriptPayload(operation);
    const QString payloadError = movePartitionPayloadError(payload, operation);
    if (!payloadError.isEmpty()) {
        return invalidScript(payloadError);
    }

    PartitionScript out;
    out.preview = QStringLiteral("Move Disk %1 Partition %2")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value());
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        backupRestoreHelpersScript() +
        (QStringLiteral("$drive = %1\n"
                        "$sourceRoot = ('{0}:\\' -f $drive)\n"
                        "$backupRoot = %2\n"
                        "$fileSystem = %3\n"
                        "$label = %4\n"
                        "$targetOffset = [uint64]%5\n"
                        "$targetSize = [uint64]%6\n"
                        "$backupRootFull = Assert-SakBackupRoot $backupRoot @($sourceRoot)\n"
                        "$backupPath = Join-Path $backupRootFull ('sak-move-backup-{0}' -f "
                        "[guid]::NewGuid().ToString('N'))\n"
                        "New-SakBackupFolder $backupPath\n"
                        "Invoke-SakBackupViaShadow $sourceRoot $backupPath\n"
                        "$backupManifest = @(Get-SakFileManifest $backupPath)\n"
                        "Remove-Partition -DiskNumber %7 -PartitionNumber %8 -Confirm:$false\n"
                        "$newPartition = New-Partition -DiskNumber %7 -Size $targetSize -Offset "
                        "$targetOffset -DriveLetter $drive\n"
                        "Format-Volume -Partition $newPartition -FileSystem $fileSystem "
                        "-NewFileSystemLabel $label -Confirm:$false -Force\n"
                        "Invoke-SakRobocopy $backupPath $sourceRoot\n"
                        "$restoredManifest = @(Get-SakFileManifest $sourceRoot)\n"
                        "Assert-SakManifestMatch $backupManifest $restoredManifest\n") +
         volumeScanLine(volumeScanStatement(QStringLiteral("$drive")),
                        QStringLiteral("$targetSize")) +
         QStringLiteral("Get-Partition -DiskNumber %7 | Sort-Object Offset | Format-Table "
                        "DiskNumber,PartitionNumber,DriveLetter,Offset,Size,Type -AutoSize\n"))
            .arg(quotePowerShell(payload.drive),
                 quotePowerShell(QDir::toNativeSeparators(payload.backup_directory)),
                 quotePowerShell(payload.file_system),
                 quotePowerShell(payload.label),
                 uintArg(payload.target_offset),
                 uintArg(payload.target_size),
                 QString::number(operation.target.disk_number.value()),
                 QString::number(operation.target.partition_number.value()));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildConvertPrimaryLogicalScript(
    const PartitionOperation& operation) const {
    const auto payload = primaryLogicalScriptPayload(operation);
    const QString payloadError = primaryLogicalPayloadError(payload, operation);
    if (!payloadError.isEmpty()) {
        return invalidScript(payloadError);
    }

    const QString logicalBranch = payload.make_logical ? QStringLiteral("$true")
                                                       : QStringLiteral("$false");
    PartitionScript out;
    out.preview = QStringLiteral("Convert Disk %1 Partition %2 to %3")
                      .arg(operation.target.disk_number.value())
                      .arg(operation.target.partition_number.value())
                      .arg(payload.make_logical ? QStringLiteral("logical")
                                                : QStringLiteral("primary"));
    out.script =
        commonHeader(out.preview) + requirePartitionIdentity(operation.target) +
        backupRestoreHelpersScript() + diskPartRunnerScript() +
        (QStringLiteral(
             "$drive = %1\n"
             "$sourceRoot = ('{0}:\\' -f $drive)\n"
             "$backupRoot = %2\n"
             "$sourceSizeMb = %3\n"
             "$extendedSizeMb = [int]($sourceSizeMb + 128)\n"
             "$fileSystem = %4\n"
             "$label = %5\n"
             "$makeLogical = %6\n"
             // A logical partition sits in an extended container, which Windows lists as a
             // partition of its own: only the data partitions count, by the rule the safety
             // validator applies to the scan (dataPartitionsOnlyPowerShell; operation proof, merged
             // build 9170b149, F18 in the script after fix9 took it out of the validator).
             "$parts = @(Get-Partition -DiskNumber %7 -ErrorAction Stop | %8)\n"
             "if ($parts.Count -ne 1) { throw 'Primary/logical conversion requires a single data "
             "partition on the disk' }\n"
             "$backupRootFull = Assert-SakBackupRoot $backupRoot @($sourceRoot)\n"
             "$backupPath = Join-Path $backupRootFull ('sak-primary-logical-backup-{0}' -f "
             "[guid]::NewGuid().ToString('N'))\n"
             "New-SakBackupFolder $backupPath\n"
             "Invoke-SakBackupViaShadow $sourceRoot $backupPath\n"
             "$backupManifest = @(Get-SakFileManifest $backupPath)\n"
             "$lines = @('select disk %7','clean','convert mbr')\n"
             "if ($makeLogical) { $lines += ('create partition extended size={0}' -f "
             "$extendedSizeMb); $lines += ('create partition logical size={0}' -f $sourceSizeMb) "
             "}\n"
             "else { $lines += ('create partition primary size={0}' -f $sourceSizeMb) }\n"
             "$lines += ('format fs={0} quick label=\"{1}\"' -f $fileSystem, $label)\n"
             "$lines += ('assign letter={0}' -f $drive)\n"
             "Invoke-SakDiskPart $lines\n"
             "Assert-SakDiskPartVolume $drive (Get-SakManifestBytes $backupManifest)\n"
             "Invoke-SakRobocopy $backupPath $sourceRoot\n"
             "$restoredManifest = @(Get-SakFileManifest $sourceRoot)\n"
             "Assert-SakManifestMatch $backupManifest $restoredManifest\n") +
         volumeScanLine(volumeScanStatement(QStringLiteral("$drive"))) +
         QStringLiteral("Get-Partition -DiskNumber %7 | Sort-Object Offset | Format-Table "
                        "DiskNumber,PartitionNumber,DriveLetter,Offset,Size,Type -AutoSize\n"))
            .arg(quotePowerShell(payload.drive),
                 quotePowerShell(QDir::toNativeSeparators(payload.backup_directory)),
                 sizeMbArg(payload.source_size),
                 quotePowerShell(payload.file_system),
                 quotePowerShell(payload.label),
                 logicalBranch,
                 QString::number(operation.target.disk_number.value()),
                 dataPartitionsOnlyPowerShell());
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildChangeVolumeSerialNumberScript(
    const PartitionOperation& operation) const {
    const QString drive = validatedDriveLetter(operation).left(1).toUpper();
    const QString fs =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("NTFS"))
            .trimmed()
            .toUpper();
    const QString label = payloadString(operation, QStringLiteral("label"), QStringLiteral("Data"));
    const QString backupDirectory =
        payloadString(operation, QStringLiteral("backup_directory")).trimmed();
    if (!isValidDriveLetter(drive)) {
        return invalidScript(QStringLiteral("Volume serial-number change requires drive letter"));
    }
    if (!isSupportedFileSystem(fs)) {
        return invalidScript(QStringLiteral("Unsupported file system"));
    }
    if (backupDirectory.isEmpty()) {
        return invalidScript(
            QStringLiteral("Volume serial-number change requires backup_directory"));
    }
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return invalidScript(
            QStringLiteral("Volume serial-number change requires destructive confirmation"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Regenerate serial number on %1:").arg(drive);
    out.script =
        commonHeader(out.preview) + backupRestoreHelpersScript() +
        (QStringLiteral(
             "$drive = %1\n"
             "$sourceRoot = ('{0}:\\' -f $drive)\n"
             "$backupRoot = %2\n"
             "$fileSystem = %3\n"
             "$label = %4\n"
             "function Get-SakVolumeSerial([string]$d) { $output = cmd.exe /c \"vol ${d}:\"; "
             "$match "
             "= [regex]::Match(($output -join \"`n\"), '[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}'); if (-not "
             "$match.Success) { throw \"Could not read volume serial for ${d}:\" }; return "
             "$match.Value.ToUpperInvariant() }\n"
             "$beforeSerial = Get-SakVolumeSerial $drive\n"
             "$backupRootFull = Assert-SakBackupRoot $backupRoot @($sourceRoot)\n"
             "$backupPath = Join-Path $backupRootFull ('sak-serial-backup-{0}' -f "
             "[guid]::NewGuid().ToString('N'))\n"
             "New-SakBackupFolder $backupPath\n"
             "Invoke-SakBackupViaShadow $sourceRoot $backupPath\n"
             "$backupManifest = @(Get-SakFileManifest $backupPath)\n"
             "Format-Volume -DriveLetter $drive -FileSystem $fileSystem -NewFileSystemLabel $label "
             "-Confirm:$false -Force\n"
             "$afterSerial = Get-SakVolumeSerial $drive\n"
             "if ($afterSerial -eq $beforeSerial) { throw 'Volume serial number did not change "
             "after reformat' }\n"
             "Invoke-SakRobocopy $backupPath $sourceRoot\n"
             "$restoredManifest = @(Get-SakFileManifest $sourceRoot)\n"
             "Assert-SakManifestMatch $backupManifest $restoredManifest\n") +
         volumeScanLine(volumeScanStatement(QStringLiteral("$drive"))) +
         QStringLiteral("Write-Output ('Volume serial changed from {0} to {1}' -f $beforeSerial, "
                        "$afterSerial)\n"))
            .arg(quotePowerShell(drive),
                 quotePowerShell(QDir::toNativeSeparators(backupDirectory)),
                 quotePowerShell(fs),
                 quotePowerShell(label));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

namespace {

// Get-Disk does not list a dynamic disk until it has been converted, so it is found the way the
// scan found it. The scan named a volume, and only here can the whole of that volume be seen.
QString dynamicDiskAdmissionScript(const PartitionTarget& target) {
    return dynamicDiskFunctionsScript() +
           QStringLiteral(
               "$disk = @(Get-SakDynamicDisks | Where-Object { [int]$_.Number -eq %1 }) | "
               "Select-Object -First 1\n"
               "if (-not $disk) { throw 'Disk %1 is not a dynamic disk now' }\n"
               "$sakExpectedDisk = %2\n"
               "if ($sakExpectedDisk -and \"$($disk.UniqueId)\" -ne $sakExpectedDisk) { throw "
               "'Disk identity changed since this was queued' }\n"
               "if ($disk.IsBoot -or $disk.IsSystem) { throw 'Current OS disk dynamic-to-basic "
               "conversion is blocked' }\n"
               "if ($disk.IsReadOnly) { throw 'Target disk is read-only' }\n"
               "if ($disk.VolumeSpansDisks) { throw 'A volume on this disk also lies on another "
               "disk, and only a simple volume converts directly. Nothing was changed.' }\n")
               .arg(target.disk_number.value())
               .arg(PartitionScriptBuilder::quotePowerShell(target.disk_unique_id.trimmed()));
}

}  // namespace

// Sanitize Disk: the drive erases itself (nvme_sanitize.ps1). The disk is pinned by its identity
// before anything is asked of it, and the script asks the drive and Windows again everything the
// queue checked from the scan.
PartitionScript PartitionScriptBuilder::buildSanitizeDiskScript(
    const PartitionOperation& operation) const {
    const QString method = payloadString(operation, QStringLiteral("sanitize_method")).trimmed();
    if (method != QStringLiteral("block-erase") && method != QStringLiteral("crypto-erase")) {
        return invalidScript(QStringLiteral("Sanitize needs Block Erase or Crypto Erase"));
    }
    if (operation.target.kind != PartitionTargetKind::Disk ||
        operation.target.disk_unique_id.trimmed().isEmpty() ||
        operation.target.disk_size_bytes == 0) {
        return invalidScript(QStringLiteral("Destructive disk identity was not pinned"));
    }
    if (!payloadBool(operation, QStringLiteral("sanitize_confirmed"))) {
        return invalidScript(QStringLiteral("Sanitize needs its typed confirmation"));
    }
    PartitionScript out;
    out.preview = QStringLiteral("Sanitize Disk %1 (%2)")
                      .arg(operation.target.disk_number.value())
                      .arg(nvmeSanitizeMethodText(method));
    out.script = commonHeader(out.preview) + requireDiskIdentity(operation.target) +
                 nvmeSanitizeFunctionsScript() +
                 QStringLiteral("Invoke-SakNvmeSanitize -DiskNumber %1 -Method %2\n")
                     .arg(operation.target.disk_number.value())
                     .arg(quotePowerShell(method));
    // The drive may take hours; nothing stops it once it has the command.
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

PartitionScript PartitionScriptBuilder::buildConvertDynamicDiskToBasicScript(
    const PartitionOperation& operation) const {
    const uint64_t sourceSize = payloadUInt64(operation, QStringLiteral("source_size_bytes"));
    const QString drive = validatedDriveLetter(operation);
    const QString fs =
        payloadString(operation, QStringLiteral("file_system"), QStringLiteral("NTFS"))
            .trimmed()
            .toLower();
    const QString label = diskPartLabel(
        payloadString(operation, QStringLiteral("label"), QStringLiteral("SAKBASIC")));
    const QString backupDirectory =
        payloadString(operation, QStringLiteral("backup_directory")).trimmed();
    if (sourceSize == 0 || !isValidDriveLetter(drive)) {
        return invalidScript(
            QStringLiteral("Dynamic-to-basic conversion requires source size and drive letter"));
    }
    if (!isSupportedFileSystem(fs)) {
        return invalidScript(QStringLiteral("Unsupported file system"));
    }
    if (backupDirectory.isEmpty()) {
        return invalidScript(
            QStringLiteral("Dynamic-to-basic conversion requires backup_directory"));
    }
    if (!payloadBool(operation, QStringLiteral("target_wipe_confirmed"))) {
        return invalidScript(
            QStringLiteral("Dynamic-to-basic conversion requires destructive confirmation"));
    }

    PartitionScript out;
    out.preview = QStringLiteral("Convert Dynamic Disk %1 to Basic")
                      .arg(operation.target.disk_number.value());
    out.script =
        commonHeader(out.preview) + dynamicDiskAdmissionScript(operation.target) +
        backupRestoreHelpersScript() + diskPartRunnerScript() +
        (QStringLiteral(
             "$drive = %1\n"
             "$sourceRoot = ('{0}:\\' -f $drive)\n"
             "$backupRoot = %2\n"
             "$sourceSizeMb = %3\n"
             "$fileSystem = %4\n"
             "$label = %5\n"
             "$backupRootFull = Assert-SakBackupRoot $backupRoot @($sourceRoot)\n"
             "$backupPath = Join-Path $backupRootFull ('sak-dynamic-basic-backup-{0}' -f "
             "[guid]::NewGuid().ToString('N'))\n"
             "New-SakBackupFolder $backupPath\n"
             "Invoke-SakBackupViaShadow $sourceRoot $backupPath\n"
             "$backupManifest = @(Get-SakFileManifest $backupPath)\n"
             "$lines = @(('select volume ' + $drive),'delete volume override','select disk "
             "%6','convert basic',('create partition primary size={0}' -f $sourceSizeMb),('format "
             "fs={0} quick label=\"{1}\"' -f $fileSystem, $label),('assign letter={0}' -f "
             "$drive))\n"
             "Invoke-SakDiskPart $lines\n"
             "Update-HostStorageCache -ErrorAction Stop\n"
             "Assert-SakDiskPartVolume $drive (Get-SakManifestBytes $backupManifest)\n"
             "Invoke-SakRobocopy $backupPath $sourceRoot\n"
             "$restoredManifest = @(Get-SakFileManifest $sourceRoot)\n"
             "Assert-SakManifestMatch $backupManifest $restoredManifest\n") +
         volumeScanLine(volumeScanStatement(QStringLiteral("$drive"))) +
         QStringLiteral("Get-Disk -Number %6 | Format-List "
                        "Number,PartitionStyle,IsBoot,IsSystem,IsReadOnly\n"))
            .arg(quotePowerShell(drive),
                 quotePowerShell(QDir::toNativeSeparators(backupDirectory)),
                 sizeMbArg(sourceSize),
                 quotePowerShell(fs),
                 quotePowerShell(label),
                 QString::number(operation.target.disk_number.value()));
    out.timeout_seconds = kPartitionLongTaskTimeoutSeconds;
    return out;
}

}  // namespace sak
