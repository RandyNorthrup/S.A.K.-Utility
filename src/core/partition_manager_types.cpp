// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_manager_types.cpp
/// @brief Shared type helpers for Partition Manager.

#include "sak/partition_manager_types.h"

#include "sak/format_utils.h"

#include <QUuid>

namespace sak {

namespace {

// Names for the core block/partition-level operations (Create..Initialize Disk).
QStringList corePartitionOperationNames() {
    return {
        QStringLiteral("Create Partition"),
        QStringLiteral("Delete Partition"),
        QStringLiteral("Format Partition"),
        QStringLiteral("Set Drive Letter"),
        QStringLiteral("Set Partition Label"),
        QStringLiteral("Check File System"),
        // Display names say what the operation does; the enum values (the stable IDs) keep their
        // historical names. SurfaceTest scans file systems -- it never read the disk surface.
        QStringLiteral("Scan File Systems"),
        QStringLiteral("Partition Recovery Scan"),
        QStringLiteral("Restore Recovered Partition"),
        QStringLiteral("Hide/Unhide Partition"),
        QStringLiteral("Set Active/Inactive"),
        QStringLiteral("Change Partition Type ID"),
        QStringLiteral("Initialize Disk"),
    };
}

// Names for the advanced layout / clone / imaging / wipe operations.
QStringList advancedPartitionOperationNames() {
    return {
        QStringLiteral("Delete All Partitions"),
        QStringLiteral("Resize Partition"),
        QStringLiteral("Allocate Free Space"),
        QStringLiteral("Convert MBR/GPT"),
        QStringLiteral("Merge Partitions"),
        QStringLiteral("Split Partition"),
        QStringLiteral("Convert File System"),
        QStringLiteral("Change Cluster Size"),
        QStringLiteral("Clone Disk"),
        QStringLiteral("Clone Partition"),
        QStringLiteral("Create Image"),
        QStringLiteral("Restore Image"),
        QStringLiteral("Migrate OS"),
        QStringLiteral("Repair Boot"),
        QStringLiteral("TRIM SSD Volume"),
        QStringLiteral("Defrag Volume"),
        QStringLiteral("BitLocker Unlock"),
        QStringLiteral("BitLocker Suspend"),
        QStringLiteral("BitLocker Resume"),
        QStringLiteral("Wipe Partition"),
        QStringLiteral("Wipe Disk"),
        QStringLiteral("Wipe Free Space"),
        QStringLiteral("Move Partition"),
        QStringLiteral("Convert Primary/Logical"),
        QStringLiteral("Reformat for New Volume Serial"),
        QStringLiteral("Convert Dynamic Disk to Basic"),
    };
}

// Names for the APFS root file-system mutation operations.
QStringList apfsOperationNames() {
    return {
        QStringLiteral("APFS Write Root File"),
        QStringLiteral("APFS Patch Root File"),
        QStringLiteral("APFS Patch Root Directory File"),
        QStringLiteral("APFS Delete Root File"),
        QStringLiteral("APFS Write Root Directory File"),
        QStringLiteral("APFS Delete Root Directory File"),
        QStringLiteral("APFS Create Root Directory"),
        QStringLiteral("APFS Delete Root Directory"),
        QStringLiteral("APFS Change Volume Label"),
        QStringLiteral("APFS Snapshot Create"),
        QStringLiteral("APFS Snapshot Delete"),
        QStringLiteral("APFS Snapshot Revert"),
        QStringLiteral("APFS Clone Root File"),
        QStringLiteral("APFS Hardlink Root File"),
        QStringLiteral("APFS Resize Container"),
    };
}

// Names for the HFS catalog / fork / attribute mutation operations.
QStringList hfsOperationNames() {
    return {
        QStringLiteral("HFS Overwrite File"),
        QStringLiteral("HFS Replace File"),
        QStringLiteral("HFS Grow File"),
        QStringLiteral("HFS Truncate File"),
        QStringLiteral("HFS Replace Resource Fork"),
        QStringLiteral("HFS Grow Resource Fork"),
        QStringLiteral("HFS Truncate Resource Fork"),
        QStringLiteral("HFS Create Empty File"),
        QStringLiteral("HFS Create File"),
        QStringLiteral("HFS Delete Empty File"),
        QStringLiteral("HFS Delete File"),
        QStringLiteral("HFS Create Empty Folder"),
        QStringLiteral("HFS Delete Empty Folder"),
        QStringLiteral("HFS Delete Folder Tree"),
        QStringLiteral("HFS Rename/Move Catalog Entry"),
        QStringLiteral("HFS Replace Inline Attribute"),
        QStringLiteral("HFS Replace Fork Attribute"),
        QStringLiteral("HFS Grow Fork Attribute"),
        QStringLiteral("HFS Create Symlink"),
        QStringLiteral("HFS Create Hardlink"),
        QStringLiteral("HFS Delete Hardlink"),
    };
}

// Builds the operation-name table in PartitionOperationType enum order.
QStringList buildPartitionOperationNames() {
    QStringList names = corePartitionOperationNames();
    names += advancedPartitionOperationNames();
    names += apfsOperationNames();
    names += hfsOperationNames();
    names += QStringLiteral("Sanitize Disk");
    return names;
}

}  // namespace

QString toDisplayString(PartitionOperationType type) {
    static const QStringList kNames = buildPartitionOperationNames();
    const int index = static_cast<int>(type);
    return index >= 0 && index < kNames.size() ? kNames.at(index)
                                               : QStringLiteral("Unknown Operation");
}

QString nvmeSanitizeMethodText(const QString& method) {
    if (method == QStringLiteral("block-erase")) {
        return QStringLiteral("Block Erase");
    }
    if (method == QStringLiteral("crypto-erase")) {
        return QStringLiteral("Crypto Erase");
    }
    if (method == QStringLiteral("overwrite")) {
        return QStringLiteral("Overwrite");
    }
    return method;
}

QString toDisplayString(OperationRisk risk) {
    switch (risk) {
    case OperationRisk::ReadOnly:
        return QStringLiteral("Read-only");
    case OperationRisk::Low:
        return QStringLiteral("Low");
    case OperationRisk::Destructive:
        return QStringLiteral("Destructive");
    case OperationRisk::SystemCritical:
        return QStringLiteral("System-critical");
    }
    return QStringLiteral("Unknown");
}

QString toDisplayString(PartitionManagerState state) {
    static const QStringList kNames = {
        QStringLiteral("Idle"),
        QStringLiteral("Refreshing inventory"),
        QStringLiteral("Ready"),
        QStringLiteral("Planning operation"),
        QStringLiteral("Queue dirty"),
        QStringLiteral("Running preflight"),
        QStringLiteral("Awaiting elevation"),
        QStringLiteral("Applying operations"),
        QStringLiteral("Verifying"),
        QStringLiteral("Failed"),
        QStringLiteral("Cancelled"),
    };
    const int index = static_cast<int>(state);
    return index >= 0 && index < kNames.size() ? kNames.at(index) : QStringLiteral("Unknown");
}

QString makePartitionOperationId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString formatPartitionBytes(uint64_t bytes) {
    return formatBytes(bytes);
}

namespace {
constexpr auto kExtendedContainerTypeWord = "Extended";
}  // namespace

bool isExtendedPartitionContainer(const QString& type_name) {
    return type_name.contains(QLatin1String(kExtendedContainerTypeWord), Qt::CaseInsensitive);
}

QString dataPartitionsOnlyPowerShell() {
    // -notlike is case-insensitive, and *word* matches the word anywhere: contains(), as above.
    return QStringLiteral("Where-Object { \"$($_.Type)\" -notlike '*%1*' }")
        .arg(QLatin1String(kExtendedContainerTypeWord));
}

}  // namespace sak
