// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_manager_panel.h
/// @brief Modern disk and partition manager panel.

#pragma once

#include "sak/partition_manager_controller.h"

#include <QColor>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <memory>
#include <optional>

class QLabel;
class QListWidget;
class QMenu;
class QAbstractButton;
class QHBoxLayout;
class QToolButton;
class QVBoxLayout;
class QTableWidget;
class QTextEdit;
class QPoint;

class QFileInfo;

namespace sak {

namespace ui {
class ViewEmptyState;
}  // namespace ui

class LogToggleSwitch;

class PartitionManagerPanel : public QWidget {
    Q_OBJECT

public:
    explicit PartitionManagerPanel(QWidget* parent = nullptr);
    ~PartitionManagerPanel() override = default;

    [[nodiscard]] LogToggleSwitch* logToggle() const { return m_log_toggle; }

#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
    void setTestInventoryForReview(const PartitionInventory& inventory);
    void queueTestOperationForReview(PartitionOperationType type, const PartitionTarget& target);
    void queueTestOperationForReview(PartitionOperationType type,
                                     const PartitionTarget& target,
                                     const QString& expected_layout_hash);
    [[nodiscard]] QVector<PartitionOperation> testQueuedOperationsForReview() const;
    [[nodiscard]] bool queueQuickPartitionOperationsForTest(const PartitionDiskInfo& disk,
                                                            const QJsonObject& options,
                                                            const QString& expected_layout_hash);
    [[nodiscard]] bool showApplyReviewDialogForTest();
    // Puts the controller into a running-operation state so a test can assert that the
    // wizard entry points refuse to mutate the queue an executor is consuming.
    void setTestApplyStateForReview(PartitionManagerState state);
    // Replaces the executor so a test can observe what a run-now scan executes without
    // launching the elevated helper.
    void setTestApplyExecutorForReview(PartitionManagerController::ApplyExecutor executor);
    // Replaces the scan made with administrator rights (the helper's, in a standard session).
    void setTestElevatedInventoryScannerForReview(
        PartitionManagerController::InventoryScanner scanner);
    void setTestInventoryScannerWithProgressForReview(
        PartitionManagerController::InventoryScannerWithProgress scanner);
    // Reports a Windows-continued phase for the running apply, as its executor would.
    void reportTestWindowsPhaseForReview(const std::optional<WindowsContinuedPhase>& phase);
    // Runs Check Non-Windows File System's read-only tool check through @p runner instead of the
    // bundled tools, as the panel starts it once the check is chosen.
    void runTestReadOnlyFileSystemCheckForReview(
        PartitionManagerController::FileSystemCheckRunner runner,
        const QString& file_system,
        const QString& target_path);
#endif

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    /// The operation ended without running to its end (refused, failed or cancelled): the
    /// status bar hides its progress bar at once, as when idle (MainWindow::resetProgress).
    void progressReset();
    void logOutput(const QString& message);
    void openBenchmarkRequested();
    void openImageFlasherRequested();

private Q_SLOTS:
    void refreshInventory();
    void applyQueue();
    void cancelApply();
    void dryRunQueue();
    void discardQueue();
    void undoQueue();
    void redoQueue();
    void onTableSelectionChanged();
    void onCreatePartition();
    void onDeletePartition();
    void onFormatPartition();
    void onSetDriveLetter();
    void onSetPartitionLabel();
    void onCheckFileSystem();
    void onInspectNonNativeFileSystem();
    void onBrowseNonNativeFileSystem();
    void onCheckNonNativeFileSystem();
    void onApfsContainerAction();
    void onSurfaceTest();
    void onSpaceAnalyzer();
    void onSetPartitionHidden();
    void onSetPartitionActive();
    void onSetPartitionTypeId();
    void onManageBitLocker();
    void onOpenOptimizeDrives();
    void onSsdSecureErase();
    void onSanitizeDisk();
    void onOpenDiskBenchmark();
    void onOpenBootableMedia();
    void onInitializeDisk();
    void onDeleteAllPartitions();
    void onExploreSelected();
    void onShowProperties();
    void onResizePartition();
    void onAllocateFreeSpace();
    void onConvertPrimaryLogical();
    void onChangeVolumeSerialNumber();
    void onConvertDynamicDiskToBasic();
    void onExtendPartitionWizard();
    void onQuickPartition();
    void onMergePartitions();
    void onSplitPartition();
    void onConvertStyle();
    void onConvertFileSystem();
    void onChangeClusterSize();
    void onCloneDisk();
    void onCopyPartitionWizard();
    void onCreateImage();
    void onRestoreImage();
    void onDataRecovery();
    void onPartitionRecoveryWizard();
    void onMigrateOs();
    void onRepairBoot();
    void onOptimizeSsd();
    void onWipeSelected();
    void showPartitionContextMenu(const QPoint& position);
    void onExecutionFinished(const sak::PartitionExecutionResult& result);
    void onFileSystemCheckFinished(const sak::PartitionFileSystemToolRunResult& result);

private:
    void onChangeApfsVolumeLabel();
    /// SHA-256 the selected image before operator approval, with a cancellable progress dialog.
    /// Empty means failed or cancelled, and the caller must then queue NOTHING: the emitted
    /// restore script refuses an operation that carries no content fingerprint (M-B3-1 A).
    [[nodiscard]] QString pinRestoreImageDigest(const QString& path);
    /// Preflight file shape, self-disk placement, and capacity before approval. The following
    /// digest stage separately proves readability and pins content. False means this helper
    /// already showed the refusal.
    [[nodiscard]] bool restoreImageSelectionIsUsable(const QFileInfo& image_info,
                                                     const PartitionTarget& target);

    enum class TableRowKind {
        Disk,
        Partition,
        Unallocated,
    };

    // Per-action enablement gates for a Partition Manager action link. Each bool tags the
    // button with a property that updateSpecialTargetButtonState() (partition_manager_panel.cpp)
    // routes to the matching enablement check; at most one of the routed flags should be set.
    struct ActionLinkOptions {
        // Target kinds the action applies to (disk / partition / volume / unallocated).
        QStringList target_kinds;
        // Action requires the selected volume to have a mounted drive letter.
        bool requires_drive_letter{false};
        // Action applies only to a dynamic disk (Convert Dynamic Disk to Basic).
        bool requires_dynamic_disk{false};
        // Action applies only to Windows-native file systems (NTFS/exFAT/FAT32).
        bool windows_native_filesystem{false};
        // Action is the filesystem resize/move path (extra ext-resize support gating).
        bool resize_filesystem{false};
        // Action inspects read-only non-native metadata (no write).
        bool inspect_non_native_filesystem{false};
        // Action browses a read-only non-native (HFS+/APFS/ext) file system.
        bool browse_non_native_filesystem{false};
        // Action runs the non-native check/repair path (fsck-class tools).
        bool check_non_native_filesystem{false};
        // Action queues a certified APFS COW container operation (snapshot/resize).
        bool apfs_container_action{false};
        // Action is the unified "Change Label" verb (Windows-native volume label or a
        // certified APFS COW volume-label commit); enablement spans both paths.
        bool change_label{false};
    };

    struct ActionLinkSpec {
        QString text;
        QString icon_path;
        QString tooltip;
        void (PartitionManagerPanel::*slot)(){nullptr};
        ActionLinkOptions options;
    };

    void setupUi();
    void createRibbon(QVBoxLayout* root);
    QWidget* createActionsPane();
    void addActionsPaneTitle(QVBoxLayout* layout, QWidget* pane);
    void addActionSpecSection(QVBoxLayout* layout,
                              QWidget* pane,
                              const QString& title,
                              const QVector<ActionLinkSpec>& specs,
                              bool scroll_buttons = false);
    void addPendingOperationsSection(QVBoxLayout* layout, QWidget* pane);
    [[nodiscard]] ActionLinkSpec makeActionSpec(const QString& text,
                                                const QString& icon_path,
                                                const QString& tooltip,
                                                void (PartitionManagerPanel::*slot)(),
                                                const ActionLinkOptions& options) const;
    [[nodiscard]] QVector<ActionLinkSpec> wizardActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> partitionOperationActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> layoutOperationActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> filesystemOperationActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> nativeFilesystemActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> nonNativeFilesystemActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> maintenanceOperationActionSpecs() const;
    [[nodiscard]] QVector<ActionLinkSpec> advancedOperationActionSpecs() const;
    [[nodiscard]] QToolButton* createConfiguredActionLink(QWidget* parent,
                                                          const ActionLinkSpec& spec);
    QWidget* createWorkspace(QWidget* parent);
    QWidget* createDiskMapPane(QWidget* parent);
    /// The disk map's colour key, in the status bar's legend.
    void publishLegend();
    QToolButton* createRibbonButton(QWidget* parent,
                                    const QString& text,
                                    const QString& icon_path,
                                    const QString& tooltip);
    QToolButton* createActionLink(QWidget* parent,
                                  const QString& text,
                                  const QString& icon_path,
                                  const QString& tooltip);
    void addSidebarSection(QVBoxLayout* layout,
                           const QString& title,
                           const QVector<QToolButton*>& buttons,
                           bool scroll_buttons = false);
    void connectController();
    void connectControllerSignals();
    /// Apply's and the queue's refusals: a warning box with the reasons, and what happened in the
    /// status bar.
    void connectControllerRefusals();
    void rebuildTable(const PartitionInventory& inventory);
    void rebuildDiskMap(const PartitionInventory& inventory);
    void addDiskMapRow(QVBoxLayout* layout, const PartitionDiskInfo& disk);
    void addOrderedDiskMapSegments(QHBoxLayout* layout,
                                   const PartitionDiskInfo& disk,
                                   const std::optional<PartitionTarget>& selected);
    QWidget* createPartitionSegment(const PartitionDiskInfo& disk,
                                    const PartitionInfoEx& partition,
                                    const std::optional<PartitionTarget>& selected);
    QWidget* createUnallocatedSegment(const UnallocatedRegion& region,
                                      const std::optional<PartitionTarget>& selected);
    QWidget* createDiskTile(const PartitionDiskInfo& disk);
    void selectTargetInTable(const PartitionTarget& target);
    /// A click on the disk map: selects @p target in the table and gives the table the keyboard.
    void selectTargetFromMap(const PartitionTarget& target);
    /// Shift+F10 or the Menu key on the table: the current row's menu, at that row.
    void showCurrentRowContextMenu();
    /// @brief Health/operational/temperature/wear/error fragments shown in a disk row tooltip
    static QStringList diskStatusParts(const PartitionDiskInfo& disk);
    void addDiskRow(const PartitionDiskInfo& disk);
    void addDiskContentRows(const PartitionDiskInfo& disk);
    /// Manage BitLocker for the selected volume. A standard scan cannot read BitLocker, so the
    /// first open reads it with administrator rights and opens again when that scan is in.
    void manageBitLocker(bool may_read_with_administrator_rights);
    void reopenBitLockerAfterAdministratorRead();
    /// @return true when a read was started and the dialog opens when it is in.
    bool startBitLockerReadWithAdministratorRights(const PartitionTarget& target,
                                                   const PartitionVolumeInfo& volume);
    void addPartitionRow(const PartitionDiskInfo& disk, const PartitionInfoEx& partition);
    void addUnallocatedRow(const UnallocatedRegion& region);
    void attachDiskMapContextMenu(QWidget* widget, const PartitionTarget& target);
    void rebuildQueue(const QVector<PartitionOperation>& operations);
    void updateActionState();
    /// Shows, while a step is in a phase Windows finishes on its own, what that step is and that
    /// it cannot be stopped; hides the notice otherwise.
    void updateWindowsPhaseNotice();
    void updateRefreshButtonState();
    void updateDetails();
    // Runs a read-only scan of the selected target now, outside the Apply queue. True when the
    // run was started.
    bool runReadOnlyOperation(PartitionOperationType type);
    void queueOperation(PartitionOperationType type, const QJsonObject& payload = {});
    // Binds an explicit, already-confirmed target instead of re-reading the live selection, so a
    // mid-modal reselection cannot retarget a destructive operation confirmed against another row.
    void queueOperation(PartitionOperationType type,
                        const PartitionTarget& target,
                        const QJsonObject& payload = {});
    void queueOperation(PartitionOperationType type,
                        const PartitionTarget& target,
                        const QString& expected_layout_hash,
                        const QJsonObject& payload = {});
    [[nodiscard]] bool queueMutationBlockedByRunningOperation();
    [[nodiscard]] bool reviewedLayoutChanged(const QString& expected_layout_hash);
    bool queueUnallocatedFreeSpace(const PartitionTarget& target,
                                   const PartitionDiskInfo& disk,
                                   const QString& expected_layout_hash);
    bool queueAdjacentDonorFreeSpace(const PartitionTarget& target,
                                     const PartitionDiskInfo& disk,
                                     const PartitionInfoEx& partition,
                                     const QString& expected_layout_hash);
    [[nodiscard]] bool queueQuickPartitionOperations(const PartitionDiskInfo& disk,
                                                     const QJsonObject& options,
                                                     const QString& expected_layout_hash);
    void queueBitLockerUnlock(const PartitionTarget& target,
                              const QString& expected_layout_hash,
                              const QString& mount_point);
    [[nodiscard]] std::optional<PartitionQueueReviewToken> showApplyReviewDialog();
    void showSelectedTargetContextMenuAt(const QPoint& global_position);
    void addDiskContextMenuActions(QMenu& menu);
    void addDiskEraseContextMenuActions(QMenu& menu);
    void addPartitionContextMenuActions(QMenu& menu);
    void addPartitionLayoutContextMenuActions(QMenu& menu, const PartitionInfoEx* partition);
    void addPartitionFilesystemContextMenuActions(QMenu& menu, const PartitionInfoEx* partition);
    void addPartitionMaintenanceContextMenuActions(QMenu& menu, const PartitionInfoEx* partition);
    void addPartitionAdvancedContextMenuActions(QMenu& menu);
    void addUnallocatedContextMenuActions(QMenu& menu);

    [[nodiscard]] std::optional<PartitionTarget> selectedTarget() const;
    [[nodiscard]] const PartitionDiskInfo* selectedDisk() const;
    [[nodiscard]] const PartitionInfoEx* selectedPartition() const;
    [[nodiscard]] static QString flagsForPartition(const PartitionInfoEx& partition);
    [[nodiscard]] static QString rowKindName(TableRowKind kind);
    [[nodiscard]] static int usedPercent(const PartitionInfoEx& partition);
    [[nodiscard]] static uint64_t usedBytes(const PartitionInfoEx& partition);
    [[nodiscard]] static QString partitionLabel(const PartitionInfoEx& partition);
    [[nodiscard]] static QColor partitionColor(const PartitionDiskInfo& disk,
                                               const PartitionInfoEx& partition);
    [[nodiscard]] static QColor unallocatedColor();

    std::unique_ptr<PartitionManagerController> m_controller;
    // The volume Manage BitLocker is reading with administrator rights, until that scan is in.
    std::optional<PartitionTarget> m_bitlocker_read_target;
    QTableWidget* m_table{nullptr};
    QWidget* m_disk_map_container{nullptr};
    QListWidget* m_queue_list{nullptr};
    QTextEdit* m_details{nullptr};
    /// Says which step Windows is carrying out on its own, while one is; hidden otherwise.
    QLabel* m_windows_phase_label{nullptr};
    QAbstractButton* m_refresh_button{nullptr};
    QAbstractButton* m_apply_button{nullptr};
    QAbstractButton* m_cancel_button{nullptr};
    QAbstractButton* m_dry_run_button{nullptr};
    QAbstractButton* m_discard_button{nullptr};
    QAbstractButton* m_undo_button{nullptr};
    QAbstractButton* m_redo_button{nullptr};
    QVector<QAbstractButton*> m_target_buttons;
    LogToggleSwitch* m_log_toggle{nullptr};
    // Empty/loading overlay for m_table; parented to m_table, so m_table owns its lifetime.
    ui::ViewEmptyState* m_table_empty_state{nullptr};
    /// Scan Disks put its message over the table, and the scan has not come back yet.
    bool m_scan_overlay_shown{false};
    bool m_inventory_load_started{false};
    /// The run going now is Check File System of a drive that can be unplugged, so its result
    /// says to eject the drive in Windows before unplugging it.
    bool m_unplug_note_pending{false};
};

#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
/// Left edge and width of each segment of @p sizes across a before/after bar @p width wide.
[[nodiscard]] QVector<QPair<int, int>> partitionSegmentSpansForTest(const QVector<uint64_t>& sizes,
                                                                    int width);
/// The labels Copy Disk's Target bar shows, in order, for a copy of @p source onto a disk of
/// @p target_bytes, drawn @p bar_width wide in the application font.
[[nodiscard]] QStringList partitionCopyTargetLabelsForTest(const PartitionDiskInfo& source,
                                                           uint64_t target_bytes,
                                                           int bar_width);
/// Copy Disk's source and target bars as drawn @p width wide, and where each bar is drawn.
[[nodiscard]] QImage partitionCopyPreviewForTest(const PartitionDiskInfo& source,
                                                 uint64_t target_bytes,
                                                 int width,
                                                 QRect* source_bar,
                                                 QRect* target_bar);
/// Where Copy Disk's source bar is drawn in its preview @p preview_width wide.
[[nodiscard]] QRect partitionCopySourceBarForTest(int preview_width);
[[nodiscard]] QJsonObject partitionManagerAnalyzeSpaceForTest(const QString& root_path);
/// The names of @p rows (name, bytes) in the order the space analyzer's table shows them.
[[nodiscard]] QStringList partitionSpaceAnalyzerTableOrderForTest(
    const QVector<QPair<QString, uint64_t>>& rows);
/// Whether the space analyzer's table hides its Type column for rows of @p types.
[[nodiscard]] bool partitionSpaceAnalyzerTypeColumnHiddenForTest(const QStringList& types);
/// The Copy Partition wizard's target size: a size, or what a target with none takes.
[[nodiscard]] QString partitionCopyTargetSizeTextForTest(uint64_t target_size);
// Test seam for the Quick Partition size logic: exposes the pure size-derivation and validity
// helpers so the fail-closed handling of malformed custom sizes and the overflow-safe total can be
// unit tested without driving the full modal flow.
[[nodiscard]] QVector<uint64_t> partitionQuickSizesForOptionsForTest(const QJsonObject& options,
                                                                     uint64_t usable_bytes);
[[nodiscard]] bool partitionQuickSizesAreValidForTest(const QVector<uint64_t>& sizes,
                                                      uint64_t usable_bytes);
[[nodiscard]] QJsonArray partitionApplyPreviewSegmentsForTest(
    const PartitionDiskInfo& disk, QVector<PartitionOperation> operations);
[[nodiscard]] QJsonArray partitionConsumeFreeSpanForTest(uint64_t segment_offset,
                                                         uint64_t segment_bytes,
                                                         uint64_t consume_offset,
                                                         uint64_t consume_bytes);
[[nodiscard]] uint64_t partitionScaledBytesForTest(uint64_t bytes,
                                                   uint64_t multiplier,
                                                   uint64_t divisor);
[[nodiscard]] int partitionUsedPercentForTest(uint64_t used_bytes, uint64_t total_bytes);
[[nodiscard]] std::optional<PartitionOperationType> partitionApfsMutationTypeForTest(
    const QString& mode);
[[nodiscard]] QString partitionCustomRawCloneBlockerForTest(const PartitionInventory& inventory,
                                                            const QString& target_path,
                                                            uint64_t source_size_bytes);
[[nodiscard]] QString partitionCanonicalCloneTargetForTest(const QString& target_path);
[[nodiscard]] QString partitionStorageIdentityForTest(const QString& value);
void setPartitionStorageDeviceFixturesForTest(QJsonObject fixtures);
[[nodiscard]] QJsonObject partitionClusterBackupAvailabilityForTest(
    const QString& backup, const PartitionVolumeInfo& volume);
[[nodiscard]] QJsonObject partitionDestructiveBackupAvailabilityForTest(
    const QString& backup, const QVector<PartitionVolumeInfo>& protected_volumes);
[[nodiscard]] std::optional<bool> partitionImageSourceOnTargetDiskForTest(
    const PartitionInventory& inventory,
    const QString& source_path,
    const QString& storage_device,
    const QString& storage_root,
    uint32_t target_disk_number);
#endif

}  // namespace sak
