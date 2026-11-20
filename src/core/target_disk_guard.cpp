// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file target_disk_guard.cpp
/// @brief The Get-Disk check every writer that erases a removable drive makes first and again
///        right before it erases: not the boot, system or a read-only disk, and still the same
///        disk (UniqueId and size) that was checked. Moved out of WindowsUSBCreator (v0.9.4) so
///        the Ventoy writer makes exactly the same check.

#include "sak/target_disk_guard.h"

#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/process_runner.h"

#include <QCryptographicHash>
#include <QStringList>

namespace sak::target_disk {

namespace {

// Parse a single "True"/"False" token (case-insensitive). Returns false if it is
// neither -- an unrecognized value must fail closed, never default to "safe".
bool parseTriBool(const QString& field, bool* value) {
    const QString t = field.trimmed();
    if (t.compare(QStringLiteral("True"), Qt::CaseInsensitive) == 0) {
        *value = true;
        return true;
    }
    if (t.compare(QStringLiteral("False"), Qt::CaseInsensitive) == 0) {
        *value = false;
        return true;
    }
    return false;
}

// Parse the "IsBoot|IsSystem|IsReadOnly|Size|UniqueId" probe row. Fails closed
// (returns false) on a wrong field count, an unparseable flag, a non-positive
// size, or an empty UniqueId, so a short/malformed row can never be read as "not
// boot/system, safe to erase".
}  // namespace

bool parseSafetyRow(const QString& out, SafetyRow& row) {
    constexpr int kDiskSafetyFieldCount = 5;
    constexpr int kFieldIsBoot = 0;
    constexpr int kFieldIsSystem = 1;
    constexpr int kFieldIsReadOnly = 2;
    constexpr int kFieldSizeBytes = 3;
    constexpr int kFieldUniqueId = 4;
    const QStringList parts = out.split(QLatin1Char('|'));
    if (parts.size() != kDiskSafetyFieldCount) {
        return false;
    }
    if (!parseTriBool(parts.at(kFieldIsBoot), &row.is_boot) ||
        !parseTriBool(parts.at(kFieldIsSystem), &row.is_system) ||
        !parseTriBool(parts.at(kFieldIsReadOnly), &row.is_read_only)) {
        return false;
    }
    bool size_ok = false;
    row.size_bytes = parts.at(kFieldSizeBytes).trimmed().toLongLong(&size_ok);
    row.unique_id = parts.at(kFieldUniqueId).trimmed();
    return size_ok && row.size_bytes > 0 && !row.unique_id.isEmpty();
}

namespace {

// Run the Get-Disk safety probe for @p diskNumber. Returns true and fills @p row
// ONLY on a clean exit with parseable output for a disk that is NOT boot/system/
// read-only. On any failure writes a human message to *err and returns false.
// Why the check could not answer, and what the technician can do. Every one of these is before
// the clean, so the drive is as it was. It used to be one sentence for all of them, which
// named no cause and no next step.
QString diskSafetyProbeFailure(const QString& disk_number,
                               const sak::ProcessResult& result,
                               const QString& out) {
    const QString lead =
        QString("Could not verify target disk %1 is safe to erase: ").arg(disk_number);
    const QString untouched = QStringLiteral(" Nothing was written to it.");
    if (result.cancelled) {
        return QStringLiteral("Operation cancelled");
    }
    if (result.timed_out) {
        return lead +
               QString("Windows did not describe the disk within %1 s.")
                   .arg(kSafetyProbeTimeoutMs / sak::kMillisecondsPerSecond) +
               untouched +
               QStringLiteral(
                   " Try again when the PC is less busy; if it repeats, unplug the "
                   "drive, plug it back in and refresh the drive list.");
    }
    static const QString kErrorPrefix = QStringLiteral("ERROR|");
    if (out.startsWith(kErrorPrefix)) {
        const QString reason = out.mid(kErrorPrefix.size()).trimmed();
        return lead +
               QString("Windows reports \"%1\".")
                   .arg(reason.isEmpty() ? QStringLiteral("no such disk") : reason) +
               untouched +
               QStringLiteral(
                   " The drive may have been unplugged or renumbered: refresh the "
                   "drive list and choose it again.");
    }
    return lead +
           QString("PowerShell ended with exit code %1 and no answer.").arg(result.exit_code) +
           untouched + QStringLiteral(" Try again; if it repeats, see the log for its output.");
}

bool probeSafety(const QString& disk_number,
                 const sak::CancelCheck& cancel,
                 SafetyRow& row,
                 QString* err) {
    const QString query = QString(
                              "try { $d = Get-Disk -Number %1 -ErrorAction Stop; "
                              "Write-Output ('{0}|{1}|{2}|{3}|{4}' -f "
                              "$d.IsBoot, $d.IsSystem, $d.IsReadOnly, $d.Size, $d.UniqueId) } "
                              "catch { Write-Output ('ERROR|' + $_.Exception.Message) }")
                              .arg(disk_number);
    const auto result = sak::runPowerShell(query, kSafetyProbeTimeoutMs, true, false, cancel);
    const QString out = result.std_out.trimmed();
    if (!result.completedSuccessfully() || out.isEmpty() ||
        out.startsWith(QStringLiteral("ERROR"))) {
        *err = diskSafetyProbeFailure(disk_number, result, out);
        if (!result.std_err.trimmed().isEmpty()) {
            sak::logWarning(QString("Disk-safety check for disk %1 wrote: %2")
                                .arg(disk_number, result.std_err.trimmed())
                                .toStdString());
        }
        return false;
    }
    if (!parseSafetyRow(out, row)) {
        *err = QString("Malformed/unverifiable disk-safety output for disk %1: '%2'")
                   .arg(disk_number, out);
        return false;
    }
    if (row.is_boot || row.is_system || row.is_read_only) {
        *err = QString(
                   "Refusing to erase disk %1: it is the current OS boot/system disk or is "
                   "read-only")
                   .arg(disk_number);
        return false;
    }
    return true;
}
}  // namespace

std::expected<SafetyRow, QString> probe(const QString& disk_number, const CancelCheck& cancel) {
    SafetyRow row;
    QString err;
    if (!probeSafety(disk_number, cancel, row, &err)) {
        return std::unexpected(err);
    }
    return row;
}

QString hashedIdentifier(const QString& value) {
    const QString text = value.trimmed();
    if (text.isEmpty()) {
        return {};
    }
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

std::expected<void, QString> stillTheSameDisk(const QString& disk_number,
                                              const SafetyRow& vetted,
                                              const CancelCheck& cancel) {
    // A hot-plug between the first check and the erase can renumber disks: the number must still
    // name the disk that was vetted, or nothing is erased.
    const auto now = probe(disk_number, cancel);
    if (!now) {
        return std::unexpected(now.error());
    }
    if (now->unique_id != vetted.unique_id || now->size_bytes != vetted.size_bytes) {
        return std::unexpected(QString("Target disk %1 identity changed since the safety check "
                                       "(hot-plug?) -- refusing to erase")
                                   .arg(disk_number));
    }
    return {};
}

}  // namespace sak::target_disk
