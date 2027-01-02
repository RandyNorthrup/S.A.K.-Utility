// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file smart_disk_analyzer.cpp
/// @brief SMART disk health analysis implementation via bundled smartctl

#include "sak/smart_disk_analyzer.h"

#include "sak/bundled_tools_manager.h"
#include "sak/format_utils.h"
#include "sak/hardware_inventory_scanner.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/process_runner.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

#include <Windows.h>

namespace sak {

// ============================================================================
// SMART Attribute Thresholds for Health Assessment
// ============================================================================

namespace {

/// @brief A SATA SMART attribute whose raw count is worth a warning from this many.
/// @note A count alone is a warning, never FAIL: FAIL is the drive's own verdict -- its overall
///       self-assessment, or an attribute past the threshold the drive itself sets -- as common
///       tools read it. A drive with 16 pending sectors read FAIL here while it still passed.
struct SmartThreshold {
    uint8_t id;
    int64_t warning_raw;  ///< Raw value from which the count is reported as a warning
};

/// Key SATA attributes monitored for health assessment
constexpr SmartThreshold kSataThresholds[] = {
    {.id = 5, .warning_raw = 1},     // Reallocated_Sector_Ct
    {.id = 10, .warning_raw = 1},    // Spin_Retry_Count
    {.id = 187, .warning_raw = 1},   // Reported_Uncorrect
    {.id = 188, .warning_raw = 5},   // Command_Timeout
    {.id = 196, .warning_raw = 1},   // Reallocated_Event_Count
    {.id = 197, .warning_raw = 1},   // Current_Pending_Sector
    {.id = 198, .warning_raw = 1},   // Offline_Uncorrectable
    {.id = 199, .warning_raw = 10},  // UDMA_CRC_Error_Count
};

/// @brief NVMe percentage_used threshold values
constexpr uint8_t kNvmeWearWarningPercent = 80;
constexpr uint8_t kNvmeWearCriticalPercent = 95;

constexpr int kSmartctlTimeoutMs = 30'000;  // 30 seconds per drive
constexpr unsigned int kSmartctlFatalExitMask = 0x07;
constexpr uint8_t kSataAttrReallocatedSectorCount = 5;
constexpr uint8_t kSataAttrCurrentPendingSector = 197;
constexpr uint8_t kSataAttrUdmaCrcErrorCount = 199;
constexpr int64_t kReallocatedSectorsCriticalAdviceThreshold = 50;
constexpr uint32_t kUnsafeShutdownWarningThreshold = 100;
constexpr double kElevatedTemperatureCelsius = 55.0;
constexpr int64_t kHighPowerOnHoursThreshold = 50'000;
constexpr int64_t kHoursPerYear = 8760;
// Drive numbering is not guaranteed contiguous and can exceed 15 (many
// controllers, removable media). Probe past absent indices and stop only after
// a run of consecutive misses, bounded by an absolute cap.
constexpr uint32_t kPhysicalDriveProbeMax = 256;
constexpr uint32_t kPhysicalDriveMissRun = 8;

}  // anonymous namespace

// ============================================================================
// Construction
// ============================================================================

SmartDiskAnalyzer::SmartDiskAnalyzer(QObject* parent) : QObject(parent) {}

// ============================================================================
// Public API
// ============================================================================

void SmartDiskAnalyzer::analyzeAll() {
    // NOTE: m_reports is (re)built by this call and is legitimately empty on a fresh
    // analyzer, so it must NOT be asserted non-empty here -- the prior asserts were
    // an inverted precondition that crashed debug builds the first time a
    // standalone analyzer ran (e.g. the headless diagnostics.smart_scan op).
    m_cancelled.store(false, std::memory_order_relaxed);
    m_reports.clear();
    m_identities.clear();
    m_identities_read = false;

    Q_EMIT analysisStarted();

    if (!isSmartctlAvailable()) {
        Q_EMIT errorOccurred("smartctl.exe not found -- cannot analyze SMART data");
        Q_EMIT analysisComplete(m_reports);
        return;
    }

    const auto drives = enumerateDrives();
    if (drives.isEmpty()) {
        Q_EMIT errorOccurred("No physical drives detected");
        Q_EMIT analysisComplete(m_reports);
        return;
    }

    logInfo(
        "Starting SMART analysis for {}",
        countOf(drives.size(), QStringLiteral("drive"), QStringLiteral("drives")).toStdString());

    for (int i = 0; i < drives.size(); ++i) {
        if (m_cancelled.load(std::memory_order_relaxed)) {
            logInfo("SMART analysis canceled");
            break;
        }

        const int percent = static_cast<int>((qsizetype{i} * kPercentMax) / drives.size());
        Q_EMIT analysisProgress(percent,
                                QString("Analyzing drive %1 (%2 of %3)...")
                                    .arg(drives[i])
                                    .arg(i + 1)
                                    .arg(drives.size()));

        analyzeDrive(drives[i]);
    }

    Q_EMIT analysisProgress(kPercentMax, "SMART analysis complete");
    Q_EMIT analysisComplete(m_reports);
    logInfo("SMART analysis complete -- {} generated",
            countOf(m_reports.size(), QStringLiteral("report"), QStringLiteral("reports"))
                .toStdString());
}

void SmartDiskAnalyzer::analyzeDrive(uint32_t disk_number) {
    const QByteArray json_data = runSmartctl(disk_number);
    if (json_data.isEmpty()) {
        if (m_cancelled.load(std::memory_order_relaxed)) {
            return;  // Not a failure of this drive; the run is ending.
        }
        // Keep the drive in the results. Left out, an unreadable drive looks like no drive at all,
        // and with none readable the table is simply empty.
        SmartReport unreadable;
        unreadable.device_path = QString(R"(\\.\PhysicalDrive%1)").arg(disk_number);
        unreadable.model = QString("PhysicalDrive%1").arg(disk_number);
        applyDriveIdentity(unreadable, disk_number);
        unreadable.overall_health = SmartHealthStatus::Unknown;
        // One wording for every drive with no verdict, then why: a drive smartctl could not read
        // and one it read with nothing to judge by said it two ways (review 2, observation 31).
        const QString warning = QString("PhysicalDrive%1: SMART health could not be determined. %2")
                                    .arg(disk_number)
                                    .arg(m_last_read_failure.isEmpty()
                                             ? QStringLiteral("Its SMART data could not be read.")
                                             : m_last_read_failure);
        unreadable.warnings.append(warning);
        // Said once, as the table says it: "ERROR: Failed to read SMART data" in the log for a
        // drive the table showed as a USB adapter's limit (review 5, Z23).
        Q_EMIT driveWarning(warning);
        unreadable.scan_timestamp = QDateTime::currentDateTime();
        m_reports.append(unreadable);
        Q_EMIT driveAnalyzed(unreadable);
        return;
    }

    SmartReport report = parseSmartctlOutput(json_data, disk_number);
    applyDriveIdentity(report, disk_number);

    assessHealth(report);
    generateRecommendations(report);

    // Fail-closed surfacing: a malformed or content-free smartctl payload leaves
    // the drive indeterminate. Report that as an error rather than silently
    // appending a report that reads as "fine".
    if (report.overall_health == SmartHealthStatus::Unknown) {
        Q_EMIT errorOccurred(QString("SMART data for PhysicalDrive%1 is incomplete or unreadable "
                                     "-- health could not be determined")
                                 .arg(disk_number));
    }

    report.scan_timestamp = QDateTime::currentDateTime();
    m_reports.append(report);

    Q_EMIT driveAnalyzed(report);
}

QHash<uint32_t, SmartDiskAnalyzer::DriveIdentity> SmartDiskAnalyzer::queryDriveIdentities() {
    QHash<uint32_t, DriveIdentity> identities;
    HardwareInventoryScanner scanner;
    for (const StorageDeviceInfo& disk : scanner.queryPhysicalDisks()) {
        identities.insert(disk.disk_number, {.model = disk.model, .bus = disk.interface_type});
    }
    return identities;
}

void SmartDiskAnalyzer::applyDriveIdentity(SmartReport& report, uint32_t disk_number) {
    if (!m_identities_read) {
        m_identities = queryDriveIdentities();
        m_identities_read = true;
    }
    const DriveIdentity identity = m_identities.value(disk_number);
    const QString placeholder = QString("PhysicalDrive%1").arg(disk_number);
    const QString model = report.model.trimmed();
    if ((model.isEmpty() || model == placeholder) && !identity.model.trimmed().isEmpty()) {
        report.model = identity.model.trimmed();
    }
    if (!identity.bus.trimmed().isEmpty()) {
        report.interface_type = identity.bus.trimmed();
    }
}

QString SmartDiskAnalyzer::driveName(const QString& device_path, const QString& model) {
    const QString drive = device_path.section(QLatin1Char('\\'), -1);
    const QString known = model.trimmed();
    if (drive.isEmpty() || known.isEmpty() || known == drive) {
        return drive.isEmpty() ? known : drive;
    }
    return QStringLiteral("%1 (%2)").arg(drive, known);
}

SmartReport SmartDiskAnalyzer::parseAndAssessForTesting(const QByteArray& json_data,
                                                        uint32_t disk_number) {
    SmartReport report = parseSmartctlOutput(json_data, disk_number);
    assessHealth(report);
    generateRecommendations(report);
    return report;
}

void SmartDiskAnalyzer::cancel() {
    m_cancelled.store(true, std::memory_order_relaxed);
    logInfo("SMART analysis cancellation requested");
}

bool SmartDiskAnalyzer::isSmartctlAvailable() const {
    const QString path = resolveSmartctlPath();
    if (path.isEmpty()) {
        return false;
    }

    const auto result =
        sak::runProcess(path, {QStringLiteral("--version")}, sak::kTimeoutSmartQueryMs, [this] {
            return m_cancelled.load(std::memory_order_relaxed);
        });
    return result.succeeded();
}

// ============================================================================
// Private Implementation
// ============================================================================

QString SmartDiskAnalyzer::bundledSmartctlPath(const QString& tools_root) {
    if (tools_root.trimmed().isEmpty()) {
        return {};
    }
    const QString path = QDir(tools_root).filePath(QStringLiteral("smartmontools/smartctl.exe"));
    const QFileInfo info(path);
    return info.exists() && info.isFile() ? path : QString();
}

QString SmartDiskAnalyzer::resolveSmartctlPath() {
    const QString path = bundledSmartctlPath(BundledToolsManager::instance().toolsPath());
    if (path.isEmpty()) {
        logWarning("smartctl.exe not found in bundled tools (tools/smartmontools)");
    }
    return path;
}

QString SmartDiskAnalyzer::smartctlFailureReason(const QByteArray& json) {
    const QJsonArray messages = QJsonDocument::fromJson(json)
                                    .object()
                                    .value(QStringLiteral("smartctl"))
                                    .toObject()
                                    .value(QStringLiteral("messages"))
                                    .toArray();
    QString said;
    for (const QJsonValue& message : messages) {
        said = message.toObject().value(QStringLiteral("string")).toString();
        if (said.contains(QStringLiteral("Error=5"))) {
            return QStringLiteral(
                "Windows refused access. Run S.A.K. Utility as administrator to read this drive.");
        }
    }
    if (said.contains(QStringLiteral("Unknown USB bridge"), Qt::CaseInsensitive)) {
        // A USB enclosure or adapter that does not pass SMART commands through to the drive.
        return QStringLiteral(
                   "SMART cannot be read through this drive's USB adapter "
                   "(smartctl: %1)")
            .arg(said);
    }
    return said.isEmpty() ? QString() : QStringLiteral("smartctl said: %1").arg(said);
}

QByteArray SmartDiskAnalyzer::runSmartctl(uint32_t disk_number) {
    m_last_read_failure.clear();
    const QString smartctl_path = resolveSmartctlPath();
    if (smartctl_path.isEmpty()) {
        return {};
    }

    const QString device_path = QString("/dev/pd%1").arg(disk_number);

    const auto result =
        sak::runProcess(smartctl_path,
                        {
                            QStringLiteral("-a"),        // All SMART info
                            QStringLiteral("--json=c"),  // Compact JSON output
                            device_path,
                        },
                        kSmartctlTimeoutMs,
                        [this] { return m_cancelled.load(std::memory_order_relaxed); });

    if (result.timed_out) {
        logError("smartctl timed out for drive {}", disk_number);
        return {};
    }

    // Fail closed on a canceled run, a crash-exit, or a truncated capture: any of
    // these can leave std_out holding a partial JSON document whose fatal-exit bits
    // (0-2) happen to be clear. Handing a truncated/aborted payload to the parser as
    // if it were a complete reading is exactly the fail-open this must not do.
    if (result.cancelled) {
        logInfo("smartctl canceled for drive {}", disk_number);
        return {};
    }
    if (result.output_truncated) {
        logError("smartctl output truncated for drive {} -- refusing partial SMART data",
                 disk_number);
        return {};
    }
    if (result.exit_status != 0) {
        logError("smartctl crash-exited for drive {} (exit_status {})",
                 disk_number,
                 result.exit_status);
        return {};
    }

    // smartctl exit codes are bitmasks:
    //   Bit 0: Command line parse error
    //   Bit 1: Device open failed
    //   Bit 2: SMART command failed
    //   Bit 3: SMART status: DISK FAILING
    //   Bit 4: SMART prefail attributes <= threshold
    //   Bit 5: SMART OK but attributes below threshold
    //   Bit 6: Error log has errors
    //   Bit 7: Self-test log has errors
    // Bits 3-7 are informational; only bits 0-2 are true failures
    const int exit_code = result.exit_code;
    if ((static_cast<unsigned int>(exit_code) & kSmartctlFatalExitMask) != 0) {
        const QString stderr_text = result.std_err;
        logError("smartctl failed for drive {} (exit {}): {}",
                 disk_number,
                 exit_code,
                 stderr_text.toStdString());
        m_last_read_failure = smartctlFailureReason(result.std_out.toUtf8());
        return {};
    }

    return result.std_out.toUtf8();
}

void SmartDiskAnalyzer::parseSmartctlDeviceFields(const QJsonObject& root, SmartReport& report) {
    if (root.contains("device")) {
        const auto device = root["device"].toObject();
        report.interface_type = device.value("type").toString().toUpper();
        if (report.interface_type == "SAT") {
            report.interface_type = "SATA";
        }
    }

    if (root.contains("model_name")) {
        report.model = root.value("model_name").toString();
    }
    if (root.contains("serial_number")) {
        report.serial_number = root.value("serial_number").toString();
    }
    if (root.contains("firmware_version")) {
        report.firmware_version = root.value("firmware_version").toString();
    }
    if (root.contains("user_capacity")) {
        const auto cap = root["user_capacity"].toObject();
        report.size_bytes = static_cast<uint64_t>(cap.value("bytes").toInteger());
    }
}

void SmartDiskAnalyzer::parseSmartctlHealthFields(const QJsonObject& root, SmartReport& report) {
    if (root.contains("smart_status")) {
        const auto status = root["smart_status"].toObject();
        report.smart_status = status.value("passed").toBool() ? "PASSED" : "FAILED";
    }
    if (root.contains("temperature")) {
        const auto temp = root["temperature"].toObject();
        report.temperature_celsius = temp.value("current").toDouble();
    }
    if (root.contains("power_on_time")) {
        const auto pot = root["power_on_time"].toObject();
        report.power_on_hours = pot.value("hours").toInteger();
    }
}

SmartReport SmartDiskAnalyzer::parseSmartctlOutput(const QByteArray& json_data,
                                                   uint32_t disk_number) {
    SmartReport report;
    report.device_path = QString(R"(\\.\PhysicalDrive%1)").arg(disk_number);

    QJsonParseError parse_error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json_data, &parse_error);
    if (parse_error.error != QJsonParseError::NoError) {
        logError("Failed to parse smartctl JSON for drive {}: {}",
                 disk_number,
                 parse_error.errorString().toStdString());
        return report;
    }

    const QJsonObject root = doc.object();
    parseSmartctlDeviceFields(root, report);
    parseSmartctlHealthFields(root, report);

    if (root.contains("ata_smart_attributes")) {
        parseSataAttributes(root["ata_smart_attributes"].toObject(), report);
    }
    if (root.contains("nvme_smart_health_information_log")) {
        parseNvmeHealth(root["nvme_smart_health_information_log"].toObject(), report);
    }

    return report;
}

void SmartDiskAnalyzer::parseSataAttributes(const QJsonObject& ata_smart_obj, SmartReport& report) {
    // An empty/absent object is valid (a drive may expose no SATA table): the loop
    // below simply produces no attributes. Do not assert non-empty -- malformed or
    // minimal smartctl output must degrade, not crash a debug build.
    const QJsonArray table = ata_smart_obj.value("table").toArray();

    report.attributes.reserve(table.size());

    for (const auto& entry : table) {
        const QJsonObject attr_obj = entry.toObject();

        SmartAttribute attr;
        attr.id = static_cast<uint8_t>(attr_obj.value("id").toInt());
        // A null or empty table entry (`table:[null]` / `table:[{}]`) parses to id 0.
        // No real ATA SMART attribute uses id 0, and appending such a phantom would
        // give assessHealth() an in-threshold attribute -- enough to satisfy
        // reportHasAssessableData() and let a data-less payload read as Healthy. Skip
        // it so the report stays fail-closed (no assessable data -> Unknown).
        if (attr.id == 0) {
            continue;
        }
        attr.name = attr_obj.value("name").toString();
        attr.current_value = static_cast<uint8_t>(attr_obj.value("value").toInt());
        attr.worst_value = static_cast<uint8_t>(attr_obj.value("worst").toInt());
        attr.threshold = static_cast<uint8_t>(attr_obj.value("thresh").toInt());

        // Flags
        const auto flags = attr_obj.value("flags").toObject();
        attr.flags = flags.value("string").toString();

        // Raw value
        const auto raw = attr_obj.value("raw").toObject();
        attr.raw_value = raw.value("value").toInteger();

        // Check if attribute is failing
        if (attr.threshold > 0 && attr.current_value <= attr.threshold) {
            attr.failing = true;
        }

        report.attributes.append(attr);

        // Extract key metrics
        switch (attr.id) {
        case kSataAttrReallocatedSectorCount:
            report.reallocated_sectors = attr.raw_value;
            break;
        case kSataAttrCurrentPendingSector:
            report.pending_sectors = attr.raw_value;
            break;
        default:
            break;
        }
    }
}

void SmartDiskAnalyzer::parseNvmeHealth(const QJsonObject& nvme_obj, SmartReport& report) {
    // Fail closed on a null/empty log. `nvme_smart_health_information_log: null`
    // (or `{}`) parses to an empty object here; building an all-zero record from it
    // would set report.nvme_health, satisfy reportHasAssessableData(), and let a
    // data-less payload read as Healthy -- and it would clobber a good top-level
    // temperature/power-on reading with zero. A real NVMe log is never empty; an
    // empty one is malformed input, not a minimal drive, so degrade to no NVMe data
    // (Unknown) rather than a phantom clean record. Never crashes on malformed input.
    if (nvme_obj.isEmpty()) {
        return;
    }
    NvmeHealthInfo nvme;

    nvme.percentage_used = static_cast<uint8_t>(nvme_obj.value("percentage_used").toInt());
    nvme.data_units_read = static_cast<uint64_t>(nvme_obj.value("data_units_read").toInteger());
    nvme.data_units_written =
        static_cast<uint64_t>(nvme_obj.value("data_units_written").toInteger());
    nvme.power_on_hours = static_cast<uint64_t>(nvme_obj.value("power_on_hours").toInteger());
    nvme.unsafe_shutdowns = static_cast<uint32_t>(nvme_obj.value("unsafe_shutdowns").toInt());
    nvme.media_errors = static_cast<uint32_t>(nvme_obj.value("media_errors").toInt());
    nvme.error_log_entries = static_cast<uint32_t>(nvme_obj.value("num_err_log_entries").toInt());
    nvme.temperature = static_cast<int16_t>(nvme_obj.value("temperature").toInt());
    nvme.available_spare = static_cast<uint16_t>(nvme_obj.value("available_spare").toInt());
    nvme.available_spare_threshold =
        static_cast<uint16_t>(nvme_obj.value("available_spare_threshold").toInt());

    report.nvme_health = nvme;
    report.wear_level_percent = static_cast<double>(nvme.percentage_used);
    // Only override the top-level power-on/temperature when the log actually carried
    // them. A partial log missing one of these members must not overwrite a valid
    // reading (parsed from "power_on_time"/"temperature") with a default zero, which
    // would suppress the age/temperature warnings.
    if (nvme_obj.contains("power_on_hours")) {
        report.power_on_hours = static_cast<int64_t>(nvme.power_on_hours);
    }
    if (nvme_obj.contains("temperature")) {
        report.temperature_celsius = static_cast<double>(nvme.temperature);
    }
}

SmartHealthStatus SmartDiskAnalyzer::checkAttributeAgainstThresholds(
    const SmartAttribute& attr) const {
    for (const auto& thresh : kSataThresholds) {
        if (attr.id == thresh.id && attr.raw_value >= thresh.warning_raw) {
            return SmartHealthStatus::Warning;
        }
    }
    return SmartHealthStatus::Healthy;
}

namespace {

/// A warning's reason: what the drive counts, and that its own check passed when it says so.
QString countsReason(const SmartReport& report, const QStringList& counted) {
    const QString counts = counted.join(QStringLiteral(", "));
    return report.smart_status == QStringLiteral("PASSED")
               ? QStringLiteral("The drive passes its own check, and reports %1").arg(counts)
               : QStringLiteral("The drive reports %1").arg(counts);
}

QString attributeName(const SmartAttribute& attr) {
    return attr.name.trimmed().isEmpty() ? QStringLiteral("Attribute %1").arg(attr.id)
                                         : attr.name.trimmed();
}

}  // namespace

bool SmartDiskAnalyzer::reportHasAssessableData(const SmartReport& report) {
    // Fail-closed signal set: an overall SMART status, at least one SATA
    // attribute, or an NVMe health log. With none of these present the drive
    // gave us nothing to judge, so health must stay Unknown rather than
    // defaulting to Healthy (which would hide a failing/unreadable disk).
    return !report.smart_status.isEmpty() || !report.attributes.isEmpty() ||
           report.nvme_health.has_value();
}

void SmartDiskAnalyzer::assessHealth(SmartReport& report) {
    // Fail closed: a malformed/empty smartctl payload parses into a data-less
    // report. Without any SMART signal we cannot claim the drive is Healthy --
    // leave it Unknown so the caller surfaces "could not determine", not a
    // green result over a disk we never actually read.
    if (!reportHasAssessableData(report)) {
        report.overall_health = SmartHealthStatus::Unknown;
        report.health_reason = QStringLiteral("SMART data could not be read");
        return;
    }

    // FAIL is the drive's own verdict: its overall self-assessment, or an attribute past the
    // threshold the drive itself sets. What the drive counts -- pending or reallocated sectors,
    // wear, media errors -- is a warning, as common tools read it.
    report.overall_health = SmartHealthStatus::Healthy;
    report.health_reason = QStringLiteral("The drive reports no problems");

    if (report.smart_status == "FAILED") {
        report.overall_health = SmartHealthStatus::Critical;
        report.health_reason = QStringLiteral("The drive's own SMART self-assessment says FAILED");
        return;
    }

    const auto failing = std::ranges::find_if(report.attributes,
                                              [](const auto& attr) { return attr.failing; });
    if (failing != report.attributes.end()) {
        report.overall_health = SmartHealthStatus::Critical;
        report.health_reason = QStringLiteral(
                                   "%1 is past the drive's own failure threshold "
                                   "(value %2, threshold %3)")
                                   .arg(attributeName(*failing))
                                   .arg(failing->current_value)
                                   .arg(failing->threshold);
        return;
    }

    assessSataAttributeHealth(report);
    assessNvmeHealth(report);
}

void SmartDiskAnalyzer::assessSataAttributeHealth(SmartReport& report) const {
    QStringList counted;
    for (const auto& attr : report.attributes) {
        if (checkAttributeAgainstThresholds(attr) == SmartHealthStatus::Warning) {
            report.overall_health = SmartHealthStatus::Warning;
            counted << QStringLiteral("%1 %2").arg(attributeName(attr)).arg(attr.raw_value);
        }
    }
    if (!counted.isEmpty()) {
        report.health_reason = countsReason(report, counted);
    }
}

void SmartDiskAnalyzer::assessNvmeHealth(SmartReport& report) const {
    if (!report.nvme_health.has_value()) {
        return;
    }
    const auto& nvme = report.nvme_health.value();

    if (nvme.available_spare < nvme.available_spare_threshold) {
        report.overall_health = SmartHealthStatus::Critical;
        report.health_reason =
            QStringLiteral("Available spare %1% is below the drive's own threshold of %2%")
                .arg(nvme.available_spare)
                .arg(nvme.available_spare_threshold);
        return;
    }

    QStringList counted;
    if (nvme.percentage_used >= kNvmeWearWarningPercent) {
        counted << QStringLiteral("%1% of its rated endurance used").arg(nvme.percentage_used);
    }
    if (nvme.media_errors > 0) {
        counted << QStringLiteral("%1 media errors").arg(nvme.media_errors);
    }
    if (!counted.isEmpty()) {
        report.overall_health = SmartHealthStatus::Warning;
        report.health_reason = countsReason(report, counted);
    }
}

void SmartDiskAnalyzer::generateSataRecommendations(SmartReport& report) {
    if (report.reallocated_sectors > 0) {
        report.warnings.append(
            QString("Reallocated sectors detected: %1").arg(report.reallocated_sectors));

        if (report.reallocated_sectors >= kReallocatedSectorsCriticalAdviceThreshold) {
            report.recommendations.append(
                "Significant sector damage -- back up data now and plan to replace the drive");
        } else {
            report.recommendations.append(
                "Monitor reallocated sector count -- back up important data as a precaution");
        }
    }

    if (report.pending_sectors > 0) {
        report.warnings.append(
            QString("Pending sectors awaiting reallocation: %1").arg(report.pending_sectors));
        report.recommendations.append(
            "Run a full drive surface scan -- pending sectors may indicate developing issues");
    }

    // Check for CRC errors (attribute 199)
    for (const auto& attr : report.attributes) {
        if (attr.id == kSataAttrUdmaCrcErrorCount && attr.raw_value > 0) {
            report.warnings.append(QString("UDMA CRC errors detected: %1").arg(attr.raw_value));
            report.recommendations.append("Check SATA cable connections or replace SATA cable");
        }
    }
}

void SmartDiskAnalyzer::generateNvmeRecommendations(SmartReport& report) {
    if (!report.nvme_health.has_value()) {
        return;
    }

    const auto& nvme = report.nvme_health.value();

    if (nvme.percentage_used >= kNvmeWearCriticalPercent) {
        report.warnings.append(QString("NVMe drive endurance at %1% -- nearing end of life")
                                   .arg(nvme.percentage_used));
        report.recommendations.append("Plan drive replacement -- SSD endurance nearly exhausted");
    } else if (nvme.percentage_used >= kNvmeWearWarningPercent) {
        report.warnings.append(QString("NVMe drive endurance at %1%").arg(nvme.percentage_used));
        report.recommendations.append("Consider planning drive replacement in the near future");
    }

    if (nvme.media_errors > 0) {
        report.warnings.append(QString("NVMe media errors detected: %1").arg(nvme.media_errors));
        report.recommendations.append(
            "Media errors indicate flash cell failure -- back up data and monitor closely");
    }

    if (nvme.unsafe_shutdowns > kUnsafeShutdownWarningThreshold) {
        report.warnings.append(
            QString("High number of unsafe shutdowns: %1").arg(nvme.unsafe_shutdowns));
        report.recommendations.append(
            "Investigate power supply or shutdown procedures to reduce unsafe shutdowns");
    }

    if (nvme.available_spare < nvme.available_spare_threshold) {
        report.warnings.append("Available spare NVM below threshold");
        report.recommendations.append("Drive spare capacity is low -- plan for replacement");
    }
}

void SmartDiskAnalyzer::generateRecommendations(SmartReport& report) {
    report.warnings.clear();
    report.recommendations.clear();

    // -- Temperature warnings ------------------------------------
    if (report.temperature_celsius > kElevatedTemperatureCelsius) {
        report.warnings.append(QString("Drive temperature is elevated (%1)")
                                   .arg(formatCelsius(report.temperature_celsius, 0)));
        report.recommendations.append("Check case airflow and ensure drive has adequate cooling");
    }

    // -- SATA-specific recommendations ---------------------------
    generateSataRecommendations(report);

    // -- NVMe-specific recommendations ---------------------------
    generateNvmeRecommendations(report);

    // -- Power-on hours advisory ---------------------------------
    if (report.power_on_hours > kHighPowerOnHoursThreshold) {
        report.warnings.append(QString("Drive has %1 power-on hours (~%2 years)")
                                   .arg(report.power_on_hours)
                                   .arg(report.power_on_hours / kHoursPerYear));
        report.recommendations.append(
            "High usage drive -- consider proactive replacement for critical workloads");
    }

    // -- Overall SMART failure ------------------------------------
    if (report.smart_status == "FAILED") {
        report.warnings.prepend("SMART overall health assessment: FAILED");
        report.recommendations.prepend(
            "CRITICAL: Drive is reporting imminent failure -- back up all data immediately and "
            "replace drive");
    }

    // An attribute past the drive's own threshold is a FAIL too, and says which one.
    if (report.overall_health == SmartHealthStatus::Critical && report.smart_status != "FAILED") {
        report.warnings.prepend(report.health_reason);
        report.recommendations.prepend(
            "CRITICAL: The drive reports a failing value -- back up all data now and replace the "
            "drive");
    }

    // Fail-closed: an indeterminate report must NOT read as "health is good".
    // Say plainly that health is unknown so a data-less scan is never mistaken
    // for a clean bill.
    if (report.overall_health == SmartHealthStatus::Unknown) {
        // Named, because the panel lists every drive's warnings together: five drives gave five
        // identical lines and no way to tell which drive each one was about.
        const QString name = driveName(report.device_path, report.model);
        report.warnings.append(
            QStringLiteral("%1: SMART health could not be determined. It reported no SMART health "
                           "data.")
                .arg(name));
        report.recommendations.append(
            "SMART data was unavailable or unreadable -- verify the drive connection and "
            "re-run with administrator privileges");
        return;
    }

    // If no issues found, add a positive note
    if (report.warnings.isEmpty()) {
        report.recommendations.append("Drive health is good -- no action required");
    }
}

namespace {

// True when \\.\PhysicalDriveN exists. Opened with zero access -- an existence
// probe only, never read/write. A genuine not-found is the only "absent" answer;
// any other open failure (in use, access denied) means the device IS present, so
// enumeration neither drops a real drive nor stops the scan run prematurely.
bool physicalDriveExists(uint32_t index) {
    const QString dev_path = QString(R"(\\.\PhysicalDrive%1)").arg(index);
    HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(dev_path.utf16()),
                           0,  // No read/write access needed -- just checking existence
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           OPEN_EXISTING,
                           0,
                           nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return true;
    }
    const DWORD err = GetLastError();
    return err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND;
}

}  // namespace

QVector<uint32_t> SmartDiskAnalyzer::enumerateDrives() {
    QVector<uint32_t> drives;

    // Probe PhysicalDriveN tolerating gaps in numbering; stop after a run of
    // consecutive misses rather than a fixed 0..15 window that hides higher or
    // sparsely numbered drives.
    uint32_t consecutive_misses = 0;
    for (uint32_t i = 0; i < kPhysicalDriveProbeMax && consecutive_misses < kPhysicalDriveMissRun;
         ++i) {
        if (physicalDriveExists(i)) {
            drives.append(i);
            consecutive_misses = 0;
        } else {
            ++consecutive_misses;
        }
    }

    logInfo(
        "Enumerated {}",
        countOf(drives.size(), QStringLiteral("physical drive"), QStringLiteral("physical drives"))
            .toStdString());
    return drives;
}

}  // namespace sak
