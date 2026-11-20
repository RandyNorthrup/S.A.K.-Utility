// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file target_disk_guard.h
/// @brief The check every writer that erases a whole removable drive makes (WindowsUSBCreator,
///        VentoyDriveWriter): Windows' own description of the disk (Get-Disk) says it is not the
///        boot, system or a read-only disk, and right before the erase it is still the same disk
///        (UniqueId and size). Every refusal is before anything is written.

#include "sak/process_runner.h"

#include <QString>

#include <expected>

namespace sak::target_disk {

/// How long the check waits for Windows to describe the disk. A cold PowerShell with the Storage
/// module took 3.2 s on an idle physical PC; 5 s ran out in a busy VM.
inline constexpr int kSafetyProbeTimeoutMs = 30'000;

/// Get-Disk's answer for one disk.
struct SafetyRow {
    bool is_boot = false;
    bool is_system = false;
    bool is_read_only = false;
    qint64 size_bytes = -1;
    QString unique_id;
};

/// Parse the "IsBoot|IsSystem|IsReadOnly|Size|UniqueId" probe row. Fails closed on a wrong field
/// count, a flag that is not True/False, a size that is not positive, or an empty UniqueId.
[[nodiscard]] bool parseSafetyRow(const QString& out, SafetyRow& row);

/// Describe disk @p disk_number (digits only, checked by the caller) and refuse it when it is the
/// boot, system or a read-only disk, or when Windows cannot say. The error says why and what to do.
[[nodiscard]] std::expected<SafetyRow, QString> probe(const QString& disk_number,
                                                      const CancelCheck& cancel);

/// Right before an erase: @p disk_number still names the disk @p vetted described, and it is
/// still safe.
[[nodiscard]] std::expected<void, QString> stillTheSameDisk(const QString& disk_number,
                                                            const SafetyRow& vetted,
                                                            const CancelCheck& cancel);

/// What a log or a record may carry of a disk identifier (a UniqueId, a serial): the lowercase hex
/// SHA-256 of its UTF-8, trimmed as Windows pads it; nothing hashes to nothing. The same value as
/// the test lab's ConvertTo-HardwareIdHash, so records from both can be matched.
[[nodiscard]] QString hashedIdentifier(const QString& value);

}  // namespace sak::target_disk
