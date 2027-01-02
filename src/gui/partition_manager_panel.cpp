// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_manager_panel.cpp
/// @brief Partition Manager panel UI.

#include "sak/partition_manager_panel.h"

#include "sak/busy_feedback.h"
#include "sak/config_manager.h"
#include "sak/detachable_log_window.h"
#include "sak/field_height_policy.h"
#include "sak/file_hash.h"
#include "sak/file_recovery_engine.h"
#include "sak/layout_constants.h"
#include "sak/message_box_helpers.h"
#include "sak/panel_chrome.h"
#include "sak/partition_apfs_file_system_reader.h"
#include "sak/partition_apfs_writer.h"
#include "sak/partition_ext_file_system_reader.h"
#include "sak/partition_file_system_detector.h"
#include "sak/partition_file_system_registry.h"
#include "sak/partition_file_system_tool_manifest.h"
#include "sak/partition_file_system_tool_runner.h"
#include "sak/partition_hfs_file_system_reader.h"
#include "sak/partition_operation_planner.h"
#include "sak/partition_operation_requests.h"
#include "sak/partition_os_migration.h"
#include "sak/partition_raw_device_io.h"

#include <QProgressDialog>

#include <filesystem>
#include <stop_token>
#include <type_traits>
// sak::diskLooksSsd / diskLooksHdd -- the same judgment the validator blocks an SSD defrag on.
#include "sak/partition_safety_validator.h"
#include "sak/process_runner.h"
#include "sak/ribbon_tool_button.h"
#include "sak/rich_text_safety.h"
#include "sak/running_operations.h"
#include "sak/section_separator.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/volume_check_outcome.h"
#include "sak/widget_helpers.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardItemModel>
#include <QStorageInfo>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOption>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QtConcurrent>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QVariantMap>
#include <QVBoxLayout>
#include <QWizard>
#include <QWizardPage>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <utility>

#include <intrin.h>

namespace sak {

[[nodiscard]] std::optional<PartitionOperationType> apfsMutationTypeForMode(const QString& mode);

namespace {

// resizeColumnsToContents() sizes the last column to its contents as well, and the header only
// stretches it again at the next resize, so the partition table's header stopped at "Status" with
// white beside it (review 2, F30). Fit the columns, then let the last one take the rest again.
void fitColumnsAndStretchLast(QTableWidget* table) {
    table->resizeColumnsToContents();
    QHeaderView* header = table->horizontalHeader();
    header->setStretchLastSection(false);
    header->setStretchLastSection(true);
}

// "partition" for one, "partitions" for any other count: the file system name sits between the
// number and the noun, so countOf() cannot spell it.
QString partitionNoun(int count) {
    return count == 1 ? QObject::tr("partition") : QObject::tr("partitions");
}

QString filesCount(qint64 count) {
    return countOf(count, QObject::tr("file"), QObject::tr("files"));
}

QString foldersCount(qint64 count) {
    return countOf(count, QObject::tr("folder"), QObject::tr("folders"));
}

// The box's own words are its name, so a screen reader says what is being agreed to. The short
// version is kept as the description.
void nameConfirmationBox(QCheckBox* box, const QString& what) {
    box->setAccessibleName(box->text());
    box->setAccessibleDescription(what);
}


#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
thread_local QJsonObject g_partition_storage_device_fixtures;
#endif

[[nodiscard]] QString normalizedStorageIdentity(QString value);
[[nodiscard]] QString canonicalPartitionCopyTarget(const QString& target_path);
[[nodiscard]] std::optional<bool> imageSourceOnDisk(const PartitionInventory& inventory,
                                                    const QString& source_path,
                                                    const QString& storage_device,
                                                    const QString& storage_root,
                                                    uint32_t target_disk_number);

enum TableColumn {
    ColPartition = 0,
    ColFileSystem,
    ColCapacity,
    ColUsed,
    ColUnused,
    ColFlags,
    ColStatus,
    ColCount
};

enum PropertyColumn {
    PropertyColName = 0,
    PropertyColValue,
    PropertyColCount
};

enum SpaceAnalyzerColumn {
    SpaceAnalyzerColName = 0,
    SpaceAnalyzerColType,
    SpaceAnalyzerColSize,
    SpaceAnalyzerColPercent,
    SpaceAnalyzerColPath,
    SpaceAnalyzerColCount
};

enum FileRecoveryColumn {
    FileRecoveryColName = 0,
    FileRecoveryColFormat,
    FileRecoveryColSize,
    FileRecoveryColOffset,
    FileRecoveryColCount
};

constexpr int kDefaultCreateSizeMb = 1024;
constexpr int kMegabyteBytes = 1024 * 1024;
// Size-input ceiling derived from the single authoritative APFS container cap
// (kMaximumApfsGeneratedContainerBytes = 24 TiB) so the spinbox can never diverge
// from it. The actual operation is still bounded by the target disk/partition size.
constexpr int kMaxSizeInputMb =
    static_cast<int>(kMaximumApfsGeneratedContainerBytes / static_cast<uint64_t>(kMegabyteBytes));
constexpr int kMaxPartitionNumberInput = 256;
constexpr int kActionsPaneWidth = 304;
// The ribbon's icon size (UI standard section 7: 24 or 32); 30 matched no size.
constexpr int kRibbonIconSize = 32;
// Base ribbon cell; RibbonToolButton grows past it whenever the active style
// needs more room for the caption, so labels are never elided.
constexpr int kRibbonButtonWidth = 74;
constexpr int kRibbonButtonHeight = 72;
constexpr int kActionIconSize = 16;
constexpr int kActionLinkHeight = 22;
constexpr int kDiskIconSize = 34;
constexpr int kDiskTileWidth = 86;
constexpr int kDiskTileMinHeight = 86;
constexpr int kDiskMapMinHeight = 230;
constexpr int kDiskMapOuterMargin = 1;
constexpr int kDiskMapRowSpacing = 2;
constexpr int kDiskMapSegmentSpacing = 2;
constexpr int kDiskMapRowInnerMargin = 1;
constexpr int kDiskMapRowRadius = 8;
constexpr int kPendingQueueMinHeight = 64;
constexpr int kPartitionTableRowHeight = 30;
constexpr int kPartitionProgressMax = 100;
constexpr int kDiskMapStretchScale = 1000;
constexpr int kDiskMapMinSegmentStretch = 1;
constexpr int kPartitionSegmentMinWidth = 112;
constexpr int kPartitionSegmentMinHeight = kDiskTileMinHeight;
constexpr int kPartitionSegmentTrackHeight = 18;
constexpr int kPartitionSegmentRadius = 6;
constexpr int kPartitionSegmentFillLightness = 160;
constexpr int kPartitionSegmentTrackLightness = 118;
constexpr int kPartitionSegmentBorderDarkness = 130;
constexpr int kPartitionSegmentSelectedBorderWidth = 3;
constexpr int kPartitionSegmentLabelTopPad = 4;
constexpr int kTableDiskSeparatorWidth = 1;
constexpr int kWorkspaceInitialTableHeight = 320;
constexpr int kWorkspaceInitialMapHeight = 280;
constexpr int kOperationDialogMinWidth = 460;
constexpr int kApplyReviewDialogMinWidth = 620;
constexpr int kApplyReviewDialogMinHeight = 420;
constexpr int kApplyDiffPreviewMinHeight = 130;
constexpr int kApplyDiffPreviewRowHeight = 24;
constexpr int kApplyDiffPreviewTitleWidth = 58;
constexpr int kApplyDiffPreviewRowCount = 2;
constexpr int kHorizontalMarginCount = 2;
constexpr int kCenteringDivisor = 2;
constexpr int kOperationSizePreviewMinHeight = 82;
constexpr int kOperationSizePreviewRowHeight = 24;
constexpr int kOperationSizePreviewLabelWidth = 92;
constexpr int kSizePreviewNoInteractiveRow = -1;
constexpr int kSizePreviewCreateRow = 0;
constexpr int kSizePreviewTargetRow = 1;
constexpr int kSizePreviewHandleHalfWidth = 5;
constexpr int kSizePreviewHandleHitWidth = 12;
constexpr int kSizeHandleSingleStepMb = 1;
constexpr int kSizeHandlePageStepMb = 1024;
constexpr int kPropertiesDialogMinWidth = 560;
constexpr int kPropertiesDialogMinHeight = 420;
constexpr int kPropertiesColumnCount = PropertyColCount;
constexpr int kExtBrowserColumnCount = 6;
constexpr int kExtBrowserColumnName = 0;
constexpr int kExtBrowserColumnType = 1;
constexpr int kExtBrowserColumnSize = 2;
constexpr int kExtBrowserColumnInode = 3;
constexpr int kExtBrowserColumnLinkTarget = 4;
constexpr int kExtBrowserColumnPath = 5;
constexpr int kHfsBrowserColumnCount = 6;
constexpr int kHfsBrowserColumnName = 0;
constexpr int kHfsBrowserColumnType = 1;
constexpr int kHfsBrowserColumnSize = 2;
constexpr int kHfsBrowserColumnResourceSize = 3;
constexpr int kHfsBrowserColumnCatalogId = 4;
constexpr int kHfsBrowserColumnPath = 5;
constexpr qsizetype kHfsAttributeExportNameMaxChars = 180;
constexpr int kApfsBrowserColumnCount = 5;
constexpr int kApfsBrowserColumnName = 0;
constexpr int kApfsBrowserColumnType = 1;
constexpr int kApfsBrowserColumnSize = 2;
constexpr int kApfsBrowserColumnObjectId = 3;
constexpr int kApfsBrowserColumnPath = 4;
constexpr uint64_t kExtBrowserExtractMaxBytes = 512ULL * 1024ULL * 1024ULL;
constexpr int kNonNativeBrowserExportMaxEntries = 10'000;
constexpr uint64_t kNonNativeBrowserExportMaxTotalBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr int kBitLockerDialogMinWidth = 620;
constexpr int kBitLockerDialogMinHeight = 420;
constexpr int kOptimizeDialogMinWidth = 620;
constexpr int kOptimizeDialogMinHeight = 420;
constexpr int kSecureEraseDialogMinWidth = 640;
constexpr int kSecureEraseDialogMinHeight = 440;
constexpr int kSpaceAnalyzerColumnCount = SpaceAnalyzerColCount;
constexpr int kFileRecoveryColumnCount = FileRecoveryColCount;
constexpr int kClonePreviewMinHeight = 136;
constexpr int kClonePreviewRowHeight = 48;
constexpr int kClonePreviewLabelWidth = 82;
constexpr int kClonePreviewBarHeight = 22;
constexpr int kClonePreviewTitleGap = 8;
constexpr int kSpaceAnalyzerDialogMinWidth = 720;
constexpr int kSpaceAnalyzerDialogMinHeight = 520;
constexpr int kSpaceAnalyzerPathPreviewChars = 90;
constexpr int kSpaceAnalyzerMaxFileRows = 500;
constexpr int kSpaceAnalyzerPathRole = Qt::UserRole + 1;
constexpr int kSpaceAnalyzerTreeViewIndex = 0;
constexpr int kSpaceAnalyzerLargestFilesViewIndex = 1;
constexpr int kSpaceAnalyzerFileTypesViewIndex = 2;
constexpr int kSpaceAnalyzerOpenActionIndex = 0;
constexpr int kSpaceAnalyzerExploreActionIndex = 1;
constexpr int kSpaceAnalyzerCopyActionIndex = 2;
constexpr int kFileRecoveryDialogMinWidth = 620;
constexpr int kFileRecoveryDialogMinHeight = 420;

[[nodiscard]] std::optional<uint64_t> checkedPanelAdd(uint64_t left, uint64_t right) noexcept {
    if (right > std::numeric_limits<uint64_t>::max() - left) {
        return std::nullopt;
    }
    return left + right;
}

[[nodiscard]] uint64_t saturatingMultiplyDivide(uint64_t value,
                                                uint64_t multiplier,
                                                uint64_t divisor) noexcept {
    if (divisor == 0) {
        return std::numeric_limits<uint64_t>::max();
    }
    uint64_t high = 0;
    const uint64_t low = _umul128(value, multiplier, &high);
    if (high >= divisor) {
        return std::numeric_limits<uint64_t>::max();
    }
    constexpr int kHighestBit = std::numeric_limits<uint64_t>::digits - 1;
    uint64_t remainder = high;
    uint64_t quotient = 0;
    for (int bit = kHighestBit; bit >= 0; --bit) {
        // The precheck establishes remainder < divisor. Preserve the 65th carry bit when
        // doubling: divisors above 2^63 can require subtraction even if the wrapped low word
        // is smaller than divisor. Unsigned subtraction then gives the exact remainder.
        const bool carry = (remainder >> kHighestBit) != 0;
        remainder = (remainder << 1) | ((low >> bit) & uint64_t{1});
        if (carry || remainder >= divisor) {
            remainder -= divisor;
            quotient |= uint64_t{1} << bit;
        }
    }
    return quotient;
}

/// The narrowest a disk segment is drawn in a before/after bar, so a 2 or 3 GB partition on a
/// 256 GB disk is still seen (review 3: on testpc1 the 3 GB E: and 2 GB F: were not, and a queued
/// delete of F: did not show).
constexpr int kMinimumSegmentPixels = 24;
/// What a segment's label keeps clear of the segment's two edges.
constexpr int kSegmentLabelInsetPx = ui::kSpacingTight * 2;
/// The room around Copy Disk's "Copy of Disk N" beyond its own width: the inset, and a little air.
constexpr int kCopySegmentLabelRoomPx = kSegmentLabelInsetPx + (ui::kSpacingSmall * 2);
/// The line between two neighboring segments of a review bar.
constexpr int kSegmentDividerWidth = 1;

/// Each of @p sizes' share of @p width, none under its floor in @p floors.
QVector<double> flooredShares(const QVector<uint64_t>& sizes,
                              int width,
                              const QVector<int>& floors) {
    const uint64_t total = std::accumulate(sizes.cbegin(), sizes.cend(), uint64_t{0});
    QVector<double> widths;
    widths.reserve(sizes.size());
    for (qsizetype i = 0; i < sizes.size(); ++i) {
        const double share = total == 0
                                 ? 0.0
                                 : static_cast<double>(width) * static_cast<double>(sizes.at(i)) /
                                       static_cast<double>(total);
        widths.append(std::max<double>(share, floors.at(i)));
    }
    return widths;
}

/// Takes what @p widths have over @p width back from the ones above their floors, in proportion to
/// what each has over its floor.
void squeezeToWidth(QVector<double>* widths, int width, const QVector<int>& floors) {
    const double used = std::accumulate(widths->cbegin(), widths->cend(), 0.0);
    double spare = 0.0;
    for (qsizetype i = 0; i < widths->size(); ++i) {
        spare += std::max(0.0, widths->at(i) - floors.at(i));
    }
    const double excess = used - width;
    if (excess <= 0.0 || spare <= 0.0) {
        return;
    }
    for (qsizetype i = 0; i < widths->size(); ++i) {
        double& w = (*widths)[i];
        w -= excess * std::max(0.0, w - floors.at(i)) / spare;
    }
}

/// Left edge and width of each of @p sizes, in disk order, across a bar @p width wide: in
/// proportion to its bytes, but none narrower than its floor in @p min_px while the bar has room
/// for every floor; the width the small ones take comes from the large ones, in proportion to what
/// they have over their floors.
QVector<QPair<int, int>> segmentSpans(const QVector<uint64_t>& sizes,
                                      int width,
                                      const QVector<int>& min_px) {
    QVector<QPair<int, int>> spans;
    if (sizes.isEmpty() || width <= 0 || min_px.size() != sizes.size()) {
        return spans;
    }
    const int floors_total = std::accumulate(min_px.cbegin(), min_px.cend(), 0);
    const QVector<int> floors = floors_total <= width ? min_px : QVector<int>(sizes.size(), 1);
    QVector<double> widths = flooredShares(sizes, width, floors);
    squeezeToWidth(&widths, width, floors);
    double x = 0.0;
    for (const double w : widths) {
        const int left = static_cast<int>(std::lround(x));
        x += w;
        spans.append({left, std::max(1, static_cast<int>(std::lround(x)) - left)});
    }
    return spans;
}

/// segmentSpans for segments drawn on a bar that stands for @p total_bytes: what the segments do
/// not cover (a disk's tail past its last region) keeps its share of the bar, undrawn.
QVector<QPair<int, int>> segmentSpansOver(QVector<uint64_t> sizes,
                                          uint64_t total_bytes,
                                          int width,
                                          QVector<int> min_px) {
    const uint64_t covered = std::accumulate(sizes.cbegin(), sizes.cend(), uint64_t{0});
    // A remainder under a hundredth of the disk (partition-table space, alignment) is not given a
    // place of its own, which the minimum width would make 24 px of nothing.
    constexpr uint64_t kVisibleRemainderDivisor = 100;
    const bool padded = total_bytes > covered &&
                        (total_bytes - covered) > total_bytes / kVisibleRemainderDivisor;
    if (padded) {
        sizes.append(total_bytes - covered);
        min_px.append(kMinimumSegmentPixels);
    }
    QVector<QPair<int, int>> spans = segmentSpans(sizes, width, min_px);
    if (padded && !spans.isEmpty()) {
        spans.removeLast();
    }
    return spans;
}

/// segmentSpansOver with one floor, @p min_px, for every segment.
QVector<QPair<int, int>> segmentSpansOver(const QVector<uint64_t>& sizes,
                                          uint64_t total_bytes,
                                          int width,
                                          int min_px) {
    return segmentSpansOver(sizes, total_bytes, width, QVector<int>(sizes.size(), min_px));
}

[[nodiscard]] int scaledExtent(int extent, uint64_t numerator, uint64_t denominator) noexcept {
    if (extent <= 0) {
        return 0;
    }
    const uint64_t scaled =
        saturatingMultiplyDivide(static_cast<uint64_t>(extent), numerator, denominator);
    return static_cast<int>(
        std::min(scaled, static_cast<uint64_t>(std::numeric_limits<int>::max())));
}

[[nodiscard]] int usedPercentForBytes(uint64_t used_bytes, uint64_t total_bytes) noexcept {
    if (total_bytes == 0 || used_bytes > total_bytes) {
        return 0;
    }
    return static_cast<int>(std::min<uint64_t>(
        kPartitionProgressMax,
        saturatingMultiplyDivide(used_bytes, kPartitionProgressMax, total_bytes)));
}

struct PartitionSelectionSnapshot {
    std::optional<PartitionDiskInfo> disk;
    std::optional<PartitionInfoEx> partition;
    std::optional<PartitionVolumeInfo> volume;
};

[[nodiscard]] PartitionSelectionSnapshot copyPartitionSelection(const PartitionDiskInfo* disk,
                                                                const PartitionInfoEx* partition) {
    PartitionSelectionSnapshot snapshot;
    if (disk != nullptr) {
        snapshot.disk = *disk;
    }
    if (partition != nullptr) {
        snapshot.partition = *partition;
        if (partition->volume) {
            snapshot.volume = *partition->volume;
        }
    }
    return snapshot;
}

template <typename Value>
[[nodiscard]] const Value* optionalValuePointer(const std::optional<Value>& value) noexcept {
    return value ? &*value : nullptr;
}

[[nodiscard]] QString bitLockerMountPoint(const PartitionVolumeInfo* volume);

[[nodiscard]] bool bitLockerVolumeCanQueue(const PartitionVolumeInfo* volume) {
    if (volume == nullptr || bitLockerMountPoint(volume).isEmpty()) {
        return false;
    }
    // A scan without administrator rights cannot say, and Apply reads it before it acts. A volume
    // whose protection is suspended is still BitLocker's, and Resume is what it needs.
    return (volume->bitlocker_state_known &&
            (volume->bitlocker_enabled || volume->bitlocker_encrypted)) ||
           volume->administrator_state_pending;
}

/// The BitLocker actions that apply to a volume as it was read. Each was enabled whatever the
/// volume's state, so a protected volume offered Suspend and Resume together.
struct BitLockerActions {
    bool unlock{false};
    bool suspend{false};
    bool resume{false};
};

[[nodiscard]] BitLockerActions bitLockerActionsFor(const PartitionVolumeInfo* volume) {
    if (!bitLockerVolumeCanQueue(volume)) {
        return {};
    }
    if (!volume->bitlocker_state_known) {
        // Not read: the administrator read was declined or failed. Apply reads it in the helper
        // before it acts, so this offers what it always did for an unlocked volume.
        return {.suspend = true, .resume = true};
    }
    if (volume->bitlocker_locked) {
        return {.unlock = true};
    }
    return {.suspend = volume->bitlocker_enabled,
            .resume = !volume->bitlocker_enabled && volume->bitlocker_encrypted};
}

const QColor kPartitionColorGptPrimary{42, 151, 207};
const QColor kPartitionColorLogical{35, 196, 211};
const QColor kPartitionColorSimple{122, 183, 91};
const QColor kPartitionColorSpanned{198, 140, 48};
const QColor kPartitionColorStriped{188, 98, 193};
const QColor kPartitionColorMirrored{219, 201, 0};
const QColor kPartitionColorRaid5{226, 84, 74};
const QColor kPartitionColorUnallocated{70, 78, 88};
constexpr const char* kActionTargetKindsProperty = "partitionActionTargetKinds";
constexpr const char* kActionTargetAny = "any";
// A tool that works without a selection: it asks for its own source, or opens another panel.
constexpr const char* kActionTargetNone = "none";
constexpr const char* kActionTargetDisk = "disk";
constexpr const char* kActionTargetPartition = "partition";
constexpr const char* kActionTargetUnallocated = "unallocated";
constexpr const char* kNonNativeFilesystemActionProperty = "partitionNonNativeFilesystemAction";
constexpr const char* kInspectNonNativeFilesystemActionProperty =
    "partitionInspectNonNativeFilesystemAction";
constexpr const char* kBrowseNonNativeFilesystemActionProperty =
    "partitionBrowseNonNativeFilesystemAction";
constexpr const char* kApfsContainerActionProperty = "partitionApfsContainerAction";
constexpr const char* kChangeLabelActionProperty = "partitionChangeLabelAction";
constexpr const char* kHfsCatalogCheckOperation = "hfs-catalog-check";
constexpr const char* kApfsSnapshotCreateMode = "snapshot-create";
constexpr const char* kApfsSnapshotDeleteMode = "snapshot-delete";
constexpr const char* kApfsSnapshotRevertMode = "snapshot-revert";
constexpr const char* kApfsResizeContainerMode = "resize-container";
constexpr const char* kActionDefaultTooltipProperty = "partitionActionDefaultTooltip";
constexpr const char* kActionRequiresDriveLetterProperty = "partitionActionRequiresDriveLetter";
constexpr const char* kActionRequiresDynamicDiskProperty = "partitionActionRequiresDynamicDisk";
constexpr const char* kActionWindowsNativeFilesystemProperty =
    "partitionActionWindowsNativeFilesystem";
constexpr const char* kActionResizeFilesystemProperty = "partitionActionResizeFilesystem";

QString partitionColorRole(const PartitionDiskInfo& disk, const PartitionInfoEx& partition) {
    const QString type_text =
        QStringLiteral("%1 %2").arg(partition.type_name, partition.gpt_type).toLower();
    if (disk.is_dynamic || type_text.contains(QStringLiteral("dynamic"))) {
        if (type_text.contains(QStringLiteral("raid"))) {
            return QStringLiteral("RAID5");
        }
        if (type_text.contains(QStringLiteral("mirror"))) {
            return QStringLiteral("Mirrored");
        }
        if (type_text.contains(QStringLiteral("stripe"))) {
            return QStringLiteral("Striped");
        }
        if (type_text.contains(QStringLiteral("span"))) {
            return QStringLiteral("Spanned");
        }
        return QStringLiteral("Simple");
    }
    if (type_text.contains(QStringLiteral("logical"))) {
        return QStringLiteral("Logical");
    }
    return QStringLiteral("GPT/Primary");
}

QColor partitionColorForRole(const QString& role) {
    if (role == QStringLiteral("Unallocated")) {
        return kPartitionColorUnallocated;
    }
    if (role == QStringLiteral("Logical")) {
        return kPartitionColorLogical;
    }
    if (role == QStringLiteral("Simple")) {
        return kPartitionColorSimple;
    }
    if (role == QStringLiteral("Spanned")) {
        return kPartitionColorSpanned;
    }
    if (role == QStringLiteral("Striped")) {
        return kPartitionColorStriped;
    }
    if (role == QStringLiteral("Mirrored")) {
        return kPartitionColorMirrored;
    }
    if (role == QStringLiteral("RAID5")) {
        return kPartitionColorRaid5;
    }
    return kPartitionColorGptPrimary;
}

QString diskSelectionColorRole(const PartitionDiskInfo& disk) {
    if (disk.is_dynamic) {
        return QStringLiteral("Simple");
    }
    if (disk.partitions.isEmpty() && !disk.unallocated_regions.isEmpty()) {
        return QStringLiteral("Unallocated");
    }
    return QStringLiteral("GPT/Primary");
}

QString targetKindToken(PartitionTargetKind kind) {
    switch (kind) {
    case PartitionTargetKind::Disk:
        return QString::fromLatin1(kActionTargetDisk);
    case PartitionTargetKind::Partition:
    case PartitionTargetKind::Volume:
        return QString::fromLatin1(kActionTargetPartition);
    case PartitionTargetKind::Unallocated:
        return QString::fromLatin1(kActionTargetUnallocated);
    }
    return {};
}

QStringList actionTargetKindList(std::initializer_list<const char*> kinds) {
    QStringList values;
    for (const auto* kind : kinds) {
        values.append(QString::fromLatin1(kind));
    }
    return values;
}

bool targetMatchesDisk(const std::optional<PartitionTarget>& target,
                       const PartitionDiskInfo& disk) {
    return target && target->kind == PartitionTargetKind::Disk &&
           target->disk_number == disk.disk_number;
}

bool buttonAllowsTarget(const QAbstractButton* button,
                        const std::optional<PartitionTarget>& target) {
    if ((button == nullptr) || !target) {
        return false;
    }
    const QStringList targets = button->property(kActionTargetKindsProperty).toStringList();
    if (targets.contains(QString::fromLatin1(kActionTargetAny))) {
        return true;
    }
    return targets.contains(targetKindToken(target->kind));
}

bool isNonNativeFilesystemAction(const QAbstractButton* button) {
    return (button != nullptr) && button->property(kNonNativeFilesystemActionProperty).toBool();
}

bool isInspectNonNativeFilesystemAction(const QAbstractButton* button) {
    return (button != nullptr) &&
           button->property(kInspectNonNativeFilesystemActionProperty).toBool();
}

bool isBrowseNonNativeFilesystemAction(const QAbstractButton* button) {
    return (button != nullptr) &&
           button->property(kBrowseNonNativeFilesystemActionProperty).toBool();
}

bool isApfsContainerAction(const QAbstractButton* button) {
    return (button != nullptr) && button->property(kApfsContainerActionProperty).toBool();
}

bool isChangeLabelAction(const QAbstractButton* button) {
    return (button != nullptr) && button->property(kChangeLabelActionProperty).toBool();
}

bool isExtFilesystem(const QString& file_system);

struct ContextActionSpec {
    QString text;
    QString icon_path;
    bool enabled{true};
    QString disabled_reason{};
};

struct PartitionActionAvailability {
    bool enabled{true};
    QString reason;
};

struct PartitionActionPolicy {
    bool requires_drive_letter{false};
    bool windows_native_filesystem{false};
    bool resize_filesystem{false};
};

PartitionActionPolicy driveLetterPolicy() {
    return {.requires_drive_letter = true};
}

PartitionActionPolicy windowsNativePolicy() {
    return {.requires_drive_letter = true, .windows_native_filesystem = true};
}

PartitionActionPolicy resizeFilesystemPolicy() {
    return {.resize_filesystem = true};
}

bool partitionHasDriveLetter(const PartitionInfoEx* partition) {
    return (partition != nullptr) && partition->volume &&
           !partition->volume->drive_letter.trimmed().isEmpty();
}

QString partitionFileSystemName(const PartitionInfoEx* partition) {
    if ((partition == nullptr) || !partition->volume) {
        return {};
    }
    return partition->volume->file_system.trimmed();
}

PartitionActionAvailability fileSystemActionAvailability(const QString& file_system,
                                                         const PartitionActionPolicy& policy) {
    if (file_system.isEmpty()) {
        return {.enabled = false,
                .reason = QObject::tr("Selected partition does not report a file system.")};
    }

    const auto capability = PartitionFileSystemRegistry::capabilityFor(file_system);
    if (policy.windows_native_filesystem && capability.non_native) {
        return {.enabled = false,
                .reason = QObject::tr(
                              "Use the Non-Windows filesystem actions for %1; Windows-native "
                              "file-system action is disabled.")
                              .arg(file_system)};
    }

    // ext is resized with the bundled tools, and APFS grows in place; the queue's own sentence
    // says why anything else is not.
    if (policy.resize_filesystem && capability.non_native && !isExtFilesystem(file_system) &&
        !PartitionFileSystemRegistry::isApfs(file_system)) {
        return {.enabled = false,
                .reason = PartitionFileSystemRegistry::windowsResizeBlocker(file_system, 0, 1)};
    }

    return {};
}

PartitionActionAvailability partitionActionAvailability(const PartitionInfoEx* partition,
                                                        const PartitionActionPolicy& policy) {
    if (policy.requires_drive_letter && !partitionHasDriveLetter(partition)) {
        return {.enabled = false,
                .reason = QObject::tr("Selected partition has no mounted drive letter.")};
    }

    if (!policy.windows_native_filesystem && !policy.resize_filesystem) {
        return {};
    }

    return fileSystemActionAvailability(partitionFileSystemName(partition), policy);
}

bool buttonNeedsNoTarget(const QAbstractButton* button) {
    return (button != nullptr) && button->property(kActionTargetKindsProperty)
                                      .toStringList()
                                      .contains(QString::fromLatin1(kActionTargetNone));
}

PartitionActionAvailability buttonActionAvailability(const QAbstractButton* button,
                                                     const std::optional<PartitionTarget>& target,
                                                     const PartitionInfoEx* partition) {
    if (buttonNeedsNoTarget(button)) {
        return {.enabled = true, .reason = {}};
    }
    if ((button == nullptr) || !target) {
        return {.enabled = false,
                .reason = QObject::tr("Select a disk, partition, or unallocated region first.")};
    }
    if (!buttonAllowsTarget(button, target)) {
        return {.enabled = false,
                .reason = QObject::tr("Selected target does not support this action.")};
    }
    return partitionActionAvailability(
        partition,
        {.requires_drive_letter = button->property(kActionRequiresDriveLetterProperty).toBool(),
         .windows_native_filesystem =
             button->property(kActionWindowsNativeFilesystemProperty).toBool(),
         .resize_filesystem = button->property(kActionResizeFilesystemProperty).toBool()});
}

ContextActionSpec partitionContextActionSpec(const QString& text,
                                             const QString& icon_path,
                                             const PartitionInfoEx* partition,
                                             const PartitionActionPolicy& policy = {}) {
    const auto availability = partitionActionAvailability(partition, policy);
    return {.text = text,
            .icon_path = icon_path,
            .enabled = availability.enabled,
            .disabled_reason = availability.reason};
}

/// Why Convert Dynamic Disk to Basic does not apply to @p disk, or empty when it does. Only a
/// dynamic disk has a dynamic volume to convert; a basic disk is already what the action makes.
QString basicDiskConversionRefusal(const PartitionDiskInfo* disk) {
    if (disk == nullptr || disk->is_dynamic) {
        return {};
    }
    return QObject::tr(
               "Disk %1 is a basic disk, so there is nothing to convert. Convert Dynamic "
               "Disk to Basic works on a dynamic disk only.")
        .arg(disk->disk_number.value());
}

struct NonNativeFilesystemCheckState {
    bool enabled{false};
    bool tool_check_available{false};
    bool internal_metadata_check{false};
    bool hfs_consistency_check{false};
    bool repair_available{false};
    QString file_system;
    QString target_path;
    QStringList metadata_details;
    QString reason;
    QString repair_reason;
};

struct NonNativeFilesystemInspectState {
    bool enabled{false};
    QString file_system;
    QString reason;
};

struct NonNativeFilesystemBrowseState {
    bool enabled{false};
    QString file_system;
    QString target_path;
    QString reason;
};

struct NonNativeFilesystemCheckRequest {
    QString mode;
    QString target_path;
    bool destructive_confirmed{false};
};

struct ApfsContainerActionState {
    bool enabled{false};
    QString target_path;
    QString reason;
    uint64_t partition_size_bytes{0};
};

bool isExtFilesystem(const QString& file_system) {
    const QString token = file_system.trimmed().toLower();
    return token == QStringLiteral("ext2") || token == QStringLiteral("ext3") ||
           token == QStringLiteral("ext4");
}

bool isLinuxSwapFilesystem(const QString& file_system) {
    const QString token = file_system.trimmed().toLower();
    return token == QStringLiteral("linux swap") || token == QStringLiteral("linux-swap") ||
           token == QStringLiteral("swap");
}

bool isHfsFilesystem(const QString& file_system) {
    const QString token = file_system.trimmed().toLower();
    return token == QStringLiteral("hfs+") || token == QStringLiteral("hfsx") ||
           token == QStringLiteral("hfsplus");
}

bool isApfsFilesystem(const QString& file_system) {
    return file_system.trimmed().compare(QStringLiteral("apfs"), Qt::CaseInsensitive) == 0;
}

bool isRepairableNonNativeCheckFilesystem(const QString& file_system) {
    return isExtFilesystem(file_system) || isHfsFilesystem(file_system) ||
           isApfsFilesystem(file_system);
}

bool partitionHasProtectedRole(const PartitionInfoEx& partition) {
    return partition.is_system || partition.is_boot || partition.is_efi || partition.is_recovery ||
           partition.is_msr;
}

bool partitionAllowsNonNativeRepair(const PartitionInfoEx& partition) {
    return !partitionHasProtectedRole(partition) && !partition.is_read_only;
}

QString generatedApfsRepairRefusal(const QStringList& details);

void applyNonNativeRepairState(NonNativeFilesystemCheckState* state,
                               const PartitionInfoEx& partition) {
    if ((state == nullptr) || !isRepairableNonNativeCheckFilesystem(state->file_system)) {
        return;
    }

    if (isApfsFilesystem(state->file_system)) {
        const QString refusal = generatedApfsRepairRefusal(state->metadata_details);
        if (!refusal.isEmpty()) {
            state->repair_reason = refusal;
            return;
        }
    }

    state->repair_available = partitionAllowsNonNativeRepair(partition);
    if (state->repair_available) {
        return;
    }

    state->repair_reason = QObject::tr(
        "Repair is disabled for system, boot, EFI, MSR, recovery, or read-only partitions.");
}

/// The value of the scan detail "<name>: <number>", or nullopt when the scan did not report it.
std::optional<uint64_t> scanDetailNumber(const QStringList& details, const QString& name) {
    const QString prefix = name + QStringLiteral(": ");
    for (const QString& detail : details) {
        if (detail.startsWith(prefix)) {
            bool ok = false;
            const uint64_t value = detail.mid(prefix.size()).trimmed().toULongLong(&ok);
            return ok ? std::optional<uint64_t>(value) : std::nullopt;
        }
    }
    return std::nullopt;
}

// The generated repair is offered for a container whose volume S.A.K.'s writer formatted, as the
// scan reads it from the volume itself (apfs_formatted_by), and whose geometry the writer's own
// repair guard accepts (PartitionApfsWriter::repairGeometryBlocker: one space-manager chunk, 128
// MiB). It used to need one fixed layout the writer no longer produces, so it was never offered;
// then, offered for any container the writer formatted, a 256 MiB one failed at Apply because the
// guard refuses it (both found on the VM, 2026-11-11). Empty when the repair can be offered;
// otherwise the reason, in the words the window shows.
QString generatedApfsRepairRefusal(const QStringList& details) {
    const QString limit =
        QObject::tr("S.A.K. can repair only APFS containers it formatted itself, up to %1.")
            .arg(formatPartitionBytes(sak::PartitionApfsWriter::repairMaxContainerBytes()));
    if (!details.contains(QStringLiteral("APFS volume formatted by: %1")
                              .arg(sak::PartitionApfsWriter::sakFormatterName()))) {
        return limit + QLatin1Char(' ') +
               QObject::tr(
                   "This container was formatted by something else (a Mac, for "
                   "example), so only the read-only metadata check is offered.");
    }
    const auto block_size = scanDetailNumber(details, QStringLiteral("Block size"));
    const auto block_count = scanDetailNumber(details, QStringLiteral("Block count"));
    if (!block_size || !block_count ||
        !sak::PartitionApfsWriter::repairGeometryBlocker(*block_size, *block_count).isEmpty()) {
        const bool sized = block_size && block_count && *block_size != 0 &&
                           *block_count <= std::numeric_limits<uint64_t>::max() / *block_size;
        const uint64_t bytes = sized ? *block_size * *block_count : 0;
        return limit + QLatin1Char(' ') +
               (bytes > 0 ? QObject::tr("This container is %1, so only the read-only metadata "
                                        "check is offered.")
                                .arg(formatPartitionBytes(bytes))
                          : QObject::tr("The scan could not read this container's size, so only "
                                        "the read-only metadata check is offered."));
    }
    return {};
}

bool hasInternalMetadataCheck(const QString& file_system) {
    const QString token = file_system.trimmed().toLower();
    return token == QStringLiteral("xfs") || token == QStringLiteral("btrfs") ||
           token == QStringLiteral("apfs");
}

bool hasMetadataSanityEvidence(const QStringList& details) {
    return std::ranges::any_of(details, [](const QString& detail) {
        return detail.startsWith(QStringLiteral("Metadata sanity:"), Qt::CaseInsensitive) ||
               detail.startsWith(QStringLiteral("Metadata sanity warning:"), Qt::CaseInsensitive);
    });
}

bool hasMetadataSanityWarnings(const QStringList& details) {
    return std::ranges::any_of(details, [](const QString& detail) {
        return detail.startsWith(QStringLiteral("Metadata sanity warning:"), Qt::CaseInsensitive);
    });
}

QStringList metadataSanityFindings(const QStringList& details) {
    QStringList findings;
    for (const auto& detail : details) {
        if (detail.startsWith(QStringLiteral("Metadata sanity:"), Qt::CaseInsensitive) ||
            detail.startsWith(QStringLiteral("Metadata sanity warning:"), Qt::CaseInsensitive)) {
            findings.append(detail);
        }
    }
    return findings;
}

bool fillInternalMetadataCheckState(NonNativeFilesystemCheckState* state) {
    if ((state == nullptr) || !hasInternalMetadataCheck(state->file_system)) {
        return false;
    }
    if (!hasMetadataSanityEvidence(state->metadata_details)) {
        state->reason = QObject::tr(
                            "No %1 metadata check results are available yet; refresh the disk "
                            "inventory first.")
                            .arg(state->file_system);
        return true;
    }
    state->enabled = true;
    state->internal_metadata_check = true;
    // This does not re-read the disk: it shows the sanity verdict the last disk scan computed
    // from the probe it captured. Re-reading needs raw access the GUI may not have (the scan
    // goes through the elevated helper), so the label says where the data came from instead of
    // implying a fresh check. Refresh Disks re-runs it.
    state->reason = QObject::tr(
                        "Show the %1 metadata sanity results from the last disk scan "
                        "(Refresh Disks re-runs the scan)")
                        .arg(state->file_system);
    return true;
}

bool fillHfsConsistencyCheckState(NonNativeFilesystemCheckState* state) {
    if ((state == nullptr) || !isHfsFilesystem(state->file_system)) {
        return false;
    }
    state->enabled = true;
    state->hfs_consistency_check = true;
    state->reason =
        QObject::tr(
            "Run original read-only %1 catalog consistency check with attributes B-tree key scan")
            .arg(state->file_system);
    return true;
}

const PartitionVolumeInfo* selectedFilesystemVolume(const PartitionInfoEx* partition) {
    if ((partition == nullptr) || !partition->volume) {
        return nullptr;
    }
    const auto* volume = &partition->volume.value();
    return volume->file_system.trimmed().isEmpty() ? nullptr : volume;
}

QStringList nonNativeToolBlockers(const PartitionFileSystemCapability& capability,
                                  const QStringList& blockers) {
    QStringList reasons = blockers;
    reasons.append(capability.blocked_actions);
    if (!capability.required_tools.isEmpty()) {
        reasons.append(
            QObject::tr("Required bundled tools: %1")
                .arg(PartitionFileSystemRegistry::actionSummary(capability.required_tools)));
    }
    return reasons;
}

NonNativeFilesystemCheckState resolveNonNativeCheckToolState(
    NonNativeFilesystemCheckState state, const PartitionFileSystemCapability& capability) {
    const bool hfs_consistency_available = fillHfsConsistencyCheckState(&state);

    const auto command = PartitionFileSystemToolRunner::buildReadOnlyCheckCommand(
        state.file_system, state.target_path);
    if (!command.ok()) {
        if (hfs_consistency_available) {
            return state;
        }
        if (fillInternalMetadataCheckState(&state)) {
            return state;
        }
        state.reason = PartitionFileSystemRegistry::actionSummary(
            nonNativeToolBlockers(capability, command.blockers));
        return state;
    }

    const QString manifest_path = PartitionFileSystemToolManifest::resolveRuntimeManifestPath();
    const auto resolution =
        PartitionFileSystemToolRunner::resolveApprovedTool(manifest_path,
                                                           QFileInfo(manifest_path).absolutePath(),
                                                           command.tool_id,
                                                           command.operation,
                                                           command.file_system);
    if (resolution.ok) {
        state.enabled = true;
        state.tool_check_available = true;
        state.reason = QObject::tr("Run read-only check with %1 against %2")
                           .arg(resolution.tool.display_name, state.target_path);
        return state;
    }

    if (hfs_consistency_available) {
        return state;
    }

    if (fillInternalMetadataCheckState(&state)) {
        return state;
    }

    state.reason = PartitionFileSystemRegistry::actionSummary(
        nonNativeToolBlockers(capability, resolution.blockers));
    return state;
}

QString nonNativeFilesystemTargetPath(const std::optional<PartitionTarget>& target,
                                      const PartitionInfoEx* partition) {
    if (!target || (partition == nullptr) || partition->partition_number.value() == 0) {
        return {};
    }
    if (!target->drive_letter.trimmed().isEmpty()) {
        return QStringLiteral("\\\\.\\%1:").arg(target->drive_letter.left(1).toUpper());
    }
    return QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk%1\\Partition%2")
        .arg(partition->disk_number.value())
        .arg(partition->partition_number.value());
}

QString nonNativeFilesystemWriteTargetPath(const PartitionInfoEx* partition) {
    if ((partition == nullptr) || partition->partition_number.value() == 0) {
        return {};
    }
    return QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk%1\\Partition%2")
        .arg(partition->disk_number.value())
        .arg(partition->partition_number.value());
}

NonNativeFilesystemCheckState nonNativeFilesystemCheckState(
    const std::optional<PartitionTarget>& target, const PartitionInfoEx* partition) {
    NonNativeFilesystemCheckState state;
    const auto* volume = selectedFilesystemVolume(partition);
    if (volume == nullptr) {
        state.reason = QObject::tr("Select a partition with a detected non-Windows file system.");
        return state;
    }
    state.file_system = volume->file_system.trimmed();
    const auto capability = PartitionFileSystemRegistry::capabilityFor(state.file_system);
    if (!capability.non_native) {
        state.reason =
            QObject::tr("Selected file system uses Windows-native Partition Manager actions.");
        return state;
    }
    state.metadata_details = volume->file_system_details;

    state.target_path = nonNativeFilesystemTargetPath(target, partition);
    if (state.target_path.isEmpty()) {
        state.reason = QObject::tr("Selected partition does not expose a usable raw target path.");
        return state;
    }
    applyNonNativeRepairState(&state, *partition);

    return resolveNonNativeCheckToolState(state, capability);
}

// Common APFS mutation gate: the selection is an APFS volume, is not a protected
// (system/boot/EFI/MSR/recovery/read-only) partition, and exposes a raw target path. Fills
// target_path/partition_size_bytes and leaves state.enabled true on success. It does NOT
// require a S.A.K.-generated layout - the caller layers that on where it applies.
ApfsContainerActionState apfsMutationTargetState(const PartitionInfoEx* partition) {
    ApfsContainerActionState state;
    const auto* volume = selectedFilesystemVolume(partition);
    if ((volume == nullptr) || !isApfsFilesystem(volume->file_system)) {
        state.reason = QObject::tr("Select an APFS partition.");
        return state;
    }
    if (!partitionAllowsNonNativeRepair(*partition)) {
        state.reason = QObject::tr(
            "APFS container actions are disabled for system, boot, EFI, MSR, recovery, "
            "or read-only partitions.");
        return state;
    }
    state.target_path = nonNativeFilesystemWriteTargetPath(partition);
    if (state.target_path.isEmpty()) {
        state.reason = QObject::tr("Selected APFS partition does not expose a raw target path.");
        return state;
    }
    state.enabled = true;
    state.partition_size_bytes = (partition != nullptr) ? partition->size_bytes : 0;
    return state;
}

// Snapshot create/delete/revert and container resize (grow/shrink) run through the certified
// in-place COW engine on generated AND real Apple containers - each is host apfsck clean and
// macOS-kernel certified (mount + listSnapshots + fsck on newfs_apfs containers) - so the APFS
// Container action uses the common gate: any writable APFS volume.
ApfsContainerActionState apfsContainerActionState(const PartitionInfoEx* partition) {
    ApfsContainerActionState state = apfsMutationTargetState(partition);
    if (state.enabled) {
        state.reason = QObject::tr("Queue an APFS container action.");
    }
    return state;
}

// Volume rename works on any writable APFS volume - S.A.K.-generated or a real Apple
// container - because the label commit rewrites only the volume superblock name through the
// certified in-place COW engine (the full file-system tree is preserved; host apfsck clean).
ApfsContainerActionState apfsVolumeLabelMutationState(const PartitionInfoEx* partition) {
    ApfsContainerActionState state = apfsMutationTargetState(partition);
    if (state.enabled) {
        state.reason = QObject::tr("Rename this APFS volume.");
    }
    return state;
}

// "Change Label" is one verb for every file system: Windows-native volumes rename through
// the Windows label path, and any writable APFS volume (generated or a real Apple container)
// renames through the certified COW volume-label commit. Offered when either path applies.
PartitionActionAvailability changeLabelAvailability(const PartitionInfoEx* partition) {
    const auto windows_availability = partitionActionAvailability(partition, windowsNativePolicy());
    if (windows_availability.enabled) {
        return windows_availability;
    }
    const auto apfs = apfsVolumeLabelMutationState(partition);
    if (apfs.enabled) {
        return {.enabled = true, .reason = apfs.reason};
    }
    // Neither path applies; surface the Windows-native reason as the default explanation.
    return windows_availability;
}

// Container-scoped APFS mutations share the same confirmed raw-write payload shell; the
// per-action field (label / snapshot name) is layered on top by the caller.
QJsonObject apfsContainerBasePayload(const QString& target_path) {
    return QJsonObject{{QStringLiteral("non_native_file_system_tool"), true},
                       {QStringLiteral("file_system"), QStringLiteral("APFS")},
                       {QStringLiteral("target_path"), target_path},
                       {QStringLiteral("target_wipe_confirmed"), true},
                       {QStringLiteral("apfs_cow_mutation_certified"), true}};
}

QJsonObject apfsVolumeLabelPayload(const ApfsContainerActionState& state, const QString& label) {
    QJsonObject payload = apfsContainerBasePayload(state.target_path);
    payload[QStringLiteral("label")] = label;
    return payload;
}

NonNativeFilesystemInspectState nonNativeFilesystemInspectState(const PartitionInfoEx* partition) {
    NonNativeFilesystemInspectState state;
    if ((partition == nullptr) || !partition->volume ||
        partition->volume->file_system.trimmed().isEmpty()) {
        state.reason = QObject::tr("Select a partition with a detected non-Windows file system.");
        return state;
    }

    state.file_system = partition->volume->file_system.trimmed();
    const auto capability = PartitionFileSystemRegistry::capabilityFor(state.file_system);
    if (!capability.non_native) {
        state.reason =
            QObject::tr("Selected file system uses Windows-native Partition Manager actions.");
        return state;
    }
    if (partition->volume->file_system_details.isEmpty()) {
        state.reason = QObject::tr("No read-only raw metadata was captured for this file system.");
        return state;
    }

    state.enabled = true;
    state.reason = QObject::tr("Inspect captured read-only %1 metadata").arg(state.file_system);
    return state;
}

NonNativeFilesystemBrowseState nonNativeFilesystemBrowseState(
    const std::optional<PartitionTarget>& target, const PartitionInfoEx* partition) {
    NonNativeFilesystemBrowseState state;
    if ((partition == nullptr) || !partition->volume ||
        partition->volume->file_system.trimmed().isEmpty()) {
        state.reason = QObject::tr("Select a partition with a detected non-Windows file system.");
        return state;
    }

    state.file_system = partition->volume->file_system.trimmed();
    const auto capability = PartitionFileSystemRegistry::capabilityFor(state.file_system);
    if (!capability.non_native) {
        state.reason =
            QObject::tr("Selected file system uses Windows-native Partition Manager actions.");
        return state;
    }
    if (!isExtFilesystem(state.file_system) && !isHfsFilesystem(state.file_system) &&
        !isApfsFilesystem(state.file_system)) {
        state.reason = QObject::tr(
            "Read-only browsing is currently available for ext2/ext3/ext4, HFS+/HFSX, and APFS "
            "only.");
        return state;
    }

    state.target_path = nonNativeFilesystemTargetPath(target, partition);
    if (state.target_path.isEmpty()) {
        state.reason = QObject::tr("Selected partition does not expose a usable raw target path.");
        return state;
    }

    state.enabled = true;
    state.reason = QObject::tr("Browse read-only %1 directory entries").arg(state.file_system);
    return state;
}

void updateNonNativeFilesystemButton(QAbstractButton* button,
                                     const std::optional<PartitionTarget>& target,
                                     const PartitionInfoEx* partition) {
    const auto state = nonNativeFilesystemCheckState(target, partition);
    button->setEnabled(state.enabled);
    button->setToolTip(state.reason);
    button->setStatusTip(state.reason);
    button->setAccessibleDescription(state.reason);
}

void updateBrowseNonNativeFilesystemButton(QAbstractButton* button,
                                           bool operation_running,
                                           const std::optional<PartitionTarget>& target,
                                           const PartitionInfoEx* partition) {
    const auto state = nonNativeFilesystemBrowseState(target, partition);
    const bool enabled = state.enabled && !operation_running;
    button->setEnabled(enabled);
    const QString reason =
        operation_running ? QObject::tr("Partition operation is already running.") : state.reason;
    button->setToolTip(reason);
    button->setStatusTip(reason);
    button->setAccessibleDescription(reason);
}

void updateInspectNonNativeFilesystemButton(QAbstractButton* button,
                                            bool operation_running,
                                            const PartitionInfoEx* partition) {
    const auto state = nonNativeFilesystemInspectState(partition);
    button->setEnabled(state.enabled && !operation_running);
    button->setToolTip(state.reason);
    button->setStatusTip(state.reason);
    button->setAccessibleDescription(state.reason);
}

void updateApfsContainerActionButton(QAbstractButton* button,
                                     bool operation_running,
                                     const PartitionInfoEx* partition) {
    const auto state = apfsContainerActionState(partition);
    const bool enabled = state.enabled && !operation_running;
    button->setEnabled(enabled);
    const QString reason =
        operation_running ? QObject::tr("Partition operation is already running.") : state.reason;
    button->setToolTip(reason);
    button->setStatusTip(reason);
    button->setAccessibleDescription(reason);
}

void updateChangeLabelButton(QAbstractButton* button,
                             bool operation_running,
                             const std::optional<PartitionTarget>& target,
                             const PartitionInfoEx* partition) {
    const bool target_match = target && buttonAllowsTarget(button, target);
    const auto availability = changeLabelAvailability(partition);
    button->setEnabled(target_match && availability.enabled && !operation_running);
    const QString default_tooltip = button->property(kActionDefaultTooltipProperty).toString();
    const QString reason =
        operation_running ? QObject::tr("Partition operation is already running.")
                          : (!target_match || availability.reason.isEmpty() ? default_tooltip
                                                                            : availability.reason);
    button->setToolTip(reason);
    button->setStatusTip(reason);
    button->setAccessibleDescription(reason);
}

bool updateSpecialTargetButtonState(QAbstractButton* button,
                                    bool operation_running,
                                    const std::optional<PartitionTarget>& target,
                                    const PartitionInfoEx* partition) {
    if (isChangeLabelAction(button)) {
        updateChangeLabelButton(button, operation_running, target, partition);
        return true;
    }
    if (isApfsContainerAction(button)) {
        updateApfsContainerActionButton(button, operation_running, partition);
        return true;
    }
    if (isBrowseNonNativeFilesystemAction(button)) {
        updateBrowseNonNativeFilesystemButton(button, operation_running, target, partition);
        return true;
    }
    if (isInspectNonNativeFilesystemAction(button)) {
        updateInspectNonNativeFilesystemButton(button, operation_running, partition);
        return true;
    }
    if (isNonNativeFilesystemAction(button)) {
        updateNonNativeFilesystemButton(button, target, partition);
        return true;
    }
    return false;
}

void updateTargetButtonState(QAbstractButton* button,
                             bool operation_running,
                             const std::optional<PartitionTarget>& target,
                             const PartitionInfoEx* partition) {
    if (updateSpecialTargetButtonState(button, operation_running, target, partition)) {
        return;
    }
    const auto availability = buttonActionAvailability(button, target, partition);
    const bool enabled = !operation_running && availability.enabled;
    button->setEnabled(enabled);
    const QString default_tooltip = button->property(kActionDefaultTooltipProperty).toString();
    const bool target_mismatch = !target || !buttonAllowsTarget(button, target);
    const QString reason = operation_running
                               ? QObject::tr("Partition operation is already running.")
                               : (target_mismatch || availability.reason.isEmpty()
                                      ? default_tooltip
                                      : availability.reason);
    button->setToolTip(reason);
    button->setStatusTip(reason);
    button->setAccessibleDescription(reason);
}

/// What to say for a scan that returned no disks and said why, or empty when it found disks or
/// gave no reason (a PC with no disk Windows lists).
QString failedScanText(const PartitionInventory& inventory) {
    if (!inventory.disks.isEmpty() || inventory.warnings.isEmpty()) {
        return {};
    }
    // A scan that stopped did not find nothing: its warning says it did not finish, and why.
    if (inventory.scan_did_not_finish) {
        return QObject::tr("%1. Click Scan Disks to try again.")
            .arg(inventory.warnings.join(QStringLiteral("; ")));
    }
    return QObject::tr("The disk scan found no disks: %1. Click Scan Disks to try again.")
        .arg(inventory.warnings.join(QStringLiteral("; ")));
}

QString inventorySummaryText(const PartitionInventory& inventory) {
    return QObject::tr("%1, layout %2")
        .arg(countOf(inventory.disks.size(), QObject::tr("disk"), QObject::tr("disks")),
             inventory.layout_hash.left(kPartitionLayoutHashPreviewChars));
}

bool targetMatchesPartition(const std::optional<PartitionTarget>& target,
                            const PartitionDiskInfo& disk,
                            const PartitionInfoEx& partition) {
    return target && target->kind == PartitionTargetKind::Partition &&
           target->disk_number == disk.disk_number &&
           target->partition_number == partition.partition_number;
}

bool targetMatchesRegion(const std::optional<PartitionTarget>& target,
                         const UnallocatedRegion& region) {
    return target && target->kind == PartitionTargetKind::Unallocated &&
           target->disk_number == region.disk_number &&
           target->offset_bytes == region.offset_bytes && target->size_bytes == region.size_bytes;
}

QString tableKindForTarget(const PartitionTarget& target) {
    if (target.kind == PartitionTargetKind::Disk) {
        return QStringLiteral("disk");
    }
    if (target.kind == PartitionTargetKind::Unallocated) {
        return QStringLiteral("unallocated");
    }
    return QStringLiteral("partition");
}

bool rowTargetBaseMatches(const QVariantMap& row_data, const PartitionTarget& target) {
    return row_data.value(QStringLiteral("kind")).toString() == tableKindForTarget(target) &&
           row_data.value(QStringLiteral("disk")).toUInt() == target.disk_number.value();
}

bool rowTargetDetailsMatch(const QVariantMap& row_data, const PartitionTarget& target) {
    if (target.kind == PartitionTargetKind::Disk) {
        return true;
    }
    if (target.kind == PartitionTargetKind::Unallocated) {
        return row_data.value(QStringLiteral("offset")).toString().toULongLong() ==
                   target.offset_bytes &&
               row_data.value(QStringLiteral("size")).toString().toULongLong() == target.size_bytes;
    }
    return row_data.value(QStringLiteral("partition")).toUInt() == target.partition_number.value();
}

bool rowMatchesTarget(const QVariantMap& row_data, const PartitionTarget& target) {
    return rowTargetBaseMatches(row_data, target) && rowTargetDetailsMatch(row_data, target);
}
constexpr int kQuickPartitionDefaultCount = 2;
constexpr int kQuickPartitionMaxCount = 9;
constexpr int kQuickPartitionLabelColumn = 0;
constexpr int kQuickPartitionSizeColumn = 1;
constexpr int kQuickPartitionColumnCount = 2;
constexpr int kQuickPartitionTableMinHeight = 148;
constexpr int kQuickPartitionPresetNameMaxChars = 64;
constexpr int kWizardDiskSizeRole = Qt::UserRole + 1;
constexpr int kWizardRegionDiskRole = Qt::UserRole + 1;
constexpr int kWizardRegionOffsetRole = Qt::UserRole + 2;
constexpr int kWizardRegionSizeRole = Qt::UserRole + 3;
constexpr uint64_t kDiskMapMinimumBytes = 1;
constexpr uint64_t kAllocationUnitDefaultBytes = 0;
constexpr uint64_t kAllocationUnit512Bytes = 512;
constexpr uint64_t kAllocationUnit1KbBytes = 1024;
constexpr uint64_t kAllocationUnit2KbBytes = 2 * 1024;
constexpr uint64_t kAllocationUnit4KbBytes = 4 * 1024;
constexpr uint64_t kAllocationUnit8KbBytes = 8 * 1024;
constexpr uint64_t kAllocationUnit16KbBytes = 16 * 1024;
constexpr uint64_t kAllocationUnit32KbBytes = 32 * 1024;
constexpr uint64_t kAllocationUnit64KbBytes = 64 * 1024;

const QString kIconApply = QStringLiteral(":/icons/icons/icons8-pm-apply.svg");
const QString kIconUndo = QStringLiteral(":/icons/icons/icons8-pm-undo.svg");
const QString kIconRedo = QStringLiteral(":/icons/icons/icons8-pm-redo.svg");
const QString kIconDiscard = QStringLiteral(":/icons/icons/icons8-pm-discard.svg");
// Cancel stops the running Apply; Discard empties the queue. They shared Discard's red X.
const QString kIconCancelRun = QStringLiteral(":/icons/icons/icons8-close-window.svg");
const QString kIconCopy = QStringLiteral(":/icons/icons/icons8-pm-copy.svg");
const QString kIconProperties = QStringLiteral(":/icons/icons/icons8-pm-properties.svg");
const QString kIconDisk = QStringLiteral(":/icons/icons/icons8-pm-disk.svg");
const QString kIconRecovery = QStringLiteral(":/icons/icons/icons8-pm-data-recovery.svg");
const QString kIconAlign = QStringLiteral(":/icons/icons/icons8-pm-align.svg");
const QString kIconDelete = QStringLiteral(":/icons/icons/icons8-pm-delete.svg");
const QString kIconSurface = QStringLiteral(":/icons/icons/icons8-pm-surface-test.svg");
const QString kIconDryRun = QStringLiteral(":/icons/icons/icons8-pm-dry-run.svg");
const QString kIconWipe = QStringLiteral(":/icons/icons/icons8-pm-wipe.svg");
const QString kIconConvert = QStringLiteral(":/icons/icons/icons8-pm-convert.svg");
const QString kIconRefresh = QStringLiteral(":/icons/icons/icons8-pm-refresh.svg");
const QString kIconCreate = QStringLiteral(":/icons/icons/icons8-pm-create.svg");
const QString kIconResize = QStringLiteral(":/icons/icons/icons8-pm-resize.svg");
const QString kIconSplit = QStringLiteral(":/icons/icons/icons8-pm-split.svg");
const QString kIconOsDrive = QStringLiteral(":/icons/icons/icons8-pm-os-drive.svg");
const QString kQuickPartitionPresetsConfigKey =
    QStringLiteral("partition_manager/quick_partition_presets");

QIcon icons8RibbonIcon(const QString& icon_path) {
    QIcon icon;
    const QSize icon_size(kRibbonIconSize, kRibbonIconSize);
    icon.addFile(icon_path, icon_size, QIcon::Normal);
    // Disabled is the style's grayed version of the artwork: the full-color file there made a
    // disabled Cancel, Discard, Undo or Redo look ready to press.
    const QPixmap normal = QIcon(icon_path).pixmap(icon_size);
    QStyleOption option;
    QPixmap grayed = QApplication::style()->generatedIconPixmap(QIcon::Disabled, normal, &option);
    // The gray alone is light, and on the dark ribbon still looked ready to press; faded, it reads
    // as disabled on either.
    constexpr qreal kDisabledIconOpacity = 0.5;
    QPixmap faded(grayed.size());
    faded.setDevicePixelRatio(grayed.devicePixelRatio());
    faded.fill(Qt::transparent);
    {
        QPainter painter(&faded);
        painter.setOpacity(kDisabledIconOpacity);
        painter.drawPixmap(0, 0, grayed);
    }
    icon.addPixmap(faded, QIcon::Disabled);
    icon.addFile(icon_path, icon_size, QIcon::Active);
    icon.addFile(icon_path, icon_size, QIcon::Selected);
    return icon;
}

QJsonObject withValue(const QString& key, const QJsonValue& value) {
    QJsonObject object;
    object.insert(key, value);
    return object;
}

struct SpaceAnalyzerEntry {
    QString name;
    QString type;
    QString path;
    uint64_t bytes{0};
};

struct SpaceAnalyzerResult {
    QVector<SpaceAnalyzerEntry> entries;
    QVector<SpaceAnalyzerEntry> largest_files;
    QVector<SpaceAnalyzerEntry> file_types;
    uint64_t total_bytes{0};
    int scanned_entries{0};
    bool cancelled{false};
    bool root_missing{false};
};

struct SpaceAnalyzerScanState {
    QVector<SpaceAnalyzerEntry> largest_files;
    QHash<QString, uint64_t> file_type_bytes;
    QHash<QString, int> file_type_counts;
    int scanned_entries{0};
};

template <typename Callback>
QAction* addContextMenuAction(QMenu& menu,
                              QObject* receiver,
                              const ContextActionSpec& spec,
                              Callback callback) {
    auto* action = menu.addAction(sak::themedIcon(spec.icon_path), spec.text);
    action->setEnabled(spec.enabled);
    if (!spec.enabled && !spec.disabled_reason.isEmpty()) {
        action->setToolTip(spec.disabled_reason);
        action->setStatusTip(spec.disabled_reason);
    }
    // Queued for the reason createConfiguredActionLink gives.
    QObject::connect(action, &QAction::triggered, receiver, callback, Qt::QueuedConnection);
    return action;
}

bool cancelRequested(const std::shared_ptr<std::atomic_bool>& cancel_flag) {
    return cancel_flag && cancel_flag->load(std::memory_order_relaxed);
}

uint64_t fileInfoSize(const QFileInfo& info) {
    return info.isFile() ? static_cast<uint64_t>(std::max<qint64>(0, info.size())) : 0;
}

QString fileExtensionLabel(const QFileInfo& info) {
    const QString suffix = info.suffix().trimmed();
    if (suffix.isEmpty()) {
        return QObject::tr("(no extension)");
    }
    return QStringLiteral(".%1").arg(suffix.toLower());
}

void recordLargestFile(QVector<SpaceAnalyzerEntry>* largest_files,
                       const QFileInfo& info,
                       uint64_t bytes) {
    if (largest_files == nullptr) {
        return;
    }
    SpaceAnalyzerEntry row;
    row.name = info.fileName();
    row.type = QObject::tr("File");
    row.path = info.absoluteFilePath();
    row.bytes = bytes;
    if (largest_files->size() < kSpaceAnalyzerMaxFileRows) {
        largest_files->append(row);
        return;
    }
    auto smallest = std::ranges::min_element(
        *largest_files, [](const SpaceAnalyzerEntry& left, const SpaceAnalyzerEntry& right) {
            return left.bytes < right.bytes;
        });
    if (smallest != largest_files->end() && bytes > smallest->bytes) {
        *smallest = row;
    }
}

void recordFileAnalysis(const QFileInfo& info, SpaceAnalyzerScanState* state) {
    if (!info.isFile() || info.isSymLink()) {
        return;
    }
    const uint64_t bytes = fileInfoSize(info);
    recordLargestFile(&state->largest_files, info, bytes);
    const QString extension = fileExtensionLabel(info);
    state->file_type_bytes.insert(extension,
                                  saturatingAdd(state->file_type_bytes.value(extension), bytes));
    state->file_type_counts.insert(extension, state->file_type_counts.value(extension) + 1);
    ++state->scanned_entries;
}

uint64_t scanDirectoryBytes(const QString& directory_path,
                            const std::shared_ptr<std::atomic_bool>& cancel_flag,
                            SpaceAnalyzerScanState* state) {
    uint64_t bytes = 0;
    QDirIterator iterator(directory_path,
                          QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                          QDirIterator::Subdirectories);
    while (iterator.hasNext() && !cancelRequested(cancel_flag)) {
        iterator.next();
        const QFileInfo info = iterator.fileInfo();
        if (info.isSymLink()) {
            continue;
        }
        bytes = saturatingAdd(bytes, fileInfoSize(info));
        recordFileAnalysis(info, state);
    }
    return bytes;
}

void sortSpaceAnalyzerRows(QVector<SpaceAnalyzerEntry>* rows) {
    if (rows == nullptr) {
        return;
    }
    std::ranges::sort(*rows, [](const SpaceAnalyzerEntry& left, const SpaceAnalyzerEntry& right) {
        if (left.bytes == right.bytes) {
            return left.name.localeAwareCompare(right.name) < 0;
        }
        return left.bytes > right.bytes;
    });
}

SpaceAnalyzerResult analyzeVolumeSpace(const QString& root_path,
                                       std::shared_ptr<std::atomic_bool> cancel_flag) {
    SpaceAnalyzerResult result;
    const QDir root(root_path);
    if (!root.exists()) {
        result.root_missing = true;
        return result;
    }

    const auto entries = root.entryInfoList(QDir::Dirs | QDir::Files | QDir::Hidden | QDir::System |
                                                QDir::NoDotAndDotDot,
                                            QDir::Name | QDir::DirsFirst);
    result.entries.reserve(entries.size());
    SpaceAnalyzerScanState scan_state;
    for (const auto& entry : entries) {
        if (cancelRequested(cancel_flag)) {
            result.cancelled = true;
            break;
        }
        SpaceAnalyzerEntry row;
        row.name = entry.fileName();
        row.path = entry.absoluteFilePath();
        if (entry.isDir() && !entry.isSymLink()) {
            row.type = QObject::tr("Folder");
            row.bytes = scanDirectoryBytes(row.path, cancel_flag, &scan_state);
        } else {
            row.type = entry.isSymLink() ? QObject::tr("Link") : QObject::tr("File");
            row.bytes = fileInfoSize(entry);
            recordFileAnalysis(entry, &scan_state);
        }
        result.total_bytes = saturatingAdd(result.total_bytes, row.bytes);
        result.entries.append(row);
    }

    result.largest_files = scan_state.largest_files;
    result.scanned_entries = scan_state.scanned_entries;
    result.file_types.reserve(scan_state.file_type_bytes.size());
    for (auto it = scan_state.file_type_bytes.cbegin(); it != scan_state.file_type_bytes.cend();
         ++it) {
        SpaceAnalyzerEntry row;
        row.name = it.key();
        row.type = QObject::tr("File type");
        row.path = sak::countOf(scan_state.file_type_counts.value(it.key()),
                                QObject::tr("file"),
                                QObject::tr("files"));
        row.bytes = it.value();
        result.file_types.append(row);
    }

    sortSpaceAnalyzerRows(&result.entries);
    sortSpaceAnalyzerRows(&result.largest_files);
    sortSpaceAnalyzerRows(&result.file_types);
    return result;
}

QStringList spaceAnalyzerViewNames() {
    return {QObject::tr("Tree View"), QObject::tr("Largest Files"), QObject::tr("File Types")};
}

QStringList spaceAnalyzerContextActionNames() {
    return {QObject::tr("Open"), QObject::tr("Explore in File Explorer"), QObject::tr("Copy Path")};
}

QString percentageText(uint64_t value, uint64_t total) {
    if (total == 0) {
        return QStringLiteral("0.0%");
    }
    const double percent = (static_cast<double>(value) * 100.0) / static_cast<double>(total);
    return QStringLiteral("%1%").arg(percent, 0, 'f', 1);
}

int resizeInputMb(uint64_t bytes, bool round_up) {
    uint64_t megabytes = bytes / kMegabyteBytes;
    if (round_up && bytes % kMegabyteBytes != 0) {
        ++megabytes;
    }
    return static_cast<int>(
        std::clamp<uint64_t>(megabytes, 1, static_cast<uint64_t>(kMaxSizeInputMb)));
}

uint64_t resizeTargetBytesFromInput(int input_mb, int no_change_input_mb, uint64_t current_bytes) {
    if (input_mb == no_change_input_mb) {
        return current_bytes;
    }
    return static_cast<uint64_t>(input_mb) * kMegabyteBytes;
}

uint64_t partitionUsedBytesForResize(const PartitionInfoEx& partition) {
    if (!partition.volume || partition.volume->total_bytes < partition.volume->free_bytes) {
        return 0;
    }
    return partition.volume->total_bytes - partition.volume->free_bytes;
}

// Nullable wrapper over the shared region-adjacency rule the safety validator applies. Nothing is
// claimed when no disk or partition is selected.
uint64_t adjacentFreeBytesAfter(const PartitionDiskInfo* disk, const PartitionInfoEx* partition) {
    if ((disk == nullptr) || (partition == nullptr)) {
        return 0;
    }
    return sak::adjacentFreeBytesAfter(*disk, *partition);
}

const PartitionInfoEx* partitionBeforeRegion(const PartitionDiskInfo* disk,
                                             const PartitionTarget& region) {
    if ((disk == nullptr) || region.kind != PartitionTargetKind::Unallocated) {
        return nullptr;
    }
    const auto it = std::ranges::find_if(disk->partitions, [&region](const auto& candidate) {
        return saturatingAdd(candidate.offset_bytes, candidate.size_bytes) == region.offset_bytes;
    });
    return it == disk->partitions.cend() ? nullptr : &(*it);
}

const PartitionInfoEx* partitionAfterRegion(const PartitionDiskInfo* disk,
                                            const PartitionTarget& region) {
    if ((disk == nullptr) || region.kind != PartitionTargetKind::Unallocated) {
        return nullptr;
    }
    const uint64_t region_end = saturatingAdd(region.offset_bytes, region.size_bytes);
    const auto it = std::ranges::find_if(disk->partitions,

                                         [region_end](const auto& candidate) {
                                             return candidate.offset_bytes == region_end;
                                         });
    return it == disk->partitions.cend() ? nullptr : &(*it);
}

const PartitionInfoEx* adjacentDonorPartitionAfter(const PartitionDiskInfo* disk,
                                                   const PartitionInfoEx* partition) {
    if ((disk == nullptr) || (partition == nullptr)) {
        return nullptr;
    }
    const uint64_t partition_end = saturatingAdd(partition->offset_bytes, partition->size_bytes);
    const auto it = std::ranges::find_if(disk->partitions,

                                         [partition_end](const auto& candidate) {
                                             return candidate.offset_bytes == partition_end;
                                         });
    return it == disk->partitions.cend() ? nullptr : &(*it);
}

uint64_t allocatableFreeBytesFromDonor(const PartitionInfoEx& donor) {
    if (!donor.volume || donor.volume->total_bytes < donor.volume->free_bytes) {
        return 0;
    }
    constexpr uint64_t kReserveBytes = static_cast<uint64_t>(kQuickPartitionMinimumSizeMb) *
                                       kMegabyteBytes;
    return donor.volume->free_bytes > kReserveBytes ? donor.volume->free_bytes - kReserveBytes : 0;
}

void clearLayout(QLayout* layout) {
    while (auto* item = layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

int stretchForBytes(uint64_t bytes, uint64_t disk_bytes) {
    const auto safe_total = std::max(disk_bytes, kDiskMapMinimumBytes);
    const int scaled = scaledExtent(kDiskMapStretchScale, bytes, safe_total);
    return std::max(kDiskMapMinSegmentStretch, scaled);
}

void applyWindowFill(QWidget* widget, const QColor& color) {
    auto palette = widget->palette();
    palette.setColor(QPalette::Window, color);
    widget->setAutoFillBackground(true);
    widget->setPalette(palette);
}

class PartitionTableDelegate : public QStyledItemDelegate {
public:
    explicit PartitionTableDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {
        setObjectName(QStringLiteral("partitionDiskSeparatorDelegate"));
    }

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyledItemDelegate::paint(painter, option, index);
        const auto row_data = index.siblingAtColumn(ColPartition).data(Qt::UserRole).toMap();
        if (row_data.value(QStringLiteral("kind")).toString() != QStringLiteral("disk")) {
            return;
        }

        painter->save();
        painter->setPen(QPen(option.palette.color(QPalette::Mid), kTableDiskSeparatorWidth));
        painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
        painter->restore();
    }
};

class DiskMapRowFrame : public QFrame {
public:
    explicit DiskMapRowFrame(QWidget* parent = nullptr) : QFrame(parent) {
        setObjectName(QStringLiteral("partitionDiskMapRow"));
        setProperty("cornerRadius", kDiskMapRowRadius);
        setProperty("rowSpacing", kDiskMapRowSpacing);
        setFrameShape(QFrame::NoFrame);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const bool selected = property("selected").toBool();
        const QColor selected_color(property("selectedColorValue").toString().isEmpty()
                                        ? palette().color(QPalette::Highlight)
                                        : property("selectedColorValue").toString());
        const QRectF panel =
            rect().adjusted(0, 0, -kTableDiskSeparatorWidth, -kTableDiskSeparatorWidth);
        QPainterPath panel_path;
        panel_path.addRoundedRect(panel, kDiskMapRowRadius, kDiskMapRowRadius);
        painter.fillPath(panel_path,
                         selected ? selected_color.lighter(kPartitionSegmentFillLightness)
                                  : palette().color(QPalette::Base));
        painter.setPen(
            QPen(selected ? selected_color : palette().color(QPalette::Mid),
                 selected ? kPartitionSegmentSelectedBorderWidth : kTableDiskSeparatorWidth));
        painter.drawPath(panel_path);
    }
};

QColor segmentFill(const QColor& color);

/// WCAG 2 relative luminance of @p color.
double relativeLuminance(const QColor& color) {
    constexpr double kLinearThreshold = 0.04045;
    constexpr double kLinearDivisor = 12.92;
    constexpr double kGammaOffset = 0.055;
    constexpr double kGammaScale = 1.055;
    constexpr double kGammaExponent = 2.4;
    constexpr double kRedWeight = 0.2126;
    constexpr double kGreenWeight = 0.7152;
    constexpr double kBlueWeight = 0.0722;
    const auto linear = [](double channel) {
        return channel <= kLinearThreshold
                   ? channel / kLinearDivisor
                   : std::pow((channel + kGammaOffset) / kGammaScale, kGammaExponent);
    };
    return (kRedWeight * linear(color.redF())) + (kGreenWeight * linear(color.greenF())) +
           (kBlueWeight * linear(color.blueF()));
}

/// WCAG 2 contrast ratio between two colors, 1 to 21.
double contrastRatio(const QColor& first, const QColor& second) {
    constexpr double kFlare = 0.05;
    const double a = relativeLuminance(first);
    const double b = relativeLuminance(second);
    return (std::max(a, b) + kFlare) / (std::min(a, b) + kFlare);
}

/// Text that reads on @p fill: whichever of the dark text and white contrasts more with it. The
/// palette's text color was white on the pale free-space fill in dark, and vanished, and a fixed
/// lightness cut-off put dark text on the darkened green and orange fills at 3.5:1.
QColor segmentLabelColor(const QColor& fill) {
    const QColor dark(QString::fromLatin1(ui::kColorTextPrimary));
    const QColor light(QString::fromLatin1(ui::kColorButtonTextOnTone));
    return contrastRatio(dark, fill) >= contrastRatio(light, fill) ? dark : light;
}

/// @p fill, darkened only as far as white text on it needs for WCAG AA, when neither the dark
/// text nor white reaches it as it is. A mid gray, the lightened unallocated shade, fails both.
QColor readableSegmentFill(const QColor& fill) {
    constexpr double kTextContrast = 4.5;
    constexpr int kDarkerStepPercent = 102;
    constexpr int kMaxDarkerSteps = 64;
    const QColor dark(QString::fromLatin1(ui::kColorTextPrimary));
    const QColor light(QString::fromLatin1(ui::kColorButtonTextOnTone));
    QColor adjusted = fill;
    for (int step = 0; step < kMaxDarkerSteps && contrastRatio(dark, adjusted) < kTextContrast &&
                       contrastRatio(light, adjusted) < kTextContrast;
         ++step) {
        adjusted = adjusted.darker(kDarkerStepPercent);
    }
    return adjusted;
}

/// The free-space shade of @p color, as every bar and the disk map draw it: one unallocated gray,
/// where the map drew #707d8d and the review bars #6a7685 (review 5, Z7).
QColor segmentFill(const QColor& color) {
    return readableSegmentFill(color.lighter(kPartitionSegmentFillLightness));
}

struct PartitionSegmentSpec {
    QString text;
    QString tooltip;
    QString color_role;
    QColor color;
    int used_percent{0};
    bool selected{false};
    std::function<void()> on_activated;
};

class PartitionSegmentWidget : public QWidget {
public:
    explicit PartitionSegmentWidget(PartitionSegmentSpec spec, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_text(std::move(spec.text))
        , m_color_role(std::move(spec.color_role))
        , m_color(std::move(spec.color))
        , m_used_percent(std::clamp(spec.used_percent, 0, kPartitionProgressMax))
        , m_selected(spec.selected) {
        setObjectName(QStringLiteral("partitionDiskMapSegment"));
        setProperty("cornerRadius", kPartitionSegmentRadius);
        setProperty("colorRole", m_color_role);
        setProperty("selected", m_selected);
        setProperty("outerColorRole", QStringLiteral("Neutral"));
        setProperty("innerColorRole", m_color_role);
        setProperty("innerColorValue", m_color.name());
        setToolTip(spec.tooltip);
        setAccessibleName(spec.tooltip);
        setAccessibleDescription(m_selected
                                     ? tr("Selected %1 partition map segment").arg(m_color_role)
                                     : tr("%1 partition map segment").arg(m_color_role));
        setMinimumSize(kPartitionSegmentMinWidth, kPartitionSegmentMinHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_on_activated = std::move(spec.on_activated);
        if (m_on_activated) {
            // Clicked, not tabbed to: the disk table is the keyboard route to the same targets,
            // and a click moves the keyboard focus there (selectTargetFromMap).
            setCursor(Qt::PointingHandCursor);
        }
    }

    [[nodiscard]] QSize sizeHint() const override {
        return {kPartitionSegmentMinWidth, kPartitionSegmentMinHeight};
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF outer =
            rect().adjusted(0, 0, -kTableDiskSeparatorWidth, -kTableDiskSeparatorWidth);
        QPainterPath outer_path;
        outer_path.addRoundedRect(outer, kPartitionSegmentRadius, kPartitionSegmentRadius);
        QLinearGradient fill(outer.topLeft(), outer.bottomLeft());
        fill.setColorAt(0, palette().color(QPalette::Base));
        fill.setColorAt(1, palette().color(QPalette::AlternateBase));
        painter.fillPath(outer_path, fill);
        painter.setPen(
            QPen(m_selected ? palette().color(QPalette::Highlight) : palette().color(QPalette::Mid),
                 m_selected ? kPartitionSegmentSelectedBorderWidth : kTableDiskSeparatorWidth));
        painter.drawPath(outer_path);

        const QRectF track(outer.left() + ui::kMarginSmall,
                           outer.top() + ui::kMarginSmall,
                           outer.width() - (ui::kMarginSmall * 2),
                           kPartitionSegmentTrackHeight);
        QPainterPath track_path;
        track_path.addRoundedRect(track, kPartitionSegmentRadius, kPartitionSegmentRadius);
        painter.fillPath(track_path, segmentFill(m_color));
        painter.setPen(
            QPen(m_color.darker(kPartitionSegmentBorderDarkness), kTableDiskSeparatorWidth));
        painter.drawPath(track_path);

        if (m_used_percent > 0) {
            QRectF used = track;
            used.setWidth(scaledExtent(static_cast<int>(track.width()),
                                       static_cast<uint64_t>(m_used_percent),
                                       kPartitionProgressMax));
            QPainterPath used_path;
            used_path.addRoundedRect(used, kPartitionSegmentRadius, kPartitionSegmentRadius);
            QLinearGradient used_fill(used.topLeft(), used.bottomLeft());
            used_fill.setColorAt(0, m_color.lighter());
            used_fill.setColorAt(1, m_color.darker(kPartitionSegmentTrackLightness));
            painter.fillPath(used_path, used_fill);
        }

        const QRect text_rect = outer
                                    .adjusted(ui::kMarginSmall,
                                              ui::kMarginSmall + kPartitionSegmentTrackHeight +
                                                  kPartitionSegmentLabelTopPad,
                                              -ui::kMarginSmall,
                                              -ui::kMarginTight)
                                    .toRect();
        const QString text =
            painter.fontMetrics().elidedText(m_text, Qt::ElideRight, text_rect.width());
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(text_rect, Qt::AlignCenter, text);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
            activate();
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    void activate() {
        if (m_on_activated) {
            m_on_activated();
        }
    }

    QString m_text;
    QString m_color_role;
    QColor m_color;
    int m_used_percent;
    bool m_selected;
    std::function<void()> m_on_activated;
};

struct DiskTileSpec {
    QString name;
    QString detail;
    QIcon icon;
    QString accessible;
    QColor color;
    bool selected{false};
    std::function<void()> on_activated;
};

class DiskTileWidget : public QWidget {
public:
    explicit DiskTileWidget(DiskTileSpec spec, QWidget* parent)
        : QWidget(parent)
        , m_name(std::move(spec.name))
        , m_detail(std::move(spec.detail))
        , m_icon(std::move(spec.icon))
        , m_color(std::move(spec.color))
        , m_selected(spec.selected)
        , m_on_activated(std::move(spec.on_activated)) {
        setObjectName(QStringLiteral("partitionDiskMapDiskTile"));
        setProperty("cornerRadius", kDiskMapRowRadius);
        setProperty("selected", m_selected);
        setProperty("selectedColorValue", m_color.name());
        setAccessibleName(std::move(spec.accessible));
        setFixedWidth(kDiskTileWidth);
        setMinimumHeight(kDiskTileMinHeight);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        if (m_on_activated) {
            // Clicked, not tabbed to, as a partition segment is.
            setCursor(Qt::PointingHandCursor);
        }
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF panel =
            rect().adjusted(0, 0, -kTableDiskSeparatorWidth, -kTableDiskSeparatorWidth);
        QPainterPath panel_path;
        panel_path.addRoundedRect(panel, kDiskMapRowRadius, kDiskMapRowRadius);
        QLinearGradient fill(panel.topLeft(), panel.bottomLeft());
        fill.setColorAt(0, palette().color(QPalette::Base));
        fill.setColorAt(1, palette().color(QPalette::AlternateBase));
        if (m_selected) {
            fill.setColorAt(0, m_color.lighter(kPartitionSegmentFillLightness));
            fill.setColorAt(1, palette().color(QPalette::AlternateBase));
        }
        painter.fillPath(panel_path, fill);
        painter.setPen(
            QPen(m_selected ? m_color : palette().color(QPalette::Mid),
                 m_selected ? kPartitionSegmentSelectedBorderWidth : kTableDiskSeparatorWidth));
        painter.drawPath(panel_path);

        const QRect icon_rect((width() - kDiskIconSize) / kCenteringDivisor,
                              ui::kMarginSmall,
                              kDiskIconSize,
                              kDiskIconSize);
        m_icon.paint(&painter, icon_rect, Qt::AlignCenter, QIcon::Normal, QIcon::On);

        auto font = painter.font();
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(palette().color(QPalette::Text));
        const QRect name_rect(0,
                              ui::kMarginSmall + kDiskIconSize + ui::kSpacingTight,
                              width(),
                              painter.fontMetrics().height());
        painter.drawText(name_rect, Qt::AlignCenter, m_name);

        font.setBold(false);
        painter.setFont(font);
        const QRect detail_rect(0,
                                name_rect.bottom() + ui::kSpacingTight,
                                width(),
                                height() - name_rect.bottom() - ui::kSpacingTight);
        painter.drawText(detail_rect, Qt::AlignHCenter | Qt::AlignTop, m_detail);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
            activate();
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    void activate() {
        if (m_on_activated) {
            m_on_activated();
        }
    }

    QString m_name;
    QString m_detail;
    QIcon m_icon;
    QColor m_color;
    bool m_selected;
    std::function<void()> m_on_activated;
};

/// The name the review bars (Apply, Copy Disk, Migrate OS) give a partition: its drive letter,
/// else what it is, else its number. "*:" said only that a partition had no letter, and the
/// 24 px floor gave the EFI and MSR slivers room to print it (review 4, RG5).
[[nodiscard]] QString reviewSegmentName(const PartitionInfoEx& partition) {
    if (partition.volume && !partition.volume->drive_letter.isEmpty()) {
        return QObject::tr("%1:").arg(partition.volume->drive_letter);
    }
    if (partition.is_efi) {
        return QStringLiteral("EFI");
    }
    if (partition.is_msr) {
        return QStringLiteral("MSR");
    }
    if (partition.is_recovery) {
        return QObject::tr("Recovery");
    }
    return QObject::tr("Partition %1").arg(partition.partition_number.value());
}

struct ClonePreviewSegment {
    QString label;
    uint64_t bytes{0};
    QColor color;
    int used_percent{0};
    /// The narrowest it is drawn, when wider than the bar's own minimum: room for its label.
    int min_px{0};
};

/// What a copy puts on a much larger target, as the Target bar draws it: one segment, wide enough
/// to name the disk it copies, then the space left. Each copied partition at the target's scale was
/// a 24 px sliver too narrow for any name (review 3, Copy Disk).
[[nodiscard]] QVector<ClonePreviewSegment> labelledCopySegments(const QFontMetrics& metrics,
                                                                const QString& label,
                                                                uint64_t source_bytes,
                                                                uint64_t target_bytes) {
    return {{.label = label,
             .bytes = source_bytes,
             .color = kPartitionColorGptPrimary,
             .used_percent = 0,
             .min_px = metrics.horizontalAdvance(label) + kCopySegmentLabelRoomPx},
            {.label = QObject::tr("Unallocated"),
             .bytes = target_bytes - source_bytes,
             .color = kPartitionColorUnallocated,
             .used_percent = 0,
             .min_px = 0}};
}

class CloneLayoutPreviewWidget : public QWidget {
public:
    explicit CloneLayoutPreviewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("diskCopyLayoutPreview"));
        setAccessibleName(QStringLiteral("Copy wizard source and target layout preview"));
        setMinimumHeight(kClonePreviewMinHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    /// @p plan: what Migrate OS would build. Left out for a copy, whose target mirrors the source.
    void configure(const PartitionDiskInfo* source_disk,
                   uint64_t target_bytes,
                   std::optional<OsMigrationPlan> plan = std::nullopt) {
        m_source_disk = source_disk;
        m_target_bytes = target_bytes;
        m_plan = std::move(plan);
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRect source_row(ui::kMarginSmall,
                               ui::kMarginSmall,
                               width() - (ui::kMarginSmall * 2),
                               kClonePreviewRowHeight);
        const QRect target_row(source_row.left(),
                               source_row.bottom() + ui::kSpacingMedium,
                               source_row.width(),
                               kClonePreviewRowHeight);
        drawPreviewRow(&painter, source_row, tr("Source"), sourceSegments(), sourceTotalBytes());
        drawPreviewRow(&painter,
                       target_row,
                       tr("Target"),
                       targetSegmentsFor(painter.fontMetrics(), barRect(target_row).width()),
                       targetTotalBytes());
    }

public:
    /// The Target bar's segments as drawn on a bar @p bar_width wide in @p metrics' font.
    [[nodiscard]] QVector<ClonePreviewSegment> targetSegmentsFor(const QFontMetrics& metrics,
                                                                 int bar_width) const {
        QVector<ClonePreviewSegment> segments = targetSegments();
        const uint64_t source_bytes = sourceTotalBytes();
        const uint64_t target_bytes = targetTotalBytes();
        if (m_plan || (m_source_disk == nullptr) || target_bytes <= source_bytes) {
            return segments;
        }
        QStringList names;
        for (const auto& segment : segments) {
            names.append(segment.label);
        }
        // Every copied partition can be named where it lands: draw them one by one.
        if (shownLabels(metrics, segments, target_bytes, bar_width) == names) {
            return segments;
        }
        return labelledCopySegments(metrics,
                                    tr("Copy of Disk %1").arg(m_source_disk->disk_number.value()),
                                    source_bytes,
                                    target_bytes);
    }

    /// Where a row's bar is drawn.
    [[nodiscard]] static QRect barRect(const QRect& row) {
        const QRect bar(row.left() + kClonePreviewLabelWidth + kClonePreviewTitleGap,
                        row.top() + ((row.height() - kClonePreviewBarHeight) / 2),
                        row.width() - kClonePreviewLabelWidth - kClonePreviewTitleGap,
                        kClonePreviewBarHeight);
        return bar;
    }

    /// The labels the segments of @p segments show on a bar @p bar_width wide, in order: empty
    /// where a segment has no room for its name.
    [[nodiscard]] static QStringList shownLabels(const QFontMetrics& metrics,
                                                 const QVector<ClonePreviewSegment>& segments,
                                                 uint64_t total_bytes,
                                                 int bar_width) {
        QStringList labels;
        const auto spans = segmentTrackSpans(segments, total_bytes, bar_width);
        for (qsizetype i = 0; i < segments.size() && i < spans.size(); ++i) {
            labels.append(labelThatFits(
                metrics, segments.at(i).label, spans.at(i).second - kSegmentLabelInsetPx));
        }
        return labels;
    }

private:
    [[nodiscard]] static QVector<QPair<int, int>> segmentTrackSpans(
        const QVector<ClonePreviewSegment>& segments, uint64_t total_bytes, int bar_width) {
        QVector<uint64_t> sizes;
        QVector<int> floors;
        sizes.reserve(segments.size());
        floors.reserve(segments.size());
        for (const auto& segment : segments) {
            sizes.append(segment.bytes);
            floors.append(std::max(kMinimumSegmentPixels, segment.min_px));
        }
        return segmentSpansOver(sizes, total_bytes, bar_width, floors);
    }

    [[nodiscard]] uint64_t sourceTotalBytes() const {
        return (m_source_disk != nullptr) ? m_source_disk->size_bytes : 0;
    }

    [[nodiscard]] uint64_t targetTotalBytes() const {
        return m_target_bytes == 0 ? sourceTotalBytes() : m_target_bytes;
    }

    [[nodiscard]] QVector<ClonePreviewSegment> sourceSegments() const {
        QVector<ClonePreviewSegment> segments;
        if (m_source_disk == nullptr) {
            return segments;
        }
        for (const auto& partition : m_source_disk->partitions) {
            segments.append(partitionSegment(partition));
        }
        for (const auto& region : m_source_disk->unallocated_regions) {
            segments.append({.label = tr("Unallocated"),
                             .bytes = region.size_bytes,
                             .color = kPartitionColorUnallocated,
                             .used_percent = 0});
        }
        return segments;
    }

    [[nodiscard]] QVector<ClonePreviewSegment> migrationTargetSegments() const {
        if (!m_plan->canRun()) {
            return {{.label = tr("Blocked"),
                     .bytes = m_target_bytes,
                     .color = QColor(QString::fromLatin1(ui::kColorError)),
                     .used_percent = 0}};
        }
        QVector<ClonePreviewSegment> segments;
        for (const auto& entry : m_plan->partitions) {
            const auto source_partition =
                std::ranges::find(m_source_disk->partitions,
                                  entry.source_number,
                                  [](const PartitionInfoEx& partition) {
                                      return partition.partition_number.value();
                                  });
            auto segment = partitionSegment(*source_partition);
            segment.bytes = entry.final_size;
            segments.append(segment);
        }
        return segments;
    }

    [[nodiscard]] QVector<ClonePreviewSegment> targetSegments() const {
        if (m_plan && m_source_disk != nullptr) {
            return migrationTargetSegments();
        }
        const uint64_t source_bytes = sourceTotalBytes();
        const uint64_t target_bytes = targetTotalBytes();
        if (target_bytes != 0 && source_bytes > target_bytes) {
            return {{.label = tr("Target too small"),
                     .bytes = target_bytes,
                     .color = QColor(QString::fromLatin1(ui::kColorError)),
                     .used_percent = 0}};
        }
        auto segments = sourceSegments();
        if (target_bytes > source_bytes) {
            segments.append({.label = tr("Unallocated"),
                             .bytes = target_bytes - source_bytes,
                             .color = kPartitionColorUnallocated,
                             .used_percent = 0});
        }
        return segments;
    }

    [[nodiscard]] ClonePreviewSegment partitionSegment(const PartitionInfoEx& partition) const {
        // The disk map's partition color: the success green lightened to a neon no token names.
        const QColor color = kPartitionColorGptPrimary;
        const QString label = reviewSegmentName(partition);
        // Wide enough for its name while the bar has room: at the bars' 24 px floor only "EFI"
        // fitted, and MSR and Recovery were unnamed slivers (review 5, RG5).
        return {.label = label,
                .bytes = partition.size_bytes,
                .color = color,
                .used_percent = partitionUsedPercent(partition),
                .min_px = fontMetrics().horizontalAdvance(label) + kCopySegmentLabelRoomPx};
    }

    [[nodiscard]] static int partitionUsedPercent(const PartitionInfoEx& partition) {
        if (!partition.volume || partition.volume->total_bytes == 0 ||
            partition.volume->total_bytes < partition.volume->free_bytes) {
            return 0;
        }
        const auto used = partition.volume->total_bytes - partition.volume->free_bytes;
        return usedPercentForBytes(used, partition.volume->total_bytes);
    }

    void drawPreviewRow(QPainter* painter,
                        const QRect& row,
                        const QString& title,
                        const QVector<ClonePreviewSegment>& segments,
                        uint64_t total_bytes) {
        painter->setPen(palette().color(QPalette::Text));
        painter->drawText(
            row.left(), row.top(), kClonePreviewLabelWidth, row.height(), Qt::AlignVCenter, title);
        drawSegmentTrack(painter, barRect(row), segments, total_bytes);
    }

    void drawSegmentTrack(QPainter* painter,
                          const QRect& bar,
                          const QVector<ClonePreviewSegment>& segments,
                          uint64_t total_bytes) {
        QPainterPath track_path;
        track_path.addRoundedRect(bar, kPartitionSegmentRadius, kPartitionSegmentRadius);
        painter->fillPath(track_path, palette().color(QPalette::AlternateBase));
        // None too narrow to see, as in the Apply review's bars: on a 256 GB disk the 3 GB and
        // 2 GB partitions were slivers (review 3).
        const auto spans = segmentTrackSpans(segments, total_bytes, bar.width());
        for (qsizetype i = 0; i < segments.size() && i < spans.size(); ++i) {
            const QRect segment_rect(
                bar.left() + spans.at(i).first, bar.top(), spans.at(i).second, bar.height());
            drawSegment(painter, segment_rect, segments.at(i));
        }
        // A line between neighbors: partitions share one color here, and EFI and MSR, or E: and
        // F:, read as one block (review 5, Z7). In the application's base color: inside a wizard
        // page the style sheet makes this widget's own Base transparent, and the line drew nothing.
        const QColor divider = QApplication::palette().color(QPalette::Base);
        for (qsizetype i = 1; i < segments.size() && i < spans.size(); ++i) {
            painter->fillRect(QRect(bar.left() + spans.at(i).first,
                                    bar.top(),
                                    kSegmentDividerWidth,
                                    bar.height()),
                              divider);
        }
        painter->setPen(QPen(palette().color(QPalette::Mid), kTableDiskSeparatorWidth));
        painter->drawPath(track_path);
    }

    void drawSegment(QPainter* painter, const QRect& rect, const ClonePreviewSegment& segment) {
        if (rect.width() <= 0) {
            return;
        }
        const QColor fill = segmentFill(segment.color);
        painter->fillRect(rect, fill);
        if (segment.used_percent > 0) {
            QRect used = rect;
            used.setWidth(scaledExtent(
                rect.width(), static_cast<uint64_t>(segment.used_percent), kPartitionProgressMax));
            painter->fillRect(used, segment.color.darker(kPartitionSegmentTrackLightness));
        }
        // A sliver too narrow for its name draws none, not ": ." (review 2, F32).
        const QRect text_rect = rect.adjusted(ui::kSpacingTight, 0, -ui::kSpacingTight, 0);
        painter->setPen(segmentLabelColor(fill));
        painter->drawText(text_rect,
                          Qt::AlignCenter,
                          labelThatFits(painter->fontMetrics(), segment.label, text_rect.width()));
    }

    const PartitionDiskInfo* m_source_disk{nullptr};
    uint64_t m_target_bytes{0};
    std::optional<OsMigrationPlan> m_plan;
};

struct ApplyDiffSegment {
    QString label;
    uint64_t offset{0};
    uint64_t bytes{0};
    QColor color;
    int used_percent{0};
    int partition_number{0};
    bool unallocated{false};
    bool changed{false};
};

/// The colors one before/after segment is painted in: a changed segment in its full color, an
/// unchanged one lighter, and a label that reads on that fill. Painting and the test hook both ask
/// here, so what the test checks is what is drawn.
struct ApplyDiffSegmentPaint {
    QColor fill;
    QColor label;
};

[[nodiscard]] ApplyDiffSegmentPaint applyDiffSegmentPaint(const ApplyDiffSegment& segment) {
    const QColor fill = readableSegmentFill(
        segment.changed ? segment.color : segment.color.lighter(kPartitionSegmentFillLightness));
    return {.fill = fill, .label = segmentLabelColor(fill)};
}

[[nodiscard]] auto findApplyPartitionSegment(QVector<ApplyDiffSegment>* segments,
                                             int partition_number) {
    return std::ranges::find_if(*segments, [partition_number](const auto& segment) {
        return !segment.unallocated && segment.partition_number == partition_number;
    });
}

struct FreeSpanGeometry {
    uint64_t prefix_bytes{0};
    uint64_t new_end{0};
    uint64_t trailing_bytes{0};
};

[[nodiscard]] std::optional<FreeSpanGeometry> splitFreeSpanGeometry(const ApplyDiffSegment& segment,
                                                                    uint64_t offset,
                                                                    uint64_t size) {
    if (!segment.unallocated || offset < segment.offset ||
        segment.bytes > std::numeric_limits<uint64_t>::max() - segment.offset) {
        return std::nullopt;
    }
    const uint64_t prefix_bytes = offset - segment.offset;
    if (prefix_bytes > segment.bytes || size > segment.bytes - prefix_bytes) {
        return std::nullopt;
    }
    const auto new_end = checkedPanelAdd(offset, size);
    if (!new_end.has_value()) {
        return std::nullopt;
    }
    return FreeSpanGeometry{.prefix_bytes = prefix_bytes,
                            .new_end = *new_end,
                            .trailing_bytes = segment.bytes - prefix_bytes - size};
}

class ApplyLayoutDiffWidget : public QWidget {
public:
    explicit ApplyLayoutDiffWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("partitionApplyLayoutDiffPreview"));
        setAccessibleName(QStringLiteral("Queued partition layout before and after preview"));
        setMinimumHeight(kApplyDiffPreviewMinHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void configure(PartitionInventory inventory, QVector<PartitionOperation> operations) {
        m_inventory = std::move(inventory);
        m_operations = std::move(operations);
        updateGeometry();
        update();
    }

    [[nodiscard]] QSize sizeHint() const override {
        return {kApplyReviewDialogMinWidth, kApplyDiffPreviewMinHeight};
    }

#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
    [[nodiscard]] static QJsonArray segmentsForTest(const QVector<ApplyDiffSegment>& segments) {
        QJsonArray result;
        std::ranges::for_each(segments, [&result](const ApplyDiffSegment& segment) {
            result.append(QJsonObject{
                {QStringLiteral("label"), segment.label},
                {QStringLiteral("offset"), QString::number(segment.offset)},
                {QStringLiteral("bytes"), QString::number(segment.bytes)},
                {QStringLiteral("unallocated"), segment.unallocated},
                {QStringLiteral("color"), segment.color.name()},
                {QStringLiteral("label_color"), applyDiffSegmentPaint(segment).label.name()},
                {QStringLiteral("fill"), applyDiffSegmentPaint(segment).fill.name()},
            });
        });
        return result;
    }

    [[nodiscard]] QJsonArray queuedSegmentsForTest(const PartitionDiskInfo& disk) const {
        return segmentsForTest(queuedSegments(disk));
    }

    [[nodiscard]] QJsonArray consumedFreeSpanForTest(uint64_t segment_offset,
                                                     uint64_t segment_bytes,
                                                     uint64_t consume_offset,
                                                     uint64_t consume_bytes) const {
        QVector<ApplyDiffSegment> segments{{.label = tr("Free"),
                                            .offset = segment_offset,
                                            .bytes = segment_bytes,
                                            .color = segmentUnallocatedColor(),
                                            .used_percent = 0,
                                            .partition_number = 0,
                                            .unallocated = true,
                                            .changed = false}};
        consumeFreeSpan(&segments, consume_offset, consume_bytes);
        return segmentsForTest(segments);
    }
#endif

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().color(QPalette::Base));
        if (m_inventory.disks.isEmpty() || m_operations.isEmpty()) {
            drawPlaceholder(&painter);
            return;
        }

        int top = ui::kMarginSmall;
        for (const auto& disk : affectedDisks()) {
            const int disk_height = (kApplyDiffPreviewRowHeight * kApplyDiffPreviewRowCount) +
                                    ui::kSpacingSmall;
            const QRect disk_rect(ui::kMarginSmall,
                                  top,
                                  width() - (ui::kMarginSmall * kHorizontalMarginCount),
                                  disk_height);
            drawDiskDiff(&painter, disk_rect, disk);
            top += disk_height + ui::kSpacingMedium;
            if (top > height()) {
                break;
            }
        }
    }

private:
    [[nodiscard]] QVector<PartitionDiskInfo> affectedDisks() const {
        QVector<PartitionDiskInfo> disks;
        for (const auto& disk : m_inventory.disks) {
            const bool affected = std::ranges::any_of(m_operations, [&disk](const auto& op) {
                return op.target.disk_number == disk.disk_number;
            });
            if (affected) {
                disks.append(disk);
            }
        }
        return disks;
    }

    void drawPlaceholder(QPainter* painter) {
        painter->setPen(palette().color(QPalette::PlaceholderText));
        painter->drawText(rect().adjusted(ui::kMarginSmall,
                                          ui::kMarginSmall,
                                          -ui::kMarginSmall,
                                          -ui::kMarginSmall),
                          Qt::AlignCenter,
                          tr("Queue operations to preview layout changes"));
    }

    void drawDiskDiff(QPainter* painter, const QRect& rect, const PartitionDiskInfo& disk) {
        painter->setPen(palette().color(QPalette::Text));
        painter->drawText(rect.left(),
                          rect.top(),
                          kApplyDiffPreviewTitleWidth,
                          kApplyDiffPreviewRowHeight,
                          Qt::AlignVCenter,
                          tr("Disk %1").arg(disk.disk_number.value()));
        drawTrack(painter,
                  QRect(rect.left() + kApplyDiffPreviewTitleWidth,
                        rect.top(),
                        rect.width() - kApplyDiffPreviewTitleWidth,
                        kApplyDiffPreviewRowHeight),
                  currentSegments(disk),
                  disk.size_bytes,
                  tr("Before"));
        drawTrack(painter,
                  QRect(rect.left() + kApplyDiffPreviewTitleWidth,
                        rect.top() + kApplyDiffPreviewRowHeight + ui::kSpacingSmall,
                        rect.width() - kApplyDiffPreviewTitleWidth,
                        kApplyDiffPreviewRowHeight),
                  queuedSegments(disk),
                  disk.size_bytes,
                  tr("After"));
    }

    [[nodiscard]] QVector<ApplyDiffSegment> currentSegments(const PartitionDiskInfo& disk) const {
        QVector<ApplyDiffSegment> segments;
        for (const auto& partition : disk.partitions) {
            segments.append(
                {.label = reviewSegmentName(partition),
                 .offset = partition.offset_bytes,
                 .bytes = partition.size_bytes,
                 .color = segmentPartitionColor(partition),
                 .used_percent = segmentUsedPercent(partition),
                 .partition_number = static_cast<int>(partition.partition_number.value()),
                 .unallocated = false,
                 .changed = false});
        }
        for (const auto& region : disk.unallocated_regions) {
            segments.append({.label = tr("Free"),
                             .offset = region.offset_bytes,
                             .bytes = region.size_bytes,
                             .color = segmentUnallocatedColor(),
                             .used_percent = 0,
                             .partition_number = 0,
                             .unallocated = true,
                             .changed = false});
        }
        sortSegments(&segments);
        return segments;
    }

    // The disk map's colors, so the review shows the disk as the map does.
    [[nodiscard]] static QColor segmentPartitionColor(const PartitionInfoEx& /*partition*/) {
        return kPartitionColorGptPrimary;
    }

    [[nodiscard]] static QColor segmentUnallocatedColor() { return kPartitionColorUnallocated; }

    [[nodiscard]] static int segmentUsedPercent(const PartitionInfoEx& partition) {
        if (!partition.volume || partition.volume->total_bytes == 0 ||
            partition.volume->total_bytes < partition.volume->free_bytes) {
            return 0;
        }
        const auto used = partition.volume->total_bytes - partition.volume->free_bytes;
        return usedPercentForBytes(used, partition.volume->total_bytes);
    }

    [[nodiscard]] QVector<ApplyDiffSegment> queuedSegments(const PartitionDiskInfo& disk) const {
        auto segments = currentSegments(disk);
        for (const auto& operation : m_operations) {
            if (operation.target.disk_number != disk.disk_number) {
                continue;
            }
            applyOperationPreview(operation, disk, &segments);
        }
        return segments;
    }

    void applyOperationPreview(const PartitionOperation& operation,
                               const PartitionDiskInfo& disk,
                               QVector<ApplyDiffSegment>* segments) const {
        if (operation.type == PartitionOperationType::Create) {
            previewCreate(operation, segments);
            return;
        }
        if (operation.type == PartitionOperationType::RestoreRecoveredPartition) {
            previewRecoveredPartition(operation, segments);
            return;
        }
        if (operation.type == PartitionOperationType::Delete) {
            markPartition(segments,
                          operation.target.partition_number.value(),
                          tr("Delete"),
                          segmentUnallocatedColor(),
                          true);
            return;
        }
        if (operation.type == PartitionOperationType::Resize) {
            resizePartition(operation, segments);
            return;
        }
        if (operation.type == PartitionOperationType::MovePartition) {
            movePartition(operation, segments);
            return;
        }
        if (operation.type == PartitionOperationType::AllocateFreeSpace) {
            allocateFreeSpace(operation, segments);
            return;
        }
        if (operation.type == PartitionOperationType::Split) {
            splitPartition(operation, segments);
            return;
        }
        if (operation.type == PartitionOperationType::Merge) {
            mergePartition(operation, disk, segments);
            return;
        }
        if (isWholeDiskLayoutRewrite(operation.type)) {
            *segments = {wholeDiskChange(operation, disk)};
            return;
        }
        markPartition(segments,
                      operation.target.partition_number.value(),
                      toDisplayString(operation.type),
                      QColor(QString::fromLatin1(ui::kColorWarning)),
                      false);
        sortSegments(segments);
    }

    [[nodiscard]] static bool isWholeDiskLayoutRewrite(PartitionOperationType type) {
        return type == PartitionOperationType::InitializeDisk ||
               type == PartitionOperationType::DeleteAllPartitions ||
               type == PartitionOperationType::CloneDisk ||
               type == PartitionOperationType::RestoreImage ||
               type == PartitionOperationType::MigrateOs ||
               type == PartitionOperationType::WipeDisk;
    }

    void previewCreate(const PartitionOperation& operation,
                       QVector<ApplyDiffSegment>* segments) const {
        const uint64_t offset = operation.target.offset_bytes;
        const uint64_t size = jsonUInt64(operation.payload, QStringLiteral("size_bytes"));
        if (size == 0) {
            return;
        }
        replaceFreeSpan(segments, offset, size, tr("New"), kPartitionColorGptPrimary);
    }

    void previewRecoveredPartition(const PartitionOperation& operation,
                                   QVector<ApplyDiffSegment>* segments) const {
        const uint64_t offset = jsonUInt64(operation.payload, QStringLiteral("offset_bytes"));
        const uint64_t size = jsonUInt64(operation.payload, QStringLiteral("size_bytes"));
        if (size == 0) {
            return;
        }
        replaceFreeSpan(segments,
                        offset,
                        size,
                        tr("Recovered"),
                        QColor(QString::fromLatin1(ui::kColorWarning)));
    }

    void resizePartition(const PartitionOperation& operation,
                         QVector<ApplyDiffSegment>* segments) const {
        const uint64_t target_size = jsonUInt64(operation.payload,
                                                QStringLiteral("target_size_bytes"));
        if (target_size == 0) {
            return;
        }
        auto segment_it = findApplyPartitionSegment(
            segments, static_cast<int>(operation.target.partition_number.value()));
        if (segment_it == segments->end()) {
            return;
        }
        auto segment = *segment_it;
        const uint64_t previous_size = segment.bytes;
        const auto previous_end = checkedPanelAdd(segment.offset, previous_size);
        const auto target_end = checkedPanelAdd(segment.offset, target_size);
        if (!previous_end.has_value() || !target_end.has_value()) {
            return;
        }
        if (target_size > previous_size) {
            const uint64_t growth = target_size - previous_size;
            const bool growth_fits =
                std::ranges::any_of(*segments, [previous_end, growth](const auto& candidate) {
                    return splitFreeSpanGeometry(candidate, *previous_end, growth).has_value();
                });
            if (!growth_fits) {
                return;
            }
        }
        segment.bytes = target_size;
        segment.label = target_size > previous_size ? tr("Extended") : tr("Shrunk");
        segment.changed = true;
        *segment_it = segment;
        if (target_size > previous_size) {
            consumeFreeSpan(segments, *previous_end, target_size - previous_size);
        } else if (target_size < previous_size) {
            segments->append({.label = tr("Free"),
                              .offset = *target_end,
                              .bytes = previous_size - target_size,
                              .color = segmentUnallocatedColor(),
                              .used_percent = 0,
                              .partition_number = 0,
                              .unallocated = true,
                              .changed = true});
        }
        sortSegments(segments);
    }

    void movePartition(const PartitionOperation& operation,
                       QVector<ApplyDiffSegment>* segments) const {
        const uint64_t target_offset = jsonUInt64(operation.payload,
                                                  QStringLiteral("target_offset_bytes"));
        const uint64_t target_size = jsonUInt64(operation.payload,
                                                QStringLiteral("target_size_bytes"));
        if (target_size == 0) {
            return;
        }

        uint64_t old_offset = 0;
        uint64_t old_size = 0;
        bool found = false;
        for (auto& segment : *segments) {
            if (segment.unallocated ||
                segment.partition_number !=
                    static_cast<int>(operation.target.partition_number.value())) {
                continue;
            }
            old_offset = segment.offset;
            old_size = segment.bytes;
            segment.offset = target_offset;
            segment.bytes = target_size;
            segment.label = tr("Moved");
            segment.changed = true;
            found = true;
            break;
        }
        if (!found) {
            return;
        }

        subtractAllocatedSpan(segments, target_offset, target_size);
        const uint64_t old_end = saturatingAdd(old_offset, old_size);
        const uint64_t target_end = saturatingAdd(target_offset, target_size);
        if (old_offset < std::min(target_offset, old_end)) {
            segments->append({.label = tr("Free"),
                              .offset = old_offset,
                              .bytes = std::min(target_offset, old_end) - old_offset,
                              .color = segmentUnallocatedColor(),
                              .used_percent = 0,
                              .partition_number = 0,
                              .unallocated = true,
                              .changed = true});
        }
        if (target_end < old_end) {
            segments->append({.label = tr("Free"),
                              .offset = target_end,
                              .bytes = old_end - target_end,
                              .color = segmentUnallocatedColor(),
                              .used_percent = 0,
                              .partition_number = 0,
                              .unallocated = true,
                              .changed = true});
        }
        sortSegments(segments);
    }

    void allocateFreeSpace(const PartitionOperation& operation,
                           QVector<ApplyDiffSegment>* segments) const {
        const uint64_t amount = jsonUInt64(operation.payload, QStringLiteral("bytes_to_allocate"));
        const int donor_number = static_cast<int>(
            jsonUInt64(operation.payload, QStringLiteral("source_partition_number")));
        if (amount == 0 || donor_number == 0) {
            return;
        }
        for (auto& segment : *segments) {
            if (segment.unallocated) {
                continue;
            }
            if (segment.partition_number ==
                static_cast<int>(operation.target.partition_number.value())) {
                segment.bytes = saturatingAdd(segment.bytes, amount);
                segment.label = tr("Allocated");
                segment.changed = true;
            } else if (segment.partition_number == donor_number && segment.bytes > amount) {
                segment.offset = saturatingAdd(segment.offset, amount);
                segment.bytes -= amount;
                segment.label = tr("Donor restored");
                segment.changed = true;
            }
        }
        sortSegments(segments);
    }

    void splitPartition(const PartitionOperation& operation,
                        QVector<ApplyDiffSegment>* segments) const {
        const uint64_t first_size = jsonUInt64(operation.payload,
                                               QStringLiteral("first_size_bytes"));
        for (qsizetype i = 0; i < segments->size(); ++i) {
            auto segment = segments->at(i);
            if (segment.unallocated ||
                segment.partition_number !=
                    static_cast<int>(operation.target.partition_number.value()) ||
                first_size == 0 || first_size >= segment.bytes) {
                continue;
            }
            const uint64_t original_size = segment.bytes;
            const auto original_end = checkedPanelAdd(segment.offset, original_size);
            const auto second_offset = checkedPanelAdd(segment.offset, first_size);
            if (!original_end.has_value() || !second_offset.has_value()) {
                return;
            }
            segment.bytes = first_size;
            segment.label = tr("Split A");
            segment.changed = true;
            const ApplyDiffSegment second{.label = tr("Split B"),
                                          .offset = *second_offset,
                                          .bytes = original_size - first_size,
                                          .color = QColor(QString::fromLatin1(ui::kColorSuccess)),
                                          .used_percent = 0,
                                          .partition_number = 0,
                                          .unallocated = false,
                                          .changed = true};
            (*segments)[i] = segment;
            segments->insert(i + 1, second);
            return;
        }
    }

    void subtractAllocatedSpan(QVector<ApplyDiffSegment>* segments,
                               uint64_t offset,
                               uint64_t size) const {
        const uint64_t end = saturatingAdd(offset, size);
        for (qsizetype i = segments->size() - 1; i >= 0; --i) {
            const auto segment = segments->at(i);
            if (!segment.unallocated) {
                continue;
            }
            const uint64_t segment_end = saturatingAdd(segment.offset, segment.bytes);
            if (offset >= segment_end || end <= segment.offset) {
                continue;
            }

            QVector<ApplyDiffSegment> replacement;
            if (segment.offset < offset) {
                replacement.append({.label = tr("Free"),
                                    .offset = segment.offset,
                                    .bytes = offset - segment.offset,
                                    .color = segmentUnallocatedColor(),
                                    .used_percent = 0,
                                    .partition_number = 0,
                                    .unallocated = true,
                                    .changed = segment.changed});
            }
            if (end < segment_end) {
                replacement.append({.label = tr("Free"),
                                    .offset = end,
                                    .bytes = segment_end - end,
                                    .color = segmentUnallocatedColor(),
                                    .used_percent = 0,
                                    .partition_number = 0,
                                    .unallocated = true,
                                    .changed = segment.changed});
            }
            segments->removeAt(i);
            for (qsizetype j = replacement.size() - 1; j >= 0; --j) {
                segments->insert(i, replacement.at(j));
            }
        }
    }

    void mergePartition(const PartitionOperation& operation,
                        const PartitionDiskInfo& disk,
                        QVector<ApplyDiffSegment>* segments) const {
        const auto source_number = static_cast<int>(
            jsonUInt64(operation.payload, QStringLiteral("source_partition_number")));
        const auto* source = findPartition(disk, static_cast<uint32_t>(source_number));
        const int target_number = static_cast<int>(operation.target.partition_number.value());
        if (source == nullptr || source_number == target_number) {
            return;
        }
        auto target_it = findApplyPartitionSegment(segments, target_number);
        auto source_it = findApplyPartitionSegment(segments, source_number);
        if (target_it == segments->end() || source_it == segments->end()) {
            return;
        }
        const auto merged_size = checkedPanelAdd(target_it->bytes, source->size_bytes);
        if (!merged_size.has_value()) {
            return;
        }
        target_it->bytes = *merged_size;
        target_it->label = tr("Merged");
        target_it->changed = true;
        source_it->label = tr("Merged out");
        source_it->color = segmentUnallocatedColor();
        source_it->unallocated = true;
        source_it->changed = true;
    }

    void replaceFreeSpan(QVector<ApplyDiffSegment>* segments,
                         uint64_t offset,
                         uint64_t size,
                         const QString& label,
                         const QColor& color) const {
        for (qsizetype i = 0; i < segments->size(); ++i) {
            const auto segment = segments->at(i);
            const auto geometry = splitFreeSpanGeometry(segment, offset, size);
            if (!geometry) {
                continue;
            }
            QVector<ApplyDiffSegment> replacement;
            if (geometry->prefix_bytes > 0) {
                replacement.append({.label = tr("Free"),
                                    .offset = segment.offset,
                                    .bytes = geometry->prefix_bytes,
                                    .color = segmentUnallocatedColor(),
                                    .used_percent = 0,
                                    .partition_number = 0,
                                    .unallocated = true,
                                    .changed = false});
            }
            replacement.append({.label = label,
                                .offset = offset,
                                .bytes = size,
                                .color = color,
                                .used_percent = 0,
                                .partition_number = 0,
                                .unallocated = false,
                                .changed = true});
            if (geometry->trailing_bytes > 0) {
                replacement.append({.label = tr("Free"),
                                    .offset = geometry->new_end,
                                    .bytes = geometry->trailing_bytes,
                                    .color = segmentUnallocatedColor(),
                                    .used_percent = 0,
                                    .partition_number = 0,
                                    .unallocated = true,
                                    .changed = false});
            }
            segments->removeAt(i);
            for (qsizetype j = replacement.size() - 1; j >= 0; --j) {
                segments->insert(i, replacement.at(j));
            }
            return;
        }
    }

    bool consumeFreeSpan(QVector<ApplyDiffSegment>* segments,
                         uint64_t offset,
                         uint64_t size) const {
        if (size == 0) {
            return true;
        }
        for (qsizetype i = 0; i < segments->size(); ++i) {
            auto segment = segments->at(i);
            const auto consumed_geometry = splitFreeSpanGeometry(segment, offset, size);
            if (!consumed_geometry) {
                continue;
            }
            if (consumed_geometry->prefix_bytes == 0 && consumed_geometry->trailing_bytes == 0) {
                segments->removeAt(i);
                return true;
            }
            if (consumed_geometry->prefix_bytes == 0) {
                segment.offset = consumed_geometry->new_end;
                segment.bytes = consumed_geometry->trailing_bytes;
                (*segments)[i] = segment;
                return true;
            }
            if (consumed_geometry->trailing_bytes == 0) {
                segment.bytes = consumed_geometry->prefix_bytes;
                (*segments)[i] = segment;
                return true;
            }
            const ApplyDiffSegment after{.label = tr("Free"),
                                         .offset = consumed_geometry->new_end,
                                         .bytes = consumed_geometry->trailing_bytes,
                                         .color = segmentUnallocatedColor(),
                                         .used_percent = 0,
                                         .partition_number = 0,
                                         .unallocated = true,
                                         .changed = false};
            segment.bytes = consumed_geometry->prefix_bytes;
            (*segments)[i] = segment;
            segments->insert(i + 1, after);
            return true;
        }
        return false;
    }

    void markPartition(QVector<ApplyDiffSegment>* segments,
                       uint32_t partition_number,
                       const QString& label,
                       const QColor& color,
                       bool unallocated) const {
        for (auto& segment : *segments) {
            if (!segment.unallocated &&
                segment.partition_number == static_cast<int>(partition_number)) {
                segment.label = label;
                segment.color = color;
                segment.unallocated = unallocated;
                segment.changed = true;
                return;
            }
        }
    }

    [[nodiscard]] ApplyDiffSegment wholeDiskChange(const PartitionOperation& operation,
                                                   const PartitionDiskInfo& disk) const {
        const bool leaves_free_space = operation.type == PartitionOperationType::InitializeDisk ||
                                       operation.type ==
                                           PartitionOperationType::DeleteAllPartitions;
        return {.label = toDisplayString(operation.type),
                .offset = 0,
                .bytes = disk.size_bytes,
                .color = leaves_free_space ? segmentUnallocatedColor()
                                           : QColor(QString::fromLatin1(ui::kColorWarning)),
                .used_percent = 0,
                .partition_number = 0,
                .unallocated = leaves_free_space,
                .changed = true};
    }

    [[nodiscard]] static const PartitionInfoEx* findPartition(const PartitionDiskInfo& disk,
                                                              uint32_t partition_number) {
        const auto it = std::ranges::find_if(disk.partitions,

                                             [partition_number](const auto& partition) {
                                                 return partition.partition_number.value() ==
                                                        partition_number;
                                             });
        return it == disk.partitions.cend() ? nullptr : &(*it);
    }

    static void sortSegments(QVector<ApplyDiffSegment>* segments) {
        std::ranges::sort(*segments,
                          [](const auto& a, const auto& b) { return a.offset < b.offset; });
    }

    void drawTrack(QPainter* painter,
                   const QRect& rect,
                   const QVector<ApplyDiffSegment>& segments,
                   uint64_t total_bytes,
                   const QString& label) {
        painter->setPen(palette().color(QPalette::Text));
        painter->drawText(rect.left(),
                          rect.top(),
                          kApplyDiffPreviewTitleWidth,
                          rect.height(),
                          Qt::AlignVCenter,
                          label);
        const QRect track(rect.left() + kApplyDiffPreviewTitleWidth,
                          rect.top() + ui::kSpacingTight,
                          rect.width() - kApplyDiffPreviewTitleWidth,
                          rect.height() - (ui::kSpacingTight * 2));
        painter->fillRect(track, palette().color(QPalette::AlternateBase));
        // In disk order, none too narrow to see.
        QVector<ApplyDiffSegment> ordered = segments;
        std::ranges::stable_sort(ordered, [](const auto& lhs, const auto& rhs) {
            return lhs.offset < rhs.offset;
        });
        QVector<uint64_t> sizes;
        sizes.reserve(ordered.size());
        for (const auto& segment : ordered) {
            sizes.append(segment.bytes);
        }
        const auto spans =
            segmentSpansOver(sizes, total_bytes, track.width(), kMinimumSegmentPixels);
        for (qsizetype index = 0; index < ordered.size(); ++index) {
            const auto& segment = ordered.at(index);
            const int x = track.left() + spans.at(index).first;
            const int width = spans.at(index).second;
            QRect segment_rect(x, track.top(), width, track.height());
            segment_rect = segment_rect.intersected(track);
            if (segment_rect.isEmpty()) {
                continue;
            }
            const ApplyDiffSegmentPaint paint = applyDiffSegmentPaint(segment);
            painter->fillRect(segment_rect, paint.fill);
            if (segment.used_percent > 0) {
                QRect used_rect = segment_rect;
                used_rect.setWidth(scaledExtent(segment_rect.width(),
                                                static_cast<uint64_t>(segment.used_percent),
                                                kPartitionProgressMax));
                painter->fillRect(used_rect, segment.color.darker(kPartitionSegmentTrackLightness));
            }
            const QRect text_rect =
                segment_rect.adjusted(ui::kSpacingTight, 0, -ui::kSpacingTight, 0);
            painter->setPen(paint.label);
            painter->drawText(
                text_rect,
                Qt::AlignCenter,
                labelThatFits(painter->fontMetrics(), segment.label, text_rect.width()));
        }
        painter->setPen(QPen(palette().color(QPalette::Mid), kTableDiskSeparatorWidth));
        painter->drawRect(track);
    }

    PartitionInventory m_inventory;
    QVector<PartitionOperation> m_operations;
};

QColor lightenedPaletteColor(QPalette::ColorRole role) {
    return QApplication::palette().color(role).lighter();
}

struct SizePreviewRow {
    QString label;
    uint64_t total_bytes{0};
    uint64_t filled_bytes{0};
    QColor fill_color;
    QString text;
    uint64_t offset_bytes{0};
};

class OperationSizePreviewWidget : public QWidget {
public:
    explicit OperationSizePreviewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("partitionOperationSizePreview"));
        setAccessibleName(QStringLiteral("Partition operation graphical size preview"));
        setMinimumHeight(kOperationSizePreviewMinHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
    }

    void setRows(QVector<SizePreviewRow> rows) {
        m_rows = std::move(rows);
        // The bars are painted, so what they say is told to a screen reader here as well.
        QStringList said;
        for (const auto& row : m_rows) {
            said.append(row.label + QStringLiteral(": ") + row.text);
        }
        setAccessibleDescription(said.join(QStringLiteral("; ")));
        // Tall enough for every row: the resize preview's third row, "Max online", ran past the
        // 82 px the widget kept and was cut (UI review F7).
        const auto count = static_cast<int>(m_rows.size());
        const int rows_height = (ui::kMarginSmall * 2) + (count * kOperationSizePreviewRowHeight) +
                                (std::max(0, count - 1) * ui::kSpacingSmall);
        setMinimumHeight(std::max(kOperationSizePreviewMinHeight, rows_height));
        update();
    }

    void setInteractiveSegment(int row_index,
                               bool left_handle,
                               bool right_handle,
                               std::function<void(uint64_t, uint64_t)> on_changed) {
        m_interaction.row_index = row_index;
        m_interaction.left_handle = left_handle;
        m_interaction.right_handle = right_handle;
        m_interaction.on_changed = std::move(on_changed);
        setToolTip(QObject::tr("Drag the partition bar handles to update size and location."));
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().color(QPalette::Base));
        int top = ui::kMarginSmall;
        for (int row_index = 0; row_index < m_rows.size(); ++row_index) {
            const auto& row = m_rows.at(row_index);
            drawRow(&painter,
                    row_index,
                    row,
                    QRect(ui::kMarginSmall,
                          top,
                          width() - ui::kMarginSmall - ui::kMarginSmall,
                          kOperationSizePreviewRowHeight));
            top += kOperationSizePreviewRowHeight + ui::kSpacingSmall;
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        m_drag_handle = handleAt(event->position().toPoint());
        if (m_drag_handle == DragHandle::None) {
            QWidget::mousePressEvent(event);
            return;
        }
        setCursor(Qt::SizeHorCursor);
        updateDrag(event->position().toPoint());
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (m_drag_handle != DragHandle::None) {
            updateDrag(event->position().toPoint());
            event->accept();
            return;
        }
        const auto hover_handle = handleAt(event->position().toPoint());
        if (hover_handle == DragHandle::None) {
            unsetCursor();
        } else {
            setCursor(Qt::SizeHorCursor);
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        m_drag_handle = DragHandle::None;
        unsetCursor();
        QWidget::mouseReleaseEvent(event);
    }

private:
    enum class DragHandle {
        None,
        Left,
        Right,
    };

    struct DragInteraction {
        int row_index{kSizePreviewNoInteractiveRow};
        bool left_handle{false};
        bool right_handle{false};
        std::function<void(uint64_t, uint64_t)> on_changed;
    };

    void drawRow(QPainter* painter, int row_index, const SizePreviewRow& row, const QRect& rect) {
        painter->setPen(palette().color(QPalette::Text));
        painter->drawText(rect.left(),
                          rect.top(),
                          kOperationSizePreviewLabelWidth,
                          rect.height(),
                          Qt::AlignVCenter,
                          row.label);
        const QRect track(rect.left() + kOperationSizePreviewLabelWidth,
                          rect.top() + ui::kSpacingTight,
                          rect.width() - kOperationSizePreviewLabelWidth,
                          rect.height() - (ui::kSpacingTight * 2));
        painter->fillRect(track, palette().color(QPalette::AlternateBase));
        const uint64_t safe_total = std::max(row.total_bytes, kDiskMapMinimumBytes);
        const int fill_x = track.left() +
                           static_cast<int>((row.offset_bytes * track.width()) / safe_total);
        const QRect filled(
            fill_x,
            track.top(),
            std::max(kTableDiskSeparatorWidth,
                     static_cast<int>((row.filled_bytes * track.width()) / safe_total)),
            track.height());
        painter->fillRect(filled.intersected(track), row.fill_color);
        drawInteractiveHandles(painter, row_index, row, track);
        painter->setPen(QPen(palette().color(QPalette::Mid), kTableDiskSeparatorWidth));
        painter->drawRect(track);
        drawRowText(
            painter, row, track, filled.intersected(track), handleXs(row_index, row, track));
    }

    /// Where this row's drag handles stand, none for a row that has none.
    [[nodiscard]] QList<int> handleXs(int row_index,
                                      const SizePreviewRow& row,
                                      const QRect& track) const {
        QList<int> xs;
        if (row_index != m_interaction.row_index) {
            return xs;
        }
        if (m_interaction.left_handle) {
            xs.append(handleX(track, row.total_bytes, row.offset_bytes));
        }
        if (m_interaction.right_handle) {
            xs.append(
                handleX(track, row.total_bytes, saturatingAdd(row.offset_bytes, row.filled_bytes)));
        }
        return xs;
    }

    /// The row's text, colored for what is under each part of it: the fill's own label color
    /// over the fill, the palette's text color over the empty track. One color for both left a
    /// dark label on the darkened green and orange fills, at 3.5:1. A handle in the way of the
    /// centered text moves it to the widest stretch beside the handles.
    void drawRowText(QPainter* painter,
                     const SizePreviewRow& row,
                     const QRect& track,
                     const QRect& filled,
                     const QList<int>& handle_xs) {
        const QRect clear =
            labelRectClearOfMarks(track,
                                  painter->fontMetrics().horizontalAdvance(row.text),
                                  handle_xs,
                                  kSizePreviewHandleHalfWidth + ui::kSpacingTight);
        const QRect text_rect = clear.adjusted(ui::kSpacingTight, 0, -ui::kSpacingTight, 0);
        const QString text = labelThatFits(painter->fontMetrics(), row.text, text_rect.width());
        painter->save();
        painter->setClipRegion(QRegion(track).subtracted(QRegion(filled)));
        painter->setPen(palette().color(QPalette::Text));
        painter->drawText(text_rect, Qt::AlignCenter, text);
        painter->setClipRect(filled);
        painter->setPen(segmentLabelColor(row.fill_color));
        painter->drawText(text_rect, Qt::AlignCenter, text);
        painter->restore();
    }

    void drawInteractiveHandles(QPainter* painter,
                                int row_index,
                                const SizePreviewRow& row,
                                const QRect& track) {
        if (row_index != m_interaction.row_index) {
            return;
        }
        if (m_interaction.left_handle) {
            drawHandle(painter, handleX(track, row.total_bytes, row.offset_bytes), track);
        }
        if (m_interaction.right_handle) {
            drawHandle(
                painter,
                handleX(track, row.total_bytes, saturatingAdd(row.offset_bytes, row.filled_bytes)),
                track);
        }
    }

    void drawHandle(QPainter* painter, int center_x, const QRect& track) {
        QRect handle(center_x - kSizePreviewHandleHalfWidth,
                     track.top(),
                     kSizePreviewHandleHalfWidth * kHorizontalMarginCount,
                     track.height());
        handle = handle.intersected(track.adjusted(-kSizePreviewHandleHalfWidth,
                                                   ui::kMarginNone,
                                                   kSizePreviewHandleHalfWidth,
                                                   ui::kMarginNone));
        painter->fillRect(handle, palette().color(QPalette::Highlight));
        painter->setPen(QPen(palette().color(QPalette::HighlightedText), kTableDiskSeparatorWidth));
        painter->drawLine(handle.center().x(), handle.top(), handle.center().x(), handle.bottom());
    }

    [[nodiscard]] QRect trackRectForInteractiveRow() const {
        if (m_interaction.row_index < kSizePreviewCreateRow) {
            return {};
        }
        const int top = ui::kMarginSmall + (m_interaction.row_index *
                                            (kOperationSizePreviewRowHeight + ui::kSpacingSmall));
        const QRect row_rect(ui::kMarginSmall,
                             top,
                             width() - (ui::kMarginSmall * kHorizontalMarginCount),
                             kOperationSizePreviewRowHeight);
        return QRect(row_rect.left() + kOperationSizePreviewLabelWidth,
                     row_rect.top() + ui::kSpacingTight,
                     row_rect.width() - kOperationSizePreviewLabelWidth,
                     row_rect.height() - (ui::kSpacingTight * kHorizontalMarginCount));
    }

    [[nodiscard]] const SizePreviewRow* interactiveRow() const {
        if (m_interaction.row_index < kSizePreviewCreateRow ||
            m_interaction.row_index >= m_rows.size()) {
            return nullptr;
        }
        return &m_rows.at(m_interaction.row_index);
    }

    [[nodiscard]] DragHandle handleAt(const QPoint& position) const {
        const auto* row = interactiveRow();
        const QRect track = trackRectForInteractiveRow();
        if ((row == nullptr) || track.isEmpty() ||
            !track
                 .adjusted(ui::kMarginNone,
                           -kSizePreviewHandleHitWidth,
                           ui::kMarginNone,
                           kSizePreviewHandleHitWidth)
                 .contains(position)) {
            return DragHandle::None;
        }
        if (m_interaction.left_handle &&
            withinHandle(position.x(), handleX(track, row->total_bytes, row->offset_bytes))) {
            return DragHandle::Left;
        }
        if (m_interaction.right_handle &&
            withinHandle(position.x(),
                         handleX(track,
                                 row->total_bytes,
                                 saturatingAdd(row->offset_bytes, row->filled_bytes)))) {
            return DragHandle::Right;
        }
        return DragHandle::None;
    }

    [[nodiscard]] static bool withinHandle(int position_x, int handle_center_x) {
        const int distance = position_x > handle_center_x ? position_x - handle_center_x
                                                          : handle_center_x - position_x;
        return distance <= kSizePreviewHandleHitWidth;
    }

    [[nodiscard]] static int handleX(const QRect& track, uint64_t total_bytes, uint64_t bytes) {
        const uint64_t safe_total = std::max(total_bytes, kDiskMapMinimumBytes);
        const uint64_t clamped_bytes = std::min(bytes, safe_total);
        return track.left() + static_cast<int>((clamped_bytes * track.width()) / safe_total);
    }

    [[nodiscard]] static uint64_t bytesForX(const QRect& track, uint64_t total_bytes, int x) {
        const int clamped_x = std::clamp(x, track.left(), track.right());
        const uint64_t safe_total = std::max(total_bytes, kDiskMapMinimumBytes);
        // Map across width-1 pixels so the far-right pixel resolves to the full total:
        // dividing by width left the maximum ~total/width bytes short and unreachable.
        const int span = std::max(track.width() - 1, 1);
        return (static_cast<uint64_t>(clamped_x - track.left()) * safe_total) /
               static_cast<uint64_t>(span);
    }

    void updateDrag(const QPoint& position) {
        const auto* row = interactiveRow();
        const QRect track = trackRectForInteractiveRow();
        if ((row == nullptr) || track.isEmpty() || !m_interaction.on_changed) {
            return;
        }
        const uint64_t minimum_segment_bytes =
            std::min<uint64_t>(kMegabyteBytes, std::max(row->total_bytes, kDiskMapMinimumBytes));
        const uint64_t selected_bytes = bytesForX(track, row->total_bytes, position.x());
        const uint64_t start_bytes = row->offset_bytes;
        const uint64_t end_bytes = std::min(row->total_bytes,
                                            saturatingAdd(row->offset_bytes, row->filled_bytes));
        if (m_drag_handle == DragHandle::Left) {
            const uint64_t max_start = end_bytes > minimum_segment_bytes
                                           ? end_bytes - minimum_segment_bytes
                                           : ui::kMarginNone;
            const uint64_t new_start = std::min(selected_bytes, max_start);
            m_interaction.on_changed(new_start, end_bytes - new_start);
        } else if (m_drag_handle == DragHandle::Right) {
            const uint64_t min_end = std::min(row->total_bytes,
                                              start_bytes + minimum_segment_bytes);
            const uint64_t new_end = std::clamp(selected_bytes, min_end, row->total_bytes);
            m_interaction.on_changed(start_bytes, new_end - start_bytes);
        }
    }

    QVector<SizePreviewRow> m_rows;
    DragInteraction m_interaction;
    DragHandle m_drag_handle{DragHandle::None};
};

class PartitionOperationDialog : public QDialog {
public:
    PartitionOperationDialog(const QString& title,
                             const QString& target_identity,
                             const QString& warning_text,
                             QWidget* parent = nullptr)
        : QDialog(parent) {
        setWindowTitle(title);
        setModal(true);
        setMinimumWidth(kOperationDialogMinWidth);
        setAccessibleName(title);

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(
            ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
        root->setSpacing(ui::kSpacingMedium);

        auto* target = new QLabel(target_identity, this);
        target->setWordWrap(true);
        target->setAccessibleDescription(QStringLiteral("Selected partition target"));
        root->addWidget(target);

        m_form = new QFormLayout();
        m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        root->addLayout(m_form);

        m_visual_layout = new QVBoxLayout();
        m_visual_layout->setContentsMargins(
            ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
        root->addLayout(m_visual_layout);

        m_preview = new QLabel(this);
        m_preview->setWordWrap(true);
        m_preview->setAccessibleDescription(QStringLiteral("Operation preview"));
        root->addWidget(m_preview);

        auto* warning = new QLabel(warning_text, this);
        warning->setWordWrap(true);
        warning->setAccessibleDescription(QStringLiteral("Operation warning"));
        root->addWidget(warning);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        m_accept_button = buttons->button(QDialogButtonBox::Ok);
        m_accept_button->setText(QStringLiteral("Add to Queue"));
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        root->addWidget(buttons);
    }

    [[nodiscard]] QFormLayout* formLayout() const noexcept { return m_form; }

    void addVisualPreview(QWidget* preview) { m_visual_layout->addWidget(preview); }

    void setPreviewText(const QString& text) { m_preview->setText(text); }

    void setAcceptText(const QString& text) {
        if (m_accept_button != nullptr) {
            m_accept_button->setText(text);
        }
    }

    void setAcceptEnabled(bool enabled) {
        if (m_accept_button != nullptr) {
            m_accept_button->setEnabled(enabled);
        }
    }

protected:
    bool event(QEvent* event) override {
        const bool handled = QDialog::event(event);
        if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize) {
            fitWrappedLabels();
        }
        return handled;
    }

private:
    // A form row does not take the height a wrapped label needs at the width the row gives it:
    // Resize/Move's Support line had room for one line when "Move partition start" made it two,
    // and was cut at its descenders (review 3, X4). Each wrapped label asks, as its minimum,
    // for the height its text needs at its width, which every layout honors; the window's own
    // minimum follows from its layout's, so the dialog grows with it.
    void fitWrappedLabels() {
        for (QLabel* label : findChildren<QLabel*>()) {
            if (!label->wordWrap() || !label->isVisibleTo(this) || label->width() <= 0) {
                continue;
            }
            const int needed = label->heightForWidth(label->width());
            if (needed > 0 && label->minimumHeight() != needed) {
                label->setMinimumHeight(needed);
            }
        }
    }

    QFormLayout* m_form{nullptr};
    QVBoxLayout* m_visual_layout{nullptr};
    QLabel* m_preview{nullptr};
    QPushButton* m_accept_button{nullptr};
};

struct NonNativeCheckDialogControls {
    PartitionOperationDialog* dialog{nullptr};
    QComboBox* mode{nullptr};
    QLineEdit* target_path{nullptr};
    QCheckBox* repair_confirm{nullptr};
    QString read_only_target;
    QString write_target;
    QString file_system;
};

bool nonNativeCheckRepairMode(const QComboBox* mode) {
    return (mode != nullptr) &&
           mode->currentData().toString() == PartitionFileSystemToolRunner::repairOperation();
}

bool nonNativeCheckHfsCatalogMode(const QString& mode) {
    return mode == QString::fromLatin1(kHfsCatalogCheckOperation);
}

// Moves the target between the read-only one and the writable one as the mode changes, and leaves
// anything the person typed alone.
void syncNonNativeCheckTarget(const NonNativeCheckDialogControls& controls, bool repair_mode) {
    const QString current_target = controls.target_path->text().trimmed();
    if (repair_mode && current_target == controls.read_only_target &&
        !controls.write_target.isEmpty()) {
        controls.target_path->setText(controls.write_target);
    } else if (!repair_mode && current_target == controls.write_target) {
        controls.target_path->setText(controls.read_only_target);
    }
}

void syncNonNativeCheckDialog(const NonNativeCheckDialogControls& controls) {
    const bool repair_mode = nonNativeCheckRepairMode(controls.mode);
    syncNonNativeCheckTarget(controls, repair_mode);

    const QString target = controls.target_path->text().trimmed();
    controls.target_path->setReadOnly(repair_mode);
    controls.target_path->setToolTip(
        repair_mode
            ? QObject::tr("Queued repair uses the selected raw partition target.")
            : QObject::tr("Read-only checks can inspect the selected raw target or a lab image."));
    controls.repair_confirm->setVisible(repair_mode);
    controls.dialog->setAcceptEnabled(!target.isEmpty() &&
                                      (!repair_mode || controls.repair_confirm->isChecked()));
    controls.dialog->setAcceptText(repair_mode ? QObject::tr("Add to Queue")
                                               : QObject::tr("Check Now"));
    controls.dialog->setPreviewText(
        repair_mode ? QObject::tr("Queue %1 repair for %2.").arg(controls.file_system, target)
                    : QObject::tr("Run read-only check for %1.").arg(target));
}

void addHfsCatalogCheckMode(QComboBox* mode, const NonNativeFilesystemCheckState& state) {
    if (state.hfs_consistency_check) {
        mode->addItem(QObject::tr("Original HFS+ catalog check now"),
                      QString::fromLatin1(kHfsCatalogCheckOperation));
    }
}

void addNonNativeReadOnlyToolMode(QComboBox* mode, const NonNativeFilesystemCheckState& state) {
    if (!state.hfs_consistency_check || state.tool_check_available) {
        mode->addItem(QObject::tr("Read-only check now"),
                      PartitionFileSystemToolRunner::readOnlyCheckOperation());
    }
}

void addNonNativeRepairMode(QComboBox* mode, const NonNativeFilesystemCheckState& state) {
    if (!state.repair_available ||
        (!state.tool_check_available && !isApfsFilesystem(state.file_system))) {
        return;
    }
    if (isExtFilesystem(state.file_system)) {
        mode->addItem(QObject::tr("Queue ext repair"),
                      PartitionFileSystemToolRunner::repairOperation());
        return;
    }
    if (isHfsFilesystem(state.file_system)) {
        mode->addItem(QObject::tr("Queue HFS+ repair"),
                      PartitionFileSystemToolRunner::repairOperation());
        return;
    }
    if (isApfsFilesystem(state.file_system)) {
        mode->addItem(QObject::tr("Queue generated APFS repair"),
                      PartitionFileSystemToolRunner::repairOperation());
    }
}

QString nonNativeRepairFamilyLabel(const QString& file_system) {
    if (isApfsFilesystem(file_system)) {
        return QStringLiteral("APFS");
    }
    return isHfsFilesystem(file_system) ? QStringLiteral("HFS+") : QStringLiteral("ext");
}

QString nonNativeRepairConfirmationText(const QString& file_system) {
    if (isHfsFilesystem(file_system)) {
        return QObject::tr(
            "I understand this will check and repair the HFS+ file system and "
            "write any fixes back on Apply.");
    }
    if (isApfsFilesystem(file_system)) {
        return QObject::tr(
            "I understand this will check and repair the APFS container and "
            "write any fixes back on Apply.");
    }
    return QObject::tr("I understand this will check and repair the ext file system on Apply.");
}

std::optional<NonNativeFilesystemCheckRequest> showNonNativeCheckRequestDialog(
    QWidget* parent, const NonNativeFilesystemCheckState& state, const QString& write_target) {
    PartitionOperationDialog dialog(
        QObject::tr("Check Non-Windows File System"),
        state.target_path,
        QObject::tr("Run a read-only check now or queue an approved repair for Apply."),
        parent);
    auto* mode = new QComboBox(&dialog);
    mode->setAccessibleName(QObject::tr("Non-Windows filesystem check mode"));
    addHfsCatalogCheckMode(mode, state);
    addNonNativeReadOnlyToolMode(mode, state);
    addNonNativeRepairMode(mode, state);

    auto* target_path = new QLineEdit(state.target_path, &dialog);
    target_path->setAccessibleName(QObject::tr("Non-Windows filesystem target path"));
    const QString repair_family = nonNativeRepairFamilyLabel(state.file_system);
    auto* repair_confirm = new QCheckBox(nonNativeRepairConfirmationText(state.file_system),
                                         &dialog);
    nameConfirmationBox(repair_confirm,
                        QObject::tr("Confirm %1 filesystem repair").arg(repair_family));
    dialog.formLayout()->addRow(QObject::tr("Mode:"), mode);
    dialog.formLayout()->addRow(QObject::tr("Target path:"), target_path);
    dialog.formLayout()->addRow(QString(), repair_confirm);
    if (!state.repair_available && !state.repair_reason.isEmpty()) {
        mode->setToolTip(state.repair_reason);
    }

    const NonNativeCheckDialogControls controls{.dialog = &dialog,
                                                .mode = mode,
                                                .target_path = target_path,
                                                .repair_confirm = repair_confirm,
                                                .read_only_target = state.target_path,
                                                .write_target = write_target,
                                                .file_system = state.file_system};
    auto update_preview = [&controls]() {
        syncNonNativeCheckDialog(controls);
    };
    QObject::connect(mode, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(target_path, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(repair_confirm, &QCheckBox::toggled, &dialog, update_preview);
    syncNonNativeCheckDialog(controls);

    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return NonNativeFilesystemCheckRequest{.mode = mode->currentData().toString(),
                                           .target_path = target_path->text().trimmed(),
                                           .destructive_confirmed = repair_confirm->isChecked()};
}

struct CreatePartitionWidgets {
    QSpinBox* size_mb{nullptr};
    QSpinBox* free_before_mb{nullptr};
    QSlider* size_handle{nullptr};
    QSlider* location_handle{nullptr};
    QComboBox* partition_type{nullptr};
    QComboBox* file_system{nullptr};
    QComboBox* allocation_unit{nullptr};
    QLineEdit* label{nullptr};
    QComboBox* drive_letter{nullptr};
    QCheckBox* full_format{nullptr};
    OperationSizePreviewWidget* size_preview{nullptr};
};

enum class RawFormatKind {
    None,
    Ext,
    Hfs,
    Swap,
    Apfs
};

RawFormatKind rawFormatKindForFileSystem(const QString& file_system);
QString rawFormatConfirmationAccessibleName(RawFormatKind kind);
QString rawFormatConfirmationText(RawFormatKind kind);
QComboBox* createLinuxSwapPageSizeSelector(QWidget* parent);

struct ResizePartitionWidgets {
    QComboBox* mode{nullptr};
    QSpinBox* target_size_mb{nullptr};
    QSlider* target_size_handle{nullptr};
    QSpinBox* target_offset_mb{nullptr};
    QLabel* adjacent_free_label{nullptr};
    QComboBox* donor_partition{nullptr};
    QLineEdit* backup_directory{nullptr};
    QPushButton* browse_backup{nullptr};
    QCheckBox* confirmation{nullptr};
    QCheckBox* non_native_confirmation{nullptr};
    QLabel* mode_status{nullptr};
    OperationSizePreviewWidget* size_preview{nullptr};
    std::optional<PartitionVolumeInfo> source_volume;
    QString file_system;
    bool non_native_ext{false};
    int current_mb{1};
    int current_offset_mb{0};
    uint64_t current_bytes{0};
    uint64_t current_offset_bytes{0};
    uint64_t adjacent_free_bytes{0};
    uint64_t max_online_bytes{0};
    /// The partition and the free space after it: the bars' scale for an in-place resize.
    uint64_t region_bytes{0};
    uint64_t disk_bytes{0};
    /// The queue refuses every size change (resizeSizeFixed): only the current size is offered.
    bool size_fixed{false};
};

struct QuickPartitionWidgets {
    QComboBox* preset_selector{nullptr};
    QPushButton* preset_load{nullptr};
    QPushButton* preset_save{nullptr};
    QPushButton* preset_delete{nullptr};
    QSpinBox* partition_count{nullptr};
    QComboBox* partition_style{nullptr};
    QComboBox* size_mode{nullptr};
    QTableWidget* partition_table{nullptr};
    QComboBox* file_system{nullptr};
    QComboBox* allocation_unit{nullptr};
    QLineEdit* label_prefix{nullptr};
    QCheckBox* full_format{nullptr};
};

struct ClusterSizeWidgets {
    QComboBox* file_system{nullptr};
    QComboBox* allocation_unit{nullptr};
    QLineEdit* label{nullptr};
    QLineEdit* backup_directory{nullptr};
    QPushButton* browse_backup{nullptr};
    QCheckBox* confirmation{nullptr};
};

struct AllocateFreeSpaceWidgets {
    QSpinBox* amount_mb{nullptr};
    QSlider* amount_handle{nullptr};
    QLineEdit* backup_directory{nullptr};
    QPushButton* browse_backup{nullptr};
    QCheckBox* confirmation{nullptr};
    QLabel* donor_status{nullptr};
    OperationSizePreviewWidget* size_preview{nullptr};
    uint64_t target_bytes{0};
    uint64_t donor_bytes{0};
    uint64_t max_allocate_bytes{0};
};

struct BackupRestoreWidgets {
    QLineEdit* backup_directory{nullptr};
    QPushButton* browse_backup{nullptr};
    QCheckBox* confirmation{nullptr};
    QLabel* status{nullptr};
};

struct FreeSpaceAllocationChoice {
    uint32_t partition_number{0};
    QString label;
    bool move_partition_start{false};
};

struct FreeSpaceAllocationWidgets {
    QComboBox* target_partition{nullptr};
    QSpinBox* amount_mb{nullptr};
    QSlider* amount_handle{nullptr};
    BackupRestoreWidgets backup;
    OperationSizePreviewWidget* preview{nullptr};
    QVector<FreeSpaceAllocationChoice> choices;
    uint64_t free_bytes{0};
};

struct PropertyRow {
    QString name;
    QString value;
};

QString gptBasicDataType() {
    return QStringLiteral("{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}");
}

QString gptRecoveryType() {
    return QStringLiteral("{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}");
}

QString gptEfiSystemType() {
    return QStringLiteral("{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}");
}

QString partitionTypePayloadValue(const QString& key, const QString& value) {
    return key + QLatin1Char(':') + value;
}

void addPartitionTypeChoice(QComboBox* combo,
                            const QString& label,
                            const QString& key,
                            const QString& value) {
    combo->addItem(label, partitionTypePayloadValue(key, value));
}

QComboBox* createPartitionTypeSelector(QWidget* parent, const PartitionDiskInfo* disk) {
    auto* combo = new QComboBox(parent);
    combo->setAccessibleName(QObject::tr("Partition type"));
    combo->addItem(QObject::tr("Default data partition"), QString());
    const QString partition_scheme = (disk != nullptr) ? disk->partition_style.toUpper()
                                                       : QString();
    if (partition_scheme == QStringLiteral("GPT")) {
        addPartitionTypeChoice(
            combo, QObject::tr("GPT Basic Data"), QStringLiteral("gpt"), gptBasicDataType());
        addPartitionTypeChoice(
            combo, QObject::tr("GPT Recovery"), QStringLiteral("gpt"), gptRecoveryType());
        addPartitionTypeChoice(
            combo, QObject::tr("GPT EFI System"), QStringLiteral("gpt"), gptEfiSystemType());
    } else if (partition_scheme == QStringLiteral("MBR")) {
        addPartitionTypeChoice(combo,
                               QObject::tr("MBR IFS/NTFS primary"),
                               QStringLiteral("mbr"),
                               QStringLiteral("IFS"));
        addPartitionTypeChoice(combo,
                               QObject::tr("MBR FAT32 primary"),
                               QStringLiteral("mbr"),
                               QStringLiteral("FAT32"));
    }
    return combo;
}

QString fullFormatTooltip() {
    return QObject::tr(
        "Writes zeros to every sector before formatting. Much slower than a quick "
        "format, but fully clears the previous contents of the partition.");
}

QComboBox* createAllocationUnitSelector(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    combo->setAccessibleName(QObject::tr("Cluster size"));
    combo->addItem(QObject::tr("Default"),
                   QVariant::fromValue<qulonglong>(kAllocationUnitDefaultBytes));
    combo->addItem(QObject::tr("512 bytes"),
                   QVariant::fromValue<qulonglong>(kAllocationUnit512Bytes));
    combo->addItem(QObject::tr("1 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit1KbBytes));
    combo->addItem(QObject::tr("2 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit2KbBytes));
    combo->addItem(QObject::tr("4 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit4KbBytes));
    combo->addItem(QObject::tr("8 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit8KbBytes));
    combo->addItem(QObject::tr("16 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit16KbBytes));
    combo->addItem(QObject::tr("32 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit32KbBytes));
    combo->addItem(QObject::tr("64 KB"), QVariant::fromValue<qulonglong>(kAllocationUnit64KbBytes));
    return combo;
}

uint64_t selectedAllocationUnitBytes(const QComboBox* combo) {
    return combo->currentData().toULongLong();
}

QString selectedAllocationUnitText(const QComboBox* combo) {
    return selectedAllocationUnitBytes(combo) == kAllocationUnitDefaultBytes
               ? QObject::tr("default cluster size")
               : QObject::tr("%1 cluster size").arg(combo->currentText());
}

// Offers only the cluster sizes Windows formats @p file_system with on @p partition_bytes, and
// says why Format-Volume would refuse what is chosen (empty when it would not). Format-Volume
// writes the start of the volume before it refuses a FAT32 cluster size: an NTFS volume asked for
// FAT32 with 4 KiB clusters on 256 MiB was left RAW (operation proof, 2026-11-11).
QString offerWindowsFormatChoices(QComboBox* allocation_unit,
                                  const QString& file_system,
                                  uint64_t partition_bytes,
                                  const QString& label) {
    const auto choice = [&](uint64_t unit, const QString& text) {
        return PartitionFileSystemRegistry::windowsFormatBlocker(
            {.file_system = file_system,
             .partition_bytes = partition_bytes,
             .allocation_unit_bytes = unit,
             .label = text,
             .refs_available = true});
    };
    if (auto* model = qobject_cast<QStandardItemModel*>(allocation_unit->model());
        model != nullptr) {
        for (int index = 0; index < allocation_unit->count(); ++index) {
            if (auto* item = model->item(index); item != nullptr) {
                item->setEnabled(
                    choice(allocation_unit->itemData(index).toULongLong(), QString()).isEmpty());
            }
        }
        const auto* current = model->item(allocation_unit->currentIndex());
        const auto* fallback = model->item(0);
        if (current != nullptr && !current->isEnabled() && fallback != nullptr &&
            fallback->isEnabled()) {
            const QSignalBlocker blocker(allocation_unit);
            allocation_unit->setCurrentIndex(0);
        }
    }
    return choice(selectedAllocationUnitBytes(allocation_unit), label);
}

QString selectedPartitionTypeText(const QComboBox* combo) {
    return combo->currentData().toString().isEmpty() ? QObject::tr("default type")
                                                     : combo->currentText();
}

QComboBox* createCreatePartitionFileSystemSelector(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    // Create formats Windows-native file systems only. Non-Windows file systems
    // (ext/HFS+/APFS/Linux swap) and advanced options (encryption, multi-volume) are
    // handled by the single Format action on the created partition.
    combo->addItems({QStringLiteral("NTFS"), QStringLiteral("exFAT"), QStringLiteral("FAT32")});
    combo->setAccessibleName(QObject::tr("File system"));
    combo->setToolTip(
        QObject::tr("To format as ext, HFS+, APFS, or Linux swap, create the partition, then use "
                    "the Format action."));
    return combo;
}

QComboBox* createDriveLetterSelector(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    combo->addItem(QObject::tr("Automatic"), QString());
    for (QChar letter_char = QLatin1Char('D'); letter_char <= QLatin1Char('Z');
         letter_char = QChar(letter_char.unicode() + 1)) {
        combo->addItem(QString(letter_char) + QStringLiteral(":"), QString(letter_char));
    }
    combo->setAccessibleName(QObject::tr("Drive letter"));
    return combo;
}

QSlider* createSizeHandle(
    QWidget* parent, const QString& accessible_name, int minimum_mb, int maximum_mb, int value_mb) {
    auto* slider = new QSlider(Qt::Horizontal, parent);
    slider->setRange(minimum_mb, maximum_mb);
    slider->setValue(std::clamp(value_mb, minimum_mb, maximum_mb));
    slider->setSingleStep(kSizeHandleSingleStepMb);
    slider->setPageStep(kSizeHandlePageStepMb);
    slider->setAccessibleName(accessible_name);
    slider->setToolTip(accessible_name);
    return slider;
}

int inputMegabytesFromBytes(uint64_t bytes, int minimum_mb, int maximum_mb) {
    const auto megabytes = static_cast<int>(
        std::min<uint64_t>(static_cast<uint64_t>(kMaxSizeInputMb), bytes / kMegabyteBytes));
    return std::clamp(megabytes, minimum_mb, maximum_mb);
}

QString defaultFileSystemForPartitionType(const QString& value) {
    if (value == partitionTypePayloadValue(QStringLiteral("gpt"), gptEfiSystemType()) ||
        value == partitionTypePayloadValue(QStringLiteral("mbr"), QStringLiteral("FAT32"))) {
        return QStringLiteral("FAT32");
    }
    if (value == partitionTypePayloadValue(QStringLiteral("gpt"), gptRecoveryType()) ||
        value == partitionTypePayloadValue(QStringLiteral("mbr"), QStringLiteral("IFS"))) {
        return QStringLiteral("NTFS");
    }
    return QString();
}

void applyPartitionTypeFileSystemDefault(const CreatePartitionWidgets& widgets) {
    const QString target_file_system =
        defaultFileSystemForPartitionType(widgets.partition_type->currentData().toString());
    if (!target_file_system.isEmpty() &&
        widgets.file_system->currentText().compare(target_file_system, Qt::CaseInsensitive) != 0) {
        widgets.file_system->setCurrentText(target_file_system);
    }
}

void addCreatePartitionFormRows(const PartitionOperationDialog& dialog,
                                const CreatePartitionWidgets& widgets) {
    dialog.formLayout()->addRow(QObject::tr("Size:"), widgets.size_mb);
    dialog.formLayout()->addRow(QObject::tr("Size handle:"), widgets.size_handle);
    dialog.formLayout()->addRow(QObject::tr("Free space before:"), widgets.free_before_mb);
    dialog.formLayout()->addRow(QObject::tr("Location handle:"), widgets.location_handle);
    dialog.formLayout()->addRow(QObject::tr("Partition type:"), widgets.partition_type);
    dialog.formLayout()->addRow(QObject::tr("File system:"), widgets.file_system);
    dialog.formLayout()->addRow(QObject::tr("Cluster size:"), widgets.allocation_unit);
    dialog.formLayout()->addRow(QObject::tr("Label:"), widgets.label);
    dialog.formLayout()->addRow(QObject::tr("Drive letter:"), widgets.drive_letter);
    dialog.formLayout()->addRow(QString(), widgets.full_format);
}

CreatePartitionWidgets addCreatePartitionControls(PartitionOperationDialog& dialog,
                                                  uint64_t free_bytes,
                                                  const PartitionDiskInfo* disk) {
    CreatePartitionWidgets widgets;
    widgets.size_mb = new QSpinBox(&dialog);
    widgets.size_mb->setRange(
        1,
        std::max(
            1, static_cast<int>(std::min<uint64_t>(kMaxSizeInputMb, free_bytes / kMegabyteBytes))));
    widgets.size_mb->setValue(std::min(kDefaultCreateSizeMb, widgets.size_mb->maximum()));
    widgets.size_mb->setSuffix(QObject::tr(" MB"));
    widgets.size_mb->setAccessibleName(QObject::tr("Partition size"));
    widgets.free_before_mb = new QSpinBox(&dialog);
    widgets.free_before_mb->setRange(
        0,
        std::max(
            0, static_cast<int>(std::min<uint64_t>(kMaxSizeInputMb, free_bytes / kMegabyteBytes))));
    widgets.free_before_mb->setSuffix(QObject::tr(" MB"));
    widgets.free_before_mb->setAccessibleName(QObject::tr("Free space before new partition"));
    widgets.size_handle = createSizeHandle(&dialog,
                                           QObject::tr("Partition size handle"),
                                           widgets.size_mb->minimum(),
                                           widgets.size_mb->maximum(),
                                           widgets.size_mb->value());
    widgets.location_handle = createSizeHandle(&dialog,
                                               QObject::tr("Free space before handle"),
                                               widgets.free_before_mb->minimum(),
                                               widgets.free_before_mb->maximum(),
                                               widgets.free_before_mb->value());

    widgets.partition_type = createPartitionTypeSelector(&dialog, disk);
    widgets.file_system = createCreatePartitionFileSystemSelector(&dialog);
    widgets.allocation_unit = createAllocationUnitSelector(&dialog);
    widgets.label = new QLineEdit(QStringLiteral("Data"), &dialog);
    widgets.label->setAccessibleName(QObject::tr("Partition label"));
    widgets.drive_letter = createDriveLetterSelector(&dialog);
    widgets.full_format = new QCheckBox(QObject::tr("Overwrite all sectors (slow full format)"),
                                        &dialog);
    nameConfirmationBox(widgets.full_format, QObject::tr("Overwrite all sectors"));
    widgets.full_format->setToolTip(fullFormatTooltip());

    addCreatePartitionFormRows(dialog, widgets);
    widgets.size_preview = new OperationSizePreviewWidget(&dialog);
    dialog.addVisualPreview(widgets.size_preview);
    return widgets;
}

void updateCreatePartitionPreview(PartitionOperationDialog& dialog,
                                  const CreatePartitionWidgets& widgets,
                                  uint64_t free_bytes) {
    applyPartitionTypeFileSystemDefault(widgets);

    const uint64_t requested_bytes = static_cast<uint64_t>(widgets.size_mb->value()) *
                                     kMegabyteBytes;
    const int max_before_mb = static_cast<int>(std::min<uint64_t>(
        kMaxSizeInputMb,
        (free_bytes > requested_bytes ? (free_bytes - requested_bytes) / kMegabyteBytes : 0)));
    widgets.free_before_mb->setMaximum(max_before_mb);
    {
        const QSignalBlocker size_blocker(widgets.size_handle);
        widgets.size_handle->setRange(widgets.size_mb->minimum(), widgets.size_mb->maximum());
        widgets.size_handle->setValue(widgets.size_mb->value());
    }
    {
        const QSignalBlocker location_blocker(widgets.location_handle);
        widgets.location_handle->setRange(widgets.free_before_mb->minimum(), max_before_mb);
        widgets.location_handle->setValue(widgets.free_before_mb->value());
    }
    const uint64_t before_bytes = static_cast<uint64_t>(widgets.free_before_mb->value()) *
                                  kMegabyteBytes;
    const uint64_t used_bytes = before_bytes + requested_bytes;
    const uint64_t after_bytes = free_bytes > used_bytes ? free_bytes - used_bytes : 0;
    widgets.size_preview->setRows(
        {{.label = QObject::tr("Free space"),
          .total_bytes = free_bytes,
          .filled_bytes = requested_bytes,
          .fill_color = QColor(QString::fromLatin1(ui::kColorSuccess)),
          .text = QObject::tr("New %1 | Remaining %2")
                      .arg(formatPartitionBytes(requested_bytes),
                           formatPartitionBytes(before_bytes + after_bytes)),
          .offset_bytes = before_bytes}});
    const QString refusal = offerWindowsFormatChoices(widgets.allocation_unit,
                                                      widgets.file_system->currentText(),
                                                      requested_bytes,
                                                      widgets.label->text());
    const QString format_text =
        QObject::tr(" Format with %1.").arg(selectedAllocationUnitText(widgets.allocation_unit));
    dialog.setPreviewText(QObject::tr("Create %1 MB %2 %3 partition labeled \"%4\".")
                              .arg(widgets.size_mb->value())
                              .arg(selectedPartitionTypeText(widgets.partition_type),
                                   widgets.file_system->currentText(),
                                   widgets.label->text()) +
                          format_text +
                          (refusal.isEmpty() ? QString() : QStringLiteral("\n") + refusal));
    dialog.setAcceptEnabled(refusal.isEmpty());
}

QJsonObject createPartitionPayload(const CreatePartitionWidgets& widgets) {
    return sak::createPartitionPayload(CreatePartitionChoices{
        .size_bytes = static_cast<uint64_t>(widgets.size_mb->value()) * kMegabyteBytes,
        .relative_offset_bytes = static_cast<uint64_t>(widgets.free_before_mb->value()) *
                                 kMegabyteBytes,
        .file_system = widgets.file_system->currentText(),
        .allocation_unit_bytes = selectedAllocationUnitBytes(widgets.allocation_unit),
        .partition_type = widgets.partition_type->currentData().toString(),
        .label = widgets.label->text(),
        .full_format = widgets.full_format->isChecked(),
        .drive_letter = widgets.drive_letter->currentData().toString()});
}

bool quickPartitionCustomMode(const QuickPartitionWidgets& widgets) {
    return (widgets.size_mode != nullptr) &&
           widgets.size_mode->currentData().toString() == QStringLiteral("custom");
}

QLineEdit* quickPartitionLabelEditor(const QuickPartitionWidgets& widgets, int row) {
    return (widgets.partition_table != nullptr)
               ? qobject_cast<QLineEdit*>(
                     widgets.partition_table->cellWidget(row, kQuickPartitionLabelColumn))
               : nullptr;
}

QSpinBox* quickPartitionSizeEditor(const QuickPartitionWidgets& widgets, int row) {
    return (widgets.partition_table != nullptr)
               ? qobject_cast<QSpinBox*>(
                     widgets.partition_table->cellWidget(row, kQuickPartitionSizeColumn))
               : nullptr;
}

int quickPartitionRawMaxCount(const PartitionDiskInfo& disk) {
    const auto minimum_bytes = static_cast<uint64_t>(kQuickPartitionMinimumSizeMb) * kMegabyteBytes;
    return static_cast<int>(
        std::max<uint64_t>(1,
                           std::min<uint64_t>(kQuickPartitionMaxCount,
                                              quickPartitionUsableBytes(disk) / minimum_bytes)));
}

int quickPartitionMaxCountForScheme(const PartitionDiskInfo& disk, const QString& scheme) {
    const int raw_max = quickPartitionRawMaxCount(disk);
    return scheme.compare(QStringLiteral("MBR"), Qt::CaseInsensitive) == 0
               ? std::min(raw_max, kQuickPartitionMbrDataMaxCount)
               : raw_max;
}

QVector<uint64_t> quickPartitionSizesFromWidgets(const QuickPartitionWidgets& widgets,
                                                 uint64_t usable_bytes) {
    const int count = (widgets.partition_count != nullptr) ? widgets.partition_count->value() : 0;
    if (!quickPartitionCustomMode(widgets)) {
        return quickPartitionEqualSizes(usable_bytes, count);
    }

    QVector<uint64_t> sizes;
    sizes.reserve(count);
    for (int row = 0; row < count; ++row) {
        const auto* size_editor = quickPartitionSizeEditor(widgets, row);
        const auto size_mb = static_cast<uint64_t>((size_editor != nullptr) ? size_editor->value()
                                                                            : 0);
        sizes.append(size_mb * kMegabyteBytes);
    }
    return sizes;
}

QJsonArray quickPartitionLabelsJson(const QuickPartitionWidgets& widgets) {
    QJsonArray labels;
    const int count = (widgets.partition_count != nullptr) ? widgets.partition_count->value() : 0;
    for (int row = 0; row < count; ++row) {
        const auto* label_editor = quickPartitionLabelEditor(widgets, row);
        labels.append((label_editor != nullptr) ? label_editor->text() : QString());
    }
    return labels;
}

QJsonArray quickPartitionSizeJson(const QVector<uint64_t>& sizes) {
    QJsonArray values;
    for (const auto size : sizes) {
        values.append(QString::number(size));
    }
    return values;
}

QJsonArray quickPartitionPresetArray() {
    const QString raw =
        ConfigManager::instance().getValue(kQuickPartitionPresetsConfigKey).toString();
    if (raw.trimmed().isEmpty()) {
        return {};
    }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(raw.toUtf8(), &error);
    return error.error == QJsonParseError::NoError && document.isArray() ? document.array()
                                                                         : QJsonArray{};
}

void storeQuickPartitionPresetArray(const QJsonArray& presets) {
    ConfigManager::instance().setValue(kQuickPartitionPresetsConfigKey,
                                       QString::fromUtf8(
                                           QJsonDocument(presets).toJson(QJsonDocument::Compact)));
    ConfigManager::instance().sync();
}

QString quickPartitionPresetName(const QJsonObject& preset) {
    return preset.value(QStringLiteral("name")).toString().trimmed();
}

std::optional<QJsonObject> findQuickPartitionPreset(const QString& name) {
    const auto presets = quickPartitionPresetArray();
    for (const auto& value : presets) {
        const auto object = value.toObject();
        if (quickPartitionPresetName(object).compare(name, Qt::CaseInsensitive) == 0) {
            return object;
        }
    }
    return std::nullopt;
}

void removeQuickPartitionPreset(const QString& name) {
    QJsonArray filtered;
    const auto presets = quickPartitionPresetArray();
    for (const auto& value : presets) {
        const auto object = value.toObject();
        if (quickPartitionPresetName(object).compare(name, Qt::CaseInsensitive) != 0) {
            filtered.append(object);
        }
    }
    storeQuickPartitionPresetArray(filtered);
}

QJsonArray quickPartitionCustomSizeMegabytesJson(const QuickPartitionWidgets& widgets) {
    QJsonArray values;
    const int count = (widgets.partition_count != nullptr) ? widgets.partition_count->value() : 0;
    for (int row = 0; row < count; ++row) {
        const auto* size_editor = quickPartitionSizeEditor(widgets, row);
        values.append((size_editor != nullptr) ? size_editor->value()
                                               : kQuickPartitionMinimumSizeMb);
    }
    return values;
}

QJsonObject quickPartitionOptions(const QuickPartitionWidgets& widgets);

QJsonObject quickPartitionPresetFromWidgets(const QString& name,
                                            const QuickPartitionWidgets& widgets) {
    auto preset = quickPartitionOptions(widgets);
    preset[QStringLiteral("name")] = name.left(kQuickPartitionPresetNameMaxChars);
    if (quickPartitionCustomMode(widgets)) {
        preset[QStringLiteral("custom_size_mb")] = quickPartitionCustomSizeMegabytesJson(widgets);
    }
    return preset;
}

void saveQuickPartitionPreset(const QString& name, const QuickPartitionWidgets& widgets) {
    QJsonArray presets;
    const auto existing = quickPartitionPresetArray();
    for (const auto& value : existing) {
        const auto object = value.toObject();
        if (quickPartitionPresetName(object).compare(name, Qt::CaseInsensitive) != 0) {
            presets.append(object);
        }
    }
    presets.append(quickPartitionPresetFromWidgets(name, widgets));
    storeQuickPartitionPresetArray(presets);
}

void setComboCurrentData(QComboBox* combo, const QString& data) {
    if (combo == nullptr) {
        return;
    }
    const int index = combo->findData(data);
    if (index >= 0) {
        combo->setCurrentIndex(index);
    }
}

void setComboCurrentTextCaseInsensitive(QComboBox* combo, const QString& text) {
    if ((combo == nullptr) || text.isEmpty()) {
        return;
    }
    for (int index = 0; index < combo->count(); ++index) {
        if (combo->itemText(index).compare(text, Qt::CaseInsensitive) == 0) {
            combo->setCurrentIndex(index);
            return;
        }
    }
}

struct FormatPartitionWidgets {
    QComboBox* file_system{nullptr};
    QComboBox* allocation_unit{nullptr};
    QComboBox* swap_page_size{nullptr};
    QLineEdit* label{nullptr};
    QLineEdit* apfs_additional_volumes{nullptr};
    QCheckBox* apfs_encrypt{nullptr};
    QLineEdit* apfs_volume_password{nullptr};
    QLineEdit* apfs_recovery_key{nullptr};
    QCheckBox* full_format{nullptr};
    QCheckBox* raw_format_confirm{nullptr};
    /// The partition's size, which decides the cluster sizes Windows formats it with.
    uint64_t partition_bytes{0};
};

RawFormatKind rawFormatKindForFileSystem(const QString& file_system) {
    if (isExtFilesystem(file_system)) {
        return RawFormatKind::Ext;
    }
    if (isHfsFilesystem(file_system)) {
        return RawFormatKind::Hfs;
    }
    if (isLinuxSwapFilesystem(file_system)) {
        return RawFormatKind::Swap;
    }
    if (isApfsFilesystem(file_system)) {
        return RawFormatKind::Apfs;
    }
    return RawFormatKind::None;
}

QString rawFormatConfirmationAccessibleName(RawFormatKind kind) {
    switch (kind) {
    case RawFormatKind::Ext:
        return QObject::tr("Confirm ext filesystem format");
    case RawFormatKind::Hfs:
        return QObject::tr("Confirm HFS+ filesystem format");
    case RawFormatKind::Swap:
        return QObject::tr("Confirm Linux swap format");
    case RawFormatKind::Apfs:
        return QObject::tr("Confirm APFS format");
    case RawFormatKind::None:
        return QObject::tr("Confirm raw filesystem format");
    }
    return QObject::tr("Confirm raw filesystem format");
}

QString rawFormatConfirmationText(RawFormatKind kind) {
    switch (kind) {
    case RawFormatKind::Ext:
        return QObject::tr(
            "I understand this erases the partition and creates a new ext file "
            "system.");
    case RawFormatKind::Hfs:
        return QObject::tr(
            "I understand this erases the partition and creates a new HFS+ file "
            "system.");
    case RawFormatKind::Swap:
        return QObject::tr(
            "I understand this will overwrite the first swap page with Linux "
            "SWAPSPACE2 metadata.");
    case RawFormatKind::Apfs:
        return QObject::tr(
            "I understand this erases the partition and creates a new APFS "
            "container.");
    case RawFormatKind::None:
        return {};
    }
    return {};
}

QString formatPartitionPreviewText(const FormatPartitionWidgets& widgets, RawFormatKind kind) {
    switch (kind) {
    case RawFormatKind::Ext:
        return QObject::tr("Format as %1 with label \"%2\".")
            .arg(widgets.file_system->currentText(), widgets.label->text());
    case RawFormatKind::Hfs:
        return QObject::tr("Format as %1 with label \"%2\".")
            .arg(widgets.file_system->currentText(), widgets.label->text());
    case RawFormatKind::Swap:
        return QObject::tr("Format as Linux swap with page size %1 and label \"%2\".")
            .arg(widgets.swap_page_size->currentText(), widgets.label->text());
    case RawFormatKind::Apfs:
        return QObject::tr("Format as APFS with label \"%1\".").arg(widgets.label->text());
    case RawFormatKind::None:
        return QObject::tr("Format as %1 with label \"%2\" and %3.")
            .arg(widgets.file_system->currentText(),
                 widgets.label->text(),
                 selectedAllocationUnitText(widgets.allocation_unit));
    }
    return {};
}

QComboBox* createLinuxSwapPageSizeSelector(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    combo->addItems({QStringLiteral("4096"),
                     QStringLiteral("8192"),
                     QStringLiteral("16384"),
                     QStringLiteral("65536")});
    combo->setAccessibleName(QObject::tr("Linux swap page size"));
    combo->setToolTip(
        QObject::tr("Linux swap page size in bytes. Use 4096 for most systems; it "
                    "must match the target machine's memory page size."));
    return combo;
}

FormatPartitionWidgets addFormatPartitionControls(PartitionOperationDialog& dialog,
                                                  const PartitionInfoEx& partition) {
    FormatPartitionWidgets widgets;
    widgets.partition_bytes = partition.size_bytes;
    widgets.file_system = new QComboBox(&dialog);
    widgets.file_system->addItems({QStringLiteral("NTFS"),
                                   QStringLiteral("exFAT"),
                                   QStringLiteral("FAT32"),
                                   QStringLiteral("ext2"),
                                   QStringLiteral("ext3"),
                                   QStringLiteral("ext4"),
                                   QStringLiteral("HFS+"),
                                   QStringLiteral("HFSX"),
                                   QStringLiteral("APFS"),
                                   QStringLiteral("Linux swap")});
    widgets.file_system->setAccessibleName(QObject::tr("File system"));
    if (partition.volume && (isExtFilesystem(partition.volume->file_system) ||
                             isHfsFilesystem(partition.volume->file_system) ||
                             isApfsFilesystem(partition.volume->file_system) ||
                             isLinuxSwapFilesystem(partition.volume->file_system))) {
        setComboCurrentTextCaseInsensitive(widgets.file_system, partition.volume->file_system);
    }

    widgets.allocation_unit = createAllocationUnitSelector(&dialog);
    widgets.swap_page_size = createLinuxSwapPageSizeSelector(&dialog);
    widgets.label = new QLineEdit(partition.volume ? partition.volume->label : QString(), &dialog);
    widgets.label->setAccessibleName(QObject::tr("Volume label"));
    widgets.apfs_additional_volumes = new QLineEdit(&dialog);
    widgets.apfs_additional_volumes->setAccessibleName(QObject::tr("Additional APFS volume names"));
    widgets.apfs_additional_volumes->setPlaceholderText(
        QObject::tr("Comma-separated extra volume names (one space manager)"));
    widgets.apfs_encrypt = new QCheckBox(QObject::tr("Encrypt (FileVault)"), &dialog);
    widgets.apfs_encrypt->setAccessibleName(QObject::tr("Encrypt (FileVault)"));
    widgets.apfs_encrypt->setAccessibleDescription(
        QObject::tr("Encrypt APFS volume with FileVault"));
    widgets.apfs_volume_password = new QLineEdit(&dialog);
    widgets.apfs_volume_password->setEchoMode(QLineEdit::Password);
    widgets.apfs_volume_password->setAccessibleName(QObject::tr("APFS volume password"));
    widgets.apfs_volume_password->setPlaceholderText(QObject::tr("Volume password"));
    widgets.apfs_recovery_key = new QLineEdit(&dialog);
    widgets.apfs_recovery_key->setEchoMode(QLineEdit::Password);
    widgets.apfs_recovery_key->setAccessibleName(QObject::tr("APFS personal recovery key"));
    widgets.apfs_recovery_key->setPlaceholderText(QObject::tr("Optional personal recovery key"));
    widgets.full_format = new QCheckBox(QObject::tr("Overwrite all sectors (slow full format)"),
                                        &dialog);
    nameConfirmationBox(widgets.full_format, QObject::tr("Overwrite all sectors"));
    widgets.full_format->setToolTip(fullFormatTooltip());
    widgets.raw_format_confirm = new QCheckBox(
        QObject::tr("I understand this erases the partition and creates a new ext file system."),
        &dialog);
    nameConfirmationBox(widgets.raw_format_confirm, QObject::tr("Confirm ext filesystem format"));

    dialog.formLayout()->addRow(QObject::tr("File system:"), widgets.file_system);
    dialog.formLayout()->addRow(QObject::tr("Cluster size:"), widgets.allocation_unit);
    dialog.formLayout()->addRow(QObject::tr("Swap page size:"), widgets.swap_page_size);
    dialog.formLayout()->addRow(QObject::tr("Label:"), widgets.label);
    dialog.formLayout()->addRow(QObject::tr("Additional APFS volumes:"),
                                widgets.apfs_additional_volumes);
    dialog.formLayout()->addRow(QString(), widgets.apfs_encrypt);
    dialog.formLayout()->addRow(QObject::tr("Volume password:"), widgets.apfs_volume_password);
    dialog.formLayout()->addRow(QObject::tr("Recovery key:"), widgets.apfs_recovery_key);
    dialog.formLayout()->addRow(QString(), widgets.full_format);
    // The confirmation spans the form: in the field column a long one ran past the dialog's edge.
    dialog.formLayout()->addRow(widgets.raw_format_confirm);
    return widgets;
}

void updateFormatPartitionPreview(PartitionOperationDialog& dialog,
                                  const FormatPartitionWidgets& widgets) {
    const RawFormatKind raw_kind = rawFormatKindForFileSystem(widgets.file_system->currentText());
    const bool raw_selected = raw_kind != RawFormatKind::None;
    const bool swap_selected = raw_kind == RawFormatKind::Swap;
    const bool apfs_selected = isApfsFilesystem(widgets.file_system->currentText());

    const bool encrypt_checked = apfs_selected && widgets.apfs_encrypt->isChecked();

    // Whole rows: hiding only the field left its label ("Swap page size:") with nothing beside it.
    QFormLayout* form = dialog.formLayout();
    form->setRowVisible(widgets.apfs_additional_volumes, apfs_selected);
    widgets.apfs_additional_volumes->setEnabled(apfs_selected);
    form->setRowVisible(widgets.apfs_encrypt, apfs_selected);
    widgets.apfs_encrypt->setEnabled(apfs_selected);
    form->setRowVisible(widgets.apfs_volume_password, encrypt_checked);
    widgets.apfs_volume_password->setEnabled(encrypt_checked);
    form->setRowVisible(widgets.apfs_recovery_key, encrypt_checked);
    widgets.apfs_recovery_key->setEnabled(encrypt_checked);
    widgets.allocation_unit->setEnabled(!raw_selected);
    widgets.full_format->setEnabled(!raw_selected);
    form->setRowVisible(widgets.swap_page_size, swap_selected);
    widgets.swap_page_size->setEnabled(swap_selected);
    form->setRowVisible(widgets.raw_format_confirm, raw_selected);
    widgets.raw_format_confirm->setText(rawFormatConfirmationText(raw_kind));
    // Its text changes with the file system; the dialog widens to the new text so none is cut.
    if (QLayout* layout = dialog.layout(); layout != nullptr) {
        layout->activate();
        dialog.resize(dialog.size().expandedTo(dialog.minimumSizeHint()));
    }
    nameConfirmationBox(widgets.raw_format_confirm, rawFormatConfirmationAccessibleName(raw_kind));
    const bool encrypt_ready = !encrypt_checked || !widgets.apfs_volume_password->text().isEmpty();
    const QString refusal = raw_selected
                                ? QString()
                                : offerWindowsFormatChoices(widgets.allocation_unit,
                                                            widgets.file_system->currentText(),
                                                            widgets.partition_bytes,
                                                            widgets.label->text());
    dialog.setAcceptEnabled((!raw_selected || widgets.raw_format_confirm->isChecked()) &&
                            encrypt_ready && refusal.isEmpty());
    dialog.setPreviewText(formatPartitionPreviewText(widgets, raw_kind) +
                          (refusal.isEmpty() ? QString() : QStringLiteral("\n") + refusal));
}

void connectFormatPartitionControls(PartitionOperationDialog& dialog,
                                    const FormatPartitionWidgets& widgets) {
    auto update_preview = [&dialog, widgets]() {
        updateFormatPartitionPreview(dialog, widgets);
    };
    QObject::connect(widgets.file_system, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(
        widgets.allocation_unit, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(
        widgets.swap_page_size, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(widgets.label, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(
        widgets.apfs_additional_volumes, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(widgets.apfs_encrypt, &QCheckBox::toggled, &dialog, update_preview);
    QObject::connect(
        widgets.apfs_volume_password, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(widgets.raw_format_confirm, &QCheckBox::toggled, &dialog, update_preview);
}

// Parses the Format dialog's comma-separated "Additional APFS volumes" field into a
// trimmed, non-empty JSON array (empty when no extra volumes were entered).
QJsonArray apfsAdditionalVolumesArray(const QLineEdit* field) {
    QJsonArray volumes;
    if (field == nullptr) {
        return volumes;
    }
    const QStringList names = field->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& name : names) {
        const QString trimmed = name.trimmed();
        if (!trimmed.isEmpty()) {
            volumes.append(trimmed);
        }
    }
    return volumes;
}

QJsonObject formatPartitionPayload(const FormatPartitionWidgets& widgets,
                                   const PartitionInfoEx& partition) {
    const QString file_system = widgets.file_system->currentText();
    QJsonObject payload = sak::formatPartitionPayload(FormatPartitionChoices{
        .file_system = file_system,
        .allocation_unit_bytes = selectedAllocationUnitBytes(widgets.allocation_unit),
        .label = widgets.label->text(),
        .full_format = widgets.full_format->isChecked()});
    if (isExtFilesystem(file_system) || isHfsFilesystem(file_system) ||
        isApfsFilesystem(file_system) || isLinuxSwapFilesystem(file_system)) {
        payload[QStringLiteral("non_native_file_system_tool")] = true;
        payload[QStringLiteral("target_path")] = nonNativeFilesystemWriteTargetPath(&partition);
        payload[QStringLiteral("target_wipe_confirmed")] = widgets.raw_format_confirm->isChecked();
    }
    if (isApfsFilesystem(file_system)) {
        const QJsonArray additional_volumes =
            apfsAdditionalVolumesArray(widgets.apfs_additional_volumes);
        if (!additional_volumes.isEmpty()) {
            payload[QStringLiteral("apfs_additional_volume_names")] = additional_volumes;
        }
        if (widgets.apfs_encrypt->isChecked()) {
            payload[QStringLiteral("apfs_encrypt_volume")] = true;
            payload[QStringLiteral("apfs_volume_password")] = widgets.apfs_volume_password->text();
            const QString recovery_key = widgets.apfs_recovery_key->text();
            if (!recovery_key.isEmpty()) {
                payload[QStringLiteral("apfs_recovery_key")] = recovery_key;
            }
        }
    }
    if (isLinuxSwapFilesystem(file_system)) {
        payload[QStringLiteral("linux_swap_page_size_bytes")] =
            widgets.swap_page_size->currentText();
    }
    return payload;
}

void setAllocationUnitBytes(QComboBox* combo, uint64_t bytes) {
    if (combo == nullptr) {
        return;
    }
    for (int index = 0; index < combo->count(); ++index) {
        if (combo->itemData(index).toULongLong() == bytes) {
            combo->setCurrentIndex(index);
            return;
        }
    }
}

ClusterSizeWidgets addClusterSizeControls(PartitionOperationDialog& dialog,
                                          const PartitionVolumeInfo& volume) {
    ClusterSizeWidgets widgets;
    widgets.file_system = new QComboBox(&dialog);
    widgets.file_system->addItems({QStringLiteral("NTFS"),
                                   QStringLiteral("exFAT"),
                                   QStringLiteral("FAT32"),
                                   QStringLiteral("ReFS")});
    widgets.file_system->setAccessibleName(QObject::tr("Cluster file system"));
    setComboCurrentTextCaseInsensitive(widgets.file_system, volume.file_system.trimmed());

    widgets.allocation_unit = createAllocationUnitSelector(&dialog);
    widgets.allocation_unit->setAccessibleName(QObject::tr("Target cluster size"));
    setAllocationUnitBytes(widgets.allocation_unit, kAllocationUnit4KbBytes);

    widgets.label = new QLineEdit(volume.label, &dialog);
    widgets.label->setAccessibleName(QObject::tr("Cluster volume label"));

    auto* backup_row = new QWidget(&dialog);
    auto* backup_layout = new QHBoxLayout(backup_row);
    backup_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    backup_layout->setSpacing(ui::kSpacingSmall);
    widgets.backup_directory = new QLineEdit(&dialog);
    widgets.backup_directory->setAccessibleName(QObject::tr("Cluster backup directory"));
    widgets.browse_backup = new QPushButton(QObject::tr("Browse..."), &dialog);
    widgets.browse_backup->setAccessibleName(QObject::tr("Browse cluster backup directory"));
    widgets.browse_backup->setStyleSheet(ui::kSecondaryButtonStyle);
    backup_layout->addWidget(widgets.backup_directory, 1);
    backup_layout->addWidget(widgets.browse_backup);

    widgets.confirmation = new QCheckBox(
        QObject::tr("I understand this will reformat the selected volume after backup."), &dialog);
    nameConfirmationBox(widgets.confirmation,
                        QObject::tr("Confirm cluster-size reformat backup and restore"));

    dialog.formLayout()->addRow(QObject::tr("File system:"), widgets.file_system);
    dialog.formLayout()->addRow(QObject::tr("Target cluster size:"), widgets.allocation_unit);
    dialog.formLayout()->addRow(QObject::tr("Label:"), widgets.label);
    dialog.formLayout()->addRow(QObject::tr("Backup directory:"), backup_row);
    dialog.formLayout()->addRow(QString(), widgets.confirmation);
    return widgets;
}

QString resolvedStorageVolumeIdentity(const QString& path) {
    const QString normalized = QDir::fromNativeSeparators(path.trimmed());
#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
    if (!g_partition_storage_device_fixtures.isEmpty()) {
        return g_partition_storage_device_fixtures.value(normalized).toString();
    }
#endif
    return resolvePartitionPathVolumeIdentity(path).volume_guid;
}

PartitionActionAvailability destructiveBackupAvailability(
    const QString& backup, const QVector<const PartitionVolumeInfo*>& protected_volumes) {
    if (backup.isEmpty()) {
        return {.enabled = false, .reason = QObject::tr("Choose a backup directory.")};
    }
    const QString backup_device = normalizedStorageIdentity(resolvedStorageVolumeIdentity(backup));
    if (backup_device.isEmpty()) {
        return {.enabled = false,
                .reason = QObject::tr(
                    "Backup volume identity could not be resolved. Choose a mounted directory.")};
    }
    for (const auto* volume : protected_volumes) {
        const QString protected_device =
            volume != nullptr ? normalizedStorageIdentity(volume->volume_guid) : QString();
        if (protected_device.isEmpty()) {
            return {.enabled = false,
                    .reason = QObject::tr("Source volume identity could not be resolved. Refresh "
                                          "disks and retry.")};
        }
        if (protected_device.compare(backup_device, Qt::CaseInsensitive) == 0) {
            return {.enabled = false,
                    .reason = QObject::tr(
                        "Backup directory is on a source volume that would be erased.")};
        }
    }
    return {.enabled = true, .reason = {}};
}

PartitionActionAvailability clusterBackupAvailability(const QString& backup,
                                                      const PartitionVolumeInfo& volume) {
    return destructiveBackupAvailability(backup, {&volume});
}

void updateClusterSizePreview(PartitionOperationDialog& dialog,
                              const ClusterSizeWidgets& widgets,
                              const PartitionVolumeInfo& volume) {
    const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
    const bool cluster_selected = selectedAllocationUnitBytes(widgets.allocation_unit) !=
                                  kAllocationUnitDefaultBytes;
    const auto backup_availability = clusterBackupAvailability(backup, volume);
    dialog.setAcceptEnabled(cluster_selected && backup_availability.enabled &&
                            widgets.confirmation->isChecked());
    if (!backup_availability.enabled) {
        dialog.setPreviewText(backup_availability.reason);
        return;
    }
    dialog.setPreviewText(
        QObject::tr("Back up %1: to %2. Reformat as %3 with %4. Restore files and "
                    "compare SHA-256 manifests before reporting success.")
            .arg(volume.drive_letter.left(1).toUpper(),
                 backup.isEmpty() ? QObject::tr("(choose backup directory)") : backup,
                 widgets.file_system->currentText(),
                 selectedAllocationUnitText(widgets.allocation_unit)));
}

void connectClusterSizeControls(PartitionOperationDialog& dialog,
                                const ClusterSizeWidgets& widgets,
                                const PartitionVolumeInfo& volume) {
    const ClusterSizeWidgets& controls = widgets;
    const PartitionVolumeInfo& volume_copy = volume;
    auto update_preview = [&dialog, controls, volume_copy]() {
        updateClusterSizePreview(dialog, controls, volume_copy);
    };
    QObject::connect(controls.file_system, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(
        controls.allocation_unit, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(controls.label, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(controls.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(controls.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    QObject::connect(
        controls.browse_backup,
        &QPushButton::clicked,
        &dialog,
        [&dialog, controls]() {
            const QString path =
                QFileDialog::getExistingDirectory(&dialog,
                                                  QObject::tr("Cluster Size Backup Directory"),
                                                  controls.backup_directory->text());
            if (!path.isEmpty()) {
                controls.backup_directory->setText(QDir::toNativeSeparators(path));
            }
        },
        Qt::QueuedConnection);
}

QJsonObject clusterSizePayload(const ClusterSizeWidgets& widgets,
                               const PartitionVolumeInfo& volume) {
    return sak::clusterSizePayload(
        volume,
        FormatPartitionChoices{.file_system = widgets.file_system->currentText(),
                               .allocation_unit_bytes =
                                   selectedAllocationUnitBytes(widgets.allocation_unit),
                               .label = widgets.label->text()},
        BackupRestoreChoices{.backup_directory = QDir::toNativeSeparators(
                                 widgets.backup_directory->text().trimmed()),
                             .confirmed = widgets.confirmation->isChecked()});
}

uint64_t selectedAllocateBytes(const AllocateFreeSpaceWidgets& widgets) {
    const uint64_t requested = static_cast<uint64_t>(widgets.amount_mb->value()) * kMegabyteBytes;
    return std::min(requested, widgets.max_allocate_bytes);
}

bool backupIsOffAllocatedVolumes(const QString& backup,
                                 const PartitionInfoEx& target,
                                 const PartitionInfoEx& donor) {
    const auto* target_volume = target.volume ? &*target.volume : nullptr;
    const auto* donor_volume = donor.volume ? &*donor.volume : nullptr;
    return destructiveBackupAvailability(backup, {target_volume, donor_volume}).enabled;
}

bool backupIsOffPartitionVolume(const QString& backup, const PartitionInfoEx& partition) {
    const auto* volume = partition.volume ? &*partition.volume : nullptr;
    return destructiveBackupAvailability(backup, {volume}).enabled;
}

BackupRestoreWidgets addBackupRestoreControls(PartitionOperationDialog& dialog,
                                              const QString& backup_accessible_name,
                                              const QString& browse_accessible_name,
                                              const QString& confirmation_text,
                                              const QString& confirmation_accessible_name) {
    BackupRestoreWidgets widgets;
    auto* backup_row = new QWidget(&dialog);
    auto* backup_layout = new QHBoxLayout(backup_row);
    backup_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    backup_layout->setSpacing(ui::kSpacingSmall);
    widgets.backup_directory = new QLineEdit(&dialog);
    widgets.backup_directory->setAccessibleName(backup_accessible_name);
    widgets.browse_backup = new QPushButton(QObject::tr("Browse..."), &dialog);
    widgets.browse_backup->setAccessibleName(browse_accessible_name);
    widgets.browse_backup->setStyleSheet(ui::kSecondaryButtonStyle);
    backup_layout->addWidget(widgets.backup_directory, 1);
    backup_layout->addWidget(widgets.browse_backup);
    widgets.confirmation = new QCheckBox(confirmation_text, &dialog);
    nameConfirmationBox(widgets.confirmation, confirmation_accessible_name);
    widgets.status = new QLabel(&dialog);
    widgets.status->setWordWrap(true);
    widgets.status->setAccessibleDescription(QObject::tr("Backup restore status"));
    dialog.formLayout()->addRow(QObject::tr("Backup directory:"), backup_row);
    dialog.formLayout()->addRow(QObject::tr("Status:"), widgets.status);
    dialog.formLayout()->addRow(QString(), widgets.confirmation);
    return widgets;
}

void connectBackupBrowse(QDialog& dialog,
                         const BackupRestoreWidgets& widgets,
                         const QString& title) {
    QObject::connect(
        widgets.browse_backup,
        &QPushButton::clicked,
        &dialog,
        [&dialog, widgets, title]() {
            const QString path =
                QFileDialog::getExistingDirectory(&dialog, title, widgets.backup_directory->text());
            if (!path.isEmpty()) {
                widgets.backup_directory->setText(QDir::toNativeSeparators(path));
            }
        },
        Qt::QueuedConnection);
}

QString freeSpaceChoiceLabel(const PartitionInfoEx& partition, bool move_partition_start) {
    const QString action = move_partition_start ? QObject::tr("Move/extend")
                                                : QObject::tr("Extend");
    if (partition.volume && !partition.volume->drive_letter.isEmpty()) {
        return QObject::tr("%1 Partition %2 (%3:)")
            .arg(action)
            .arg(partition.partition_number.value())
            .arg(partition.volume->drive_letter.left(1).toUpper());
    }
    return QObject::tr("%1 Partition %2").arg(action).arg(partition.partition_number.value());
}

QVector<FreeSpaceAllocationChoice> freeSpaceAllocationChoices(const PartitionInfoEx* previous,
                                                              const PartitionInfoEx* next) {
    QVector<FreeSpaceAllocationChoice> choices;
    if (previous != nullptr) {
        choices.append({.partition_number = previous->partition_number.value(),
                        .label = freeSpaceChoiceLabel(*previous, false),
                        .move_partition_start = false});
    }
    if (next != nullptr) {
        choices.append({.partition_number = next->partition_number.value(),
                        .label = freeSpaceChoiceLabel(*next, true),
                        .move_partition_start = true});
    }
    return choices;
}

FreeSpaceAllocationWidgets addFreeSpaceAllocationControls(
    PartitionOperationDialog& dialog,
    const QVector<FreeSpaceAllocationChoice>& choices,
    uint64_t free_bytes) {
    FreeSpaceAllocationWidgets widgets;
    widgets.choices = choices;
    widgets.free_bytes = free_bytes;

    widgets.target_partition = new QComboBox(&dialog);
    widgets.target_partition->setAccessibleName(
        QObject::tr("Allocate free space target partition"));
    for (const auto& choice : choices) {
        widgets.target_partition->addItem(choice.label);
    }
    dialog.formLayout()->addRow(QObject::tr("Target:"), widgets.target_partition);

    const int max_mb = std::max(
        1, static_cast<int>(std::min<uint64_t>(kMaxSizeInputMb, free_bytes / kMegabyteBytes)));
    widgets.amount_mb = new QSpinBox(&dialog);
    widgets.amount_mb->setRange(1, max_mb);
    widgets.amount_mb->setValue(max_mb);
    widgets.amount_mb->setSuffix(QObject::tr(" MB"));
    widgets.amount_mb->setAccessibleName(QObject::tr("Allocate free space amount"));
    widgets.amount_handle = createSizeHandle(&dialog,
                                             QObject::tr("Allocate free space amount handle"),
                                             widgets.amount_mb->minimum(),
                                             widgets.amount_mb->maximum(),
                                             widgets.amount_mb->value());
    dialog.formLayout()->addRow(QObject::tr("Amount:"), widgets.amount_mb);
    dialog.formLayout()->addRow(QObject::tr("Amount handle:"), widgets.amount_handle);

    widgets.backup =
        addBackupRestoreControls(dialog,
                                 QObject::tr("Allocate free space to backup directory"),
                                 QObject::tr("Browse allocate free space to backup directory"),
                                 QObject::tr("I understand this will back up, delete, recreate, "
                                             "restore, and verify the moved partition."),
                                 QObject::tr("Confirm allocate free space to backup and restore"));
    widgets.preview = new OperationSizePreviewWidget(&dialog);
    dialog.addVisualPreview(widgets.preview);
    return widgets;
}

uint64_t selectedFreeSpaceAllocationBytes(const FreeSpaceAllocationWidgets& widgets) {
    const uint64_t requested = static_cast<uint64_t>(widgets.amount_mb->value()) * kMegabyteBytes;
    return std::min(requested, widgets.free_bytes);
}

FreeSpaceAllocationChoice selectedFreeSpaceChoice(const FreeSpaceAllocationWidgets& widgets) {
    const int max_index = std::max(0, static_cast<int>(widgets.choices.size()) - 1);
    const int index = std::clamp(widgets.target_partition->currentIndex(), 0, max_index);
    return widgets.choices.at(index);
}

const PartitionInfoEx* selectedFreeSpacePartition(const FreeSpaceAllocationWidgets& widgets,
                                                  const PartitionDiskInfo& disk) {
    return PartitionSafetyValidator::findPartition(
        disk, PartitionNumber{selectedFreeSpaceChoice(widgets).partition_number});
}

bool freeSpaceSelectionCanQueue(const FreeSpaceAllocationChoice& choice,
                                const PartitionInfoEx* partition,
                                const FreeSpaceAllocationWidgets& widgets,
                                uint64_t amount_bytes) {
    if (partition == nullptr || amount_bytes == 0) {
        return false;
    }
    if (!choice.move_partition_start) {
        return true;
    }
    const QString backup =
        QDir::toNativeSeparators(widgets.backup.backup_directory->text().trimmed());
    return partition->volume && backupIsOffPartitionVolume(backup, *partition) &&
           widgets.backup.confirmation->isChecked();
}

void updateFreeSpaceBackupControls(const BackupRestoreWidgets& backup, bool move_mode) {
    backup.backup_directory->setEnabled(move_mode);
    backup.browse_backup->setEnabled(move_mode);
    backup.confirmation->setEnabled(move_mode);
    backup.status->setText(
        move_mode
            ? QObject::tr("Moving a partition into preceding free space uses off-volume backup, "
                          "recreate, restore, SHA-256 compare, and repair scan.")
            : QObject::tr("Extending into following free space uses Windows online resize; no "
                          "backup/recreate step is needed for this path."));
}

void updateFreeSpaceAllocationPreview(PartitionOperationDialog& dialog,
                                      const FreeSpaceAllocationWidgets& widgets,
                                      const PartitionDiskInfo& disk) {
    const auto choice = selectedFreeSpaceChoice(widgets);
    const auto* partition = selectedFreeSpacePartition(widgets, disk);
    const uint64_t amount_bytes = selectedFreeSpaceAllocationBytes(widgets);
    if ((partition == nullptr) || amount_bytes == 0) {
        dialog.setAcceptEnabled(false);
        return;
    }

    const QString backup_path =
        QDir::toNativeSeparators(widgets.backup.backup_directory->text().trimmed());
    const bool move_mode = choice.move_partition_start;
    const bool can_queue = !move_mode || (partition->volume &&
                                          backupIsOffPartitionVolume(backup_path, *partition) &&
                                          widgets.backup.confirmation->isChecked());
    updateFreeSpaceBackupControls(widgets.backup, move_mode);
    widgets.preview->setRows(
        {{.label = QObject::tr("Target"),
          .total_bytes = saturatingAdd(partition->size_bytes, amount_bytes),
          .filled_bytes = saturatingAdd(partition->size_bytes, amount_bytes),
          .fill_color = QColor(QString::fromLatin1(ui::kColorSuccess)),
          .text =
              QObject::tr("%1 after allocation")
                  .arg(formatPartitionBytes(saturatingAdd(partition->size_bytes, amount_bytes)))},
         {.label = QObject::tr("Free"),
          .total_bytes = widgets.free_bytes,
          .filled_bytes = widgets.free_bytes - amount_bytes,
          .fill_color = QApplication::palette().color(QPalette::Midlight),
          .text = QObject::tr("%1 remains")
                      .arg(formatPartitionBytes(widgets.free_bytes - amount_bytes))}});
    dialog.setAcceptEnabled(can_queue);
    dialog.setPreviewText(
        move_mode ? QObject::tr("Back up partition %1, recreate it %2 earlier and %3 larger, "
                                "restore files, and verify hashes.")
                        .arg(partition->partition_number.value())
                        .arg(formatPartitionBytes(amount_bytes), formatPartitionBytes(amount_bytes))
                  : QObject::tr("Extend partition %1 by %2 into selected adjacent free space.")
                        .arg(partition->partition_number.value())
                        .arg(formatPartitionBytes(amount_bytes)));
}

BackupRestoreChoices backupRestoreChoices(const BackupRestoreWidgets& widgets) {
    return {.backup_directory =
                QDir::toNativeSeparators(widgets.backup_directory->text().trimmed()),
            .confirmed = widgets.confirmation->isChecked()};
}

AllocateFreeSpaceWidgets addAllocateFreeSpaceControls(PartitionOperationDialog& dialog,
                                                      const PartitionInfoEx& target,
                                                      const PartitionInfoEx& donor,
                                                      uint64_t max_allocate_bytes) {
    AllocateFreeSpaceWidgets widgets;
    widgets.target_bytes = target.size_bytes;
    widgets.donor_bytes = donor.size_bytes;
    widgets.max_allocate_bytes = max_allocate_bytes;

    const int max_mb = std::max(
        1,
        static_cast<int>(std::min<uint64_t>(kMaxSizeInputMb, max_allocate_bytes / kMegabyteBytes)));
    widgets.amount_mb = new QSpinBox(&dialog);
    widgets.amount_mb->setRange(1, max_mb);
    widgets.amount_mb->setValue(std::min(kDefaultCreateSizeMb, max_mb));
    widgets.amount_mb->setSuffix(QObject::tr(" MB"));
    widgets.amount_mb->setAccessibleName(QObject::tr("Allocate free space amount"));
    widgets.amount_handle = createSizeHandle(&dialog,
                                             QObject::tr("Allocate free space amount handle"),
                                             widgets.amount_mb->minimum(),
                                             widgets.amount_mb->maximum(),
                                             widgets.amount_mb->value());

    auto* backup_row = new QWidget(&dialog);
    auto* backup_layout = new QHBoxLayout(backup_row);
    backup_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    backup_layout->setSpacing(ui::kSpacingSmall);
    widgets.backup_directory = new QLineEdit(&dialog);
    widgets.backup_directory->setAccessibleName(QObject::tr("Allocate donor backup directory"));
    widgets.browse_backup = new QPushButton(QObject::tr("Browse..."), &dialog);
    widgets.browse_backup->setAccessibleName(QObject::tr("Browse allocate donor backup directory"));
    widgets.browse_backup->setStyleSheet(ui::kSecondaryButtonStyle);
    backup_layout->addWidget(widgets.backup_directory, 1);
    backup_layout->addWidget(widgets.browse_backup);

    widgets.confirmation =
        new QCheckBox(QObject::tr("I understand the donor volume will be backed up, deleted, "
                                  "recreated, restored, and verified."),
                      &dialog);
    nameConfirmationBox(widgets.confirmation,
                        QObject::tr("Confirm allocate-free-space backup and restore"));
    widgets.donor_status = new QLabel(&dialog);
    widgets.donor_status->setWordWrap(true);
    widgets.donor_status->setAccessibleDescription(QObject::tr("Allocate free space donor status"));

    dialog.formLayout()->addRow(QObject::tr("Amount:"), widgets.amount_mb);
    dialog.formLayout()->addRow(QObject::tr("Amount handle:"), widgets.amount_handle);
    dialog.formLayout()->addRow(QObject::tr("Backup directory:"), backup_row);
    dialog.formLayout()->addRow(QObject::tr("Donor:"), widgets.donor_status);
    dialog.formLayout()->addRow(QString(), widgets.confirmation);
    widgets.size_preview = new OperationSizePreviewWidget(&dialog);
    dialog.addVisualPreview(widgets.size_preview);
    return widgets;
}

void updateAllocateFreeSpacePreview(PartitionOperationDialog& dialog,
                                    const AllocateFreeSpaceWidgets& widgets,
                                    const PartitionInfoEx& target,
                                    const PartitionInfoEx& donor) {
    const uint64_t amount_bytes = selectedAllocateBytes(widgets);
    const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
    const uint64_t target_after = saturatingAdd(widgets.target_bytes, amount_bytes);
    const uint64_t donor_after =
        widgets.donor_bytes > amount_bytes ? widgets.donor_bytes - amount_bytes : 0;
    const uint64_t scale_bytes = std::max(target_after, widgets.donor_bytes);
    widgets.size_preview->setRows(
        {{.label = QObject::tr("Target"),
          .total_bytes = scale_bytes,
          .filled_bytes = target_after,
          .fill_color = QColor(QString::fromLatin1(ui::kColorSuccess)),
          .text = QObject::tr("%1 after allocation").arg(formatPartitionBytes(target_after))},
         {.label = QObject::tr("Donor"),
          .total_bytes = scale_bytes,
          .filled_bytes = donor_after,
          .fill_color = QColor(QString::fromLatin1(ui::kColorWarning)),
          .text = QObject::tr("%1 after restore").arg(formatPartitionBytes(donor_after))}});
    const QString donor_letter = donor.volume ? donor.volume->drive_letter.left(1).toUpper()
                                              : QStringLiteral("?");
    widgets.donor_status->setText(
        QObject::tr("Disk %1 Partition %2 (%3:) can donate up to %4 while retaining existing "
                    "data plus reserve.")
            .arg(donor.disk_number.value())
            .arg(donor.partition_number.value())
            .arg(donor_letter, formatPartitionBytes(widgets.max_allocate_bytes)));
    {
        const QSignalBlocker handle_blocker(widgets.amount_handle);
        widgets.amount_handle->setRange(widgets.amount_mb->minimum(), widgets.amount_mb->maximum());
        widgets.amount_handle->setValue(widgets.amount_mb->value());
    }
    const bool can_queue = amount_bytes > 0 && backupIsOffAllocatedVolumes(backup, target, donor) &&
                           widgets.confirmation->isChecked();
    dialog.setAcceptEnabled(can_queue);
    dialog.setPreviewText(
        QObject::tr("Back up donor %1:, delete donor, extend selected partition by %2, recreate "
                    "donor, restore files, and compare SHA-256 manifests. Backup: %3")
            .arg(donor_letter,
                 formatPartitionBytes(amount_bytes),
                 backup.isEmpty() ? QObject::tr("(choose backup directory)") : backup));
}

void connectAllocateFreeSpaceControls(PartitionOperationDialog& dialog,
                                      const AllocateFreeSpaceWidgets& widgets,
                                      const PartitionInfoEx& target,
                                      const PartitionInfoEx& donor) {
    const AllocateFreeSpaceWidgets& controls = widgets;
    const PartitionInfoEx& target_copy = target;
    const PartitionInfoEx& donor_copy = donor;
    auto update_preview = [&dialog, controls, target_copy, donor_copy]() {
        updateAllocateFreeSpacePreview(dialog, controls, target_copy, donor_copy);
    };
    QObject::connect(controls.amount_mb, &QSpinBox::valueChanged, &dialog, update_preview);
    QObject::connect(controls.amount_handle,
                     &QSlider::valueChanged,
                     &dialog,
                     [controls](int value) { controls.amount_mb->setValue(value); });
    QObject::connect(controls.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(controls.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    QObject::connect(
        controls.browse_backup,
        &QPushButton::clicked,
        &dialog,
        [&dialog, controls]() {
            const QString path = QFileDialog::getExistingDirectory(
                &dialog,
                QObject::tr("Allocate Free Space Backup Directory"),
                controls.backup_directory->text());
            if (!path.isEmpty()) {
                controls.backup_directory->setText(QDir::toNativeSeparators(path));
            }
        },
        Qt::QueuedConnection);
}

QJsonObject allocateFreeSpacePayload(const AllocateFreeSpaceWidgets& widgets,
                                     const PartitionInfoEx& donor) {
    return sak::allocateFreeSpacePayload(
        donor,
        selectedAllocateBytes(widgets),
        BackupRestoreChoices{.backup_directory = QDir::toNativeSeparators(
                                 widgets.backup_directory->text().trimmed()),
                             .confirmed = widgets.confirmation->isChecked()});
}

QString selectedQuickPartitionPresetName(const QuickPartitionWidgets& widgets) {
    return (widgets.preset_selector != nullptr) ? widgets.preset_selector->currentData().toString()
                                                : QString();
}

void refreshQuickPartitionPresetSelector(const QuickPartitionWidgets& widgets,
                                         const QString& select_name = QString()) {
    if (widgets.preset_selector == nullptr) {
        return;
    }
    const QSignalBlocker blocker(widgets.preset_selector);
    widgets.preset_selector->clear();
    widgets.preset_selector->addItem(QObject::tr("No saved preset"), QString());
    const auto presets = quickPartitionPresetArray();
    for (const auto& value : presets) {
        const QString name = quickPartitionPresetName(value.toObject());
        if (!name.isEmpty()) {
            widgets.preset_selector->addItem(name, name);
        }
    }
    if (!select_name.isEmpty()) {
        const int index = widgets.preset_selector->findData(select_name);
        if (index >= 0) {
            widgets.preset_selector->setCurrentIndex(index);
        }
    }
    const bool has_preset = !widgets.preset_selector->currentData().toString().isEmpty();
    if (widgets.preset_load != nullptr) {
        widgets.preset_load->setEnabled(has_preset);
    }
    if (widgets.preset_delete != nullptr) {
        widgets.preset_delete->setEnabled(has_preset);
    }
}

QJsonObject quickPartitionOptions(const QuickPartitionWidgets& widgets) {
    QJsonObject options;
    options[QStringLiteral("partition_count")] = widgets.partition_count->value();
    options[QStringLiteral("partition_scheme")] = widgets.partition_style->currentData().toString();
    options[QStringLiteral("size_mode")] = widgets.size_mode->currentData().toString();
    options[QStringLiteral("file_system")] = widgets.file_system->currentText();
    options[QStringLiteral("allocation_unit_bytes")] =
        QString::number(selectedAllocationUnitBytes(widgets.allocation_unit));
    options[QStringLiteral("label_prefix")] = widgets.label_prefix->text();
    if (quickPartitionCustomMode(widgets)) {
        options[QStringLiteral("custom_labels")] = quickPartitionLabelsJson(widgets);
        options[QStringLiteral("custom_size_bytes")] =
            quickPartitionSizeJson(quickPartitionSizesFromWidgets(widgets, 0));
    }
    options[QStringLiteral("full_format")] = widgets.full_format->isChecked();
    return options;
}

QString selectedQuickPartitionScheme(const QuickPartitionWidgets& widgets,
                                     const PartitionDiskInfo& disk) {
    const QString selected = (widgets.partition_style != nullptr)
                                 ? widgets.partition_style->currentData().toString()
                                 : QString();
    if (!selected.isEmpty()) {
        return selected;
    }
    return disk.partition_style.toUpper();
}

QString quickPartitionBlocker(const PartitionDiskInfo* disk) {
    if (disk == nullptr) {
        return QObject::tr("Select a disk before quick partition.");
    }
    if (disk->is_system || disk->is_read_only || disk->is_dynamic || disk->is_storage_spaces) {
        return QObject::tr(
            "Quick Partition is blocked for system, read-only, dynamic, or Storage Spaces disks.");
    }
    const auto minimum_bytes = static_cast<uint64_t>(kQuickPartitionMinimumSizeMb) * kMegabyteBytes;
    return quickPartitionUsableBytes(*disk) < minimum_bytes
               ? QObject::tr("Disk is too small for the minimum quick partition size.")
               : QString();
}

void updateQuickPartitionCountRange(const QuickPartitionWidgets& widgets,
                                    const PartitionDiskInfo& disk) {
    if (widgets.partition_count == nullptr) {
        return;
    }
    const int max_partitions =
        quickPartitionMaxCountForScheme(disk, selectedQuickPartitionScheme(widgets, disk));
    const QSignalBlocker blocker(widgets.partition_count);
    widgets.partition_count->setRange(1, std::max(1, max_partitions));
    widgets.partition_count->setValue(
        std::min(widgets.partition_count->value(), widgets.partition_count->maximum()));
}

void rebuildQuickPartitionTable(const QuickPartitionWidgets& widgets,
                                const PartitionDiskInfo& disk) {
    if ((widgets.partition_table == nullptr) || (widgets.partition_count == nullptr)) {
        return;
    }
    const QSignalBlocker blocker(widgets.partition_table);
    const int count = widgets.partition_count->value();
    const uint64_t usable_bytes = quickPartitionUsableBytes(disk);
    const QVector<uint64_t> equal_sizes = quickPartitionEqualSizes(usable_bytes, count);
    const int usable_mb =
        static_cast<int>(std::min<uint64_t>(usable_bytes / kMegabyteBytes, kMaxSizeInputMb));
    widgets.partition_table->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        auto* label = new QLineEdit(QStringLiteral("Data%1").arg(row + 1), widgets.partition_table);
        label->setAccessibleName(QObject::tr("Quick partition %1 label").arg(row + 1));
        widgets.partition_table->setCellWidget(row, kQuickPartitionLabelColumn, label);

        auto* size = new QSpinBox(widgets.partition_table);
        size->setRange(kQuickPartitionMinimumSizeMb,
                       std::max(kQuickPartitionMinimumSizeMb, usable_mb));
        size->setSingleStep(kSizeHandleSingleStepMb);
        size->setSuffix(QObject::tr(" MB"));
        size->setAccessibleName(QObject::tr("Quick partition %1 size").arg(row + 1));
        const int default_size_mb = static_cast<int>(
            std::min<uint64_t>(equal_sizes.value(row) / kMegabyteBytes, usable_mb));
        size->setValue(std::max(kQuickPartitionMinimumSizeMb, default_size_mb));
        widgets.partition_table->setCellWidget(row, kQuickPartitionSizeColumn, size);
        // The row is as tall as its editors: at the table's default height the label editor
        // was cut to a sliver and the size boxes ran into the next row.
        widgets.partition_table->setRowHeight(
            row, std::max(label->sizeHint().height(), size->sizeHint().height()));
    }
    fitColumnsAndStretchLast(widgets.partition_table);
}

void updateQuickPartitionTableMode(const QuickPartitionWidgets& widgets) {
    const bool custom = quickPartitionCustomMode(widgets);
    if (widgets.partition_table == nullptr) {
        return;
    }
    for (int row = 0; row < widgets.partition_table->rowCount(); ++row) {
        if (auto* label = quickPartitionLabelEditor(widgets, row)) {
            label->setEnabled(custom);
        }
        if (auto* size = quickPartitionSizeEditor(widgets, row)) {
            size->setEnabled(custom);
        }
    }
}

void applyQuickPartitionPresetBasics(const QuickPartitionWidgets& widgets,
                                     const PartitionDiskInfo& disk,
                                     const QJsonObject& preset) {
    const QString scheme = preset.value(QStringLiteral("partition_scheme")).toString();
    if ((widgets.partition_style != nullptr) && widgets.partition_style->isEnabled()) {
        setComboCurrentData(widgets.partition_style, scheme);
    }
    updateQuickPartitionCountRange(widgets, disk);
    if (widgets.partition_count != nullptr) {
        const int requested_count =
            preset.value(QStringLiteral("partition_count")).toInt(widgets.partition_count->value());
        widgets.partition_count->setValue(std::clamp(requested_count,
                                                     widgets.partition_count->minimum(),
                                                     widgets.partition_count->maximum()));
    }
    setComboCurrentData(widgets.size_mode, preset.value(QStringLiteral("size_mode")).toString());
    setComboCurrentTextCaseInsensitive(widgets.file_system,
                                       preset.value(QStringLiteral("file_system")).toString());
    setAllocationUnitBytes(
        widgets.allocation_unit,
        preset.value(QStringLiteral("allocation_unit_bytes")).toString().toULongLong());
    if (widgets.label_prefix != nullptr) {
        widgets.label_prefix->setText(
            preset.value(QStringLiteral("label_prefix")).toString(QStringLiteral("Data")));
    }
    if (widgets.full_format != nullptr) {
        widgets.full_format->setChecked(preset.value(QStringLiteral("full_format")).toBool(false));
    }
}

int quickPartitionPresetSizeMegabytes(const QJsonArray& size_mb,
                                      const QJsonArray& size_bytes,
                                      int row) {
    const int requested_mb = row < size_mb.size() ? size_mb.at(row).toInt() : 0;
    if (requested_mb > 0 || row >= size_bytes.size()) {
        return requested_mb;
    }
    return static_cast<int>(size_bytes.at(row).toString().toULongLong() / kMegabyteBytes);
}

void applyQuickPartitionPresetLabels(const QuickPartitionWidgets& widgets,
                                     const QJsonArray& labels) {
    for (int row = 0; row < widgets.partition_table->rowCount(); ++row) {
        auto* label = quickPartitionLabelEditor(widgets, row);
        if ((label != nullptr) && row < labels.size()) {
            label->setText(labels.at(row).toString());
        }
    }
}

void applyQuickPartitionPresetSizes(const QuickPartitionWidgets& widgets,
                                    const QJsonArray& size_mb,
                                    const QJsonArray& size_bytes) {
    for (int row = 0; row < widgets.partition_table->rowCount(); ++row) {
        auto* size = quickPartitionSizeEditor(widgets, row);
        const int requested_mb = quickPartitionPresetSizeMegabytes(size_mb, size_bytes, row);
        if ((size != nullptr) && requested_mb > 0) {
            size->setValue(std::clamp(requested_mb, size->minimum(), size->maximum()));
        }
    }
}

void applyQuickPartitionPresetCustomRows(const QuickPartitionWidgets& widgets,
                                         const QJsonObject& preset) {
    if (!quickPartitionCustomMode(widgets)) {
        return;
    }
    applyQuickPartitionPresetLabels(widgets,
                                    preset.value(QStringLiteral("custom_labels")).toArray());
    applyQuickPartitionPresetSizes(widgets,
                                   preset.value(QStringLiteral("custom_size_mb")).toArray(),
                                   preset.value(QStringLiteral("custom_size_bytes")).toArray());
}

void applyQuickPartitionPreset(const QuickPartitionWidgets& widgets,
                               const PartitionDiskInfo& disk,
                               const QJsonObject& preset) {
    applyQuickPartitionPresetBasics(widgets, disk, preset);
    rebuildQuickPartitionTable(widgets, disk);
    applyQuickPartitionPresetCustomRows(widgets, preset);
    updateQuickPartitionTableMode(widgets);
}

QWidget* createQuickPartitionPresetRow(PartitionOperationDialog& dialog,
                                       QuickPartitionWidgets& widgets) {
    widgets.preset_selector = new QComboBox(&dialog);
    widgets.preset_selector->setAccessibleName(QObject::tr("Quick partition preset"));
    widgets.preset_load = new QPushButton(QObject::tr("Load"), &dialog);
    widgets.preset_load->setAccessibleName(QObject::tr("Load quick partition preset"));
    widgets.preset_save = new QPushButton(QObject::tr("Save"), &dialog);
    widgets.preset_save->setAccessibleName(QObject::tr("Save quick partition preset"));
    widgets.preset_delete = new QPushButton(QObject::tr("Delete"), &dialog);
    widgets.preset_delete->setAccessibleName(QObject::tr("Delete quick partition preset"));
    // Add to Queue is the dialog's one primary action; the preset buttons beside the preset
    // list are secondary. Save took the theme's primary tone, a second strong button (review 4,
    // Y12, left over until review 5's pictures).
    for (QPushButton* preset_button :
         {widgets.preset_load, widgets.preset_save, widgets.preset_delete}) {
        preset_button->setStyleSheet(ui::kSecondaryButtonStyle);
    }

    auto* preset_row = new QWidget(&dialog);
    auto* preset_layout = new QHBoxLayout(preset_row);
    preset_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    preset_layout->setSpacing(ui::kSpacingTight);
    preset_layout->addWidget(widgets.preset_selector, 1);
    preset_layout->addWidget(widgets.preset_load);
    preset_layout->addWidget(widgets.preset_save);
    preset_layout->addWidget(widgets.preset_delete);
    return preset_row;
}

QTableWidget* createQuickPartitionTable(QWidget* parent) {
    auto* table = new QTableWidget(parent);
    table->setColumnCount(kQuickPartitionColumnCount);
    table->setHorizontalHeaderLabels({QObject::tr("Label"), QObject::tr("Size")});
    table->setMinimumHeight(kQuickPartitionTableMinHeight);
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAccessibleName(QObject::tr("Quick partition labels and sizes"));
    // The label and size editors are cell widgets: in the padded text area they were cut through
    // the middle (UI review F4).
    placeCellWidgetsInWholeCells(table);
    return table;
}

void addQuickPartitionFormRows(const PartitionOperationDialog& dialog,
                               const QuickPartitionWidgets& widgets,
                               QWidget* preset_row) {
    dialog.formLayout()->addRow(QObject::tr("Preset:"), preset_row);
    dialog.formLayout()->addRow(QObject::tr("Partition count:"), widgets.partition_count);
    dialog.formLayout()->addRow(QObject::tr("Partition style:"), widgets.partition_style);
    dialog.formLayout()->addRow(QObject::tr("Size mode:"), widgets.size_mode);
    dialog.formLayout()->addRow(QObject::tr("Partitions:"), widgets.partition_table);
    dialog.formLayout()->addRow(QObject::tr("File system:"), widgets.file_system);
    dialog.formLayout()->addRow(QObject::tr("Cluster size:"), widgets.allocation_unit);
    dialog.formLayout()->addRow(QObject::tr("Label prefix:"), widgets.label_prefix);
    dialog.formLayout()->addRow(QString(), widgets.full_format);
}

QuickPartitionWidgets addQuickPartitionControls(PartitionOperationDialog& dialog,
                                                const PartitionDiskInfo& disk) {
    QuickPartitionWidgets widgets;
    auto* preset_row = createQuickPartitionPresetRow(dialog, widgets);

    widgets.partition_count = new QSpinBox(&dialog);
    widgets.partition_count->setRange(1, quickPartitionRawMaxCount(disk));
    widgets.partition_count->setValue(
        std::min(kQuickPartitionDefaultCount, widgets.partition_count->maximum()));
    widgets.partition_count->setAccessibleName(QObject::tr("Quick partition count"));

    widgets.partition_style = new QComboBox(&dialog);
    widgets.partition_style->setAccessibleName(QObject::tr("Quick partition style"));
    if (diskNeedsInitializeForQuickPartition(disk)) {
        widgets.partition_style->addItem(QStringLiteral("GPT"), QStringLiteral("GPT"));
        widgets.partition_style->addItem(QStringLiteral("MBR"), QStringLiteral("MBR"));
    } else {
        const QString style = disk.partition_style.toUpper();
        widgets.partition_style->addItem(QObject::tr("Keep %1").arg(style), style);
        widgets.partition_style->setEnabled(false);
    }

    widgets.size_mode = new QComboBox(&dialog);
    widgets.size_mode->addItem(QObject::tr("Equal size"), QStringLiteral("equal"));
    widgets.size_mode->addItem(QObject::tr("Custom sizes"), QStringLiteral("custom"));
    widgets.size_mode->setAccessibleName(QObject::tr("Quick partition size mode"));

    widgets.partition_table = createQuickPartitionTable(&dialog);
    widgets.file_system = new QComboBox(&dialog);
    widgets.file_system->addItems(
        {QStringLiteral("NTFS"), QStringLiteral("exFAT"), QStringLiteral("FAT32")});
    widgets.file_system->setAccessibleName(QObject::tr("Quick partition file system"));
    widgets.allocation_unit = createAllocationUnitSelector(&dialog);
    widgets.label_prefix = new QLineEdit(QStringLiteral("Data"), &dialog);
    widgets.label_prefix->setAccessibleName(QObject::tr("Quick partition label prefix"));
    widgets.full_format = new QCheckBox(QObject::tr("Overwrite all sectors (slow full format)"),
                                        &dialog);
    nameConfirmationBox(widgets.full_format, QObject::tr("Quick partition overwrite all sectors"));
    widgets.full_format->setToolTip(fullFormatTooltip());

    addQuickPartitionFormRows(dialog, widgets, preset_row);
    refreshQuickPartitionPresetSelector(widgets);
    updateQuickPartitionCountRange(widgets, disk);
    rebuildQuickPartitionTable(widgets, disk);
    updateQuickPartitionTableMode(widgets);
    return widgets;
}

void updateQuickPartitionPreview(PartitionOperationDialog& dialog,
                                 const QuickPartitionWidgets& widgets,
                                 const PartitionDiskInfo& disk) {
    const uint64_t usable_bytes = quickPartitionUsableBytes(disk);
    const int count = widgets.partition_count->value();
    const QVector<uint64_t> sizes = quickPartitionSizesFromWidgets(widgets, usable_bytes);
    const uint64_t total_bytes = quickPartitionTotalBytes(sizes);
    const uint64_t first_slice_bytes = sizes.isEmpty() ? 0 : sizes.first();
    const auto minimum_bytes = static_cast<uint64_t>(kQuickPartitionMinimumSizeMb) * kMegabyteBytes;
    const QString action_text = diskNeedsInitializeForQuickPartition(disk)
                                    ? QObject::tr("Initialize as %1, then create")
                                          .arg(widgets.partition_style->currentText())
                                : !disk.partitions.isEmpty()
                                    ? QObject::tr("Delete existing partitions, then create")
                                    : QObject::tr("Create");
    updateQuickPartitionTableMode(widgets);
    if (widgets.label_prefix != nullptr) {
        widgets.label_prefix->setEnabled(!quickPartitionCustomMode(widgets));
    }
    const bool sizes_valid = quickPartitionSizesAreValid(sizes, usable_bytes);
    dialog.setAcceptEnabled(sizes_valid && first_slice_bytes >= minimum_bytes);
    if (quickPartitionCustomMode(widgets)) {
        const QString remaining = total_bytes <= usable_bytes
                                      ? formatPartitionBytes(usable_bytes - total_bytes)
                                      : QObject::tr("over capacity");
        const QString scheme_note =
            selectedQuickPartitionScheme(widgets, disk) == QStringLiteral("MBR")
                ? QObject::tr(" MBR uses primary partitions and is capped at four.")
                : QString();
        dialog.setPreviewText(QObject::tr("%1 %2 custom %3 %4, total %5, remaining %6.%7")
                                  .arg(action_text,
                                       QString::number(count),
                                       widgets.file_system->currentText(),
                                       partitionNoun(count),
                                       formatPartitionBytes(total_bytes),
                                       remaining,
                                       scheme_note));
        return;
    }
    const QString scheme_note = selectedQuickPartitionScheme(widgets, disk) == QStringLiteral("MBR")
                                    ? QObject::tr(" MBR primary cap: four partitions.")
                                    : QString();
    dialog.setPreviewText(QObject::tr("%1 %2 equal %3 %4, about %5 each, label prefix \"%6\".%7")
                              .arg(action_text,
                                   QString::number(count),
                                   widgets.file_system->currentText(),
                                   partitionNoun(count),
                                   formatPartitionBytes(first_slice_bytes),
                                   widgets.label_prefix->text(),
                                   scheme_note));
}

using QuickPartitionCallback = std::function<void()>;

void connectQuickPartitionTableEditors(const QuickPartitionWidgets& widgets,
                                       QDialog& dialog,
                                       const QuickPartitionCallback& update_preview) {
    for (int row = 0; row < widgets.partition_table->rowCount(); ++row) {
        if (auto* label = quickPartitionLabelEditor(widgets, row)) {
            QObject::connect(label, &QLineEdit::textChanged, &dialog, update_preview);
        }
        if (auto* size = quickPartitionSizeEditor(widgets, row)) {
            QObject::connect(size, &QSpinBox::valueChanged, &dialog, update_preview);
        }
    }
}

void updateQuickPartitionPresetButtons(const QuickPartitionWidgets& widgets) {
    const bool has_preset = !selectedQuickPartitionPresetName(widgets).isEmpty();
    widgets.preset_load->setEnabled(has_preset);
    widgets.preset_delete->setEnabled(has_preset);
}

void loadQuickPartitionPresetForDialog(const QuickPartitionWidgets& widgets,
                                       const PartitionDiskInfo& disk,
                                       const QuickPartitionCallback& reconnect_editors,
                                       const QuickPartitionCallback& update_preview) {
    const auto preset = findQuickPartitionPreset(selectedQuickPartitionPresetName(widgets));
    if (!preset) {
        return;
    }
    applyQuickPartitionPreset(widgets, disk, *preset);
    reconnect_editors();
    update_preview();
}

void saveQuickPartitionPresetForDialog(QDialog& dialog, const QuickPartitionWidgets& widgets) {
    bool ok = false;
    const QString current_name = selectedQuickPartitionPresetName(widgets);
    const QString suggested_name = current_name.isEmpty() ? QObject::tr("Quick Partition Preset")
                                                          : current_name;
    const QString name = QInputDialog::getText(&dialog,
                                               QObject::tr("Save Quick Partition Preset"),
                                               QObject::tr("Preset name:"),
                                               QLineEdit::Normal,
                                               suggested_name,
                                               &ok)
                             .trimmed()
                             .left(kQuickPartitionPresetNameMaxChars);
    if (!ok || name.isEmpty()) {
        return;
    }
    saveQuickPartitionPreset(name, widgets);
    refreshQuickPartitionPresetSelector(widgets, name);
    updateQuickPartitionPresetButtons(widgets);
}

void deleteQuickPartitionPresetForDialog(const QuickPartitionWidgets& widgets) {
    const QString name = selectedQuickPartitionPresetName(widgets);
    if (name.isEmpty()) {
        return;
    }
    removeQuickPartitionPreset(name);
    refreshQuickPartitionPresetSelector(widgets);
    updateQuickPartitionPresetButtons(widgets);
}

void rebuildQuickPartitionControlsAndPreview(const QuickPartitionWidgets& widgets,
                                             const PartitionDiskInfo& disk,
                                             const QuickPartitionCallback& reconnect_editors,
                                             const QuickPartitionCallback& update_preview) {
    updateQuickPartitionCountRange(widgets, disk);
    rebuildQuickPartitionTable(widgets, disk);
    reconnect_editors();
    update_preview();
}

void connectQuickPartitionPresetControls(QDialog& dialog,
                                         const QuickPartitionWidgets& widgets,
                                         const PartitionDiskInfo& disk,
                                         const QuickPartitionCallback& reconnect_editors,
                                         const QuickPartitionCallback& update_preview) {
    QObject::connect(widgets.preset_selector, &QComboBox::currentTextChanged, &dialog, [widgets]() {
        updateQuickPartitionPresetButtons(widgets);
    });
    QObject::connect(widgets.preset_load,
                     &QPushButton::clicked,
                     &dialog,
                     [widgets, disk, reconnect_editors, update_preview]() {
                         loadQuickPartitionPresetForDialog(
                             widgets, disk, reconnect_editors, update_preview);
                     });
    QObject::connect(
        widgets.preset_save,
        &QPushButton::clicked,
        &dialog,
        [&dialog, widgets]() { saveQuickPartitionPresetForDialog(dialog, widgets); },
        Qt::QueuedConnection);
    QObject::connect(widgets.preset_delete, &QPushButton::clicked, &dialog, [widgets]() {
        deleteQuickPartitionPresetForDialog(widgets);
    });
}

void connectQuickPartitionLiveControls(QDialog& dialog,
                                       const QuickPartitionWidgets& widgets,
                                       const QuickPartitionCallback& rebuild_and_preview,
                                       const QuickPartitionCallback& update_preview) {
    QObject::connect(
        widgets.partition_count, &QSpinBox::valueChanged, &dialog, rebuild_and_preview);
    QObject::connect(
        widgets.partition_style, &QComboBox::currentTextChanged, &dialog, rebuild_and_preview);
    QObject::connect(widgets.size_mode, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(widgets.file_system, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(
        widgets.allocation_unit, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(widgets.label_prefix, &QLineEdit::textChanged, &dialog, update_preview);
}

uint64_t selectedResizeTargetBytes(const ResizePartitionWidgets& widgets) {
    return resizeTargetBytesFromInput(widgets.target_size_mb->value(),
                                      widgets.current_mb,
                                      widgets.current_bytes);
}

QString adjacentResizeMode() {
    return QStringLiteral("adjacent");
}

QString moveStartResizeMode() {
    return QStringLiteral("move_start");
}

QString donorResizeMode() {
    return QStringLiteral("donor");
}

QString selectedResizeMode(const ResizePartitionWidgets& widgets) {
    return widgets.mode->currentData().toString();
}

bool selectedResizeModeCanQueue(const ResizePartitionWidgets& widgets) {
    const QString mode = selectedResizeMode(widgets);
    return mode == adjacentResizeMode() || mode == moveStartResizeMode();
}

bool selectedResizeTargetChanged(const ResizePartitionWidgets& widgets) {
    return selectedResizeTargetBytes(widgets) != widgets.current_bytes;
}

QComboBox* createResizeModeSelector(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    combo->setAccessibleName(QObject::tr("Move resize mode"));
    combo->addItem(QObject::tr("Resize or extend with adjacent free space"), adjacentResizeMode());
    combo->addItem(QObject::tr("Move partition start"), moveStartResizeMode());
    combo->addItem(QObject::tr("Extend from donor partition"), donorResizeMode());
    return combo;
}

QComboBox* createResizeDonorSelector(QWidget* parent,
                                     const PartitionDiskInfo& disk,
                                     const PartitionInfoEx& selected_partition) {
    auto* combo = new QComboBox(parent);
    combo->setAccessibleName(QObject::tr("Donor partition"));
    combo->addItem(QObject::tr("Select donor partition"), QString());
    for (const auto& partition : disk.partitions) {
        if (partition.partition_number == selected_partition.partition_number) {
            continue;
        }
        const QString label = partition.volume && !partition.volume->drive_letter.isEmpty()
                                  ? QObject::tr("Partition %1 (%2:, %3)")
                                        .arg(partition.partition_number.value())
                                        .arg(partition.volume->drive_letter,
                                             formatPartitionBytes(partition.size_bytes))
                                  : QObject::tr("Partition %1 (%2)")
                                        .arg(partition.partition_number.value())
                                        .arg(formatPartitionBytes(partition.size_bytes));
        combo->addItem(label, QString::number(partition.partition_number.value()));
    }
    return combo;
}

// Whether the queue would take a resize of this partition one way: Windows' rule for NTFS and
// ReFS, none for FAT32 and exFAT, grow only for APFS (PartitionFileSystemRegistry::
// windowsResizeBlocker, which the safety validator applies), and S.A.K.'s own tools for ext.
// The size a 1 MB step from @p current reaches, growing or shrinking, never below zero.
uint64_t resizeProbeTarget(uint64_t current, bool grow) {
    if (grow) {
        return current + kMegabyteBytes;
    }
    if (current > kMegabyteBytes) {
        return current - kMegabyteBytes;
    }
    return 0;
}

bool resizeDirectionQueueable(const ResizePartitionWidgets& widgets, bool grow) {
    if (widgets.non_native_ext) {
        return true;
    }
    const uint64_t current = widgets.current_bytes;
    return PartitionFileSystemRegistry::windowsResizeBlocker(widgets.file_system,
                                                             current,
                                                             resizeProbeTarget(current, grow))
        .isEmpty();
}

void addResizeTargetSizeControls(PartitionOperationDialog& dialog,
                                 ResizePartitionWidgets* widgets,
                                 const PartitionInfoEx& partition) {
    widgets->target_size_mb = new QSpinBox(&dialog);
    // The sizes offered are the sizes the queue takes: an APFS partition, which grows only, starts
    // at its own size (the capture of 1db87df4 offered one 1 MB, then refused it), and a FAT32 or
    // exFAT one, which Windows neither shrinks nor grows, keeps it.
    const int minimum_mb =
        resizeDirectionQueueable(*widgets, false)
            ? std::min(widgets->current_mb,
                       resizeInputMb(partitionUsedBytesForResize(partition), true))
            : widgets->current_mb;
    const int maximum_mb = resizeDirectionQueueable(*widgets, true)
                               ? std::max(widgets->current_mb,
                                          resizeInputMb(widgets->max_online_bytes, false))
                               : widgets->current_mb;
    widgets->target_size_mb->setRange(minimum_mb, maximum_mb);
    widgets->target_size_mb->setValue(widgets->current_mb);
    widgets->target_size_mb->setSuffix(QObject::tr(" MB"));
    widgets->target_size_mb->setAccessibleName(QObject::tr("Target partition size"));
    dialog.formLayout()->addRow(QObject::tr("Target size:"), widgets->target_size_mb);
    widgets->target_size_handle = createSizeHandle(&dialog,
                                                   QObject::tr("Target partition size handle"),
                                                   widgets->target_size_mb->minimum(),
                                                   widgets->target_size_mb->maximum(),
                                                   widgets->target_size_mb->value());
    dialog.formLayout()->addRow(QObject::tr("Size handle:"), widgets->target_size_handle);
}

void addResizeOffsetControls(PartitionOperationDialog& dialog,
                             ResizePartitionWidgets* widgets,
                             const PartitionDiskInfo& disk) {
    widgets->target_offset_mb = new QSpinBox(&dialog);
    widgets->target_offset_mb->setRange(
        0,
        std::max(1,
                 static_cast<int>(
                     std::min<uint64_t>(kMaxSizeInputMb, disk.size_bytes / kMegabyteBytes))));
    widgets->target_offset_mb->setValue(widgets->current_offset_mb);
    widgets->target_offset_mb->setSuffix(QObject::tr(" MB"));
    widgets->target_offset_mb->setAccessibleName(QObject::tr("Target partition start offset"));
    dialog.formLayout()->addRow(QObject::tr("Start offset:"), widgets->target_offset_mb);
}

// Fix batch 4 (B): whether the queue refuses every size change, so the dialog offers only the
// current size: the file system's rule refuses both ways (FAT32, exFAT, a file system S.A.K. does
// not resize or could not identify), or an APFS partition, which only grows, has nothing after it
// to grow into. NTFS, ReFS and ext are resized both ways, and are never fixed.
bool resizeSizeFixed(const ResizePartitionWidgets& widgets) {
    if (widgets.non_native_ext) {
        return false;
    }
    if (!resizeDirectionQueueable(widgets, true) && !resizeDirectionQueueable(widgets, false)) {
        return true;
    }
    return PartitionFileSystemRegistry::isApfs(widgets.file_system) &&
           widgets.target_size_mb->minimum() == widgets.target_size_mb->maximum();
}

// The file system as the Resize dialog names it when the free space after it is not usable: its
// own name, or that the scan could not identify it.
QString resizeFileSystemName(const QString& file_system) {
    QString fs = file_system.trimmed();
    if (fs.isEmpty() || fs.compare(QStringLiteral("RAW"), Qt::CaseInsensitive) == 0 ||
        fs.compare(QStringLiteral("Unknown"), Qt::CaseInsensitive) == 0) {
        return QObject::tr("a file system S.A.K. could not identify");
    }
    return fs;
}

// Whether the dialog has free space after the partition that its size cannot use.
bool resizeFreeSpaceUnusable(const ResizePartitionWidgets& widgets) {
    return widgets.size_fixed && widgets.adjacent_free_bytes >= kMegabyteBytes;
}

void addResizeAdjacentFreeControl(PartitionOperationDialog& dialog,
                                  ResizePartitionWidgets* widgets,
                                  uint64_t adjacent_free_bytes) {
    // The capture of d8c27a15 gave a FAT32 partition "Adjacent free after: 21.89 GB" with nothing
    // to say that the partition cannot grow into it.
    const QString free_text = resizeFreeSpaceUnusable(*widgets)
                                  ? QObject::tr("%1, not usable for %2")
                                        .arg(formatPartitionBytes(adjacent_free_bytes),
                                             resizeFileSystemName(widgets->file_system))
                                  : formatPartitionBytes(adjacent_free_bytes);
    widgets->adjacent_free_label = new QLabel(free_text, &dialog);
    // Wraps in the room the row has, so the longer "not usable" text never widens the dialog or
    // squeezes the row's own label.
    widgets->adjacent_free_label->setWordWrap(true);
    widgets->adjacent_free_label->setAccessibleDescription(
        QObject::tr("Contiguous free space after selected partition"));
    dialog.formLayout()->addRow(QObject::tr("Adjacent free after:"), widgets->adjacent_free_label);
}

void addResizeExtAndStatusControls(PartitionOperationDialog& dialog,
                                   ResizePartitionWidgets* widgets) {
    widgets->non_native_confirmation =
        new QCheckBox(QObject::tr("I understand this will resize the partition and then resize "
                                  "the ext file system to match."),
                      &dialog);
    nameConfirmationBox(widgets->non_native_confirmation,
                        QObject::tr("Confirm ext filesystem resize"));
    dialog.formLayout()->addRow(QString(), widgets->non_native_confirmation);
    // What the chosen mode does, said once, across the dialog's width: beside a "Support:" label
    // centered against its two lines, and again word for word in the summary 150 px below (review
    // 4, Y17).
    widgets->mode_status = new QLabel(&dialog);
    widgets->mode_status->setWordWrap(true);
    widgets->mode_status->setAccessibleDescription(QObject::tr("Move resize support status"));
    dialog.formLayout()->addRow(widgets->mode_status);
}

ResizePartitionWidgets addResizePartitionControls(PartitionOperationDialog& dialog,
                                                  const PartitionDiskInfo& disk,
                                                  const PartitionInfoEx& partition,
                                                  uint64_t adjacent_free_bytes) {
    ResizePartitionWidgets widgets;
    widgets.current_bytes = partition.size_bytes;
    widgets.current_offset_bytes = partition.offset_bytes;
    widgets.adjacent_free_bytes = adjacent_free_bytes;
    widgets.source_volume = partition.volume;
    widgets.file_system = partition.volume ? partition.volume->file_system.trimmed() : QString();
    widgets.non_native_ext = isExtFilesystem(widgets.file_system);
    widgets.max_online_bytes = saturatingAdd(partition.size_bytes, adjacent_free_bytes);
    widgets.region_bytes = widgets.max_online_bytes;
    widgets.disk_bytes = disk.size_bytes;
    widgets.current_mb = resizeInputMb(partition.size_bytes, true);
    widgets.current_offset_mb = inputMegabytesFromBytes(partition.offset_bytes, 0, kMaxSizeInputMb);

    widgets.mode = createResizeModeSelector(&dialog);
    dialog.formLayout()->addRow(QObject::tr("Mode:"), widgets.mode);

    addResizeTargetSizeControls(dialog, &widgets, partition);
    // Where the queue refuses every size change, the most it reaches online is its size now.
    widgets.size_fixed = resizeSizeFixed(widgets);
    if (widgets.size_fixed) {
        widgets.max_online_bytes = widgets.current_bytes;
    }
    addResizeOffsetControls(dialog, &widgets, disk);
    addResizeAdjacentFreeControl(dialog, &widgets, adjacent_free_bytes);
    widgets.donor_partition = createResizeDonorSelector(&dialog, disk, partition);
    dialog.formLayout()->addRow(QObject::tr("Donor partition:"), widgets.donor_partition);

    auto backup =
        addBackupRestoreControls(dialog,
                                 QObject::tr("Move partition backup directory"),
                                 QObject::tr("Browse move partition backup directory"),
                                 QObject::tr("I understand this will back up, delete, recreate, "
                                             "restore, and verify the selected partition."),
                                 QObject::tr("Confirm move partition backup and restore"));
    widgets.backup_directory = backup.backup_directory;
    widgets.browse_backup = backup.browse_backup;
    widgets.confirmation = backup.confirmation;
    // This dialog says what the move does on its Support row; the shared Status label is never
    // set here, and stood as a bare "Status:" (review 3).
    dialog.formLayout()->setRowVisible(backup.status, false);
    addResizeExtAndStatusControls(dialog, &widgets);
    widgets.size_preview = new OperationSizePreviewWidget(&dialog);
    dialog.addVisualPreview(widgets.size_preview);
    return widgets;
}

// Why Windows would not resize this partition in place, or empty: it resizes NTFS and ReFS, and
// neither shrinks nor grows FAT32 or exFAT (testpc1, 2026-11-12), and a partition whose file system
// the scan did not identify is not resized at all. ext goes through S.A.K.'s own tools instead.
QString inPlaceResizeRefusal(const ResizePartitionWidgets& widgets) {
    if (widgets.non_native_ext || selectedResizeMode(widgets) != adjacentResizeMode() ||
        !selectedResizeTargetChanged(widgets)) {
        return {};
    }
    return PartitionFileSystemRegistry::windowsResizeBlocker(widgets.file_system,
                                                             widgets.current_bytes,
                                                             selectedResizeTargetBytes(widgets));
}

// An APFS partition grows in place only, and the container is grown into it afterwards: what the
// dialog says for one, refusal or note. For any other file system, inPlaceResizeRefusal.
QString resizeRefusalOrApfsNote(const ResizePartitionWidgets& widgets) {
    if (!PartitionFileSystemRegistry::isApfs(widgets.file_system)) {
        return inPlaceResizeRefusal(widgets);
    }
    if (selectedResizeMode(widgets) != adjacentResizeMode()) {
        return QObject::tr(
            "APFS partitions grow in place only. Move and donor rebuild are not available for "
            "APFS partitions.");
    }
    if (const QString refusal = inPlaceResizeRefusal(widgets); !refusal.isEmpty()) {
        return refusal;
    }
    return selectedResizeTargetChanged(widgets) ? PartitionFileSystemRegistry::apfsGrowNote()
                                                : QString();
}

// Why the size cannot change in place, when the dialog offers only the current size: what the
// queue would say both ways, or, for an APFS partition, that nothing follows it to grow into.
// Empty when it offers other sizes, or the change is not in place.
QString fixedResizeReason(const ResizePartitionWidgets& widgets, const QString& mode) {
    if (mode != adjacentResizeMode() || widgets.non_native_ext ||
        widgets.target_size_mb->minimum() != widgets.target_size_mb->maximum()) {
        return {};
    }
    if (PartitionFileSystemRegistry::isApfs(widgets.file_system)) {
        return QObject::tr(
            "S.A.K. grows an APFS partition only into free space that follows it, and there is "
            "none after this one.");
    }
    const QString fs = widgets.file_system.trimmed();
    if (fs.compare(QStringLiteral("FAT32"), Qt::CaseInsensitive) == 0 ||
        fs.compare(QStringLiteral("exFAT"), Qt::CaseInsensitive) == 0) {
        return QObject::tr(
            "Windows cannot shrink or grow FAT32 or exFAT partitions. Back up the files, then "
            "delete and recreate the partition at the size you want.");
    }
    return PartitionFileSystemRegistry::windowsResizeBlocker(
        widgets.file_system, widgets.current_bytes, widgets.current_bytes + kMegabyteBytes);
}

// The status of an ext partition's resize, which S.A.K.'s own tools carry out.
QString extResizeStatusText(const ResizePartitionWidgets& widgets, const QString& mode) {
    if (mode != adjacentResizeMode()) {
        return QObject::tr(
            "Ext resize supports growing or shrinking in place only. Move and donor "
            "rebuild are not available for ext partitions.");
    }
    if (selectedResizeTargetBytes(widgets) < widgets.current_bytes) {
        return QObject::tr(
            "Ext shrink will check the file system, shrink it, then shrink the partition "
            "and recheck it.");
    }
    if ((widgets.non_native_confirmation == nullptr) ||
        !widgets.non_native_confirmation->isChecked()) {
        return QObject::tr("Confirm ext filesystem resize before queueing.");
    }
    return QObject::tr("Ext grow will resize the partition, then grow the file system to fill it.");
}

// The Resize dialog's note. Windows resizes NTFS and ReFS online; other file systems are not
// Windows' online resize (APFS grows in place through S.A.K., ext through its tools, FAT32 and
// exFAT not at all), so it is not spoken of for them.
QString resizeDialogNote(const PartitionInfoEx& partition) {
    const QString fs = partition.volume ? partition.volume->file_system.trimmed() : QString();
    const bool windows_online = fs.compare(QStringLiteral("NTFS"), Qt::CaseInsensitive) == 0 ||
                                fs.compare(QStringLiteral("ReFS"), Qt::CaseInsensitive) == 0;
    return windows_online
               ? QObject::tr(
                     "Windows online resize cannot move partition start. Queued only until Apply.")
               : QObject::tr("Queued only until Apply.");
}

QString resizeModeStatusText(const ResizePartitionWidgets& widgets) {
    const QString mode = selectedResizeMode(widgets);
    if (const QString fixed = fixedResizeReason(widgets, mode); !fixed.isEmpty()) {
        return fixed;
    }
    if (const QString refusal = resizeRefusalOrApfsNote(widgets); !refusal.isEmpty()) {
        return refusal;
    }
    if (widgets.non_native_ext) {
        return extResizeStatusText(widgets, mode);
    }
    if (mode == moveStartResizeMode()) {
        return QObject::tr(
            "Offline move will back up, delete, recreate at the selected offset, restore, "
            "compare SHA-256 manifests, and repair-scan the volume.");
    }
    if (mode == donorResizeMode()) {
        return QObject::tr(
            "Donor-space extend still requires a full multi-partition layout rebuild. Use "
            "Move partition start for one selected volume.");
    }
    if (!selectedResizeTargetChanged(widgets)) {
        return QObject::tr("Choose a target size different from the current size.");
    }
    return QObject::tr(
        "Supported online resize. Apply still rechecks Windows supported size "
        "limits before execution.");
}

QString resizeActionText(uint64_t target_bytes, uint64_t current_bytes) {
    if (target_bytes > current_bytes) {
        return QObject::tr("Extend");
    }
    if (target_bytes < current_bytes) {
        return QObject::tr("Shrink");
    }
    return QObject::tr("No change");
}

// The Max online row: the current size and the free space after it, in the color of space the
// partition can grow into. Where the size cannot change, it is the current size, in a muted color,
// and says the free space is not usable (the capture of d8c27a15 drew "2.00 GB current + 21.89 GB
// free" across the whole bar for a FAT32 partition).
SizePreviewRow resizeMaxOnlineRow(const ResizePartitionWidgets& widgets, uint64_t scale_bytes) {
    if (!widgets.size_fixed) {
        return {
            .label = QObject::tr("Max online"),
            .total_bytes = scale_bytes,
            .filled_bytes = widgets.max_online_bytes,
            .fill_color = QColor(QString::fromLatin1(ui::kColorWarning)),
            .text = QObject::tr("%1 current + %2 free")
                        .arg(formatPartitionBytes(widgets.current_bytes),
                             formatPartitionBytes(widgets.adjacent_free_bytes)),
        };
    }
    return {
        .label = QObject::tr("Max online"),
        .total_bytes = scale_bytes,
        .filled_bytes = widgets.max_online_bytes,
        .fill_color = QColor(QString::fromLatin1(ui::kColorTextMuted)),
        .text = resizeFreeSpaceUnusable(widgets)
                    ? QObject::tr("%1, the current size: free space not usable for %2")
                          .arg(formatPartitionBytes(widgets.max_online_bytes),
                               resizeFileSystemName(widgets.file_system))
                    : QObject::tr("%1, the current size")
                          .arg(formatPartitionBytes(widgets.max_online_bytes)),
    };
}

void updateResizePreviewRows(const ResizePartitionWidgets& widgets,
                             uint64_t target_bytes,
                             uint64_t scale_bytes) {
    widgets.size_preview->setRows({
        {
            .label = QObject::tr("Current"),
            .total_bytes = scale_bytes,
            .filled_bytes = widgets.current_bytes,
            .fill_color = QColor(QString::fromLatin1(ui::kColorPrimary)),
            .text = formatPartitionBytes(widgets.current_bytes),
        },
        {
            .label = QObject::tr("Target"),
            .total_bytes = scale_bytes,
            .filled_bytes = target_bytes,
            .fill_color = QColor(QString::fromLatin1(ui::kColorSuccess)),
            .text = formatPartitionBytes(target_bytes),
        },
        resizeMaxOnlineRow(widgets, scale_bytes),
    });
}

bool resizeMoveReady(const ResizePartitionWidgets& widgets,
                     bool move_mode,
                     uint64_t target_bytes,
                     uint64_t target_offset_bytes) {
    // An APFS partition is never moved: only grown in place.
    if (!move_mode || PartitionFileSystemRegistry::isApfs(widgets.file_system)) {
        return false;
    }
    const bool changed = target_offset_bytes != widgets.current_offset_bytes ||
                         target_bytes != widgets.current_bytes;
    const QString backup =
        (widgets.backup_directory != nullptr)
            ? QDir::toNativeSeparators(widgets.backup_directory->text().trimmed())
            : QString();
    const auto* source_volume = widgets.source_volume ? &*widgets.source_volume : nullptr;
    const bool backup_safe = destructiveBackupAvailability(backup, {source_volume}).enabled;
    return changed && backup_safe && (widgets.confirmation != nullptr) &&
           widgets.confirmation->isChecked();
}

PartitionActionAvailability resizeMoveBackupAvailability(const ResizePartitionWidgets& widgets) {
    const QString backup =
        widgets.backup_directory != nullptr
            ? QDir::toNativeSeparators(widgets.backup_directory->text().trimmed())
            : QString();
    const auto* source_volume = widgets.source_volume ? &*widgets.source_volume : nullptr;
    return destructiveBackupAvailability(backup, {source_volume});
}

void updateResizeControlState(const ResizePartitionWidgets& widgets, bool move_mode) {
    // A size that cannot change is not offered as though it could (fix batch 4, B).
    const bool size_editable = selectedResizeModeCanQueue(widgets) && !widgets.size_fixed;
    widgets.target_size_mb->setEnabled(size_editable);
    widgets.target_size_handle->setEnabled(size_editable);
    widgets.target_offset_mb->setEnabled(move_mode);
    widgets.backup_directory->setEnabled(move_mode);
    widgets.browse_backup->setEnabled(move_mode);
    widgets.confirmation->setEnabled(move_mode);
    widgets.non_native_confirmation->setVisible(widgets.non_native_ext);
    widgets.non_native_confirmation->setEnabled(
        widgets.non_native_ext && selectedResizeMode(widgets) == adjacentResizeMode());
    widgets.donor_partition->setEnabled(selectedResizeMode(widgets) == donorResizeMode());
}

// An in-place resize the dialog may queue: Windows' own for NTFS and ReFS (nothing it would refuse,
// inPlaceResizeRefusal), or the bundled tools' for ext once the person confirms it.
bool resizeInPlaceReady(const ResizePartitionWidgets& widgets, uint64_t target_bytes) {
    if (selectedResizeMode(widgets) != adjacentResizeMode()) {
        return false;
    }
    if (!widgets.non_native_ext) {
        return selectedResizeTargetChanged(widgets) && inPlaceResizeRefusal(widgets).isEmpty();
    }
    return target_bytes != widgets.current_bytes && (widgets.non_native_confirmation != nullptr) &&
           widgets.non_native_confirmation->isChecked();
}

void updateResizePartitionPreview(PartitionOperationDialog& dialog,
                                  const ResizePartitionWidgets& widgets) {
    const uint64_t target_bytes = selectedResizeTargetBytes(widgets);
    const bool move_mode = selectedResizeMode(widgets) == moveStartResizeMode();
    const uint64_t target_offset_bytes = static_cast<uint64_t>(widgets.target_offset_mb->value()) *
                                         kMegabyteBytes;
    // The scale is the partition and the free space after it, whether or not the partition can
    // grow into that space, so a fixed size's bars stand in proportion to it.
    const uint64_t scale_bytes = std::max(move_mode ? widgets.disk_bytes : widgets.region_bytes,
                                          target_bytes);
    updateResizePreviewRows(widgets, target_bytes, scale_bytes);
    const bool move_ready = resizeMoveReady(widgets, move_mode, target_bytes, target_offset_bytes);
    const bool queueable = resizeInPlaceReady(widgets, target_bytes) || move_ready;
    updateResizeControlState(widgets, move_mode);
    {
        const QSignalBlocker target_handle_blocker(widgets.target_size_handle);
        widgets.target_size_handle->setRange(widgets.target_size_mb->minimum(),
                                             widgets.target_size_mb->maximum());
        widgets.target_size_handle->setValue(widgets.target_size_mb->value());
    }
    widgets.mode_status->setText(resizeModeStatusText(widgets));
    dialog.setAcceptEnabled(queueable);
    const bool apfs_grow = PartitionFileSystemRegistry::isApfs(widgets.file_system) &&
                           target_bytes > widgets.current_bytes;
    dialog.setPreviewText(QObject::tr("%1 from %2 to %3.")
                              .arg(resizeActionText(target_bytes, widgets.current_bytes),
                                   formatPartitionBytes(widgets.current_bytes),
                                   formatPartitionBytes(target_bytes)) +
                          (apfs_grow
                               ? QStringLiteral(" ") + PartitionFileSystemRegistry::apfsGrowNote()
                               : QString()));
}

void connectResizePartitionControls(PartitionOperationDialog& dialog,
                                    const ResizePartitionWidgets& widgets) {
    auto update_preview = [&dialog, widgets]() {
        updateResizePartitionPreview(dialog, widgets);
    };
    QObject::connect(widgets.mode, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(widgets.target_size_mb, &QSpinBox::valueChanged, &dialog, update_preview);
    QObject::connect(widgets.target_offset_mb, &QSpinBox::valueChanged, &dialog, update_preview);
    QObject::connect(widgets.target_size_handle,
                     &QSlider::valueChanged,
                     &dialog,
                     [widgets](int value) { widgets.target_size_mb->setValue(value); });
    QObject::connect(widgets.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(widgets.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    QObject::connect(widgets.non_native_confirmation, &QCheckBox::toggled, &dialog, update_preview);
    connectBackupBrowse(dialog,
                        {.backup_directory = widgets.backup_directory,
                         .browse_backup = widgets.browse_backup,
                         .confirmation = widgets.confirmation,
                         .status = nullptr},
                        QObject::tr("Move Partition Backup Directory"));
    // A size that cannot change has no handle to drag on its Target bar.
    if (!widgets.size_fixed) {
        widgets.size_preview->setInteractiveSegment(
            kSizePreviewTargetRow, false, true, [widgets](uint64_t, uint64_t size_bytes) {
                widgets.target_size_mb->setValue(
                    inputMegabytesFromBytes(size_bytes,
                                            widgets.target_size_mb->minimum(),
                                            widgets.target_size_mb->maximum()));
            });
    }
    QObject::connect(
        widgets.donor_partition, &QComboBox::currentTextChanged, &dialog, update_preview);
}

bool missingResizeSelection(const std::optional<PartitionTarget>& target,
                            const PartitionDiskInfo* disk,
                            const PartitionInfoEx* partition) {
    return !target || (disk == nullptr) || (partition == nullptr);
}

QString unchangedResizeStatus(const ResizePartitionWidgets& widgets,
                              const PartitionInfoEx& partition) {
    const bool move_mode = selectedResizeMode(widgets) == moveStartResizeMode();
    const uint64_t target_offset_bytes = static_cast<uint64_t>(widgets.target_offset_mb->value()) *
                                         kMegabyteBytes;
    if (!move_mode && selectedResizeTargetBytes(widgets) == partition.size_bytes) {
        return QObject::tr("Resize target unchanged");
    }
    if (move_mode && selectedResizeTargetBytes(widgets) == partition.size_bytes &&
        target_offset_bytes == partition.offset_bytes) {
        return QObject::tr("Move target unchanged");
    }
    return {};
}

PartitionOperationType resizeOperationType(const ResizePartitionWidgets& widgets) {
    if (selectedResizeMode(widgets) == moveStartResizeMode()) {
        return PartitionOperationType::MovePartition;
    }
    return PartitionOperationType::Resize;
}

QJsonObject resizePartitionPayload(const ResizePartitionWidgets& widgets,
                                   const PartitionInfoEx& partition) {
    QJsonObject payload = sak::resizePartitionPayload(selectedResizeTargetBytes(widgets),
                                                      widgets.adjacent_free_bytes);
    if (widgets.non_native_ext && selectedResizeMode(widgets) == adjacentResizeMode()) {
        payload[QStringLiteral("non_native_file_system_tool")] = true;
        payload[QStringLiteral("file_system")] = widgets.file_system;
        payload[QStringLiteral("target_path")] = nonNativeFilesystemWriteTargetPath(&partition);
        payload[QStringLiteral("target_wipe_confirmed")] =
            (widgets.non_native_confirmation != nullptr) &&
            widgets.non_native_confirmation->isChecked();
    }
    if (selectedResizeMode(widgets) == moveStartResizeMode()) {
        addMovePartitionFields(
            &payload,
            partition,
            static_cast<uint64_t>(widgets.target_offset_mb->value()) * kMegabyteBytes,
            BackupRestoreChoices{.backup_directory = QDir::toNativeSeparators(
                                     widgets.backup_directory->text().trimmed()),
                                 .confirmed = widgets.confirmation->isChecked()});
    }
    return payload;
}

QString propertyValue(const QString& value) {
    return value.trimmed().isEmpty() ? QObject::tr("Not reported") : value;
}

QString propertyYesNo(bool value) {
    return value ? QObject::tr("Yes") : QObject::tr("No");
}

QString dirtyBitProperty(const PartitionVolumeInfo& volume) {
    if (volume.dirty_bit_known) {
        return propertyYesNo(volume.dirty_bit_set);
    }
    if (volume.administrator_state_pending) {
        return QObject::tr("Unknown until Apply");
    }
    return volume.dirty_bit_error.trimmed().isEmpty()
               ? QObject::tr("Unknown")
               : QObject::tr("Unknown (%1)").arg(volume.dirty_bit_error.trimmed());
}

// Windows' answer as Windows gives it, unless this scan could not finish the question.
QString mediaTypeProperty(const PartitionDiskInfo& disk) {
    return sak::diskMediaUnknownUntilApply(disk) ? QObject::tr("Unknown until Apply")
                                                 : disk.media_type;
}

QString bitLockerStateProperty(const PartitionVolumeInfo& volume, bool value) {
    if (volume.bitlocker_state_known) {
        return propertyYesNo(value);
    }
    if (volume.administrator_state_pending) {
        return QObject::tr("Unknown until Apply");
    }
    return volume.bitlocker_state_error.trimmed().isEmpty()
               ? QObject::tr("Unknown")
               : QObject::tr("Unknown (%1)").arg(volume.bitlocker_state_error.trimmed());
}

QString bytesProperty(uint64_t bytes) {
    return QObject::tr("%1 (%2 bytes)").arg(formatPartitionBytes(bytes), QString::number(bytes));
}

void addProperty(QVector<PropertyRow>* rows, const QString& name, const QString& value) {
    rows->append({.name = name, .value = propertyValue(value)});
}

void addProperty(QVector<PropertyRow>* rows, const QString& name, uint64_t bytes) {
    rows->append({.name = name, .value = bytesProperty(bytes)});
}

QString partitionFlagsText(const PartitionInfoEx& partition) {
    QStringList flags;
    const QVector<QPair<QString, bool>> flag_states{
        {QObject::tr("System"), partition.is_system},
        {QObject::tr("Boot"), partition.is_boot},
        {QObject::tr("EFI"), partition.is_efi},
        {QObject::tr("MSR"), partition.is_msr},
        {QObject::tr("Recovery"), partition.is_recovery},
        {QObject::tr("Active"), partition.is_active},
        {QObject::tr("Read-only"), partition.is_read_only},
        {QObject::tr("BitLocker"), partition.volume && partition.volume->bitlocker_enabled},
        {QObject::tr("Dirty file system"), partition.volume && partition.volume->dirty_bit_set},
    };
    for (const auto& flag : flag_states) {
        if (flag.second) {
            flags << flag.first;
        }
    }
    return flags.isEmpty() ? QObject::tr("None") : flags.join(QStringLiteral(", "));
}

void appendDiskProperties(QVector<PropertyRow>* rows, const PartitionDiskInfo& disk) {
    addProperty(rows, QObject::tr("Disk number"), QString::number(disk.disk_number.value()));
    addProperty(rows, QObject::tr("Model"), disk.model);
    addProperty(rows, QObject::tr("Serial number"), disk.serial_number);
    addProperty(rows, QObject::tr("Device path"), disk.device_path);
    addProperty(rows, QObject::tr("Bus type"), disk.bus_type);
    addProperty(rows, QObject::tr("Media type"), mediaTypeProperty(disk));
    addProperty(rows, QObject::tr("Partition style"), disk.partition_style);
    addProperty(rows, QObject::tr("Disk size"), disk.size_bytes);
    addProperty(rows, QObject::tr("Health"), disk.health_status);
    addProperty(rows, QObject::tr("Operational status"), disk.operational_status);
    addProperty(rows, QObject::tr("System disk"), propertyYesNo(disk.is_system));
    addProperty(rows, QObject::tr("Read-only disk"), propertyYesNo(disk.is_read_only));
    addProperty(rows, QObject::tr("Dynamic disk"), propertyYesNo(disk.is_dynamic));
    addProperty(rows, QObject::tr("Storage Spaces"), propertyYesNo(disk.is_storage_spaces));
    addProperty(rows, QObject::tr("Partitions"), QString::number(disk.partitions.size()));
    addProperty(rows,
                QObject::tr("Unallocated regions"),
                QString::number(disk.unallocated_regions.size()));
}

void appendSmartProperties(QVector<PropertyRow>* rows, const PartitionDiskInfo& disk) {
    const QString unknown = QObject::tr("Unknown");
    addProperty(rows,
                QObject::tr("SMART summary"),
                disk.reliability_query_succeeded ? disk.smart_summary
                : disk.reliability_query_error.trimmed().isEmpty()
                    ? unknown
                    : QObject::tr("Unknown (%1)").arg(disk.reliability_query_error));
    addProperty(rows,
                QObject::tr("Temperature"),
                disk.temperature_celsius >= 0 ? QObject::tr("%1 C").arg(disk.temperature_celsius)
                                              : unknown);
    addProperty(rows,
                QObject::tr("Power-on hours"),
                disk.power_on_hours_known ? QString::number(disk.power_on_hours) : unknown);
    addProperty(rows,
                QObject::tr("Read errors"),
                disk.read_errors_total_known ? QString::number(disk.read_errors_total) : unknown);
    addProperty(rows,
                QObject::tr("Write errors"),
                disk.write_errors_total_known ? QString::number(disk.write_errors_total) : unknown);
    addProperty(rows,
                QObject::tr("Wear"),
                disk.wear_percent_known ? QObject::tr("%1%").arg(disk.wear_percent) : unknown);
}

void appendPartitionProperties(QVector<PropertyRow>* rows, const PartitionInfoEx& partition) {
    addProperty(rows,
                QObject::tr("Partition number"),
                QString::number(partition.partition_number.value()));
    addProperty(rows, QObject::tr("Partition GUID"), partition.partition_guid);
    addProperty(rows, QObject::tr("Type name"), partition.type_name);
    addProperty(rows, QObject::tr("GPT/MBR type"), partition.gpt_type);
    addProperty(rows, QObject::tr("Offset"), partition.offset_bytes);
    addProperty(rows, QObject::tr("Size"), partition.size_bytes);
    addProperty(rows, QObject::tr("Flags"), partitionFlagsText(partition));
    if (!partition.volume) {
        addProperty(rows, QObject::tr("Volume"), QObject::tr("No mounted volume"));
        return;
    }
    addProperty(rows, QObject::tr("Drive letter"), partition.volume->drive_letter);
    addProperty(rows, QObject::tr("Volume label"), partition.volume->label);
    addProperty(rows, QObject::tr("File system"), partition.volume->file_system);
    const QString source =
        PartitionFileSystemDetector::sourceDisplayName(partition.volume->file_system_source);
    if (!source.isEmpty()) {
        addProperty(rows, QObject::tr("File system source"), source);
    }
    if (!partition.volume->file_system_details.isEmpty()) {
        addProperty(rows,
                    QObject::tr("File system metadata"),
                    partition.volume->file_system_details.join(QLatin1Char('\n')));
    }
    const auto capability =
        PartitionFileSystemRegistry::capabilityFor(partition.volume->file_system);
    addProperty(rows, QObject::tr("S.A.K. filesystem support"), capability.support_level);
    addProperty(rows,
                QObject::tr("Supported S.A.K. actions"),
                PartitionFileSystemRegistry::actionSummary(capability.available_actions));
    addProperty(rows,
                QObject::tr("Blocked filesystem actions"),
                PartitionFileSystemRegistry::actionSummary(capability.blocked_actions));
    if (!capability.required_tools.isEmpty()) {
        addProperty(rows,
                    QObject::tr("Required bundled tools"),
                    PartitionFileSystemRegistry::actionSummary(capability.required_tools));
    }
    addProperty(rows, QObject::tr("Volume health"), partition.volume->health_status);
    addProperty(rows, QObject::tr("Dirty bit"), dirtyBitProperty(partition.volume.value()));
    addProperty(rows, QObject::tr("Volume size"), partition.volume->total_bytes);
    addProperty(rows, QObject::tr("Free space"), partition.volume->free_bytes);
    addProperty(rows,
                QObject::tr("BitLocker locked"),
                bitLockerStateProperty(*partition.volume, partition.volume->bitlocker_locked));
}

QString fileSystemTooltipText(const PartitionVolumeInfo& volume) {
    if (volume.file_system.trimmed().isEmpty()) {
        return {};
    }

    QStringList tooltip_parts;
    const QString source =
        PartitionFileSystemDetector::sourceDisplayName(volume.file_system_source);
    if (!source.isEmpty()) {
        tooltip_parts.append(QObject::tr("Detected by %1").arg(source));
    }
    const auto capability = PartitionFileSystemRegistry::capabilityFor(volume.file_system);
    if (!capability.support_level.isEmpty()) {
        tooltip_parts.append(QObject::tr("S.A.K. support: %1").arg(capability.support_level));
    }
    if (!volume.file_system_details.isEmpty()) {
        tooltip_parts.append(volume.file_system_details.join(QStringLiteral("\n")));
    }
    return tooltip_parts.join(QStringLiteral("\n"));
}

void appendFilesystemInspectionRows(QVector<PropertyRow>* rows,
                                    const PartitionDiskInfo* disk,
                                    const PartitionInfoEx& partition,
                                    const QString& raw_target_path) {
    const auto& volume = partition.volume.value();
    addProperty(rows,
                QObject::tr("Disk"),
                (disk != nullptr) ? QString::number(disk->disk_number.value())
                                  : QString::number(partition.disk_number.value()));
    addProperty(rows,
                QObject::tr("Partition"),
                QString::number(partition.partition_number.value()));
    addProperty(rows, QObject::tr("Raw target path"), raw_target_path);
    addProperty(rows, QObject::tr("File system"), volume.file_system);
    const QString source =
        PartitionFileSystemDetector::sourceDisplayName(volume.file_system_source);
    addProperty(rows, QObject::tr("Detection source"), source);
    addProperty(rows, QObject::tr("Read-only metadata"), volume.file_system_details.join('\n'));

    const auto capability = PartitionFileSystemRegistry::capabilityFor(volume.file_system);
    addProperty(rows, QObject::tr("S.A.K. filesystem support"), capability.support_level);
    addProperty(rows,
                QObject::tr("Supported S.A.K. actions"),
                PartitionFileSystemRegistry::actionSummary(capability.available_actions));
    addProperty(rows,
                QObject::tr("Blocked filesystem actions"),
                PartitionFileSystemRegistry::actionSummary(capability.blocked_actions));
    if (!capability.required_tools.isEmpty()) {
        addProperty(rows,
                    QObject::tr("Required bundled tools"),
                    PartitionFileSystemRegistry::actionSummary(capability.required_tools));
    }
}

void appendUnallocatedProperties(QVector<PropertyRow>* rows, const PartitionTarget& target) {
    addProperty(rows, QObject::tr("Region type"), QObject::tr("Unallocated space"));
    addProperty(rows, QObject::tr("Disk number"), QString::number(target.disk_number.value()));
    addProperty(rows, QObject::tr("Offset"), target.offset_bytes);
    addProperty(rows, QObject::tr("Size"), target.size_bytes);
}

QString propertiesClipboardText(const QVector<PropertyRow>& rows) {
    QStringList lines;
    lines.reserve(rows.size());
    for (const auto& row : rows) {
        lines.append(QStringLiteral("%1: %2").arg(row.name, row.value));
    }
    return lines.join(QLatin1Char('\n'));
}

QTableWidget* createPropertiesTable(QWidget* parent, const QVector<PropertyRow>& rows) {
    auto* table = new QTableWidget(static_cast<int>(rows.size()), kPropertiesColumnCount, parent);
    table->setObjectName(QStringLiteral("partitionPropertiesTable"));
    table->setAccessibleName(QObject::tr("Partition properties table"));
    table->setHorizontalHeaderLabels({QObject::tr("Property"), QObject::tr("Value")});
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    // Inspect, Properties, Defrag, Manage BitLocker and Erase SSD all show their facts here, and
    // all cut them: "Raw target ...", "Optimizatio...", "In-app ...", an erase method that stopped
    // at "This is not an ATA Secure ...". The label column takes its longest label, the values
    // take the rest and wrap, and each row grows to what it holds. A value too long to wrap (a
    // path with no spaces) still reads whole in its tooltip.
    table->horizontalHeader()->setSectionResizeMode(PropertyColName, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(PropertyColValue, QHeaderView::Stretch);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->setWordWrap(true);
    table->setTextElideMode(Qt::ElideMiddle);
    for (qsizetype row = 0; row < rows.size(); ++row) {
        auto* name = new QTableWidgetItem(rows.at(row).name);
        auto* value = new QTableWidgetItem(rows.at(row).value);
        // A label sits beside the first line of a value that wraps, not halfway down it.
        name->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
        value->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
        value->setToolTip(rows.at(row).value);
        table->setItem(static_cast<int>(row), PropertyColName, name);
        table->setItem(static_cast<int>(row), PropertyColValue, value);
    }
    return table;
}

void showPropertiesDialog(QWidget* parent, const QString& title, const QVector<PropertyRow>& rows) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionPropertiesDialog"));
    dialog.setWindowTitle(title);
    dialog.setAccessibleName(title);
    dialog.setMinimumSize(kPropertiesDialogMinWidth, kPropertiesDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    auto* table = createPropertiesTable(&dialog, rows);
    layout->addWidget(table);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* copy_button = buttons->addButton(QObject::tr("Copy Details"),
                                           QDialogButtonBox::ActionRole);
    copy_button->setAccessibleName(QObject::tr("Copy partition properties"));
    QObject::connect(copy_button, &QPushButton::clicked, [&rows]() {
        QApplication::clipboard()->setText(propertiesClipboardText(rows));
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void showMetadataConsistencyDialog(QWidget* parent, const NonNativeFilesystemCheckState& state) {
    const QStringList findings = metadataSanityFindings(state.metadata_details);
    const bool warning = hasMetadataSanityWarnings(state.metadata_details);
    QVector<PropertyRow> rows;
    addProperty(&rows, QObject::tr("File system"), state.file_system);
    addProperty(&rows, QObject::tr("Raw target path"), state.target_path);
    addProperty(&rows,
                QObject::tr("Check type"),
                QObject::tr("Metadata sanity results from the last disk scan"));
    addProperty(&rows,
                QObject::tr("Re-run"),
                QObject::tr("Refresh Disks re-reads the metadata and recomputes these results"));
    // Said in the words every read-only check uses (volume_check, fix batch 4, C).
    addProperty(&rows,
                QObject::tr("Result"),
                warning ? volume_check::readOnlyErrorsText(QObject::tr("metadata check")) +
                              QObject::tr(" (see Findings)")
                        : volume_check::noErrorsText() +
                              QObject::tr(" (read-only, in the metadata the last disk scan read)"));
    addProperty(&rows, QObject::tr("Findings"), findings.join('\n'));
    // Why no repair is offered here, so a technician is not left guessing.
    if (!state.repair_available && !state.repair_reason.isEmpty()) {
        addProperty(&rows, QObject::tr("Repair"), state.repair_reason);
    }
    addProperty(&rows, QObject::tr("Read-only metadata"), state.metadata_details.join('\n'));
    showPropertiesDialog(parent,
                         QObject::tr("%1 Metadata (Last Disk Scan)").arg(state.file_system),
                         rows);
}

QString hfsConsistencyResultText(const PartitionHfsConsistencyCheckResult& result) {
    // Said in the words every read-only check uses (volume_check, fix batch 4, C).
    if (!result.blockers.isEmpty()) {
        return QObject::tr("Not checked (see Blockers)");
    }
    return result.warnings.isEmpty()
               ? volume_check::noErrorsText() + QObject::tr(" (read-only catalog check)")
               : volume_check::readOnlyErrorsText(QObject::tr("catalog check")) +
                     QObject::tr(" (see Warnings)");
}

/// Runs one read of a raw disk or image on a pool thread under the app's busy wait (L15): the
/// window keeps painting, and a busy dialog says @p text if the read takes a while. The reader,
/// its arguments and the result are as before; the read runs to its end, since the readers take
/// no stop token and an export writes as it goes.
template <typename Read>
auto runRawTargetRead(QWidget* parent, const QString& text, Read read) {
    using Result = std::invoke_result_t<Read>;
    return sak::runWithBusyDialogToEnd<Result>(
        parent, QObject::tr("Partition Manager"), text, std::function<Result()>(std::move(read)));
}

PartitionHfsConsistencyCheckResult showHfsConsistencyDialog(
    QWidget* parent, const NonNativeFilesystemCheckState& state) {
    const QString target_path = state.target_path;
    auto result = runRawTargetRead(parent, QObject::tr("Checking the HFS+ catalog..."), [=] {
        return PartitionHfsFileSystemReader::checkConsistencyFromImage(
            target_path, kPartitionHfsDefaultCheckRecordLimit);
    });
    QVector<PropertyRow> rows;
    addProperty(&rows,
                QObject::tr("File system"),
                result.file_system.trimmed().isEmpty() ? state.file_system : result.file_system);
    addProperty(&rows, QObject::tr("Raw target path"), state.target_path);
    addProperty(
        &rows,
        QObject::tr("Check type"),
        QObject::tr(
            "Original read-only HFS+ catalog consistency check with attributes B-tree key scan"));
    addProperty(&rows, QObject::tr("Result"), hfsConsistencyResultText(result));
    addProperty(&rows,
                QObject::tr("Catalog records scanned"),
                QString::number(result.records_scanned));
    addProperty(&rows, QObject::tr("Directories"), QString::number(result.directories));
    addProperty(&rows, QObject::tr("Files"), QString::number(result.files));
    addProperty(&rows, QObject::tr("Thread records"), QString::number(result.threads));
    addProperty(&rows, QObject::tr("Other records"), QString::number(result.other_records));
    addProperty(&rows,
                QObject::tr("Attributes file"),
                result.attributes_present ? QObject::tr("Present") : QObject::tr("Not present"));
    addProperty(&rows,
                QObject::tr("Attribute records scanned"),
                QString::number(result.attribute_records_scanned));
    addProperty(&rows,
                QObject::tr("Inline attribute records"),
                QString::number(result.inline_attribute_records));
    addProperty(&rows,
                QObject::tr("Fork attribute records"),
                QString::number(result.fork_attribute_records));
    addProperty(&rows,
                QObject::tr("Extent attribute records"),
                QString::number(result.extent_attribute_records));
    addProperty(&rows,
                QObject::tr("Other attribute records"),
                QString::number(result.other_attribute_records));
    addProperty(&rows, QObject::tr("Attribute names"), result.attribute_names.join('\n'));
    addProperty(&rows, QObject::tr("Attribute metadata"), result.attribute_metadata.join('\n'));
    addProperty(&rows, QObject::tr("Findings"), result.details.join('\n'));
    addProperty(&rows, QObject::tr("Warnings"), result.warnings.join('\n'));
    addProperty(&rows, QObject::tr("Blockers"), result.blockers.join('\n'));
    showPropertiesDialog(parent, QObject::tr("Check %1 Catalog").arg(state.file_system), rows);
    return result;
}

struct NonNativeBrowseRequest {
    QString target_path;
    QString file_system_path;
};

std::optional<NonNativeBrowseRequest> showNonNativeBrowseRequestDialog(
    QWidget* parent, const NonNativeFilesystemBrowseState& state) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionNonNativeBrowseRequestDialog"));
    dialog.setWindowTitle(QObject::tr("Browse Non-Windows File System"));
    dialog.setAccessibleName(QObject::tr("Browse non-Windows file system request"));
    dialog.setMinimumWidth(kOperationDialogMinWidth);

    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();
    auto* target = new QLineEdit(state.target_path, &dialog);
    target->setAccessibleDescription(QObject::tr("Read-only target path"));
    auto* path = new QLineEdit(QStringLiteral("/"), &dialog);
    path->setAccessibleName(QObject::tr("Non-Windows directory path"));
    form->addRow(QObject::tr("Target:"), target);
    form->addRow(QObject::tr("Path:"), path);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Browse"));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return NonNativeBrowseRequest{.target_path = target->text().trimmed(),
                                  .file_system_path = path->text().trimmed()};
}

QString extBrowserClipboardText(const PartitionExtFileReadResult& result) {
    QStringList lines;
    lines.append(QObject::tr("File system: %1").arg(result.file_system));
    for (const auto& warning : result.warnings) {
        lines.append(QObject::tr("Warning: %1").arg(warning));
    }
    for (const auto& entry : result.entries) {
        lines.append(QStringLiteral("%1\t%2\t%3\t%4\t%5")
                         .arg(entry.path,
                              entry.type,
                              QString::number(entry.size_bytes),
                              QString::number(entry.inode),
                              entry.symlink_target));
    }
    return lines.join(QLatin1Char('\n'));
}

const PartitionExtFileEntry* selectedExtBrowserEntry(const QTableWidget* table,
                                                     const PartitionExtFileReadResult& result) {
    if ((table == nullptr) || table->currentRow() < 0 ||
        table->currentRow() >= result.entries.size()) {
        return nullptr;
    }
    return &result.entries.at(table->currentRow());
}

void updateExtExtractButton(QPushButton* button,
                            const QTableWidget* table,
                            const PartitionExtFileReadResult& result) {
    const auto* entry = selectedExtBrowserEntry(table, result);
    button->setEnabled((entry != nullptr) && entry->regular_file);
}

void extractSelectedExtEntry(QWidget* parent,
                             const QString& target_path,
                             const PartitionExtFileEntry& entry) {
    if (!entry.regular_file) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Select a regular file to extract."));
        return;
    }

    const QString output_path = QFileDialog::getSaveFileName(
        parent, QObject::tr("Extract Non-Windows File"), QDir::home().filePath(entry.name));
    if (output_path.trimmed().isEmpty()) {
        return;
    }

    const QString entry_path = entry.path;
    const auto file =
        runRawTargetRead(parent, QObject::tr("Reading the file from the disk..."), [=] {
            return PartitionExtFileSystemReader::readFileFromImage(target_path,
                                                                   entry_path,
                                                                   kExtBrowserExtractMaxBytes);
        });
    if (!file.ok) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          file.blockers.join(QStringLiteral("\n")));
        return;
    }

    QFile output(output_path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        output.write(file.data) != file.data.size()) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Could not write selected output file."));
    }
}

void exportExtDirectory(QWidget* parent, const QString& target_path, const QString& ext_path) {
    const QString output_directory = QFileDialog::getExistingDirectory(
        parent, QObject::tr("Export ext Directory"), QDir::homePath());
    if (output_directory.trimmed().isEmpty()) {
        return;
    }

    const PartitionExtDirectoryExportOptions options{
        .max_entries = kNonNativeBrowserExportMaxEntries,
        .max_file_bytes = kExtBrowserExtractMaxBytes,
        .max_total_bytes = kNonNativeBrowserExportMaxTotalBytes};
    const auto result = runRawTargetRead(parent, QObject::tr("Exporting the folder..."), [=] {
        return PartitionExtFileSystemReader::exportDirectoryFromImage(
            target_path, ext_path, output_directory, options);
    });
    if (!result.ok) {
        showWarningLogged(parent,
                          QObject::tr("Export ext Directory"),
                          result.blockers.join(QStringLiteral("\n")));
        return;
    }
    showInformationLogged(parent,
                          QObject::tr("Export ext Directory"),
                          QObject::tr("Exported %1, %2, %3, %4 bytes.")
                              .arg(filesCount(result.files_exported),
                                   foldersCount(result.directories_exported),
                                   countOf(result.symlinks_exported,
                                           QObject::tr("symlink sidecar"),
                                           QObject::tr("symlink sidecars")))
                              .arg(result.bytes_exported));
}

QTableWidget* createExtBrowserTable(QWidget* parent, const PartitionExtFileReadResult& result) {
    auto* table =
        new QTableWidget(static_cast<int>(result.entries.size()), kExtBrowserColumnCount, parent);
    table->setObjectName(QStringLiteral("partitionExtBrowserTable"));
    table->setAccessibleName(QObject::tr("ext directory listing table"));
    table->setHorizontalHeaderLabels({QObject::tr("Name"),
                                      QObject::tr("Type"),
                                      QObject::tr("Size"),
                                      QObject::tr("Inode"),
                                      QObject::tr("Link Target"),
                                      QObject::tr("Path")});
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    for (int row = 0; row < result.entries.size(); ++row) {
        const auto& entry = result.entries.at(row);
        table->setItem(row, kExtBrowserColumnName, new QTableWidgetItem(entry.name));
        table->setItem(row, kExtBrowserColumnType, new QTableWidgetItem(entry.type));
        table->setItem(row,
                       kExtBrowserColumnSize,
                       new QTableWidgetItem(formatPartitionBytes(entry.size_bytes)));
        table->setItem(row,
                       kExtBrowserColumnInode,
                       new QTableWidgetItem(QString::number(entry.inode)));
        table->setItem(row,
                       kExtBrowserColumnLinkTarget,
                       new QTableWidgetItem(entry.symlink_target));
        table->setItem(row, kExtBrowserColumnPath, new QTableWidgetItem(entry.path));
    }
    return table;
}

void showExtDirectoryListingDialog(QWidget* parent,
                                   const QString& title,
                                   const QString& target_path,
                                   const QString& ext_path,
                                   const PartitionExtFileReadResult& result) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionExtBrowserDialog"));
    dialog.setWindowTitle(title);
    dialog.setAccessibleName(title);
    dialog.setMinimumSize(kPropertiesDialogMinWidth, kPropertiesDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    auto* summary =
        new QLabel(QObject::tr("Target: %1\nPath: %2")
                       .arg(target_path, ext_path.isEmpty() ? QStringLiteral("/") : ext_path),
                   &dialog);
    summary->setAccessibleDescription(QObject::tr("ext browser summary"));
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(summary);

    auto* table = createExtBrowserTable(&dialog, result);
    layout->addWidget(table, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* copy_button = buttons->addButton(QObject::tr("Copy Listing"),
                                           QDialogButtonBox::ActionRole);
    copy_button->setAccessibleName(QObject::tr("Copy ext directory listing"));
    auto* extract_button = buttons->addButton(QObject::tr("Extract Selected"),
                                              QDialogButtonBox::ActionRole);
    extract_button->setAccessibleName(QObject::tr("Extract selected ext file"));
    auto* export_button = buttons->addButton(QObject::tr("Export Directory"),
                                             QDialogButtonBox::ActionRole);
    export_button->setAccessibleName(QObject::tr("Export current ext directory"));
    updateExtExtractButton(extract_button, table, result);
    QObject::connect(copy_button, &QPushButton::clicked, [&result]() {
        QApplication::clipboard()->setText(extBrowserClipboardText(result));
    });
    QObject::connect(table, &QTableWidget::itemSelectionChanged, [&]() {
        updateExtExtractButton(extract_button, table, result);
    });
    QObject::connect(
        extract_button,
        &QPushButton::clicked,
        extract_button,
        [&]() {
            if (const auto* entry = selectedExtBrowserEntry(table, result)) {
                extractSelectedExtEntry(&dialog, target_path, *entry);
            }
        },
        Qt::QueuedConnection);
    QObject::connect(
        export_button,
        &QPushButton::clicked,
        export_button,
        [&]() { exportExtDirectory(&dialog, target_path, ext_path); },
        Qt::QueuedConnection);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

QString hfsBrowserClipboardText(const PartitionHfsFileReadResult& result) {
    QStringList lines;
    lines.append(QObject::tr("File system: %1").arg(result.file_system));
    for (const auto& warning : result.warnings) {
        lines.append(QObject::tr("Warning: %1").arg(warning));
    }
    for (const auto& entry : result.entries) {
        lines.append(QStringLiteral("%1\t%2\t%3\t%4\t%5")
                         .arg(entry.path,
                              entry.type,
                              QString::number(entry.size_bytes),
                              QString::number(entry.resource_fork_size_bytes),
                              QString::number(entry.catalog_id)));
    }
    return lines.join(QLatin1Char('\n'));
}

const PartitionHfsFileEntry* selectedHfsBrowserEntry(const QTableWidget* table,
                                                     const PartitionHfsFileReadResult& result) {
    if ((table == nullptr) || table->currentRow() < 0 ||
        table->currentRow() >= result.entries.size()) {
        return nullptr;
    }
    return &result.entries.at(table->currentRow());
}

void updateHfsExtractButton(QPushButton* button,
                            const QTableWidget* table,
                            const PartitionHfsFileReadResult& result) {
    const auto* entry = selectedHfsBrowserEntry(table, result);
    button->setEnabled((entry != nullptr) && entry->regular_file);
}

void updateHfsResourceExtractButton(QPushButton* button,
                                    const QTableWidget* table,
                                    const PartitionHfsFileReadResult& result) {
    const auto* entry = selectedHfsBrowserEntry(table, result);
    button->setEnabled((entry != nullptr) && entry->regular_file &&
                       entry->resource_fork_size_bytes > 0);
}

void updateHfsAttributeExtractButton(QPushButton* button,
                                     const QTableWidget* table,
                                     const PartitionHfsFileReadResult& result) {
    const auto* entry = selectedHfsBrowserEntry(table, result);
    button->setEnabled((entry != nullptr) && entry->regular_file && entry->catalog_id != 0);
}

QString safeHfsAttributeFileName(const QString& file_name, QString attribute_name) {
    attribute_name = attribute_name.trimmed();
    static const QRegularExpression kUnsafeChars(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F])"));
    QString safe_attribute = attribute_name.replace(kUnsafeChars, QStringLiteral("_"));
    while (safe_attribute.endsWith(QLatin1Char('.')) || safe_attribute.endsWith(QLatin1Char(' '))) {
        safe_attribute.chop(1);
    }
    if (safe_attribute.isEmpty()) {
        safe_attribute = QStringLiteral("attribute");
    }
    return QStringLiteral("%1.%2.attr")
        .arg(file_name, safe_attribute.left(kHfsAttributeExportNameMaxChars));
}

void writeExtractedHfsFork(QWidget* parent,
                           const QString& output_path,
                           const PartitionHfsFileReadResult& file) {
    if (!file.ok) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          file.blockers.join(QStringLiteral("\n")));
        return;
    }

    QFile output(output_path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        output.write(file.data) != file.data.size()) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Could not write selected output file."));
    }
}

void writeExtractedHfsAttribute(QWidget* parent,
                                const QString& output_path,
                                const PartitionHfsAttributeReadResult& attribute) {
    if (!attribute.ok) {
        showWarningLogged(parent,
                          QObject::tr("Extract HFS+ Attribute"),
                          attribute.blockers.join(QStringLiteral("\n")));
        return;
    }

    QFile output(output_path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        output.write(attribute.data) != attribute.data.size()) {
        showWarningLogged(parent,
                          QObject::tr("Extract HFS+ Attribute"),
                          QObject::tr("Could not write selected output file."));
    }
}

void extractSelectedHfsEntry(QWidget* parent,
                             const QString& target_path,
                             const PartitionHfsFileEntry& entry) {
    if (!entry.regular_file) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Select a regular file to extract."));
        return;
    }

    const QString output_path = QFileDialog::getSaveFileName(
        parent, QObject::tr("Extract Non-Windows File"), QDir::home().filePath(entry.name));
    if (output_path.trimmed().isEmpty()) {
        return;
    }

    const QString entry_path = entry.path;
    const auto file =
        runRawTargetRead(parent, QObject::tr("Reading the file from the disk..."), [=] {
            return PartitionHfsFileSystemReader::readFileFromImage(target_path,
                                                                   entry_path,
                                                                   kExtBrowserExtractMaxBytes);
        });
    writeExtractedHfsFork(parent, output_path, file);
}

void extractSelectedHfsAttribute(QWidget* parent,
                                 const QString& target_path,
                                 const PartitionHfsFileEntry& entry) {
    if (!entry.regular_file || entry.catalog_id == 0) {
        showWarningLogged(parent,
                          QObject::tr("Extract HFS+ Attribute"),
                          QObject::tr("Select a regular HFS+ file."));
        return;
    }

    bool accepted = false;
    const QString attribute_name = QInputDialog::getText(parent,
                                                         QObject::tr("Extract HFS+ Attribute"),
                                                         QObject::tr("Attribute name"),
                                                         QLineEdit::Normal,
                                                         QStringLiteral("com.apple.FinderInfo"),
                                                         &accepted)
                                       .trimmed();
    if (!accepted || attribute_name.isEmpty()) {
        return;
    }

    const QString output_path = QFileDialog::getSaveFileName(
        parent,
        QObject::tr("Extract HFS+ Attribute"),
        QDir::home().filePath(safeHfsAttributeFileName(entry.name, attribute_name)));
    if (output_path.trimmed().isEmpty()) {
        return;
    }
    const auto catalog_id = entry.catalog_id;
    const auto attribute =
        runRawTargetRead(parent, QObject::tr("Reading the attribute from the disk..."), [=] {
            return PartitionHfsFileSystemReader::readAttributeValueFromImage(
                target_path, catalog_id, attribute_name, kExtBrowserExtractMaxBytes);
        });
    writeExtractedHfsAttribute(parent, output_path, attribute);
}

void extractSelectedHfsResourceFork(QWidget* parent,
                                    const QString& target_path,
                                    const PartitionHfsFileEntry& entry) {
    if (!entry.regular_file || entry.resource_fork_size_bytes == 0) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Select a regular file with a resource fork."));
        return;
    }

    const QString output_path = QFileDialog::getSaveFileName(
        parent,
        QObject::tr("Extract HFS+ Resource Fork"),
        QDir::home().filePath(QStringLiteral("%1.rsrc").arg(entry.name)));
    if (output_path.trimmed().isEmpty()) {
        return;
    }
    const QString entry_path = entry.path;
    const auto file =
        runRawTargetRead(parent, QObject::tr("Reading the resource fork from the disk..."), [=] {
            return PartitionHfsFileSystemReader::readResourceForkFromImage(
                target_path, entry_path, kExtBrowserExtractMaxBytes);
        });
    writeExtractedHfsFork(parent, output_path, file);
}

void exportHfsDirectory(QWidget* parent, const QString& target_path, const QString& hfs_path) {
    const QString output_directory = QFileDialog::getExistingDirectory(
        parent, QObject::tr("Export HFS+ Directory"), QDir::homePath());
    if (output_directory.trimmed().isEmpty()) {
        return;
    }

    const PartitionHfsDirectoryExportOptions options{
        .max_entries = kNonNativeBrowserExportMaxEntries,
        .max_file_bytes = kExtBrowserExtractMaxBytes,
        .max_total_bytes = kNonNativeBrowserExportMaxTotalBytes};
    const auto result = runRawTargetRead(parent, QObject::tr("Exporting the folder..."), [=] {
        return PartitionHfsFileSystemReader::exportDirectoryFromImage(
            target_path, hfs_path, output_directory, options);
    });
    if (!result.ok) {
        showWarningLogged(parent,
                          QObject::tr("Export HFS+ Directory"),
                          result.blockers.join(QStringLiteral("\n")));
        return;
    }
    showInformationLogged(parent,
                          QObject::tr("Export HFS+ Directory"),
                          QObject::tr("Exported %1, %2, %3, %4 bytes.")
                              .arg(countOf(result.files_exported,
                                           QObject::tr("data file"),
                                           QObject::tr("data files")),
                                   countOf(result.resource_forks_exported,
                                           QObject::tr("resource fork"),
                                           QObject::tr("resource forks")),
                                   foldersCount(result.directories_exported))
                              .arg(result.bytes_exported));
}

void configureNonNativeBrowserTable(QTableWidget* table, const QString& accessible_name) {
    table->setAccessibleName(accessible_name);
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
}

void addHfsBrowserSummary(QVBoxLayout* layout,
                          QDialog* dialog,
                          const QString& target_path,
                          const QString& hfs_path) {
    auto* summary =
        new QLabel(QObject::tr("Target: %1\nPath: %2")
                       .arg(target_path, hfs_path.isEmpty() ? QStringLiteral("/") : hfs_path),
                   dialog);
    summary->setAccessibleDescription(QObject::tr("HFS+ browser summary"));
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(summary);
}

QTableWidget* createHfsBrowserTable(QDialog* dialog, const PartitionHfsFileReadResult& result) {
    auto* table =
        new QTableWidget(static_cast<int>(result.entries.size()), kHfsBrowserColumnCount, dialog);
    table->setObjectName(QStringLiteral("partitionHfsBrowserTable"));
    table->setHorizontalHeaderLabels({QObject::tr("Name"),
                                      QObject::tr("Type"),
                                      QObject::tr("Data Size"),
                                      QObject::tr("Resource Size"),
                                      QObject::tr("Catalog ID"),
                                      QObject::tr("Path")});
    configureNonNativeBrowserTable(table, QObject::tr("HFS+ directory listing table"));
    for (int row = 0; row < result.entries.size(); ++row) {
        const auto& entry = result.entries.at(row);
        table->setItem(row, kHfsBrowserColumnName, new QTableWidgetItem(entry.name));
        table->setItem(row, kHfsBrowserColumnType, new QTableWidgetItem(entry.type));
        table->setItem(row,
                       kHfsBrowserColumnSize,
                       new QTableWidgetItem(formatPartitionBytes(entry.size_bytes)));
        table->setItem(row,
                       kHfsBrowserColumnResourceSize,
                       new QTableWidgetItem(formatPartitionBytes(entry.resource_fork_size_bytes)));
        table->setItem(row,
                       kHfsBrowserColumnCatalogId,
                       new QTableWidgetItem(QString::number(entry.catalog_id)));
        table->setItem(row, kHfsBrowserColumnPath, new QTableWidgetItem(entry.path));
    }
    return table;
}

QDialogButtonBox* createHfsBrowserButtons(QDialog* dialog,
                                          QTableWidget* table,
                                          const NonNativeBrowseRequest& request,
                                          const PartitionHfsFileReadResult& result) {
    const auto* result_ptr = &result;
    const QString target_path = request.target_path;
    const QString hfs_path = request.file_system_path;
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto* copy_button = buttons->addButton(QObject::tr("Copy Listing"),
                                           QDialogButtonBox::ActionRole);
    copy_button->setAccessibleName(QObject::tr("Copy HFS+ directory listing"));
    auto* extract_button = buttons->addButton(QObject::tr("Extract Selected"),
                                              QDialogButtonBox::ActionRole);
    extract_button->setAccessibleName(QObject::tr("Extract selected HFS+ file"));
    auto* extract_resource_button = buttons->addButton(QObject::tr("Extract Resource Fork"),
                                                       QDialogButtonBox::ActionRole);
    extract_resource_button->setAccessibleName(QObject::tr("Extract selected HFS+ resource fork"));
    auto* extract_attribute_button = buttons->addButton(QObject::tr("Extract Attribute"),
                                                        QDialogButtonBox::ActionRole);
    extract_attribute_button->setAccessibleName(QObject::tr("Extract selected HFS+ attribute"));
    auto* export_button = buttons->addButton(QObject::tr("Export Directory"),
                                             QDialogButtonBox::ActionRole);
    export_button->setAccessibleName(QObject::tr("Export current HFS+ directory"));
    updateHfsExtractButton(extract_button, table, *result_ptr);
    updateHfsResourceExtractButton(extract_resource_button, table, *result_ptr);
    updateHfsAttributeExtractButton(extract_attribute_button, table, *result_ptr);
    QObject::connect(copy_button, &QPushButton::clicked, [result_ptr]() {
        QApplication::clipboard()->setText(hfsBrowserClipboardText(*result_ptr));
    });
    QObject::connect(
        table,
        &QTableWidget::itemSelectionChanged,
        [extract_button, extract_resource_button, extract_attribute_button, table, result_ptr]() {
            updateHfsExtractButton(extract_button, table, *result_ptr);
            updateHfsResourceExtractButton(extract_resource_button, table, *result_ptr);
            updateHfsAttributeExtractButton(extract_attribute_button, table, *result_ptr);
        });
    const auto connect_extract = [dialog, table, target_path, result_ptr](QPushButton* button,
                                                                          auto extract) {
        QObject::connect(
            button,
            &QPushButton::clicked,
            button,
            [dialog, table, target_path, result_ptr, extract]() {
                if (const auto* entry = selectedHfsBrowserEntry(table, *result_ptr)) {
                    extract(dialog, target_path, *entry);
                }
            },
            Qt::QueuedConnection);
    };
    connect_extract(extract_button, extractSelectedHfsEntry);
    connect_extract(extract_resource_button, extractSelectedHfsResourceFork);
    connect_extract(extract_attribute_button, extractSelectedHfsAttribute);
    QObject::connect(
        export_button,
        &QPushButton::clicked,
        export_button,
        [dialog, target_path, hfs_path]() { exportHfsDirectory(dialog, target_path, hfs_path); },
        Qt::QueuedConnection);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    return buttons;
}

void showHfsDirectoryListingDialog(QWidget* parent,
                                   const QString& title,
                                   const QString& target_path,
                                   const QString& hfs_path,
                                   const PartitionHfsFileReadResult& result) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionHfsBrowserDialog"));
    dialog.setWindowTitle(title);
    dialog.setAccessibleName(title);
    dialog.setMinimumSize(kPropertiesDialogMinWidth, kPropertiesDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    addHfsBrowserSummary(layout, &dialog, target_path, hfs_path);
    auto* table = createHfsBrowserTable(&dialog, result);
    layout->addWidget(table, 1);
    const NonNativeBrowseRequest request{.target_path = target_path, .file_system_path = hfs_path};
    layout->addWidget(createHfsBrowserButtons(&dialog, table, request, result));
    dialog.exec();
}

QString apfsBrowserClipboardText(const PartitionApfsFileReadResult& result) {
    QStringList lines;
    lines.append(QObject::tr("File system: %1").arg(result.file_system));
    if (!result.volume_name.trimmed().isEmpty()) {
        lines.append(QObject::tr("Volume: %1").arg(result.volume_name));
    }
    for (const auto& warning : result.warnings) {
        lines.append(QObject::tr("Warning: %1").arg(warning));
    }
    for (const auto& entry : result.entries) {
        lines.append(QStringLiteral("%1\t%2\t%3\t%4")
                         .arg(entry.path,
                              entry.type,
                              QString::number(entry.size_bytes),
                              QString::number(entry.object_id)));
    }
    return lines.join(QLatin1Char('\n'));
}

const PartitionApfsFileEntry* selectedApfsBrowserEntry(const QTableWidget* table,
                                                       const PartitionApfsFileReadResult& result) {
    if ((table == nullptr) || table->currentRow() < 0 ||
        table->currentRow() >= result.entries.size()) {
        return nullptr;
    }
    return &result.entries.at(table->currentRow());
}

void updateApfsExtractButton(QPushButton* button,
                             const QTableWidget* table,
                             const PartitionApfsFileReadResult& result) {
    const auto* entry = selectedApfsBrowserEntry(table, result);
    button->setEnabled((entry != nullptr) && entry->regular_file);
}

void extractSelectedApfsEntry(QWidget* parent,
                              const QString& target_path,
                              const PartitionApfsFileEntry& entry) {
    if (!entry.regular_file) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Select a regular file to extract."));
        return;
    }

    const QString output_path = QFileDialog::getSaveFileName(
        parent, QObject::tr("Extract Non-Windows File"), QDir::home().filePath(entry.name));
    if (output_path.trimmed().isEmpty()) {
        return;
    }

    const QString entry_path = entry.path;
    const auto file =
        runRawTargetRead(parent, QObject::tr("Reading the file from the disk..."), [=] {
            return PartitionApfsFileSystemReader::readFileFromImage(target_path,
                                                                    entry_path,
                                                                    kExtBrowserExtractMaxBytes);
        });
    if (!file.ok) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          file.blockers.join(QStringLiteral("\n")));
        return;
    }

    QFile output(output_path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        output.write(file.data) != file.data.size()) {
        showWarningLogged(parent,
                          QObject::tr("Extract Non-Windows File"),
                          QObject::tr("Could not write selected output file."));
    }
}

void exportApfsDirectory(QWidget* parent, const QString& target_path, const QString& apfs_path) {
    const QString output_directory = QFileDialog::getExistingDirectory(
        parent, QObject::tr("Export APFS Directory"), QDir::homePath());
    if (output_directory.trimmed().isEmpty()) {
        return;
    }

    const PartitionApfsDirectoryExportOptions options{
        .max_entries = kNonNativeBrowserExportMaxEntries,
        .max_file_bytes = kExtBrowserExtractMaxBytes,
        .max_total_bytes = kNonNativeBrowserExportMaxTotalBytes};
    const auto result = runRawTargetRead(parent, QObject::tr("Exporting the folder..."), [=] {
        return PartitionApfsFileSystemReader::exportDirectoryFromImage(
            target_path, apfs_path, output_directory, options);
    });
    if (!result.ok) {
        showWarningLogged(parent,
                          QObject::tr("Export APFS Directory"),
                          result.blockers.join(QStringLiteral("\n")));
        return;
    }
    showInformationLogged(
        parent,
        QObject::tr("Export APFS Directory"),
        QObject::tr("Exported %1, %2, skipped %3, %4 bytes.")
            .arg(filesCount(result.files_exported),
                 foldersCount(result.directories_exported),
                 countOf(result.symlinks_skipped, QObject::tr("symlink"), QObject::tr("symlinks")))
            .arg(result.bytes_exported));
}

void addApfsBrowserSummary(QVBoxLayout* layout,
                           QDialog* dialog,
                           const QString& target_path,
                           const QString& apfs_path,
                           const PartitionApfsFileReadResult& result) {
    QString summary_text = QObject::tr("Target: %1\nVolume: %2\nPath: %3")
                               .arg(target_path,
                                    result.volume_name.trimmed().isEmpty() ? QStringLiteral("APFS")
                                                                           : result.volume_name,
                                    apfs_path.isEmpty() ? QStringLiteral("/") : apfs_path);
    if (!result.warnings.isEmpty()) {
        summary_text.append(
            QObject::tr("\nWarnings: %1").arg(result.warnings.join(QStringLiteral("; "))));
    }
    auto* summary = new QLabel(summary_text, dialog);
    summary->setAccessibleDescription(QObject::tr("APFS browser summary"));
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(summary);
}

QTableWidget* createApfsBrowserTable(QDialog* dialog, const PartitionApfsFileReadResult& result) {
    auto* table =
        new QTableWidget(static_cast<int>(result.entries.size()), kApfsBrowserColumnCount, dialog);
    table->setObjectName(QStringLiteral("partitionApfsBrowserTable"));
    table->setHorizontalHeaderLabels({QObject::tr("Name"),
                                      QObject::tr("Type"),
                                      QObject::tr("Size"),
                                      QObject::tr("Object ID"),
                                      QObject::tr("Path")});
    configureNonNativeBrowserTable(table, QObject::tr("APFS directory listing table"));
    for (int row = 0; row < result.entries.size(); ++row) {
        const auto& entry = result.entries.at(row);
        table->setItem(row, kApfsBrowserColumnName, new QTableWidgetItem(entry.name));
        table->setItem(row, kApfsBrowserColumnType, new QTableWidgetItem(entry.type));
        table->setItem(row,
                       kApfsBrowserColumnSize,
                       new QTableWidgetItem(formatPartitionBytes(entry.size_bytes)));
        table->setItem(row,
                       kApfsBrowserColumnObjectId,
                       new QTableWidgetItem(QString::number(entry.object_id)));
        table->setItem(row, kApfsBrowserColumnPath, new QTableWidgetItem(entry.path));
    }
    return table;
}

QDialogButtonBox* createApfsBrowserButtons(QDialog* dialog,
                                           QTableWidget* table,
                                           const NonNativeBrowseRequest& request,
                                           const PartitionApfsFileReadResult& result) {
    const auto* result_ptr = &result;
    const QString target_path = request.target_path;
    const QString apfs_path = request.file_system_path;
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto* copy_button = buttons->addButton(QObject::tr("Copy Listing"),
                                           QDialogButtonBox::ActionRole);
    copy_button->setAccessibleName(QObject::tr("Copy APFS directory listing"));
    auto* extract_button = buttons->addButton(QObject::tr("Extract Selected"),
                                              QDialogButtonBox::ActionRole);
    extract_button->setAccessibleName(QObject::tr("Extract selected APFS file"));
    auto* export_button = buttons->addButton(QObject::tr("Export Directory"),
                                             QDialogButtonBox::ActionRole);
    export_button->setAccessibleName(QObject::tr("Export current APFS directory"));
    updateApfsExtractButton(extract_button, table, *result_ptr);
    QObject::connect(copy_button, &QPushButton::clicked, [result_ptr]() {
        QApplication::clipboard()->setText(apfsBrowserClipboardText(*result_ptr));
    });
    QObject::connect(table,
                     &QTableWidget::itemSelectionChanged,
                     [extract_button, table, result_ptr]() {
                         updateApfsExtractButton(extract_button, table, *result_ptr);
                     });
    QObject::connect(
        extract_button,
        &QPushButton::clicked,
        extract_button,
        [dialog, table, target_path, result_ptr]() {
            if (const auto* entry = selectedApfsBrowserEntry(table, *result_ptr)) {
                extractSelectedApfsEntry(dialog, target_path, *entry);
            }
        },
        Qt::QueuedConnection);
    QObject::connect(
        export_button,
        &QPushButton::clicked,
        export_button,
        [dialog, target_path, apfs_path]() { exportApfsDirectory(dialog, target_path, apfs_path); },
        Qt::QueuedConnection);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    return buttons;
}

void showApfsDirectoryListingDialog(QWidget* parent,
                                    const QString& title,
                                    const QString& target_path,
                                    const QString& apfs_path,
                                    const PartitionApfsFileReadResult& result) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionApfsBrowserDialog"));
    dialog.setWindowTitle(title);
    dialog.setAccessibleName(title);
    dialog.setMinimumSize(kPropertiesDialogMinWidth, kPropertiesDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    addApfsBrowserSummary(layout, &dialog, target_path, apfs_path, result);
    auto* table = createApfsBrowserTable(&dialog, result);
    layout->addWidget(table, 1);
    const NonNativeBrowseRequest request{.target_path = target_path, .file_system_path = apfs_path};
    layout->addWidget(createApfsBrowserButtons(&dialog, table, request, result));
    dialog.exec();
}

struct NonNativeBrowseResult {
    int entries{0};
    QStringList blockers;
};

QString nonNativeBrowseTitle(const NonNativeFilesystemBrowseState& state) {
    return QObject::tr("Browse %1 File System").arg(state.file_system);
}

NonNativeBrowseResult browseHfsFileSystem(QWidget* parent,
                                          const NonNativeFilesystemBrowseState& state,
                                          const NonNativeBrowseRequest& request) {
    const QString target_path = request.target_path;
    const QString folder_path = request.file_system_path;
    const auto result = runRawTargetRead(parent, QObject::tr("Reading the folder..."), [=] {
        return PartitionHfsFileSystemReader::listDirectoryFromImage(
            target_path, folder_path, kPartitionHfsDefaultBrowseEntryLimit);
    });
    if (!result.ok) {
        return {.entries = 0, .blockers = result.blockers};
    }
    showHfsDirectoryListingDialog(
        parent, nonNativeBrowseTitle(state), request.target_path, request.file_system_path, result);
    return {.entries = static_cast<int>(result.entries.size()), .blockers = {}};
}

NonNativeBrowseResult browseApfsFileSystem(QWidget* parent,
                                           const NonNativeFilesystemBrowseState& state,
                                           const NonNativeBrowseRequest& request) {
    const QString target_path = request.target_path;
    const QString folder_path = request.file_system_path;
    const auto result = runRawTargetRead(parent, QObject::tr("Reading the folder..."), [=] {
        return PartitionApfsFileSystemReader::listDirectoryFromImage(
            target_path, folder_path, kPartitionApfsDefaultBrowseEntryLimit);
    });
    if (!result.ok) {
        return {.entries = 0, .blockers = result.blockers};
    }
    showApfsDirectoryListingDialog(
        parent, nonNativeBrowseTitle(state), request.target_path, request.file_system_path, result);
    return {.entries = static_cast<int>(result.entries.size()), .blockers = {}};
}

NonNativeBrowseResult browseExtFileSystem(QWidget* parent,
                                          const NonNativeFilesystemBrowseState& state,
                                          const NonNativeBrowseRequest& request) {
    const QString target_path = request.target_path;
    const QString folder_path = request.file_system_path;
    const auto result = runRawTargetRead(parent, QObject::tr("Reading the folder..."), [=] {
        return PartitionExtFileSystemReader::listDirectoryFromImage(
            target_path, folder_path, kPartitionExtDefaultBrowseEntryLimit);
    });
    if (!result.ok) {
        return {.entries = 0, .blockers = result.blockers};
    }
    showExtDirectoryListingDialog(
        parent, nonNativeBrowseTitle(state), request.target_path, request.file_system_path, result);
    return {.entries = static_cast<int>(result.entries.size()), .blockers = {}};
}

NonNativeBrowseResult browseNonNativeFileSystem(QWidget* parent,
                                                const NonNativeFilesystemBrowseState& state,
                                                const NonNativeBrowseRequest& request) {
    if (isHfsFilesystem(state.file_system)) {
        return browseHfsFileSystem(parent, state, request);
    }
    if (isApfsFilesystem(state.file_system)) {
        return browseApfsFileSystem(parent, state, request);
    }
    return browseExtFileSystem(parent, state, request);
}

QString bitLockerMountPoint(const PartitionVolumeInfo* volume) {
    if ((volume == nullptr) || volume->drive_letter.trimmed().isEmpty()) {
        return {};
    }
    return QStringLiteral("%1:").arg(volume->drive_letter.left(1).toUpper());
}

QString bitLockerProtectionText(const PartitionVolumeInfo* volume) {
    if (volume == nullptr) {
        return QObject::tr("No mounted volume selected");
    }
    if (!volume->bitlocker_state_known && volume->administrator_state_pending) {
        return QObject::tr("Unknown until Apply");
    }
    if (!volume->bitlocker_state_known) {
        return volume->bitlocker_state_error.trimmed().isEmpty()
                   ? QObject::tr("Unknown")
                   : QObject::tr("Unknown (%1)").arg(volume->bitlocker_state_error.trimmed());
    }
    if (volume->bitlocker_enabled) {
        return QObject::tr("Protection on");
    }
    return volume->bitlocker_encrypted ? QObject::tr("Protection suspended")
                                       : QObject::tr("Protection off");
}

QString bitLockerLockText(const PartitionVolumeInfo* volume) {
    if (volume == nullptr) {
        return QObject::tr("Not locked");
    }
    if (!volume->bitlocker_state_known && volume->administrator_state_pending) {
        return QObject::tr("Unknown until Apply");
    }
    if (!volume->bitlocker_state_known) {
        return volume->bitlocker_state_error.trimmed().isEmpty()
                   ? QObject::tr("Unknown")
                   : QObject::tr("Unknown (%1)").arg(volume->bitlocker_state_error.trimmed());
    }
    if (!volume->bitlocker_enabled) {
        return QObject::tr("Not locked");
    }
    return volume->bitlocker_locked ? QObject::tr("Locked") : QObject::tr("Unlocked");
}

enum class BitLockerDialogAction {
    None,
    Unlock,
    Suspend,
    Resume,
};

PartitionOperationType bitLockerOperationType(BitLockerDialogAction action) {
    return action == BitLockerDialogAction::Suspend ? PartitionOperationType::BitLockerSuspend
                                                    : PartitionOperationType::BitLockerResume;
}

QStringList bitLockerCommandLines(const PartitionVolumeInfo* volume) {
    const QString mount_point = bitLockerMountPoint(volume);
    if (mount_point.isEmpty()) {
        return {QStringLiteral("manage-bde.exe -status")};
    }
    return {QStringLiteral("manage-bde.exe -status %1").arg(mount_point),
            QStringLiteral("manage-bde.exe -protectors -disable %1").arg(mount_point),
            QStringLiteral("manage-bde.exe -protectors -enable %1").arg(mount_point),
            QStringLiteral("Suspend-BitLocker -MountPoint \"%1\" -RebootCount 1").arg(mount_point),
            QStringLiteral("Resume-BitLocker -MountPoint \"%1\"").arg(mount_point),
            QStringLiteral("Unlock-BitLocker -MountPoint \"%1\" -RecoveryPassword "
                           "\"<48-digit-recovery-key>\"")
                .arg(mount_point)};
}

QVector<PropertyRow> bitLockerRows(const PartitionDiskInfo* disk,
                                   const PartitionInfoEx* partition) {
    const PartitionVolumeInfo* volume =
        (partition != nullptr) && partition->volume ? &partition->volume.value() : nullptr;
    QVector<PropertyRow> rows;
    addProperty(&rows,
                QObject::tr("Target"),
                (partition != nullptr) ? QObject::tr("Disk %1 Partition %2")
                                             .arg(partition->disk_number.value())
                                             .arg(partition->partition_number.value())
                                       : QObject::tr("No partition selected"));
    addProperty(&rows,
                QObject::tr("Disk"),
                (disk != nullptr)
                    ? QObject::tr("Disk %1 %2").arg(disk->disk_number.value()).arg(disk->model)
                    : QString());
    addProperty(&rows, QObject::tr("Mount point"), bitLockerMountPoint(volume));
    addProperty(&rows, QObject::tr("Protection"), bitLockerProtectionText(volume));
    addProperty(&rows, QObject::tr("Lock state"), bitLockerLockText(volume));
    addProperty(&rows,
                QObject::tr("Volume GUID"),
                (volume != nullptr) ? volume->volume_guid : QString());
    addProperty(&rows,
                QObject::tr("In-app mutation"),
                bitLockerVolumeCanQueue(volume)
                    ? QObject::tr("Queue unlock, suspend, or resume through elevated Apply")
                    : QObject::tr("Select a BitLocker-protected mounted volume"));
    addProperty(&rows, QObject::tr("Safe commands"), bitLockerCommandLines(volume).join('\n'));
    return rows;
}

void launchSystem32ToolOrWarn(QWidget* parent,
                              const QString& executable,
                              const QStringList& arguments,
                              const QString& title,
                              const QString& failure_message) {
    if (!sak::startDetachedSystem32Tool(executable, arguments)) {
        sak::showWarningLogged(parent, title, failure_message);
    }
}

/// Opens @p path (a file, folder or drive) with its default action, at the user's level; why
/// not, naming it, when it did not open.
void openLocalPathOrSay(QWidget* parent, const QString& path) {
    if (auto opened = sak::openLocalPathInShell(path); !opened) {
        sak::showOpenFailureLogged(parent, opened.error());
    }
}

void connectBitLockerUtilityButtons(QDialog* dialog,
                                    QPushButton* copy_button,
                                    QPushButton* open_button,
                                    const QStringList& command_lines) {
    // Copy and Open only help: the secondary tone, so the Queue action is the one primary button
    // (review 3, X10: three or four primary buttons in a row).
    copy_button->setStyleSheet(ui::kSecondaryButtonStyle);
    open_button->setStyleSheet(ui::kSecondaryButtonStyle);
    QObject::connect(copy_button, &QPushButton::clicked, [command_lines]() {
        QApplication::clipboard()->setText(command_lines.join('\n'));
    });
    QObject::connect(
        open_button,
        &QPushButton::clicked,
        open_button,
        [dialog]() {
            // Absolute System32 control.exe; unresolvable -> visible/logged failure, no bare-name
            // retry.
            launchSystem32ToolOrWarn(
                dialog,
                QStringLiteral("control.exe"),
                {QStringLiteral("/name"), QStringLiteral("Microsoft.BitLockerDriveEncryption")},
                QObject::tr("Open Windows BitLocker"),
                QObject::tr("Windows BitLocker management could not be opened."));
        },
        Qt::QueuedConnection);
}

BitLockerDialogAction showBitLockerDialog(QWidget* parent,
                                          const QVector<PropertyRow>& rows,
                                          const QStringList& command_lines,
                                          const BitLockerActions& actions) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionBitLockerDialog"));
    dialog.setWindowTitle(QObject::tr("Manage BitLocker"));
    dialog.setAccessibleName(QObject::tr("BitLocker management"));
    dialog.setMinimumSize(kBitLockerDialogMinWidth, kBitLockerDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);

    auto* table = createPropertiesTable(&dialog, rows);
    table->setObjectName(QStringLiteral("partitionBitLockerStatusTable"));
    table->setAccessibleName(QObject::tr("BitLocker status table"));
    layout->addWidget(table);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    BitLockerDialogAction selected_action = BitLockerDialogAction::None;
    if (actions.unlock || actions.suspend || actions.resume) {
        auto* unlock_button = buttons->addButton(QObject::tr("Queue Unlock"),
                                                 QDialogButtonBox::ActionRole);
        unlock_button->setAccessibleName(QObject::tr("Queue BitLocker unlock"));
        unlock_button->setEnabled(actions.unlock);
        QObject::connect(unlock_button, &QPushButton::clicked, [&]() {
            selected_action = BitLockerDialogAction::Unlock;
            dialog.accept();
        });

        auto* suspend_button = buttons->addButton(QObject::tr("Queue Suspend"),
                                                  QDialogButtonBox::ActionRole);
        suspend_button->setAccessibleName(QObject::tr("Queue BitLocker suspend"));
        suspend_button->setEnabled(actions.suspend);
        QObject::connect(suspend_button, &QPushButton::clicked, [&]() {
            selected_action = BitLockerDialogAction::Suspend;
            dialog.accept();
        });

        auto* resume_button = buttons->addButton(QObject::tr("Queue Resume"),
                                                 QDialogButtonBox::ActionRole);
        resume_button->setAccessibleName(QObject::tr("Queue BitLocker resume"));
        resume_button->setEnabled(actions.resume);
        QObject::connect(resume_button, &QPushButton::clicked, [&]() {
            selected_action = BitLockerDialogAction::Resume;
            dialog.accept();
        });
    }
    auto* copy_button = buttons->addButton(QObject::tr("Copy Commands"),
                                           QDialogButtonBox::ActionRole);
    copy_button->setAccessibleName(QObject::tr("Copy BitLocker commands"));
    auto* open_button = buttons->addButton(QObject::tr("Open Windows BitLocker"),
                                           QDialogButtonBox::ActionRole);
    open_button->setAccessibleName(QObject::tr("Open Windows BitLocker management"));
    connectBitLockerUtilityButtons(&dialog, copy_button, open_button, command_lines);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
    return selected_action;
}

QString optimizeMountPoint(const PartitionVolumeInfo* volume) {
    if ((volume == nullptr) || volume->drive_letter.trimmed().isEmpty()) {
        return {};
    }
    return QStringLiteral("%1:").arg(volume->drive_letter.left(1).toUpper());
}

// Nullable wrappers over the SAME judgment the safety validator uses to block an SSD defrag.
// The panel used to carry its own copies, and they searched fewer fields -- so the panel could
// offer an operation the validator then refused. A null disk is neither: nothing is claimed
// about a drive that is not selected.
bool diskLooksSsd(const PartitionDiskInfo* disk) {
    return disk != nullptr && sak::diskLooksSsd(*disk);
}

bool diskLooksHdd(const PartitionDiskInfo* disk) {
    return disk != nullptr && sak::diskLooksHdd(*disk);
}

bool diskMediaUnknownUntilApply(const PartitionDiskInfo* disk) {
    return disk != nullptr && sak::diskMediaUnknownUntilApply(*disk);
}

QString optimizeModeText(const PartitionDiskInfo* disk) {
    if (diskLooksSsd(disk)) {
        return QObject::tr("SSD/NVMe ReTrim");
    }
    if (diskLooksHdd(disk)) {
        return QObject::tr("HDD analyze and defrag");
    }
    if (diskMediaUnknownUntilApply(disk)) {
        return QObject::tr("Unknown until Apply");
    }
    return QObject::tr("Analyze first, then choose ReTrim or defrag");
}

enum class OptimizeDialogAction {
    None,
    ReTrim,
    Defrag,
};

struct OptimizeDialogSpec {
    QVector<PropertyRow> rows;
    QStringList command_lines;
    bool can_queue{false};
    bool ssd_mode{false};
    bool hdd_mode{false};
};

QStringList optimizeCommandLines(const PartitionDiskInfo* disk, const PartitionVolumeInfo* volume) {
    const QString mount_point = optimizeMountPoint(volume);
    if (mount_point.isEmpty()) {
        return {QStringLiteral("dfrgui.exe")};
    }
    const QString drive_letter = mount_point.left(1);
    QStringList commands{
        QStringLiteral("Optimize-Volume -DriveLetter %1 -Analyze -Verbose").arg(drive_letter)};
    if (diskLooksSsd(disk)) {
        commands
            << QStringLiteral("fsutil behavior query DisableDeleteNotify")
            << QStringLiteral("Optimize-Volume -DriveLetter %1 -ReTrim -Verbose").arg(drive_letter);
    } else if (diskLooksHdd(disk) || diskMediaUnknownUntilApply(disk)) {
        commands
            << QStringLiteral("Optimize-Volume -DriveLetter %1 -Defrag -Verbose").arg(drive_letter);
    }
    return commands;
}

QVector<PropertyRow> optimizeRows(const PartitionDiskInfo* disk, const PartitionInfoEx* partition) {
    const PartitionVolumeInfo* volume =
        (partition != nullptr) && partition->volume ? &partition->volume.value() : nullptr;
    QVector<PropertyRow> rows;
    addProperty(&rows,
                QObject::tr("Target"),
                (partition != nullptr) ? QObject::tr("Disk %1 Partition %2")
                                             .arg(partition->disk_number.value())
                                             .arg(partition->partition_number.value())
                                       : QObject::tr("No partition selected"));
    addProperty(&rows, QObject::tr("Mount point"), optimizeMountPoint(volume));
    addProperty(&rows,
                QObject::tr("Media type"),
                (disk != nullptr) ? mediaTypeProperty(*disk) : QString());
    addProperty(&rows, QObject::tr("Optimization mode"), optimizeModeText(disk));
    addProperty(&rows,
                QObject::tr("In-app optimization"),
                (volume == nullptr) || optimizeMountPoint(volume).isEmpty()
                    ? QObject::tr("Select a mounted volume before queueing optimization")
                : diskLooksHdd(disk) || diskMediaUnknownUntilApply(disk)
                    ? QObject::tr("Queue HDD defrag through elevated Apply")
                : diskLooksSsd(disk)
                    ? QObject::tr("Queue SSD ReTrim through elevated Apply")
                    : QObject::tr("Direct queue disabled until Windows reports SSD or HDD media"));
    addProperty(&rows, QObject::tr("Safe commands"), optimizeCommandLines(disk, volume).join('\n'));
    return rows;
}

OptimizeDialogAction showOptimizeDrivesDialog(QWidget* parent, const OptimizeDialogSpec& spec) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionOptimizeDrivesDialog"));
    dialog.setWindowTitle(QObject::tr("Disk Defrag and Optimization"));
    dialog.setAccessibleName(QObject::tr("Disk defrag and optimization"));
    dialog.setMinimumSize(kOptimizeDialogMinWidth, kOptimizeDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);

    auto* table = createPropertiesTable(&dialog, spec.rows);
    table->setObjectName(QStringLiteral("partitionOptimizeStatusTable"));
    table->setAccessibleName(QObject::tr("Disk optimization status table"));
    layout->addWidget(table);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    OptimizeDialogAction selected_action = OptimizeDialogAction::None;
    if (spec.can_queue) {
        auto* retrim_button = buttons->addButton(QObject::tr("Queue ReTrim"),
                                                 QDialogButtonBox::ActionRole);
        retrim_button->setAccessibleName(QObject::tr("Queue SSD ReTrim"));
        retrim_button->setEnabled(spec.ssd_mode);
        QObject::connect(retrim_button, &QPushButton::clicked, [&]() {
            selected_action = OptimizeDialogAction::ReTrim;
            dialog.accept();
        });

        auto* defrag_button = buttons->addButton(QObject::tr("Queue Defrag"),
                                                 QDialogButtonBox::ActionRole);
        defrag_button->setAccessibleName(QObject::tr("Queue HDD defrag"));
        defrag_button->setEnabled(spec.hdd_mode);
        QObject::connect(defrag_button, &QPushButton::clicked, [&]() {
            selected_action = OptimizeDialogAction::Defrag;
            dialog.accept();
        });
    }
    auto* copy_button = buttons->addButton(QObject::tr("Copy Optimize Commands"),
                                           QDialogButtonBox::ActionRole);
    copy_button->setAccessibleName(QObject::tr("Copy Optimize commands"));
    auto* open_button = buttons->addButton(QObject::tr("Open Windows Optimize Drives"),
                                           QDialogButtonBox::ActionRole);
    open_button->setAccessibleName(QObject::tr("Open Windows Optimize Drives"));
    copy_button->setStyleSheet(ui::kSecondaryButtonStyle);  // as BitLocker's (X10)
    open_button->setStyleSheet(ui::kSecondaryButtonStyle);
    QObject::connect(copy_button, &QPushButton::clicked, [commands = spec.command_lines]() {
        QApplication::clipboard()->setText(commands.join('\n'));
    });
    QObject::connect(
        open_button,
        &QPushButton::clicked,
        open_button,
        [&dialog]() {
            // Absolute System32 dfrgui.exe; unresolvable -> launch nothing (no bare-name retry).
            launchSystem32ToolOrWarn(&dialog,
                                     QStringLiteral("dfrgui.exe"),
                                     {},
                                     QObject::tr("Open Windows Optimize Drives"),
                                     QObject::tr("Windows Optimize Drives could not be opened."));
        },
        Qt::QueuedConnection);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
    return selected_action;
}

bool diskLooksSecureEraseCapable(const PartitionDiskInfo* disk) {
    return diskLooksSsd(disk);
}

QString secureEraseDeviceClass(const PartitionDiskInfo* disk) {
    if (disk == nullptr) {
        return QObject::tr("No disk selected");
    }
    const QString bus = disk->bus_type.toUpper();
    if (bus.contains(QStringLiteral("NVME"))) {
        return QObject::tr("NVMe SSD");
    }
    if (diskLooksSsd(disk)) {
        // Behind a USB adapter Windows sees only the adapter, whatever the drive inside speaks:
        // testpc1's NVMe in a USB enclosure read "ATA/SATA SSD" (review 3).
        if (bus == QStringLiteral("USB")) {
            return QObject::tr("SSD behind a USB adapter");
        }
        if (bus == QStringLiteral("SATA") || bus == QStringLiteral("ATA")) {
            return QObject::tr("ATA/SATA SSD");
        }
        return bus.isEmpty() ? QObject::tr("SSD (bus not reported)")
                             : QObject::tr("SSD on a %1 bus").arg(disk->bus_type);
    }
    return QObject::tr("Not SSD/NVMe");
}

QString secureEraseGateText(const PartitionDiskInfo* disk) {
    if (disk == nullptr) {
        return QObject::tr("Select a disk to review SSD erase readiness");
    }
    if (disk->is_system) {
        return QObject::tr("Blocked: the current system disk cannot be erased");
    }
    if (!diskLooksSecureEraseCapable(disk)) {
        return QObject::tr("Blocked: selected disk is not reported as SSD/NVMe");
    }
    if (disk->is_boot) {
        return QObject::tr("Blocked: this PC starts from the selected disk");
    }
    if (disk->is_read_only) {
        return QObject::tr("Blocked: the selected disk is read-only");
    }
    if (disk->is_dynamic || disk->is_storage_spaces) {
        return QObject::tr("Blocked: dynamic disks and Storage Spaces cannot be erased here");
    }
    return QObject::tr("Ready: queue ReTrim plus clear-level wipe through Apply");
}

bool canQueueSsdSecureErase(const PartitionDiskInfo* disk) {
    return disk != nullptr && diskLooksSecureEraseCapable(disk) && !disk->is_system &&
           !disk->is_boot && !disk->is_read_only && !disk->is_dynamic && !disk->is_storage_spaces;
}

// The dialog shows what the user needs to decide: which disk, what it is, whether it can be
// erased, and exactly what the erase does. It used to carry the certification lab's evidence
// checklist (and a button to copy it) -- internal process text with no meaning to someone erasing
// a drive. That checklist belongs to the external.ssd-secure-erase gate, not the product.
QVector<PropertyRow> secureEraseRows(const PartitionDiskInfo* disk) {
    QVector<PropertyRow> rows;
    addProperty(&rows,
                QObject::tr("Target disk"),
                (disk != nullptr) ? QString::number(disk->disk_number.value()) : QString());
    addProperty(&rows, QObject::tr("Model"), (disk != nullptr) ? disk->model : QString());
    addProperty(&rows,
                QObject::tr("Serial number"),
                (disk != nullptr) ? disk->serial_number : QString());
    addProperty(&rows, QObject::tr("Bus type"), (disk != nullptr) ? disk->bus_type : QString());
    addProperty(&rows,
                QObject::tr("Media type"),
                (disk != nullptr) ? mediaTypeProperty(*disk) : QString());
    addProperty(&rows, QObject::tr("Device class"), secureEraseDeviceClass(disk));
    addProperty(&rows, QObject::tr("Erase status"), secureEraseGateText(disk));
    addProperty(&rows,
                QObject::tr("Erase method"),
                QObject::tr("Windows ReTrim, then a full overwrite of the whole disk. This is not "
                            "an ATA Secure Erase or NVMe Sanitize/Format command."));
    return rows;
}

bool showSecureEraseDialog(QWidget* parent, const QVector<PropertyRow>& rows, bool can_queue) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionSecureEraseDialog"));
    dialog.setWindowTitle(QObject::tr("Erase SSD (TRIM + Overwrite)"));
    dialog.setAccessibleName(QObject::tr("Erase SSD readiness"));
    dialog.setMinimumSize(kSecureEraseDialogMinWidth, kSecureEraseDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);

    auto* table = createPropertiesTable(&dialog, rows);
    table->setObjectName(QStringLiteral("partitionSecureEraseStatusTable"));
    table->setAccessibleName(QObject::tr("Erase SSD readiness table"));
    layout->addWidget(table);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* queue_button = buttons->addButton(QObject::tr("Queue ReTrim + Overwrite"),
                                            QDialogButtonBox::AcceptRole);
    queue_button->setAccessibleName(QObject::tr("Queue SSD erase"));
    queue_button->setEnabled(can_queue);
    QObject::connect(queue_button, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    return dialog.exec() == QDialog::Accepted;
}

QTableWidget* createSpaceAnalyzerTable(QWidget* parent,
                                       const QString& object_name,
                                       const QString& last_column_title,
                                       bool path_actions) {
    auto* table = new QTableWidget(0, kSpaceAnalyzerColumnCount, parent);
    table->setObjectName(object_name);
    table->setAccessibleName(QObject::tr("Space analyzer results"));
    table->setHorizontalHeaderLabels({QObject::tr("Name"),
                                      QObject::tr("Type"),
                                      QObject::tr("Size"),
                                      QObject::tr("Percent"),
                                      last_column_title});
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setStretchLastSection(true);
    if (path_actions) {
        table->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(
            table,
            &QTableWidget::customContextMenuRequested,
            table,
            [table](const QPoint& position) {
                auto* current = table->item(table->currentRow(), SpaceAnalyzerColName);
                const QString path = current ? current->data(kSpaceAnalyzerPathRole).toString()
                                             : QString();
                if (path.isEmpty()) {
                    return;
                }

                QMenu menu(table);
                const auto actions = spaceAnalyzerContextActionNames();
                auto* open = menu.addAction(actions.at(kSpaceAnalyzerOpenActionIndex));
                auto* explore = menu.addAction(actions.at(kSpaceAnalyzerExploreActionIndex));
                auto* copy = menu.addAction(actions.at(kSpaceAnalyzerCopyActionIndex));
                QObject::connect(open, &QAction::triggered, table, [table, path] {
                    openLocalPathOrSay(table, path);
                });
                QObject::connect(
                    explore,
                    &QAction::triggered,
                    table,
                    [table, path] {
                        const QFileInfo info(path);
                        if (info.isDir()) {
                            openLocalPathOrSay(table, path);
                            return;
                        }
                        // Explorer at the user's level, by its absolute Windows-directory path.
                        if (auto opened = sak::openInExplorer(
                                {QStringLiteral("/select,"), QDir::toNativeSeparators(path)});
                            !opened) {
                            sak::showOpenFailureLogged(
                                table,
                                QObject::tr("The selected file's location could not be opened.") +
                                    QStringLiteral("\n\n") + opened.error());
                        }
                    },
                    Qt::QueuedConnection);
                QObject::connect(copy, &QAction::triggered, table, [path]() {
                    QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
                });
                menu.exec(table->viewport()->mapToGlobal(position));
            });
    }
    return table;
}

void setSpaceAnalyzerRow(QTableWidget* table,
                         int row,
                         const SpaceAnalyzerEntry& entry,
                         uint64_t total_bytes) {
    // Size and share sort by the byte count: as text, "9.0 KB" sorted above "10.0 MB".
    auto* size_item = new NumericSortTableItem(formatPartitionBytes(entry.bytes),
                                               static_cast<qlonglong>(entry.bytes));
    size_item->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.bytes));
    auto* name_item = new QTableWidgetItem(entry.name);
    name_item->setData(kSpaceAnalyzerPathRole, entry.path);
    table->setItem(row, SpaceAnalyzerColName, name_item);
    table->setItem(row, SpaceAnalyzerColType, new QTableWidgetItem(entry.type));
    table->setItem(row, SpaceAnalyzerColSize, size_item);
    table->setItem(row,
                   SpaceAnalyzerColPercent,
                   new NumericSortTableItem(percentageText(entry.bytes, total_bytes),
                                            static_cast<qlonglong>(entry.bytes)));
    table->setItem(row,
                   SpaceAnalyzerColPath,
                   new QTableWidgetItem(QDir::toNativeSeparators(entry.path)));
}

void populateSpaceAnalyzerTable(QTableWidget* table, const SpaceAnalyzerResult& result) {
    table->setSortingEnabled(false);
    table->setRowCount(static_cast<int>(result.entries.size()));
    for (qsizetype row = 0; row < result.entries.size(); ++row) {
        setSpaceAnalyzerRow(
            table, static_cast<int>(row), result.entries.at(row), result.total_bytes);
    }
    // A Type column that says the same on every row says nothing: "File type" beside every row
    // of File Types and "File" beside every Largest File (review 4, Y20).
    const bool one_type =
        std::ranges::all_of(result.entries, [&result](const SpaceAnalyzerEntry& entry) {
            return entry.type == result.entries.constFirst().type;
        });
    table->setColumnHidden(SpaceAnalyzerColType, !result.entries.isEmpty() && one_type);
    fitColumnsAndStretchLast(table);
    table->setSortingEnabled(true);
    table->sortItems(SpaceAnalyzerColSize, Qt::DescendingOrder);
}

void populateSpaceAnalyzerTabs(QTabWidget* tabs, const SpaceAnalyzerResult& result) {
    auto* tree = tabs->findChild<QTableWidget*>(QStringLiteral("partitionSpaceAnalyzerTreeTable"));
    auto* files = tabs->findChild<QTableWidget*>(QStringLiteral("partitionSpaceAnalyzerFileTable"));
    auto* types = tabs->findChild<QTableWidget*>(QStringLiteral("partitionSpaceAnalyzerTypeTable"));
    if (tree != nullptr) {
        SpaceAnalyzerResult view;
        view.entries = result.entries;
        view.total_bytes = result.total_bytes;
        populateSpaceAnalyzerTable(tree, view);
    }
    if (files != nullptr) {
        SpaceAnalyzerResult view;
        view.entries = result.largest_files;
        view.total_bytes = result.total_bytes;
        populateSpaceAnalyzerTable(files, view);
    }
    if (types != nullptr) {
        SpaceAnalyzerResult view;
        view.entries = result.file_types;
        view.total_bytes = result.total_bytes;
        populateSpaceAnalyzerTable(types, view);
    }
}

QTabWidget* createSpaceAnalyzerTabs(QWidget* parent) {
    auto* tabs = new QTabWidget(parent);
    tabs->setObjectName(QStringLiteral("partitionSpaceAnalyzerTabs"));
    tabs->setAccessibleName(QObject::tr("Space analyzer result views"));

    const auto names = spaceAnalyzerViewNames();
    tabs->addTab(createSpaceAnalyzerTable(tabs,
                                          QStringLiteral("partitionSpaceAnalyzerTreeTable"),
                                          QObject::tr("Path"),
                                          true),
                 names.at(kSpaceAnalyzerTreeViewIndex));
    tabs->addTab(createSpaceAnalyzerTable(tabs,
                                          QStringLiteral("partitionSpaceAnalyzerFileTable"),
                                          QObject::tr("Path"),
                                          true),
                 names.at(kSpaceAnalyzerLargestFilesViewIndex));
    tabs->addTab(createSpaceAnalyzerTable(tabs,
                                          QStringLiteral("partitionSpaceAnalyzerTypeTable"),
                                          QObject::tr("Count"),
                                          false),
                 names.at(kSpaceAnalyzerFileTypesViewIndex));
    return tabs;
}

QString spaceAnalyzerStatusText(const QString& root_path, const SpaceAnalyzerResult& result) {
    if (result.root_missing) {
        return QObject::tr("Volume path is not available: %1").arg(root_path);
    }
    if (result.cancelled) {
        return QObject::tr("Scan canceled. Partial total: %1 across %2.")
            .arg(formatPartitionBytes(result.total_bytes), filesCount(result.scanned_entries));
    }
    return QObject::tr("Total scanned usage: %1 across %2, %3.")
        .arg(
            formatPartitionBytes(result.total_bytes),
            filesCount(result.scanned_entries),
            countOf(result.file_types.size(), QObject::tr("file type"), QObject::tr("file types")));
}

void showSpaceAnalyzerDialog(QWidget* parent, const QString& root_path, const QString& title) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionSpaceAnalyzerDialog"));
    dialog.setWindowTitle(title);
    dialog.setAccessibleName(title);
    dialog.setMinimumSize(kSpaceAnalyzerDialogMinWidth, kSpaceAnalyzerDialogMinHeight);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    auto* status = new QLabel(
        QObject::tr("Scanning %1...")
            .arg(QDir::toNativeSeparators(root_path).left(kSpaceAnalyzerPathPreviewChars)),
        &dialog);
    status->setAccessibleDescription(QObject::tr("Space analyzer status"));
    status->setWordWrap(true);
    layout->addWidget(status);

    auto* progress = new QProgressBar(&dialog);
    progress->setRange(0, 0);
    progress->setAccessibleName(QObject::tr("Space analyzer scan progress"));
    layout->addWidget(progress);

    auto* tabs = createSpaceAnalyzerTabs(&dialog);
    layout->addWidget(tabs, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    buttons->button(QDialogButtonBox::Close)->setText(QObject::tr("Cancel"));
    layout->addWidget(buttons);

    auto cancel_flag = std::make_shared<std::atomic_bool>(false);
    QFutureWatcher<SpaceAnalyzerResult> watcher(&dialog);
    QObject::connect(&dialog, &QDialog::finished, [&cancel_flag]() {
        cancel_flag->store(true, std::memory_order_relaxed);
    });
    QObject::connect(&watcher, &QFutureWatcher<SpaceAnalyzerResult>::finished, &dialog, [&]() {
        const auto result = watcher.result();
        populateSpaceAnalyzerTabs(tabs, result);
        status->setText(spaceAnalyzerStatusText(root_path, result));
        progress->setVisible(false);
        buttons->button(QDialogButtonBox::Close)->setText(QObject::tr("Close"));
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    watcher.setFuture(QtConcurrent::run(
        [root_path, cancel_flag]() { return analyzeVolumeSpace(root_path, cancel_flag); }));
    dialog.exec();
}

// Run the (potentially long) offline-image carve off the GUI thread behind a modal progress
// dialog whose Cancel sets the engine's cooperative-cancel flag, so the UI stays responsive and
// the scan is abortable. Returns the scan result (stopped_by_cancel set if the user canceled, with
// whatever had been found by then).
FileRecoveryScanResult runFileRecoveryScanWithProgress(QWidget* parent,
                                                       const FileRecoveryScanOptions& options,
                                                       const QString& source_path) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionDataRecoveryScanDialog"));
    dialog.setWindowTitle(QObject::tr("Data Recovery"));
    dialog.setAccessibleName(QObject::tr("Data recovery scan"));

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    auto* status = new QLabel(
        QObject::tr("Scanning %1 for recoverable files...")
            .arg(QDir::toNativeSeparators(source_path).left(kSpaceAnalyzerPathPreviewChars)),
        &dialog);
    status->setWordWrap(true);
    status->setAccessibleDescription(QObject::tr("Data recovery scan status"));
    layout->addWidget(status);

    auto* progress = new QProgressBar(&dialog);
    progress->setRange(0, 0);
    progress->setAccessibleName(QObject::tr("Data recovery scan progress"));
    layout->addWidget(progress);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);

    auto cancel_flag = std::make_shared<std::atomic_bool>(false);
    QFutureWatcher<FileRecoveryScanResult> watcher(&dialog);
    QObject::connect(&dialog, &QDialog::finished, [&cancel_flag]() {
        cancel_flag->store(true, std::memory_order_relaxed);
    });
    QObject::connect(&watcher, &QFutureWatcher<FileRecoveryScanResult>::finished, &dialog, [&]() {
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    watcher.setFuture(QtConcurrent::run([options, cancel_flag]() {
        return FileRecoveryEngine::scanOfflineImage(options, cancel_flag.get());
    }));
    dialog.exec();
    // If the user canceled, the carve observes the flag and returns promptly with
    // stopped_by_cancel set; result() waits only for that brief unwind.
    return watcher.result();
}

// Run the file restore off the GUI thread behind a modal progress dialog. There is NO cancel:
// restoreCandidates has no cancel hook and a restore interrupted mid-file would leave partial
// output, so the dialog only closes when the write completes.
FileRecoveryRestoreResult runFileRecoveryRestoreWithProgress(
    QWidget* parent, const FileRecoveryRestoreOptions& options) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("partitionDataRecoveryRestoreDialog"));
    dialog.setWindowTitle(QObject::tr("Data Recovery"));
    dialog.setAccessibleName(QObject::tr("Data recovery restore"));
    dialog.setWindowFlags(dialog.windowFlags() & ~Qt::WindowCloseButtonHint);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    auto* status = new QLabel(QObject::tr("Restoring recovered files..."), &dialog);
    status->setWordWrap(true);
    status->setAccessibleDescription(QObject::tr("Data recovery restore status"));
    layout->addWidget(status);

    auto* progress = new QProgressBar(&dialog);
    progress->setRange(0, 0);
    progress->setAccessibleName(QObject::tr("Data recovery restore progress"));
    layout->addWidget(progress);

    QFutureWatcher<FileRecoveryRestoreResult> watcher(&dialog);
    QObject::connect(&watcher,
                     &QFutureWatcher<FileRecoveryRestoreResult>::finished,
                     &dialog,
                     [&]() { dialog.accept(); });
    watcher.setFuture(
        QtConcurrent::run([options]() { return FileRecoveryEngine::restoreCandidates(options); }));
    dialog.exec();
    return watcher.result();
}

QTableWidget* createFileRecoveryTable(QWidget* parent) {
    auto* table = new QTableWidget(0, kFileRecoveryColumnCount, parent);
    table->setObjectName(QStringLiteral("partitionFileRecoveryCandidateTable"));
    table->setAccessibleName(QObject::tr("File recovery candidates"));
    table->setHorizontalHeaderLabels({QObject::tr("Recovered File"),
                                      QObject::tr("Format"),
                                      QObject::tr("Size"),
                                      QObject::tr("Offset")});
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setStretchLastSection(true);
    return table;
}

void populateFileRecoveryTable(QTableWidget* table,
                               const QVector<FileRecoveryCandidate>& candidates) {
    table->setRowCount(static_cast<int>(candidates.size()));
    for (qsizetype row = 0; row < candidates.size(); ++row) {
        const auto& candidate = candidates.at(row);
        table->setItem(static_cast<int>(row),
                       FileRecoveryColName,
                       new QTableWidgetItem(candidate.id));
        table->setItem(static_cast<int>(row),
                       FileRecoveryColFormat,
                       new QTableWidgetItem(candidate.format));
        table->setItem(static_cast<int>(row),
                       FileRecoveryColSize,
                       new QTableWidgetItem(formatPartitionBytes(candidate.size_bytes)));
        table->setItem(static_cast<int>(row),
                       FileRecoveryColOffset,
                       new QTableWidgetItem(QString::number(candidate.offset_bytes)));
    }
    fitColumnsAndStretchLast(table);
}

bool showFileRecoveryReviewDialog(QWidget* parent,
                                  const FileRecoveryScanResult& scan,
                                  const QString& source_path,
                                  const QString& destination_path) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Data Recovery"));
    dialog.setAccessibleName(QObject::tr("Offline image data recovery review"));
    dialog.setMinimumSize(kFileRecoveryDialogMinWidth, kFileRecoveryDialogMinHeight);
    auto* layout = new QVBoxLayout(&dialog);
    // The paths break after a backslash, not inside "SAK-Samples" (review 4, Y28).
    auto* summary = new QLabel(QObject::tr("%1 found in %2. Restore destination: %3")
                                   .arg(countOf(scan.candidates.size(),
                                                QObject::tr("recoverable file"),
                                                QObject::tr("recoverable files")),
                                        withPathBreaks(QDir::toNativeSeparators(source_path)),
                                        withPathBreaks(QDir::toNativeSeparators(destination_path))),
                               &dialog);
    summary->setAccessibleDescription(QObject::tr("Data recovery summary"));
    summary->setWordWrap(true);
    layout->addWidget(summary);
    // A partial scan still gives back what it found, and says it is partial.
    if (!scan.warnings.isEmpty()) {
        auto* partial = new QLabel(QObject::tr("This scan did not cover everything: %1")
                                       .arg(scan.warnings.join(QStringLiteral("; "))),
                                   &dialog);
        partial->setObjectName(QStringLiteral("partitionFileRecoveryPartialNotice"));
        partial->setAccessibleDescription(QObject::tr("Data recovery partial scan notice"));
        partial->setWordWrap(true);
        layout->addWidget(partial);
    }
    auto* table = createFileRecoveryTable(&dialog);
    populateFileRecoveryTable(table, scan.candidates);
    layout->addWidget(table, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Restore"));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    return dialog.exec() == QDialog::Accepted;
}

QString defaultRawRecoverySourcePath(const std::optional<PartitionTarget>& selected) {
    if (selected && !selected->drive_letter.isEmpty()) {
        return QStringLiteral("\\\\.\\%1:").arg(selected->drive_letter.left(1).toUpper());
    }
    return QStringLiteral("\\\\.\\D:");
}

QString selectDataRecoverySourcePath(QWidget* parent,
                                     const std::optional<PartitionTarget>& selected) {
    QMessageBox source_dialog(parent);
    source_dialog.setWindowTitle(QObject::tr("Data Recovery Source"));
    source_dialog.setText(QObject::tr("Select the recovery source."));
    source_dialog.setIcon(QMessageBox::Question);
    auto* image_button = source_dialog.addButton(QObject::tr("Image File"),
                                                 QMessageBox::AcceptRole);
    auto* raw_button = source_dialog.addButton(QObject::tr("Raw Path"), QMessageBox::ActionRole);
    source_dialog.addButton(QMessageBox::Cancel);
    source_dialog.exec();

    if (source_dialog.clickedButton() == image_button) {
        return QFileDialog::getOpenFileName(parent,
                                            QObject::tr("Data Recovery Source Image"),
                                            QString(),
                                            QObject::tr(
                                                "Disk images (*.img *.bin);;All files (*)"));
    }
    if (source_dialog.clickedButton() != raw_button) {
        return {};
    }

    bool ok = false;
    const QString source_path = QInputDialog::getText(parent,
                                                      QObject::tr("Data Recovery Raw Source"),
                                                      QObject::tr("Source path:"),
                                                      QLineEdit::Normal,
                                                      defaultRawRecoverySourcePath(selected),
                                                      &ok)
                                    .trimmed();
    return ok ? source_path : QString();
}

QString targetIdentityText(const std::optional<PartitionTarget>& target,
                           const PartitionDiskInfo* disk,
                           const PartitionInfoEx* partition) {
    if (!target) {
        return QStringLiteral("No target selected");
    }
    if (target->kind == PartitionTargetKind::Unallocated) {
        return QStringLiteral("Disk %1 unallocated space\nOffset: %2\nSize: %3")
            .arg(target->disk_number.value())
            .arg(formatPartitionBytes(target->offset_bytes),
                 formatPartitionBytes(target->size_bytes));
    }
    if (partition != nullptr) {
        const QString letter = partition->volume && !partition->volume->drive_letter.isEmpty()
                                   ? partition->volume->drive_letter + QStringLiteral(":")
                                   : QStringLiteral("(no drive letter)");
        const QString fs = partition->volume ? partition->volume->file_system
                                             : QStringLiteral("(no file system)");
        return QStringLiteral("Disk %1 Partition %2\n%3 %4\nSize: %5")
            .arg(partition->disk_number.value())
            .arg(partition->partition_number.value())
            .arg(letter, fs, formatPartitionBytes(partition->size_bytes));
    }
    if (disk != nullptr) {
        return QStringLiteral("Disk %1\n%2\nStyle: %3\nSize: %4")
            .arg(disk->disk_number.value())
            .arg(disk->model, disk->partition_style, formatPartitionBytes(disk->size_bytes));
    }
    return QStringLiteral("Disk %1").arg(target->disk_number.value());
}

QString applyReviewText(const QVector<PartitionOperation>& operations,
                        const PartitionInventory& inventory) {
    QStringList lines;
    lines << QStringLiteral("Layout hash: %1")
                 .arg(inventory.layout_hash.left(kPartitionLayoutHashPreviewChars));
    lines << QStringLiteral("Operations: %1").arg(operations.size());
    lines << QString();
    for (qsizetype i = 0; i < operations.size(); ++i) {
        const auto& operation = operations.at(i);
        lines << QStringLiteral("%1. %2 [%3]")
                     .arg(i + 1)
                     .arg(operation.summary, toDisplayString(operation.risk));
        if (!operation.warnings.isEmpty()) {
            lines << QStringLiteral("   Warnings: %1")
                         .arg(operation.warnings.join(QStringLiteral("; ")));
        }
        if (!operation.blockers.isEmpty()) {
            lines << QStringLiteral("   Blockers: %1")
                         .arg(operation.blockers.join(QStringLiteral("; ")));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

struct PartitionWizardResult {
    QString target_path;
    QString verify_mode;
    QString scan_mode;
    uint64_t source_size_bytes{0};
    uint64_t target_size_bytes{0};
    uint32_t target_disk_number{0};
    uint64_t target_offset_bytes{0};
    uint64_t recovery_offset_bytes{0};
    uint64_t recovery_size_bytes{0};
    QString recovery_type_id;
    bool target_wipe_confirmed{false};
    bool target_region_selected{false};
    bool recovery_restore_requested{false};
    bool recovery_restore_acknowledged{false};
    bool allow_no_snapshot{false};
};

CopyChoices copyChoicesFromWizard(const QString& source_path, const PartitionWizardResult& result) {
    return {.source_path = source_path,
            .target_path = result.target_path,
            .verify_mode = result.verify_mode,
            .source_size_bytes = result.source_size_bytes,
            .target_size_bytes = result.target_size_bytes,
            .target_wipe_confirmed = result.target_wipe_confirmed};
}

class ConfirmationWizardPage final : public QWizardPage {
public:
    explicit ConfirmationWizardPage(QWidget* parent = nullptr) : QWizardPage(parent) {}

    void setConfirmationBox(QCheckBox* box) {
        m_box = box;
        connect(m_box, &QCheckBox::toggled, this, &QWizardPage::completeChanged);
    }

    // What the wizard must also have before Finish can do anything, such as a target to write to.
    void setRequiredChoice(const QComboBox* choice) { m_required_choice = choice; }

    // The confirmation is asked for only while @p choice is ticked: a run that writes nothing,
    // such as a recovery scan alone, needs none.
    void setConfirmationOnlyWhen(QCheckBox* choice) {
        m_only_when = choice;
        connect(m_only_when, &QCheckBox::toggled, this, &QWizardPage::completeChanged);
    }

    [[nodiscard]] bool isComplete() const override {
        const bool has_choice = m_required_choice == nullptr ||
                                !m_required_choice->currentData().toString().isEmpty();
        const bool writes = m_only_when == nullptr || m_only_when->isChecked();
        const bool confirmed = m_box != nullptr && m_box->isChecked();
        return QWizardPage::isComplete() && (!writes || confirmed) && has_choice;
    }

private:
    QCheckBox* m_box{nullptr};
    QCheckBox* m_only_when{nullptr};
    const QComboBox* m_required_choice{nullptr};
};

/// A wizard page whose Next waits until its one required field says something.
class RequiredFieldWizardPage final : public QWizardPage {
public:
    explicit RequiredFieldWizardPage(QWidget* parent = nullptr) : QWizardPage(parent) {}

    void setRequiredField(const QLineEdit* field) {
        m_field = field;
        connect(m_field, &QLineEdit::textChanged, this, &QWizardPage::completeChanged);
    }

    [[nodiscard]] bool isComplete() const override {
        return QWizardPage::isComplete() && m_field != nullptr &&
               !m_field->text().trimmed().isEmpty();
    }

private:
    const QLineEdit* m_field{nullptr};
};

struct WizardReviewSpec {
    QString operation;
    QString source;
    QString target;
    QString mode;
    QString verify;
    QString sizing;
};

struct DiskCopyWizardConfig {
    QWidget* parent{nullptr};
    QString title;
    QString source_identity;
    const PartitionInventory* inventory{nullptr};
    uint32_t source_disk{0};
    bool os_migration{false};
};

struct DiskCopyWizardWidgets {
    QComboBox* target_disk{nullptr};
    QComboBox* verify_mode{nullptr};
    QCheckBox* target_wipe{nullptr};
    QCheckBox* allow_no_snapshot{nullptr};
    CloneLayoutPreviewWidget* layout_preview{nullptr};
    QLabel* review{nullptr};
};

struct PartitionCopyWizardWidgets {
    QComboBox* target_region{nullptr};
    QLineEdit* target_path{nullptr};
    QComboBox* verify_mode{nullptr};
    QCheckBox* target_wipe{nullptr};
    OperationSizePreviewWidget* size_preview{nullptr};
    QLabel* review{nullptr};
};

struct RecoveryWizardWidgets {
    QComboBox* scan_mode{nullptr};
    QCheckBox* restore_candidate{nullptr};
    QLineEdit* offset_bytes{nullptr};
    QLineEdit* size_bytes{nullptr};
    QLineEdit* type_id{nullptr};
    QLabel* candidate_status{nullptr};
    QCheckBox* acknowledge{nullptr};
    QLabel* review{nullptr};
};

uint64_t parseWizardUInt64(const QLineEdit* edit);

/// What would refuse a typed write-back candidate when it is queued, for the offset, size and type
/// typed. Empty when it would be queued.
using RecoveryCandidateCheck =
    std::function<QStringList(uint64_t offset_bytes, uint64_t size_bytes, const QString& type_id)>;

/// The Candidate Restore page, which goes on only with a candidate the queue would take. Review 3
/// typed a live partition's place (the MSR and E: at 1048576) and the wizard took it to its review
/// as "Apply will create the candidate partition": only Finish, through the queue's check, refused.
class RecoveryCandidatePage final : public QWizardPage {
public:
    RecoveryCandidatePage(QWidget* parent,
                          RecoveryWizardWidgets* widgets,
                          RecoveryCandidateCheck check)
        : QWizardPage(parent), m_widgets(widgets), m_check(std::move(check)) {}

    [[nodiscard]] bool isComplete() const override {
        return QWizardPage::isComplete() && m_blockers.isEmpty();
    }

    void recheck() {
        m_blockers.clear();
        if (m_widgets->restore_candidate->isChecked() && m_check) {
            m_blockers = m_check(parseWizardUInt64(m_widgets->offset_bytes),
                                 parseWizardUInt64(m_widgets->size_bytes),
                                 m_widgets->type_id->text().trimmed());
        }
        // Each reason a sentence of its own: "This candidate cannot be written back: Recovered
        // partition candidate overlaps..." said "candidate" twice and went on in capitals after
        // its colon (review 5, Z23).
        m_widgets->candidate_status->setText(m_blockers.isEmpty()
                                                 ? QString()
                                                 : QObject::tr("It cannot be written back. %1.")
                                                       .arg(m_blockers.join(QStringLiteral(". "))));
        m_widgets->candidate_status->setVisible(!m_blockers.isEmpty());
        Q_EMIT completeChanged();
    }

private:
    RecoveryWizardWidgets* m_widgets;
    RecoveryCandidateCheck m_check;
    QStringList m_blockers;
};

/// The plan a wizard's last page shows, in a scroll area that takes the page's free height. A bare
/// label was held below the height its wrapped text needs once the plan grew a line, and the end
/// of the plan, the "Allow" choice or a "Blocked:" reason, was cut off.
QLabel* addWizardReviewText(QWizardPage* page, QVBoxLayout* layout) {
    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* review = new QLabel(scroll);
    review->setWordWrap(true);
    review->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    review->setAccessibleDescription(QStringLiteral("Wizard review"));
    scroll->setWidget(review);
    layout->addWidget(scroll, 1);
    return review;
}

void addSourcePage(QWizard* wizard,
                   const QString& title,
                   const QString& subtitle,
                   const QString& source_text) {
    auto* page = new QWizardPage(wizard);
    page->setTitle(title);
    page->setSubTitle(subtitle);
    auto* layout = new QVBoxLayout(page);
    auto* source = new QLabel(source_text, page);
    source->setWordWrap(true);
    source->setAccessibleDescription(QStringLiteral("Wizard source target"));
    layout->addWidget(source);
    wizard->addPage(page);
}

const PartitionDiskInfo* findWizardDisk(const PartitionInventory& inventory, uint32_t source_disk) {
    for (const auto& disk : inventory.disks) {
        if (disk.disk_number.value() == source_disk) {
            return &disk;
        }
    }
    return nullptr;
}

uint64_t sourceDiskSize(const PartitionInventory& inventory, uint32_t source_disk) {
    const auto* disk = findWizardDisk(inventory, source_disk);
    return (disk != nullptr) ? disk->size_bytes : 0;
}

uint64_t parseWizardUInt64(const QLineEdit* edit) {
    bool ok = false;
    const uint64_t value = edit->text().trimmed().toULongLong(&ok);
    return ok ? value : 0;
}

QComboBox* addTargetDiskSelector(QFormLayout* form,
                                 QWidget* parent,
                                 const PartitionInventory& inventory,
                                 uint32_t source_disk,
                                 const std::function<bool(const PartitionDiskInfo&)>& can_hold) {
    auto* combo = new QComboBox(parent);
    combo->setAccessibleName(QStringLiteral("Target disk"));
    auto* model = qobject_cast<QStandardItemModel*>(combo->model());
    int first_usable = -1;
    for (const auto& disk : inventory.disks) {
        if (disk.disk_number.value() == source_disk || disk.size_bytes == 0) {
            continue;
        }
        const QString name = QStringLiteral("Disk %1 - %2 - %3")
                                 .arg(disk.disk_number.value())
                                 .arg(disk.model, formatPartitionBytes(disk.size_bytes));
        const int index = combo->count();
        // The safety checks refuse the disk this PC runs from, so offering it only moves the
        // refusal to after Finish. It stays in the list, off, so a person can see why it is not
        // one of the choices rather than wonder where it went.
        if (disk.is_boot || disk.is_system) {
            combo->addItem(name +
                           QStringLiteral(" - this PC runs from it, so it cannot be a target"));
            model->item(index)->setEnabled(false);
            continue;
        }
        combo->addItem(name, rawDiskPath(disk.disk_number.value()));
        combo->setItemData(index,
                           QVariant::fromValue<qulonglong>(disk.size_bytes),
                           kWizardDiskSizeRole);
        // The first disk the copy fits on, or none: starting on one the Review page then calls
        // Blocked had a person read the refusal before they had chosen anything.
        if (first_usable < 0 && can_hold(disk)) {
            first_usable = index;
        }
    }
    combo->setCurrentIndex(first_usable);
    form->addRow(QStringLiteral("Target disk:"), combo);
    return combo;
}

void syncWizardReview(QLabel* review, const WizardReviewSpec& spec) {
    review->setText(
        QStringLiteral("%1\nSource: %2\nTarget: %3\nCopy: %4\nVerify: %5\n%6")
            .arg(spec.operation, spec.source, spec.target, spec.mode, spec.verify, spec.sizing));
}

void addDiskTargetPage(QWizard* wizard,
                       const DiskCopyWizardConfig& config,
                       DiskCopyWizardWidgets* widgets) {
    auto* target_page = new QWizardPage(wizard);
    target_page->setTitle(QStringLiteral("Target Disk"));
    target_page->setSubTitle(QStringLiteral("Choose the disk the copy is written to."));
    auto* target_layout = new QFormLayout(target_page);
    const PartitionDiskInfo* source = findWizardDisk(*config.inventory, config.source_disk);
    const uint64_t source_bytes = sourceDiskSize(*config.inventory, config.source_disk);
    const bool os_migration = config.os_migration;
    widgets->target_disk =
        addTargetDiskSelector(target_layout,
                              target_page,
                              *config.inventory,
                              config.source_disk,
                              [source, source_bytes, os_migration](const PartitionDiskInfo& disk) {
                                  if (os_migration) {
                                      return source != nullptr &&
                                             planOsMigration(*source, disk.size_bytes).canRun();
                                  }
                                  return source_bytes != 0 && disk.size_bytes >= source_bytes;
                              });
    wizard->addPage(target_page);
}

void addDiskOptionsPage(QWizard* wizard,
                        const DiskCopyWizardConfig& config,
                        DiskCopyWizardWidgets* widgets) {
    auto* options_page = new QWizardPage(wizard);
    options_page->setTitle(QStringLiteral("Options"));
    options_page->setSubTitle(QStringLiteral("Choose how the copy is made and checked."));
    auto* options_layout = new QFormLayout(options_page);
    auto* copy_note = new QLabel(
        config.os_migration
            ? QStringLiteral(
                  "Windows keeps running. Each volume is copied from a snapshot taken at the "
                  "start, so nothing that changes after that reaches the target. The target gets "
                  "a new partition table with its own identity, its partition style stays the "
                  "source's, and its Windows partition is made to fit the target.")
            : QStringLiteral(
                  "The disk is copied byte for byte, so the target's partitions keep the source's "
                  "sizes, places and partition style. Any extra space on the target stays "
                  "unallocated."),
        options_page);
    copy_note->setWordWrap(true);
    copy_note->setAccessibleDescription(QStringLiteral("What the copy does"));
    options_layout->addRow(copy_note);
    widgets->verify_mode = new QComboBox(options_page);
    widgets->verify_mode->addItems(
        {QStringLiteral("Sample verification"), QStringLiteral("Full verification")});
    widgets->verify_mode->setAccessibleName(QStringLiteral("Verification mode"));
    options_layout->addRow(QStringLiteral("Verify:"), widgets->verify_mode);
    if (config.os_migration) {
        widgets->allow_no_snapshot =
            new QCheckBox(QStringLiteral("If Windows cannot take a snapshot, copy the running disk "
                                         "anyway. The copy may be inconsistent and may not start."),
                          options_page);
        widgets->allow_no_snapshot->setAccessibleName(
            QStringLiteral("Copy the running disk without a snapshot"));
        options_layout->addRow(widgets->allow_no_snapshot);
    }
    wizard->addPage(options_page);
}

void addDiskReviewPage(QWizard* wizard, DiskCopyWizardWidgets* widgets) {
    auto* review_page = new ConfirmationWizardPage(wizard);
    review_page->setTitle(QStringLiteral("Review"));
    review_page->setSubTitle(QStringLiteral("Check the plan before it is queued."));
    auto* review_layout = new QVBoxLayout(review_page);
    widgets->layout_preview = new CloneLayoutPreviewWidget(review_page);
    review_layout->addWidget(widgets->layout_preview);
    widgets->review = addWizardReviewText(review_page, review_layout);
    widgets->target_wipe = new QCheckBox(
        QStringLiteral("I understand the selected target disk will be overwritten."), review_page);
    nameConfirmationBox(widgets->target_wipe, QStringLiteral("Confirm target disk overwrite"));
    review_layout->addWidget(widgets->target_wipe);
    review_page->setConfirmationBox(widgets->target_wipe);
    // Finish needs a target to act on: with none, it would close having done nothing.
    review_page->setRequiredChoice(widgets->target_disk);
    wizard->addPage(review_page);
}

QString selectedDiskWizardTarget(const DiskCopyWizardWidgets& widgets) {
    return widgets.target_disk->currentData().toString();
}

uint64_t selectedDiskWizardTargetSize(const DiskCopyWizardWidgets& widgets) {
    return widgets.target_disk->currentData(kWizardDiskSizeRole).toULongLong();
}

QString diskWizardSizingText(const DiskCopyWizardConfig& config,
                             const DiskCopyWizardWidgets& widgets) {
    const uint64_t source_size = sourceDiskSize(*config.inventory, config.source_disk);
    const uint64_t target_size = selectedDiskWizardTargetSize(widgets);
    QString text = QStringLiteral("Source size: %1\nTarget size: %2")
                       .arg(formatPartitionBytes(source_size), formatPartitionBytes(target_size));
    if (selectedDiskWizardTarget(widgets).isEmpty()) {
        text += QStringLiteral("\nBlocked: no other disk can be the target.");
    }
    if (target_size != 0 && source_size > target_size) {
        text += QStringLiteral("\nBlocked: target disk is smaller than source disk.");
    }
    return text;
}

QString osMigrationWizardSizingText(const OsMigrationPlan& plan) {
    QString text = QStringLiteral("Source size: %1\nTarget size: %2")
                       .arg(formatPartitionBytes(plan.source_bytes),
                            formatPartitionBytes(plan.target_bytes));
    if (const auto* windows = plan.windowsPartition(); windows != nullptr) {
        text += QStringLiteral("\nWindows partition: %1 now, %2 on the target, %3 in use")
                    .arg(formatPartitionBytes(windows->source_size),
                         formatPartitionBytes(windows->final_size),
                         formatPartitionBytes(plan.windows_used_bytes));
    }
    if (plan.route == OsMigrationRoute::Image) {
        text += QStringLiteral(
            "\nThis target is smaller than the Windows partition, so Windows goes through a "
            "temporary image on the target. Allow extra time, and room for it.");
        text += QStringLiteral("\n") + osMigrationShadowStorageText(plan);
    }
    for (const auto& blocker : plan.blockers) {
        text += QStringLiteral("\nBlocked: %1").arg(blocker);
    }
    return text;
}

/// A raw disk path as the review names it, "Disk 1 (\\.\PhysicalDrive1)": the bar above said
/// "Copy of Disk 1" and the text under it only "\\.\PhysicalDrive1" (review 4, Y20). Any other
/// target (an image file) is named by its path.
QString reviewDiskName(const QString& path) {
    static const QRegularExpression kPhysicalDrive(QStringLiteral(
                                                       R"(^\\\\\.\\PhysicalDrive(\d+)$)"),
                                                   QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch disk = kPhysicalDrive.match(path);
    return disk.hasMatch() ? QObject::tr("Disk %1 (%2)").arg(disk.captured(1), path) : path;
}

void updateDiskWizardReview(const DiskCopyWizardConfig& config,
                            const DiskCopyWizardWidgets& widgets) {
    const auto* source_disk = findWizardDisk(*config.inventory, config.source_disk);
    const uint64_t target_bytes = selectedDiskWizardTargetSize(widgets);
    QString sizing;
    QString mode = QStringLiteral("Byte for byte");
    std::optional<OsMigrationPlan> plan;
    if (config.os_migration && source_disk != nullptr) {
        plan = planOsMigration(*source_disk, target_bytes);
        sizing = osMigrationWizardSizingText(*plan);
        mode = plan->route == OsMigrationRoute::Image
                   ? QStringLiteral("Snapshot, new layout, Windows through a temporary image")
                   : QStringLiteral("Snapshot, new layout, used blocks only");
    } else {
        sizing = diskWizardSizingText(config, widgets);
    }
    widgets.layout_preview->configure(source_disk, target_bytes, std::move(plan));
    syncWizardReview(widgets.review,
                     {.operation = config.title,
                      .source = reviewDiskName(rawDiskPath(config.source_disk)),
                      .target = reviewDiskName(selectedDiskWizardTarget(widgets)),
                      .mode = mode,
                      .verify = widgets.verify_mode->currentText(),
                      .sizing = sizing});
}

void connectDiskWizardReviewSignals(QWizard* wizard,
                                    const DiskCopyWizardConfig& config,
                                    DiskCopyWizardWidgets* widgets) {
    const auto update_review = [config, widgets]() {
        updateDiskWizardReview(config, *widgets);
    };
    QObject::connect(widgets->target_disk,
                     qOverload<int>(&QComboBox::currentIndexChanged),
                     wizard,
                     update_review);
    QObject::connect(widgets->verify_mode, &QComboBox::currentTextChanged, wizard, update_review);
    update_review();
}

PartitionWizardResult diskCopyWizardResult(const DiskCopyWizardConfig& config,
                                           const DiskCopyWizardWidgets& widgets) {
    PartitionWizardResult result;
    result.target_path = selectedDiskWizardTarget(widgets);
    result.verify_mode = widgets.verify_mode->currentText();
    result.source_size_bytes = sourceDiskSize(*config.inventory, config.source_disk);
    result.target_size_bytes = selectedDiskWizardTargetSize(widgets);
    result.target_wipe_confirmed = widgets.target_wipe->isChecked();
    result.allow_no_snapshot = widgets.allow_no_snapshot != nullptr &&
                               widgets.allow_no_snapshot->isChecked();
    return result;
}

std::optional<PartitionWizardResult> runDiskCopyWizard(const DiskCopyWizardConfig& config) {
    QWizard wizard(config.parent);
    useAppWizardStyle(&wizard);
    wizard.setWindowTitle(config.title);
    wizard.setAccessibleName(config.title);
    addSourcePage(&wizard,
                  QStringLiteral("Source"),
                  QStringLiteral("What the wizard copies from."),
                  config.source_identity);

    DiskCopyWizardWidgets widgets;
    addDiskTargetPage(&wizard, config, &widgets);
    addDiskOptionsPage(&wizard, config, &widgets);
    addDiskReviewPage(&wizard, &widgets);
    connectDiskWizardReviewSignals(&wizard, config, &widgets);

    if (wizard.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    const PartitionWizardResult result = diskCopyWizardResult(config, widgets);
    return result.target_path.isEmpty() ? std::nullopt : std::make_optional(result);
}

bool partitionRegionSelected(const PartitionCopyWizardWidgets& widgets) {
    return widgets.target_region != nullptr && widgets.target_region->currentIndex() > 0;
}

uint32_t selectedPartitionRegionDisk(const PartitionCopyWizardWidgets& widgets) {
    return static_cast<uint32_t>(
        widgets.target_region->currentData(kWizardRegionDiskRole).toULongLong());
}

uint64_t selectedPartitionRegionOffset(const PartitionCopyWizardWidgets& widgets) {
    return widgets.target_region->currentData(kWizardRegionOffsetRole).toULongLong();
}

uint64_t selectedPartitionRegionSize(const PartitionCopyWizardWidgets& widgets) {
    return partitionRegionSelected(widgets)
               ? widgets.target_region->currentData(kWizardRegionSizeRole).toULongLong()
               : 0;
}

void addPartitionRegionChoice(QComboBox* combo, const UnallocatedRegion& region) {
    combo->addItem(QStringLiteral("Disk %1 unallocated - %2 at %3")
                       .arg(region.disk_number.value())
                       .arg(formatPartitionBytes(region.size_bytes),
                            formatPartitionBytes(region.offset_bytes)));
    const int index = combo->count() - 1;
    combo->setItemData(index,
                       QVariant::fromValue<qulonglong>(region.disk_number.value()),
                       kWizardRegionDiskRole);
    combo->setItemData(index,
                       QVariant::fromValue<qulonglong>(region.offset_bytes),
                       kWizardRegionOffsetRole);
    combo->setItemData(index,
                       QVariant::fromValue<qulonglong>(region.size_bytes),
                       kWizardRegionSizeRole);
}

void addPartitionTargetPage(QWizard* wizard,
                            const PartitionInventory& inventory,
                            PartitionCopyWizardWidgets* widgets) {
    auto* target_page = new RequiredFieldWizardPage(wizard);
    target_page->setTitle(QStringLiteral("Target"));
    target_page->setSubTitle(QStringLiteral("Choose where the partition is copied to."));
    auto* target_layout = new QFormLayout(target_page);
    widgets->target_region = new QComboBox(target_page);
    widgets->target_region->setAccessibleName(QStringLiteral("Target unallocated region"));
    widgets->target_region->addItem(QStringLiteral("Image or custom volume/device path"));
    for (const auto& disk : inventory.disks) {
        for (const auto& region : disk.unallocated_regions) {
            addPartitionRegionChoice(widgets->target_region, region);
        }
    }
    widgets->target_path = new QLineEdit(target_page);
    widgets->target_path->setAccessibleName(QStringLiteral("Target image or volume path"));
    widgets->target_path->setPlaceholderText(QStringLiteral("An image file, a volume or a disk"));
    // With no path the wizard ran to its end and queued nothing, without a word.
    target_page->setRequiredField(widgets->target_path);
    widgets->size_preview = new OperationSizePreviewWidget(target_page);
    target_layout->addRow(QStringLiteral("Target region:"), widgets->target_region);
    target_layout->addRow(QStringLiteral("Target path:"), widgets->target_path);
    target_layout->addRow(QString(), widgets->size_preview);
    wizard->addPage(target_page);
}

void addPartitionCopyOptionsPage(QWizard* wizard, PartitionCopyWizardWidgets* widgets) {
    auto* options_page = new QWizardPage(wizard);
    options_page->setTitle(QStringLiteral("Options"));
    options_page->setSubTitle(QStringLiteral("Choose how the copy is checked."));
    auto* options_layout = new QFormLayout(options_page);
    widgets->verify_mode = new QComboBox(options_page);
    widgets->verify_mode->addItems(
        {QStringLiteral("Sample verification"), QStringLiteral("Full verification")});
    widgets->verify_mode->setAccessibleName(QStringLiteral("Verification mode"));
    options_layout->addRow(QStringLiteral("Verify:"), widgets->verify_mode);
    wizard->addPage(options_page);
}

void addPartitionCopyReviewPage(QWizard* wizard, PartitionCopyWizardWidgets* widgets) {
    auto* review_page = new ConfirmationWizardPage(wizard);
    review_page->setTitle(QStringLiteral("Review"));
    review_page->setSubTitle(QStringLiteral("Check the plan before it is queued."));
    auto* review_layout = new QVBoxLayout(review_page);
    widgets->review = addWizardReviewText(review_page, review_layout);
    widgets->target_wipe = new QCheckBox(
        QStringLiteral("I understand the selected target path or region will be overwritten."),
        review_page);
    nameConfirmationBox(widgets->target_wipe,
                        QStringLiteral("Confirm partition clone target overwrite"));
    review_layout->addWidget(widgets->target_wipe);
    review_page->setConfirmationBox(widgets->target_wipe);
    wizard->addPage(review_page);
}

QString canonicalPartitionCopyTarget(const QString& target_path) {
    const QString target = target_path.trimmed();
    return isWindowsRawDevicePath(target) ? canonicalRawDevicePath(target) : target;
}

QString selectedPartitionCopyTargetPath(const PartitionCopyWizardWidgets& widgets) {
    if (partitionRegionSelected(widgets)) {
        return rawDiskPath(selectedPartitionRegionDisk(widgets));
    }
    return canonicalPartitionCopyTarget(widgets.target_path->text());
}

bool partitionCopyTargetsRawDevice(const PartitionCopyWizardWidgets& widgets) {
    return isWindowsRawDevicePath(selectedPartitionCopyTargetPath(widgets));
}

void syncPartitionCopyTargetPath(const PartitionCopyWizardWidgets& widgets) {
    if (partitionRegionSelected(widgets)) {
        widgets.target_path->setText(rawDiskPath(selectedPartitionRegionDisk(widgets)));
        widgets.target_path->setReadOnly(true);
        return;
    }
    widgets.target_path->setReadOnly(false);
}

QString partitionCopyTargetSizeText(uint64_t target_size) {
    // A target with no size of its own (a raw device or an image file) takes the source's:
    // "custom/unknown" said nothing a technician could use (review 4, Y20).
    return target_size == 0 ? QObject::tr("as large as the source")
                            : formatPartitionBytes(target_size);
}

QString partitionCopySizingText(const PartitionCopyWizardWidgets& widgets, uint64_t source_size) {
    const uint64_t target_size = selectedPartitionRegionSize(widgets);
    QString text = QStringLiteral("Source size: %1\nTarget size: %2")
                       .arg(formatPartitionBytes(source_size),
                            partitionCopyTargetSizeText(target_size));
    if (partitionRegionSelected(widgets)) {
        text += QStringLiteral("\nTarget offset: %1")
                    .arg(formatPartitionBytes(selectedPartitionRegionOffset(widgets)));
    }
    if (target_size != 0 && source_size > target_size) {
        text += QStringLiteral("\nBlocked: target region is smaller than source partition.");
    }
    if (partitionCopyTargetsRawDevice(widgets)) {
        text += QStringLiteral(
            "\nRaw device and target-region writes require target identity review and "
            "overwrite confirmation.");
    }
    return text;
}

void updatePartitionCopyPreview(const QString& source_path,
                                uint64_t source_size,
                                const PartitionCopyWizardWidgets& widgets) {
    syncPartitionCopyTargetPath(widgets);
    const uint64_t target_size = selectedPartitionRegionSize(widgets);
    const uint64_t scale_bytes = std::max(source_size, target_size);
    const QColor target_color = target_size != 0 && source_size > target_size
                                    ? QColor(QString::fromLatin1(ui::kColorError))
                                    : QColor(QString::fromLatin1(ui::kColorSuccess));
    widgets.size_preview->setRows({{.label = QObject::tr("Source"),
                                    .total_bytes = scale_bytes,
                                    .filled_bytes = source_size,
                                    .fill_color = QColor(QString::fromLatin1(ui::kColorPrimary)),
                                    .text = formatPartitionBytes(source_size)},
                                   {.label = QObject::tr("Target"),
                                    .total_bytes = scale_bytes,
                                    .filled_bytes = target_size,
                                    .fill_color = target_color,
                                    .text = partitionCopyTargetSizeText(target_size)}});
    syncWizardReview(widgets.review,
                     {.operation = QStringLiteral("Copy Partition Wizard"),
                      .source = source_path,
                      .target = selectedPartitionCopyTargetPath(widgets),
                      .mode = QStringLiteral("Partition copy"),
                      .verify = widgets.verify_mode->currentText(),
                      .sizing = partitionCopySizingText(widgets, source_size)});
}

void connectPartitionCopyWizardSignals(QWizard* wizard,
                                       const QString& source_path,
                                       uint64_t source_size,
                                       PartitionCopyWizardWidgets* widgets) {
    const auto update_review = [source_path, source_size, widgets]() {
        updatePartitionCopyPreview(source_path, source_size, *widgets);
    };
    QObject::connect(widgets->target_region,
                     qOverload<int>(&QComboBox::currentIndexChanged),
                     wizard,
                     update_review);
    QObject::connect(widgets->target_path, &QLineEdit::textChanged, wizard, update_review);
    QObject::connect(widgets->verify_mode, &QComboBox::currentTextChanged, wizard, update_review);
    update_review();
}

PartitionWizardResult partitionCopyWizardResult(const PartitionCopyWizardWidgets& widgets,
                                                uint64_t source_size) {
    PartitionWizardResult result;
    result.target_path = selectedPartitionCopyTargetPath(widgets);
    result.verify_mode = widgets.verify_mode->currentText();
    result.source_size_bytes = source_size;
    result.target_size_bytes = selectedPartitionRegionSize(widgets);
    result.target_wipe_confirmed = widgets.target_wipe->isChecked();
    result.target_region_selected = partitionRegionSelected(widgets);
    if (result.target_region_selected) {
        result.target_disk_number = selectedPartitionRegionDisk(widgets);
        result.target_offset_bytes = selectedPartitionRegionOffset(widgets);
    }
    return result;
}

std::optional<PartitionWizardResult> runPartitionCopyWizard(QWidget* parent,
                                                            const QString& source_identity,
                                                            const QString& source_path,
                                                            const PartitionInventory& inventory,
                                                            uint64_t source_size) {
    QWizard wizard(parent);
    useAppWizardStyle(&wizard);
    wizard.setWindowTitle(QStringLiteral("Copy Partition Wizard"));
    wizard.setAccessibleName(QStringLiteral("Copy Partition Wizard"));
    addSourcePage(&wizard,
                  QStringLiteral("Source Partition"),
                  QStringLiteral("What the wizard copies from."),
                  source_identity);

    PartitionCopyWizardWidgets widgets;
    addPartitionTargetPage(&wizard, inventory, &widgets);
    addPartitionCopyOptionsPage(&wizard, &widgets);
    addPartitionCopyReviewPage(&wizard, &widgets);
    connectPartitionCopyWizardSignals(&wizard, source_path, source_size, &widgets);

    if (wizard.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    const PartitionWizardResult result = partitionCopyWizardResult(widgets, source_size);
    return result.target_path.isEmpty() ? std::nullopt : std::make_optional(result);
}

void addRecoveryScanPage(QWizard* wizard, RecoveryWizardWidgets* widgets) {
    auto* scan_page = new QWizardPage(wizard);
    scan_page->setTitle(QStringLiteral("Scan Mode"));
    scan_page->setSubTitle(
        QStringLiteral("Choose how deeply the disk is searched for lost partitions."));
    auto* scan_layout = new QFormLayout(scan_page);
    widgets->scan_mode = new QComboBox(scan_page);
    widgets->scan_mode->addItems({QStringLiteral("Quick"), QStringLiteral("Full")});
    widgets->scan_mode->setAccessibleName(QStringLiteral("Partition recovery scan mode"));
    scan_layout->addRow(QStringLiteral("Mode:"), widgets->scan_mode);
    wizard->addPage(scan_page);
}

void addRecoveryCandidatePage(QWizard* wizard,
                              RecoveryWizardWidgets* widgets,
                              RecoveryCandidateCheck check) {
    auto* page = new RecoveryCandidatePage(wizard, widgets, std::move(check));
    page->setTitle(QStringLiteral("Candidate Restore"));
    page->setSubTitle(QStringLiteral("Choose a found partition to write back, if any."));
    auto* layout = new QFormLayout(page);
    widgets->restore_candidate =
        new QCheckBox(QStringLiteral("Queue recovered partition write-back candidate"), page);
    widgets->restore_candidate->setAccessibleName(
        QStringLiteral("Queue recovered partition write-back candidate"));
    widgets->offset_bytes = new QLineEdit(page);
    widgets->offset_bytes->setAccessibleName(QStringLiteral("Recovered partition offset in bytes"));
    widgets->size_bytes = new QLineEdit(page);
    widgets->size_bytes->setAccessibleName(QStringLiteral("Recovered partition size in bytes"));
    widgets->type_id = new QLineEdit(page);
    widgets->type_id->setAccessibleName(QStringLiteral("Recovered partition type ID"));
    layout->addRow(QString(), widgets->restore_candidate);
    layout->addRow(QStringLiteral("Offset bytes:"), widgets->offset_bytes);
    layout->addRow(QStringLiteral("Size bytes:"), widgets->size_bytes);
    layout->addRow(QStringLiteral("Type ID:"), widgets->type_id);
    widgets->candidate_status = new QLabel(page);
    widgets->candidate_status->setWordWrap(true);
    widgets->candidate_status->setAccessibleName(
        QStringLiteral("Recovered partition candidate status"));
    widgets->candidate_status->setStyleSheet(ui::textColorStyle(ui::kColorError));
    widgets->candidate_status->hide();
    layout->addRow(QString(), widgets->candidate_status);
    for (QLineEdit* field : {widgets->offset_bytes, widgets->size_bytes, widgets->type_id}) {
        QObject::connect(field, &QLineEdit::textChanged, page, [page]() { page->recheck(); });
    }
    QObject::connect(widgets->restore_candidate, &QCheckBox::toggled, page, [page]() {
        page->recheck();
    });
    wizard->addPage(page);
}

void updateRecoveryWizardReview(const RecoveryWizardWidgets& widgets) {
    QString text = QStringLiteral("Scan selected disk for lost partition boot sectors.\nMode: %1")
                       .arg(widgets.scan_mode->currentText());
    if (widgets.restore_candidate->isChecked()) {
        text += QStringLiteral(
                    "\nWrite-back candidate: offset %1, size %2, type %3\nApply will create "
                    "the candidate partition after overlap and disk-bound checks.")
                    .arg(widgets.offset_bytes->text(),
                         widgets.size_bytes->text(),
                         widgets.type_id->text());
    }
    widgets.review->setText(text);
}

void addRecoveryReviewPage(QWizard* wizard, RecoveryWizardWidgets* widgets) {
    // Beside Finish, as in the migrate and copy wizards. On the page before it, the write-back
    // could be finished with its "I understand" box left unticked.
    auto* review_page = new ConfirmationWizardPage(wizard);
    review_page->setTitle(QStringLiteral("Review"));
    review_page->setSubTitle(QStringLiteral("Check the plan before it is queued."));
    auto* review_layout = new QVBoxLayout(review_page);
    widgets->review = addWizardReviewText(review_page, review_layout);
    widgets->acknowledge = new QCheckBox(
        QStringLiteral(
            "I understand the recovered partition candidate will be written to the selected disk."),
        review_page);
    nameConfirmationBox(widgets->acknowledge,
                        QStringLiteral("Acknowledge recovered partition write-back"));
    review_layout->addWidget(widgets->acknowledge);
    review_page->setConfirmationBox(widgets->acknowledge);
    // A scan alone writes nothing, so it needs no acknowledgment, and the box is not shown.
    review_page->setConfirmationOnlyWhen(widgets->restore_candidate);
    widgets->acknowledge->setVisible(widgets->restore_candidate->isChecked());
    QObject::connect(widgets->restore_candidate,
                     &QCheckBox::toggled,
                     widgets->acknowledge,
                     &QWidget::setVisible);
    wizard->addPage(review_page);
}

void connectRecoveryWizardSignals(QWizard* wizard, RecoveryWizardWidgets* widgets) {
    const auto update_review = [widgets]() {
        updateRecoveryWizardReview(*widgets);
    };
    QObject::connect(widgets->scan_mode, &QComboBox::currentTextChanged, wizard, update_review);
    QObject::connect(widgets->restore_candidate, &QCheckBox::toggled, wizard, update_review);
    QObject::connect(widgets->offset_bytes, &QLineEdit::textChanged, wizard, update_review);
    QObject::connect(widgets->size_bytes, &QLineEdit::textChanged, wizard, update_review);
    QObject::connect(widgets->type_id, &QLineEdit::textChanged, wizard, update_review);
    update_review();
}

PartitionWizardResult recoveryWizardResult(const RecoveryWizardWidgets& widgets) {
    PartitionWizardResult result;
    result.scan_mode = widgets.scan_mode->currentText();
    result.recovery_restore_requested = widgets.restore_candidate->isChecked();
    result.recovery_offset_bytes = parseWizardUInt64(widgets.offset_bytes);
    result.recovery_size_bytes = parseWizardUInt64(widgets.size_bytes);
    result.recovery_type_id = widgets.type_id->text().trimmed();
    result.recovery_restore_acknowledged = widgets.acknowledge->isChecked();
    return result;
}

std::optional<PartitionWizardResult> runRecoveryWizard(QWidget* parent,
                                                       const QString& source_identity,
                                                       RecoveryCandidateCheck check) {
    QWizard wizard(parent);
    useAppWizardStyle(&wizard);
    wizard.setWindowTitle(QStringLiteral("Partition Recovery Wizard"));
    wizard.setAccessibleName(QStringLiteral("Partition Recovery Wizard"));
    addSourcePage(&wizard,
                  QStringLiteral("Source Disk"),
                  QStringLiteral("The disk searched for lost partitions."),
                  source_identity);
    RecoveryWizardWidgets widgets;
    addRecoveryScanPage(&wizard, &widgets);
    addRecoveryCandidatePage(&wizard, &widgets, std::move(check));
    addRecoveryReviewPage(&wizard, &widgets);
    connectRecoveryWizardSignals(&wizard, &widgets);
    if (wizard.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return recoveryWizardResult(widgets);
}

}  // namespace

PartitionManagerPanel::PartitionManagerPanel(QWidget* parent)
    : QWidget(parent), m_controller(std::make_unique<PartitionManagerController>(this)) {
    setupUi();
    connectController();
    updateRefreshButtonState();
    updateActionState();
    // Closing the app mid-apply asks first and cancels through the controller. A step Windows is
    // carrying out on its own goes on after the app closes, and the close prompt says so rather
    // than promising to stop it.
    RunningOperations::add(
        this,
        tr("Partition changes"),
        [this]() {
            const PartitionManagerState state = m_controller->state();
            return state == PartitionManagerState::PreflightRunning ||
                   state == PartitionManagerState::AwaitingElevation ||
                   state == PartitionManagerState::Applying ||
                   state == PartitionManagerState::Verifying;
        },
        [this]() { m_controller->cancelForExit(); },
        [this]() {
            const auto& phase = m_controller->windowsPhase();
            return phase ? windowsContinuedExitNote(*phase) : QString();
        });
}

#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
QVector<QPair<int, int>> partitionSegmentSpansForTest(const QVector<uint64_t>& sizes, int width) {
    return segmentSpans(sizes, width, QVector<int>(sizes.size(), kMinimumSegmentPixels));
}

QStringList partitionCopyTargetLabelsForTest(const PartitionDiskInfo& source,
                                             uint64_t target_bytes,
                                             int bar_width) {
    CloneLayoutPreviewWidget preview;
    preview.configure(&source, target_bytes);
    const QFontMetrics metrics(preview.font());
    return CloneLayoutPreviewWidget::shownLabels(
        metrics, preview.targetSegmentsFor(metrics, bar_width), target_bytes, bar_width);
}

QImage partitionCopyPreviewForTest(const PartitionDiskInfo& source,
                                   uint64_t target_bytes,
                                   int width,
                                   QRect* source_bar,
                                   QRect* target_bar) {
    CloneLayoutPreviewWidget preview;
    preview.configure(&source, target_bytes);
    preview.resize(width, preview.minimumHeight());
    const int row_width = width - (ui::kMarginSmall * 2);
    const QRect source_row(ui::kMarginSmall, ui::kMarginSmall, row_width, kClonePreviewRowHeight);
    *source_bar = CloneLayoutPreviewWidget::barRect(source_row);
    *target_bar = CloneLayoutPreviewWidget::barRect(QRect(source_row.left(),
                                                          source_row.bottom() + ui::kSpacingMedium,
                                                          source_row.width(),
                                                          kClonePreviewRowHeight));
    return preview.grab().toImage();
}

QRect partitionCopySourceBarForTest(int preview_width) {
    const int row_width = preview_width - (ui::kMarginSmall * 2);
    return CloneLayoutPreviewWidget::barRect(
        QRect(ui::kMarginSmall, ui::kMarginSmall, row_width, kClonePreviewRowHeight));
}

QString partitionCopyTargetSizeTextForTest(uint64_t target_size) {
    return partitionCopyTargetSizeText(target_size);
}

bool partitionSpaceAnalyzerTypeColumnHiddenForTest(const QStringList& types) {
    SpaceAnalyzerResult result;
    for (const QString& type : types) {
        result.entries.append({.name = type, .type = type, .path = type, .bytes = 1});
        result.total_bytes += 1;
    }
    QTableWidget table(0, SpaceAnalyzerColCount);
    populateSpaceAnalyzerTable(&table, result);
    return table.isColumnHidden(SpaceAnalyzerColType);
}

QStringList partitionSpaceAnalyzerTableOrderForTest(const QVector<QPair<QString, uint64_t>>& rows) {
    SpaceAnalyzerResult result;
    for (const auto& [name, bytes] : rows) {
        result.entries.append({.name = name, .type = QString(), .path = name, .bytes = bytes});
        result.total_bytes += bytes;
    }
    QTableWidget table(0, SpaceAnalyzerColCount);
    populateSpaceAnalyzerTable(&table, result);
    QStringList order;
    for (int row = 0; row < table.rowCount(); ++row) {
        order.append(table.item(row, SpaceAnalyzerColName)->text());
    }
    return order;
}

QJsonObject partitionManagerAnalyzeSpaceForTest(const QString& root_path) {
    const auto result = analyzeVolumeSpace(root_path, std::make_shared<std::atomic_bool>(false));
    QJsonArray viewNames;
    for (const auto& name : spaceAnalyzerViewNames()) {
        viewNames.append(name);
    }
    QJsonArray contextActions;
    for (const auto& action : spaceAnalyzerContextActionNames()) {
        contextActions.append(action);
    }
    QJsonArray fileTypes;
    for (const auto& entry : result.file_types) {
        QJsonObject row;
        row.insert(QStringLiteral("name"), entry.name);
        row.insert(QStringLiteral("bytes"), QString::number(entry.bytes));
        row.insert(QStringLiteral("count"), entry.path);
        fileTypes.append(row);
    }
    return QJsonObject{
        {QStringLiteral("root_missing"), result.root_missing},
        {QStringLiteral("top_level_count"), result.entries.size()},
        {QStringLiteral("largest_file_count"), result.largest_files.size()},
        {QStringLiteral("file_type_count"), result.file_types.size()},
        {QStringLiteral("total_bytes"), QString::number(result.total_bytes)},
        {QStringLiteral("scanned_entries"), result.scanned_entries},
        {QStringLiteral("view_names"), viewNames},
        {QStringLiteral("context_actions"), contextActions},
        {QStringLiteral("file_types"), fileTypes},
    };
}

QVector<uint64_t> partitionQuickSizesForOptionsForTest(const QJsonObject& options,
                                                       uint64_t usable_bytes) {
    return quickPartitionSizesFromOptions(options, usable_bytes);
}

bool partitionQuickSizesAreValidForTest(const QVector<uint64_t>& sizes, uint64_t usable_bytes) {
    return quickPartitionSizesAreValid(sizes, usable_bytes);
}

QJsonArray partitionApplyPreviewSegmentsForTest(const PartitionDiskInfo& disk,
                                                QVector<PartitionOperation> operations) {
    ApplyLayoutDiffWidget widget;
    PartitionInventory inventory;
    inventory.disks.append(disk);
    widget.configure(std::move(inventory), std::move(operations));
    return widget.queuedSegmentsForTest(disk);
}

QJsonArray partitionConsumeFreeSpanForTest(uint64_t segment_offset,
                                           uint64_t segment_bytes,
                                           uint64_t consume_offset,
                                           uint64_t consume_bytes) {
    ApplyLayoutDiffWidget widget;
    return widget.consumedFreeSpanForTest(
        segment_offset, segment_bytes, consume_offset, consume_bytes);
}

uint64_t partitionScaledBytesForTest(uint64_t bytes, uint64_t multiplier, uint64_t divisor) {
    return saturatingMultiplyDivide(bytes, multiplier, divisor);
}

int partitionUsedPercentForTest(uint64_t used_bytes, uint64_t total_bytes) {
    return usedPercentForBytes(used_bytes, total_bytes);
}

std::optional<PartitionOperationType> partitionApfsMutationTypeForTest(const QString& mode) {
    return apfsMutationTypeForMode(mode);
}

QString partitionCanonicalCloneTargetForTest(const QString& target_path) {
    return canonicalPartitionCopyTarget(target_path);
}

QString partitionStorageIdentityForTest(const QString& value) {
    return normalizedStorageIdentity(value);
}

void setPartitionStorageDeviceFixturesForTest(QJsonObject fixtures) {
    g_partition_storage_device_fixtures = std::move(fixtures);
}

QJsonObject partitionClusterBackupAvailabilityForTest(const QString& backup,
                                                      const PartitionVolumeInfo& volume) {
    const auto availability = clusterBackupAvailability(backup, volume);
    return {{QStringLiteral("enabled"), availability.enabled},
            {QStringLiteral("reason"), availability.reason}};
}

QJsonObject partitionDestructiveBackupAvailabilityForTest(
    const QString& backup, const QVector<PartitionVolumeInfo>& protected_volumes) {
    QVector<const PartitionVolumeInfo*> protected_volume_ptrs;
    protected_volume_ptrs.reserve(protected_volumes.size());
    for (const auto& volume : protected_volumes) {
        protected_volume_ptrs.append(&volume);
    }
    const auto availability = destructiveBackupAvailability(backup, protected_volume_ptrs);
    return {{QStringLiteral("enabled"), availability.enabled},
            {QStringLiteral("reason"), availability.reason}};
}

std::optional<bool> partitionImageSourceOnTargetDiskForTest(const PartitionInventory& inventory,
                                                            const QString& source_path,
                                                            const QString& storage_device,
                                                            const QString& storage_root,
                                                            uint32_t target_disk_number) {
    return imageSourceOnDisk(
        inventory, source_path, storage_device, storage_root, target_disk_number);
}

void PartitionManagerPanel::setTestInventoryForReview(const PartitionInventory& inventory) {
    m_controller->setTestInventory(inventory);
}

void PartitionManagerPanel::queueTestOperationForReview(PartitionOperationType type,
                                                        const PartitionTarget& target) {
    m_controller->queueOperation(type, target);
}

void PartitionManagerPanel::queueTestOperationForReview(PartitionOperationType type,
                                                        const PartitionTarget& target,
                                                        const QString& expected_layout_hash) {
    queueOperation(type, target, expected_layout_hash);
}

QVector<PartitionOperation> PartitionManagerPanel::testQueuedOperationsForReview() const {
    return m_controller->queue().operations();
}

bool PartitionManagerPanel::queueQuickPartitionOperationsForTest(
    const PartitionDiskInfo& disk,
    const QJsonObject& options,
    const QString& expected_layout_hash) {
    return queueQuickPartitionOperations(disk, options, expected_layout_hash);
}

bool PartitionManagerPanel::showApplyReviewDialogForTest() {
    return showApplyReviewDialog().has_value();
}

void PartitionManagerPanel::setTestApplyStateForReview(PartitionManagerState state) {
    m_controller->setTestState(state);
}

void PartitionManagerPanel::setTestApplyExecutorForReview(
    PartitionManagerController::ApplyExecutor executor) {
    m_controller->setApplyExecutorForTesting(std::move(executor));
}

void PartitionManagerPanel::reportTestWindowsPhaseForReview(
    const std::optional<WindowsContinuedPhase>& phase) {
    m_controller->reportWindowsPhaseForTesting(phase);
}

void PartitionManagerPanel::runTestReadOnlyFileSystemCheckForReview(
    PartitionManagerController::FileSystemCheckRunner runner,
    const QString& file_system,
    const QString& target_path) {
    m_controller->setFileSystemCheckRunnerForTesting(std::move(runner));
    m_controller->runReadOnlyFileSystemCheck(file_system, target_path);
}

void PartitionManagerPanel::setTestInventoryScannerWithProgressForReview(
    PartitionManagerController::InventoryScannerWithProgress scanner) {
    m_controller->setInventoryScannerWithProgressForTesting(std::move(scanner));
}

void PartitionManagerPanel::setTestElevatedInventoryScannerForReview(
    PartitionManagerController::InventoryScanner scanner) {
    m_controller->setApplyInventoryScannerForTesting(std::move(scanner));
}
#endif

void PartitionManagerPanel::setupUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    root->setSpacing(ui::kSpacingNone);
    createRibbon(root);

    auto* body = new QWidget(this);
    body->setObjectName(QStringLiteral("partitionManagerBody"));
    auto* body_layout = new QHBoxLayout(body);
    body_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    body_layout->setSpacing(ui::kSpacingNone);
    body_layout->addWidget(createActionsPane(), 0);
    body_layout->addWidget(createWorkspace(body), 1);
    root->addWidget(body, 1);
    m_log_toggle = new LogToggleSwitch(tr("Log"), this);
    addLogFooter(root, m_log_toggle);
    publishLegend();
}

void PartitionManagerPanel::createRibbon(QVBoxLayout* root) {
    // No frame of Qt's own: on Windows 10 it is drawn near-black.
    auto* ribbon = new QFrame(this);
    applyWindowFill(ribbon, lightenedPaletteColor(QPalette::Window));
    auto* layout = new QHBoxLayout(ribbon);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginTight, ui::kMarginSmall, ui::kMarginTight);
    layout->setSpacing(ui::kSpacingSmall);

    m_apply_button =
        createRibbonButton(ribbon, tr("Apply"), kIconApply, tr("Apply pending operations"));
    m_cancel_button =
        createRibbonButton(ribbon, tr("Cancel"), kIconCancelRun, tr("Cancel running operation"));
    m_discard_button =
        createRibbonButton(ribbon, tr("Discard"), kIconDiscard, tr("Discard pending operations"));
    m_undo_button =
        createRibbonButton(ribbon, tr("Undo"), kIconUndo, tr("Undo last queued operation"));
    m_redo_button =
        createRibbonButton(ribbon, tr("Redo"), kIconRedo, tr("Redo last undone operation"));
    m_refresh_button =
        createRibbonButton(ribbon, tr("Scan Disks"), kIconRefresh, tr("Scan disk inventory"));
    // Its drawing is all one dark blue, #1565C0, which all but vanished on the ribbon's blue
    // button: 1.04:1 on the dark theme's gradient (round S, N2). Drawn as its caption is, in
    // white, as the theme's other toned buttons draw their icons (ButtonIconEngine).
    m_refresh_button->setIcon(sak::buttonIcon(kIconRefresh));
    m_dry_run_button =
        createRibbonButton(ribbon, tr("Dry Run"), kIconDryRun, tr("Preview scripts only"));

    for (auto* button :
         {m_apply_button, m_cancel_button, m_discard_button, m_undo_button, m_redo_button}) {
        layout->addWidget(button);
    }
    layout->addWidget(ui::makeSeparatorLine(ribbon, Qt::Vertical));
    layout->addWidget(m_refresh_button);
    layout->addWidget(m_dry_run_button);
    layout->addStretch();

    root->addWidget(ribbon);
}

QWidget* PartitionManagerPanel::createActionsPane() {
    auto* pane = new QFrame(this);
    pane->setObjectName(QStringLiteral("partitionActionsPane"));
    pane->setFixedWidth(kActionsPaneWidth);
    pane->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    applyWindowFill(pane, QApplication::palette().color(QPalette::AlternateBase));
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall);
    layout->setSpacing(ui::kSpacingSmall);

    addActionsPaneTitle(layout, pane);
    addActionSpecSection(layout, pane, tr("Wizards"), wizardActionSpecs());
    addActionSpecSection(
        layout, pane, tr("Partition Operations"), partitionOperationActionSpecs(), true);
    addPendingOperationsSection(layout, pane);
    return pane;
}

void PartitionManagerPanel::addActionsPaneTitle(QVBoxLayout* layout, QWidget* pane) {
    auto* title = new QLabel(tr("Actions and Wizards"), pane);
    auto title_font = title->font();
    title_font.setBold(true);
    title->setFont(title_font);
    layout->addWidget(title);
}

QToolButton* PartitionManagerPanel::createConfiguredActionLink(QWidget* parent,
                                                               const ActionLinkSpec& spec) {
    auto* button = createActionLink(parent, spec.text, spec.icon_path, spec.tooltip);
    if (spec.slot != nullptr) {
        // Queued: Qt's accessibility press on a tool button calls click() inside the UI Automation
        // call, and a modal dialog opened there holds that call and every later one until it
        // closes, so a screen reader could not read the dialog it had just opened.
        connect(button, &QToolButton::clicked, this, spec.slot, Qt::QueuedConnection);
    }
    button->setProperty(kActionTargetKindsProperty, spec.options.target_kinds);
    // Each option the action has is a property its button carries, read back when the selection
    // changes.
    const std::pair<bool, const char*> flags[] = {
        {spec.options.requires_drive_letter, kActionRequiresDriveLetterProperty},
        {spec.options.requires_dynamic_disk, kActionRequiresDynamicDiskProperty},
        {spec.options.windows_native_filesystem, kActionWindowsNativeFilesystemProperty},
        {spec.options.resize_filesystem, kActionResizeFilesystemProperty},
        {spec.options.inspect_non_native_filesystem, kInspectNonNativeFilesystemActionProperty},
        {spec.options.browse_non_native_filesystem, kBrowseNonNativeFilesystemActionProperty},
        {spec.options.check_non_native_filesystem, kNonNativeFilesystemActionProperty},
        {spec.options.apfs_container_action, kApfsContainerActionProperty},
        {spec.options.change_label, kChangeLabelActionProperty}};
    for (const auto& [enabled, property] : flags) {
        if (enabled) {
            button->setProperty(property, true);
        }
    }
    m_target_buttons.append(button);
    return button;
}

void PartitionManagerPanel::addActionSpecSection(QVBoxLayout* layout,
                                                 QWidget* pane,
                                                 const QString& title,
                                                 const QVector<ActionLinkSpec>& specs,
                                                 bool scroll_buttons) {
    QVector<QToolButton*> buttons;
    buttons.reserve(specs.size());
    for (const auto& spec : specs) {
        buttons.append(createConfiguredActionLink(pane, spec));
    }
    addSidebarSection(layout, title, buttons, scroll_buttons);
}

void PartitionManagerPanel::addPendingOperationsSection(QVBoxLayout* layout, QWidget* pane) {
    m_windows_phase_label = new QLabel(pane);
    m_windows_phase_label->setWordWrap(true);
    m_windows_phase_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // No accessible name: a screen reader reads a label by its text, and this one is empty while
    // hidden.
    m_windows_phase_label->setObjectName(QStringLiteral("partitionWindowsPhaseNotice"));
    m_windows_phase_label->setVisible(false);
    layout->addWidget(m_windows_phase_label);
    // The count is status: the status bar's primary while this panel is shown (owner,
    // 2026-11-19), not a label over the queue.
    PanelChrome::of(this)->setPrimary(
        countOf(0, tr("Operation Pending"), tr("Operations Pending")));
    m_queue_list = new QListWidget(pane);
    m_queue_list->setMinimumHeight(kPendingQueueMinHeight);
    setAccessible(m_queue_list, tr("Pending operations"), tr("Queued partition operations"));
    new ui::ViewEmptyState(m_queue_list,
                           tr("Nothing queued. An operation waits here until you press Apply."));
    layout->addWidget(m_queue_list, 1);
}

PartitionManagerPanel::ActionLinkSpec PartitionManagerPanel::makeActionSpec(
    const QString& text,
    const QString& icon_path,
    const QString& tooltip,
    void (PartitionManagerPanel::*slot)(),
    const ActionLinkOptions& options) const {
    return {
        .text = text, .icon_path = icon_path, .tooltip = tooltip, .slot = slot, .options = options};
}

QVector<PartitionManagerPanel::ActionLinkSpec> PartitionManagerPanel::wizardActionSpecs() const {
    return {makeActionSpec(tr("Migrate OS to SSD/HDD Wizard"),
                           kIconOsDrive,
                           tr("Queue OS migration plan"),
                           &PartitionManagerPanel::onMigrateOs,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Copy Partition Wizard"),
                           kIconCopy,
                           tr("Copy a partition to free space or to an image file"),
                           &PartitionManagerPanel::onCopyPartitionWizard,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Copy Disk Wizard"),
                           kIconDisk,
                           tr("Queue disk clone plan"),
                           &PartitionManagerPanel::onCloneDisk,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Partition Recovery Wizard"),
                           kIconRecovery,
                           tr("Scan and recover lost partitions"),
                           &PartitionManagerPanel::onPartitionRecoveryWizard,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Data Recovery"),
                           kIconRecovery,
                           tr("Standalone tool: scan an image or raw volume and restore found "
                              "files now (runs immediately, not added to the queue)"),
                           &PartitionManagerPanel::onDataRecovery,
                           {.target_kinds = actionTargetKindList({kActionTargetNone})}),
            makeActionSpec(tr("Extend Partition"),
                           kIconResize,
                           tr("Extend into adjacent free space"),
                           &PartitionManagerPanel::onExtendPartitionWizard,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})})};
}

QVector<PartitionManagerPanel::ActionLinkSpec>
PartitionManagerPanel::partitionOperationActionSpecs() const {
    auto specs = layoutOperationActionSpecs();
    specs += filesystemOperationActionSpecs();
    specs += maintenanceOperationActionSpecs();
    specs += advancedOperationActionSpecs();
    return specs;
}

QVector<PartitionManagerPanel::ActionLinkSpec> PartitionManagerPanel::layoutOperationActionSpecs()
    const {
    return {makeActionSpec(tr("Resize/Move Partition"),
                           kIconResize,
                           tr("Resize partition"),
                           &PartitionManagerPanel::onResizePartition,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = false,
                            .windows_native_filesystem = false,
                            .resize_filesystem = true}),
            makeActionSpec(
                tr("Allocate Free Space"),
                kIconResize,
                tr("Back up adjacent donor, extend target, recreate donor, restore, and verify"),
                &PartitionManagerPanel::onAllocateFreeSpace,
                {.target_kinds =
                     actionTargetKindList({kActionTargetPartition, kActionTargetUnallocated})}),
            makeActionSpec(tr("Merge Partitions"),
                           kIconSplit,
                           tr("Merge adjacent partitions"),
                           &PartitionManagerPanel::onMergePartitions,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Split Partition"),
                           kIconSplit,
                           tr("Split selected partition"),
                           &PartitionManagerPanel::onSplitPartition,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Quick Partition"),
                           kIconCreate,
                           tr("Queue custom or equal-size disk layout"),
                           &PartitionManagerPanel::onQuickPartition,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Create Partition"),
                           kIconCreate,
                           tr("Create partition"),
                           &PartitionManagerPanel::onCreatePartition,
                           {.target_kinds = actionTargetKindList({kActionTargetUnallocated})}),
            makeActionSpec(tr("Delete Partition"),
                           kIconDelete,
                           tr("Delete partition"),
                           &PartitionManagerPanel::onDeletePartition,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Convert MBR/GPT"),
                           kIconConvert,
                           tr("Convert partition table"),
                           &PartitionManagerPanel::onConvertStyle,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Initialize Disk"),
                           kIconDisk,
                           tr("Initialize empty disk"),
                           &PartitionManagerPanel::onInitializeDisk,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Delete All Partitions"),
                           kIconDelete,
                           tr("Delete all disk partitions"),
                           &PartitionManagerPanel::onDeleteAllPartitions,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})})};
}

QVector<PartitionManagerPanel::ActionLinkSpec> PartitionManagerPanel::nativeFilesystemActionSpecs()
    const {
    return {makeActionSpec(tr("Format Partition"),
                           kIconDisk,
                           tr("Format partition"),
                           &PartitionManagerPanel::onFormatPartition,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Explore Partition"),
                           kIconProperties,
                           tr("Open in Explorer"),
                           &PartitionManagerPanel::onExploreSelected,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true}),
            makeActionSpec(tr("Convert File System"),
                           kIconConvert,
                           tr("Convert partition file system"),
                           &PartitionManagerPanel::onConvertFileSystem,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true,
                            .windows_native_filesystem = true}),
            makeActionSpec(tr("Change Cluster Size"),
                           kIconProperties,
                           tr("Back up, reformat with selected cluster size, restore, and verify"),
                           &PartitionManagerPanel::onChangeClusterSize,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true,
                            .windows_native_filesystem = true}),
            makeActionSpec(tr("Change Drive Letter"),
                           kIconProperties,
                           tr("Set drive letter"),
                           &PartitionManagerPanel::onSetDriveLetter,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Change Label"),
                           kIconProperties,
                           tr("Rename the selected volume"),
                           &PartitionManagerPanel::onSetPartitionLabel,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .change_label = true}),
            makeActionSpec(tr("Check File System"),
                           kIconSurface,
                           tr("Scan the file system for errors without repairing (runs "
                              "immediately, not added to the queue)"),
                           &PartitionManagerPanel::onCheckFileSystem,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true,
                            .windows_native_filesystem = true})};
}

QVector<PartitionManagerPanel::ActionLinkSpec>
PartitionManagerPanel::nonNativeFilesystemActionSpecs() const {
    return {makeActionSpec(tr("Inspect Non-Windows File System"),
                           kIconProperties,
                           tr("Inspect captured read-only filesystem metadata"),
                           &PartitionManagerPanel::onInspectNonNativeFileSystem,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = false,
                            .windows_native_filesystem = false,
                            .resize_filesystem = false,
                            .inspect_non_native_filesystem = true}),
            makeActionSpec(tr("Browse Non-Windows File System"),
                           kIconProperties,
                           tr("List supported non-Windows directory entries without mounting"),
                           &PartitionManagerPanel::onBrowseNonNativeFileSystem,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = false,
                            .windows_native_filesystem = false,
                            .resize_filesystem = false,
                            .inspect_non_native_filesystem = false,
                            .browse_non_native_filesystem = true}),
            makeActionSpec(tr("Check Non-Windows File System"),
                           kIconSurface,
                           tr("Requires manifest-approved bundled filesystem tools"),
                           &PartitionManagerPanel::onCheckNonNativeFileSystem,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = false,
                            .windows_native_filesystem = false,
                            .resize_filesystem = false,
                            .inspect_non_native_filesystem = false,
                            .browse_non_native_filesystem = false,
                            .check_non_native_filesystem = true}),
            makeActionSpec(tr("APFS Container"),
                           kIconProperties,
                           tr("Queue an APFS container action: snapshot or resize"),
                           &PartitionManagerPanel::onApfsContainerAction,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = false,
                            .windows_native_filesystem = false,
                            .resize_filesystem = false,
                            .inspect_non_native_filesystem = false,
                            .browse_non_native_filesystem = false,
                            .check_non_native_filesystem = false,
                            .apfs_container_action = true})};
}

QVector<PartitionManagerPanel::ActionLinkSpec>
PartitionManagerPanel::filesystemOperationActionSpecs() const {
    QVector<ActionLinkSpec> specs = nativeFilesystemActionSpecs();
    specs += nonNativeFilesystemActionSpecs();
    return specs;
}

QVector<PartitionManagerPanel::ActionLinkSpec>
PartitionManagerPanel::maintenanceOperationActionSpecs() const {
    // Each name says what the action does. "Partition Alignment" ran Optimize-Volume -ReTrim on
    // one volume and aligned nothing; "Surface Test" never read the disk surface, it scans file
    // systems; "SSD Secure Erase" is a ReTrim plus a full overwrite, not an ATA/NVMe sanitize.
    return {makeActionSpec(tr("TRIM SSD Volume"),
                           kIconAlign,
                           tr("Send TRIM for the selected volume (Optimize-Volume -ReTrim)"),
                           &PartitionManagerPanel::onOptimizeSsd,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true}),
            makeActionSpec(tr("Wipe Partition"),
                           kIconWipe,
                           tr("Wipe selected target"),
                           &PartitionManagerPanel::onWipeSelected,
                           {.target_kinds =
                                actionTargetKindList({kActionTargetDisk, kActionTargetPartition})}),
            // Disk-level only (owner decision 2026-10-25): one partition's scan is Check File
            // System, so a partition selection offers that action and not two names for it.
            makeActionSpec(tr("Scan File Systems"),
                           kIconSurface,
                           tr("Scan every volume on the selected disk for file-system errors "
                              "without repairing (runs immediately, not added to the queue)"),
                           &PartitionManagerPanel::onSurfaceTest,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Disk Benchmark"),
                           kIconSurface,
                           tr("Open Benchmark and Diagnostics"),
                           &PartitionManagerPanel::onOpenDiskBenchmark,
                           {.target_kinds = actionTargetKindList({kActionTargetNone})}),
            makeActionSpec(tr("Space Analyzer"),
                           kIconSurface,
                           tr("Analyze tree, file, and file-type usage"),
                           &PartitionManagerPanel::onSpaceAnalyzer,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true}),
            makeActionSpec(tr("Disk Defrag"),
                           kIconAlign,
                           tr("Review defrag/ReTrim commands and open Windows Optimize Drives"),
                           &PartitionManagerPanel::onOpenOptimizeDrives,
                           {.target_kinds =
                                actionTargetKindList({kActionTargetDisk, kActionTargetPartition}),
                            .requires_drive_letter = true}),
            makeActionSpec(tr("Erase SSD (TRIM + Overwrite)"),
                           kIconWipe,
                           tr("Queue SSD/NVMe ReTrim plus full-disk overwrite"),
                           &PartitionManagerPanel::onSsdSecureErase,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Sanitize Disk (Firmware Erase)"),
                           kIconWipe,
                           tr("Queue the NVMe drive's own erase of all its data"),
                           &PartitionManagerPanel::onSanitizeDisk,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk})}),
            makeActionSpec(tr("Manage BitLocker"),
                           kIconProperties,
                           tr("Review BitLocker status and open Windows management"),
                           &PartitionManagerPanel::onManageBitLocker,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition}),
                            .requires_drive_letter = true}),
            makeActionSpec(tr("Make Bootable Media"),
                           kIconOsDrive,
                           tr("Open Image Flasher"),
                           &PartitionManagerPanel::onOpenBootableMedia,
                           {.target_kinds = actionTargetKindList({kActionTargetNone})})};
}

QVector<PartitionManagerPanel::ActionLinkSpec> PartitionManagerPanel::advancedOperationActionSpecs()
    const {
    return {makeActionSpec(tr("Hide/Unhide Partition"),
                           kIconProperties,
                           tr("Toggle hidden flag"),
                           &PartitionManagerPanel::onSetPartitionHidden,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Set Active/Inactive"),
                           kIconProperties,
                           tr("Toggle MBR active flag"),
                           &PartitionManagerPanel::onSetPartitionActive,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Change Partition Type ID"),
                           kIconProperties,
                           tr("Set partition type ID"),
                           &PartitionManagerPanel::onSetPartitionTypeId,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Convert Primary/Logical"),
                           kIconConvert,
                           tr("Back up, rebuild MBR primary/logical layout, restore, and verify"),
                           &PartitionManagerPanel::onConvertPrimaryLogical,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Reformat for New Serial Number"),
                           kIconProperties,
                           tr("Back up, reformat to regenerate volume serial, restore, and verify"),
                           &PartitionManagerPanel::onChangeVolumeSerialNumber,
                           {.target_kinds = actionTargetKindList({kActionTargetPartition})}),
            makeActionSpec(tr("Convert Dynamic Disk to Basic"),
                           kIconConvert,
                           tr("Back up dynamic volume, convert disk to basic, restore, and verify"),
                           &PartitionManagerPanel::onConvertDynamicDiskToBasic,
                           {.target_kinds = actionTargetKindList({kActionTargetDisk}),
                            .requires_dynamic_disk = true}),
            makeActionSpec(tr("Properties"),
                           kIconProperties,
                           tr("Show selected properties"),
                           &PartitionManagerPanel::onShowProperties,
                           {.target_kinds = actionTargetKindList({kActionTargetAny})})};
}

QWidget* PartitionManagerPanel::createWorkspace(QWidget* parent) {
    auto* workspace = new QWidget(parent);
    auto* layout = new QVBoxLayout(workspace);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall);
    layout->setSpacing(ui::kSpacingSmall);

    m_table = new QTableWidget(workspace);
    m_table->setColumnCount(ColCount);
    m_table->setHorizontalHeaderLabels({tr("Partition"),
                                        tr("File System"),
                                        tr("Capacity"),
                                        tr("Used Space"),
                                        tr("Free Space"),
                                        tr("Flag"),
                                        tr("Status")});
    m_table->setCornerButtonEnabled(false);
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->setLineWidth(0);
    m_table->setMidLineWidth(0);
    m_table->setShowGrid(false);
    m_table->setItemDelegate(new PartitionTableDelegate(m_table));
    // Every column as wide as what it holds and the user's to resize; the last fills the row and
    // Partition takes what is left (UI standard, column sizing).
    fitColumnsToContents(m_table->horizontalHeader(), ColPartition);
    m_table->horizontalHeader()->setHighlightSections(false);
    m_table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(kPartitionTableRowHeight);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    // The table is the keyboard route through the disks and partitions the map draws: the arrow
    // keys move between its rows, Tab moves on from it (not along a row's seven cells), and
    // Shift+F10 or the Menu key opens a row's menu, as a right-click does (eventFilter).
    m_table->setTabKeyNavigation(false);
    m_table->installEventFilter(this);
    setAccessible(m_table, tr("Disk and partition table"), tr("Select a disk or partition"));
    // QTableWidget owns its model as soon as it is constructed, so the overlay binds to a
    // live model here. Parented to m_table, it self-manages its lifetime.
    m_table_empty_state = new ui::ViewEmptyState(m_table,
                                                 tr("No disks scanned - click Scan Disks"));

    auto* workspace_splitter = new QSplitter(Qt::Vertical, workspace);
    workspace_splitter->setChildrenCollapsible(false);
    workspace_splitter->setAccessibleName(tr("Partition table and disk map splitter"));
    workspace_splitter->addWidget(m_table);
    workspace_splitter->addWidget(createDiskMapPane(workspace_splitter));
    workspace_splitter->setStretchFactor(0, kPartitionCenterTableStretch);
    workspace_splitter->setStretchFactor(1, 1);
    workspace_splitter->setSizes({kWorkspaceInitialTableHeight, kWorkspaceInitialMapHeight});
    layout->addWidget(workspace_splitter, 1);
    return workspace;
}

QWidget* PartitionManagerPanel::createDiskMapPane(QWidget* parent) {
    auto* frame = new QWidget(parent);
    frame->setObjectName(QStringLiteral("partitionDiskMapPane"));
    frame->setMinimumHeight(kDiskMapMinHeight);
    frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    applyWindowFill(frame, QApplication::palette().color(QPalette::AlternateBase));
    auto* frame_layout = new QVBoxLayout(frame);
    frame_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    auto* scroll = new QScrollArea(frame);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_disk_map_container = new QWidget(scroll);
    m_disk_map_container->setObjectName(QStringLiteral("partitionDiskMapContainer"));
    applyWindowFill(m_disk_map_container, QApplication::palette().color(QPalette::Base));
    auto* map_layout = new QVBoxLayout(m_disk_map_container);
    map_layout->setContentsMargins(
        kDiskMapOuterMargin, kDiskMapOuterMargin, kDiskMapOuterMargin, kDiskMapOuterMargin);
    map_layout->setSpacing(kDiskMapRowSpacing);
    scroll->setWidget(m_disk_map_container);
    setAccessible(scroll,
                  tr("Partition disk map"),
                  tr("Visual proportional map of disks, partitions, and free space"));
    // The map is drawn again on every selection, so a focused tile was deleted under the keyboard
    // focus, which fell to this scroll area and then to tiles appended to the end of the tab
    // order (testpc1). Nothing in the map takes the keyboard focus: the table does.
    scroll->setFocusPolicy(Qt::NoFocus);
    frame_layout->addWidget(scroll);
    return frame;
}

void PartitionManagerPanel::publishLegend() {
    // The map's color key is status: the status bar shows it while this panel is shown (owner,
    // 2026-11-19). In the Log switch's row it was a panel's own widgets beside the footer's; on a
    // row of its own under the map it took the map's height, and the last disk's tile was cut.
    // Each dot is the shade the map fills its role with (UI review F13), not a base color no
    // segment is drawn in.
    const auto entry = [](const QString& label, const QColor& color) {
        return StatusLegendEntry{
            .colour = segmentFill(color),
            .label = label,
            .tool_tip = tr("Disk map color for %1").arg(label),
        };
    };
    PanelChrome::of(this)->setLegend({
        entry(tr("GPT/Primary"), kPartitionColorGptPrimary),
        entry(tr("Logical"), kPartitionColorLogical),
        entry(tr("Simple"), kPartitionColorSimple),
        entry(tr("Spanned"), kPartitionColorSpanned),
        entry(tr("Striped"), kPartitionColorStriped),
        entry(tr("Mirrored"), kPartitionColorMirrored),
        entry(tr("RAID5"), kPartitionColorRaid5),
        entry(tr("Unallocated"), unallocatedColor()),
    });
}

QToolButton* PartitionManagerPanel::createRibbonButton(QWidget* parent,
                                                       const QString& text,
                                                       const QString& icon_path,
                                                       const QString& tooltip) {
    auto* button = new ui::RibbonToolButton(parent, QSize(kRibbonButtonWidth, kRibbonButtonHeight));
    button->setText(text);
    button->setObjectName(QStringLiteral("partitionRibbonButton"));
    button->setIcon(icons8RibbonIcon(icon_path));
    button->setIconSize(QSize(kRibbonIconSize, kRibbonIconSize));
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setAutoRaise(true);
    button->setProperty("iconPath", icon_path);
    button->setProperty("iconSource", QStringLiteral("Icons8 SVG"));
    button->setProperty("iconModes", QStringLiteral("Normal,Disabled,Active,Selected"));
    button->setAccessibleName(text);
    button->setToolTip(tooltip);
    return button;
}

QToolButton* PartitionManagerPanel::createActionLink(QWidget* parent,
                                                     const QString& text,
                                                     const QString& icon_path,
                                                     const QString& tooltip) {
    auto* button = new QToolButton(parent);
    button->setText(text);
    button->setObjectName(QStringLiteral("partitionActionTextLink"));
    // An action link, not a button: compact, flat, left-aligned (docs/UI_STANDARD.md).
    ui::markActionLink(button);
    button->setIcon(sak::themedIcon(icon_path));
    button->setIconSize(QSize(kActionIconSize, kActionIconSize));
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setAccessibleName(text);
    button->setToolTip(tooltip);
    button->setProperty(kActionDefaultTooltipProperty, tooltip);
    button->setMinimumHeight(kActionLinkHeight);
    button->setMaximumHeight(kActionLinkHeight);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    button->setStyleSheet(ui::partitionActionTextLinkStyle());
    return button;
}

void PartitionManagerPanel::addSidebarSection(QVBoxLayout* layout,
                                              const QString& title,
                                              const QVector<QToolButton*>& buttons,
                                              bool scroll_buttons) {
    auto* group = new QGroupBox(title, this);
    group->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto* group_layout = new QVBoxLayout(group);
    useGroupBoxPadding(group_layout);
    group_layout->setSpacing(ui::kSpacingTight);

    auto* button_layout = group_layout;
    if (scroll_buttons) {
        auto* scroll = new QScrollArea(group);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        // The buttons take the list's width, so it scrolls down only: a horizontal bar appeared
        // for a pixel or two and covered the last row, "Initialize Disk" (review 3, R1).
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setAccessible(scroll, tr("Partition operations"), tr("Scroll partition operation buttons"));
        auto* button_host = new QWidget(scroll);
        button_layout = new QVBoxLayout(button_host);
        button_layout->setContentsMargins(
            ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
        button_layout->setSpacing(ui::kSpacingTight);
        scroll->setWidget(button_host);
        group_layout->addWidget(scroll);
    }

    for (auto* button : buttons) {
        button_layout->addWidget(button);
    }
    if (scroll_buttons) {
        button_layout->addStretch();
    }
    layout->addWidget(group, scroll_buttons ? 1 : 0);
}

void PartitionManagerPanel::connectController() {
    connect(m_refresh_button,
            &QAbstractButton::clicked,
            this,
            &PartitionManagerPanel::refreshInventory);
    // Queued for the reason createConfiguredActionLink gives: Apply opens its review dialog.
    connect(m_apply_button,
            &QAbstractButton::clicked,
            this,
            &PartitionManagerPanel::applyQueue,
            Qt::QueuedConnection);
    connect(m_cancel_button, &QAbstractButton::clicked, this, &PartitionManagerPanel::cancelApply);
    connect(m_dry_run_button,
            &QAbstractButton::clicked,
            this,
            &PartitionManagerPanel::dryRunQueue,
            Qt::QueuedConnection);
    connect(
        m_discard_button, &QAbstractButton::clicked, this, &PartitionManagerPanel::discardQueue);
    connect(m_undo_button, &QAbstractButton::clicked, this, &PartitionManagerPanel::undoQueue);
    connect(m_redo_button, &QAbstractButton::clicked, this, &PartitionManagerPanel::redoQueue);
    connect(m_table,
            &QTableWidget::itemSelectionChanged,
            this,
            &PartitionManagerPanel::onTableSelectionChanged);
    connect(m_table,
            &QWidget::customContextMenuRequested,
            this,
            &PartitionManagerPanel::showPartitionContextMenu);
    connectControllerSignals();
}

void PartitionManagerPanel::connectControllerSignals() {
    connect(m_controller.get(),
            &PartitionManagerController::inventoryChanged,
            this,
            &PartitionManagerPanel::rebuildTable);
    connect(m_controller.get(),
            &PartitionManagerController::inventoryChanged,
            this,
            &PartitionManagerPanel::reopenBitLockerAfterAdministratorRead);
    connect(m_controller.get(),
            &PartitionManagerController::queueChanged,
            this,
            &PartitionManagerPanel::rebuildQueue);
    connect(m_controller.get(),
            &PartitionManagerController::statusMessage,
            this,
            &PartitionManagerPanel::statusMessage);
    connect(m_controller.get(),
            &PartitionManagerController::progressUpdate,
            this,
            &PartitionManagerPanel::progressUpdate);
    connect(m_controller.get(),
            &PartitionManagerController::progressReset,
            this,
            &PartitionManagerPanel::progressReset);
    connect(m_controller.get(),
            &PartitionManagerController::logOutput,
            this,
            &PartitionManagerPanel::logOutput);
    connect(m_controller.get(),
            &PartitionManagerController::executionFinished,
            this,
            &PartitionManagerPanel::onExecutionFinished);
    connect(m_controller.get(),
            &PartitionManagerController::fileSystemCheckFinished,
            this,
            &PartitionManagerPanel::onFileSystemCheckFinished);
    connect(m_controller.get(), &PartitionManagerController::windowsPhaseChanged, this, [this]() {
        updateWindowsPhaseNotice();
        updateActionState();
        // An open close prompt rewrites its note: the step may have just become stoppable.
        RunningOperations::notifyChanged();
    });
    connectControllerRefusals();
    connect(m_controller.get(), &PartitionManagerController::stateChanged, this, [this]() {
        updateActionState();
    });
    // A slow PC shows it is still moving, disk by disk.
    connect(m_controller.get(),
            &PartitionManagerController::inventoryScanProgress,
            this,
            [this](int disk, int disks) {
                const QString text = tr("Scanning disk %1 of %2").arg(disk).arg(disks);
                if (m_scan_overlay_shown) {
                    m_table_empty_state->setLoading(text);
                }
                Q_EMIT statusMessage(text, 0);
            });
}

void PartitionManagerPanel::connectControllerRefusals() {
    connect(m_controller.get(),
            &PartitionManagerController::queueRefused,
            this,
            [this](const QStringList& reasons) {
                // The box says the reasons; the status bar, which cut the controller's line with
                // them at 1024 px, says what happened (fix batch 5, E).
                Q_EMIT statusMessage(tr("Not added to the queue"), sak::kTimerStatusLongMs);
                showWarningLogged(this,
                                  tr("Not Added to the Queue"),
                                  reasons.join(QLatin1Char('\n')));
            });
    connect(m_controller.get(),
            &PartitionManagerController::applyRefused,
            this,
            [this](const QStringList& reasons) {
                Q_EMIT statusMessage(tr("Not applied"), sak::kTimerStatusLongMs);
                showWarningLogged(this, tr("Not Applied"), reasons.join(QLatin1Char('\n')));
            });
}

void PartitionManagerPanel::refreshInventory() {
    m_inventory_load_started = true;
    updateRefreshButtonState();
    m_scan_overlay_shown = true;
    m_table_empty_state->setLoading(tr("Scanning disks for partitions..."));
    Q_EMIT statusMessage(tr("Scanning disks..."), 0);
    m_controller->refreshInventory();
}

void PartitionManagerPanel::applyQueue() {
    const auto reviewed = showApplyReviewDialog();
    if (!reviewed.has_value()) {
        return;
    }
    m_controller->applyQueue(*reviewed, false, true);
}

void PartitionManagerPanel::cancelApply() {
    m_controller->cancel();
}

void PartitionManagerPanel::dryRunQueue() {
    m_controller->applyQueue(m_controller->queueReviewToken(), true, false);
}

void PartitionManagerPanel::discardQueue() {
    m_controller->discardQueue();
}

void PartitionManagerPanel::undoQueue() {
    m_controller->undo();
}

void PartitionManagerPanel::redoQueue() {
    m_controller->redo();
}

void PartitionManagerPanel::rebuildTable(const PartitionInventory& inventory) {
    m_inventory_load_started = true;
    updateRefreshButtonState();
    // Single completion point for every inventory refresh (scan, apply, partial): the worker
    // always returns an inventory, so lifting the loading overlay here fails closed with no
    // stranded "Scanning" message even when the scan yields zero disks or warnings.
    m_scan_overlay_shown = false;
    m_table_empty_state->clearLoading();
    // Review 3: a scan that timed out looked like a PC with no disks ("No disks to map", "Ready"),
    // and its warning went only to the Log. A scan that found nothing says why where it is seen.
    const QString failed_scan = failedScanText(inventory);
    m_table_empty_state->setEmptyText(
        failed_scan.isEmpty() ? tr("No disks scanned - click Scan Disks") : failed_scan);
    rebuildDiskMap(inventory);
    m_table->setRowCount(0);
    for (const auto& disk : inventory.disks) {
        addDiskRow(disk);
        addDiskContentRows(disk);
    }
    fitColumnsAndStretchLast(m_table);
    Q_EMIT statusMessage(failed_scan.isEmpty() ? inventorySummaryText(inventory) : failed_scan, 0);
    updateActionState();
}

void PartitionManagerPanel::addDiskContentRows(const PartitionDiskInfo& disk) {
    // In the order they sit on the disk, as the map draws them. Every partition and then every gap
    // put free space at the start of a disk at the bottom of its rows, under the last partition.
    struct ContentRow {
        uint64_t offset;
        const PartitionInfoEx* partition;
        const UnallocatedRegion* region;
    };
    QVector<ContentRow> rows;
    rows.reserve(disk.partitions.size() + disk.unallocated_regions.size());
    for (const auto& partition : disk.partitions) {
        rows.append({.offset = partition.offset_bytes, .partition = &partition, .region = nullptr});
    }
    for (const auto& region : disk.unallocated_regions) {
        rows.append({.offset = region.offset_bytes, .partition = nullptr, .region = &region});
    }
    std::ranges::stable_sort(rows, [](const ContentRow& lhs, const ContentRow& rhs) {
        return lhs.offset < rhs.offset;
    });
    for (const auto& row : rows) {
        if (row.partition != nullptr) {
            addPartitionRow(disk, *row.partition);
        } else {
            addUnallocatedRow(*row.region);
        }
    }
}

void PartitionManagerPanel::rebuildDiskMap(const PartitionInventory& inventory) {
    auto* layout = qobject_cast<QVBoxLayout*>(m_disk_map_container->layout());
    if (layout == nullptr) {
        return;
    }
    clearLayout(layout);
    if (inventory.disks.empty()) {
        // Designed empty state for the model-less disk-map container (R5-G20-7):
        // without this the map is a blank pane, indistinguishable from a pending scan.
        const QString failed_scan = failedScanText(inventory);
        auto* placeholder = new QLabel(failed_scan.isEmpty()
                                           ? tr("No disks to map - click Scan Disks")
                                           : failed_scan,
                                       m_disk_map_container);
        placeholder->setWordWrap(true);
        placeholder->setAlignment(Qt::AlignCenter);
        placeholder->setStyleSheet(ui::textColorStyle(ui::kColorTextMuted));
        layout->addWidget(placeholder);
        layout->addStretch();
        return;
    }
    for (const auto& disk : inventory.disks) {
        addDiskMapRow(layout, disk);
    }
    layout->addStretch();
}

void PartitionManagerPanel::addDiskMapRow(QVBoxLayout* layout, const PartitionDiskInfo& disk) {
    auto* row = new DiskMapRowFrame(m_disk_map_container);
    const auto selected = selectedTarget();
    const bool disk_selected = targetMatchesDisk(selected, disk);
    const QString selected_color_role = diskSelectionColorRole(disk);
    const QColor selected_color = partitionColorForRole(selected_color_role);
    PartitionTarget disk_target;
    disk_target.kind = PartitionTargetKind::Disk;
    disk_target.disk_number = disk.disk_number;
    disk_target.size_bytes = disk.size_bytes;
    attachDiskMapContextMenu(row, disk_target);
    row->setProperty("selected", disk_selected);
    row->setProperty("selectedColorRole", selected_color_role);
    row->setProperty("selectedColorValue", selected_color.name());
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(kDiskMapRowInnerMargin,
                                   kDiskMapRowInnerMargin,
                                   kDiskMapRowInnerMargin,
                                   kDiskMapRowInnerMargin);
    row_layout->setSpacing(kDiskMapSegmentSpacing);

    row_layout->addWidget(createDiskTile(disk));

    auto* bar = new QWidget(row);
    attachDiskMapContextMenu(bar, disk_target);
    auto* bar_layout = new QHBoxLayout(bar);
    bar_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    bar_layout->setSpacing(kDiskMapSegmentSpacing);
    addOrderedDiskMapSegments(bar_layout, disk, selected);
    row_layout->addWidget(bar);
    layout->addWidget(row);
}

void PartitionManagerPanel::addOrderedDiskMapSegments(
    QHBoxLayout* layout,
    const PartitionDiskInfo& disk,
    const std::optional<PartitionTarget>& selected) {
    // Interleave partitions and unallocated regions by physical offset so the bar reflects
    // the true on-disk order (e.g. [A][gap][B]); adding all partitions then all gaps
    // rendered [A][B][gap] and misrepresented the layout.
    struct MapSegment {
        uint64_t offset;
        uint64_t size;
        QWidget* widget;
    };
    QVector<MapSegment> ordered;
    ordered.reserve(disk.partitions.size() + disk.unallocated_regions.size());
    for (const auto& partition : disk.partitions) {
        ordered.append({.offset = partition.offset_bytes,
                        .size = partition.size_bytes,
                        .widget = createPartitionSegment(disk, partition, selected)});
    }
    for (const auto& region : disk.unallocated_regions) {
        ordered.append({.offset = region.offset_bytes,
                        .size = region.size_bytes,
                        .widget = createUnallocatedSegment(region, selected)});
    }
    std::ranges::sort(ordered, [](const MapSegment& lhs, const MapSegment& rhs) {
        return lhs.offset < rhs.offset;
    });
    for (const auto& segment : ordered) {
        layout->addWidget(segment.widget, stretchForBytes(segment.size, disk.size_bytes));
    }
}

QWidget* PartitionManagerPanel::createPartitionSegment(
    const PartitionDiskInfo& disk,
    const PartitionInfoEx& partition,
    const std::optional<PartitionTarget>& selected) {
    PartitionTarget segment_target;
    segment_target.kind = PartitionTargetKind::Partition;
    segment_target.disk_number = disk.disk_number;
    segment_target.partition_number = partition.partition_number;
    segment_target.partition_guid = partition.partition_guid;
    segment_target.offset_bytes = partition.offset_bytes;
    segment_target.size_bytes = partition.size_bytes;
    if (partition.volume) {
        segment_target.volume_guid = partition.volume->volume_guid;
        segment_target.drive_letter = partition.volume->drive_letter;
    }

    const QString label = tr("%1 %2").arg(partitionLabel(partition),
                                          formatPartitionBytes(partition.size_bytes));
    const QString tooltip = tr("Disk %1 partition %2, %3, %4")
                                .arg(disk.disk_number.value())
                                .arg(partition.partition_number.value())
                                .arg(partition.volume ? partition.volume->file_system
                                                      : partition.type_name,
                                     formatPartitionBytes(partition.size_bytes));
    auto* segment = new PartitionSegmentWidget(
        {
            .text = label,
            .tooltip = tooltip,
            .color_role = partitionColorRole(disk, partition),
            .color = partitionColor(disk, partition),
            .used_percent = usedPercent(partition),
            .selected = targetMatchesPartition(selected, disk, partition),
            .on_activated = [this, segment_target] { selectTargetFromMap(segment_target); },
        },
        m_disk_map_container);
    attachDiskMapContextMenu(segment, segment_target);
    return segment;
}

QWidget* PartitionManagerPanel::createUnallocatedSegment(
    const UnallocatedRegion& region, const std::optional<PartitionTarget>& selected) {
    PartitionTarget segment_target;
    segment_target.kind = PartitionTargetKind::Unallocated;
    segment_target.disk_number = region.disk_number;
    segment_target.offset_bytes = region.offset_bytes;
    segment_target.size_bytes = region.size_bytes;
    auto* segment = new PartitionSegmentWidget(
        {
            .text = tr("Unallocated %1").arg(formatPartitionBytes(region.size_bytes)),
            .tooltip = tr("Disk %1 unallocated space").arg(region.disk_number.value()),
            .color_role = QStringLiteral("Unallocated"),
            .color = unallocatedColor(),
            .used_percent = 0,
            .selected = targetMatchesRegion(selected, region),
            .on_activated = [this, segment_target] { selectTargetFromMap(segment_target); },
        },
        m_disk_map_container);
    attachDiskMapContextMenu(segment, segment_target);
    return segment;
}

QWidget* PartitionManagerPanel::createDiskTile(const PartitionDiskInfo& disk) {
    const auto selected = selectedTarget();
    const QString color_role = diskSelectionColorRole(disk);
    PartitionTarget target;
    target.kind = PartitionTargetKind::Disk;
    target.disk_number = disk.disk_number;
    target.size_bytes = disk.size_bytes;
    DiskTileSpec spec;
    spec.name = tr("Disk %1").arg(disk.disk_number.value());
    spec.detail = tr("%1\n%2").arg(disk.partition_style, formatPartitionBytes(disk.size_bytes));
    spec.icon = sak::themedIcon(kIconDisk);
    spec.accessible = tr("Disk %1, %2, %3")
                          .arg(disk.disk_number.value())
                          .arg(disk.partition_style, formatPartitionBytes(disk.size_bytes));
    spec.color = partitionColorForRole(color_role);
    spec.selected = targetMatchesDisk(selected, disk);
    spec.on_activated = [this, target]() {
        selectTargetFromMap(target);
    };
    auto* tile = new DiskTileWidget(std::move(spec), m_disk_map_container);
    attachDiskMapContextMenu(tile, target);
    return tile;
}

void PartitionManagerPanel::selectTargetInTable(const PartitionTarget& target) {
    if (m_table == nullptr) {
        return;
    }

    for (int row = 0; row < m_table->rowCount(); ++row) {
        auto* item = m_table->item(row, ColPartition);
        if (item == nullptr) {
            continue;
        }
        if (!rowMatchesTarget(item->data(Qt::UserRole).toMap(), target)) {
            continue;
        }

        m_table->setCurrentItem(item);
        m_table->selectRow(row);
        m_table->scrollToItem(item, QAbstractItemView::PositionAtCenter);
        return;
    }
}

void PartitionManagerPanel::selectTargetFromMap(const PartitionTarget& target) {
    selectTargetInTable(target);
    // The keyboard follows the click to the table, at the row it selected, and stays in the panel.
    if (m_table != nullptr) {
        m_table->setFocus(Qt::OtherFocusReason);
    }
}

void PartitionManagerPanel::attachDiskMapContextMenu(QWidget* widget,
                                                     const PartitionTarget& target) {
    if (widget == nullptr) {
        return;
    }
    widget->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(widget,
            &QWidget::customContextMenuRequested,
            this,
            [this, widget, target](const QPoint& position) {
                const QPoint global_position = widget->mapToGlobal(position);
                // The table has the keyboard before the menu opens, so the menu gives it back.
                selectTargetFromMap(target);
                showSelectedTargetContextMenuAt(global_position);
            });
}

QStringList PartitionManagerPanel::diskStatusParts(const PartitionDiskInfo& disk) {
    QStringList parts;
    if (!disk.health_status.isEmpty()) {
        parts.append(disk.health_status);
    }
    if (!disk.operational_status.isEmpty()) {
        parts.append(disk.operational_status);
    }
    if (disk.temperature_celsius >= 0) {
        parts.append(tr("%1 C").arg(disk.temperature_celsius));
    }
    if (disk.wear_percent > 0) {
        parts.append(tr("%1% wear").arg(disk.wear_percent));
    }
    if (disk.read_errors_total > 0 || disk.write_errors_total > 0) {
        parts.append(
            tr("R/W errors %1/%2").arg(disk.read_errors_total).arg(disk.write_errors_total));
    }
    return parts;
}

void PartitionManagerPanel::addDiskRow(const PartitionDiskInfo& disk) {
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    // The size travels with the row like a partition's does: Restore Disk Image reads the target's
    // size from it, and without it refused every disk as "size is unknown".
    const QVariantMap row_data{{QStringLiteral("kind"), rowKindName(TableRowKind::Disk)},
                               {QStringLiteral("disk"), static_cast<int>(disk.disk_number.value())},
                               {QStringLiteral("size"), QString::number(disk.size_bytes)}};
    auto* target = new QTableWidgetItem(sak::themedIcon(kIconDisk),
                                        tr("Disk %1").arg(disk.disk_number.value()));
    auto font = target->font();
    font.setBold(true);
    target->setFont(font);
    target->setData(Qt::UserRole, row_data);
    // partition_style and the health/operational status strings come from WMI/SMART; build the
    // whole tooltip first, then wrap it once so the tooltip renders it literally.
    QString tooltip =
        tr("Disk %1, %2, %3, %4")
            .arg(disk.disk_number.value())
            .arg(disk.partition_style, formatPartitionBytes(disk.size_bytes), disk.health_status);
    const QStringList status_parts = diskStatusParts(disk);
    if (!status_parts.isEmpty()) {
        tooltip += tr(", %1").arg(status_parts.join(QStringLiteral(" | ")));
    }
    target->setToolTip(ui::asLiteralRichText(tooltip));
    m_table->setItem(row, ColPartition, target);
    for (int column = ColFileSystem; column < ColCount; ++column) {
        m_table->setItem(row, column, new QTableWidgetItem(QString()));
    }
}

void PartitionManagerPanel::addPartitionRow(const PartitionDiskInfo& disk,
                                            const PartitionInfoEx& partition) {
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    QVariantMap row_data{{QStringLiteral("kind"), rowKindName(TableRowKind::Partition)},
                         {QStringLiteral("disk"), static_cast<int>(disk.disk_number.value())},
                         {QStringLiteral("partition"),
                          static_cast<int>(partition.partition_number.value())},
                         {QStringLiteral("offset"), QString::number(partition.offset_bytes)},
                         {QStringLiteral("size"), QString::number(partition.size_bytes)}};
    if (partition.volume) {
        row_data[QStringLiteral("letter")] = partition.volume->drive_letter;
    }

    auto* target = new QTableWidgetItem(tr("  %1").arg(partitionLabel(partition)));
    target->setData(Qt::UserRole, row_data);
    m_table->setItem(row, ColPartition, target);
    auto* file_system_item = new QTableWidgetItem(partition.volume ? partition.volume->file_system
                                                                   : QString());
    if (partition.volume) {
        file_system_item->setToolTip(
            ui::asLiteralRichText(fileSystemTooltipText(*partition.volume)));
    }
    m_table->setItem(row, ColFileSystem, file_system_item);
    m_table->setItem(row,
                     ColCapacity,
                     new QTableWidgetItem(formatPartitionBytes(partition.size_bytes)));
    // Windows gives no size for a volume it does not mount (EFI, recovery, a file system it cannot
    // read) and none at all for a partition without one. That is not known, never "0 B used, 0 B
    // free" (screen check, 2027-01-01).
    const bool usage_known = partition.volume && partition.volume->total_bytes > 0;
    const QString not_known = tr("Not known");
    m_table->setItem(row,
                     ColUsed,
                     new QTableWidgetItem(usage_known ? formatPartitionBytes(usedBytes(partition))
                                                      : not_known));
    m_table->setItem(row,
                     ColUnused,
                     new QTableWidgetItem(usage_known
                                              ? formatPartitionBytes(partition.volume->free_bytes)
                                              : not_known));
    m_table->setItem(row, ColFlags, new QTableWidgetItem(flagsForPartition(partition)));
    m_table->setItem(row,
                     ColStatus,
                     new QTableWidgetItem(partition.volume ? partition.volume->health_status
                                                           : QString()));
}

void PartitionManagerPanel::addUnallocatedRow(const UnallocatedRegion& region) {
    if (region.size_bytes == 0) {
        return;
    }
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    const QVariantMap row_data{{QStringLiteral("kind"), rowKindName(TableRowKind::Unallocated)},
                               {QStringLiteral("disk"),
                                static_cast<int>(region.disk_number.value())},
                               {QStringLiteral("offset"), QString::number(region.offset_bytes)},
                               {QStringLiteral("size"), QString::number(region.size_bytes)}};
    auto* target = new QTableWidgetItem(tr("  Unallocated"));
    target->setData(Qt::UserRole, row_data);
    m_table->setItem(row, ColPartition, target);
    m_table->setItem(row, ColFileSystem, new QTableWidgetItem(tr("Unallocated")));
    m_table->setItem(row,
                     ColCapacity,
                     new QTableWidgetItem(formatPartitionBytes(region.size_bytes)));
    m_table->setItem(row, ColUsed, new QTableWidgetItem(formatPartitionBytes(0)));
    m_table->setItem(row, ColUnused, new QTableWidgetItem(formatPartitionBytes(region.size_bytes)));
    m_table->setItem(row, ColFlags, new QTableWidgetItem(tr("Free space")));
    m_table->setItem(row, ColStatus, new QTableWidgetItem(tr("None")));
}

void PartitionManagerPanel::rebuildQueue(const QVector<PartitionOperation>& operations) {
    PanelChrome::of(this)->setPrimary(
        countOf(operations.size(), tr("Operation Pending"), tr("Operations Pending")));
    if (m_queue_list == nullptr) {
        updateActionState();
        return;
    }
    m_queue_list->clear();
    for (const auto& operation : operations) {
        QString text = operation.summary;
        if (!operation.blockers.isEmpty()) {
            text += tr(" - BLOCKED: %1").arg(operation.blockers.join(QStringLiteral("; ")));
        }
        m_queue_list->addItem(text);
    }
    updateActionState();
}

void PartitionManagerPanel::onTableSelectionChanged() {
    updateDetails();
    rebuildDiskMap(m_controller->inventory());
    updateActionState();
}

void PartitionManagerPanel::updateActionState() {
    const bool operation_running = m_controller->interactionBlocked();
    const bool operation_cancellable = m_controller->canCancel();
    const auto target = selectedTarget();
    const auto* partition = selectedPartition();
    const auto* disk = selectedDisk();
    for (auto* button : m_target_buttons) {
        updateTargetButtonState(button, operation_running, target, partition);
        if (button->isEnabled() && button->property(kActionRequiresDynamicDiskProperty).toBool()) {
            const QString reason = basicDiskConversionRefusal(disk);
            if (!reason.isEmpty()) {
                button->setEnabled(false);
                button->setToolTip(reason);
                button->setStatusTip(reason);
                button->setAccessibleDescription(reason);
            }
        }
    }
    const bool has_queue = !m_controller->queue().isEmpty();
    m_apply_button->setEnabled(!operation_running && m_controller->queue().canApply(
                                                         m_controller->inventory().layout_hash));
    m_cancel_button->setEnabled(operation_cancellable);
    m_dry_run_button->setEnabled(has_queue && !operation_running);
    m_discard_button->setEnabled(has_queue && !operation_running);
    m_undo_button->setEnabled(has_queue && !operation_running);
    m_redo_button->setEnabled(m_controller->queue().canRedo() && !operation_running);
    m_refresh_button->setEnabled(!operation_running);
}

void PartitionManagerPanel::updateWindowsPhaseNotice() {
    if (m_windows_phase_label == nullptr) {
        return;
    }
    const auto& phase = m_controller->windowsPhase();
    m_windows_phase_label->setText(phase ? windowsContinuedPhaseNotice(*phase) : QString());
    m_windows_phase_label->setVisible(phase.has_value());
}

void PartitionManagerPanel::updateRefreshButtonState() {
    if (m_refresh_button == nullptr) {
        return;
    }
    const QString text = m_inventory_load_started ? tr("Refresh Disks") : tr("Scan Disks");
    m_refresh_button->setText(text);
    m_refresh_button->setAccessibleName(text);
    m_refresh_button->setToolTip(m_inventory_load_started ? tr("Refresh disk inventory")
                                                          : tr("Scan disk inventory"));
}

void PartitionManagerPanel::updateDetails() {
    if (m_details == nullptr) {
        return;
    }
    const auto target = selectedTarget();
    if (!target) {
        m_details->setPlainText(tr("Select a disk, partition, or unallocated region."));
        return;
    }
    QString text;
    if (const auto* disk = selectedDisk()) {
        text += tr("Disk %1\nModel: %2\nStyle: %3\nSize: %4\nHealth: %5\n\n")
                    .arg(disk->disk_number.value())
                    .arg(disk->model, disk->partition_style)
                    .arg(formatPartitionBytes(disk->size_bytes), disk->health_status);
        if (disk->is_system) {
            text += tr("Windows runs from this disk: erasing or restructuring it is blocked.\n");
        }
        if (disk->is_dynamic || disk->is_storage_spaces) {
            text += tr(
                "Dynamic disks block normal writes; one-volume dynamic-to-basic "
                "conversion uses backup/restore.\n");
        }
    }
    if (const auto* partition = selectedPartition()) {
        text += tr("\nPartition %1\nType: %2\nSize: %3\nFlags: %4\n")
                    .arg(partition->partition_number.value())
                    .arg(partition->type_name)
                    .arg(formatPartitionBytes(partition->size_bytes),
                         flagsForPartition(*partition));
    }
    m_details->setPlainText(text);
}

bool PartitionManagerPanel::queueMutationBlockedByRunningOperation() {
    // Choke point for every queue mutation (toolbar, context menu, wizards). While an Apply
    // runs the executor is consuming the queue, so reject changes here rather than relying on
    // toolbar buttons being disabled -- context-menu actions bypass that.
    if (m_controller->interactionBlocked()) {
        Q_EMIT statusMessage(tr("Wait for the current disk scan or operation to finish before "
                                "changing the queue"),
                             sak::kTimerStatusDefaultMs);
        return true;
    }
    return false;
}

void PartitionManagerPanel::queueOperation(PartitionOperationType type,
                                           const QJsonObject& payload) {
    if (queueMutationBlockedByRunningOperation()) {
        return;
    }
    const auto target = selectedTarget();
    if (!target) {
        Q_EMIT statusMessage(tr("Select a target first"), sak::kTimerStatusDefaultMs);
        return;
    }
    m_controller->queueOperation(type, *target, payload);
}

void PartitionManagerPanel::queueOperation(PartitionOperationType type,
                                           const PartitionTarget& target,
                                           const QJsonObject& payload) {
    // Bind the caller-supplied (already-confirmed) target rather than re-reading selectedTarget():
    // a background inventory refresh could have cleared/changed the selection during the modal
    // confirmation, and re-reading here would either drop or retarget the confirmed operation.
    if (queueMutationBlockedByRunningOperation()) {
        return;
    }
    m_controller->queueOperation(type, target, payload);
}

void PartitionManagerPanel::queueOperation(PartitionOperationType type,
                                           const PartitionTarget& target,
                                           const QString& expected_layout_hash,
                                           const QJsonObject& payload) {
    if (queueMutationBlockedByRunningOperation()) {
        return;
    }
    if (reviewedLayoutChanged(expected_layout_hash)) {
        return;
    }
    m_controller->queueOperation(type, target, payload);
}

bool PartitionManagerPanel::reviewedLayoutChanged(const QString& expected_layout_hash) {
    if (!expected_layout_hash.isEmpty() &&
        expected_layout_hash == m_controller->inventory().layout_hash) {
        return false;
    }
    Q_EMIT statusMessage(tr("Disk inventory changed while the operation was being reviewed. "
                            "Refresh and confirm it again."),
                         sak::kTimerStatusDefaultMs);
    return true;
}

void PartitionManagerPanel::onShowProperties() {
    const auto target = selectedTarget();
    if (!target) {
        showWarningLogged(this,
                          tr("Partition Properties"),
                          tr("Select a disk, partition, or unallocated region first."));
        return;
    }
    const auto* disk = selectedDisk();
    if (disk == nullptr) {
        showWarningLogged(this, tr("Partition Properties"), tr("Selected disk was not found."));
        return;
    }

    QVector<PropertyRow> rows;
    appendDiskProperties(&rows, *disk);
    appendSmartProperties(&rows, *disk);
    QString title = tr("Disk %1 Properties").arg(disk->disk_number.value());
    if (target->kind == PartitionTargetKind::Partition ||
        target->kind == PartitionTargetKind::Volume) {
        if (const auto* partition = selectedPartition()) {
            appendPartitionProperties(&rows, *partition);
            title = tr("Disk %1 Partition %2 Properties")
                        .arg(disk->disk_number.value())
                        .arg(partition->partition_number.value());
        }
    } else if (target->kind == PartitionTargetKind::Unallocated) {
        appendUnallocatedProperties(&rows, *target);
        title = tr("Disk %1 Unallocated Space Properties").arg(disk->disk_number.value());
    }
    showPropertiesDialog(this, title, rows);
}

std::optional<PartitionQueueReviewToken> PartitionManagerPanel::showApplyReviewDialog() {
    const PartitionQueueReviewToken reviewed = m_controller->queueReviewToken();
    const auto operations = m_controller->queue().operations();
    if (operations.isEmpty()) {
        Q_EMIT statusMessage(tr("No partition operations queued"), sak::kTimerStatusDefaultMs);
        return std::nullopt;
    }
    if (!m_controller->queue().canApply(m_controller->inventory().layout_hash)) {
        showWarningLogged(this,
                          tr("Apply Partition Operations"),
                          tr("Pending operations have blockers or the disk layout changed. Refresh "
                             "and fix blockers before applying."));
        return std::nullopt;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Apply Partition Operations"));
    dialog.setModal(true);
    dialog.setMinimumSize(kApplyReviewDialogMinWidth, kApplyReviewDialogMinHeight);
    dialog.setAccessibleName(tr("Apply partition operations review"));

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    layout->setSpacing(ui::kSpacingMedium);

    auto* diff_preview = new ApplyLayoutDiffWidget(&dialog);
    diff_preview->configure(m_controller->inventory(), operations);
    layout->addWidget(diff_preview);

    auto* review = new QTextEdit(&dialog);
    review->setReadOnly(true);
    review->setPlainText(applyReviewText(operations, m_controller->inventory()));
    review->setAccessibleDescription(tr("Pending partition operation review"));
    layout->addWidget(review);

    auto* warning = new QLabel(tr("Applying can permanently change disk layout. Confirm backup and "
                                  "stable power before continuing."),
                               &dialog);
    warning->setWordWrap(true);
    warning->setAccessibleDescription(tr("Apply partition operations warning"));
    layout->addWidget(warning);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel,
                                         &dialog);
    connect(
        buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    const PartitionQueueReviewToken current = m_controller->queueReviewToken();
    if (current.revision != reviewed.revision || current.fingerprint != reviewed.fingerprint ||
        current.layout_hash != reviewed.layout_hash) {
        showWarningLogged(this,
                          tr("Apply Partition Operations"),
                          tr("Pending operations changed during review. Review the current queue "
                             "before applying."));
        return std::nullopt;
    }
    return reviewed;
}

void PartitionManagerPanel::showPartitionContextMenu(const QPoint& position) {
    if (auto* item = m_table->itemAt(position)) {
        m_table->selectRow(item->row());
    }
    showSelectedTargetContextMenuAt(m_table->viewport()->mapToGlobal(position));
}

namespace {

// Shift+F10, the Menu key, or Windows' own keyboard menu request, whose position is not the current
// row's. The event's type is checked first, and then the checked cast to its class.
bool isKeyboardMenuRequest(const QEvent* event) {
    if (event->type() == QEvent::KeyPress) {
        const auto* key = dynamic_cast<const QKeyEvent*>(event);
        if (key == nullptr) {
            return false;
        }
        const bool menu_key = key->key() == Qt::Key_Menu && key->modifiers() == Qt::NoModifier;
        const bool shift_f10 = key->key() == Qt::Key_F10 && key->modifiers() == Qt::ShiftModifier;
        return menu_key || shift_f10;
    }
    if (event->type() == QEvent::ContextMenu) {
        const auto* request = dynamic_cast<const QContextMenuEvent*>(event);
        return request != nullptr && request->reason() == QContextMenuEvent::Keyboard;
    }
    return false;
}

}  // namespace

bool PartitionManagerPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_table && m_table != nullptr && isKeyboardMenuRequest(event)) {
        showCurrentRowContextMenu();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void PartitionManagerPanel::showCurrentRowContextMenu() {
    // The menu a right-click on the current row opens, at that row.
    const int row = m_table->currentRow();
    QPoint anchor = m_table->viewport()->rect().topLeft();
    if (row >= 0) {
        m_table->selectRow(row);
        const QRect cell = m_table->visualRect(m_table->model()->index(row, ColPartition));
        anchor = QPoint(cell.left() + (cell.height() / kCenteringDivisor), cell.center().y());
    }
    showSelectedTargetContextMenuAt(m_table->viewport()->mapToGlobal(anchor));
}

void PartitionManagerPanel::showSelectedTargetContextMenuAt(const QPoint& global_position) {
    const auto target = selectedTarget();
    QMenu menu(this);
    menu.setAccessibleName(tr("Partition context menu"));

    if (target) {
        switch (target->kind) {
        case PartitionTargetKind::Disk:
            addDiskContextMenuActions(menu);
            break;
        case PartitionTargetKind::Partition:
        case PartitionTargetKind::Volume: {
            addPartitionContextMenuActions(menu);
            break;
        }
        case PartitionTargetKind::Unallocated:
            addUnallocatedContextMenuActions(menu);
            break;
        }
    }
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Properties"),
                          .icon_path = kIconProperties,
                          .enabled = target.has_value(),
                          .disabled_reason =
                              tr("Select a disk, partition, or unallocated region first.")},
                         [this]() { onShowProperties(); });
    menu.exec(global_position);
}

void PartitionManagerPanel::addUnallocatedContextMenuActions(QMenu& menu) {
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Create Partition"), .icon_path = kIconCreate},
                         [this]() { onCreatePartition(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Allocate Free Space To"),
                          .icon_path = kIconResize,
                          .enabled = true,
                          .disabled_reason = tr("Extend the previous partition or move the "
                                                "following partition into this free space.")},
                         [this]() { onAllocateFreeSpace(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Partition Recovery Wizard"), .icon_path = kIconRecovery},
                         [this]() { onPartitionRecoveryWizard(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Data Recovery"),
                          .icon_path = kIconRecovery,
                          .enabled = true,
                          .disabled_reason =
                              tr("Recover files from an image or raw volume/device path.")},
                         [this]() { onDataRecovery(); });
    menu.addSeparator();
}

void PartitionManagerPanel::addPartitionContextMenuActions(QMenu& menu) {
    const auto* partition = selectedPartition();
    addPartitionLayoutContextMenuActions(menu, partition);
    addPartitionFilesystemContextMenuActions(menu, partition);
    addPartitionMaintenanceContextMenuActions(menu, partition);
    addPartitionAdvancedContextMenuActions(menu);
    menu.addSeparator();
}

void PartitionManagerPanel::addPartitionLayoutContextMenuActions(QMenu& menu,
                                                                 const PartitionInfoEx* partition) {
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Explore Partition"),
                                                    kIconProperties,
                                                    partition,
                                                    driveLetterPolicy()),
                         [this]() { onExploreSelected(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Resize/Move Partition"),
                                                    kIconResize,
                                                    partition,
                                                    resizeFilesystemPolicy()),
                         [this]() { onResizePartition(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Extend Partition"),
                                                    kIconResize,
                                                    partition,
                                                    resizeFilesystemPolicy()),
                         [this]() { onExtendPartitionWizard(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Allocate Free Space"), .icon_path = kIconResize},
                         [this]() { onAllocateFreeSpace(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Merge Partitions"), .icon_path = kIconSplit},
                         [this]() { onMergePartitions(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Split Partition"), .icon_path = kIconSplit},
                         [this]() { onSplitPartition(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Copy Partition Wizard"), .icon_path = kIconCopy},
                         [this]() { onCopyPartitionWizard(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Data Recovery"),
                          .icon_path = kIconRecovery,
                          .enabled = true,
                          .disabled_reason =
                              tr("Recover files from an image or raw volume/device path.")},
                         [this]() { onDataRecovery(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Create Partition Image"), .icon_path = kIconCopy},
                         [this]() { onCreateImage(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Delete Partition"), .icon_path = kIconDelete},
                         [this]() { onDeletePartition(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Format Partition"), .icon_path = kIconDisk},
                         [this]() { onFormatPartition(); });
}

void PartitionManagerPanel::addPartitionFilesystemContextMenuActions(
    QMenu& menu, const PartitionInfoEx* partition) {
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Change Drive Letter"), .icon_path = kIconProperties},
                         [this]() { onSetDriveLetter(); });
    const auto change_label = changeLabelAvailability(partition);
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Change Label"),
                          .icon_path = kIconProperties,
                          .enabled = change_label.enabled,
                          .disabled_reason = change_label.reason},
                         [this]() { onSetPartitionLabel(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Convert File System"),
                                                    kIconConvert,
                                                    partition,
                                                    windowsNativePolicy()),
                         [this]() { onConvertFileSystem(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Change Cluster Size"),
                                                    kIconProperties,
                                                    partition,
                                                    windowsNativePolicy()),
                         [this]() { onChangeClusterSize(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Check File System"),
                                                    kIconSurface,
                                                    partition,
                                                    windowsNativePolicy()),
                         [this]() { onCheckFileSystem(); });
    const auto non_native_inspect = nonNativeFilesystemInspectState(selectedPartition());
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Inspect Non-Windows File System"),
                          .icon_path = kIconProperties,
                          .enabled = non_native_inspect.enabled,
                          .disabled_reason = non_native_inspect.reason},
                         [this]() { onInspectNonNativeFileSystem(); });
    const auto non_native_browse = nonNativeFilesystemBrowseState(selectedTarget(),
                                                                  selectedPartition());
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Browse Non-Windows File System"),
                          .icon_path = kIconProperties,
                          .enabled = non_native_browse.enabled,
                          .disabled_reason = non_native_browse.reason},
                         [this]() { onBrowseNonNativeFileSystem(); });
    const auto non_native_check = nonNativeFilesystemCheckState(selectedTarget(),
                                                                selectedPartition());
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Check Non-Windows File System"),
                          .icon_path = kIconSurface,
                          .enabled = non_native_check.enabled,
                          .disabled_reason = non_native_check.reason},
                         [this]() { onCheckNonNativeFileSystem(); });
    const auto apfs_mutation = apfsContainerActionState(selectedPartition());
    addContextMenuAction(menu,
                         this,
                         {.text = tr("APFS Container"),
                          .icon_path = kIconProperties,
                          .enabled = apfs_mutation.enabled,
                          .disabled_reason = apfs_mutation.reason},
                         [this]() { onApfsContainerAction(); });
}

void PartitionManagerPanel::addPartitionMaintenanceContextMenuActions(
    QMenu& menu, const PartitionInfoEx* partition) {
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(
                             tr("TRIM SSD Volume"), kIconAlign, partition, driveLetterPolicy()),
                         [this]() { onOptimizeSsd(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Wipe Partition / Free Space"), .icon_path = kIconWipe},
                         [this]() { onWipeSelected(); });
    // No Scan File Systems here: it is disk-level; this menu's Check File System scans one
    // partition.
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Disk Benchmark"), .icon_path = kIconSurface},
                         [this]() { onOpenDiskBenchmark(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(
                             tr("Space Analyzer"), kIconSurface, partition, driveLetterPolicy()),
                         [this]() { onSpaceAnalyzer(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Hide/Unhide Partition"), .icon_path = kIconProperties},
                         [this]() { onSetPartitionHidden(); });
    addContextMenuAction(menu,
                         this,
                         partitionContextActionSpec(tr("Manage BitLocker"),
                                                    kIconProperties,
                                                    partition,
                                                    driveLetterPolicy()),
                         [this]() { onManageBitLocker(); });
}

void PartitionManagerPanel::addPartitionAdvancedContextMenuActions(QMenu& menu) {
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Set Active/Inactive"), .icon_path = kIconProperties},
                         [this]() { onSetPartitionActive(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Change Partition Type ID"), .icon_path = kIconProperties},
                         [this]() { onSetPartitionTypeId(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Convert Primary/Logical"), .icon_path = kIconConvert},
                         [this]() { onConvertPrimaryLogical(); });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Reformat for New Serial Number"),
                          .icon_path = kIconProperties},
                         [this]() { onChangeVolumeSerialNumber(); });
}

namespace {

/// The disk menu's Convert Dynamic Disk to Basic: grayed out, saying why, for a basic disk.
ContextActionSpec dynamicToBasicMenuSpec(const PartitionDiskInfo* disk) {
    const QString refusal = basicDiskConversionRefusal(disk);
    return {.text = QObject::tr("Convert Dynamic Disk to Basic"),
            .icon_path = kIconConvert,
            .enabled = refusal.isEmpty(),
            .disabled_reason = refusal};
}

}  // namespace

// The three ways to erase a whole disk: a full format, Windows' ReTrim and overwrite, and the
// drive's own firmware sanitize.
void PartitionManagerPanel::addDiskEraseContextMenuActions(QMenu& menu) {
    addContextMenuAction(menu, this, {tr("Wipe Disk"), kIconWipe}, [this]() { onWipeSelected(); });
    addContextMenuAction(menu, this, {tr("Erase SSD (TRIM + Overwrite)"), kIconWipe}, [this]() {
        onSsdSecureErase();
    });
    addContextMenuAction(menu,
                         this,
                         {.text = tr("Sanitize Disk (Firmware Erase)"), .icon_path = kIconWipe},
                         [this] { onSanitizeDisk(); });
}

void PartitionManagerPanel::addDiskContextMenuActions(QMenu& menu) {
    addContextMenuAction(menu, this, {tr("Migrate OS to SSD/HDD Wizard"), kIconOsDrive}, [this]() {
        onMigrateOs();
    });
    addContextMenuAction(menu, this, {tr("Copy Disk Wizard"), kIconDisk}, [this]() {
        onCloneDisk();
    });
    addContextMenuAction(menu, this, {tr("Create Disk Image"), kIconCopy}, [this]() {
        onCreateImage();
    });
    addContextMenuAction(menu, this, {tr("Restore Disk Image"), kIconCopy}, [this]() {
        onRestoreImage();
    });
    addContextMenuAction(menu, this, {tr("Partition Recovery Wizard"), kIconRecovery}, [this]() {
        onPartitionRecoveryWizard();
    });
    addContextMenuAction(menu,
                         this,
                         {tr("Data Recovery"),
                          kIconRecovery,
                          true,
                          tr("Recover files from an image or raw volume/device path.")},
                         [this]() { onDataRecovery(); });
    addContextMenuAction(menu, this, {tr("Quick Partition"), kIconCreate}, [this]() {
        onQuickPartition();
    });
    addContextMenuAction(menu, this, {tr("Convert MBR/GPT"), kIconConvert}, [this]() {
        onConvertStyle();
    });
    addContextMenuAction(menu, this, {tr("Rebuild MBR / Boot Repair"), kIconSurface}, [this]() {
        onRepairBoot();
    });
    // No TRIM entry here: TRIM acts on one mounted volume, so on a disk row it could only ever
    // refuse. The partition menu and the ribbon carry it.
    addDiskEraseContextMenuActions(menu);
    addContextMenuAction(menu, this, {tr("Initialize Disk"), kIconDisk}, [this]() {
        onInitializeDisk();
    });
    addContextMenuAction(menu, this, {tr("Delete All Partitions"), kIconDelete}, [this]() {
        onDeleteAllPartitions();
    });
    addContextMenuAction(menu, this, dynamicToBasicMenuSpec(selectedDisk()), [this]() {
        onConvertDynamicDiskToBasic();
    });
    addContextMenuAction(menu, this, {tr("Scan File Systems"), kIconSurface}, [this]() {
        onSurfaceTest();
    });
    addContextMenuAction(menu, this, {tr("Disk Benchmark"), kIconSurface}, [this]() {
        onOpenDiskBenchmark();
    });
    addContextMenuAction(menu,
                         this,
                         {tr("Space Analyzer"),
                          kIconSurface,
                          false,
                          tr("Select a mounted partition to analyze volume space.")},
                         []() {});
    addContextMenuAction(menu, this, {tr("Disk Defrag"), kIconAlign}, [this]() {
        onOpenOptimizeDrives();
    });
    addContextMenuAction(menu, this, {tr("Make Bootable Media"), kIconOsDrive}, [this]() {
        onOpenBootableMedia();
    });
    menu.addSeparator();
}

void PartitionManagerPanel::onCreatePartition() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Unallocated) {
        showWarningLogged(this,
                          tr("Create Partition"),
                          tr("Select unallocated space before creating a partition."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    PartitionOperationDialog dialog(tr("Create Partition"),
                                    targetIdentityText(target, selectedDisk(), selectedPartition()),
                                    tr("Queued only. Review Pending Operations before Apply."),
                                    this);
    const auto widgets = addCreatePartitionControls(dialog, target->size_bytes, selectedDisk());
    auto update_preview = [&]() {
        updateCreatePartitionPreview(dialog, widgets, target->size_bytes);
    };
    connect(widgets.size_mb, &QSpinBox::valueChanged, &dialog, update_preview);
    connect(widgets.free_before_mb, &QSpinBox::valueChanged, &dialog, update_preview);
    connect(widgets.size_handle, &QSlider::valueChanged, &dialog, [&widgets](int value) {
        widgets.size_mb->setValue(value);
    });
    connect(widgets.location_handle, &QSlider::valueChanged, &dialog, [&widgets](int value) {
        widgets.free_before_mb->setValue(value);
    });
    widgets.size_preview->setInteractiveSegment(
        kSizePreviewCreateRow, true, true, [&widgets](uint64_t offset_bytes, uint64_t size_bytes) {
            widgets.size_mb->setValue(inputMegabytesFromBytes(
                size_bytes, widgets.size_mb->minimum(), widgets.size_mb->maximum()));
            widgets.free_before_mb->setValue(
                inputMegabytesFromBytes(offset_bytes,
                                        widgets.free_before_mb->minimum(),
                                        widgets.free_before_mb->maximum()));
        });
    connect(widgets.partition_type, &QComboBox::currentTextChanged, &dialog, update_preview);
    connect(widgets.file_system, &QComboBox::currentTextChanged, &dialog, update_preview);
    connect(widgets.allocation_unit, &QComboBox::currentTextChanged, &dialog, update_preview);
    connect(widgets.label, &QLineEdit::textChanged, &dialog, update_preview);
    update_preview();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    queueOperation(PartitionOperationType::Create,
                   *target,
                   expected_layout_hash,
                   createPartitionPayload(widgets));
}

void PartitionManagerPanel::onDeletePartition() {
    queueOperation(PartitionOperationType::Delete);
}

void PartitionManagerPanel::onFormatPartition() {
    const auto target = selectedTarget();
    const auto* partition_ptr = selectedPartition();
    if (!target || (partition_ptr == nullptr)) {
        showWarningLogged(this, tr("Format Partition"), tr("Select a partition before format."));
        return;
    }
    // Copy the partition by value: a background inventory refresh can complete during the modal
    // dialog's nested event loop and replace the controller's inventory, dangling any pointer
    // into it. The local copy outlives exec(), so the payload built afterward stays valid.
    const PartitionInfoEx partition = *partition_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    PartitionOperationDialog dialog(tr("Format Partition"),
                                    targetIdentityText(target, selectedDisk(), &partition),
                                    tr("Format destroys files. Queued only until Apply."),
                                    this);
    const FormatPartitionWidgets widgets = addFormatPartitionControls(dialog, partition);
    connectFormatPartitionControls(dialog, widgets);
    updateFormatPartitionPreview(dialog, widgets);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    queueOperation(PartitionOperationType::Format,
                   *target,
                   expected_layout_hash,
                   formatPartitionPayload(widgets, partition));
}

void PartitionManagerPanel::onSetDriveLetter() {
    const auto target = selectedTarget();
    if (!target) {
        Q_EMIT statusMessage(tr("Select a target first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    bool ok = false;
    const QString letter =
        QInputDialog::getText(
            this, tr("Drive Letter"), tr("New drive letter:"), QLineEdit::Normal, QString(), &ok)
            .left(1)
            .toUpper();
    if (ok && !letter.isEmpty()) {
        queueOperation(PartitionOperationType::SetDriveLetter,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("new_drive_letter"), letter));
    }
}

void PartitionManagerPanel::onSetPartitionLabel() {
    const auto target = selectedTarget();
    const auto* partition = selectedPartition();
    // APFS volumes carry no Windows drive letter and rename through the certified COW
    // volume-label commit, so route any writable APFS volume before the Windows path.
    if (apfsVolumeLabelMutationState(partition).enabled) {
        onChangeApfsVolumeLabel();
        return;
    }
    if (!target || (partition == nullptr) || !partition->volume ||
        partition->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Change Label"),
                          tr("Select a mounted partition before changing its label."));
        return;
    }
    const auto availability = partitionActionAvailability(partition, windowsNativePolicy());
    if (!availability.enabled) {
        showWarningLogged(this, tr("Change Label"), availability.reason);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    bool ok = false;
    const QString label = QInputDialog::getText(this,
                                                tr("Change Label"),
                                                tr("New partition label:"),
                                                QLineEdit::Normal,
                                                partition->volume->label,
                                                &ok);
    if (ok) {
        queueOperation(PartitionOperationType::SetPartitionLabel,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("label"), label));
    }
}

void PartitionManagerPanel::onChangeApfsVolumeLabel() {
    const auto target = selectedTarget();
    const auto* partition = selectedPartition();
    const auto state = apfsVolumeLabelMutationState(partition);
    if (!target || !state.enabled) {
        showWarningLogged(this, tr("Change Label"), state.reason);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const QString current = (partition != nullptr) && partition->volume ? partition->volume->label
                                                                        : QString();
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("Change Label"), tr("New APFS volume name:"), QLineEdit::Normal, current, &ok);
    if (!ok) {
        return;
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        showWarningLogged(this, tr("Change Label"), tr("An APFS volume name cannot be empty."));
        return;
    }
    queueOperation(PartitionOperationType::ApfsChangeVolumeLabel,
                   *target,
                   expected_layout_hash,
                   apfsVolumeLabelPayload(state, trimmed));
}

void PartitionManagerPanel::onExploreSelected() {
    const auto* partition = selectedPartition();
    if ((partition == nullptr) || !partition->volume || partition->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Explore Partition"),
                          tr("Select a mounted partition with a drive letter first."));
        return;
    }

    const QString location = QStringLiteral("%1:\\").arg(partition->volume->drive_letter.left(1));
    if (auto opened = sak::openLocalPathInShell(location); !opened) {
        Q_EMIT statusMessage(tr("Could not open selected partition"), sak::kTimerStatusDefaultMs);
        sak::showOpenFailureLogged(this, opened.error());
    }
}

namespace {

// A drive a technician can pull out: one Windows calls removable, or one on a bus whose drives are
// unplugged (a USB hard drive calls itself fixed).
bool diskCanBeUnplugged(const PartitionDiskInfo* disk) {
    if (disk == nullptr) {
        return false;
    }
    const QString bus = disk->bus_type.trimmed().toUpper();
    return disk->is_removable || bus == QStringLiteral("USB") || bus == QStringLiteral("SD") ||
           bus == QStringLiteral("MMC") || bus == QStringLiteral("1394");
}

}  // namespace

void PartitionManagerPanel::onCheckFileSystem() {
    const auto availability = partitionActionAvailability(selectedPartition(),
                                                          windowsNativePolicy());
    if (!availability.enabled) {
        showWarningLogged(this, tr("Check File System"), availability.reason);
        return;
    }
    // A drive removed right after an online scan can crash Windows (volsnap, 2026-11-12). The
    // script waits after the scan; the result also says to wait, for a drive that can be pulled.
    const bool unpluggable = diskCanBeUnplugged(selectedDisk());
    m_unplug_note_pending = runReadOnlyOperation(PartitionOperationType::CheckFileSystem) &&
                            unpluggable;
}

void PartitionManagerPanel::onInspectNonNativeFileSystem() {
    const auto* partition = selectedPartition();
    const auto state = nonNativeFilesystemInspectState(partition);
    if (!state.enabled || (partition == nullptr) || !partition->volume) {
        showWarningLogged(this, tr("Inspect Non-Windows File System"), state.reason);
        return;
    }

    QVector<PropertyRow> rows;
    appendFilesystemInspectionRows(&rows,
                                   selectedDisk(),
                                   *partition,
                                   nonNativeFilesystemTargetPath(selectedTarget(), partition));
    showPropertiesDialog(this, tr("Inspect %1 File System").arg(state.file_system), rows);
    Q_EMIT statusMessage(tr("Reviewed read-only %1 metadata").arg(state.file_system),
                         sak::kTimerStatusDefaultMs);
}

void PartitionManagerPanel::onBrowseNonNativeFileSystem() {
    const auto state = nonNativeFilesystemBrowseState(selectedTarget(), selectedPartition());
    if (!state.enabled) {
        showWarningLogged(this, tr("Browse Non-Windows File System"), state.reason);
        return;
    }

    const auto request = showNonNativeBrowseRequestDialog(this, state);
    if (!request.has_value() || request->target_path.isEmpty()) {
        Q_EMIT statusMessage(tr("Filesystem browse canceled"), sak::kTimerStatusDefaultMs);
        return;
    }

    const auto result = browseNonNativeFileSystem(this, state, *request);
    if (!result.blockers.isEmpty()) {
        showWarningLogged(this,
                          tr("Browse Non-Windows File System"),
                          result.blockers.join(QStringLiteral("\n")));
        return;
    }
    Q_EMIT statusMessage(tr("Listed %1 read-only filesystem entries").arg(result.entries),
                         sak::kTimerStatusDefaultMs);
}

enum class NonNativeCheckActionKind {
    QueueRepair,
    StatusOnly,
    RunReadOnlyTool,
};

struct NonNativeCheckAction {
    NonNativeCheckActionKind kind{NonNativeCheckActionKind::StatusOnly};
    QJsonObject payload{};
    QString target_path{};
    QString status{};
};

static QString metadataConsistencyStatusText(const NonNativeFilesystemCheckState& state) {
    if (hasMetadataSanityWarnings(state.metadata_details)) {
        return QObject::tr("Reviewed %1 metadata warnings from the last disk scan")
            .arg(state.file_system);
    }
    return QObject::tr("Reviewed %1 metadata from the last disk scan").arg(state.file_system);
}

static void showMetadataConsistencyWithStatus(QWidget* parent,
                                              const NonNativeFilesystemCheckState& state,
                                              QString* status) {
    showMetadataConsistencyDialog(parent, state);
    *status = metadataConsistencyStatusText(state);
}

static std::optional<QString> showImmediateMetadataCheck(
    QWidget* parent, const NonNativeFilesystemCheckState& state) {
    if (!state.internal_metadata_check || state.repair_available) {
        return std::nullopt;
    }
    QString status;
    showMetadataConsistencyWithStatus(parent, state, &status);
    return status;
}

static QJsonObject nonNativeRepairPayload(const NonNativeFilesystemCheckState& state,
                                          const NonNativeFilesystemCheckRequest& request) {
    return QJsonObject{{QStringLiteral("non_native_file_system_tool"), true},
                       {QStringLiteral("file_system"), state.file_system},
                       {QStringLiteral("target_path"), request.target_path},
                       {QStringLiteral("target_wipe_confirmed"), request.destructive_confirmed}};
}

static QString showHfsConsistencyWithStatus(QWidget* parent,
                                            const NonNativeFilesystemCheckState& state) {
    const auto result = showHfsConsistencyDialog(parent, state);
    if (result.ok) {
        return QObject::tr("Reviewed %1 catalog and attribute keys").arg(state.file_system);
    }
    return QObject::tr("Reviewed %1 catalog/attribute blockers").arg(state.file_system);
}

static NonNativeCheckAction resolveNonNativeCheckAction(
    QWidget* parent,
    const NonNativeFilesystemCheckState& state,
    const NonNativeFilesystemCheckRequest& request) {
    if (request.mode == PartitionFileSystemToolRunner::repairOperation()) {
        return {.kind = NonNativeCheckActionKind::QueueRepair,
                .payload = nonNativeRepairPayload(state, request)};
    }
    if (nonNativeCheckHfsCatalogMode(request.mode)) {
        return {.kind = NonNativeCheckActionKind::StatusOnly,
                .payload = {},
                .target_path = {},
                .status = showHfsConsistencyWithStatus(parent, state)};
    }
    if (state.internal_metadata_check) {
        QString status;
        showMetadataConsistencyWithStatus(parent, state, &status);
        return {.kind = NonNativeCheckActionKind::StatusOnly,
                .payload = {},
                .target_path = {},
                .status = status};
    }
    return {.kind = NonNativeCheckActionKind::RunReadOnlyTool,
            .payload = {},
            .target_path = request.target_path};
}

struct ApfsContainerActionDialogWidgets {
    PartitionOperationDialog* dialog{nullptr};
    QComboBox* mode{nullptr};
    QLineEdit* name{nullptr};
    QCheckBox* confirm{nullptr};
    uint64_t partition_size_bytes{0};
};

struct ApfsContainerActionRequest {
    PartitionOperationType type{};
    QString name;
};

std::optional<PartitionOperationType> apfsMutationTypeForMode(const QString& mode) {
    static const QHash<QString, PartitionOperationType> kModes = {
        {QString::fromLatin1(kApfsSnapshotCreateMode), PartitionOperationType::ApfsSnapshotCreate},
        {QString::fromLatin1(kApfsSnapshotDeleteMode), PartitionOperationType::ApfsSnapshotDelete},
        {QString::fromLatin1(kApfsSnapshotRevertMode), PartitionOperationType::ApfsSnapshotRevert},
        {QString::fromLatin1(kApfsResizeContainerMode),
         PartitionOperationType::ApfsResizeContainer},
    };
    const auto it = kModes.constFind(mode);
    return it == kModes.cend() ? std::nullopt : std::make_optional(*it);
}

static bool apfsMutationIsSnapshot(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsSnapshotCreate ||
           type == PartitionOperationType::ApfsSnapshotDelete ||
           type == PartitionOperationType::ApfsSnapshotRevert;
}

static bool apfsMutationIsResize(PartitionOperationType type) {
    return type == PartitionOperationType::ApfsResizeContainer;
}

static QString apfsMutationPreview(PartitionOperationType type,
                                   const QString& name,
                                   uint64_t partition_size_bytes) {
    switch (type) {
    case PartitionOperationType::ApfsSnapshotCreate:
        return QObject::tr("Queue APFS snapshot create named %1.").arg(name);
    case PartitionOperationType::ApfsSnapshotDelete:
        return QObject::tr("Queue APFS snapshot delete of %1.").arg(name);
    case PartitionOperationType::ApfsSnapshotRevert:
        return QObject::tr("Queue APFS revert to snapshot %1.").arg(name);
    case PartitionOperationType::ApfsResizeContainer:
        return QObject::tr(
                   "Queue APFS container resize to fill the partition (target %1). "
                   "Requires a writable copy-on-write container that does not already fill it.")
            .arg(formatPartitionBytes(partition_size_bytes));
    default:
        return {};
    }
}

static QString apfsMutationNamePlaceholder(PartitionOperationType type) {
    if (apfsMutationIsSnapshot(type)) {
        return QObject::tr("Snapshot name");
    }
    return QObject::tr("(not used for resize)");
}

static QString apfsMutationEmptyNamePreview(PartitionOperationType type) {
    if (apfsMutationIsSnapshot(type)) {
        return QObject::tr("(snapshot)");
    }
    return QObject::tr("(container)");
}

static bool apfsMutationDialogCanAccept(const ApfsContainerActionDialogWidgets& widgets,
                                        PartitionOperationType type,
                                        const QString& name) {
    // Resize takes no name; snapshot modes need one.
    const bool has_name = apfsMutationIsResize(type) || !name.isEmpty();
    return has_name && widgets.confirm->isChecked();
}

static void syncApfsContainerActionDialog(const ApfsContainerActionDialogWidgets& widgets) {
    const auto type = apfsMutationTypeForMode(widgets.mode->currentData().toString());
    if (!type.has_value()) {
        widgets.name->setEnabled(false);
        widgets.dialog->formLayout()->setRowVisible(widgets.name, false);
        widgets.dialog->setAcceptEnabled(false);
        widgets.dialog->setPreviewText(QObject::tr("Unsupported APFS container action."));
        return;
    }
    const bool resize_mode = apfsMutationIsResize(*type);
    widgets.name->setEnabled(!resize_mode);
    // Hide the whole "Name:" row (label included) when the mode takes no name.
    widgets.dialog->formLayout()->setRowVisible(widgets.name, !resize_mode);
    widgets.name->setPlaceholderText(apfsMutationNamePlaceholder(*type));
    const QString name = widgets.name->text().trimmed();
    widgets.dialog->setAcceptEnabled(apfsMutationDialogCanAccept(widgets, *type, name));
    widgets.dialog->setPreviewText(
        apfsMutationPreview(*type,
                            name.isEmpty() ? apfsMutationEmptyNamePreview(*type) : name,
                            widgets.partition_size_bytes));
}

static void populateApfsContainerActionModes(QComboBox* mode) {
    mode->setAccessibleName(QObject::tr("APFS container action mode"));
    mode->addItem(QObject::tr("Create snapshot"), QString::fromLatin1(kApfsSnapshotCreateMode));
    mode->addItem(QObject::tr("Delete snapshot"), QString::fromLatin1(kApfsSnapshotDeleteMode));
    mode->addItem(QObject::tr("Revert to snapshot"), QString::fromLatin1(kApfsSnapshotRevertMode));
    mode->addItem(QObject::tr("Resize container to fill partition"),
                  QString::fromLatin1(kApfsResizeContainerMode));
}

static void connectApfsContainerActionDialog(PartitionOperationDialog& dialog,
                                             const ApfsContainerActionDialogWidgets& widgets) {
    auto update_preview = [widgets]() {
        syncApfsContainerActionDialog(widgets);
    };
    QObject::connect(widgets.mode, &QComboBox::currentTextChanged, &dialog, update_preview);
    QObject::connect(widgets.name, &QLineEdit::textChanged, &dialog, update_preview);
    QObject::connect(widgets.confirm, &QCheckBox::toggled, &dialog, update_preview);
    syncApfsContainerActionDialog(widgets);
}

static std::optional<ApfsContainerActionRequest> showApfsContainerActionDialog(
    QWidget* parent, const ApfsContainerActionState& state) {
    PartitionOperationDialog dialog(QObject::tr("APFS Container"),
                                    state.target_path,
                                    QObject::tr("Queue an APFS container action."),
                                    parent);
    auto* mode = new QComboBox(&dialog);
    populateApfsContainerActionModes(mode);

    auto* name = new QLineEdit(&dialog);
    name->setAccessibleName(QObject::tr("APFS container action name"));
    auto* confirm = new QCheckBox(
        QObject::tr("I understand this writes the requested change directly to the selected APFS "
                    "container on Apply."),
        &dialog);
    nameConfirmationBox(confirm, QObject::tr("Confirm APFS container action"));

    dialog.formLayout()->addRow(QObject::tr("Action:"), mode);
    dialog.formLayout()->addRow(QObject::tr("Name:"), name);
    dialog.formLayout()->addRow(QString(), confirm);

    const ApfsContainerActionDialogWidgets widgets{.dialog = &dialog,
                                                   .mode = mode,
                                                   .name = name,
                                                   .confirm = confirm,
                                                   .partition_size_bytes =
                                                       state.partition_size_bytes};
    connectApfsContainerActionDialog(dialog, widgets);

    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }

    const auto type = apfsMutationTypeForMode(mode->currentData().toString());
    if (!type.has_value()) {
        return std::nullopt;
    }
    return ApfsContainerActionRequest{.type = *type, .name = name->text().trimmed()};
}

static QJsonObject apfsContainerActionPayload(const ApfsContainerActionState& state,
                                              const ApfsContainerActionRequest& request) {
    QJsonObject payload = apfsContainerBasePayload(state.target_path);
    if (apfsMutationIsSnapshot(request.type)) {
        payload[QStringLiteral("apfs_snapshot_name")] = request.name;
    }
    return payload;
}

void PartitionManagerPanel::onCheckNonNativeFileSystem() {
    const auto target = selectedTarget();
    const auto* partition = selectedPartition();
    const auto state = nonNativeFilesystemCheckState(target, partition);
    if (!target || !state.enabled) {
        showWarningLogged(this, tr("Check Non-Windows File System"), state.reason);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const auto immediate_status = showImmediateMetadataCheck(this, state);
    if (immediate_status.has_value()) {
        Q_EMIT statusMessage(*immediate_status, sak::kTimerStatusDefaultMs);
        return;
    }

    const auto request =
        showNonNativeCheckRequestDialog(this, state, nonNativeFilesystemWriteTargetPath(partition));
    if (!request.has_value()) {
        Q_EMIT statusMessage(tr("Filesystem check canceled"), sak::kTimerStatusDefaultMs);
        return;
    }

    const auto action = resolveNonNativeCheckAction(this, state, *request);
    if (action.kind == NonNativeCheckActionKind::QueueRepair) {
        queueOperation(
            PartitionOperationType::CheckFileSystem, *target, expected_layout_hash, action.payload);
        return;
    }
    if (action.kind == NonNativeCheckActionKind::StatusOnly) {
        Q_EMIT statusMessage(action.status, sak::kTimerStatusDefaultMs);
        return;
    }
    m_controller->runReadOnlyFileSystemCheck(state.file_system, action.target_path);
}

void PartitionManagerPanel::onApfsContainerAction() {
    const auto target = selectedTarget();
    const auto* partition = selectedPartition();
    const auto state = apfsContainerActionState(partition);
    if (!target || !state.enabled) {
        showWarningLogged(this, tr("APFS Container"), state.reason);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    const auto request = showApfsContainerActionDialog(this, state);
    if (!request.has_value()) {
        Q_EMIT statusMessage(tr("APFS container action canceled"), sak::kTimerStatusDefaultMs);
        return;
    }

    queueOperation(
        request->type, *target, expected_layout_hash, apfsContainerActionPayload(state, *request));
}

void PartitionManagerPanel::onSurfaceTest() {
    // Disk-level only; the ribbon and menus offer it for a disk. A stale or scripted call with a
    // partition selected is pointed at the per-partition action instead.
    const auto target = selectedTarget();
    if (target && target->kind != PartitionTargetKind::Disk) {
        Q_EMIT statusMessage(tr("Scan File Systems scans a whole disk; use Check File System "
                                "for one partition"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    runReadOnlyOperation(PartitionOperationType::SurfaceTest);
}

bool PartitionManagerPanel::runReadOnlyOperation(PartitionOperationType type) {
    // A scan changes nothing, so it runs now rather than waiting in the Apply queue behind a
    // review dialog. The controller re-checks that the type is read-only and refuses otherwise.
    if (queueMutationBlockedByRunningOperation()) {
        return false;
    }
    const auto target = selectedTarget();
    if (!target) {
        Q_EMIT statusMessage(tr("Select a target first"), sak::kTimerStatusDefaultMs);
        return false;
    }
    return m_controller->runReadOnlyOperation(type, *target);
}

void PartitionManagerPanel::onSpaceAnalyzer() {
    const auto* partition = selectedPartition();
    if ((partition == nullptr) || !partition->volume || partition->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Space Analyzer"),
                          tr("Select a mounted partition with a drive letter first."));
        return;
    }

    const QString drive_letter = partition->volume->drive_letter.left(1).toUpper();
    const QString root_path = QStringLiteral("%1:/").arg(drive_letter);
    showSpaceAnalyzerDialog(this, root_path, tr("Space Analyzer - %1:").arg(drive_letter));
    Q_EMIT statusMessage(tr("Space Analyzer closed"), sak::kTimerStatusDefaultMs);
}

void PartitionManagerPanel::onOpenDiskBenchmark() {
    Q_EMIT openBenchmarkRequested();
}

void PartitionManagerPanel::onOpenBootableMedia() {
    Q_EMIT openImageFlasherRequested();
}

void PartitionManagerPanel::onSetPartitionHidden() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Partition) {
        showWarningLogged(this,
                          tr("Hide/Unhide Partition"),
                          tr("Select a partition before changing hidden state."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    QStringList choices{tr("Hide"), tr("Unhide")};
    bool ok = false;
    const QString choice = QInputDialog::getItem(
        this, tr("Hide/Unhide Partition"), tr("Action:"), choices, 0, false, &ok);
    if (ok) {
        queueOperation(PartitionOperationType::SetPartitionHidden,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("hidden"), choice == choices.first()));
    }
}

void PartitionManagerPanel::onSetPartitionActive() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Partition) {
        showWarningLogged(this,
                          tr("Set Active/Inactive"),
                          tr("Select an MBR partition before changing active state."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    QStringList choices{tr("Active"), tr("Inactive")};
    bool ok = false;
    const QString choice = QInputDialog::getItem(
        this, tr("Set Active/Inactive"), tr("Action:"), choices, 0, false, &ok);
    if (ok) {
        queueOperation(PartitionOperationType::SetPartitionActive,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("active"), choice == choices.first()));
    }
}

void PartitionManagerPanel::onSetPartitionTypeId() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Partition) {
        showWarningLogged(this,
                          tr("Change Partition Type ID"),
                          tr("Select a partition before changing its type ID."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    // As the disk's table holds a type: one byte in hex on MBR (as diskpart's SET ID reads it),
    // a GUID on GPT.
    const auto* disk = selectedDisk();
    const QString table = disk == nullptr ? QString() : disk->partition_style.trimmed().toUpper();
    const QString prompt =
        table == QStringLiteral("MBR")
            ? tr("New MBR type, one byte in hex, such as 07 (NTFS, exFAT) or 83 (Linux); 83, "
                 "0x83 and 83h all mean 83:")
        // The example GUID on a line of its own: run into the sentence, the prompt broke it at
        // a hyphen (the capture of 1db87df4). Plain hyphens, so a copy of it is the GUID.
        : table == QStringLiteral("GPT")
            ? tr("New GPT type GUID, such as the basic data type:\n"
                 "{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}")
            : tr("New MBR type (one byte in hex, such as 83) or GPT type GUID:");
    QInputDialog prompt_dialog(this);
    prompt_dialog.setWindowTitle(tr("Change Partition Type ID"));
    prompt_dialog.setLabelText(prompt);
    prompt_dialog.setInputMode(QInputDialog::TextInput);
    // The example can be selected and copied into the field, and is never wrapped: a wrapped
    // label breaks a GUID at its hyphens, and unwrapped, the dialog is never narrower than it.
    // QInputDialog wraps its label when it first lays itself out, so it is laid out first.
    (void)prompt_dialog.minimumSizeHint();
    for (auto* label : prompt_dialog.findChildren<QLabel*>()) {
        label->setWordWrap(false);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    }
    const bool ok = prompt_dialog.exec() == QDialog::Accepted;
    const QString type_id = prompt_dialog.textValue();
    if (ok && !type_id.trimmed().isEmpty()) {
        queueOperation(PartitionOperationType::SetPartitionTypeId,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("type_id"), type_id.trimmed()));
    }
}

void PartitionManagerPanel::onManageBitLocker() {
    manageBitLocker(true);
}

bool PartitionManagerPanel::startBitLockerReadWithAdministratorRights(
    const PartitionTarget& target, const PartitionVolumeInfo& volume) {
    if (volume.bitlocker_state_known || !volume.administrator_state_pending) {
        return false;
    }
    // A scan without administrator rights cannot read BitLocker, and this dialog is about nothing
    // else, so opening it reads the state the way Apply would: one UAC prompt.
    m_bitlocker_read_target = target;
    if (!m_controller->refreshInventoryWithAdministratorRights()) {
        m_bitlocker_read_target.reset();
        return false;
    }
    Q_EMIT statusMessage(tr("Reading BitLocker state with administrator rights..."),
                         sak::kTimerStatusDefaultMs);
    return true;
}

void PartitionManagerPanel::reopenBitLockerAfterAdministratorRead() {
    if (!m_bitlocker_read_target) {
        return;
    }
    const PartitionTarget target = *m_bitlocker_read_target;
    m_bitlocker_read_target.reset();
    // After the scan has finished, not inside its signal: until then the panel is still busy and
    // has no selection to open the dialog for.
    QTimer::singleShot(0, this, [this, target]() {
        selectTargetInTable(target);
        manageBitLocker(false);
    });
}

void PartitionManagerPanel::manageBitLocker(bool may_read_with_administrator_rights) {
    const auto target = selectedTarget();
    const auto selection = copyPartitionSelection(selectedDisk(), selectedPartition());
    const auto* disk = optionalValuePointer(selection.disk);
    const auto* partition = optionalValuePointer(selection.partition);
    const auto* volume = optionalValuePointer(selection.volume);
    if (may_read_with_administrator_rights && target && volume != nullptr &&
        startBitLockerReadWithAdministratorRights(*target, *volume)) {
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const QStringList commands = bitLockerCommandLines(volume);
    const auto action = showBitLockerDialog(
        this, bitLockerRows(disk, partition), commands, bitLockerActionsFor(volume));
    if (action == BitLockerDialogAction::None) {
        Q_EMIT statusMessage(tr("Reviewed BitLocker status"), sak::kTimerStatusDefaultMs);
        return;
    }
    if (!target || volume == nullptr) {
        Q_EMIT statusMessage(tr("Select a BitLocker volume first"), sak::kTimerStatusDefaultMs);
        return;
    }

    const QString mount_point = bitLockerMountPoint(volume);
    if (action == BitLockerDialogAction::Unlock) {
        queueBitLockerUnlock(*target, expected_layout_hash, mount_point);
        return;
    }
    queueOperation(bitLockerOperationType(action),
                   *target,
                   expected_layout_hash,
                   driveLetterPayload(mount_point));
}

void PartitionManagerPanel::queueBitLockerUnlock(const PartitionTarget& target,
                                                 const QString& expected_layout_hash,
                                                 const QString& mount_point) {
    bool ok = false;
    const QString recovery_password = QInputDialog::getText(this,
                                                            tr("Unlock BitLocker"),
                                                            tr("Recovery password:"),
                                                            QLineEdit::Password,
                                                            QString(),
                                                            &ok);
    if (!ok || recovery_password.trimmed().isEmpty()) {
        Q_EMIT statusMessage(tr("BitLocker unlock canceled"), sak::kTimerStatusDefaultMs);
        return;
    }
    queueOperation(PartitionOperationType::BitLockerUnlock,
                   target,
                   expected_layout_hash,
                   bitLockerUnlockPayload(mount_point, recovery_password));
}

void PartitionManagerPanel::onOpenOptimizeDrives() {
    const auto target = selectedTarget();
    const auto selection = copyPartitionSelection(selectedDisk(), selectedPartition());
    const auto* disk = optionalValuePointer(selection.disk);
    const auto* partition = optionalValuePointer(selection.partition);
    const auto* volume = optionalValuePointer(selection.volume);
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const QStringList commands = optimizeCommandLines(disk, volume);
    const bool can_queue = volume != nullptr && !optimizeMountPoint(volume).isEmpty();
    const auto action = showOptimizeDrivesDialog(this,
                                                 {.rows = optimizeRows(disk, partition),
                                                  .command_lines = commands,
                                                  .can_queue = can_queue,
                                                  .ssd_mode = diskLooksSsd(disk),
                                                  .hdd_mode = diskLooksHdd(disk) ||
                                                              diskMediaUnknownUntilApply(disk)});
    if (action == OptimizeDialogAction::None) {
        Q_EMIT statusMessage(tr("Reviewed disk optimization guidance"), sak::kTimerStatusDefaultMs);
        return;
    }
    if (!target || volume == nullptr) {
        Q_EMIT statusMessage(tr("Select a mounted volume first"), sak::kTimerStatusDefaultMs);
        return;
    }

    queueOperation(action == OptimizeDialogAction::Defrag ? PartitionOperationType::DefragVolume
                                                          : PartitionOperationType::OptimizeSsd,
                   *target,
                   expected_layout_hash,
                   driveLetterPayload(optimizeMountPoint(volume)));
}

void PartitionManagerPanel::onSsdSecureErase() {
    const auto selected = selectedTarget();
    const auto selection = copyPartitionSelection(selectedDisk(), selectedPartition());
    const auto* disk = optionalValuePointer(selection.disk);
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const bool queue_requested =
        showSecureEraseDialog(this, secureEraseRows(disk), canQueueSsdSecureErase(disk));
    if (!queue_requested) {
        Q_EMIT statusMessage(tr("Reviewed SSD erase readiness"), sak::kTimerStatusDefaultMs);
        return;
    }
    if (!selected || selected->kind != PartitionTargetKind::Disk || disk == nullptr) {
        Q_EMIT statusMessage(tr("Select an SSD/NVMe disk first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const QString expected = QStringLiteral("ERASE DISK %1").arg(disk->disk_number.value());
    bool ok = false;
    const QString typed = QInputDialog::getText(this,
                                                tr("Erase SSD (TRIM + Overwrite)"),
                                                tr("Type %1 to queue:").arg(expected),
                                                QLineEdit::Normal,
                                                QString(),
                                                &ok)
                              .trimmed()
                              .toUpper();
    if (!ok || typed != expected) {
        Q_EMIT statusMessage(tr("SSD erase queue canceled"), sak::kTimerStatusDefaultMs);
        return;
    }

    queueOperation(
        PartitionOperationType::WipeDisk, *selected, expected_layout_hash, ssdSecureErasePayload());
}

void PartitionManagerPanel::onInitializeDisk() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Disk) {
        showWarningLogged(this, tr("Initialize Disk"), tr("Select a disk before initializing."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    QStringList styles{QStringLiteral("GPT"), QStringLiteral("MBR")};
    bool ok = false;
    // The prompt names the disk it erases: a disk-wide change asked without saying which disk.
    const QString partition_scheme =
        QInputDialog::getItem(this,
                              tr("Initialize Disk %1").arg(target->disk_number.value()),
                              tr("Partition style for Disk %1:").arg(target->disk_number.value()),
                              styles,
                              0,
                              false,
                              &ok);
    if (ok) {
        queueOperation(PartitionOperationType::InitializeDisk,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("target_style"), partition_scheme));
    }
}

void PartitionManagerPanel::onDeleteAllPartitions() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Disk) {
        showWarningLogged(this,
                          tr("Delete All Partitions"),
                          tr("Select a disk before deleting partitions."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const auto result = showQuestionLogged(
        this,
        tr("Delete All Partitions"),
        tr("Queue deletion of every partition on Disk %1? This is destructive and still requires "
           "Apply before execution.")
            .arg(target->disk_number.value()),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (result == QMessageBox::Yes) {
        // Bind the disk target confirmed above so a mid-modal reselection cannot retarget the
        // delete-all onto a different disk.
        queueOperation(PartitionOperationType::DeleteAllPartitions, *target, expected_layout_hash);
    }
}

void PartitionManagerPanel::onResizePartition() {
    const auto target = selectedTarget();
    const auto* disk_ptr = selectedDisk();
    const auto* partition_ptr = selectedPartition();
    if (missingResizeSelection(target, disk_ptr, partition_ptr)) {
        showWarningLogged(this, tr("Resize Partition"), tr("Select a partition before resizing."));
        return;
    }
    const auto availability = partitionActionAvailability(partition_ptr, resizeFilesystemPolicy());
    if (!availability.enabled) {
        showWarningLogged(this, tr("Resize Partition"), availability.reason);
        return;
    }
    // Copy disk/partition by value: a background inventory refresh during the modal's nested
    // event loop can replace the controller's inventory and dangle these pointers. The local
    // copies outlive exec() and the payload built afterward.
    const PartitionDiskInfo disk = *disk_ptr;
    const PartitionInfoEx partition = *partition_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    PartitionOperationDialog dialog(tr("Resize/Move Partition"),
                                    targetIdentityText(target, &disk, &partition),
                                    resizeDialogNote(partition),
                                    this);
    const auto widgets = addResizePartitionControls(
        dialog, disk, partition, adjacentFreeBytesAfter(&disk, &partition));
    connectResizePartitionControls(dialog, widgets);
    updateResizePartitionPreview(dialog, widgets);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString unchanged_status = unchangedResizeStatus(widgets, partition);
    if (!unchanged_status.isEmpty()) {
        Q_EMIT statusMessage(unchanged_status, sak::kTimerStatusDefaultMs);
        return;
    }
    if (selectedResizeMode(widgets) == moveStartResizeMode()) {
        const auto backup_availability = resizeMoveBackupAvailability(widgets);
        if (!backup_availability.enabled || !widgets.confirmation->isChecked()) {
            showWarningLogged(this,
                              tr("Resize Partition"),
                              backup_availability.enabled
                                  ? tr("Confirm backup and restore before queueing the move.")
                                  : backup_availability.reason);
            return;
        }
    }

    queueOperation(resizeOperationType(widgets),
                   *target,
                   expected_layout_hash,
                   resizePartitionPayload(widgets, partition));
}

bool PartitionManagerPanel::queueUnallocatedFreeSpace(const PartitionTarget& target,
                                                      const PartitionDiskInfo& disk,
                                                      const QString& expected_layout_hash) {
    const auto choices = freeSpaceAllocationChoices(partitionBeforeRegion(&disk, target),
                                                    partitionAfterRegion(&disk, target));
    if (choices.isEmpty()) {
        showWarningLogged(this,
                          tr("Allocate Free Space"),
                          tr("Selected free space is not adjacent to a partition."));
        return false;
    }

    PartitionOperationDialog dialog(
        tr("Allocate Free Space To"),
        targetIdentityText(target, &disk, nullptr),
        tr("Queues adjacent online resize when free space follows a partition, or offline "
           "backup/delete/recreate/restore when free space precedes a partition."),
        this);
    const auto widgets = addFreeSpaceAllocationControls(dialog, choices, target.size_bytes);
    connectBackupBrowse(dialog, widgets.backup, tr("Allocate Free Space Backup Directory"));
    auto update_preview = [&]() {
        updateFreeSpaceAllocationPreview(dialog, widgets, disk);
    };
    connect(widgets.target_partition, &QComboBox::currentIndexChanged, &dialog, update_preview);
    connect(widgets.amount_mb, &QSpinBox::valueChanged, &dialog, update_preview);
    connect(widgets.amount_handle, &QSlider::valueChanged, &dialog, [widgets](int value) {
        widgets.amount_mb->setValue(value);
    });
    connect(widgets.backup.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    connect(widgets.backup.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    update_preview();
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }

    const auto choice = selectedFreeSpaceChoice(widgets);
    const auto* partition = selectedFreeSpacePartition(widgets, disk);
    const uint64_t amount_bytes = selectedFreeSpaceAllocationBytes(widgets);
    if (!freeSpaceSelectionCanQueue(choice, partition, widgets, amount_bytes)) {
        showWarningLogged(this,
                          tr("Allocate Free Space"),
                          tr("Backup and confirmation are no longer valid; nothing was queued."));
        return false;
    }

    // Route through the panel wrapper, not the controller directly: it re-runs the central
    // running-operation guard after the modal (an Apply can start during the dialog's nested
    // event loop) instead of mutating the queue the executor is consuming.
    queueOperation(
        choice.move_partition_start ? PartitionOperationType::MovePartition
                                    : PartitionOperationType::Resize,
        partitionIdentityTarget(*partition),
        expected_layout_hash,
        choice.move_partition_start
            ? freeSpaceMovePayload(*partition, amount_bytes, backupRestoreChoices(widgets.backup))
            : freeSpaceResizePayload(*partition, target.size_bytes, amount_bytes));
    return true;
}

bool PartitionManagerPanel::queueAdjacentDonorFreeSpace(const PartitionTarget& target,
                                                        const PartitionDiskInfo& disk,
                                                        const PartitionInfoEx& partition,
                                                        const QString& expected_layout_hash) {
    const auto* donor = adjacentDonorPartitionAfter(&disk, &partition);
    if (donor == nullptr) {
        showWarningLogged(this,
                          tr("Allocate Free Space"),
                          tr("No adjacent donor partition follows the selected partition."));
        return false;
    }
    if (!donor->volume || donor->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Allocate Free Space"),
                          tr("Adjacent donor partition must be mounted with a drive letter."));
        return false;
    }
    const uint64_t max_allocate_bytes = allocatableFreeBytesFromDonor(*donor);
    if (max_allocate_bytes == 0) {
        showWarningLogged(
            this,
            tr("Allocate Free Space"),
            tr("Adjacent donor does not have enough free space after safety reserve."));
        return false;
    }

    PartitionOperationDialog dialog(
        tr("Allocate Free Space"),
        targetIdentityText(target, &disk, &partition),
        tr("Queues adjacent donor backup/delete, target extend, donor recreate, restore, and "
           "SHA-256 manifest verification."),
        this);
    const AllocateFreeSpaceWidgets widgets =
        addAllocateFreeSpaceControls(dialog, partition, *donor, max_allocate_bytes);
    connectAllocateFreeSpaceControls(dialog, widgets, partition, *donor);
    updateAllocateFreeSpacePreview(dialog, widgets, partition, *donor);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
    if (selectedAllocateBytes(widgets) == 0 ||
        !backupIsOffAllocatedVolumes(backup, partition, *donor) ||
        !widgets.confirmation->isChecked()) {
        showWarningLogged(this,
                          tr("Allocate Free Space"),
                          tr("Backup and confirmation are no longer valid; nothing was queued."));
        return false;
    }

    queueOperation(PartitionOperationType::AllocateFreeSpace,
                   target,
                   expected_layout_hash,
                   allocateFreeSpacePayload(widgets, *donor));
    return true;
}

void PartitionManagerPanel::onAllocateFreeSpace() {
    // Every queue mutation goes through the one central guard, wizards included: the
    // context menu and these action links are NOT disabled during an Apply, so the check
    // has to happen here rather than relying on button state. Checked before the wizard
    // opens so the user is told up front; the queue call re-checks after the modal.
    if (queueMutationBlockedByRunningOperation()) {
        return;
    }
    const auto target = selectedTarget();
    const auto* disk_ptr = selectedDisk();
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    // Copy disk/partition by value before opening the helper's modal: a background inventory
    // refresh during the dialog's nested event loop can replace the controller's inventory and
    // dangle any pointer into it. The local copies outlive exec().
    if (target && target->kind == PartitionTargetKind::Unallocated && (disk_ptr != nullptr)) {
        const PartitionDiskInfo disk = *disk_ptr;
        queueUnallocatedFreeSpace(*target, disk, expected_layout_hash);
        return;
    }

    const auto* partition_ptr = selectedPartition();
    if (!target || (disk_ptr == nullptr) || (partition_ptr == nullptr)) {
        showWarningLogged(this,
                          tr("Allocate Free Space"),
                          tr("Select a target partition before allocating donor space."));
        return;
    }
    const PartitionDiskInfo disk = *disk_ptr;
    const PartitionInfoEx partition = *partition_ptr;
    queueAdjacentDonorFreeSpace(*target, disk, partition, expected_layout_hash);
}

namespace {

bool backupRestoreControlsAreValid(const BackupRestoreWidgets& widgets,
                                   const PartitionInfoEx& partition) {
    const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
    return backupIsOffPartitionVolume(backup, partition) && widgets.confirmation->isChecked();
}

[[nodiscard]] const PartitionInfoEx* onlyPartitionOnDisk(const PartitionDiskInfo& disk) {
    return disk.partitions.size() == 1 ? &disk.partitions.first() : nullptr;
}

}  // namespace

void PartitionManagerPanel::onConvertPrimaryLogical() {
    const auto target = selectedTarget();
    const auto* disk_ptr = selectedDisk();
    const auto* partition_ptr = selectedPartition();
    if (!target || (disk_ptr == nullptr) || (partition_ptr == nullptr)) {
        showWarningLogged(this,
                          tr("Convert Primary/Logical"),
                          tr("Select a mounted MBR data partition before converting."));
        return;
    }
    const PartitionDiskInfo disk = *disk_ptr;
    const PartitionInfoEx partition = *partition_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const bool currently_logical = partition.type_name.contains(QStringLiteral("Logical"),
                                                                Qt::CaseInsensitive);
    const QString current_layout = currently_logical ? QStringLiteral("logical")
                                                     : QStringLiteral("primary");
    const QString target_layout = currently_logical ? QStringLiteral("primary")
                                                    : QStringLiteral("logical");
    PartitionOperationDialog dialog(
        tr("Convert Primary/Logical"),
        targetIdentityText(target, &disk, &partition),
        tr("Backs up the selected single-volume MBR data disk, rebuilds it from %1 to %2, restores "
           "files, compares SHA-256 manifests, and repair-scans.")
            .arg(current_layout, target_layout),
        this);
    const auto widgets = addBackupRestoreControls(
        dialog,
        tr("Primary logical backup directory"),
        tr("Browse primary logical backup directory"),
        tr("I understand this will clear and rebuild this single-volume MBR data disk."),
        tr("Confirm primary logical backup and restore"));
    auto update_preview = [&]() {
        const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
        const bool can_queue = backupIsOffPartitionVolume(backup, partition) &&
                               widgets.confirmation->isChecked();
        widgets.status->setText(tr("Converting from %1 to %2. Backup must be outside the selected "
                                   "volume.")
                                    .arg(current_layout, target_layout));
        dialog.setAcceptEnabled(can_queue);
        dialog.setPreviewText(
            tr("Back up %1:, clear disk %2, recreate as %3, restore files, verify hashes.")
                .arg(partition.volume ? partition.volume->drive_letter.left(1).toUpper()
                                      : QStringLiteral("?"))
                .arg(disk.disk_number.value())
                .arg(target_layout));
    };
    connect(widgets.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    connect(widgets.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    connectBackupBrowse(dialog, widgets, tr("Primary Logical Backup Directory"));
    update_preview();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    if (!backupRestoreControlsAreValid(widgets, partition)) {
        showWarningLogged(this,
                          tr("Convert Primary/Logical"),
                          tr("Backup and confirmation are no longer valid; nothing was queued."));
        return;
    }

    queueOperation(PartitionOperationType::ConvertPrimaryLogical,
                   *target,
                   expected_layout_hash,
                   primaryLogicalPayload(partition, target_layout, backupRestoreChoices(widgets)));
}

void PartitionManagerPanel::onChangeVolumeSerialNumber() {
    const auto target = selectedTarget();
    const auto* partition_ptr = selectedPartition();
    if (!target || (partition_ptr == nullptr) || !partition_ptr->volume ||
        partition_ptr->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Reformat for New Serial Number"),
                          tr("Select a mounted data partition before changing its serial number."));
        return;
    }
    // Copy by value: a background inventory refresh during the modal can dangle this pointer,
    // and the preview lambda dereferences it inside exec(). The local copy outlives exec().
    const PartitionInfoEx partition = *partition_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    PartitionOperationDialog dialog(
        tr("Reformat for New Serial Number"),
        targetIdentityText(target, selectedDisk(), &partition),
        tr("Backs up the volume, reformats it to regenerate the file-system serial number, "
           "restores files, compares SHA-256 manifests, and repair-scans."),
        this);
    const auto widgets = addBackupRestoreControls(
        dialog,
        tr("Volume serial backup directory"),
        tr("Browse volume serial backup directory"),
        tr("I understand this will reformat the selected volume, then restore and verify files."),
        tr("Confirm volume serial backup and restore"));
    auto update_preview = [&]() {
        const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
        const bool can_queue = backupIsOffPartitionVolume(backup, partition) &&
                               widgets.confirmation->isChecked();
        widgets.status->setText(tr("Backup must be outside %1:.")
                                    .arg(partition.volume->drive_letter.left(1).toUpper()));
        dialog.setAcceptEnabled(can_queue);
        dialog.setPreviewText(tr("Back up %1:, reformat as %2, restore files, verify hashes.")
                                  .arg(partition.volume->drive_letter.left(1).toUpper(),
                                       partition.volume->file_system));
    };
    connect(widgets.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    connect(widgets.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    connectBackupBrowse(dialog, widgets, tr("Volume Serial Backup Directory"));
    update_preview();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    if (!backupRestoreControlsAreValid(widgets, partition)) {
        showWarningLogged(this,
                          tr("Reformat for New Serial Number"),
                          tr("Backup and confirmation are no longer valid; nothing was queued."));
        return;
    }

    queueOperation(PartitionOperationType::ChangeVolumeSerialNumber,
                   *target,
                   expected_layout_hash,
                   volumeSerialPayload(*partition.volume, backupRestoreChoices(widgets)));
}

namespace {

/// Says why Convert Dynamic Disk to Basic cannot start on @p disk, and returns true, or false when
/// it can. Review 3: offered for a basic MBR disk with one volume, the dialog went on as if the
/// disk were dynamic ("I understand this will delete the dynamic volume"). Queueing it was refused,
/// and the helper's script refuses a disk that is not dynamic before it backs anything up, but
/// neither should be where a technician first learns the disk is basic.
bool dynamicToBasicRefused(QWidget* parent, const PartitionDiskInfo* disk) {
    const QString refusal = disk == nullptr
                                ? QObject::tr("Select a dynamic data disk before converting.")
                                : basicDiskConversionRefusal(disk);
    if (refusal.isEmpty()) {
        return false;
    }
    showWarningLogged(parent, QObject::tr("Convert Dynamic Disk to Basic"), refusal);
    return true;
}

}  // namespace

void PartitionManagerPanel::onConvertDynamicDiskToBasic() {
    // Same central guard as every other queue mutation (see onAllocateFreeSpace).
    if (queueMutationBlockedByRunningOperation()) {
        return;
    }
    const auto* disk_ptr = selectedDisk();
    if (dynamicToBasicRefused(this, disk_ptr)) {
        return;
    }
    // Copy by value: a background inventory refresh during the modal can dangle these pointers,
    // and the preview lambda dereferences sourcePartition inside exec(). sourcePartition points
    // into the local disk copy, which outlives exec().
    const PartitionDiskInfo disk = *disk_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const PartitionInfoEx* source_partition = onlyPartitionOnDisk(disk);
    if ((source_partition == nullptr) || !source_partition->volume ||
        source_partition->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Convert Dynamic Disk to Basic"),
                          tr("Only one mounted simple dynamic volume can be converted directly."));
        return;
    }
    const PartitionTarget disk_target = diskOperationTarget(disk);
    PartitionOperationDialog dialog(
        tr("Convert Dynamic Disk to Basic"),
        targetIdentityText(disk_target, &disk, nullptr),
        tr("Backs up the dynamic volume, deletes it, converts the disk to basic, recreates a "
           "primary partition, restores files, compares SHA-256 manifests, and repair-scans."),
        this);
    const auto widgets = addBackupRestoreControls(
        dialog,
        tr("Dynamic to basic backup directory"),
        tr("Browse dynamic to basic backup directory"),
        tr("I understand this will delete the dynamic volume and rebuild it as basic."),
        tr("Confirm dynamic to basic backup and restore"));
    auto update_preview = [&]() {
        const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
        const bool can_queue = backupIsOffPartitionVolume(backup, *source_partition) &&
                               widgets.confirmation->isChecked();
        widgets.status->setText(tr("Source volume: %1:. Backup must be outside that volume.")
                                    .arg(source_partition->volume->drive_letter.left(1).toUpper()));
        dialog.setAcceptEnabled(can_queue);
        dialog.setPreviewText(
            tr("Back up %1:, convert disk %2 to basic, restore files, verify hashes.")
                .arg(source_partition->volume->drive_letter.left(1).toUpper())
                .arg(disk.disk_number.value()));
    };
    connect(widgets.backup_directory, &QLineEdit::textChanged, &dialog, update_preview);
    connect(widgets.confirmation, &QCheckBox::toggled, &dialog, update_preview);
    connectBackupBrowse(dialog, widgets, tr("Dynamic to Basic Backup Directory"));
    update_preview();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    if (!backupRestoreControlsAreValid(widgets, *source_partition)) {
        showWarningLogged(this,
                          tr("Convert Dynamic Disk to Basic"),
                          tr("Backup and confirmation are no longer valid; nothing was queued."));
        return;
    }

    // Panel wrapper, not the controller directly: it re-runs the guard after the modal.
    queueOperation(PartitionOperationType::ConvertDynamicDiskToBasic,
                   disk_target,
                   expected_layout_hash,
                   dynamicToBasicPayload(*source_partition, backupRestoreChoices(widgets)));
}

void PartitionManagerPanel::onExtendPartitionWizard() {
    const auto* disk = selectedDisk();
    const auto* partition = selectedPartition();
    if ((disk == nullptr) || (partition == nullptr)) {
        showWarningLogged(this,
                          tr("Extend Partition"),
                          tr("Select a partition before extending it."));
        return;
    }
    if (adjacentFreeBytesAfter(disk, partition) == 0) {
        showWarningLogged(this,
                          tr("Extend Partition"),
                          tr("No free space follows the selected partition, so it cannot be "
                             "extended directly. Use Allocate Free Space to move free space next "
                             "to this partition first, or shrink the following partition."));
        return;
    }
    onResizePartition();
}

void PartitionManagerPanel::onQuickPartition() {
    // Same central guard as every other queue mutation (see onAllocateFreeSpace).
    if (queueMutationBlockedByRunningOperation()) {
        return;
    }
    const auto* disk_ptr = selectedDisk();
    const QString blocker = quickPartitionBlocker(disk_ptr);
    if (!blocker.isEmpty()) {
        showWarningLogged(this, tr("Quick Partition"), blocker);
        return;
    }
    // Copy the disk by value: a background inventory refresh can complete during the modal
    // dialog's nested event loop and replace the controller's inventory, dangling a pointer
    // into it. The local copy outlives exec(), so the lambdas below stay valid.
    const PartitionDiskInfo disk = *disk_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    PartitionOperationDialog dialog(
        tr("Quick Partition"),
        tr("Disk %1 - %2").arg(disk.disk_number.value()).arg(formatPartitionBytes(disk.size_bytes)),
        tr("Queues a full-disk layout. Review Pending Operations before Apply."),
        this);
    const auto widgets = addQuickPartitionControls(dialog, disk);
    auto update_preview = [&]() {
        updateQuickPartitionPreview(dialog, widgets, disk);
    };
    auto connect_table_editors = [&]() {
        connectQuickPartitionTableEditors(widgets, dialog, update_preview);
    };
    auto rebuild_and_preview = [&]() {
        rebuildQuickPartitionControlsAndPreview(
            widgets, disk, connect_table_editors, update_preview);
    };
    connectQuickPartitionPresetControls(
        dialog, widgets, disk, connect_table_editors, update_preview);
    connectQuickPartitionLiveControls(dialog, widgets, rebuild_and_preview, update_preview);
    connect_table_editors();
    update_preview();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    if (queueQuickPartitionOperations(disk, quickPartitionOptions(widgets), expected_layout_hash)) {
        Q_EMIT statusMessage(tr("Quick Partition queued"), sak::kTimerStatusDefaultMs);
    }
}

bool PartitionManagerPanel::queueQuickPartitionOperations(const PartitionDiskInfo& disk,
                                                          const QJsonObject& options,
                                                          const QString& expected_layout_hash) {
    // Re-run the central running-operation guard here, after the wizard's modal closed: an
    // Apply can start (or reach AwaitingElevation) during the dialog's nested event loop.
    // This one check covers ALL the enqueues below, so a state flip can never leave a half-
    // queued Initialize/Delete-All set behind (the per-call wrapper could).
    if (queueMutationBlockedByRunningOperation()) {
        return false;
    }
    if (reviewedLayoutChanged(expected_layout_hash)) {
        return false;
    }
    // Validate the requested layout BEFORE enqueuing any destructive operation. Initialize and
    // Delete-All must never be left in the pending queue when validation fails, so every check
    // runs first and the function returns with no side effects on any failure path.
    const uint64_t usable_bytes = quickPartitionUsableBytes(disk);
    const QVector<uint64_t> partition_sizes = quickPartitionSizesFromOptions(options, usable_bytes);
    if (options.value(QStringLiteral("partition_scheme")).toString() == QStringLiteral("MBR") &&
        partition_sizes.size() > kQuickPartitionMbrDataMaxCount) {
        showWarningLogged(this,
                          tr("Quick Partition"),
                          tr("MBR Quick Partition is limited to four data partitions. Windows may "
                             "represent the fourth as a logical partition in an extended "
                             "container."));
        return false;
    }
    if (!quickPartitionSizesAreValid(partition_sizes, usable_bytes)) {
        showWarningLogged(this,
                          tr("Quick Partition"),
                          tr("Quick Partition sizes must fit the disk and each partition must be "
                             "at least the minimum size."));
        return false;
    }
    const QVector<PartitionOperationRequest> requests =
        quickPartitionRequests(disk, options, partition_sizes);
    if (requests.isEmpty()) {
        showWarningLogged(this,
                          tr("Quick Partition"),
                          tr("Quick Partition request could not be represented safely."));
        return false;
    }
    return m_controller->queueOperations(requests);
}

void PartitionManagerPanel::onMergePartitions() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Partition) {
        Q_EMIT statusMessage(tr("Select a partition first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    bool ok = false;
    const int source_partition =
        QInputDialog::getInt(this,
                             tr("Merge Partitions"),
                             tr("Partition number to merge into selection:"),
                             1,
                             1,
                             kMaxPartitionNumberInput,
                             1,
                             &ok);
    if (ok) {
        QJsonObject payload;
        payload[QStringLiteral("source_partition_number")] = QString::number(source_partition);
        payload[QStringLiteral("target_folder")] =
            QStringLiteral("Merged-Partition-%1").arg(source_partition);
        queueOperation(PartitionOperationType::Merge, *target, expected_layout_hash, payload);
    }
}

void PartitionManagerPanel::onSplitPartition() {
    const auto target = selectedTarget();
    if (!target || target->kind != PartitionTargetKind::Partition) {
        Q_EMIT statusMessage(tr("Select a partition first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    bool ok = false;
    const int size_mb = QInputDialog::getInt(this,
                                             tr("Split Partition"),
                                             tr("First partition size in MB:"),
                                             kDefaultCreateSizeMb,
                                             1,
                                             kMaxSizeInputMb,
                                             1,
                                             &ok);
    if (ok) {
        queueOperation(PartitionOperationType::Split,
                       *target,
                       expected_layout_hash,
                       withValue(QStringLiteral("first_size_bytes"),
                                 QString::number(static_cast<uint64_t>(size_mb) * kMegabyteBytes)));
    }
}

void PartitionManagerPanel::onConvertStyle() {
    const auto target = selectedTarget();
    const auto* disk_ptr = selectedDisk();
    if (!target || target->kind != PartitionTargetKind::Disk || disk_ptr == nullptr) {
        Q_EMIT statusMessage(tr("Select a disk first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const PartitionDiskInfo disk = *disk_ptr;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    QStringList styles{QStringLiteral("GPT"), QStringLiteral("MBR")};
    // The disk by number and its present style, and the other style chosen to start: the prompt
    // named no disk and said "partition type" for a partition style (review 3, X21).
    const int other =
        disk.partition_style.compare(QStringLiteral("GPT"), Qt::CaseInsensitive) == 0 ? 1 : 0;
    bool ok = false;
    const QString target_scheme = QInputDialog::getItem(
        this,
        tr("Convert Disk %1").arg(disk.disk_number.value()),
        tr("Partition style (now %1):")
            .arg(disk.partition_style.isEmpty() ? tr("unknown") : disk.partition_style),
        styles,
        other,
        false,
        &ok);
    if (ok) {
        queueOperation(PartitionOperationType::ConvertPartitionStyle,
                       *target,
                       expected_layout_hash,
                       convertStylePayload(disk, target_scheme));
    }
}

void PartitionManagerPanel::onConvertFileSystem() {
    const auto availability = partitionActionAvailability(selectedPartition(),
                                                          windowsNativePolicy());
    if (!availability.enabled) {
        showWarningLogged(this, tr("Convert File System"), availability.reason);
        return;
    }
    queueOperation(PartitionOperationType::ConvertFileSystem);
}

void PartitionManagerPanel::onChangeClusterSize() {
    const auto target = selectedTarget();
    const auto* disk_ptr = selectedDisk();
    const auto* partition_ptr = selectedPartition();
    if (!target || (partition_ptr == nullptr) || !partition_ptr->volume ||
        partition_ptr->volume->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Change Cluster Size"),
                          tr("Select a mounted partition before changing cluster size."));
        return;
    }
    const std::optional<PartitionDiskInfo> disk =
        disk_ptr != nullptr ? std::optional<PartitionDiskInfo>{*disk_ptr} : std::nullopt;
    const PartitionInfoEx partition = *partition_ptr;
    const PartitionVolumeInfo volume = *partition.volume;
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const auto availability = partitionActionAvailability(&partition, windowsNativePolicy());
    if (!availability.enabled) {
        showWarningLogged(this, tr("Change Cluster Size"), availability.reason);
        return;
    }

    PartitionOperationDialog dialog(
        tr("Change Cluster Size"),
        targetIdentityText(target, disk ? &*disk : nullptr, &partition),
        tr("This queues a destructive backup, reformat, restore, and hash verification. "
           "Use a backup directory on a different volume."),
        this);
    const ClusterSizeWidgets widgets = addClusterSizeControls(dialog, volume);
    connectClusterSizeControls(dialog, widgets, volume);
    updateClusterSizePreview(dialog, widgets, volume);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const QString backup = QDir::toNativeSeparators(widgets.backup_directory->text().trimmed());
    const auto backup_availability = clusterBackupAvailability(backup, volume);
    if (!backup_availability.enabled) {
        showWarningLogged(this, tr("Change Cluster Size"), backup_availability.reason);
        return;
    }

    queueOperation(PartitionOperationType::ChangeClusterSize,
                   *target,
                   expected_layout_hash,
                   clusterSizePayload(widgets, volume));
}

void PartitionManagerPanel::onCloneDisk() {
    const auto selected = selectedTarget();
    if (!selected || selected->kind != PartitionTargetKind::Disk) {
        Q_EMIT statusMessage(tr("Select a source disk first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const PartitionInventory inventory = m_controller->inventory();
    const QString expected_layout_hash = inventory.layout_hash;
    const auto* source_disk = PartitionSafetyValidator::findDisk(inventory, selected->disk_number);
    if (source_disk == nullptr) {
        Q_EMIT statusMessage(tr("Source disk is absent from the current inventory"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    const auto result =
        runDiskCopyWizard({.parent = this,
                           .title = tr("Copy Disk Wizard"),
                           .source_identity = targetIdentityText(selected, source_disk, nullptr),
                           .inventory = &inventory,
                           .source_disk = selected->disk_number.value(),
                           .os_migration = false});
    if (!result) {
        return;
    }
    queueOperation(PartitionOperationType::CloneDisk,
                   *selected,
                   expected_layout_hash,
                   copyPayload(
                       copyChoicesFromWizard(rawDiskPath(selected->disk_number.value()), *result)));
}

namespace {

// A custom raw clone target ("\\.\D:" or "\\.\PhysicalDriveN") is typed free-form and skips
// the region-target size/safety gates. Resolve it against the inventory and return a blocker
// string if it names a protected system volume/disk or is smaller than the source.
[[nodiscard]] bool partitionIsProtected(const PartitionInfoEx& partition) {
    return partition.is_system || partition.is_boot || partition.is_efi || partition.is_msr ||
           partition.is_recovery;
}

[[nodiscard]] bool volumeMatchesCanonicalRawTarget(const PartitionVolumeInfo& volume,
                                                   const QString& canonical_target) {
    const QString target_identity = normalizedStorageIdentity(canonical_target);
    const QString drive_target =
        volume.drive_letter.isEmpty()
            ? QString()
            : normalizedStorageIdentity(
                  QStringLiteral("\\\\.\\%1:").arg(volume.drive_letter.left(1).toUpper()));
    const QString volume_target = normalizedStorageIdentity(volume.volume_guid);
    return (!drive_target.isEmpty() &&
            drive_target.compare(target_identity, Qt::CaseInsensitive) == 0) ||
           (!volume_target.isEmpty() &&
            volume_target.compare(target_identity, Qt::CaseInsensitive) == 0);
}

[[nodiscard]] QString customRawVolumeBlocker(const PartitionInventory& inventory,
                                             const QString& canonical_target,
                                             uint64_t source_size) {
    for (const auto& disk : inventory.disks) {
        for (const auto& partition : disk.partitions) {
            if (!partition.volume ||
                !volumeMatchesCanonicalRawTarget(*partition.volume, canonical_target)) {
                continue;
            }
            if (partitionIsProtected(partition)) {
                return QObject::tr("Target %1 is a protected system/boot volume.")
                    .arg(canonical_target);
            }
            if (partition.size_bytes < source_size) {
                return QObject::tr("Target volume %1 (%2) is smaller than the source (%3).")
                    .arg(canonical_target,
                         formatPartitionBytes(partition.size_bytes),
                         formatPartitionBytes(source_size));
            }
            return {};
        }
    }
    return QObject::tr("Target %1 is not present in the current disk inventory.")
        .arg(canonical_target);
}

[[nodiscard]] QString customRawDiskBlocker(const PartitionInventory& inventory,
                                           uint32_t disk_number,
                                           uint64_t source_size) {
    const auto* disk = PartitionSafetyValidator::findDisk(inventory, DiskNumber{disk_number});
    if (disk == nullptr) {
        return QObject::tr("Target Disk %1 is not present in the current disk inventory.")
            .arg(disk_number);
    }
    if (disk->is_system || disk->is_boot) {
        return QObject::tr("Target Disk %1 holds the running system.").arg(disk_number);
    }
    if (disk->size_bytes < source_size) {
        return QObject::tr("Target Disk %1 (%2) is smaller than the source (%3).")
            .arg(disk_number)
            .arg(formatPartitionBytes(disk->size_bytes), formatPartitionBytes(source_size));
    }
    return {};
}

[[nodiscard]] QString customRawCloneBlocker(const PartitionInventory& inventory,
                                            const QString& target_path,
                                            uint64_t source_size) {
    const QString trimmed = target_path.trimmed();
    if (!isWindowsRawDevicePath(trimmed)) {
        return {};  // image file target: covered by the image size checks elsewhere
    }
    const QString canonical = canonicalRawDevicePath(trimmed);
    if (canonical.isEmpty()) {
        return QObject::tr("Raw target %1 cannot be canonicalized as a Windows device.")
            .arg(trimmed);
    }
    const auto disk_number = rawDevicePhysicalDriveNumber(canonical);
    if (disk_number.has_value()) {
        return customRawDiskBlocker(inventory, *disk_number, source_size);
    }
    return customRawVolumeBlocker(inventory, canonical, source_size);
}

[[nodiscard]] QString partitionCopyTargetBlocker(const PartitionInventory& inventory,
                                                 const PartitionWizardResult& result) {
    if (result.target_region_selected) {
        return {};
    }
    return customRawCloneBlocker(inventory, result.target_path, result.source_size_bytes);
}

}  // namespace

#ifdef SAK_PARTITION_MANAGER_PANEL_TEST_HOOKS
QString partitionCustomRawCloneBlockerForTest(const PartitionInventory& inventory,
                                              const QString& target_path,
                                              uint64_t source_size_bytes) {
    return customRawCloneBlocker(inventory, target_path, source_size_bytes);
}
#endif

void PartitionManagerPanel::onCopyPartitionWizard() {
    const auto selected = selectedTarget();
    if (!selected || selected->kind != PartitionTargetKind::Partition) {
        Q_EMIT statusMessage(tr("Select a source partition first"), sak::kTimerStatusDefaultMs);
        return;
    }
    if (selected->drive_letter.isEmpty()) {
        showWarningLogged(this,
                          tr("Copy Partition Wizard"),
                          tr("Only a partition with a drive letter can be copied. Assign one "
                             "first."));
        return;
    }
    const PartitionInventory inventory = m_controller->inventory();
    const QString expected_layout_hash = inventory.layout_hash;
    const auto* source_disk = PartitionSafetyValidator::findDisk(inventory, selected->disk_number);
    const auto* source_partition =
        source_disk != nullptr
            ? PartitionSafetyValidator::findPartition(*source_disk, selected->partition_number)
            : nullptr;
    if (source_disk == nullptr || source_partition == nullptr) {
        Q_EMIT statusMessage(tr("Source partition is absent from the current inventory"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    const QString source_path =
        QStringLiteral("\\\\.\\%1:").arg(selected->drive_letter.left(1).toUpper());
    const auto result =
        runPartitionCopyWizard(this,
                               targetIdentityText(selected, source_disk, source_partition),
                               source_path,
                               inventory,
                               selected->size_bytes);
    if (!result) {
        return;
    }
    // Region targets are gated by the safety validator; a free-typed custom raw target is not,
    // so validate it here before it can overwrite a system, absent, or undersized target.
    const QString blocker = partitionCopyTargetBlocker(inventory, *result);
    if (!blocker.isEmpty()) {
        showWarningLogged(this, tr("Copy Partition Wizard"), blocker);
        return;
    }
    const std::optional<CopyRegion> region =
        result->target_region_selected
            ? std::make_optional(CopyRegion{.disk_number = result->target_disk_number,
                                            .offset_bytes = result->target_offset_bytes})
            : std::nullopt;
    queueOperation(PartitionOperationType::ClonePartition,
                   *selected,
                   expected_layout_hash,
                   partitionCopyPayload(copyChoicesFromWizard(source_path, *result), region));
}

namespace {

bool isImageSourceTarget(PartitionTargetKind kind) {
    return kind == PartitionTargetKind::Disk || kind == PartitionTargetKind::Partition;
}

}  // namespace

void PartitionManagerPanel::onCreateImage() {
    const auto selected = selectedTarget();
    if (!selected || !isImageSourceTarget(selected->kind)) {
        Q_EMIT statusMessage(tr("Select a source disk or partition first"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    const auto* source_disk = selectedDisk();
    if (source_disk == nullptr || !source_disk->is_offline.has_value()) {
        const QString reason = tr(
            "Source disk online/offline state is unknown. Refresh inventory before creating "
            "an image.");
        sak::logWarning("Partition Manager: {}", reason.toStdString());
        Q_EMIT statusMessage(reason, sak::kTimerStatusDefaultMs);
        return;
    }
    const bool offline_source = *source_disk->is_offline;
    if (offline_source && (source_disk->is_boot || source_disk->is_system)) {
        const QString reason = tr("Offline capture cannot target the current OS disk.");
        sak::logWarning("Partition Manager: {}", reason.toStdString());
        Q_EMIT statusMessage(reason, sak::kTimerStatusDefaultMs);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;

    const QString source_path = createImageSourcePath(*selected, *source_disk, offline_source);
    if (source_path.isEmpty()) {
        const QString reason = tr(
            "Partition imaging requires a stable volume identity or an already-offline "
            "source disk.");
        sak::logWarning("Partition Manager: {}", reason.toStdString());
        Q_EMIT statusMessage(reason, sak::kTimerStatusDefaultMs);
        return;
    }

    const QString path = QFileDialog::getSaveFileName(
        this, tr("Create Image"), QString(), tr("Disk images (*.img);;All files (*)"));
    if (!path.isEmpty()) {
        // The save dialog asked before it returned a file that is already there.
        const QJsonObject payload = createImagePayload(
            *selected, offline_source, source_path, path, QFileInfo::exists(path));
        queueOperation(
            PartitionOperationType::CreateImage, *selected, expected_layout_hash, payload);
    }
}

namespace {

[[nodiscard]] QString normalizedStorageIdentity(QString value) {
    value = value.trimmed();
    while (value.endsWith(QLatin1Char('/')) || value.endsWith(QLatin1Char('\\'))) {
        value.chop(1);
    }
    const QString canonical = canonicalRawDevicePath(value);
    return (canonical.isEmpty() ? QDir::fromNativeSeparators(value) : canonical).toLower();
}

[[nodiscard]] bool isRemoteUncImagePath(const QString& path) {
    const QString normalized = QDir::fromNativeSeparators(path.trimmed()).toLower();
    if (normalized.startsWith(QStringLiteral("//?/unc/"))) {
        return true;
    }
    if (normalized.startsWith(QStringLiteral("//?/")) ||
        normalized.startsWith(QStringLiteral("//./"))) {
        return false;
    }
    return normalized.startsWith(QStringLiteral("//"));
}

[[nodiscard]] bool volumeMatchesImageStorage(const PartitionVolumeInfo& volume,
                                             const QString& device_identity,
                                             const QString& root_identity) {
    const QString volume_identity = normalizedStorageIdentity(volume.volume_guid);
    const bool authoritative_identity = !device_identity.isEmpty() ||
                                        isWindowsRawDevicePath(root_identity);
    if (authoritative_identity) {
        return !volume_identity.isEmpty() &&
               (volume_identity == device_identity || volume_identity == root_identity);
    }
    return false;
}

// True/false means the source is authoritatively on the target/another disk. nullopt means the
// local source could not be mapped and the destructive restore must refuse rather than guess.
[[nodiscard]] std::optional<bool> imageSourceOnDisk(const PartitionInventory& inventory,
                                                    const QString& source_path,
                                                    const QString& storage_device,
                                                    const QString& storage_root,
                                                    uint32_t target_disk_number) {
    if (isRemoteUncImagePath(source_path)) {
        return std::nullopt;
    }
    const QString device_identity = normalizedStorageIdentity(storage_device);
    const QString root_identity = normalizedStorageIdentity(storage_root);
    std::optional<uint32_t> source_disk;
    bool ambiguous = false;
    std::ranges::for_each(inventory.disks, [&](const PartitionDiskInfo& disk) {
        std::ranges::for_each(disk.partitions, [&](const PartitionInfoEx& partition) {
            if (!partition.volume ||
                !volumeMatchesImageStorage(*partition.volume, device_identity, root_identity)) {
                return;
            }
            if (source_disk && *source_disk != disk.disk_number.value()) {
                ambiguous = true;
                return;
            }
            source_disk = disk.disk_number.value();
        });
    });
    if (ambiguous) {
        return std::nullopt;
    }
    if (!source_disk) {
        return std::nullopt;
    }
    return *source_disk == target_disk_number;
}

[[nodiscard]] bool restoreImageFileIsUsable(const QFileInfo& info) {
    return info.exists() && info.isFile() && info.size() > 0;
}

}  // namespace

// Preflight the file shape, self-disk placement and size before approval. Readability is proven by
// the following content-fingerprint step, whose failure also refuses the operation. Split out of
// onRestoreImage so that adding the digest did not push it past the function-length gate.
bool PartitionManagerPanel::restoreImageSelectionIsUsable(const QFileInfo& image_info,
                                                          const PartitionTarget& target) {
    if (!restoreImageFileIsUsable(image_info)) {
        showWarningLogged(this,
                          tr("Restore Image"),
                          tr("Select a readable, non-empty disk image file."));
        return false;
    }
    const QStorageInfo storage(image_info.filePath());
    const bool storage_ready = storage.isValid() && storage.isReady();
    const auto source_on_target =
        imageSourceOnDisk(m_controller->inventory(),
                          image_info.filePath(),
                          storage_ready ? QString::fromUtf8(storage.device()) : QString(),
                          storage_ready ? storage.rootPath() : QString(),
                          target.disk_number.value());
    if (!source_on_target.has_value()) {
        showWarningLogged(
            this,
            tr("Restore Image"),
            tr("The image file's storage volume could not be mapped to a physical disk. Refresh "
               "inventory or choose an image on a mounted local drive whose volume appears in "
               "the disk inventory."));
        return false;
    }
    if (*source_on_target) {
        showWarningLogged(
            this,
            tr("Restore Image"),
            tr("The image file resides on target Disk %1. Restoring would offline the disk "
               "that holds the image and fail. Choose an image stored on a different disk.")
                .arg(target.disk_number.value()));
        return false;
    }
    if (target.size_bytes == 0) {
        showWarningLogged(this,
                          tr("Restore Image"),
                          tr("Target disk size is unknown. Refresh inventory before restoring."));
        return false;
    }
    const auto image_size = static_cast<uint64_t>(image_info.size());
    if (image_size > target.size_bytes) {
        showWarningLogged(this,
                          tr("Restore Image"),
                          tr("Image size (%1) is larger than target Disk %2 (%3).")
                              .arg(formatPartitionBytes(image_size))
                              .arg(target.disk_number.value())
                              .arg(formatPartitionBytes(target.size_bytes)));
        return false;
    }
    return true;
}

void PartitionManagerPanel::onRestoreImage() {
    const auto selected = selectedTarget();
    if (!selected || selected->kind != PartitionTargetKind::Disk) {
        Q_EMIT statusMessage(tr("Select a target disk first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Restore Image"), QString(), tr("Disk images (*.img);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }

    const QFileInfo image_info(path);
    if (!restoreImageSelectionIsUsable(image_info, *selected)) {
        return;
    }
    const auto image_size = static_cast<uint64_t>(image_info.size());

    // Pin before approval. If content changes after this point, the emitted restore script's
    // second hash refuses it; content swapped before this point is represented by the digest the
    // operator sees in the confirmation below.
    const QString source_sha256 = pinRestoreImageDigest(path);
    if (source_sha256.isEmpty()) {
        return;
    }

    const auto result = showQuestionLogged(
        this,
        tr("Restore Image"),
        tr("Queue restore of %1 to Disk %2? This overwrites the target disk and still requires "
           "Apply before execution.\n\nImage: %3\nTarget: %4\nSHA-256: %5")
            .arg(QDir::toNativeSeparators(path))
            .arg(selected->disk_number.value())
            .arg(formatPartitionBytes(image_size))
            .arg(formatPartitionBytes(selected->size_bytes))
            .arg(source_sha256),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (result != QMessageBox::Yes) {
        return;
    }

    queueOperation(PartitionOperationType::RestoreImage,
                   *selected,
                   expected_layout_hash,
                   restoreImagePayload(*selected, path, image_size, source_sha256));
}

// SHA-256 the selected image before approval, with a cancellable progress dialog because a multi-GB
// image takes real time and a frozen window reads as a hang. Returns empty on failure or cancel,
// and the caller then queues NOTHING -- an unpinned RestoreImage is refused by the emitted
// script, so queueing one would only defer the refusal to the destructive step.
QString PartitionManagerPanel::pinRestoreImageDigest(const QString& path) {
    // INDETERMINATE, not a percentage, and that is deliberate. Showing a percentage means
    // marshaling progress from the hashing thread back into this dialog, and the dialog dies
    // the moment the user cancels -- which is exactly the detached task touching freed state
    // shape that has bitten this codebase before. The worker below therefore captures only
    // COPIES (the path and a stop token) and touches nothing that can outlive it.
    QProgressDialog progress(
        tr("Fingerprinting image so the restore can prove it is the file you approved..."),
        tr("Cancel"),
        0,
        0,
        this);
    progress.setWindowTitle(tr("Restore Image"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);

    std::stop_source stopper;
    QFutureWatcher<QString> watcher;
    // The dialog's OWN modal loop runs while the hash proceeds -- no processEvents, no
    // hand-rolled QEventLoop, and no blocking wait. exec() returns either because the hash
    // finished (accept) or because the user canceled.
    connect(&watcher, &QFutureWatcher<QString>::finished, &progress, &QProgressDialog::accept);
    connect(&progress, &QProgressDialog::canceled, this, [&stopper]() { stopper.request_stop(); });

    watcher.setFuture(QtConcurrent::run([path, token = stopper.get_token()]() -> QString {
        const sak::file_hasher hasher;
        const auto digest =
            hasher.calculateHash(std::filesystem::path(path.toStdWString()), nullptr, token);
        return digest ? QString::fromStdString(*digest).toLower() : QString();
    }));

    const bool completed = progress.exec() == QDialog::Accepted;
    if (!completed) {
        // Canceled: the stop token unwinds the hash on its own thread, and the future holds
        // no reference to anything on this stack, so leaving it to finish is safe.
        showWarningLogged(this,
                          tr("Restore Image"),
                          tr("Fingerprinting was canceled; nothing was queued."));
        return {};
    }
    const QString digest = watcher.result();
    if (digest.isEmpty()) {
        showWarningLogged(this,
                          tr("Restore Image"),
                          tr("Could not read the image to fingerprint it; nothing was queued."));
    }
    return digest;
}

namespace {

// Says how a scan with no list to show ended. True when there is a list to show.
bool reportFileRecoveryScanEnding(QWidget* parent, const FileRecoveryScanResult& scan) {
    const QString title = QObject::tr("Data Recovery");
    switch (classifyFileRecoveryScan(scan)) {
    case FileRecoveryScanOutcome::Stopped:
        return false;
    case FileRecoveryScanOutcome::CouldNotRead:
        showWarningLogged(parent, title, scan.warnings.join(QLatin1Char('\n')));
        return false;
    case FileRecoveryScanOutcome::NothingInPart:
        showWarningLogged(parent,
                          title,
                          QObject::tr("No recoverable PNG, JPEG, or PDF file signatures found in "
                                      "what could be scanned.\n%1")
                              .arg(scan.warnings.join(QLatin1Char('\n'))));
        return false;
    case FileRecoveryScanOutcome::NothingFound:
        showInformationLogged(parent,
                              title,
                              QObject::tr("No recoverable PNG, JPEG, or PDF file signatures "
                                          "found."));
        return false;
    case FileRecoveryScanOutcome::Found:
        return true;
    }
    return false;
}

void showFileRecoveryRestoreResult(QWidget* parent,
                                   const FileRecoveryRestoreResult& restore,
                                   uint64_t source_hash_bytes) {
    if (!restore.started) {
        showWarningLogged(parent,
                          QObject::tr("Data Recovery"),
                          QObject::tr("No files were restored. %1")
                              .arg(restore.warnings.join(QStringLiteral("; "))));
        return;
    }
    const QString warning_text =
        restore.warnings.isEmpty() ? QString()
                                   : QObject::tr("\nWarnings: %1").arg(restore.warnings.join("; "));
    showInformationLogged(parent,
                          QObject::tr("Data Recovery"),
                          QObject::tr("Restored %1. Source unchanged%2: %3%4")
                              .arg(filesCount(restore.restored_paths.size()))
                              .arg(restore.source_hash_covered_whole
                                       ? QString()
                                       : QObject::tr(" (its first %1 checked)")
                                             .arg(formatPartitionBytes(source_hash_bytes)),
                                   restore.source_not_mutated ? QObject::tr("yes")
                                                              : QObject::tr("no"),
                                   warning_text));
}

}  // namespace

void PartitionManagerPanel::onDataRecovery() {
    const QString source_path = selectDataRecoverySourcePath(this, selectedTarget());
    if (source_path.isEmpty()) {
        return;
    }
    const QString destination_path =
        QFileDialog::getExistingDirectory(this, tr("Data Recovery Restore Destination"));
    if (destination_path.isEmpty()) {
        return;
    }
    // Refused here, not after a scan of the whole source.
    const QString refusal = FileRecoveryEngine::restoreDestinationRefusal(source_path,
                                                                          destination_path);
    if (!refusal.isEmpty()) {
        showWarningLogged(this, tr("Data Recovery"), refusal);
        return;
    }

    FileRecoveryScanOptions scan_options;
    scan_options.image_path = source_path;
    scan_options.max_scan_bytes = kFileRecoveryWholeSourceScanBytes;
    scan_options.max_candidates = kFileRecoveryPanelMaxCandidates;
    // Carve off the GUI thread with a cancellable modal progress dialog (was a synchronous
    // call that froze the UI for the whole scan of a potentially large image).
    const auto scan = runFileRecoveryScanWithProgress(this, scan_options, source_path);
    if (classifyFileRecoveryScan(scan) == FileRecoveryScanOutcome::Stopped) {
        Q_EMIT statusMessage(tr("Data Recovery scan canceled"), sak::kTimerStatusDefaultMs);
        return;
    }
    if (!reportFileRecoveryScanEnding(this, scan) ||
        !showFileRecoveryReviewDialog(this, scan, source_path, destination_path)) {
        return;
    }

    FileRecoveryRestoreOptions restore_options;
    restore_options.image_path = source_path;
    restore_options.destination_directory = destination_path;
    restore_options.candidates = scan.candidates;
    // The source is open read-only. Hashing a whole drive twice to confirm that would take longer
    // than the scan, so the check covers its first part and says so.
    restore_options.source_hash_bytes = kFileRecoveryDefaultMaxScanBytes;
    // Write the restored files off the GUI thread behind a modal progress dialog.
    const auto restore = runFileRecoveryRestoreWithProgress(this, restore_options);
    showFileRecoveryRestoreResult(this, restore, restore_options.source_hash_bytes);
    Q_EMIT statusMessage(
        tr("Data Recovery restored %1").arg(filesCount(restore.restored_paths.size())),
        sak::kTimerStatusDefaultMs);
}

void PartitionManagerPanel::onPartitionRecoveryWizard() {
    const auto selected = selectedTarget();
    const auto* disk_ptr = selectedDisk();
    if (!selected || selected->kind != PartitionTargetKind::Disk || disk_ptr == nullptr) {
        Q_EMIT statusMessage(tr("Select a disk before partition recovery scan"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    const PartitionDiskInfo disk = *disk_ptr;
    const PartitionInventory inventory = m_controller->inventory();
    const QString expected_layout_hash = inventory.layout_hash;
    const PartitionTarget target = *selected;
    // The queue's own check, on the inventory the wizard was opened on: the page refuses exactly
    // what Finish would have had refused. The acknowledgment is the review page's to ask.
    const auto check = [inventory, target, style = disk.partition_style](uint64_t offset,
                                                                         uint64_t size,
                                                                         const QString& type_id) {
        const auto candidate = PartitionOperationPlanner::makeOperation(
            PartitionOperationType::RestoreRecoveredPartition,
            target,
            restoreRecoveredPartitionPayload(
                RecoveredPartitionChoices{.offset_bytes = offset,
                                          .size_bytes = size,
                                          .type_id = type_id,
                                          .partition_style = style,
                                          .restore_acknowledged = true}));
        return PartitionSafetyValidator::validate(inventory, candidate).blockers;
    };
    const auto result =
        runRecoveryWizard(this, targetIdentityText(selected, &disk, nullptr), check);
    if (result) {
        queueOperation(PartitionOperationType::PartitionRecoveryScan,
                       *selected,
                       expected_layout_hash,
                       recoveryScanPayload(result->scan_mode));
        if (result->recovery_restore_requested) {
            queueOperation(PartitionOperationType::RestoreRecoveredPartition,
                           *selected,
                           expected_layout_hash,
                           restoreRecoveredPartitionPayload(RecoveredPartitionChoices{
                               .offset_bytes = result->recovery_offset_bytes,
                               .size_bytes = result->recovery_size_bytes,
                               .type_id = result->recovery_type_id,
                               .partition_style = disk.partition_style,
                               .restore_acknowledged = result->recovery_restore_acknowledged}));
        }
    }
}

void PartitionManagerPanel::onMigrateOs() {
    const auto selected = selectedTarget();
    if (!selected || selected->kind != PartitionTargetKind::Disk) {
        Q_EMIT statusMessage(tr("Select a source system disk first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const PartitionInventory inventory = m_controller->inventory();
    const QString expected_layout_hash = inventory.layout_hash;
    const auto* source_disk = PartitionSafetyValidator::findDisk(inventory, selected->disk_number);
    if (source_disk == nullptr) {
        Q_EMIT statusMessage(tr("Source disk is absent from the current inventory"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    const auto result =
        runDiskCopyWizard({.parent = this,
                           .title = tr("Migrate OS to SSD/HDD Wizard"),
                           .source_identity = targetIdentityText(selected, source_disk, nullptr),
                           .inventory = &inventory,
                           .source_disk = selected->disk_number.value(),
                           .os_migration = true});
    if (!result) {
        return;
    }
    queueOperation(
        PartitionOperationType::MigrateOs,
        *selected,
        expected_layout_hash,
        migrateOsPayload(*source_disk,
                         copyChoicesFromWizard(rawDiskPath(selected->disk_number.value()), *result),
                         result->allow_no_snapshot));
}

void PartitionManagerPanel::onRepairBoot() {
    const auto target = selectedTarget();
    if (!target) {
        Q_EMIT statusMessage(tr("Select a target first"), sak::kTimerStatusDefaultMs);
        return;
    }
    const PartitionInventory inventory = m_controller->inventory();
    const QString expected_layout_hash = inventory.layout_hash;
    const auto* disk = PartitionSafetyValidator::findDisk(inventory, target->disk_number);
    if (disk == nullptr) {
        Q_EMIT statusMessage(tr("The selected disk is absent from the current inventory"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    const bool running_disk = disk->is_boot || disk->is_system;
    bool ok = false;
    const QStringList modes{tr("UEFI"), tr("BIOS")};
    const bool bios_first = disk->partition_style.compare(QStringLiteral("MBR"),
                                                          Qt::CaseInsensitive) == 0;
    const QString mode = QInputDialog::getItem(
        this,
        tr("Rebuild MBR / Boot Repair"),
        running_disk
            ? tr("This disk runs this PC. This rebuilds the boot files of the Windows that is "
                 "running now.\n\nBoot mode:")
            : tr("This looks for the Windows on Disk %1 and rebuilds its boot files on that disk, "
                 "using temporary drive letters. This PC's own boot list is left alone.\n\nBoot "
                 "mode (GPT disks start by UEFI, MBR disks by BIOS):")
                  .arg(disk->disk_number.value()),
        modes,
        bios_first ? 1 : 0,
        false,
        &ok);
    if (!ok) {
        return;
    }
    if (!running_disk) {
        queueOperation(PartitionOperationType::RepairBoot,
                       *target,
                       expected_layout_hash,
                       repairAttachedBootPayload(mode));
        return;
    }
    // The running system's Windows folder as the OS reports it: the repair rebuilds the boot
    // files of the Windows that is running, which is not always C:\Windows.
    const QString system32 = sak::windowsDirPath(QStringLiteral("System32"));
    if (system32.isEmpty()) {
        Q_EMIT statusMessage(tr("Boot repair canceled: this PC's Windows folder could not be "
                                "found"),
                             sak::kTimerStatusDefaultMs);
        return;
    }
    queueOperation(PartitionOperationType::RepairBoot,
                   *target,
                   expected_layout_hash,
                   repairRunningBootPayload(
                       QDir::toNativeSeparators(QFileInfo(system32).absolutePath()), mode));
}

void PartitionManagerPanel::onOptimizeSsd() {
    const auto* partition = selectedPartition();
    const PartitionVolumeInfo* volume =
        (partition != nullptr) && partition->volume ? &partition->volume.value() : nullptr;
    const QString mount_point = optimizeMountPoint(volume);
    if (mount_point.isEmpty()) {
        showWarningLogged(this,
                          tr("TRIM SSD Volume"),
                          tr("Select a mounted volume before queueing SSD ReTrim."));
        return;
    }
    queueOperation(PartitionOperationType::OptimizeSsd, driveLetterPayload(mount_point));
}

// Lets the user pick the wipe scope explicitly instead of inferring it from mount state:
// a disk wipe erases the whole disk; a partition wipe is either free-space-only (keeps the
// existing files) or the entire partition. Returns nullopt if the user cancels.
static std::optional<PartitionOperationType> showWipeSelectionDialog(QWidget* parent,
                                                                     const PartitionTarget& target,
                                                                     const QString& target_text) {
    if (target.kind == PartitionTargetKind::Disk) {
        PartitionOperationDialog dialog(
            QObject::tr("Wipe Disk"),
            target_text,
            QObject::tr("Overwrites the entire disk once, with a full format, and removes every "
                        "partition on it. This is not a drive sanitize command."),
            parent);
        auto* confirm = new QCheckBox(
            QObject::tr("I understand this erases the entire disk and all of its partitions."),
            &dialog);
        nameConfirmationBox(confirm, QObject::tr("Confirm wipe disk"));
        // Across the whole row in both wipe dialogs, so the acknowledgment starts at one indent
        // whether the dialog has a Scope row or not (UI review F43: 21 px against 60 px).
        dialog.formLayout()->addRow(confirm);
        dialog.setAcceptEnabled(false);
        QObject::connect(confirm, &QCheckBox::toggled, &dialog, [&dialog](bool on) {
            dialog.setAcceptEnabled(on);
        });
        if (dialog.exec() != QDialog::Accepted) {
            return std::nullopt;
        }
        return PartitionOperationType::WipeDisk;
    }

    PartitionOperationDialog dialog(QObject::tr("Wipe Partition"),
                                    target_text,
                                    QObject::tr(
                                        "Choose how much of the selected partition to erase."),
                                    parent);
    auto* mode = new QComboBox(&dialog);
    mode->setAccessibleName(QObject::tr("Wipe scope"));
    mode->addItem(QObject::tr("Free space only (keep existing files)"), QStringLiteral("free"));
    mode->addItem(QObject::tr("Entire partition (erase all data)"), QStringLiteral("partition"));
    // Default to free-space for a mounted volume, full wipe for an unmounted one.
    mode->setCurrentIndex(target.drive_letter.isEmpty() ? 1 : 0);
    auto* confirm = new QCheckBox(QObject::tr("I understand the selected data is overwritten."),
                                  &dialog);
    nameConfirmationBox(confirm, QObject::tr("Confirm wipe partition"));
    dialog.formLayout()->addRow(QObject::tr("Scope:"), mode);
    dialog.formLayout()->addRow(confirm);
    dialog.setAcceptEnabled(false);
    QObject::connect(confirm, &QCheckBox::toggled, &dialog, [&dialog](bool on) {
        dialog.setAcceptEnabled(on);
    });
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return mode->currentData().toString() == QStringLiteral("partition")
               ? PartitionOperationType::WipePartition
               : PartitionOperationType::WipeFreeSpace;
}

namespace {

constexpr auto kSanitizeMethodsWindowsSends =
    std::to_array<const char*>({"block-erase", "crypto-erase"});

// What a person reads before a sanitize is queued: what it does, and that nothing stops it.
QString sanitizeWarningText() {
    return QObject::tr(
        "Sanitize asks the drive itself to erase all of its user data, at the firmware level, "
        "below "
        "anything Windows can see: every partition and file on the whole drive. It cannot be "
        "canceled once it has started, by S.A.K. Utility or by turning the PC off, and nothing on "
        "the drive can be recovered afterwards.");
}

// Why the sanitize cannot be queued with @p method, from what the scan knows (the typed
// confirmation comes after this dialog, so it is not asked for here).
QStringList sanitizeDialogRefusals(const PartitionDiskInfo& disk, const QString& method) {
    PartitionOperation probe;
    probe.type = PartitionOperationType::SanitizeDisk;
    probe.payload.insert(QStringLiteral("sanitize_method"), method);
    probe.payload.insert(QStringLiteral("sanitize_confirmed"), true);
    QStringList refusals = PartitionSafetyValidator::sanitizeRefusals(disk, probe);
    if (disk.is_system || disk.is_boot) {
        refusals.prepend(QObject::tr("Disk %1 holds the running Windows or what it starts from")
                             .arg(disk.disk_number.value()));
    }
    return refusals;
}

// The methods offered are the ones the drive itself reports and Windows' request can send; the
// method chosen comes back, or nothing when the dialog is closed.
std::optional<QString> showSanitizeDialog(QWidget* parent,
                                          const PartitionDiskInfo& disk,
                                          const QString& target_text) {
    PartitionOperationDialog dialog(
        QObject::tr("Sanitize Disk"), target_text, sanitizeWarningText(), parent);
    dialog.setObjectName(QStringLiteral("partitionSanitizeDialog"));
    auto* method = new QComboBox(&dialog);
    method->setObjectName(QStringLiteral("partitionSanitizeMethod"));
    method->setAccessibleName(QObject::tr("Sanitize method"));
    for (const char* offered : kSanitizeMethodsWindowsSends) {
        const QString name = QString::fromLatin1(offered);
        if (disk.nvme_sanitize_methods.contains(name)) {
            method->addItem(nvmeSanitizeMethodText(name), name);
        }
    }
    dialog.formLayout()->addRow(QObject::tr("Method:"), method);
    if (disk.nvme_sanitize_methods.contains(QStringLiteral("overwrite"))) {
        auto* note = new QLabel(
            QObject::tr("The drive also offers Overwrite, which Windows' sanitize request cannot "
                        "send."),
            &dialog);
        note->setWordWrap(true);
        dialog.formLayout()->addRow(note);
    }
    auto* refusals = new QLabel(&dialog);
    refusals->setObjectName(QStringLiteral("partitionSanitizeRefusals"));
    refusals->setWordWrap(true);
    refusals->setTextFormat(Qt::PlainText);
    dialog.formLayout()->addRow(refusals);
    dialog.setAcceptText(QObject::tr("Add to Queue"));
    const auto update = [&] {
        const QStringList reasons = sanitizeDialogRefusals(disk, method->currentData().toString());
        refusals->setText(
            reasons.isEmpty()
                ? QString()
                : QObject::tr("Cannot be queued: %1.").arg(reasons.join(QStringLiteral("; "))));
        refusals->setVisible(!reasons.isEmpty());
        dialog.setAcceptEnabled(reasons.isEmpty() && method->count() > 0);
    };
    QObject::connect(method, &QComboBox::currentIndexChanged, &dialog, update);
    update();
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return method->currentData().toString();
}

}  // namespace

void PartitionManagerPanel::onSanitizeDisk() {
    const auto selected = selectedTarget();
    const PartitionDiskInfo* disk = selectedDisk();
    if (!selected || selected->kind != PartitionTargetKind::Disk || disk == nullptr) {
        showWarningLogged(this, tr("Sanitize Disk"), tr("Select a disk before sanitizing it."));
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const QString target_text = targetIdentityText(selected, disk, nullptr);
    const auto method = showSanitizeDialog(this, *disk, target_text);
    if (!method) {
        Q_EMIT statusMessage(tr("Sanitize not queued"), sak::kTimerStatusDefaultMs);
        return;
    }
    // Typed, as for the SSD erase: a click alone does not queue the erase of a whole drive.
    const QString expected = QStringLiteral("SANITIZE DISK %1").arg(disk->disk_number.value());
    bool ok = false;
    const QString typed = QInputDialog::getText(this,
                                                tr("Sanitize Disk"),
                                                tr("Type %1 to queue:").arg(expected),
                                                QLineEdit::Normal,
                                                QString(),
                                                &ok)
                              .trimmed()
                              .toUpper();
    if (!ok || typed != expected) {
        Q_EMIT statusMessage(tr("Sanitize not queued"), sak::kTimerStatusDefaultMs);
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("sanitize_method"), *method);
    payload.insert(QStringLiteral("sanitize_confirmed"), true);
    queueOperation(PartitionOperationType::SanitizeDisk, *selected, expected_layout_hash, payload);
}

void PartitionManagerPanel::onWipeSelected() {
    const auto target = selectedTarget();
    if (!target) {
        return;
    }
    const QString expected_layout_hash = m_controller->inventory().layout_hash;
    const QString target_text = targetIdentityText(target, selectedDisk(), selectedPartition());
    const auto type = showWipeSelectionDialog(this, *target, target_text);
    if (!type.has_value()) {
        Q_EMIT statusMessage(tr("Wipe canceled"), sak::kTimerStatusDefaultMs);
        return;
    }
    // Bind the target confirmed in the wipe dialog so a mid-modal reselection cannot retarget the
    // wipe onto a different partition.
    queueOperation(*type, *target, expected_layout_hash);
}

namespace {

/// How a run ended, for the status bar while its box says the result whole (fix batch 5, E).
QString executionStatusLead(const PartitionExecutionResult& result) {
    if (result.cancelled) {
        return QObject::tr("Partition operation canceled");
    }
    if (!result.success) {
        return QObject::tr("Partition operation failed");
    }
    if (result.findings_need_attention) {
        return QObject::tr("Partition check needs attention");
    }
    return result.dry_run ? QObject::tr("Dry run complete")
                          : QObject::tr("Partition operation complete");
}

/// How a read-only tool check ended, for the status bar while its box says what it found.
QString toolCheckStatusLead(const PartitionFileSystemToolRunResult& result) {
    if (result.cancelled) {
        return QObject::tr("Filesystem check canceled");
    }
    if (result.blocked) {
        return QObject::tr("Filesystem check blocked");
    }
    return result.success ? QObject::tr("Filesystem check complete")
                          : QObject::tr("Filesystem check needs attention");
}

}  // namespace

void PartitionManagerPanel::onExecutionFinished(const PartitionExecutionResult& result) {
    // The run is over, though the controller reports it running until this result is read: an
    // open close prompt that asked about it goes first, so this result never opens over a prompt
    // that still says the work is running.
    RunningOperations::notifyChanged(this);
    Q_EMIT logOutput(result.report_text);
    // Surface a failed or timed-out apply as a warning rather than an information popup so the
    // technician can tell at a glance the operation did not complete; a user-initiated cancel is
    // an expected outcome and stays informational -- unless it left a step that Windows is still
    // carrying out on the disk, or something the cleanup after it could not remove, which the
    // technician must not read as nothing happening.
    const bool needs_attention =
        std::ranges::any_of(result.steps, [](const PartitionExecutionStep& step) {
            return step.may_still_run_in_windows || !step.stop_cleanup_not_removed.isEmpty();
        });
    QString message = result.message;
    if (m_unplug_note_pending) {
        m_unplug_note_pending = false;
        // Shown once the check has finished, so it does not say "after this finishes".
        message += QStringLiteral("\n\n") + tr("Eject the drive in Windows before you unplug it.");
    }
    // The box says the result whole; the status bar says how the run ended. The controller's
    // line, one sentence a volume, ran past the bar's first permanent widget (fix batch 5, E).
    Q_EMIT statusMessage(executionStatusLead(result), sak::kTimerStatusDefaultMs);
    // A check that ran to its end and found errors, or gave no answer about a volume, passed as a
    // run and is still a warning (fix batch 4, C).
    if ((result.success && !result.findings_need_attention) ||
        (result.cancelled && !needs_attention)) {
        showInformationLogged(this, tr("Partition Manager"), message);
        return;
    }
    showWarningLogged(this, tr("Partition Manager"), message);
}

// Fix batch 4 (C): Check Non-Windows File System's read-only tool check (e2fsck -n, fsck_hfs -n)
// ended in the status bar alone ("Filesystem check complete"). Its end now says what it found, as
// Check File System's does, in the same words.
void PartitionManagerPanel::onFileSystemCheckFinished(
    const PartitionFileSystemToolRunResult& result) {
    const auto outcome = volume_check::toolCheckOutcome(result, result.file_system);
    // As onExecutionFinished: the status bar says how the check ended, the box what it found.
    Q_EMIT statusMessage(toolCheckStatusLead(result), sak::kTimerStatusDefaultMs);
    if (outcome.needs_attention) {
        showWarningLogged(this, tr("Check Non-Windows File System"), outcome.text);
        return;
    }
    showInformationLogged(this, tr("Check Non-Windows File System"), outcome.text);
}

std::optional<PartitionTarget> PartitionManagerPanel::selectedTarget() const {
    if (m_controller->interactionBlocked()) {
        return std::nullopt;
    }
    const auto selected = m_table->selectedItems();
    if (selected.isEmpty()) {
        return std::nullopt;
    }
    const auto* row_item = m_table->item(selected.first()->row(), ColPartition);
    if (!row_item) {
        return std::nullopt;
    }
    const auto row_data = row_item->data(Qt::UserRole).toMap();
    PartitionTarget target;
    const QString kind = row_data.value(QStringLiteral("kind")).toString();
    target.disk_number =
        DiskNumber{static_cast<uint32_t>(row_data.value(QStringLiteral("disk")).toInt())};
    target.partition_number =
        PartitionNumber{static_cast<uint32_t>(row_data.value(QStringLiteral("partition")).toInt())};
    target.offset_bytes = row_data.value(QStringLiteral("offset")).toString().toULongLong();
    target.size_bytes = row_data.value(QStringLiteral("size")).toString().toULongLong();
    target.drive_letter = row_data.value(QStringLiteral("letter")).toString();
    target.kind = kind == rowKindName(TableRowKind::Disk) ? PartitionTargetKind::Disk
                  : kind == rowKindName(TableRowKind::Unallocated)
                      ? PartitionTargetKind::Unallocated
                      : PartitionTargetKind::Partition;
    return target;
}

const PartitionDiskInfo* PartitionManagerPanel::selectedDisk() const {
    const auto target = selectedTarget();
    if (!target) {
        return nullptr;
    }
    return PartitionSafetyValidator::findDisk(m_controller->inventory(), target->disk_number);
}

const PartitionInfoEx* PartitionManagerPanel::selectedPartition() const {
    const auto target = selectedTarget();
    const auto* disk = selectedDisk();
    if (!target || (disk == nullptr) || target->partition_number.value() == 0) {
        return nullptr;
    }
    return PartitionSafetyValidator::findPartition(*disk, target->partition_number);
}

QString PartitionManagerPanel::flagsForPartition(const PartitionInfoEx& partition) {
    QStringList flags;
    if (partition.is_system) {
        flags << QStringLiteral("System");
    }
    if (partition.is_boot) {
        flags << QStringLiteral("Boot");
    }
    if (partition.is_efi) {
        flags << QStringLiteral("EFI");
    }
    if (partition.is_msr) {
        flags << QStringLiteral("MSR");
    }
    if (partition.is_recovery) {
        flags << QStringLiteral("Recovery");
    }
    if (partition.volume && partition.volume->bitlocker_enabled) {
        flags << QStringLiteral("BitLocker");
    }
    return flags.join(QStringLiteral(", "));
}

QString PartitionManagerPanel::rowKindName(TableRowKind kind) {
    switch (kind) {
    case TableRowKind::Disk:
        return QStringLiteral("disk");
    case TableRowKind::Partition:
        return QStringLiteral("partition");
    case TableRowKind::Unallocated:
        return QStringLiteral("unallocated");
    }
    return QStringLiteral("unknown");
}

int PartitionManagerPanel::usedPercent(const PartitionInfoEx& partition) {
    if (!partition.volume || partition.volume->total_bytes == 0) {
        return 0;
    }
    const auto used = usedBytes(partition);
    return usedPercentForBytes(used, partition.volume->total_bytes);
}

uint64_t PartitionManagerPanel::usedBytes(const PartitionInfoEx& partition) {
    // The shrink guard in the safety validator compares a requested size against this exact
    // figure, so the panel must not compute its own.
    return sak::usedBytes(partition);
}

QString PartitionManagerPanel::partitionLabel(const PartitionInfoEx& partition) {
    // The table and the disk map name a partition as the review bars do: "*:" there said only
    // that EFI, MSR and Recovery had no letter (review 5, Z7).
    return reviewSegmentName(partition);
}

QColor PartitionManagerPanel::partitionColor(const PartitionDiskInfo& disk,
                                             const PartitionInfoEx& partition) {
    return partitionColorForRole(partitionColorRole(disk, partition));
}

QColor PartitionManagerPanel::unallocatedColor() {
    return kPartitionColorUnallocated;
}

}  // namespace sak
