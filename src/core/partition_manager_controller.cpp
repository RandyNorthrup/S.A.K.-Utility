// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_manager_controller.cpp
/// @brief Partition Manager controller implementation.

#include "sak/partition_manager_controller.h"

#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/partition_operation_requests.h"
#include "sak/partition_raw_device_io.h"
#include "sak/partition_report_generator.h"

#include <QFileInfo>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QPromise>
#include <QRegularExpression>
#include <QtConcurrent>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace sak {

namespace {
constexpr uint64_t kProjectedPartitionAlignmentBytes = 1024ULL * 1024ULL;

std::shared_ptr<PartitionExecutor> makeAsyncExecutor() {
    return std::shared_ptr<PartitionExecutor>(
        new PartitionExecutor(), [](PartitionExecutor* executor) {
            if (!executor) {
                return;
            }
            auto* target_thread = executor->thread();
            if (target_thread && target_thread != QThread::currentThread() &&
                target_thread->isRunning()) {
                QMetaObject::invokeMethod(executor, &QObject::deleteLater, Qt::QueuedConnection);
                return;
            }
            delete executor;
        });
}

QString runtimeFilesystemManifestPath() {
    // Root of trust for the elevated filesystem tools: resolve only from the trusted
    // application directory, never a CWD-relative manifest an attacker could plant.
    return PartitionFileSystemToolManifest::resolveRuntimeManifestPath();
}

// The INCOMPLETE status for the disks whose partitions could not be listed: "disk 0 ... on it"
// for one, "disks 0, 2 ... on them" for several.
QString incompleteInventoryMessage(const QStringList& failed_disks) {
    const bool one = failed_disks.size() == 1;
    return QStringLiteral(
               "Partition Manager: inventory INCOMPLETE -- partition enumeration "
               "failed for %1 %2; operations on %3 are refused until a "
               "refresh succeeds")
        .arg(one ? QStringLiteral("disk") : QStringLiteral("disks"),
             failed_disks.join(QStringLiteral(", ")),
             one ? QStringLiteral("it") : QStringLiteral("them"));
}

// Cancel-then-JOIN a future watcher and delete it, instead of detaching it. The
// caller must have already issued any cooperative cancel so waitForFinished()
// returns promptly. Disconnecting before the wait keeps the finished slot from
// firing on a half-destroyed owner; waitForFinished() does not spin the event
// loop, so no re-entrancy.
template <typename ResultT>
void cancelJoinDeleteWatcher(QFutureWatcher<ResultT>*& watcher, QObject* owner) {
    if (!watcher) {
        return;
    }
    QObject::disconnect(watcher, nullptr, owner, nullptr);
    // SAK-ALLOW-BLOCKING: `delete watcher` follows on the next line, so abandoning the wait
    // would free the watcher underneath a running task. The caller has already issued the
    // cooperative cancel this relies on (see the contract above).
    watcher->waitForFinished();
    delete watcher;
    watcher = nullptr;
}

template <typename ResultT>
bool requestWatcherCancellation(QFutureWatcher<ResultT>* watcher,
                                const std::shared_ptr<std::atomic_bool>& token) {
    if (watcher == nullptr || watcher->isFinished() || !token) {
        return false;
    }
    token->store(true);
    return true;
}

// What a read-only file-system check's end says in the status bar. A check whose tool said more
// than its exit code (e2fsck's "Abort? no") says that, in plain words.
QString readOnlyCheckStatus(const PartitionFileSystemToolRunResult& result) {
    if (result.cancelled) {
        return QStringLiteral("Filesystem check canceled");
    }
    if (result.blocked) {
        return QStringLiteral("Filesystem check blocked: %1")
            .arg(result.blockers.join(QStringLiteral("; ")));
    }
    if (result.success) {
        return QStringLiteral("Filesystem check complete");
    }
    if (!result.problem.isEmpty()) {
        return QStringLiteral("Filesystem check failed: %1").arg(result.problem);
    }
    return QStringLiteral("Filesystem check failed with exit code %1").arg(result.exit_code);
}

// The backup folder must be one the backup can be written into now, not only at Apply
// (queuedBackupBlocker).
void appendQueuedBackupBlocker(const PartitionInventory& inventory,
                               const PartitionOperation& operation,
                               OperationPreview* preview) {
    if (const QString backup = queuedBackupBlocker(inventory, operation); !backup.isEmpty()) {
        preview->blockers.append(backup);
    }
}

bool projectCreateOperation(PartitionDiskInfo* disk, const PartitionOperation& operation) {
    const uint64_t create_size =
        operation.payload.value(QStringLiteral("size_bytes")).toString().toULongLong();
    const uint64_t create_start = operation.target.offset_bytes;
    auto region_it = std::ranges::find_if(disk->unallocated_regions, [&](const auto& region) {
        return create_start >= region.offset_bytes && create_size <= region.size_bytes &&
               create_start - region.offset_bytes <= region.size_bytes - create_size;
    });
    if (region_it == disk->unallocated_regions.end()) {
        return false;
    }
    const uint64_t region_end = saturatingAdd(region_it->offset_bytes, region_it->size_bytes);
    const uint64_t create_end = saturatingAdd(create_start, create_size);
    const auto disk_number = disk->disk_number;
    const uint64_t region_start = region_it->offset_bytes;
    disk->unallocated_regions.erase(region_it);
    if (create_start > region_start) {
        disk->unallocated_regions.append({.disk_number = disk_number,
                                          .offset_bytes = region_start,
                                          .size_bytes = create_start - region_start});
    }
    if (create_end < region_end) {
        disk->unallocated_regions.append({.disk_number = disk_number,
                                          .offset_bytes = create_end,
                                          .size_bytes = region_end - create_end});
    }
    return true;
}

// The scan's partition that a non-Windows check's raw path names:
// \\?\GLOBALROOT\Device\HarddiskN\PartitionM.
const PartitionInfoEx* rawPathPartition(const PartitionInventory& inventory,
                                        const QString& target_path) {
    static const QRegularExpression kRawPartition(
        QStringLiteral(R"(^\\\\\?\\GLOBALROOT\\Device\\Harddisk(\d+)\\Partition(\d+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = kRawPartition.match(target_path.trimmed());
    if (!match.hasMatch()) {
        return nullptr;
    }
    const auto* disk = PartitionSafetyValidator::findDisk(inventory,
                                                          DiskNumber{match.captured(1).toUInt()});
    if (disk == nullptr) {
        return nullptr;
    }
    const uint32_t number = match.captured(2).toUInt();
    const auto found = std::ranges::find_if(disk->partitions, [number](const auto& partition) {
        return partition.partition_number.value() == number;
    });
    return found == disk->partitions.end() ? nullptr : &*found;
}

constexpr auto kReadOnlyCheckCancelPoll = std::chrono::milliseconds(200);

// The elevated executor runs @p operation; a cancel the check is asked for stops it.
PartitionExecutionResult executeElevated(const PartitionOperation& operation,
                                         const CancelCheck& should_cancel) {
    PartitionExecutor executor;
    std::mutex mutex;
    std::condition_variable wake;
    bool done = false;
    std::thread relay([&]() {
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, kReadOnlyCheckCancelPoll, [&done]() { return done; })) {
            if (should_cancel && should_cancel()) {
                executor.cancel();
                return;
            }
        }
    });
    auto result = executor.execute({operation}, false, true);
    {
        const std::lock_guard lock(mutex);
        done = true;
    }
    wake.notify_all();
    relay.join();
    return result;
}
}  // namespace

PartitionManagerController::PartitionManagerController(QObject* parent)
    : QObject(parent)
    , m_inventory_scanner(
          [](const CancelCheck& should_cancel, const InventoryScanProgressCallback& on_progress) {
              return StorageInventoryWorker::scanForBrowsing(should_cancel, on_progress);
          })
    , m_apply_inventory_scanner(
          [](const CancelCheck& should_cancel, const InventoryScanProgressCallback& on_progress) {
              return StorageInventoryWorker::scanForApply(should_cancel, on_progress);
          })
    , m_file_system_check_runner([](const PartitionFileSystemReadOnlyCheckRequest& request,
                                    const CancelCheck& should_cancel) {
        return runReadOnlyCheckThroughHelper(request,
                                             [&should_cancel](const PartitionOperation& operation) {
                                                 return executeElevated(operation, should_cancel);
                                             });
    }) {}

PartitionManagerController::~PartitionManagerController() {
    // JOIN the outstanding apply/check futures instead of detaching them, so
    // destructive disk work (elevated diskpart/format) cannot keep mutating the
    // disk after the controller and its panel are gone. cancel() first so the
    // in-flight op / elevated broker is interrupted and the join returns promptly.
    if (m_inventory_cancel) {
        m_inventory_cancel->store(true);
    }
    if (m_apply_cancel) {
        m_apply_cancel->store(true);
    }
    if (m_file_system_check_cancel) {
        m_file_system_check_cancel->store(true);
    }
    if (m_apply_executor) {
        m_apply_executor->cancel();
    }
    cancelJoinDeleteWatcher(m_inventory_watcher, this);
    cancelJoinDeleteWatcher(m_apply_watcher, this);
    // The apply run lambda has released its executor shared_ptr copy by now, so
    // the executor is destroyed here on the GUI thread.
    m_apply_executor.reset();
    cancelJoinDeleteWatcher(m_file_system_check_watcher, this);
}

const PartitionInventory& PartitionManagerController::inventory() const noexcept {
    return m_inventory;
}

const PartitionOperationQueue& PartitionManagerController::queue() const noexcept {
    return m_queue;
}

PartitionManagerState PartitionManagerController::state() const noexcept {
    return m_state;
}

bool PartitionManagerController::interactionBlocked() const noexcept {
    const bool watcher_active = m_inventory_watcher != nullptr || m_apply_watcher != nullptr ||
                                m_file_system_check_watcher != nullptr;
    const bool phase_active = m_state == PartitionManagerState::RefreshingInventory ||
                              m_state == PartitionManagerState::PlanningOperation ||
                              m_state == PartitionManagerState::PreflightRunning ||
                              m_state == PartitionManagerState::AwaitingElevation ||
                              m_state == PartitionManagerState::Applying ||
                              m_state == PartitionManagerState::Verifying;
    return watcher_active || phase_active;
}

bool PartitionManagerController::hasCancellableWork() const noexcept {
    return (m_inventory_watcher != nullptr && !m_inventory_watcher->isFinished()) ||
           (m_apply_watcher != nullptr && !m_apply_watcher->isFinished()) ||
           (m_file_system_check_watcher != nullptr && !m_file_system_check_watcher->isFinished());
}

bool PartitionManagerController::canCancel() const noexcept {
    // A full format, a defrag or a shrink that Windows has taken over goes on when the script is
    // killed; offering Cancel then would claim to stop what nothing can stop.
    return hasCancellableWork() && !m_windows_phase.has_value();
}

const std::optional<WindowsContinuedPhase>& PartitionManagerController::windowsPhase()
    const noexcept {
    return m_windows_phase;
}

void PartitionManagerController::setWindowsPhase(
    const std::optional<WindowsContinuedPhase>& phase) {
    m_windows_phase = phase;
    Q_EMIT windowsPhaseChanged();
}

PartitionQueueReviewToken PartitionManagerController::queueReviewToken() const {
    return {.revision = m_queue.revision(),
            .fingerprint = m_queue.fingerprint(),
            .layout_hash = m_queue.baseLayoutHash()};
}

PartitionManagerState PartitionManagerController::inventoryReadyState(
    const PartitionInventory& inventory) {
    if (inventory.isEmpty() || inventory.layout_hash.isEmpty()) {
        return PartitionManagerState::Failed;
    }
    return inventory.hasPartitionEnumerationFailure() || !inventory.warnings.isEmpty()
               ? PartitionManagerState::ReadyPartial
               : PartitionManagerState::Ready;
}

namespace {

/// A scan that did not finish is incomplete, never a PC with no disks, and a new scan is the way
/// on (F26, 2026-11-12: a busy PC's timed-out scan read as "found no disks").
QString incompleteScanText(const PartitionInventory& inventory) {
    return QStringLiteral(
               "%1. The scan is incomplete, not a PC without disks: click Scan Disks to "
               "try again.")
        .arg(inventory.warnings.join(QStringLiteral("; ")));
}

/// A scan with no disk: one that did not finish says so, in its own words.
QString emptyInventoryStatusMessage(const PartitionInventory& inventory) {
    const QString warnings = inventory.warnings.join(QStringLiteral("; "));
    if (inventory.scan_did_not_finish) {
        return QStringLiteral("Partition Manager: %1").arg(incompleteScanText(inventory));
    }
    const QString detail = warnings.isEmpty() ? QString() : QStringLiteral(": %1").arg(warnings);
    return QStringLiteral("Partition Manager: inventory FAILED -- no disks were returned%1")
        .arg(detail);
}

}  // namespace

QString PartitionManagerController::inventoryStatusMessage(const PartitionInventory& inventory) {
    if (inventory.isEmpty()) {
        return emptyInventoryStatusMessage(inventory);
    }
    if (inventory.layout_hash.isEmpty()) {
        return QStringLiteral("Partition Manager: inventory FAILED -- layout identity missing");
    }
    QStringList failed;
    for (const auto& disk : inventory.disks) {
        if (disk.partition_enumeration_failed) {
            failed.append(QString::number(disk.disk_number.value()));
        }
    }
    if (failed.isEmpty() && inventory.warnings.isEmpty()) {
        return QStringLiteral("Partition Manager: inventory ready");
    }
    if (!failed.isEmpty()) {
        return incompleteInventoryMessage(failed);
    }
    return QStringLiteral("Partition Manager: inventory PARTIAL -- %1")
        .arg(inventory.warnings.join(QStringLiteral("; ")));
}

void PartitionManagerController::refreshInventory() {
    if (interactionBlocked()) {
        Q_EMIT statusMessage(
            QStringLiteral("Partition Manager: wait for the active operation before refreshing"),
            sak::kTimerStatusDefaultMs);
        return;
    }
    startInventoryScan(InventoryScanPurpose::Refresh);
}

bool PartitionManagerController::refreshInventoryWithAdministratorRights() {
    if (interactionBlocked()) {
        Q_EMIT statusMessage(
            QStringLiteral("Partition Manager: wait for the active operation before refreshing"),
            sak::kTimerStatusDefaultMs);
        return false;
    }
    startInventoryScan(InventoryScanPurpose::Refresh, true);
    return true;
}

bool PartitionManagerController::queueOperation(PartitionOperationType type,
                                                const PartitionTarget& target,
                                                const QJsonObject& payload) {
    return queueOperations(
        {PartitionOperationRequest{.type = type, .target = target, .payload = payload}});
}

bool PartitionManagerController::queueOperations(
    const QVector<PartitionOperationRequest>& requests) {
    if (rejectQueueMutationIfBusy()) {
        return false;
    }
    if (requests.isEmpty()) {
        Q_EMIT statusMessage(QStringLiteral("No partition operations were supplied"),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    setState(PartitionManagerState::PlanningOperation);
    OperationPreview batch;
    batch.before_layout_hash = m_inventory.layout_hash;
    PartitionInventory projected_inventory = m_inventory;
    for (const auto& request : requests) {
        auto operation =
            PartitionOperationPlanner::makeOperation(request.type, request.target, request.payload);
        bindDiskIdentity(m_inventory, &operation);
        bindRawPayloadTargetIdentity(m_inventory, &operation);
        bindBackupVolumeIdentity(&operation);
        bindResizeFileSystem(m_inventory, &operation);
        auto preview = m_planner.previewOperation(projected_inventory, operation);
        appendQueuedBackupBlocker(m_inventory, operation, &preview);
        batch.operations.append(preview.operations);
        batch.blockers.append(preview.blockers);
        batch.warnings.append(preview.warnings);
        if (!preview.canApply() || preview.operations.isEmpty() ||
            !projectQueuedOperation(&projected_inventory, preview.operations.constLast())) {
            setState(stableState());
            // What the checks said, which is what the person has to act on. A projection that
            // fails with no blocker of its own still gets a reason.
            const QStringList reasons =
                batch.blockers.isEmpty()
                    ? QStringList{QStringLiteral("The operation does not fit the disk layout left "
                                                 "by the operations queued before it")}
                    : batch.blockers;
            Q_EMIT statusMessage(QStringLiteral("Not added to the queue: %1")
                                     .arg(reasons.join(QStringLiteral("; "))),
                                 sak::kTimerStatusLongMs);
            Q_EMIT queueRefused(reasons);
            return false;
        }
    }
    if (!m_queue.addPreview(batch)) {
        setState(stableState());
        Q_EMIT statusMessage(QStringLiteral("Partition queue capacity reached; operation refused"),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    setState(PartitionManagerState::QueueDirty);
    emitQueueChanged();
    const QString msg = batch.canApply()
                            ? QStringLiteral("Partition operation queued")
                            : QStringLiteral("Partition operation queued with blockers");
    Q_EMIT statusMessage(msg, sak::kTimerStatusDefaultMs);
    return true;
}

void PartitionManagerController::undo() {
    if (rejectQueueMutationIfBusy()) {
        return;
    }
    if (m_queue.undo()) {
        emitQueueChanged();
        setState(stableState());
    }
}

void PartitionManagerController::redo() {
    if (rejectQueueMutationIfBusy()) {
        return;
    }
    if (m_queue.redo()) {
        emitQueueChanged();
        setState(PartitionManagerState::QueueDirty);
    }
}

void PartitionManagerController::discardQueue() {
    if (rejectQueueMutationIfBusy()) {
        return;
    }
    m_queue.discard();
    emitQueueChanged();
    setState(stableState());
}

bool PartitionManagerController::applyQueue(const PartitionQueueReviewToken& reviewed,
                                            bool dry_run,
                                            bool use_elevation) {
    if (interactionBlocked()) {
        Q_EMIT statusMessage(QStringLiteral("Partition operation already running"),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    if (m_queue.isEmpty()) {
        Q_EMIT statusMessage(QStringLiteral("Partition queue is empty"),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    if (!reviewTokenMatches(reviewed)) {
        Q_EMIT statusMessage(QStringLiteral("Partition queue changed since review; review again"),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    m_pending_apply_request = PendingApplyRequest{.dry_run = dry_run,
                                                  .use_elevation = use_elevation,
                                                  .reviewed = reviewed};
    // This scan is the job's one prompt, if it needs one: a press of Apply is what asks for it, the
    // helper it starts does the writing, and what it reads is what the writing is checked against.
    startInventoryScan(InventoryScanPurpose::ApplyPreflight, use_elevation && !dry_run);
    return true;
}

bool PartitionManagerController::runReadOnlyOperation(PartitionOperationType type,
                                                      const PartitionTarget& target,
                                                      const QJsonObject& payload) {
    if (interactionBlocked()) {
        Q_EMIT statusMessage(QStringLiteral("Wait for the active operation before starting a "
                                            "read-only check"),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    auto operation = PartitionOperationPlanner::makeOperation(type, target, payload);
    if (operation.risk != OperationRisk::ReadOnly) {
        // Fail closed: the immediate path exists only for scans. A mutating operation must go
        // through the queue, its review dialog and the Apply preflight.
        logError("Partition Manager refused to run '{}' immediately: it is not read-only",
                 toDisplayString(type).toStdString());
        Q_EMIT statusMessage(QStringLiteral("%1 changes the disk and must be queued and applied")
                                 .arg(toDisplayString(type)),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    bindDiskIdentity(m_inventory, &operation);
    const auto preview = m_planner.previewOperation(m_inventory, operation);
    if (!preview.canApply() || preview.operations.isEmpty()) {
        Q_EMIT statusMessage(QStringLiteral("%1 blocked: %2")
                                 .arg(toDisplayString(type),
                                      preview.blockers.join(QStringLiteral("; "))),
                             sak::kTimerStatusDefaultMs);
        return false;
    }
    m_apply_before_inventory = m_inventory;
    startApplyExecution(preview.operations,
                        PendingApplyRequest{.dry_run = false,
                                            .use_elevation = true,
                                            .reviewed = {},
                                            .read_only_immediate = true});
    return true;
}

bool PartitionManagerController::rejectQueueMutationIfBusy() {
    if (!interactionBlocked()) {
        return false;
    }
    Q_EMIT statusMessage(QStringLiteral("Wait for the active inventory scan or operation before "
                                        "changing the partition queue"),
                         sak::kTimerStatusDefaultMs);
    return true;
}

PartitionManagerState PartitionManagerController::stableState() const {
    if (m_inventory.isEmpty()) {
        return PartitionManagerState::Failed;
    }
    if (!m_queue.isEmpty()) {
        return PartitionManagerState::QueueDirty;
    }
    return inventoryReadyState(m_inventory);
}

bool PartitionManagerController::reviewTokenMatches(
    const PartitionQueueReviewToken& reviewed) const {
    return reviewed.revision == m_queue.revision() &&
           reviewed.fingerprint == m_queue.fingerprint() &&
           reviewed.layout_hash == m_queue.baseLayoutHash();
}

void PartitionManagerController::bindDiskIdentity(const PartitionInventory& inventory,
                                                  PartitionOperation* operation) {
    const auto* disk = PartitionSafetyValidator::findDisk(inventory, operation->target.disk_number);
    if (disk == nullptr) {
        return;
    }
    operation->target.disk_unique_id = disk->unique_id.trimmed();
    operation->target.disk_serial_number = disk->serial_number.trimmed();
    operation->target.disk_size_bytes = disk->size_bytes;
}

void PartitionManagerController::bindRawPayloadTargetIdentity(const PartitionInventory& inventory,
                                                              PartitionOperation* operation) {
    const QString target_path =
        operation->payload.value(QStringLiteral("target_path")).toString().trimmed();
    const auto disk_number = rawDevicePhysicalDriveNumber(target_path);
    if (!disk_number) {
        return;
    }
    const auto* disk = PartitionSafetyValidator::findDisk(inventory, DiskNumber{*disk_number});
    if (disk == nullptr) {
        return;
    }
    operation->payload[QStringLiteral("target_disk_unique_id")] = disk->unique_id.trimmed();
    operation->payload[QStringLiteral("target_disk_serial_number")] = disk->serial_number.trimmed();
    operation->payload[QStringLiteral("target_disk_size_bytes")] =
        QString::number(disk->size_bytes);
}

void PartitionManagerController::bindBackupVolumeIdentity(PartitionOperation* operation) {
    const QString backup_directory =
        operation->payload.value(QStringLiteral("backup_directory")).toString().trimmed();
    if (backup_directory.isEmpty()) {
        return;
    }
    const auto identity = resolvePartitionPathVolumeIdentity(backup_directory);
    operation->payload[QStringLiteral("backup_volume_guid")] = identity.volume_guid;
    operation->payload[QStringLiteral("backup_volume_identity_error")] = identity.error;
}

QString PartitionManagerController::freshDiskIdentityBlocker(const PartitionInventory& inventory,
                                                             const PartitionOperation& operation) {
    if (operation.target.disk_unique_id.isEmpty()) {
        return QStringLiteral("Target disk has no stable Get-Disk UniqueId");
    }
    const auto* disk = PartitionSafetyValidator::findDisk(inventory, operation.target.disk_number);
    if (disk == nullptr || disk->unique_id.trimmed() != operation.target.disk_unique_id ||
        disk->serial_number.trimmed() != operation.target.disk_serial_number ||
        disk->size_bytes != operation.target.disk_size_bytes) {
        return QStringLiteral("Target disk identity changed since the operation was queued");
    }
    return {};
}

QString PartitionManagerController::freshBackupIdentityBlocker(
    const PartitionOperation& operation) {
    const QString backup_directory =
        operation.payload.value(QStringLiteral("backup_directory")).toString().trimmed();
    if (backup_directory.isEmpty()) {
        return {};
    }
    const auto current_backup = resolvePartitionPathVolumeIdentity(backup_directory);
    const QString reviewed_backup =
        operation.payload.value(QStringLiteral("backup_volume_guid")).toString();
    if (!current_backup.valid() || reviewed_backup.isEmpty() ||
        current_backup.volume_guid != reviewed_backup) {
        return QStringLiteral("Backup directory volume identity changed or could not be resolved");
    }
    return {};
}

QString PartitionManagerController::freshRawPayloadTargetIdentityBlocker(
    const PartitionInventory& inventory, const PartitionOperation& operation) {
    const QString target_path =
        operation.payload.value(QStringLiteral("target_path")).toString().trimmed();
    const auto disk_number = rawDevicePhysicalDriveNumber(target_path);
    if (!disk_number) {
        return {};
    }
    const QString unique_id =
        operation.payload.value(QStringLiteral("target_disk_unique_id")).toString().trimmed();
    const QString serial =
        operation.payload.value(QStringLiteral("target_disk_serial_number")).toString().trimmed();
    const uint64_t size =
        operation.payload.value(QStringLiteral("target_disk_size_bytes")).toString().toULongLong();
    const auto* disk = PartitionSafetyValidator::findDisk(inventory, DiskNumber{*disk_number});
    if (unique_id.isEmpty() || size == 0 || disk == nullptr ||
        disk->unique_id.trimmed() != unique_id || disk->serial_number.trimmed() != serial ||
        disk->size_bytes != size) {
        return QStringLiteral("Raw payload target disk identity changed or is unavailable");
    }
    return {};
}

bool PartitionManagerController::projectQueuedOperation(PartitionInventory* inventory,
                                                        const PartitionOperation& operation) {
    auto disk_it = std::ranges::find_if(inventory->disks, [&operation](const auto& disk) {
        return disk.disk_number == operation.target.disk_number;
    });
    if (disk_it == inventory->disks.end()) {
        return false;
    }
    if (operation.type == PartitionOperationType::InitializeDisk) {
        disk_it->partition_style =
            operation.payload.value(QStringLiteral("target_style")).toString();
        return true;
    }
    if (operation.type == PartitionOperationType::DeleteAllPartitions) {
        if (disk_it->size_bytes <= kProjectedPartitionAlignmentBytes) {
            return false;
        }
        disk_it->partitions.clear();
        disk_it->unallocated_regions = {
            {.disk_number = disk_it->disk_number,
             .offset_bytes = kProjectedPartitionAlignmentBytes,
             .size_bytes = disk_it->size_bytes - kProjectedPartitionAlignmentBytes}};
        return true;
    }
    if (operation.type != PartitionOperationType::Create) {
        return true;
    }
    return projectCreateOperation(&(*disk_it), operation);
}

bool PartitionManagerController::inventoryIsAuthoritative(const PartitionInventory& inventory) {
    return !inventory.isEmpty() && !inventory.hasPartitionEnumerationFailure() &&
           inventory.warnings.isEmpty() && !inventory.layout_hash.isEmpty();
}

QString PartitionManagerController::inventoryFailureMessage(const PartitionInventory& inventory) {
    if (inventory.isEmpty() && inventory.scan_did_not_finish) {
        return incompleteScanText(inventory);
    }
    if (inventory.isEmpty()) {
        return inventory.warnings.isEmpty() ? QStringLiteral("inventory returned no disks")
                                            : inventory.warnings.join(QStringLiteral("; "));
    }
    if (inventory.hasPartitionEnumerationFailure()) {
        return QStringLiteral("partition enumeration was incomplete");
    }
    if (!inventory.warnings.isEmpty()) {
        return inventory.warnings.join(QStringLiteral("; "));
    }
    if (inventory.layout_hash.isEmpty()) {
        return QStringLiteral("inventory returned no layout identity");
    }
    return {};
}

bool PartitionManagerController::revalidateQueuedOperations(
    const PartitionInventory& inventory, QVector<PartitionOperation>* operations) {
    operations->clear();
    PartitionInventory projected_inventory = inventory;
    bool allowed = true;
    for (auto operation : m_queue.operations()) {
        operation.blockers.clear();
        operation.warnings.clear();
        if (const QString blocker = freshDiskIdentityBlocker(inventory, operation);
            !blocker.isEmpty()) {
            operation.blockers.append(blocker);
        }
        if (const QString blocker = freshBackupIdentityBlocker(operation); !blocker.isEmpty()) {
            operation.blockers.append(blocker);
        }
        if (const QString blocker = freshRawPayloadTargetIdentityBlocker(inventory, operation);
            !blocker.isEmpty()) {
            operation.blockers.append(blocker);
        }
        // Device identity comes from the real scan above. Layout-dependent validation must
        // instead include the earlier queued changes, exactly as it did during queue admission.
        const auto preview = m_planner.previewOperation(projected_inventory, operation);
        const bool projection_valid = preview.canApply() && !preview.operations.isEmpty() &&
                                      projectQueuedOperation(&projected_inventory,
                                                             preview.operations.constLast());
        allowed = allowed && projection_valid;
        operations->append(preview.operations);
    }
    if (!m_queue.replaceOperations(*operations)) {
        return false;
    }
    return allowed && m_queue.canApply(inventory.layout_hash);
}

void PartitionManagerController::startInventoryScan(InventoryScanPurpose purpose,
                                                    bool with_elevation) {
    auto cancel_requested = std::make_shared<std::atomic_bool>(false);
    auto* watcher = new QFutureWatcher<StorageInventoryScanResult>(this);
    const auto scanner = with_elevation ? m_apply_inventory_scanner : m_inventory_scanner;
    m_inventory_cancel = cancel_requested;
    m_inventory_scan_purpose = purpose;
    m_inventory_watcher = watcher;
    connect(watcher,
            &QFutureWatcher<StorageInventoryScanResult>::finished,
            this,
            [this, watcher]() { finishInventoryScan(watcher); });
    // The scan's progress reaches this thread through the future, which the watcher owns: nothing
    // posts to this object from the scan's thread.
    connect(watcher,
            &QFutureWatcher<StorageInventoryScanResult>::progressValueChanged,
            this,
            [this, watcher](int disk) {
                if (watcher == m_inventory_watcher && disk > 0) {
                    Q_EMIT inventoryScanProgress(disk, watcher->progressMaximum());
                }
            });
    watcher->setFuture(QtConcurrent::run(
        [scanner, cancel_requested](QPromise<StorageInventoryScanResult>& promise) {
            const CancelCheck should_cancel = [cancel_requested]() {
                return cancel_requested->load();
            };
            const InventoryScanProgressCallback on_progress =
                [&promise](const InventoryScanProgress& progress) {
                    promise.setProgressRange(0, progress.disks);
                    promise.setProgressValue(progress.disk);
                };
            promise.addResult(scanner(should_cancel, on_progress));
        }));

    const auto next_state = purpose == InventoryScanPurpose::Refresh
                                ? PartitionManagerState::RefreshingInventory
                                : (purpose == InventoryScanPurpose::ApplyPreflight
                                       ? PartitionManagerState::PreflightRunning
                                       : PartitionManagerState::Verifying);
    setState(next_state);
    Q_EMIT progressUpdate(0, kPercentMax);
    Q_EMIT statusMessage(purpose == InventoryScanPurpose::Refresh
                             ? QStringLiteral("Partition Manager: refreshing storage inventory")
                             : (purpose == InventoryScanPurpose::ApplyPreflight
                                    ? QStringLiteral("Validating queued operations against fresh "
                                                     "storage inventory")
                                    : QStringLiteral("Verifying storage after partition apply")),
                         sak::kTimerStatusDefaultMs);
}

void PartitionManagerController::finishInventoryScan(
    QFutureWatcher<StorageInventoryScanResult>* watcher) {
    if (watcher == nullptr || watcher != m_inventory_watcher) {
        return;
    }
    auto scan_result = watcher->result();
    const auto purpose = m_inventory_scan_purpose;
    std::optional<PartitionManagerState> terminal_state;
    if (purpose == InventoryScanPurpose::Refresh) {
        terminal_state = finishRefresh(std::move(scan_result.inventory), scan_result.cancelled);
    } else if (purpose == InventoryScanPurpose::ApplyPreflight) {
        terminal_state = finishApplyPreflight(std::move(scan_result.inventory),
                                              scan_result.cancelled);
    } else if (purpose == InventoryScanPurpose::ApplyVerification &&
               retryVerificationScan(scan_result)) {
        // Verifying still: the next scan starts after the backoff.
    } else if (purpose == InventoryScanPurpose::ApplyVerification) {
        terminal_state = finishApplyVerification(std::move(scan_result.inventory),
                                                 scan_result.cancelled);
    }

    QObject::disconnect(watcher, nullptr, this, nullptr);
    m_inventory_watcher = nullptr;
    m_inventory_scan_purpose = InventoryScanPurpose::None;
    m_inventory_cancel.reset();
    watcher->deleteLater();
    if (terminal_state) {
        setState(*terminal_state);
    }
}

PartitionManagerState PartitionManagerController::finishRefresh(PartitionInventory inventory,
                                                                bool cancelled) {
    m_inventory = std::move(inventory);
    publishInventoryDiagnostics(m_inventory);
    if (!cancelled && inventoryIsAuthoritative(m_inventory)) {
        m_queue.setBaseLayoutHash(m_inventory.layout_hash);
    }
    Q_EMIT inventoryChanged(m_inventory);
    emitQueueChanged();
    Q_EMIT progressUpdate(kPercentMax, kPercentMax);
    Q_EMIT statusMessage(cancelled ? QStringLiteral("Storage inventory refresh canceled")
                                   : inventoryStatusMessage(m_inventory),
                         sak::kTimerStatusDefaultMs);
    return cancelled ? PartitionManagerState::Cancelled : stableState();
}

std::optional<PartitionManagerState> PartitionManagerController::finishApplyPreflight(
    PartitionInventory inventory, bool cancelled) {
    const auto request = m_pending_apply_request;
    m_pending_apply_request.reset();
    m_inventory = std::move(inventory);
    publishInventoryDiagnostics(m_inventory);
    if (cancelled || !request.has_value()) {
        Q_EMIT inventoryChanged(m_inventory);
        emitQueueChanged();
        // Refused or cancelled at the pre-run check: nothing ran, so the bar goes at once, as when
        // idle; ended at its maximum it read 100% (fix batch 5, F).
        Q_EMIT progressReset();
        Q_EMIT statusMessage(QStringLiteral("Partition apply preflight canceled"),
                             sak::kTimerStatusDefaultMs);
        return PartitionManagerState::Cancelled;
    }
    if (!inventoryIsAuthoritative(m_inventory)) {
        Q_EMIT inventoryChanged(m_inventory);
        emitQueueChanged();
        Q_EMIT progressReset();
        Q_EMIT statusMessage(QStringLiteral("Partition apply preflight failed: %1")
                                 .arg(inventoryFailureMessage(m_inventory)),
                             sak::kTimerStatusLongMs);
        Q_EMIT applyRefused({inventoryFailureMessage(m_inventory)});
        return PartitionManagerState::Failed;
    }
    if (!reviewTokenMatches(request->reviewed) ||
        m_queue.baseLayoutHash() != m_inventory.layout_hash) {
        Q_EMIT inventoryChanged(m_inventory);
        emitQueueChanged();
        Q_EMIT progressReset();
        Q_EMIT statusMessage(
            QStringLiteral("Storage changed since planning; refresh and re-review before applying"),
            sak::kTimerStatusDefaultMs);
        return PartitionManagerState::QueueDirty;
    }

    QVector<PartitionOperation> operations;
    if (!revalidateQueuedOperations(m_inventory, &operations)) {
        Q_EMIT inventoryChanged(m_inventory);
        emitQueueChanged();
        Q_EMIT progressReset();
        QStringList reasons;
        for (const auto& operation : m_queue.operations()) {
            reasons.append(operation.blockers);
        }
        reasons.removeDuplicates();
        Q_EMIT statusMessage(
            QStringLiteral("Not applied: %1").arg(reasons.join(QStringLiteral("; "))),
            sak::kTimerStatusLongMs);
        Q_EMIT applyRefused(reasons);
        return PartitionManagerState::QueueDirty;
    }
    m_apply_before_inventory = m_inventory;
    Q_EMIT inventoryChanged(m_inventory);
    emitQueueChanged();
    Q_EMIT progressUpdate(kPercentMax, kPercentMax);
    Q_EMIT statusMessage(QStringLiteral("Partition apply preflight complete"),
                         sak::kTimerStatusDefaultMs);
    startApplyExecution(operations, *request);
    return std::nullopt;
}

void PartitionManagerController::startApplyExecution(const QVector<PartitionOperation>& operations,
                                                     const PendingApplyRequest& request) {
    const bool use_elevation = request.use_elevation && !request.dry_run;
    auto cancel_requested = std::make_shared<std::atomic_bool>(false);
    auto executor = m_apply_executor_for_testing ? std::shared_ptr<PartitionExecutor>{}
                                                 : makeAsyncExecutor();
    if (executor) {
        connect(executor.get(),
                &PartitionExecutor::progressUpdated,
                this,
                [this](int percent, const QString& status) {
                    Q_EMIT progressUpdate(percent, kPercentMax);
                    Q_EMIT statusMessage(status, sak::kTimerStatusDefaultMs);
                });
        connect(executor.get(),
                &PartitionExecutor::logMessage,
                this,
                &PartitionManagerController::logOutput);
        connect(executor.get(),
                &PartitionExecutor::windowsPhaseStarted,
                this,
                [this](const WindowsContinuedPhase& phase) { setWindowsPhase(phase); });
        connect(executor.get(),
                &PartitionExecutor::windowsPhaseProgressed,
                this,
                [this](const WindowsContinuedPhase& phase) { setWindowsPhase(phase); });
        connect(executor.get(), &PartitionExecutor::windowsPhaseEnded, this, [this]() {
            setWindowsPhase(std::nullopt);
        });
    }

    auto* watcher = new QFutureWatcher<PartitionExecutionResult>(this);
    const auto test_executor = m_apply_executor_for_testing;
    m_apply_cancel = cancel_requested;
    m_apply_executor = executor;
    m_active_apply_request = request;
    m_apply_watcher = watcher;
    connect(watcher, &QFutureWatcher<PartitionExecutionResult>::finished, this, [this, watcher]() {
        finishApplyExecution(watcher);
    });
    watcher->setFuture(QtConcurrent::run(
        [executor, test_executor, operations, request, use_elevation, cancel_requested]() {
            const CancelCheck should_cancel = [cancel_requested]() {
                return cancel_requested->load();
            };
            return test_executor
                       ? test_executor(operations, request.dry_run, use_elevation, should_cancel)
                       : executor->execute(operations, request.dry_run, use_elevation);
        }));

    if (use_elevation) {
        setState(PartitionManagerState::AwaitingElevation);
    }
    if (!cancel_requested->load()) {
        setState(PartitionManagerState::Applying);
    }
}

void PartitionManagerController::finishApplyExecution(
    QFutureWatcher<PartitionExecutionResult>* watcher) {
    if (watcher == nullptr || watcher != m_apply_watcher || !m_active_apply_request) {
        return;
    }
    auto result = watcher->result();
    const auto request = *m_active_apply_request;
    result.dry_run = request.dry_run;
    // The executor ends every phase with its step, and the batch is over.
    if (m_windows_phase) {
        setWindowsPhase(std::nullopt);
    }

    if (request.dry_run || request.read_only_immediate) {
        const auto terminal_state = publishExecutionResult(std::move(result),
                                                           m_apply_before_inventory);
        QObject::disconnect(watcher, nullptr, this, nullptr);
        m_apply_watcher = nullptr;
        m_apply_cancel.reset();
        m_active_apply_request.reset();
        m_apply_executor.reset();
        watcher->deleteLater();
        setState(terminal_state);
        return;
    }
    m_pending_execution_result = std::move(result);
    m_verification_attempt = 0;
    m_verification_elevated = request.use_elevation;
    startInventoryScan(InventoryScanPurpose::ApplyVerification, request.use_elevation);
    QObject::disconnect(watcher, nullptr, this, nullptr);
    m_apply_watcher = nullptr;
    m_apply_cancel.reset();
    m_active_apply_request.reset();
    m_apply_executor.reset();
    watcher->deleteLater();
}

namespace {

// What an Apply says when no scan afterwards finished: the operation's own failure, if it failed,
// and that its result could not be verified.
QString unverifiedApplyMessage(const PartitionExecutionResult& result) {
    const QString unverified = QString::fromLatin1(kPartitionUnverifiedMessage);
    return result.success ? unverified : QStringLiteral("%1; %2").arg(result.message, unverified);
}

}  // namespace

// A verification scan that did not finish (Windows' storage service did not answer in time) is
// tried again, twice, after a growing wait; the Apply it follows has finished either way.
bool PartitionManagerController::retryVerificationScan(const StorageInventoryScanResult& scan) {
    if (scan.cancelled || !scan.inventory.scan_did_not_finish ||
        m_verification_attempt >= kPartitionVerificationRetries) {
        return false;
    }
    ++m_verification_attempt;
    const QString note = QStringLiteral(
                             "The disk scan after Apply did not finish (%1); scanning again (%2 of "
                             "%3)")
                             .arg(scan.inventory.warnings.join(QStringLiteral("; ")))
                             .arg(m_verification_attempt)
                             .arg(kPartitionVerificationRetries);
    logWarning("{}", note.toStdString());
    Q_EMIT logOutput(note);
    Q_EMIT statusMessage(note, sak::kTimerStatusDefaultMs);
    QTimer::singleShot(m_verification_backoff_ms * m_verification_attempt, this, [this]() {
        startInventoryScan(InventoryScanPurpose::ApplyVerification, m_verification_elevated);
    });
    return true;
}

PartitionManagerState PartitionManagerController::finishApplyVerification(
    PartitionInventory inventory, bool cancelled) {
    if (!m_pending_execution_result) {
        Q_EMIT progressUpdate(kPercentMax, kPercentMax);
        Q_EMIT statusMessage(QStringLiteral("Partition verification result was unavailable"),
                             sak::kTimerStatusDefaultMs);
        return PartitionManagerState::Failed;
    }
    auto result = std::move(*m_pending_execution_result);
    m_pending_execution_result.reset();
    publishInventoryDiagnostics(inventory);
    const bool verified = !cancelled && inventoryIsAuthoritative(inventory);
    if (!cancelled && inventory.scan_did_not_finish) {
        // Not a failure: the operation ran. Nothing can be queued against this inventory, which
        // has no disks, until a scan finishes (F26).
        result.message = unverifiedApplyMessage(result);
    } else if (!verified) {
        result.success = false;
        result.cancelled = result.cancelled || cancelled;
        const QString reason = cancelled ? QStringLiteral("verification scan canceled")
                                         : inventoryFailureMessage(inventory);
        const QString failure = QStringLiteral("Post-apply verification failed: %1").arg(reason);
        result.message = result.message.isEmpty()
                             ? failure
                             : QStringLiteral("%1; %2").arg(result.message, failure);
    }
    if (result.success) {
        m_queue.discard();
    }
    return publishExecutionResult(std::move(result), inventory);
}

PartitionManagerState PartitionManagerController::publishExecutionResult(
    PartitionExecutionResult result, const PartitionInventory& after_inventory) {
    m_inventory = after_inventory;
    const PartitionReportGenerator report_generator;
    result.report_text = report_generator.generateLogText(result);
    result.report_html =
        report_generator.generateHtml(m_apply_before_inventory, m_inventory, result);
    result.report_json =
        report_generator.generateJson(m_apply_before_inventory, m_inventory, result);
    Q_EMIT inventoryChanged(m_inventory);
    emitQueueChanged();
    // Only a run that passed ends at 100%: one that failed or was canceled, before its first step
    // or after, goes at once, as the bar is when idle (fix batch 5, F).
    if (result.success) {
        Q_EMIT progressUpdate(kPercentMax, kPercentMax);
    } else {
        Q_EMIT progressReset();
    }
    // A check of several volumes says one sentence a line; the status bar shows one line.
    Q_EMIT statusMessage(result.message.isEmpty()
                             ? (result.success ? QStringLiteral("Partition operation complete")
                                               : QStringLiteral("Partition operation failed"))
                             : QString(result.message).replace(QLatin1Char('\n'), QLatin1Char(' ')),
                         sak::kTimerStatusDefaultMs);
    Q_EMIT executionFinished(result);
    return result.cancelled ? PartitionManagerState::Cancelled
                            : (result.success ? stableState() : PartitionManagerState::Failed);
}

void PartitionManagerController::publishInventoryDiagnostics(const PartitionInventory& inventory) {
    logInfo(
        "Partition Manager inventory scan returned {}, {}",
        countOf(inventory.disks.size(), QStringLiteral("disk"), QStringLiteral("disks"))
            .toStdString(),
        countOf(inventory.warnings.size(), QStringLiteral("warning"), QStringLiteral("warnings"))
            .toStdString());
    for (const auto& warning : inventory.warnings) {
        logWarning("Partition Manager inventory warning: {}", warning.toStdString());
        Q_EMIT logOutput(warning);
    }
}

void PartitionManagerController::cancel() {
    if (m_windows_phase && hasCancellableWork()) {
        Q_EMIT statusMessage(
            QStringLiteral("Not canceled: %1").arg(windowsContinuedPhaseNotice(*m_windows_phase)),
            sak::kTimerStatusLongMs);
        return;
    }
    if (!canCancel()) {
        Q_EMIT statusMessage(QStringLiteral("No cancellable partition operation is running"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    requestCancellation();
}

void PartitionManagerController::cancelForExit() {
    if (!hasCancellableWork()) {
        return;
    }
    requestCancellation();
}

void PartitionManagerController::requestCancellation() {
    requestWatcherCancellation(m_inventory_watcher, m_inventory_cancel);
    const bool apply_cancelled = requestWatcherCancellation(m_apply_watcher, m_apply_cancel);
    requestWatcherCancellation(m_file_system_check_watcher, m_file_system_check_cancel);
    if (apply_cancelled && m_apply_executor) {
        m_apply_executor->cancel();
    }
    Q_EMIT statusMessage(QStringLiteral("Partition operation or scan cancellation requested"),
                         sak::kTimerStatusDefaultMs);
}

void PartitionManagerController::runReadOnlyFileSystemCheck(const QString& file_system,
                                                            const QString& target_path) {
    if (interactionBlocked()) {
        Q_EMIT statusMessage(QStringLiteral("Wait for the active operation before starting a "
                                            "filesystem check"),
                             sak::kTimerStatusDefaultMs);
        return;
    }

    const QString manifest_path = runtimeFilesystemManifestPath();
    const QString tools_root = QFileInfo(manifest_path).absolutePath();
    PartitionFileSystemReadOnlyCheckRequest request{.manifest_path = manifest_path,
                                                    .tools_root = tools_root,
                                                    .file_system = file_system,
                                                    .target_path = target_path,
                                                    .timeout_ms = 0,
                                                    .helper_operation = std::nullopt,
                                                    .helper_blockers = {}};
    if (const auto* partition = rawPathPartition(m_inventory, target_path); partition != nullptr) {
        auto operation = PartitionOperationPlanner::makeOperation(
            PartitionOperationType::CheckFileSystem,
            partitionIdentityTarget(*partition),
            QJsonObject{{QStringLiteral("non_native_file_system_tool"), true},
                        {QStringLiteral("read_only_check"), true},
                        {QStringLiteral("file_system"), file_system},
                        {QStringLiteral("target_path"), target_path}});
        bindDiskIdentity(m_inventory, &operation);
        request.helper_blockers = m_planner.previewOperation(m_inventory, operation).blockers;
        request.helper_operation = operation;
    }
    auto cancel_requested = std::make_shared<std::atomic_bool>(false);
    auto* watcher = new QFutureWatcher<PartitionFileSystemToolRunResult>(this);
    const auto runner = m_file_system_check_runner;
    m_file_system_check_cancel = cancel_requested;
    m_file_system_check_watcher = watcher;
    connect(watcher,
            &QFutureWatcher<PartitionFileSystemToolRunResult>::finished,
            this,
            [this, watcher, file_system] {
                auto result = watcher->result();
                if (m_file_system_check_watcher != watcher) {
                    return;
                }
                result.file_system = file_system;
                for (const QString& said : {result.std_out.trimmed(), result.std_err.trimmed()}) {
                    if (!said.isEmpty()) {
                        Q_EMIT logOutput(said);
                    }
                }
                Q_EMIT statusMessage(readOnlyCheckStatus(result),
                                     result.problem.isEmpty() ? sak::kTimerStatusDefaultMs
                                                              : sak::kTimerStatusLongMs);
                Q_EMIT fileSystemCheckFinished(result);
                const auto terminal_state = stableState();
                QObject::disconnect(watcher, nullptr, this, nullptr);
                m_file_system_check_watcher = nullptr;
                m_file_system_check_cancel.reset();
                watcher->deleteLater();
                setState(terminal_state);
            });
    watcher->setFuture(QtConcurrent::run([request, runner, cancel_requested]() {
        const CancelCheck should_cancel = [cancel_requested]() {
            return cancel_requested->load();
        };
        return runner(request, should_cancel);
    }));
    setState(PartitionManagerState::PreflightRunning);
    Q_EMIT statusMessage(QStringLiteral("Running read-only %1 filesystem check").arg(file_system),
                         0);
}

PartitionFileSystemToolRunResult PartitionManagerController::runReadOnlyCheckThroughHelper(
    const PartitionFileSystemReadOnlyCheckRequest& request,
    const std::function<PartitionExecutionResult(const PartitionOperation&)>& execute) {
    PartitionFileSystemToolRunResult result;
    const auto command = PartitionFileSystemToolRunner::buildReadOnlyCheckCommand(
        request.file_system, request.target_path);
    result.tool_id = command.tool_id;
    result.arguments = command.arguments;
    result.blockers = command.ok() ? request.helper_blockers : command.blockers;
    if (!result.blockers.isEmpty() || !request.helper_operation) {
        if (result.blockers.isEmpty()) {
            result.blockers.append(
                QStringLiteral("The partition to check is not in the current scan. "
                               "Scan Disks again, then check it."));
        }
        result.blocked = true;
        return result;
    }
    const PartitionExecutionResult run = execute(*request.helper_operation);
    result.success = run.success;
    result.cancelled = run.cancelled;
    result.timed_out = run.timed_out;
    result.exit_code = run.success ? 0 : -1;
    const PartitionExecutionStep step = run.steps.isEmpty() ? PartitionExecutionStep{}
                                                            : run.steps.first();
    result.std_out = step.stdout_text;
    result.std_err = step.stderr_text;
    if (!run.success && !run.cancelled) {
        result.problem = !step.error_message.isEmpty() ? step.error_message : run.message;
    }
    return result;
}

#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
void PartitionManagerController::setTestInventory(const PartitionInventory& inventory) {
    m_inventory = inventory;
    m_queue.setBaseLayoutHash(m_inventory.layout_hash);
    Q_EMIT inventoryChanged(m_inventory);
    emitQueueChanged();
}

void PartitionManagerController::setTestState(PartitionManagerState state) {
    setState(state);
}

namespace {

PartitionManagerController::InventoryScannerWithProgress withoutProgress(
    PartitionManagerController::InventoryScanner scanner) {
    return [scanner = std::move(scanner)](const CancelCheck& should_cancel,
                                          const InventoryScanProgressCallback&) {
        return scanner(should_cancel);
    };
}

}  // namespace

void PartitionManagerController::setInventoryScannerForTesting(InventoryScanner scanner) {
    if (!interactionBlocked() && scanner) {
        m_inventory_scanner = withoutProgress(scanner);
        m_apply_inventory_scanner = withoutProgress(std::move(scanner));
    }
}

void PartitionManagerController::setInventoryScannerWithProgressForTesting(
    InventoryScannerWithProgress scanner) {
    if (!interactionBlocked() && scanner) {
        m_inventory_scanner = std::move(scanner);
    }
}

void PartitionManagerController::setApplyInventoryScannerForTesting(InventoryScanner scanner) {
    if (!interactionBlocked() && scanner) {
        m_apply_inventory_scanner = withoutProgress(std::move(scanner));
    }
}

void PartitionManagerController::setApplyExecutorForTesting(ApplyExecutor executor) {
    if (!interactionBlocked()) {
        m_apply_executor_for_testing = std::move(executor);
    }
}

void PartitionManagerController::setVerificationBackoffForTesting(int backoff_ms) {
    m_verification_backoff_ms = backoff_ms;
}

void PartitionManagerController::setFileSystemCheckRunnerForTesting(FileSystemCheckRunner runner) {
    if (!interactionBlocked() && runner) {
        m_file_system_check_runner = std::move(runner);
    }
}

void PartitionManagerController::reportWindowsPhaseForTesting(
    const std::optional<WindowsContinuedPhase>& phase) {
    setWindowsPhase(phase);
}
#endif

void PartitionManagerController::setState(PartitionManagerState state) {
    if (m_state == state) {
        return;
    }
    m_state = state;
    Q_EMIT stateChanged(state);
}

void PartitionManagerController::emitQueueChanged() {
    Q_EMIT queueChanged(m_queue.operations());
}

}  // namespace sak
