// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file storage_inventory_worker.cpp
/// @brief Storage inventory collection for Partition Manager.

#include "sak/storage_inventory_worker.h"
// sak::jsonUInt64 -- the clamped inventory field reader.
#include "sak/elevation_broker.h"
#include "sak/elevation_manager.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/partition_file_system_detector.h"
#include "sak/partition_file_system_registry.h"
#include "sak/partition_safety_validator.h"
#include "sak/partition_script_builder.h"
#include "sak/process_runner.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <thread>

#include <windows.h>

namespace sak {

namespace {

// Windows' own name for its edition ("Professional", "Enterprise", "ServerStandard", ...), which
// decides whether it formats ReFS. Empty when it cannot be read: then ReFS is not offered.
QString windowsEditionId() {
    constexpr DWORD kEditionIdChars = 128;
    wchar_t value[kEditionIdChars] = {};
    DWORD bytes = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE,
                                        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                                        L"EditionID",
                                        RRF_RT_REG_SZ,
                                        nullptr,
                                        value,
                                        &bytes);
    return status == ERROR_SUCCESS ? QString::fromWCharArray(value) : QString();
}

constexpr auto kHelperScanCancelPoll = std::chrono::milliseconds(200);
constexpr int kMsPerSecond = 1000;
constexpr int kHelperScanTimeoutSeconds = kInventoryScanCeilingMs / kMsPerSecond;
constexpr int kHelperScanOutputBytes = 8 * 1024 * 1024;
// A line the script never ends cannot grow without bound.
constexpr qsizetype kMaxPendingProgressChars = 4096;
const QString kScanProgressPrefix = QStringLiteral("SAK-SCAN-PROGRESS ");
// The groups of "disk N of M" in a progress line.
constexpr int kDiskGroup = 1;
constexpr int kDisksGroup = 2;
const QString kHelperStderrPrefix = QStringLiteral("STDERR|");

// "waiting: physical disks, 12 s" is still the step "physical disks".
QString stepOfProgressLine(const QString& text) {
    static const QRegularExpression waiting(QStringLiteral("^waiting: (.+), \\d+ s$"));
    const auto match = waiting.match(text);
    return match.hasMatch() ? match.captured(1) : text;
}

bool cancellationRequested(const CancelCheck& should_cancel) {
    return should_cancel && should_cancel();
}

bool jsonBool(const QJsonObject& object, const QString& key) {
    const auto value = object.value(key);
    if (value.isBool()) {
        return value.toBool();
    }
    return value.toString().compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
}

bool typeContains(const PartitionInfoEx& partition, const QString& text) {
    return partition.type_name.contains(text, Qt::CaseInsensitive) ||
           partition.gpt_type.contains(text, Qt::CaseInsensitive);
}

void classifyPartition(PartitionInfoEx* partition) {
    partition->is_efi = typeContains(*partition, QStringLiteral("EFI")) ||
                        partition->gpt_type.contains(QStringLiteral("C12A7328"),
                                                     Qt::CaseInsensitive);
    partition->is_msr = typeContains(*partition, QStringLiteral("Reserved")) ||
                        partition->gpt_type.contains(QStringLiteral("E3C9E316"),
                                                     Qt::CaseInsensitive);
    partition->is_recovery = typeContains(*partition, QStringLiteral("Recovery")) ||
                             partition->gpt_type.contains(QStringLiteral("DE94BBA4"),
                                                          Qt::CaseInsensitive);
}

void applyProtectedPartitionFileSystemFallback(PartitionInfoEx* partition) {
    if ((partition == nullptr) ||
        (partition->volume && !partition->volume->file_system.trimmed().isEmpty())) {
        return;
    }

    QString fileSystem;
    QString healthStatus;
    if (partition->is_efi) {
        fileSystem = QStringLiteral("FAT32");
        healthStatus = QStringLiteral("System");
    } else if (partition->is_msr) {
        fileSystem = QStringLiteral("Other");
        healthStatus = QStringLiteral("Reserved");
    }

    if (fileSystem.isEmpty()) {
        return;
    }

    PartitionVolumeInfo volume = partition->volume.value_or(PartitionVolumeInfo{});
    volume.file_system = fileSystem;
    volume.file_system_source = PartitionFileSystemDetector::inferredProtectedSource();
    if (volume.health_status.isEmpty()) {
        volume.health_status = healthStatus;
    }
    partition->volume = volume;
}

PartitionVolumeInfo parseVolume(const QJsonObject& object) {
    PartitionVolumeInfo volume;
    volume.volume_guid = object.value(QStringLiteral("UniqueId")).toString();
    volume.drive_letter = object.value(QStringLiteral("DriveLetter")).toString();
    volume.label = object.value(QStringLiteral("FileSystemLabel")).toString();
    volume.file_system = object.value(QStringLiteral("FileSystem")).toString();
    if (!volume.file_system.trimmed().isEmpty()) {
        volume.file_system_source = PartitionFileSystemDetector::windowsVolumeSource();
    }
    volume.health_status = object.value(QStringLiteral("HealthStatus")).toString();
    volume.total_bytes = jsonUInt64(object, QStringLiteral("Size"));
    volume.free_bytes = jsonUInt64(object, QStringLiteral("SizeRemaining"));
    volume.bitlocker_enabled = jsonBool(object, QStringLiteral("BitLockerEnabled"));
    volume.bitlocker_locked = jsonBool(object, QStringLiteral("BitLockerLocked"));
    volume.bitlocker_encrypted = jsonBool(object, QStringLiteral("BitLockerEncrypted"));
    volume.bitlocker_state_known = jsonBool(object, QStringLiteral("BitLockerStateKnown"));
    volume.bitlocker_state_error =
        object.value(QStringLiteral("BitLockerStateError")).toString().trimmed();
    volume.dirty_bit_known = jsonBool(object, QStringLiteral("DirtyBitKnown"));
    volume.dirty_bit_set = volume.dirty_bit_known &&
                           jsonBool(object, QStringLiteral("DirtyBitSet"));
    volume.dirty_bit_error = object.value(QStringLiteral("DirtyBitError")).toString().trimmed();
    volume.shadow_storage_known = jsonBool(object, QStringLiteral("ShadowStorageKnown"));
    if (volume.shadow_storage_known) {
        volume.shadow_storage_max_bytes = jsonUInt64(object, QStringLiteral("ShadowStorageMax"));
        volume.shadow_storage_used_bytes = jsonUInt64(object, QStringLiteral("ShadowStorageUsed"));
    }
    return volume;
}

PartitionInfoEx parsePartition(uint32_t disk_number, const QJsonObject& object) {
    PartitionInfoEx partition;
    partition.disk_number = DiskNumber{disk_number};
    partition.partition_number = PartitionNumber{
        static_cast<uint32_t>(object.value(QStringLiteral("PartitionNumber")).toInt())};
    partition.partition_guid = object.value(QStringLiteral("Guid")).toString();
    partition.type_name = object.value(QStringLiteral("Type")).toString();
    partition.gpt_type = object.value(QStringLiteral("GptType")).toString();
    partition.offset_bytes = jsonUInt64(object, QStringLiteral("Offset"));
    partition.size_bytes = jsonUInt64(object, QStringLiteral("Size"));
    partition.is_active = jsonBool(object, QStringLiteral("IsActive"));
    partition.is_boot = jsonBool(object, QStringLiteral("IsBoot"));
    partition.is_system = jsonBool(object, QStringLiteral("IsSystem"));
    partition.is_read_only = jsonBool(object, QStringLiteral("IsReadOnly"));
    partition.volume_lookup_failed = jsonBool(object, QStringLiteral("VolumeLookupFailed"));
    partition.volume_lookup_error =
        object.value(QStringLiteral("VolumeLookupError")).toString().trimmed();
    const auto volume = object.value(QStringLiteral("Volume"));
    if (volume.isObject()) {
        partition.volume = parseVolume(volume.toObject());
    }
    classifyPartition(&partition);
    applyProtectedPartitionFileSystemFallback(&partition);
    return partition;
}

void appendUnallocatedRegions(PartitionDiskInfo* disk) {
    std::ranges::sort(disk->partitions,

                      [](const auto& left, const auto& right) {
                          return left.offset_bytes < right.offset_bytes;
                      });
    uint64_t cursor = 0;
    for (const auto& partition : disk->partitions) {
        if (partition.offset_bytes > cursor) {
            disk->unallocated_regions.append({.disk_number = disk->disk_number,
                                              .offset_bytes = cursor,
                                              .size_bytes = partition.offset_bytes - cursor});
        }
        cursor = std::max(cursor, partition.offset_bytes + partition.size_bytes);
    }
    if (disk->size_bytes > cursor) {
        disk->unallocated_regions.append({.disk_number = disk->disk_number,
                                          .offset_bytes = cursor,
                                          .size_bytes = disk->size_bytes - cursor});
    }
}

QString diskOfflineStateToken(const PartitionDiskInfo& disk) {
    if (!disk.is_offline.has_value()) {
        return QStringLiteral("unknown");
    }
    return *disk.is_offline ? QStringLiteral("offline") : QStringLiteral("online");
}

QString buildLayoutHash(const PartitionInventory& inventory) {
    // What a raw probe found depends on whether this scan could read a raw partition, which a
    // standard-user scan cannot. The queue's hash has to mean the same before and after Apply's
    // own scan reads it, so only what Windows reports to anyone goes in.
    const auto fileSystemAnyoneCanRead = [](const PartitionInfoEx& partition) {
        if (!partition.volume) {
            return QString();
        }
        const QString& source = partition.volume->file_system_source;
        return source == PartitionFileSystemDetector::windowsVolumeSource() ||
                       source == PartitionFileSystemDetector::inferredProtectedSource()
                   ? partition.volume->file_system
                   : QString();
    };
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto& disk : inventory.disks) {
        // is_system/is_boot are folded in so that a change to a disk's boot or
        // system status since planning invalidates the queue's apply hash and
        // forces a refresh + re-validation (which then applies the OS-disk block)
        // rather than dispatching a destructive op against a now-bootable disk.
        hash.addData(QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8\n")
                         .arg(disk.disk_number.value())
                         .arg(disk.unique_id, disk.serial_number, disk.partition_style)
                         .arg(disk.size_bytes)
                         .arg(disk.is_system ? 1 : 0)
                         .arg(disk.is_boot ? 1 : 0)
                         .arg(diskOfflineStateToken(disk))
                         .toUtf8());
        for (const auto& partition : disk.partitions) {
            hash.addData(QStringLiteral("%1|%2|%3|%4|%5|%6\n")
                             .arg(partition.partition_number.value())
                             .arg(partition.partition_guid)
                             .arg(partition.offset_bytes)
                             .arg(partition.size_bytes)
                             .arg(fileSystemAnyoneCanRead(partition))
                             .arg(partition.volume ? partition.volume->drive_letter : QString())
                             .toUtf8());
        }
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool needsRawFileSystemDetection(const PartitionInfoEx& partition) {
    return !partition.volume || partition.volume->file_system.trimmed().isEmpty();
}

void applyDetectedVolumeMetadata(PartitionVolumeInfo* volume,
                                 const PartitionFileSystemDetection& detection) {
    volume->file_system = detection.file_system;
    volume->file_system_source = detection.source;
    volume->file_system_details = detection.details;
    if (volume->total_bytes == 0 && detection.total_bytes > 0) {
        volume->total_bytes = detection.total_bytes;
    }
    if (volume->free_bytes == 0 && detection.free_bytes > 0) {
        volume->free_bytes = detection.free_bytes;
    }
    if (volume->health_status.isEmpty()) {
        volume->health_status = QStringLiteral("Detected");
    }
}

void setProbeError(QString* errorMessage, const QString& message) {
    if (errorMessage != nullptr) {
        *errorMessage = message;
    }
}

QJsonObject elevatedProbePayload(const PartitionDiskInfo& disk, const PartitionInfoEx& partition) {
    QJsonObject payload;
    payload[QStringLiteral("device_path")] = disk.device_path;
    payload[QStringLiteral("partition_offset_bytes")] = QString::number(partition.offset_bytes);
    payload[QStringLiteral("partition_size_bytes")] = QString::number(partition.size_bytes);
    payload[QStringLiteral("max_bytes")] =
        QString::number(PartitionFileSystemDetector::probeReadLimit(partition.size_bytes));
    return payload;
}

QString partitionDevicePath(const PartitionDiskInfo& disk, const PartitionInfoEx& partition) {
    if (partition.partition_number.value() == 0) {
        return {};
    }
    return QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk%1\\Partition%2")
        .arg(disk.disk_number.value())
        .arg(partition.partition_number.value());
}

QString elevationErrorText(error_code code) {
    const auto text = to_string(code);
    return QStringLiteral("Elevation failed: %1")
        .arg(QString::fromLatin1(text.data(), static_cast<qsizetype>(text.size())));
}

std::optional<QByteArray> decodeElevatedProbeBytes(const QJsonObject& data, QString* errorMessage) {
    QByteArray bytes =
        QByteArray::fromBase64(data.value(QStringLiteral("bytes_base64")).toString().toLatin1());
    const int expectedBytes =
        static_cast<int>(data.value(QStringLiteral("bytes_read")).toDouble(-1));
    if (expectedBytes < 0 || bytes.size() == expectedBytes) {
        return bytes;
    }
    setProbeError(errorMessage, QStringLiteral("Elevated raw probe returned truncated data"));
    return std::nullopt;
}

QString normalizedProbeError(const QString& errorText, const QString& fallback);

std::optional<QByteArray> readElevatedProbeBytes(ElevationBroker* broker,
                                                 const PartitionDiskInfo& disk,
                                                 const PartitionInfoEx& partition,
                                                 QString* errorMessage) {
    if (errorMessage != nullptr) {
        errorMessage->clear();
    }
    if (broker == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("Elevation broker is unavailable");
        }
        return std::nullopt;
    }

    const auto result = broker->executeTask(QStringLiteral("ReadPartitionProbe"),
                                            QStringLiteral("Read partition signature probe"),
                                            elevatedProbePayload(disk, partition));
    if (!result.has_value()) {
        setProbeError(errorMessage, elevationErrorText(result.error()));
        return std::nullopt;
    }
    if (!result->success) {
        setProbeError(errorMessage,
                      normalizedProbeError(result->error_message,
                                           QStringLiteral("Elevated raw probe failed")));
        return std::nullopt;
    }
    return decodeElevatedProbeBytes(result->data, errorMessage);
}

QString normalizedProbeError(const QString& errorText, const QString& fallback) {
    return errorText.isEmpty() ? fallback : errorText;
}

bool elevatedProbeErrorDisablesRetry(const QString& errorText) {
    return errorText.contains(QStringLiteral("denied"), Qt::CaseInsensitive) ||
           errorText.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive) ||
           errorText.contains(QStringLiteral("not found"), Qt::CaseInsensitive) ||
           errorText.contains(QStringLiteral("Elevation failed"), Qt::CaseInsensitive);
}

void appendRawProbeWarning(PartitionInventory* inventory,
                           const PartitionDiskInfo& disk,
                           const PartitionInfoEx& partition,
                           const QString& localError,
                           const QString& elevatedError) {
    inventory->warnings.append(
        QStringLiteral("Raw file-system probe failed for disk %1 partition %2: %3; "
                       "elevated retry: %4")
            .arg(disk.disk_number.value())
            .arg(partition.partition_number.value())
            .arg(normalizedProbeError(localError, QStringLiteral("local read did not return data")))
            .arg(normalizedProbeError(elevatedError, QStringLiteral("not available"))));
}

struct RawProbeContext {
    ElevationBroker* broker{nullptr};
    bool* elevated_probe_unavailable{nullptr};
    PartitionInventory* inventory{nullptr};
    CancelCheck should_cancel;
    // A scan that may not ask for elevation expects to be refused a raw read. Apply's scan makes
    // it.
    bool refusal_is_expected{false};
};

/// The second try, through the partition's own device path. If it fails too, the error says why
/// both did.
std::optional<QByteArray> readProbeBytesFromPartitionAlias(const PartitionDiskInfo& disk,
                                                           const PartitionInfoEx& partition,
                                                           const RawProbeContext& context,
                                                           QString* local_probe_error) {
    const QString partitionPath = partitionDevicePath(disk, partition);
    if (partitionPath.isEmpty() || cancellationRequested(context.should_cancel)) {
        return std::nullopt;
    }
    QString partitionProbeError;
    auto bytes = PartitionFileSystemDetector::readProbeBytesFromDevicePath(
        partitionPath, 0, partition.size_bytes, &partitionProbeError);
    if (!bytes.has_value()) {
        *local_probe_error =
            QStringLiteral("%1; partition alias %2: %3")
                .arg(normalizedProbeError(*local_probe_error,
                                          QStringLiteral("physical drive read failed")),
                     partitionPath,
                     normalizedProbeError(partitionProbeError,
                                          QStringLiteral("local partition read failed")));
    }
    return bytes;
}

std::optional<QByteArray> readProbeBytesWithRetry(const PartitionDiskInfo& disk,
                                                  const PartitionInfoEx& partition,
                                                  const RawProbeContext& context) {
    if (cancellationRequested(context.should_cancel)) {
        return std::nullopt;
    }
    QString localProbeError;
    auto bytes = PartitionFileSystemDetector::readProbeBytesFromDevicePath(
        disk.device_path, partition.offset_bytes, partition.size_bytes, &localProbeError);
    if (bytes.has_value() || *context.elevated_probe_unavailable) {
        return bytes;
    }

    bytes = readProbeBytesFromPartitionAlias(disk, partition, context, &localProbeError);
    if (bytes.has_value()) {
        return bytes;
    }

    if (cancellationRequested(context.should_cancel)) {
        return std::nullopt;
    }
    QString elevatedProbeError;
    bytes = readElevatedProbeBytes(context.broker, disk, partition, &elevatedProbeError);
    if (bytes.has_value()) {
        return bytes;
    }

    if (!context.refusal_is_expected) {
        appendRawProbeWarning(
            context.inventory, disk, partition, localProbeError, elevatedProbeError);
    }
    if (elevatedProbeErrorDisablesRetry(elevatedProbeError)) {
        *context.elevated_probe_unavailable = true;
    }
    return std::nullopt;
}

void applyDetectionToPartition(PartitionInfoEx* partition,
                               const PartitionFileSystemDetection& detection) {
    PartitionVolumeInfo volume = partition->volume.value_or(PartitionVolumeInfo{});
    applyDetectedVolumeMetadata(&volume, detection);
    partition->volume = volume;
}

bool apfsDetectionNeedsSupplementalSpaceManager(const PartitionFileSystemDetection& detection) {
    if (detection.file_system.compare(QStringLiteral("APFS"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    return std::ranges::none_of(detection.details, [](const auto& detail) {
        return detail.startsWith(QStringLiteral("APFS space manager block:"));
    });
}

std::optional<PartitionFileSystemDetection> detectFromLocalDevicePath(const QString& devicePath,
                                                                      uint64_t partitionOffsetBytes,
                                                                      uint64_t partitionSizeBytes) {
    QString error;
    auto detection = PartitionFileSystemDetector::detectFromDevicePath(
        devicePath, partitionOffsetBytes, partitionSizeBytes, &error);
    if (!detection.has_value() || detection->file_system.trimmed().isEmpty()) {
        return std::nullopt;
    }
    return detection;
}

std::optional<PartitionFileSystemDetection> supplementedRawFileSystemDetection(
    const PartitionDiskInfo& disk,
    const PartitionInfoEx& partition,
    const PartitionFileSystemDetection& detection) {
    if (!apfsDetectionNeedsSupplementalSpaceManager(detection)) {
        return detection;
    }

    if (auto supplemented = detectFromLocalDevicePath(
            disk.device_path, partition.offset_bytes, partition.size_bytes);
        supplemented.has_value()) {
        return supplemented;
    }

    const QString partitionPath = partitionDevicePath(disk, partition);
    if (!partitionPath.isEmpty()) {
        if (auto supplemented = detectFromLocalDevicePath(partitionPath, 0, partition.size_bytes);
            supplemented.has_value()) {
            return supplemented;
        }
    }

    return detection;
}

void applyRawFileSystemDetectionToPartition(const PartitionDiskInfo& disk,
                                            PartitionInfoEx* partition,
                                            const RawProbeContext& context) {
    if (cancellationRequested(context.should_cancel) || !needsRawFileSystemDetection(*partition)) {
        return;
    }

    const auto bytes = readProbeBytesWithRetry(disk, *partition, context);
    if (!bytes.has_value()) {
        return;
    }

    const auto detection = PartitionFileSystemDetector::detectBytes(*bytes, partition->size_bytes);
    if (detection && !detection->file_system.trimmed().isEmpty()) {
        const auto supplemented = supplementedRawFileSystemDetection(disk, *partition, *detection);
        applyDetectionToPartition(partition, supplemented.value_or(*detection));
    }
}

void applyRawFileSystemDetection(PartitionInventory* inventory,
                                 bool allow_elevation,
                                 const CancelCheck& should_cancel,
                                 bool refusal_is_expected = false) {
    if (inventory == nullptr) {
        return;
    }

    std::shared_ptr<ElevationBroker> elevatedBroker;
    // When elevation is not permitted the broker is never taken: the raw probe
    // still runs both local (unprivileged) reads, but the elevated fallback is a
    // cheap no-op ("broker unavailable"), so a foreign partition whose local read
    // is denied keeps an empty file_system + a warning instead of triggering a
    // UAC prompt / elevated helper. When it is permitted, the probe uses the
    // session's shared helper (ElevationBroker::sessionBroker), so a refresh, an
    // apply preflight and its verification scan do not each raise a UAC prompt.
    bool elevatedProbeUnavailable = false;
    for (auto& disk : inventory->disks) {
        for (auto& partition : disk.partitions) {
            if (cancellationRequested(should_cancel)) {
                inventory->warnings.append(QStringLiteral("Inventory scan cancelled"));
                return;
            }
            if (allow_elevation && !elevatedBroker && needsRawFileSystemDetection(partition)) {
                elevatedBroker = ElevationBroker::sessionBroker();
            }
            const RawProbeContext context{.broker = elevatedBroker.get(),
                                          .elevated_probe_unavailable = &elevatedProbeUnavailable,
                                          .inventory = inventory,
                                          .should_cancel = should_cancel,
                                          .refusal_is_expected = refusal_is_expected};
            applyRawFileSystemDetectionToPartition(disk, &partition, context);
        }
    }
}

std::optional<bool> parseDiskOfflineState(const QJsonObject& object) {
    const auto value = object.value(QStringLiteral("IsOffline"));
    if (!value.isBool()) {
        return std::nullopt;
    }
    return value.toBool();
}

// What the drive itself was asked, with administrator rights: its rotation rate, and which NVMe
// Sanitize methods it offers or why it could not say.
void parseDriveAnswers(const QJsonObject& object, PartitionDiskInfo* disk) {
    disk->rotation_rate_rpm = std::max(0, object.value(QStringLiteral("RotationRateRpm")).toInt(0));
    disk->nvme_sanitize_methods = object.value(QStringLiteral("NvmeSanitizeMethods"))
                                      .toString()
                                      .split(QLatin1Char(','), Qt::SkipEmptyParts);
    disk->nvme_sanitize_error =
        object.value(QStringLiteral("NvmeSanitizeError")).toString().trimmed();
}

PartitionDiskInfo parseDisk(const QJsonObject& object) {
    PartitionDiskInfo disk;
    disk.disk_number =
        DiskNumber{static_cast<uint32_t>(object.value(QStringLiteral("Number")).toInt())};
    disk.device_path = QStringLiteral("\\\\.\\PhysicalDrive%1").arg(disk.disk_number.value());
    disk.unique_id = object.value(QStringLiteral("UniqueId")).toString().trimmed();
    disk.model = object.value(QStringLiteral("FriendlyName")).toString();
    disk.serial_number = object.value(QStringLiteral("SerialNumber")).toString();
    disk.bus_type = object.value(QStringLiteral("BusType")).toString();
    disk.media_type = object.value(QStringLiteral("MediaType")).toString();
    disk.provisioning_type = object.value(QStringLiteral("ProvisioningType")).toString().trimmed();
    parseDriveAnswers(object, &disk);
    QString partitionStyleText = object.value(QStringLiteral("PartitionStyle")).toString();
    if (partitionStyleText.isEmpty()) {
        partitionStyleText = object.value(QStringLiteral("PartitionScheme")).toString();
    }
    disk.partition_style.swap(partitionStyleText);
    disk.health_status = object.value(QStringLiteral("HealthStatus")).toString();
    disk.operational_status = object.value(QStringLiteral("OperationalStatus")).toString();
    disk.smart_summary = object.value(QStringLiteral("SmartSummary")).toString();
    disk.reliability_query_succeeded = jsonBool(object,
                                                QStringLiteral("ReliabilityQuerySucceeded"));
    disk.reliability_query_error =
        object.value(QStringLiteral("ReliabilityQueryError")).toString().trimmed();
    const auto temperatureValue = object.value(QStringLiteral("TemperatureCelsius"));
    disk.temperature_celsius =
        static_cast<int>(jsonUInt64(object, QStringLiteral("TemperatureCelsius")));
    if (temperatureValue.isUndefined() || temperatureValue.isNull()) {
        disk.temperature_celsius = -1;
    }
    disk.power_on_hours = jsonUInt64(object, QStringLiteral("PowerOnHours"));
    disk.power_on_hours_known = jsonBool(object, QStringLiteral("PowerOnHoursKnown"));
    disk.read_errors_total = jsonUInt64(object, QStringLiteral("ReadErrorsTotal"));
    disk.read_errors_total_known = jsonBool(object, QStringLiteral("ReadErrorsTotalKnown"));
    disk.write_errors_total = jsonUInt64(object, QStringLiteral("WriteErrorsTotal"));
    disk.write_errors_total_known = jsonBool(object, QStringLiteral("WriteErrorsTotalKnown"));
    disk.wear_percent = jsonUInt64(object, QStringLiteral("WearPercent"));
    disk.wear_percent_known = jsonBool(object, QStringLiteral("WearPercentKnown"));
    disk.is_system = jsonBool(object, QStringLiteral("IsSystem"));
    disk.is_boot = jsonBool(object, QStringLiteral("IsBoot"));
    disk.is_read_only = jsonBool(object, QStringLiteral("IsReadOnly"));
    disk.is_offline = parseDiskOfflineState(object);
    disk.is_dynamic = jsonBool(object, QStringLiteral("IsDynamic"));
    // Get-Disk stringifies MSFT_Disk BusType enum value 16 as "Spaces" (NOT "Storage Spaces"), so
    // the old contains("Storage Spaces") never matched and every Storage-Spaces blocker keyed on
    // this flag was dead. Match the value Windows actually emits; keep the long form as an alias.
    disk.is_storage_spaces =
        disk.bus_type.compare(QStringLiteral("Spaces"), Qt::CaseInsensitive) == 0 ||
        disk.bus_type.contains(QStringLiteral("Storage Spaces"), Qt::CaseInsensitive);
    disk.size_bytes = jsonUInt64(object, QStringLiteral("Size"));

    disk.partition_enumeration_failed = jsonBool(object, QStringLiteral("PartitionQueryFailed"));
    disk.partition_enumeration_error =
        object.value(QStringLiteral("PartitionQueryError")).toString();

    const auto parts = object.value(QStringLiteral("Partitions")).toArray();
    for (const auto& entry : parts) {
        if (entry.isObject()) {
            disk.partitions.append(parsePartition(disk.disk_number.value(), entry.toObject()));
        }
    }
    if (disk.partition_enumeration_failed) {
        // The partition list is NOT authoritative here: deriving unallocated regions from it
        // would paint a populated disk as entirely free space (and invite a destructive
        // "create in free space"). Leave the layout unknown and let the caller fail closed.
        return disk;
    }
    appendUnallocatedRegions(&disk);
    return disk;
}

void appendPartitionEnumerationWarnings(PartitionInventory* inventory) {
    for (const auto& disk : inventory->disks) {
        if (!disk.partition_enumeration_failed) {
            continue;
        }
        const QString reason = disk.partition_enumeration_error.trimmed().isEmpty()
                                   ? QStringLiteral("no error text reported")
                                   : disk.partition_enumeration_error.trimmed();
        inventory->warnings.append(
            QStringLiteral("Partition enumeration failed for disk %1 (%2): %3; the layout of "
                           "this disk is unknown and is NOT reported as unallocated")
                .arg(disk.disk_number.value())
                .arg(disk.device_path, reason));
    }
}

// Under a standard-user token this state cannot be read, and Apply's own scan reads it.
void markAdministratorStatePending(PartitionInventory* inventory) {
    for (auto& disk : inventory->disks) {
        disk.reliability_query_succeeded = true;
        disk.rotation_rate_pending = diskMediaIsUnspecified(disk);
        disk.nvme_sanitize_pending = disk.bus_type.compare(QStringLiteral("NVMe"),
                                                           Qt::CaseInsensitive) == 0;
        for (auto& partition : disk.partitions) {
            if (!partition.volume || !partition.volume->hasDriveLetter()) {
                continue;
            }
            partition.volume->administrator_state_pending =
                !partition.volume->dirty_bit_known || !partition.volume->bitlocker_state_known;
        }
    }
}

/// A lettered volume the raw probe identified as ext, HFS+, APFS or Linux swap: fsutil and
/// BitLocker have nothing to answer about it (PartitionFileSystemRegistry::
/// identifiedNonWindowsVolume). A RAW volume that nothing identified still warns.
bool windowsCannotProbe(const PartitionVolumeInfo& volume) {
    return PartitionFileSystemRegistry::identifiedNonWindowsVolume(volume);
}

/// Whether a lettered volume's unread dirty bit says the scan cannot be trusted. A locked volume
/// has no readable file system, so fsutil cannot answer, and that says nothing about whether this
/// scan can be trusted. Saying it did would stop every Apply on the PC, including the one that
/// unlocks it. The same for a volume Windows cannot probe at all (windowsCannotProbe).
bool dirtyBitUnknownMatters(const PartitionInfoEx& partition) {
    if (!partition.volume || !partition.volume->hasDriveLetter() ||
        partition.volume->dirty_bit_known || partition.volume->administrator_state_pending) {
        return false;
    }
    return !windowsCannotProbe(*partition.volume) &&
           !(partition.volume->bitlocker_state_known && partition.volume->bitlocker_locked);
}

void appendVolumeProbeWarnings(PartitionInventory* inventory) {
    for (const auto& disk : inventory->disks) {
        for (const auto& partition : disk.partitions) {
            if (!dirtyBitUnknownMatters(partition)) {
                continue;
            }
            const QString reason = partition.volume->dirty_bit_error.trimmed().isEmpty()
                                       ? QStringLiteral("no error text reported")
                                       : partition.volume->dirty_bit_error.trimmed();
            inventory->warnings.append(
                QStringLiteral("Dirty-bit query failed for volume %1: %2; its file-system "
                               "dirty state is unknown")
                    .arg(partition.volume->drive_letter, reason));
        }
    }
}

void appendPartitionMetadataWarnings(const PartitionDiskInfo& disk,
                                     const PartitionInfoEx& partition,
                                     PartitionInventory* inventory) {
    if (partition.volume_lookup_failed) {
        const QString reason = partition.volume_lookup_error.trimmed().isEmpty()
                                   ? QStringLiteral("no error text reported")
                                   : partition.volume_lookup_error.trimmed();
        inventory->warnings.append(
            QStringLiteral("Volume lookup failed for disk %1 partition %2: %3; mounted "
                           "volume metadata is unknown")
                .arg(disk.disk_number.value())
                .arg(partition.partition_number.value())
                .arg(reason));
    }
    if (partition.volume && !partition.volume->bitlocker_state_known &&
        !partition.volume->administrator_state_pending && !windowsCannotProbe(*partition.volume) &&
        !partition.volume->bitlocker_state_error.trimmed().isEmpty()) {
        inventory->warnings.append(QStringLiteral("BitLocker query failed for volume %1: %2; "
                                                  "protection and lock state are unknown")
                                       .arg(partition.volume->drive_letter,
                                            partition.volume->bitlocker_state_error.trimmed()));
    }
}

void appendInventoryMetadataWarnings(PartitionInventory* inventory) {
    for (const auto& disk : inventory->disks) {
        if (!disk.reliability_query_succeeded) {
            const QString reason = disk.reliability_query_error.trimmed().isEmpty()
                                       ? QStringLiteral("no error text reported")
                                       : disk.reliability_query_error.trimmed();
            inventory->warnings.append(
                QStringLiteral("Storage reliability query failed for disk %1: %2; SMART metrics "
                               "are unknown")
                    .arg(disk.disk_number.value())
                    .arg(reason));
        }
        for (const auto& partition : disk.partitions) {
            appendPartitionMetadataWarnings(disk, partition, inventory);
        }
    }
}

}  // namespace

InventoryScanLiveness::InventoryScanLiveness(InventoryScanLimits limits,
                                             InventoryScanProgressCallback on_progress)
    : m_limits(limits), m_on_progress(std::move(on_progress)) {}

void InventoryScanLiveness::arm() {
    std::lock_guard lock(m_mutex);
    if (!m_armed) {
        m_armed = true;
        m_since_progress.start();
    }
}

void InventoryScanLiveness::feed(const QString& stderr_chunk) {
    static const QRegularExpression disk_of(QStringLiteral("^disk (\\d+) of (\\d+)$"));
    std::optional<InventoryScanProgress> reached;
    {
        std::lock_guard lock(m_mutex);
        m_pending += stderr_chunk;
        for (qsizetype end = m_pending.indexOf(QLatin1Char('\n')); end >= 0;
             end = m_pending.indexOf(QLatin1Char('\n'))) {
            const QString line = m_pending.left(end).trimmed();
            m_pending.remove(0, end + 1);
            if (!line.startsWith(kScanProgressPrefix)) {
                continue;
            }
            m_last_step = stepOfProgressLine(line.mid(kScanProgressPrefix.size()).trimmed());
            m_armed = true;
            m_since_progress.start();
            m_quiet_reported_ms = 0;
            const auto match = disk_of.match(m_last_step);
            if (match.hasMatch()) {
                reached = InventoryScanProgress{.disk = match.captured(kDiskGroup).toInt(),
                                                .disks = match.captured(kDisksGroup).toInt()};
            }
        }
        if (m_pending.size() > kMaxPendingProgressChars) {
            m_pending = m_pending.right(kMaxPendingProgressChars);
        }
    }
    if (reached && m_on_progress) {
        m_on_progress(*reached);
    }
}

bool InventoryScanLiveness::idleExpired() const {
    std::lock_guard lock(m_mutex);
    return m_armed && m_since_progress.elapsed() >= m_limits.idle_ms;
}

QString InventoryScanLiveness::reportQuiet() {
    QString line;
    {
        std::lock_guard lock(m_mutex);
        if (!m_armed || m_stopped || m_limits.quiet_log_ms <= 0) {
            return {};
        }
        const qint64 quiet_ms = m_since_progress.elapsed();
        if (quiet_ms < m_quiet_reported_ms + m_limits.quiet_log_ms) {
            return {};
        }
        m_quiet_reported_ms = quiet_ms - (quiet_ms % m_limits.quiet_log_ms);
        line = QStringLiteral(
                   "Disk scan: no progress for %1 s (last step: %2); it is stopped at "
                   "%3 s")
                   .arg(quiet_ms / kMsPerSecond)
                   .arg(m_last_step.isEmpty() ? QStringLiteral("none") : m_last_step)
                   .arg(m_limits.idle_ms / kMsPerSecond);
    }
    logInfo("{}", line.toStdString());
    return line;
}

void InventoryScanLiveness::markStopped() {
    std::lock_guard lock(m_mutex);
    m_stopped = true;
}

void InventoryScanLiveness::settle(ProcessResult* result) const {
    std::lock_guard lock(m_mutex);
    result->std_err = withoutProgressLines(result->std_err);
    const QString last = m_last_step.isEmpty() ? QStringLiteral("none") : m_last_step;
    if (m_stopped && !result->succeeded()) {
        result->cancelled = false;
        result->timed_out = true;
        result->std_err =
            QStringLiteral("The disk scan did not finish: no progress for %1 s (last step: %2)")
                .arg(m_limits.idle_ms / kMsPerSecond)
                .arg(last);
    } else if (result->timed_out) {
        result->std_err = QStringLiteral("The disk scan did not finish within %1 s (last step: %2)")
                              .arg(m_limits.ceiling_ms / kMsPerSecond)
                              .arg(last);
    }
}

QString InventoryScanLiveness::withoutProgressLines(const QString& text) {
    QStringList kept;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        if (!line.trimmed().startsWith(kScanProgressPrefix)) {
            kept.append(line);
        }
    }
    return kept.join(QLatin1Char('\n')).trimmed();
}

StorageInventoryWorker::StorageInventoryWorker(QObject* parent) : QObject(parent) {}

PartitionInventory StorageInventoryWorker::scan() {
    auto scan_result = scanCurrentSystemResult(true, [this]() { return m_cancelled.load(); });
    auto& inventory = scan_result.inventory;
    // Fail closed: an empty inventory OR a disk whose partition enumeration failed is not a
    // faithful picture of the machine's storage, so it is never published as a ready inventory.
    if (scan_result.cancelled || inventory.isEmpty() ||
        inventory.hasPartitionEnumerationFailure()) {
        const QString message = inventory.warnings.isEmpty()
                                    ? QStringLiteral("Inventory scan failed")
                                    : inventory.warnings.join(QStringLiteral("; "));
        Q_EMIT inventoryError(message);
    } else {
        Q_EMIT inventoryReady(inventory);
    }
    return inventory;
}

void StorageInventoryWorker::cancel() noexcept {
    m_cancelled.store(true);
}

PartitionInventory StorageInventoryWorker::scanCurrentSystem(bool allow_elevation,
                                                             const CancelCheck& should_cancel) {
    return scanCurrentSystemResult(allow_elevation, should_cancel).inventory;
}

ProcessResult runPrivilegedInventoryScript(bool process_is_elevated,
                                           const PrivilegedInventoryRunners& runners,
                                           QStringList* notes) {
    if (process_is_elevated) {
        return runners.in_this_process();
    }
    auto from_helper = runners.in_helper();
    if (from_helper.has_value()) {
        return std::move(*from_helper);
    }
    notes->append(QStringLiteral("Apply needs administrator rights to read BitLocker and "
                                 "dirty-volume state right before it writes, and could not get "
                                 "them (%1). Nothing was changed")
                      .arg(from_helper.error()));
    return runners.in_this_process();
}

namespace {

std::expected<ProcessResult, QString> runInventoryScriptInHelper(
    const CancelCheck& should_cancel, const InventoryScanProgressCallback& on_progress) {
    const auto broker = ElevationBroker::sessionBroker();
    // The helper sends the script's standard error back as it comes, so the same progress lines
    // say here whether the scan is still moving. The clock starts once the helper is running: a
    // person deciding on the UAC prompt is not a scan that stopped.
    InventoryScanLiveness liveness({}, on_progress);
    const auto relay = QObject::connect(
        broker.get(),
        &ElevationBroker::progressUpdated,
        broker.get(),
        [&liveness](int, const QString& status) {
            liveness.arm();
            if (status.startsWith(kHelperStderrPrefix)) {
                liveness.feed(status.mid(kHelperStderrPrefix.size()));
            }
        },
        Qt::DirectConnection);
    std::atomic_bool finished{false};
    std::jthread canceller([&finished, &broker, &should_cancel, &liveness]() {
        while (!finished.load()) {
            if (cancellationRequested(should_cancel)) {
                broker->cancelCurrentTask();
                return;
            }
            (void)liveness.reportQuiet();
            if (liveness.idleExpired()) {
                liveness.markStopped();
                broker->cancelCurrentTask();
                return;
            }
            std::this_thread::sleep_for(kHelperScanCancelPoll);
        }
    });
    QJsonObject payload;
    payload[QStringLiteral("command")] = StorageInventoryWorker::inventoryPowerShellScript();
    payload[QStringLiteral("timeout_seconds")] = kHelperScanTimeoutSeconds;
    payload[QStringLiteral("max_output_bytes")] = kHelperScanOutputBytes;
    const auto elevated =
        broker->executeTask(QStringLiteral("RunPowerShell"), QStringLiteral("Scan disks"), payload);
    finished.store(true);
    QObject::disconnect(relay);
    if (!elevated.has_value()) {
        return std::unexpected(elevationErrorText(elevated.error()));
    }
    ProcessResult result;
    result.exit_code = elevated->data.value(QStringLiteral("exit_code")).toInt(-1);
    result.std_out = elevated->data.value(QStringLiteral("stdout")).toString();
    result.std_err = elevated->data.value(QStringLiteral("stderr")).toString();
    result.cancelled = elevated->data.value(QStringLiteral("cancelled")).toBool(false);
    result.timed_out = elevated->data.value(QStringLiteral("timed_out")).toBool(false);
    if (!elevated->success && result.exit_code != 0 && result.std_err.trimmed().isEmpty()) {
        result.std_err = elevated->error_message;
    }
    liveness.settle(&result);
    return result;
}

}  // namespace

ProcessResult StorageInventoryWorker::runInventoryScript(
    const QString& script,
    const InventoryScanLimits& limits,
    const CancelCheck& should_cancel,
    const InventoryScanProgressCallback& on_progress) {
    const QString powershell = systemPowerShellPath();
    if (powershell.isEmpty()) {
        ProcessResult result;
        result.std_err = QStringLiteral(
            "Cannot resolve the System32 PowerShell path; refusing to launch a bare "
            "powershell.exe");
        return result;
    }
    InventoryScanLiveness liveness(limits, on_progress);
    PowerShellInvocation invocation = powerShellInvocation(script, true, true);
    ProcessStreamingRequest request;
    request.program = powershell;
    request.args = std::move(invocation.args);
    request.std_in = std::move(invocation.std_in);
    request.timeout_ms = limits.ceiling_ms;
    request.on_started = [&liveness](qint64) {
        liveness.arm();
    };
    request.on_output = [&liveness](const QString& chunk, bool is_stderr) {
        if (is_stderr) {
            liveness.feed(chunk);
        }
    };
    request.should_cancel = [&liveness, &should_cancel]() {
        if (cancellationRequested(should_cancel)) {
            return true;
        }
        (void)liveness.reportQuiet();
        if (liveness.idleExpired()) {
            liveness.markStopped();
            return true;
        }
        return false;
    };
    ProcessResult result = runProcessStreaming(request);
    liveness.settle(&result);
    return result;
}

StorageInventoryScanResult StorageInventoryWorker::scanForBrowsing(
    const CancelCheck& should_cancel, const InventoryScanProgressCallback& on_progress) {
    return runBrowsingScanScript(
        inventoryPowerShellScript(ElevationManager::isElevated()), {}, should_cancel, on_progress);
}

StorageInventoryScanResult StorageInventoryWorker::runBrowsingScanScript(
    const QString& script,
    const InventoryScanLimits& limits,
    const CancelCheck& should_cancel,
    const InventoryScanProgressCallback& on_progress) {
    const bool elevated = ElevationManager::isElevated();
    return finishScan(runInventoryScript(script, limits, should_cancel, on_progress),
                      elevated ? ReadLevel::Everything : ReadLevel::WhatAStandardUserCanRead,
                      elevated,
                      should_cancel);
}

StorageInventoryScanResult StorageInventoryWorker::scanForApply(
    const CancelCheck& should_cancel, const InventoryScanProgressCallback& on_progress) {
    QStringList notes;
    const ProcessResult result = runPrivilegedInventoryScript(
        ElevationManager::isElevated(),
        {.in_this_process =
             [&should_cancel, &on_progress]() {
                 // Here when this process is elevated, or when the helper was refused and the
                 // list is read for the panel at what a standard user can read.
                 return runInventoryScript(inventoryPowerShellScript(
                                               ElevationManager::isElevated()),
                                           {},
                                           should_cancel,
                                           on_progress);
             },
         .in_helper =
             [&should_cancel, &on_progress]() {
                 return runInventoryScriptInHelper(should_cancel, on_progress);
             }},
        &notes);
    // With the helper refused, the list still comes back for the panel to show, and the note is the
    // one warning on it: that is what stops the preflight, and what the person is told.
    auto scan = finishScan(result,
                           notes.isEmpty() ? ReadLevel::Everything
                                           : ReadLevel::WhatAStandardUserCanRead,
                           notes.isEmpty(),
                           should_cancel);
    scan.inventory.warnings.append(notes);
    return scan;
}

StorageInventoryScanResult StorageInventoryWorker::scanCurrentSystemResult(
    bool allow_elevation, const CancelCheck& should_cancel) {
    // Without administrator rights this skips what the browsing scan skips: Windows refuses those
    // reads, and each refusal took five seconds.
    const bool elevated = ElevationManager::isElevated();
    return finishScan(
        runInventoryScript(inventoryPowerShellScript(elevated), {}, should_cancel, {}),
        elevated ? ReadLevel::Everything : ReadLevel::WhatAStandardUserCanRead,
        allow_elevation,
        should_cancel);
}

QString StorageInventoryWorker::scanFailureWarning(const ProcessResult& result,
                                                   const QString& fallback) {
    QString readable = readablePowerShellError(result.std_err);
    if (!readable.isEmpty()) {
        return readable;
    }
    const QString whole = result.std_err.trimmed();
    return whole.isEmpty() ? fallback : whole;
}

StorageInventoryScanResult StorageInventoryWorker::finishScan(const ProcessResult& result,
                                                              ReadLevel level,
                                                              bool allow_elevation,
                                                              const CancelCheck& should_cancel) {
    if (!result.succeeded()) {
        PartitionInventory inventory;
        inventory.captured_at = QDateTime::currentDateTime();
        if (result.cancelled || cancellationRequested(should_cancel)) {
            inventory.warnings.append(QStringLiteral("Inventory scan cancelled"));
        } else if (result.timed_out || result.exit_code == kInventoryScanDidNotFinishExitCode) {
            // Whatever it wrote before it stopped is not a list of this PC's disks.
            inventory.scan_did_not_finish = true;
            inventory.warnings.append(scanFailureWarning(result, QString()));
        } else {
            inventory.warnings.append(
                scanFailureWarning(result, QStringLiteral("Inventory scan failed")));
        }
        return {.inventory = std::move(inventory),
                .cancelled = result.cancelled || cancellationRequested(should_cancel)};
    }

    auto inventory = parseInventory(result.std_out.toUtf8(), level, VolumeStateWarnings::Later);
    inventory.refs_format_available =
        PartitionFileSystemRegistry::editionFormatsRefs(windowsEditionId());
    applyRawFileSystemDetection(
        &inventory, allow_elevation, should_cancel, level == ReadLevel::WhatAStandardUserCanRead);
    appendVolumeStateWarnings(&inventory);
    if (cancellationRequested(should_cancel) &&
        !inventory.warnings.contains(QStringLiteral("Inventory scan cancelled"))) {
        inventory.warnings.append(QStringLiteral("Inventory scan cancelled"));
    }
    inventory.layout_hash = buildLayoutHash(inventory);
    return {.inventory = std::move(inventory), .cancelled = cancellationRequested(should_cancel)};
}

PartitionInventory StorageInventoryWorker::parseInventoryJson(const QByteArray& json_data) {
    return parseInventory(json_data, ReadLevel::Everything);
}

QString StorageInventoryWorker::layoutHash(const PartitionInventory& inventory) {
    return buildLayoutHash(inventory);
}

PartitionInventory StorageInventoryWorker::parseStandardUserInventoryJson(
    const QByteArray& json_data) {
    return parseInventory(json_data, ReadLevel::WhatAStandardUserCanRead);
}

void StorageInventoryWorker::appendVolumeStateWarnings(PartitionInventory* inventory) {
    appendVolumeProbeWarnings(inventory);
    appendInventoryMetadataWarnings(inventory);
}

PartitionInventory StorageInventoryWorker::parseInventory(const QByteArray& json_data,
                                                          ReadLevel level,
                                                          VolumeStateWarnings warnings) {
    PartitionInventory inventory;
    inventory.captured_at = QDateTime::currentDateTime();
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json_data, &error);
    if (error.error != QJsonParseError::NoError) {
        inventory.warnings.append(
            QStringLiteral("Storage inventory JSON parse failed: %1").arg(error.errorString()));
        return inventory;
    }

    const QJsonArray disks = doc.isArray() ? doc.array() : QJsonArray{doc.object()};
    for (const auto& entry : disks) {
        if (entry.isObject()) {
            inventory.disks.append(parseDisk(entry.toObject()));
        }
    }
    // Disk number order. A dynamic disk is found after the disks Get-Disk lists, so it came last,
    // under Disk 5 and below the fold, and read as missing.
    std::ranges::stable_sort(inventory.disks, {}, [](const PartitionDiskInfo& disk) {
        return disk.disk_number.value();
    });
    if (level == ReadLevel::WhatAStandardUserCanRead) {
        markAdministratorStatePending(&inventory);
    }
    appendPartitionEnumerationWarnings(&inventory);
    if (warnings == VolumeStateWarnings::Now) {
        appendVolumeStateWarnings(&inventory);
    }
    inventory.layout_hash = buildLayoutHash(inventory);
    return inventory;
}

static QString inventoryPowerShellHeaderScript() {
    return QStringLiteral(R"PS(
$ErrorActionPreference = 'Stop'
# Progress records are not errors. Suppress this host-only stream so stdout remains one JSON
# document; every command error still terminates or is captured into an explicit error field.
$ProgressPreference = 'SilentlyContinue'
$bitLockerCommandAvailable = $false
$bitLockerCommandError = ''
$sakElementNotFound = '0x80070490'
# Each step says it has started on standard error, so whoever runs this can tell a slow PC that is
# still moving from a scan that has stopped answering. Standard output stays one JSON document.
function Write-SakScanProgress {
  param([string]$Step)
  [Console]::Error.WriteLine("SAK-SCAN-PROGRESS $Step")
}
Write-SakScanProgress 'started'
# Loading the BitLocker module costs time, and only a scan with administrator rights reads it. It
# loads in the runspace the BitLocker reads run in.
if ($sakReadAdministratorState) {
  Write-SakScanProgress 'BitLocker module'
  $answer = Invoke-SakBoundedCall -Step 'BitLocker module' -Script { [bool](Get-Command Get-BitLockerVolume -ErrorAction Stop) }
  if (-not $answer.Finished) {
    $bitLockerCommandError = "Get-BitLockerVolume did not finish (BitLocker module) within $sakQuerySeconds s"
  } elseif ($answer.ErrorId -or $answer.Error) {
    $bitLockerCommandError = "Get-BitLockerVolume is unavailable: $($answer.Error)"
  } else {
    $bitLockerCommandAvailable = $true
  }
}
$physicalDiskQueryFailed = $false
$physicalDiskQueryError = ''
$physicalDisks = @()
Write-SakScanProgress 'physical disks'
# Right after a disk went offline and online, Windows took 36 s to answer this while its storage
# provider loaded again (2026-11-09). The scan waits for it, saying so, up to its limit. It has no
# -AsJob, so it runs as a bounded call.
$answer = Invoke-SakBoundedCall -Step 'physical disks' -Script { Get-PhysicalDisk -ErrorAction Stop }
if (-not $answer.Finished) {
  $physicalDiskQueryFailed = $true
  $physicalDiskQueryError = "Get-PhysicalDisk did not finish (physical disks) within $sakQuerySeconds s"
} elseif ($answer.ErrorId -or $answer.Error) {
  $physicalDiskQueryFailed = $true
  $physicalDiskQueryError = $answer.Error
} else {
  $physicalDisks = @($answer.Items)
}
# Shadow-copy storage, which Migrate OS's image route depends on. Windows answers an administrator
# only ("Initialization failure" otherwise); the sizes go out as text, since no limit is UINT64_MAX.
$sakShadowStorage = @()
if ($sakReadAdministratorState) {
  Write-SakScanProgress 'shadow-copy storage'
  $answer = Invoke-SakBoundedCall -Step 'shadow-copy storage' -Script {
    Get-CimInstance -ClassName Win32_ShadowStorage -ErrorAction Stop | ForEach-Object {
      [pscustomobject]@{ Volume = "$($_.Volume.DeviceID)"; Max = "$([uint64]$_.MaxSpace)"; Used = "$([uint64]$_.UsedSpace)" } } }
  if ($answer.Finished -and -not ($answer.ErrorId -or $answer.Error)) { $sakShadowStorage = @($answer.Items) }
}
)PS");
}

static QString inventoryPowerShellVolumeLookupScript() {
    return QStringLiteral(R"PS(
# The physical disk behind a disk: by number, else by a serial no other disk shares. Never by model
# name: every disk of one model has it, and the first one listed lent its media type to the rest.
function Get-SakPhysicalDiskFor {
  param([Parameter(Mandatory = $true)]$Disk, $PhysicalDisks)
  $byNumber = @($PhysicalDisks | Where-Object { "$($_.DeviceId)" -eq "$($Disk.Number)" })
  if ($byNumber.Count -eq 1) { return $byNumber[0] }
  $serial = "$($Disk.SerialNumber)".Trim()
  if (-not $serial) { return $null }
  $bySerial = @($PhysicalDisks | Where-Object { "$($_.SerialNumber)".Trim() -eq $serial })
  if ($bySerial.Count -eq 1) { return $bySerial[0] }
  return $null
}

# Each lookup is bounded: a volume that does not answer is that volume's error, and the other disks
# still list. A volume found by none of them, with no error, has none.
function Get-SakVolumeForPartition {
  param([Parameter(Mandatory = $true)]$Partition)

  $errors = @()
  $volume = $null
  $lookups = @(@{ Start = { param($p) $p | Get-Volume -AsJob }; Argument = $Partition })
  if ($Partition.DriveLetter) {
    $lookups += @{ Start = { param($letter) Get-Volume -DriveLetter $letter -AsJob }; Argument = $Partition.DriveLetter }
  }
  if ($Partition.PSObject.Properties.Name -contains 'AccessPaths') {
    foreach ($accessPath in @($Partition.AccessPaths)) {
      if ([string]::IsNullOrWhiteSpace($accessPath)) { continue }
      $lookups += @{ Start = { param($path) Get-Volume -Path $path -AsJob }; Argument = $accessPath }
    }
  }
  foreach ($lookup in $lookups) {
    $answer = Invoke-SakBoundedQuery -Start $lookup.Start -ArgumentList @($lookup.Argument) `
      -Step "volume of partition $($Partition.PartitionNumber)"
    if (-not $answer.Finished) {
      $errors += "The volume did not answer within $sakQuerySeconds s"
      break
    }
    if ($answer.ErrorId -and $answer.ErrorId -notlike 'CmdletizationQuery_NotFound*') {
      $errors += $answer.Error
    }
    $volume = @($answer.Items) | Select-Object -First 1
    if ($volume) { break }
  }

  [pscustomobject]@{
    Volume = $volume
    Failed = (-not $volume -and $errors.Count -gt 0)
    Error = ($errors | Select-Object -Unique) -join '; '
  }
}
)PS");
}

static QString inventoryPowerShellDiskPrefixScript() {
    return QStringLiteral(R"PS(
Write-SakScanProgress 'listing disks'
$listed = Invoke-SakBoundedQuery -Step 'listing disks' -Start { Get-Disk -AsJob }
if (-not $listed.Finished) { Stop-SakScan -Step 'listing disks' -Detail "Get-Disk did not answer within $sakQuerySeconds s" }
if ($listed.ErrorId) { throw "Get-Disk failed: $($listed.Error)" }
Write-SakScanProgress 'dynamic disks'
$dynamic = Invoke-SakBoundedCall -Step 'dynamic disks' -Script { Get-SakDynamicDisks }
if (-not $dynamic.Finished) { Stop-SakScan -Step 'dynamic disks' -Detail "the dynamic disk probe did not answer within $sakQuerySeconds s" }
if ($dynamic.ErrorId -or $dynamic.Error) { throw "The dynamic disk probe failed: $($dynamic.Error)" }
$sakDiskList = @(@($listed.Items) + @($dynamic.Items))
$sakDiskCount = $sakDiskList.Count
$sakDiskIndex = 0
$disks = $sakDiskList | ForEach-Object {
  $disk = $_
  $sakDiskIndex++
  Write-SakScanProgress "disk $sakDiskIndex of $sakDiskCount"
  $physical = Get-SakPhysicalDiskFor -Disk $disk -PhysicalDisks $physicalDisks
  $reliability = $null
  $reliabilityError = ''
  if (-not $sakReadAdministratorState) {
    # Windows gives these counters to an administrator only. Apply's own scan reads them.
  } elseif ($physicalDiskQueryFailed) {
    $reliabilityError = "Get-PhysicalDisk failed: $physicalDiskQueryError"
  } elseif (-not $physical) {
    $reliabilityError = 'No matching physical disk was reported'
  } else {
    $reliabilityStep = "reliability of disk $sakDiskIndex"
    Write-SakScanProgress $reliabilityStep
    $answer = Invoke-SakBoundedCall -Step $reliabilityStep -ArgumentList @($physical) `
      -Script { param($drive) $drive | Get-StorageReliabilityCounter -ErrorAction Stop }
    if (-not $answer.Finished) {
      $reliabilityError = "Get-StorageReliabilityCounter did not finish ($reliabilityStep) within $sakQuerySeconds s"
    } elseif ($answer.ErrorId -or $answer.Error) {
      $reliabilityError = $answer.Error
    } else {
      $reliability = @($answer.Items) | Select-Object -First 1
      if (-not $reliability) {
        $reliabilityError = 'No storage reliability counters were reported'
      }
    }
  }
)PS");
}

// The same disk's rotation rate and partitions: split from the prefix only to keep each part short.
static QString inventoryPowerShellDiskQueriesScript() {
    return QStringLiteral(R"PS(
  # A USB bridge can hide a drive's type from Windows, which then says Unspecified. That is the
  # only case that asks the drive, and asking it takes administrator rights.
  $rotationRateRpm = 0
  if ($sakReadAdministratorState -and $physical -and "$($physical.MediaType)" -ceq 'Unspecified') {
    $rotationStep = "rotation rate of disk $sakDiskIndex"
    Write-SakScanProgress $rotationStep
    $rotationRateRpm = Get-SakRotationRateRpm -DiskNumber $disk.Number `
      -OnWait { param($seconds) Write-SakScanWaiting -Step $rotationStep -Seconds $seconds }
  }
  # Which NVMe Sanitize methods the drive offers (its SANICAP), for Sanitize Disk. Asking the drive
  # takes administrator rights.
  $nvmeSanitizeMethods = ''
  $nvmeSanitizeError = ''
  if ($sakReadAdministratorState -and "$($disk.BusType)" -ceq 'NVMe') {
    $sanitizeStep = "sanitize methods of disk $sakDiskIndex"
    Write-SakScanProgress $sanitizeStep
    $sanitizeAnswer = Invoke-SakBoundedCall -Step $sanitizeStep -ArgumentList @([int]$disk.Number) -Script {
      param($number) [Sak.NvmeSanitize]::MethodsText([Sak.NvmeSanitize]::ReadIdentifyController($number))
    }
    if (-not $sanitizeAnswer.Finished) {
      $nvmeSanitizeError = "the drive did not answer within $sakQuerySeconds s"
    } elseif ($sanitizeAnswer.ErrorId -or $sanitizeAnswer.Error) {
      $nvmeSanitizeError = "$($sanitizeAnswer.Error)"
    } else {
      $nvmeSanitizeMethods = "$(@($sanitizeAnswer.Items) | Select-Object -First 1)"
    }
  }
  Write-SakScanProgress "partitions of disk $sakDiskIndex"
  $partitionQuery = if ($disk.PSObject.Properties.Name -contains 'DynamicPartitions') {
    [pscustomobject]@{ Failed = $false; Error = ''; Items = @($disk.DynamicPartitions) }
  } else {
    Get-SakPartitionsForDisk -DiskNumber $disk.Number
  }
  [pscustomobject]@{
    Number = $disk.Number
    UniqueId = "$($disk.UniqueId)"
    FriendlyName = $disk.FriendlyName
    SerialNumber = $disk.SerialNumber
    HealthStatus = "$($disk.HealthStatus)"
    OperationalStatus = @($disk.OperationalStatus) -join ', '
    BusType = "$($disk.BusType)"
    ProvisioningType = "$($disk.ProvisioningType)"
    # Get-Disk has no media type. Only the physical disk says HDD, SSD or Unspecified.
    MediaType = if ($physical) { "$($physical.MediaType)" } else { '' }
    RotationRateRpm = $rotationRateRpm
    NvmeSanitizeMethods = $nvmeSanitizeMethods
    NvmeSanitizeError = $nvmeSanitizeError
    PartitionScheme = "$($disk.PartitionStyle)"
    SmartSummary = if ($reliability) { 'Storage reliability counters available' } else { '' }
    ReliabilityQuerySucceeded = [bool]$reliability
    ReliabilityQueryError = "$reliabilityError"
    TemperatureCelsius = if ($reliability -and $null -ne $reliability.Temperature) { [int]$reliability.Temperature } else { $null }
    PowerOnHoursKnown = [bool]($reliability -and $null -ne $reliability.PowerOnHours)
    PowerOnHours = if ($reliability -and $null -ne $reliability.PowerOnHours) { [uint64]$reliability.PowerOnHours } else { $null }
    ReadErrorsTotalKnown = [bool]($reliability -and $null -ne $reliability.ReadErrorsTotal)
    ReadErrorsTotal = if ($reliability -and $null -ne $reliability.ReadErrorsTotal) { [uint64]$reliability.ReadErrorsTotal } else { $null }
    WriteErrorsTotalKnown = [bool]($reliability -and $null -ne $reliability.WriteErrorsTotal)
    WriteErrorsTotal = if ($reliability -and $null -ne $reliability.WriteErrorsTotal) { [uint64]$reliability.WriteErrorsTotal } else { $null }
    WearPercentKnown = [bool]($reliability -and $null -ne $reliability.Wear)
    WearPercent = if ($reliability -and $null -ne $reliability.Wear) { [uint64]$reliability.Wear } else { $null }
    Size = [uint64]$disk.Size
    IsBoot = [bool]$disk.IsBoot
    IsSystem = [bool]$disk.IsSystem
    IsReadOnly = [bool]$disk.IsReadOnly
    IsOffline = if ($disk.IsOffline -is [bool]) { $disk.IsOffline } else { $null }
    IsDynamic = if ($disk.PSObject.Properties.Name -contains 'IsDynamic') { [bool]$disk.IsDynamic } else { $false }
)PS");
}

static QString inventoryPowerShellPartitionProbeScript() {
    return QStringLiteral(R"PS(
    PartitionQueryFailed = [bool]$partitionQuery.Failed
    PartitionQueryError = "$($partitionQuery.Error)"
    Partitions = @($partitionQuery.Items | ForEach-Object {
      $partition = $_
      Write-SakScanProgress "partition $($partition.PartitionNumber) of disk $sakDiskIndex"
      $volumeQuery = Get-SakVolumeForPartition -Partition $partition
      $volume = $volumeQuery.Volume
      $bitlocker = $null
      $bitLockerKnown = $false
      $bitLockerError = ''
      if ($volume -and $volume.DriveLetter -and $sakReadAdministratorState) {
        if (-not $bitLockerCommandAvailable) {
          $bitLockerError = $bitLockerCommandError
        } else {
          $bitLockerStep = "BitLocker of partition $($partition.PartitionNumber) of disk $sakDiskIndex"
          Write-SakScanProgress $bitLockerStep
          $answer = Invoke-SakBoundedCall -Step $bitLockerStep -ArgumentList @("$($volume.DriveLetter):") `
            -Script { param($mountPoint) Get-BitLockerVolume -MountPoint $mountPoint -ErrorAction Stop }
          if (-not $answer.Finished) {
            $bitLockerError = "Get-BitLockerVolume did not finish ($bitLockerStep) within $sakQuerySeconds s"
          } elseif ($answer.ErrorId -or $answer.Error) {
            # BitLocker does not manage a dynamic volume, and says "element not found". That is
            # an answer about this volume: it is not encrypted. On any other volume it is a failure.
            if ($disk.PSObject.Properties.Name -contains 'DynamicPartitions' -and
                "$($answer.Error)" -match $sakElementNotFound) {
              $bitLockerKnown = $true
            } else {
              $bitLockerError = "$($answer.Error)"
            }
          } else {
            $bitlocker = @($answer.Items) | Select-Object -First 1
            $bitLockerKnown = $null -ne $bitlocker
            if (-not $bitLockerKnown) {
              $bitLockerError = 'Get-BitLockerVolume returned no result'
            }
          }
        }
      }
      $shadowStorage = if ($volume) {
        @($sakShadowStorage | Where-Object { $_.Volume -and ($_.Volume -eq "$($volume.UniqueId)" -or $_.Volume -eq "$($volume.Path)") }) | Select-Object -First 1
      } else { $null }
      $dirty = $false
      $dirtyKnown = $false
      $dirtyError = ''
)PS");
}

static QString inventoryPowerShellPartitionResultScript() {
    return QStringLiteral(R"PS(
      if ($volume -and $volume.DriveLetter -and $sakReadAdministratorState) {
        $dirtyStep = "dirty bit of partition $($partition.PartitionNumber) of disk $sakDiskIndex"
        Write-SakScanProgress $dirtyStep
        $dirtyRun = Invoke-SakBoundedProgram -Path "$env:SystemRoot\System32\fsutil.exe" `
          -Arguments "dirty query $($volume.DriveLetter):" -Seconds $sakQuerySeconds `
          -OnWait { param($seconds) Write-SakScanWaiting -Step $dirtyStep -Seconds $seconds }
        $dirtyExit = $dirtyRun.ExitCode
        $dirtyText = ("$($dirtyRun.StdOut) $($dirtyRun.StdErr)" -replace '\s+', ' ').Trim()
        if (-not $dirtyRun.Started) {
          $dirtyError = 'fsutil could not be started'
        } elseif (-not $dirtyRun.Finished) {
          $dirtyError = "fsutil did not answer within $sakQuerySeconds s"
        } elseif ($dirtyExit -ne 0) {
          $dirtyError = if ([string]::IsNullOrWhiteSpace($dirtyText)) {
            "fsutil exited $dirtyExit without error text"
          } else {
            "fsutil exited $dirtyExit`: $dirtyText"
          }
        } elseif ($dirtyText -match 'not\s+dirty') {
          $dirtyKnown = $true
          $dirty = $false
        } elseif ($dirtyText -match 'dirty') {
          $dirtyKnown = $true
          $dirty = $true
        } else {
          $dirtyError = "fsutil returned unrecognized output: $dirtyText"
        }
      }
      [pscustomobject]@{
        PartitionNumber = $partition.PartitionNumber
        Guid = "$($partition.Guid)"
        Type = "$($partition.Type)"
        GptType = "$($partition.GptType)"
        Offset = [uint64]$partition.Offset
        Size = [uint64]$partition.Size
        DriveLetter = "$($partition.DriveLetter)"
        IsActive = [bool]$partition.IsActive
        IsBoot = [bool]$partition.IsBoot
        IsSystem = [bool]$partition.IsSystem
        IsReadOnly = [bool]$partition.IsReadOnly
        VolumeLookupFailed = [bool]$volumeQuery.Failed
        VolumeLookupError = "$($volumeQuery.Error)"
        Volume = if ($volume) {
          [pscustomobject]@{
            UniqueId = "$($volume.UniqueId)"
            DriveLetter = "$($volume.DriveLetter)"
            FileSystem = "$($volume.FileSystem)"
            FileSystemLabel = "$($volume.FileSystemLabel)"
            HealthStatus = "$($volume.HealthStatus)"
            Size = [uint64]$volume.Size
            SizeRemaining = [uint64]$volume.SizeRemaining
            BitLockerStateKnown = [bool]$bitLockerKnown
            BitLockerStateError = "$bitLockerError"
            BitLockerEnabled = if ($bitlocker) { "$($bitlocker.ProtectionStatus)" -eq 'On' } else { $false }
            BitLockerLocked = if ($bitlocker) { "$($bitlocker.LockStatus)" -eq 'Locked' } else { $false }
            BitLockerEncrypted = if ($bitlocker) { ("$($bitlocker.LockStatus)" -eq 'Locked') -or (("$($bitlocker.VolumeStatus)" -ne '') -and ("$($bitlocker.VolumeStatus)" -ne 'FullyDecrypted')) } else { $false }
            DirtyBitKnown = [bool]$dirtyKnown
            DirtyBitSet = [bool]$dirty
            DirtyBitError = "$dirtyError"
            ShadowStorageKnown = [bool]$shadowStorage
            ShadowStorageMax = if ($shadowStorage) { $shadowStorage.Max } else { '0' }
            ShadowStorageUsed = if ($shadowStorage) { $shadowStorage.Used } else { '0' }
          }
        } else { $null }
      }
    })
)PS");
}

static QString inventoryPowerShellFooterScript() {
    return QStringLiteral(R"PS(
  }
}
$disks | ConvertTo-Json -Depth 8 -Compress
if ($script:sakCallsLeftWaiting -gt 0) { Stop-SakScanProcess -ExitCode 0 }
)PS");
}

// Partition enumeration for ONE disk, reported honestly. A disk with no partition table
// legitimately yields no objects (CmdletizationQuery_NotFound); EVERY other failure (access
// denied, WMI/RPC error) is carried out as Failed/Error instead of being swallowed into an
// empty partition list, which the parser would otherwise render as a fully unallocated disk.
static QString inventoryPowerShellPartitionQueryScript() {
    return QStringLiteral(R"PS(
function Get-SakPartitionsForDisk {
  param([Parameter(Mandatory = $true)]$DiskNumber)

  $failed = $false
  $message = ''
  $items = @()
  $answer = Invoke-SakBoundedQuery -Start { param($number) Get-Partition -DiskNumber $number -AsJob } `
    -ArgumentList @($DiskNumber) -Step "partitions of disk $DiskNumber"
  if (-not $answer.Finished) {
    $failed = $true
    $message = "The partition list did not answer within $sakQuerySeconds s"
  } elseif ($answer.ErrorId -and $answer.ErrorId -notlike 'CmdletizationQuery_NotFound*') {
    $failed = $true
    $message = $answer.Error
  } else {
    $items = @($answer.Items)
  }

  [pscustomobject]@{ Failed = $failed; Error = $message; Items = $items }
}
)PS");
}

namespace {

// How a scan that cannot go on ends: by its step, and at once when a call is left waiting.
QString boundedScanStopScript() {
    return QStringLiteral(R"PS(
# Ends this process at once with an exit code. A call left waiting holds a runspace, and an ordinary
# exit waits for it to stop: 7 s for a stand-in sleep, and for a storage call that never answers,
# never. Only a scan that left a call waiting gets here.
function Stop-SakScanProcess {
  param([int]$ExitCode)
  [Console]::Out.Flush()
  [Console]::Error.Flush()
  # Sak.ScanProcess comes from sak_script_types.dll, loaded at the top of the scan.
  [void][Sak.ScanProcess]::TerminateProcess([Sak.ScanProcess]::GetCurrentProcess(), [uint32]$ExitCode)
}
# A step the scan cannot go on without, that did not answer within its limit: the scan says it did
# not finish and where, never that the PC has no disks.
function Stop-SakScan {
  param([string]$Step, [string]$Detail)
  [Console]::Error.WriteLine("The disk scan did not finish ($Step): $Detail")
  if ($script:sakCallsLeftWaiting -gt 0) { Stop-SakScanProcess -ExitCode $sakScanDidNotFinishExitCode }
  exit $sakScanDidNotFinishExitCode
}
)PS");
}

// Any call that cannot run as a storage job, in a runspace of its own, with the same limit and
// word.
QString boundedCallFunctionScript() {
    return QStringLiteral(R"PS(
# A call that cannot run as a storage job runs in a runspace of this process, with the scan's own
# functions, the same limit and the same word while it waits. One that does not answer is left
# there, and the next call gets a new runspace.
function Invoke-SakBoundedCall {
  param([Parameter(Mandatory = $true)][string]$Step, [Parameter(Mandatory = $true)][scriptblock]$Script, [object[]]$ArgumentList = @(), [int]$Seconds = $sakQuerySeconds)
  $preamble = ''
  if ($null -eq $script:sakCallRunspace) {
    $script:sakCallRunspace = [runspacefactory]::CreateRunspace()
    $script:sakCallRunspace.Open()
    $script:sakCallFunctions = @{}
    $preamble = "`$ErrorActionPreference = 'Stop'`n`$ProgressPreference = 'SilentlyContinue'`n" +
      "`$sakQuerySeconds = $sakQuerySeconds`n`$sakHeartbeatSeconds = $sakHeartbeatSeconds`n"
  }
  # The scan's functions defined since the runspace last had them, the dynamic disk probe's among them.
  $missing = @(Get-ChildItem -Path function: | Where-Object { $_.Name -like '*-Sak*' -and -not $script:sakCallFunctions.ContainsKey($_.Name) })
  if ($preamble -or $missing.Count -gt 0) {
    $setup = [powershell]::Create()
    $setup.Runspace = $script:sakCallRunspace
    [void]$setup.AddScript($preamble + (@($missing | ForEach-Object { "function $($_.Name) {`n$($_.Definition)`n}" }) -join "`n"))
    [void]$setup.Invoke()
    $setup.Dispose()
    foreach ($function in $missing) { $script:sakCallFunctions[$function.Name] = $true }
  }
  $call = [powershell]::Create()
  $call.Runspace = $script:sakCallRunspace
  [void]$call.AddScript($Script.ToString())
  foreach ($argument in $ArgumentList) { [void]$call.AddArgument($argument) }
  $handle = $call.BeginInvoke()
  $clock = [System.Diagnostics.Stopwatch]::StartNew()
  while (-not $handle.AsyncWaitHandle.WaitOne($sakHeartbeatSeconds * 1000)) {
    if ($clock.Elapsed.TotalSeconds -ge $Seconds) {
      [void]$call.BeginStop($null, $null)
      $script:sakCallRunspace = $null
      $script:sakCallsLeftWaiting++
      return [pscustomobject]@{ Finished = $false; Items = @(); ErrorId = ''; Error = '' }
    }
    Write-SakScanWaiting -Step $Step -Seconds ([int]$clock.Elapsed.TotalSeconds)
  }
  try {
    $items = @($call.EndInvoke($handle))
    $first = @($call.Streams.Error) | Select-Object -First 1
    if ($first) {
      return [pscustomobject]@{ Finished = $true; Items = $items; ErrorId = "$($first.FullyQualifiedErrorId)"; Error = "$($first.Exception.Message)" }
    }
    return [pscustomobject]@{ Finished = $true; Items = $items; ErrorId = ''; Error = '' }
  } catch {
    # The call's own error, not the wrapper's: the innermost exception that carries an error record.
    $record = $null
    $exception = $_.Exception
    while ($null -ne $exception) {
      if ($exception -is [System.Management.Automation.IContainsErrorRecord]) { $record = $exception.ErrorRecord }
      $exception = $exception.InnerException
    }
    if ($null -eq $record) { $record = $_ }
    return [pscustomobject]@{ Finished = $true; Items = @(); ErrorId = "$($record.FullyQualifiedErrorId)"; Error = "$($record.Exception.Message)" }
  } finally {
    $call.Dispose()
  }
}
)PS");
}

}  // namespace

QString StorageInventoryWorker::boundedQueryFunctionScript() {
    // A storage query run as a job can be given a time. One that does not answer is left to stop on
    // its own: waiting for it to stop would be the wait this exists to avoid.
    return QStringLiteral(R"PS(
$sakQuerySeconds = %1
$sakHeartbeatSeconds = %2
$sakScanDidNotFinishExitCode = %3
$script:sakCallRunspace = $null
$script:sakCallFunctions = @{}
$script:sakCallsLeftWaiting = 0
# A call that is still waiting says so every few seconds: a slow call is not a scan that has stopped.
function Write-SakScanWaiting {
  param([string]$Step, [int]$Seconds)
  [Console]::Error.WriteLine("SAK-SCAN-PROGRESS waiting: $Step, $Seconds s")
}
function Invoke-SakBoundedQuery {
  param([Parameter(Mandatory = $true)][scriptblock]$Start, [object[]]$ArgumentList = @(), [int]$Seconds = $sakQuerySeconds, [string]$Step = '')
  try {
    $job = & $Start @ArgumentList
  } catch {
    return [pscustomobject]@{ Finished = $true; Items = @(); ErrorId = "$($_.FullyQualifiedErrorId)"; Error = "$($_.Exception.Message)" }
  }
  $clock = [System.Diagnostics.Stopwatch]::StartNew()
  while (-not (Wait-Job -Job $job -Timeout $sakHeartbeatSeconds)) {
    if ($clock.Elapsed.TotalSeconds -ge $Seconds) {
      if ($job -is [System.Management.Automation.Job2]) { $job.StopJobAsync() }
      $script:sakCallsLeftWaiting++
      return [pscustomobject]@{ Finished = $false; Items = @(); ErrorId = ''; Error = '' }
    }
    if ($Step) { Write-SakScanWaiting -Step $Step -Seconds ([int]$clock.Elapsed.TotalSeconds) }
  }
  try {
    $items = @(Receive-Job -Job $job -ErrorAction Stop)
    return [pscustomobject]@{ Finished = $true; Items = $items; ErrorId = ''; Error = '' }
  } catch {
    return [pscustomobject]@{ Finished = $true; Items = @(); ErrorId = "$($_.FullyQualifiedErrorId)"; Error = "$($_.Exception.Message)" }
  } finally {
    Remove-Job -Job $job -Force
  }
}
)PS")
               .arg(kInventoryQueryCapSeconds)
               .arg(kInventoryHeartbeatSeconds)
               .arg(kInventoryScanDidNotFinishExitCode) +
           PartitionScriptBuilder::scriptTypesLoaderScript() + boundedScanStopScript() +
           boundedCallFunctionScript();
}

QString StorageInventoryWorker::inventoryPowerShellScript(bool read_administrator_state) {
    // Both helper functions must be defined BEFORE the Get-Disk pipeline that calls them.
    return QStringLiteral("$sakReadAdministratorState = %1\n")
               .arg(read_administrator_state ? QStringLiteral("$true") : QStringLiteral("$false")) +
           boundedQueryFunctionScript() + inventoryPowerShellHeaderScript() +
           inventoryPowerShellVolumeLookupScript() + inventoryPowerShellPartitionQueryScript() +
           dynamicDiskFunctionsScript() + bundledDriveRotationRateFunctionScript() +
           inventoryPowerShellDiskPrefixScript() + inventoryPowerShellDiskQueriesScript() +
           inventoryPowerShellPartitionProbeScript() + inventoryPowerShellPartitionResultScript() +
           inventoryPowerShellFooterScript();
}

}  // namespace sak
