// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file app_partition_op_parse.h
/// @brief Shared, header-only mapping from AI-assistant partition-op args to a
/// sak::PartitionOperation. ONE copy so the preview op (read-only) and the apply
/// op (mutating) can never drift: the KIND is fixed by the operation, never
/// inferred from which args were supplied, and byte counts convert without UB.

#pragma once

#include "sak/partition_manager_types.h"

#include <QJsonObject>
#include <QLatin1String>
#include <QString>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>

namespace sak {

// A parsed partition op: its enum type plus the target KIND the safety validator
// expects for it. Kind is fixed by the operation, never inferred from which args
// the model supplied -- a partition-scoped op (format/delete/resize/...) must be
// validated on the partition path even when partition_number is omitted, so that a
// missing/invalid partition surfaces as a BLOCKER, never a false "ALLOWED" from the
// rule-less whole-disk path.
struct ParsedPartitionOp {
    PartitionOperationType type;
    PartitionTargetKind kind;
};

namespace partition_op_names {

struct Name {
    const char* name;
    PartitionOperationType type;
    PartitionTargetKind kind;
};

inline constexpr PartitionTargetKind kDisk = PartitionTargetKind::Disk;
inline constexpr PartitionTargetKind kPart = PartitionTargetKind::Partition;
inline constexpr PartitionTargetKind kFree = PartitionTargetKind::Unallocated;

// Canonical snake_case name -> (operation type, required target kind). Deliberately
// a CURATED subset of PartitionOperationType: the disk/partition layout ops a
// technician assistant reasons about. The APFS/HFS foreign-file-surgery, imaging,
// and BitLocker/defrag types are a different domain and are omitted -- these ops
// preview/apply "a partition-layout change", nothing else.
inline constexpr auto kNames = std::to_array<Name>({
    // Unallocated-scoped (the only op the validator accepts for free space).
    {.name = "create", .type = PartitionOperationType::Create, .kind = kFree},
    // Partition-scoped.
    {.name = "delete", .type = PartitionOperationType::Delete, .kind = kPart},
    {.name = "format", .type = PartitionOperationType::Format, .kind = kPart},
    {.name = "resize", .type = PartitionOperationType::Resize, .kind = kPart},
    {
        .name = "allocate_free_space",
        .type = PartitionOperationType::AllocateFreeSpace,
        .kind = kPart,
    },
    {.name = "set_drive_letter", .type = PartitionOperationType::SetDriveLetter, .kind = kPart},
    {
        .name = "set_partition_label",
        .type = PartitionOperationType::SetPartitionLabel,
        .kind = kPart,
    },
    {
        .name = "set_partition_active",
        .type = PartitionOperationType::SetPartitionActive,
        .kind = kPart,
    },
    {
        .name = "set_partition_hidden",
        .type = PartitionOperationType::SetPartitionHidden,
        .kind = kPart,
    },
    {
        .name = "set_partition_type_id",
        .type = PartitionOperationType::SetPartitionTypeId,
        .kind = kPart,
    },
    {
        .name = "check_file_system",
        .type = PartitionOperationType::CheckFileSystem,
        .kind = kPart,
    },
    {.name = "merge", .type = PartitionOperationType::Merge, .kind = kPart},
    {.name = "split", .type = PartitionOperationType::Split, .kind = kPart},
    {.name = "move_partition", .type = PartitionOperationType::MovePartition, .kind = kPart},
    {.name = "clone_partition", .type = PartitionOperationType::ClonePartition, .kind = kPart},
    {.name = "wipe_partition", .type = PartitionOperationType::WipePartition, .kind = kPart},
    {.name = "wipe_free_space", .type = PartitionOperationType::WipeFreeSpace, .kind = kPart},
    // Disk-scoped.
    {
        .name = "convert_partition_style",
        .type = PartitionOperationType::ConvertPartitionStyle,
        .kind = kDisk,
    },
    {.name = "initialize_disk", .type = PartitionOperationType::InitializeDisk, .kind = kDisk},
    {
        .name = "delete_all_partitions",
        .type = PartitionOperationType::DeleteAllPartitions,
        .kind = kDisk,
    },
    {.name = "clone_disk", .type = PartitionOperationType::CloneDisk, .kind = kDisk},
    {.name = "wipe_disk", .type = PartitionOperationType::WipeDisk, .kind = kDisk},
});

}  // namespace partition_op_names

[[nodiscard]] inline std::optional<ParsedPartitionOp> parsePartitionOpType(const QString& name) {
    for (const partition_op_names::Name& entry : partition_op_names::kNames) {
        if (name == QLatin1String(entry.name)) {
            return ParsedPartitionOp{.type = entry.type, .kind = entry.kind};
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline QString supportedPartitionOpTypes() {
    return QStringLiteral(
        "create, delete, format, resize, allocate_free_space, set_drive_letter, "
        "set_partition_label, set_partition_active, set_partition_hidden, "
        "set_partition_type_id, check_file_system, convert_partition_style, merge, split, "
        "move_partition, initialize_disk, delete_all_partitions, clone_disk, clone_partition, "
        "wipe_partition, wipe_disk, wipe_free_space");
}

// What the model puts in a partition op's payload, by operation: intent only. One text for the
// preview and the apply schema. The app derives the rest (assistantPartitionOperation): the
// partition's identity, the file system a resize or a check acts on, the routing to S.A.K.'s
// bundled tools and the raw path they write, and the confirmation the person gives in the app.
[[nodiscard]] inline QString partitionOperationPayloadDescription() {
    return QStringLiteral(
        "Operation fields, by operation (intent only). create: size_bytes, "
        "relative_offset_bytes, file_system (NTFS, exFAT, FAT32 or ReFS; for ext2, ext3, ext4, "
        "HFS+, HFSX, APFS or Linux swap, create the partition with a Windows file system, then "
        "format it as that file system), allocation_unit_bytes (0 for the default), label, "
        "full_format, drive_letter, gpt_type or mbr_type. format: file_system (NTFS, exFAT, "
        "FAT32, ReFS, ext2, ext3, ext4, HFS+, HFSX, APFS or Linux swap), allocation_unit_bytes, "
        "label, full_format, and linux_swap_page_size_bytes for Linux swap. resize: "
        "target_size_bytes (the file system comes from the disk scan; ext is resized with "
        "S.A.K.'s bundled tools; FAT32 and exFAT are not resized). check_file_system: nothing "
        "(the file system comes from the disk scan). set_drive_letter: new_drive_letter. "
        "set_partition_label: label. set_partition_hidden: hidden. set_partition_active: active. "
        "set_partition_type_id: type_id (MBR: one byte in hex, such as 07 or 83; GPT: a GUID). "
        "split: first_size_bytes, new_file_system. merge: source_partition_number, target_folder. "
        "initialize_disk and convert_partition_style: target_style (GPT or MBR). "
        "move_partition and allocate_free_space are refused here: each copies the volume's files "
        "to a backup folder first, which S.A.K. checks only when the person queues the operation "
        "in Partition Manager, so ask the person to queue them there. Never send "
        "non_native_file_system_tool, target_wipe_confirmed or (for format, resize and "
        "check_file_system) target_path: S.A.K. sets them, and the person confirms a change to a "
        "disk in S.A.K.'s own dialog. A payload that carries one is refused.");
}

// Convert an untrusted JSON byte-count double to uint64_t with no UB: a negative,
// NaN, or out-of-range magnitude never reaches a floating-to-unsigned cast that
// [conv.fpint] leaves undefined. Callers reject negatives up front; this is the
// belt-and-suspenders clamp.
[[nodiscard]] inline uint64_t safeByteCount(double value) {
    if (!(value > 0.0)) {  // <= 0 or NaN
        return 0;
    }
    constexpr double kUint64Ceiling = 18446744073709551616.0;  // 2^64
    if (value >= kUint64Ceiling) {
        return std::numeric_limits<uint64_t>::max();
    }
    return static_cast<uint64_t>(value);
}

// Build the validator/executor target. The KIND is fixed by the operation (passed
// in), not inferred from which args are present, so a partition-scoped op with
// no/invalid partition_number is still validated on the partition path. offset/size
// can exceed 2^31, so read them as double (exact for ints < 2^53) and convert
// without UB.
[[nodiscard]] inline PartitionTarget buildPartitionOpTarget(const QJsonObject& args,
                                                            uint32_t disk_number,
                                                            PartitionTargetKind kind) {
    PartitionTarget target;
    target.kind = kind;
    target.disk_number = DiskNumber{disk_number};
    target.partition_number = PartitionNumber{
        static_cast<uint32_t>(args.value(QStringLiteral("partition_number")).toInt(0))};
    target.offset_bytes = safeByteCount(args.value(QStringLiteral("offset_bytes")).toDouble(0.0));
    target.size_bytes = safeByteCount(args.value(QStringLiteral("size_bytes")).toDouble(0.0));
    return target;
}

}  // namespace sak
