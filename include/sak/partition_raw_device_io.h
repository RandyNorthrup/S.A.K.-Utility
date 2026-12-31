// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_raw_device_io.h
/// @brief File/raw-device openers for Partition Manager parsers and certified writers.

#pragma once

#include "sak/no_follow_fs.h"

#include <QString>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>

class QIODevice;

namespace sak {

/// @brief Single raw-device classification authority for every caller (plan-time safety
///        validator, raw I/O, clone/image script builder). Recognizes the \\.\ device
///        namespace, \\?\PhysicalDriveN, the \\?\GLOBALROOT\ device namespace, a BARE
///        \\?\Volume{GUID} handle. Root-relative /dev/ or \dev\ spellings in any case are
///        hostile raw-looking input for Windows fail-closed gates, not supported POSIX devices. A
///        \\?\Volume{GUID}\dir\file form
///        has a separator after the closing brace and is an ordinary extended-length FILE
///        path; the generic \\?\ long-path prefix is deliberately NOT matched.
[[nodiscard]] bool isWindowsRawDevicePath(const QString& path);

/// @brief Canonical \\.\ device-namespace spelling of @p path, or an empty string when it is
///        not a Windows raw device. \\?\PhysicalDriveN, \\?\GLOBALROOT\... and a bare
///        \\?\Volume{GUID} name the SAME device objects as their \\.\ spellings, but the
///        emitted executor PowerShell recognizes only the \\.\ form (that is what selects the
///        take-offline / IsBoot re-check and raw open semantics). Callers normalize through
///        this one authority instead of each re-deriving the rule.
[[nodiscard]] QString canonicalRawDevicePath(const QString& path);

/// @brief True when @p path is a raw device that addresses one partition or volume (a file
///        system can be mounted on it), false for a whole disk (PhysicalDriveN,
///        \Device\HarddiskN\Partition0 or DRn) or anything that is not a raw device. A writable
///        open of a partition takes its volume (lock and dismount) before writing.
[[nodiscard]] bool rawDevicePathIsPartition(const QString& path);

/// @brief Physical drive number a raw-device path addresses, accepting both the \\.\ and the
///        \\?\ PhysicalDriveN spellings. Returns nullopt when @p path is not a physical-drive
///        device path, so an unresolvable target fails closed at the call site.
[[nodiscard]] std::optional<uint32_t> rawDevicePhysicalDriveNumber(const QString& path);

/// @brief Best-effort mark an open file (by descriptor) sparse so a large logical size
///        materializes only written regions. No-op where unsupported.
///        @p fileDescriptor is QFile::handle().
void markFileSparse(int fileDescriptor);

/// @brief Copy @p source to a new @p destination. When both Windows volumes support
///        sparse files, copy only allocated ranges into a sparse destination. Otherwise
///        select a dense copy up front, require enough destination space for the full
///        logical size, and copy every byte. Unknown capabilities and failed sparse setup
///        are errors, never reasons to silently switch strategies. The destination must
///        not already exist. A sparse source must have been flushed (FlushFileBuffers) since
///        its last write: right after cached writes extend a run into a fresh 64 KiB unit,
///        Windows has been seen to report the run without that unit, and a range that is not
///        reported is copied as a hole (zeros). Every APFS image output is flushed before its
///        commit reports success for this reason (docs/APFS_HFS_FIELD_NOTES.md).
[[nodiscard]] bool copyFileSparse(const QString& source,
                                  const QString& destination,
                                  QString* errorMessage = nullptr);

/// @brief Flush a writable file/raw-device's buffers to durable storage. Returns false (with
///        @p errorMessage set) when the flush fails, so a caller can refuse to report a
///        durable write on an unflushed target rather than swallowing the failure. Handles
///        both a QFileDevice (QFile::flush) and the Windows raw-device helper
///        (FlushFileBuffers). A null device is treated as a failure.
[[nodiscard]] bool flushDeviceBuffers(QIODevice* device, QString* errorMessage = nullptr);

/// @brief Hold the ordinary file @p path, which the caller has just created inside a folder it
///        holds (no_follow::HeldDirectory), so that nobody can rename, delete or replace it while
///        the caller keeps working on it by name: the handle has no FILE_SHARE_DELETE. Opening
///        the file by name to read or write still works (the handle shares reading and writing
///        and holds no data access itself). Opened without following a link at the name, and
///        refused unless it is an ordinary file. Release the handle before renaming or removing
///        the file.
[[nodiscard]] std::expected<no_follow::UniqueHandle, QString> pinCreatedFile(const QString& path);

[[nodiscard]] std::unique_ptr<QIODevice> openFileOrRawDeviceReadOnly(
    const QString& path, QString* errorMessage = nullptr);

[[nodiscard]] std::unique_ptr<QIODevice> openFileOrRawDeviceReadWrite(
    const QString& path, QString* errorMessage = nullptr);

}  // namespace sak
