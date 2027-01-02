// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/color_constants.h"
#include "sak/detachable_log_window.h"
#include "sak/layout_constants.h"
#include "sak/panel_chrome.h"
#include "sak/partition_apfs_writer.h"
#include "sak/partition_executor.h"
#include "sak/partition_file_system_detector.h"
#include "sak/partition_file_system_registry.h"
#include "sak/partition_file_system_tool_runner.h"
#include "sak/partition_manager_panel.h"
#include "sak/partition_operation_requests.h"
#include "sak/partition_os_migration.h"
#include "sak/running_operations.h"
#include "sak/storage_inventory_worker.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"
#include "sak/windows11_theme.h"

#include <QAbstractItemDelegate>
#include <QAccessible>
#include <QAccessibleActionInterface>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStyleOptionViewItem>
#include <QTabBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWizard>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

class PartitionManagerPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void modalCallbackGuardRejectsOnEarlyReturn();
    void modalInspectionCancelsWhenActionDoesNotOpen();
    void createImageAlwaysRequestsFullVerification_data();
    void createImageAlwaysRequestsFullVerification();
    void createImageRefusesUnknownOfflineState();
    void scanButtonIsStatefulAndInventorySummaryUsesStatusBar();
    void partitionTableUsesAomeiListChrome();
    void aVolumeWindowsCannotReadHasNoKnownSpace();
    void sidebarIsFixedAndHasNoRedundantPreviewBox();
    void sidebarActionsRenderAsCompactTextLinks();
    void sidebarActionsGateBySelectedTargetKind();
    void tableRowsFollowTheDiskAndCarryItsSize();
    void nonNativeFilesystemActionsExposeReadOnlyHfsCheck();
    void partitionOperationsScrollInsideGroup();
    // UI re-check R2 and R3.
    void sizePreviewLabelsReadOnTheirFill();
    void wizardReviewTextIsNotCutOff();
    void manageBitLockerOffersOnlyTheActionThatApplies();
    void resizePreviewShowsEveryRow();
    void resizeSupportLineStaysWholeWhenItWraps();
    void copyDiskTargetBarNamesTheCopy();
    void reviewBarsNamePartitionsWithoutALetter();
    void spaceAnalyzerHidesATypeColumnWithOneValue();
    void aCopyTargetWithNoSizeSaysWhatItTakes();
    void convertStylePromptNamesTheDiskAndItsStyle();
    void optimizeDialogHasOnePrimaryButtonAndOneLabel();
    void operationsListScrollsDownOnly();
    void wipeAcknowledgementsShareOneIndent();
    void wizardsTitleEveryPageInTheHeader();
    void diskMapLegendContainsCommercialColorRoles();
    void thePendingCountIsInTheStatusBar();
    void diskMapLegendColorsMatchRenderedRoles();
    void unallocatedRoleUsesDarkGrayPalette();
    void ribbonButtonsUseIcons8SvgSources();
    void theRefreshIconStandsOutOnItsBlueButton();
    void ribbonIconsAreDrawnAtTheirDeviceSize();
    void themedIconPixmapIsTheDeviceSizeAskedFor();
    void diskMapUsesCompactSpacing();
    void diskMapHighlightsOnlySelectedPartition();
    void diskMapHighlightsSelectedDiskRow();
    void diskMapContextMenuSelectsMatchingTargets();
    void keyboardReachesTheDiskTableFromEveryControl();
    void tabMovesOnFromTheDiskTableAndBack();
    void mapClickGivesTheDiskTableTheKeyboard();
    void keyboardOpensTheRowMenuARightClickOpens();
    void actionsReturnBeforeTheirDialogsOpen();
    void contextMenuOmitsRibbonAndQueueControls();
    void convertDynamicToBasicRefusesABasicDisk();
    void aScanThatFoundNoDisksSaysWhy();
    void aScanThatDidNotFinishSaysSo();
    void aScanShowsWhichDiskItIsOn();
    void smallPartitionsStayVisibleInTheBars();
    void diskMapSegmentsSelectMatchingTableRows();
    void redoButtonEnablesOnlyAfterUndo();
    void diskMapRendersTypeColorInsideNeutralShell();
    void bottomDiskMapCanResizeIntoTableSpace();
    void theDiskDrawingFollowsTheTheme();
    void reviewBarsNameAndDivideEveryPartition();
    void copyDiskReviewDividesItsPartitionsInTheWizard();
    void finalApplyReviewContainsLayoutDiff();
    void applyReviewRejectsQueueMutation();
    void applyPreviewPreservesTrailingFreeSpan();
    void applyPreviewRefusesOverflowingFreeSpan();
    void applyPreviewRefusesResizeSplitAndMergeOverflow();
    void consumePreviewRefusesOverflowingFreeSpan();
    void consumePreviewRefusesOverflowingRequest();
    void consumePreviewPreservesNormalRemainders();
    void clusterBackupIdentityFailsClosed();
    void restoreImagePinsContentBeforeApproval();
    void restoreImageSourceMapsDeviceGuid();
    void restoreImageSourceRefusesDriveRootWithoutIdentity();
    void restoreImageSourceMapsVolumeGuidRoot();
    void restoreImageSourceRefusesAmbiguousIdentity();
    void restoreImageSourceRefusesUnmappedIdentity();
    void restoreImageSourceRefusesUncAliases();
    void restoreImageQueuesConfirmedTarget();
    void typeIdPromptKeepsTheExampleGuidWhole();
    void modalQueueBindsReviewedTarget();
    void modalQueueRefusesChangedLayout();
    void cloneAndUsedScalingDoNotOverflow() const;
    void scaledBytesDivisionBoundaries() const;
    void customRawCloneTargetsMustExist() const;
    void apfsUnknownModeIsRefused() const;
    void everyWizardUsesTheAppsWizardStyle();
    void initializeDiskNamesTheDisk();
    void diskCopyWizardHasNoUnprobedCustomTarget();
    void aSelectedRowQueuesWhatTheStepClientBuilds();
    void diskCopyWizardOffersOnlyWhatTheCopyDoes();
    void diskCopyWizardShowsTheRunningDiskTurnedOff();
    void diskCopyWizardCannotFinishWithNoTarget();
    void migrationWizardSaysSnapshotAndOffersTheChoice();
    void migrationWizardQueuesItsPlanAndTheChoice();
    void migrationWizardShowsWhyATargetIsRefused();
    void migrateWizardFinishWaitsForTheAcknowledgement();
    void copyDiskWizardFinishWaitsForTheAcknowledgement();
    void copyPartitionWizardFinishWaitsForTheAcknowledgement();
    void copyPartitionWizardWaitsForATargetPath();
    void rightClickExtendIsTheSidebarsExtend();
    void ssdSecureEraseSaysWhyItIsBlocked();
    void recoveryWizardWriteBackWaitsForTheAcknowledgement();
    void recoveryWizardRefusesALivePartitionsPlace();
    void bootRepairOnAnAttachedDiskRepairsThatDisk();
    void bootRepairOnTheRunningDiskRepairsTheRunningWindows();
    void createImageOverAnExistingFileCarriesTheDialogsAnswer();
    void labelsSayWhatTheToolDoes();
    void noVisibleTextSaysCertified();
    void refusedOperationSaysWhy();
    void applyRefusalSaysNotAppliedWhileTheBoxSaysWhy();
    void theControllersResetReachesTheStatusBar();
    void logShowsPlainTextWhenARunFinishes();
    void createDialogHasNoTypeItCannotQueue();
    void readOnlyCheckButtonSaysItRunsNow();
    void dataRecoverySaysWhenItCouldNotReadTheSource();
    void dataRecoveryRefusesItsOwnSourceBeforeTheScan();
    void dataRecoveryShowsWhatItFound();
    void runtimeManifestUsesCanonicalTrustedResolver();
    void propertiesActionIsFirstClass();
    void propertiesDialogShowsRawFilesystemMetadata();
    void propertiesAndInspectShowRawFilesystemSanityNotes();
    void extFilesystemWriteActionsQueueWithConfirmation() const;
    void resizeSaysWindowsCannotResizeFat32() const;
    void resizeGrowsAnApfsPartitionOnly() const;
    void aDisabledSizeHandleKnobIsDrawnDisabled_data() const;
    void aDisabledSizeHandleKnobIsDrawnDisabled() const;
    void aDisabledSizeBarDrawsItsHandlesDisabled_data() const;
    void aDisabledSizeBarDrawsItsHandlesDisabled() const;
    void aDisabledLogSwitchIsDrawnDisabled_data() const;
    void aDisabledLogSwitchIsDrawnDisabled() const;
    void resizeOffersOnlySizesTheQueueTakes() const;
    void resizeShowsNoUsableFreeSpaceWhereTheSizeCannotChange() const;
    void apfsContainerActionAllowsWritableApfsVolumes();
    void manageBitLockerShowsStatusDialog();
    void theTableHeaderReachesTheRightEdge();
    void manageBitLockerReadsWhatAStandardScanCannot();
    void diskDefragShowsOptimizeDialog();
    void diskDefragWaitsForApplyOnADriveWindowsCannotName();
    void ssdSecureEraseShowsQueueDialog();
    void sanitizeDialogOffersOnlyWhatTheDriveReports();
    void sanitizeQueuesOnlyAfterTheTypedConfirmation();
    void ssdSecureEraseNamesTheBusItSees();
    void readOnlyScansRunNowWithoutQueueing();
    void checkFileSystemSaysToWaitBeforeUnplugging();
    void newCheckTextsFitTheResultBox();
    void newResizeTextsFitTheResizeDialog();
    void newResizeFreeSpaceTextsFitTheResizeDialog();
    void checkFileSystemSaysWhatTheCheckFound();
    void nonWindowsCheckSaysWhatItFound();
    void newTypeIdPromptFitsItsDialog();
    void windowsPhaseDisablesCancelAndSaysSo();
    void openClosePromptFollowsTheRun();
    void scanFileSystemsIsDiskLevelOnly();
    void spaceAnalyzerExposesCommercialViews();
    // UI review F3-F6: sizes sorted as text, labels left beside hidden fields, a confirmation cut
    // at the dialog's edge, and quick-partition editors taller than their rows.
    void spaceAnalyzerSortsSizesByBytes();
    void applyPreviewUsesTheMapColoursAndReadableLabels();
    void formatDialogHidesWholeRowsAndShowsTheWholeConfirmation();
    void quickPartitionRowsFitTheirEditors();
    void quickPartitionHasOnePrimaryButton();
    void changeClusterSizeQueuesVerifiedReformatOperation();
    void allocateFreeSpaceQueuesAdjacentDonorOperation();
    void destructiveBackupIsRevalidatedAfterModal();
    void unallocatedAllocateFreeSpaceQueuesAdjacentEngines();
    void formerCommercialCompatibilityActionsQueueDirectEngines();
    void createDialogExposesSynchronizedHandleControls();
    void wipeActionLetsUserChooseScope();
    void quickPartitionSizesFailClosedOnMalformedCustomAndOverflow();
    void quickPartitionBatchHonorsCapacityAtomically();
    void wizardEntryPointsRespectRunningOperationGuard() const;
    void controllerWatcherLifetimeBlocksInteraction();
    void sourceTextReadIgnoresLineEndings();
    void inventoryStateIsHonestAboutFailedPartitionEnumeration();

private:
    QTimer m_modal_watchdog;
};

namespace {

constexpr uint64_t kTestMegabyteBytes = 1024 * 1024;
constexpr uint64_t kCreateDialogFreeMegabytes = 512;
constexpr int kCreateDialogSizeMegabytes = 256;
constexpr int kCreateDialogBeforeMegabytes = 128;
constexpr int kOperationSizePreviewLabelWidth = 92;
constexpr int kOperationSizePreviewRowHeight = 24;
constexpr int kPreviewDragTargetEndMegabytes = 448;
constexpr int kPreviewDragExpectedSizeMegabytes = 300;
constexpr int kHorizontalMarginCount = 2;
constexpr int kRenderedSegmentFillLightness = 160;
constexpr int kModalWatchdogMs = 1500;
constexpr double kWcagTextContrast = 4.5;

/// WCAG 2 contrast ratio between two colors, 1 to 21.
double wcagContrast(const QColor& first, const QColor& second) {
    const auto luminance = [](const QColor& color) {
        const auto linear = [](double channel) {
            return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
        };
        return (0.2126 * linear(color.redF())) + (0.7152 * linear(color.greenF())) +
               (0.0722 * linear(color.blueF()));
    };
    const double a = luminance(first);
    const double b = luminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

/// WCAG 2's bar for a graphic a person needs to see: 3:1 from what is around it.
constexpr double kWcagGraphicContrast = 3.0;
/// A pixel this opaque is the drawing's own color, not its anti-aliased rim.
constexpr int kSolidInkAlpha = 250;
/// Fewer solid pixels than this is not a drawing to judge.
constexpr int kLeastSolidInkPixels = 20;

/// @p css ("rgba(r, g, b, a)" or "#rrggbb") drawn over the opaque @p backdrop: what a translucent
/// stop of the theme's button gradients shows on the surface under the button.
QColor cssOver(const QString& css, const QColor& backdrop) {
    static const QRegularExpression kRgba(
        QStringLiteral(R"(rgba\((\d+),\s*(\d+),\s*(\d+),\s*([0-9.]+)\))"));
    const QRegularExpressionMatch match = kRgba.match(css);
    if (!match.hasMatch()) {
        return QColor(css);
    }
    const double alpha = match.captured(4).toDouble();
    const auto mix = [alpha](int top, int base) {
        return qRound((alpha * top) + ((1.0 - alpha) * base));
    };
    return QColor(mix(match.captured(1).toInt(), backdrop.red()),
                  mix(match.captured(2).toInt(), backdrop.green()),
                  mix(match.captured(3).toInt(), backdrop.blue()));
}

/// The weakest contrast with @p background among @p icon's solid pixels, and how many there are.
struct SolidInk {
    double weakest{std::numeric_limits<double>::max()};
    int pixels{0};
};

SolidInk solidInkOn(const QImage& icon, const QColor& background) {
    SolidInk ink;
    for (int y = 0; y < icon.height(); ++y) {
        for (int x = 0; x < icon.width(); ++x) {
            const QColor pixel = icon.pixelColor(x, y);
            if (pixel.alpha() >= kSolidInkAlpha) {
                ++ink.pixels;
                ink.weakest = std::min(ink.weakest, wcagContrast(pixel, background));
            }
        }
    }
    return ink;
}

/// The ribbon button that scans the disks (its caption reads Scan Disks, then Refresh Disks).
QToolButton* refreshRibbonButton(const QWidget& panel) {
    const auto buttons = panel.findChildren<QToolButton*>(QStringLiteral("partitionRibbonButton"));
    for (QToolButton* button : buttons) {
        if (button->property("iconPath").toString() ==
            QStringLiteral(":/icons/icons/icons8-pm-refresh.svg")) {
            return button;
        }
    }
    return nullptr;
}

class ScopedModalInspection {
public:
    template <typename Callback>
    explicit ScopedModalInspection(Callback callback) {
        // A refused action may never enter a modal loop. Destroying this timer before the
        // captured stack locals prevents its callback from leaking into the next test.
        m_timer.setSingleShot(true);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, std::move(callback));
        m_timer.start(0);
    }

private:
    QTimer m_timer;
};

// The table lists a disk's partitions and gaps in disk order, so a gap is found by kind, not by
// being last.
void selectFirstUnallocatedRow(QTableWidget* table) {
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->item(row, 0)->data(Qt::UserRole).toMap().value(QStringLiteral("kind")) ==
            QStringLiteral("unallocated")) {
            table->selectRow(row);
            return;
        }
    }
}

auto rejectDialogOnReturn(QDialog* dialog) {
    // QtTest assertions return from timer callbacks, leaving dialog.exec() running unless
    // the callback owns a cleanup guard. QPointer also covers delete-on-close dialogs.
    return qScopeGuard([guarded_dialog = QPointer<QDialog>(dialog)]() {
        if (guarded_dialog && guarded_dialog->isVisible()) {
            guarded_dialog->reject();
        }
    });
}

void clickEnabledDialogAccept(QDialog* dialog) {
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    QVERIFY2(buttons != nullptr, "Operation dialog needs its action button box");
    auto* accept = buttons->button(QDialogButtonBox::Ok);
    QVERIFY2(accept != nullptr, "Operation dialog needs its Add to Queue button");
    QVERIFY2(accept->isEnabled(), "Valid operation must enable Add to Queue");
    accept->click();
}

void failAndCloseUnexpectedInteraction(const char* reason) {
    if (auto* popup = QApplication::activePopupWidget()) {
        const QString failure =
            QStringLiteral("%1: popup %2 (%3)")
                .arg(QString::fromLatin1(reason), popup->windowTitle(), popup->accessibleName());
        QTest::qFail(qPrintable(failure), __FILE__, __LINE__);
        popup->close();
    }
    if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
        const QString failure =
            QStringLiteral("%1: dialog %2 (%3)")
                .arg(QString::fromLatin1(reason), dialog->windowTitle(), dialog->accessibleName());
        QTest::qFail(qPrintable(failure), __FILE__, __LINE__);
        dialog->reject();
    }
}

// Source text with CRLF folded to LF. The source assertions in this suite spell a line break as
// "\n", and a Git for Windows checkout (the default autocrlf=true, and CI) has CRLF while an
// editor-written working copy may have LF, so a raw read made those assertions depend on how the
// file was last written rather than on what it says.
QString readSourceText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QString text = QString::fromUtf8(file.readAll());
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return text;
}

QString readRepoSource(const QString& relative_path) {
    const QDir repo_root(QStringLiteral(SAK_REPO_ROOT));
    return readSourceText(repo_root.filePath(relative_path));
}

struct CreateDialogInspection {
    bool inspected{false};
    bool has_size_handle{false};
    bool has_location_handle{false};
    bool windows_native_file_systems_only{false};
    bool size_synced{false};
    bool location_synced{false};
    bool preview_drag_synced{false};
    QString file_system_items;
};

template <typename Widget>
Widget* findAccessibleWidget(QDialog* dialog, const QString& accessibleName) {
    const auto widgets = dialog->findChildren<Widget*>();
    // A confirmation box's name is its whole sentence, with the short version as its description.
    const auto it = std::find_if(widgets.cbegin(), widgets.cend(), [&](const Widget* widget) {
        return widget->accessibleName() == accessibleName ||
               widget->accessibleDescription() == accessibleName;
    });
    return it == widgets.cend() ? nullptr : *it;
}

bool hasActionButton(const QList<QToolButton*>& buttons,
                     const QString& name,
                     const QString& tooltip,
                     bool requireEnabled = false) {
    return std::any_of(buttons.cbegin(), buttons.cend(), [&](const QToolButton* button) {
        return button->accessibleName() == name && button->toolTip() == tooltip &&
               (!requireEnabled || button->isEnabled());
    });
}

QToolButton* findToolButtonByName(QWidget* root, const QString& name) {
    const auto buttons = root->findChildren<QToolButton*>();
    const auto it = std::find_if(buttons.cbegin(), buttons.cend(), [&](const QToolButton* button) {
        return button->accessibleName() == name;
    });
    return it == buttons.cend() ? nullptr : *it;
}

// The certification lab's evidence checklist and its Copy button were internal process text
// shown to people erasing a drive. Neither may come back: the rows are exactly what a user needs
// to decide, and no button copies anything.
void verifyEraseDialogShowsNoInternalChecklist(QDialog* dialog, QTableWidget* status) {
    QStringList row_names;
    for (int row = 0; row < status->rowCount(); ++row) {
        row_names.append(status->item(row, 0) ? status->item(row, 0)->text() : QString());
    }
    QCOMPARE(row_names,
             QStringList({QStringLiteral("Target disk"),
                          QStringLiteral("Model"),
                          QStringLiteral("Serial number"),
                          QStringLiteral("Bus type"),
                          QStringLiteral("Media type"),
                          QStringLiteral("Device class"),
                          QStringLiteral("Erase status"),
                          QStringLiteral("Erase method")}));
    QStringList button_texts;
    for (const auto* push : dialog->findChildren<QPushButton*>()) {
        button_texts.append(push->text());
    }
    QVERIFY2(std::ranges::none_of(button_texts,
                                  [](const QString& text) {
                                      return text.contains(QStringLiteral("Copy"),
                                                           Qt::CaseInsensitive) ||
                                             text.contains(QStringLiteral("Checklist"),
                                                           Qt::CaseInsensitive);
                                  }),
             qPrintable(button_texts.join(QStringLiteral(", "))));
}

QString propertyTableValue(QTableWidget* table, const QString& propertyName) {
    for (int row = 0; row < table->rowCount(); ++row) {
        const auto* name = table->item(row, 0);
        const auto* value = table->item(row, 1);
        if (name && value && name->text() == propertyName) {
            return value->text();
        }
    }
    return {};
}

// Review 2 found every property dialog cutting its labels and values ("Raw target ...",
// "Optimizatio...", "In-app ...", "This is not an ATA Secure ..."). The label column is as wide
// as its longest label, and every row is as tall as its wrapped value.
QString propertyTableCut(QTableWidget* table) {
    if (!table->wordWrap()) {
        return QStringLiteral("values do not wrap");
    }
    // QTableView keeps these protected; QAbstractItemView has them public.
    const QAbstractItemView* view = table;
    if (table->columnWidth(0) < view->sizeHintForColumn(0)) {
        return QStringLiteral("the label column is %1 px for %2 px of label")
            .arg(table->columnWidth(0))
            .arg(view->sizeHintForColumn(0));
    }
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->rowHeight(row) < view->sizeHintForRow(row)) {
            return QStringLiteral("row %1 (%2) is %3 px for %4 px of text")
                .arg(row)
                .arg(table->item(row, 0)->text())
                .arg(table->rowHeight(row))
                .arg(view->sizeHintForRow(row));
        }
    }
    return {};
}

void addUnallocatedTestSelection(QTableWidget* table) {
    table->setRowCount(1);
    QVariantMap rowData{{QStringLiteral("kind"), QStringLiteral("unallocated")},
                        {QStringLiteral("disk"), 1},
                        {QStringLiteral("offset"), QStringLiteral("0")},
                        {QStringLiteral("size"),
                         QString::number(kCreateDialogFreeMegabytes * kTestMegabyteBytes)}};
    auto* item = new QTableWidgetItem(QStringLiteral("Unallocated"));
    item->setData(Qt::UserRole, rowData);
    table->setItem(0, 0, item);
    table->selectRow(0);
}

void sendMouse(QWidget* target,
               QEvent::Type type,
               const QPoint& position,
               Qt::MouseButton button,
               Qt::MouseButtons buttons) {
    QMouseEvent event(
        type, position, target->mapToGlobal(position), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(target, &event);
}

QPoint previewHandlePoint(const QWidget* preview, int endMegabytes) {
    const int trackLeft = sak::ui::kMarginSmall + kOperationSizePreviewLabelWidth;
    const int trackWidth = preview->width() - (sak::ui::kMarginSmall * kHorizontalMarginCount) -
                           kOperationSizePreviewLabelWidth;
    return {trackLeft +
                ((endMegabytes * trackWidth) / static_cast<int>(kCreateDialogFreeMegabytes)),
            sak::ui::kMarginSmall + (kOperationSizePreviewRowHeight / kHorizontalMarginCount)};
}

void dragPreviewHandle(QWidget* preview) {
    const auto startPoint =
        previewHandlePoint(preview, kCreateDialogBeforeMegabytes + kCreateDialogSizeMegabytes);
    const auto targetPoint = previewHandlePoint(preview, kPreviewDragTargetEndMegabytes);
    sendMouse(preview, QEvent::MouseButtonPress, startPoint, Qt::LeftButton, Qt::LeftButton);
    sendMouse(preview, QEvent::MouseMove, targetPoint, Qt::NoButton, Qt::LeftButton);
    sendMouse(preview, QEvent::MouseButtonRelease, targetPoint, Qt::LeftButton, Qt::NoButton);
}

void flushDeferredDeletes() {
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();
}

void closeNextPopup() {
    QTimer::singleShot(0, []() {
        if (auto* popup = QApplication::activePopupWidget()) {
            popup->close();
        }
    });
}

/// Presses a Partition Manager action: it queues what it does, so this runs that as well.
void pressAction(QAbstractButton* button) {
    button->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
}

/// Whether @p press opened a dialog, and whether it did so before the press returned.
struct PressOutcome {
    bool dialog_opened{false};
    bool opened_inside_press{false};
};

template <typename Press>
PressOutcome watchPressForDialog(Press press) {
    PressOutcome outcome;
    bool press_returned = false;
    QTimer watcher;
    watcher.setInterval(5);
    QObject::connect(&watcher, &QTimer::timeout, &watcher, [&outcome, &press_returned]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        outcome.dialog_opened = true;
        outcome.opened_inside_press = !press_returned;
        dialog->reject();
    });
    watcher.start();
    press();
    press_returned = true;
    constexpr int kDialogBoundMs = 15'000;
    (void)QTest::qWaitFor([&outcome]() { return outcome.dialog_opened; }, kDialogBoundMs);
    return outcome;
}

void sendContextMenu(QWidget* target) {
    const QPoint point = target->rect().center();
    closeNextPopup();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    flushDeferredDeletes();
}

QStringList contextMenuActionTexts(QWidget* target) {
    QStringList texts;
    QTimer::singleShot(0, [&texts]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            return;
        }
        const auto actions = menu->actions();
        for (const auto* action : actions) {
            if (!action->isSeparator()) {
                texts.append(action->text());
            }
        }
        menu->close();
    });
    const QPoint point = target->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    flushDeferredDeletes();
    return texts;
}

QHash<QString, bool> contextMenuActionStates(QWidget* target) {
    QHash<QString, bool> states;
    QTimer::singleShot(0, [&states]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            return;
        }
        const auto actions = menu->actions();
        for (const auto* action : actions) {
            if (!action->isSeparator()) {
                states.insert(action->text(), action->isEnabled());
            }
        }
        menu->close();
    });
    const QPoint point = target->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    flushDeferredDeletes();
    return states;
}

bool comboHasItem(const QComboBox* combo, const QString& text) {
    if (!combo) {
        return false;
    }
    for (int index = 0; index < combo->count(); ++index) {
        if (combo->itemText(index).compare(text, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

QString comboItemsText(const QComboBox* combo) {
    QStringList items;
    for (int index = 0; combo && index < combo->count(); ++index) {
        items.append(combo->itemText(index));
    }
    return items.join('|');
}

QString comboInventoryText(QDialog* dialog) {
    QStringList comboDescriptions;
    const auto combos = dialog->findChildren<QComboBox*>();
    for (const auto* combo : combos) {
        comboDescriptions.append(
            QStringLiteral("%1=[%2]").arg(combo->accessibleName(), comboItemsText(combo)));
    }
    return comboDescriptions.join(QStringLiteral("; "));
}

QComboBox* findCreateFileSystemCombo(QDialog* dialog) {
    const auto combos = dialog->findChildren<QComboBox*>();
    for (auto* combo : combos) {
        if (comboHasItem(combo, QStringLiteral("NTFS")) &&
            comboHasItem(combo, QStringLiteral("FAT32")) &&
            comboHasItem(combo, QStringLiteral("exFAT"))) {
            return combo;
        }
    }
    return nullptr;
}

void inspectCreateFileSystems(QDialog* dialog, CreateDialogInspection* result) {
    const auto* fileSystem = findCreateFileSystemCombo(dialog);
    result->file_system_items = fileSystem ? comboItemsText(fileSystem)
                                           : comboInventoryText(dialog);
    // Create formats Windows-native file systems only; non-native formatting moved to Format.
    result->windows_native_file_systems_only =
        fileSystem && comboHasItem(fileSystem, QStringLiteral("NTFS")) &&
        comboHasItem(fileSystem, QStringLiteral("exFAT")) &&
        comboHasItem(fileSystem, QStringLiteral("FAT32")) &&
        !comboHasItem(fileSystem, QStringLiteral("ext4")) &&
        !comboHasItem(fileSystem, QStringLiteral("HFSX")) &&
        !comboHasItem(fileSystem, QStringLiteral("APFS")) &&
        !comboHasItem(fileSystem, QStringLiteral("Linux swap"));
}

void inspectCreateHandleControls(QDialog* dialog, CreateDialogInspection* result) {
    auto* sizeHandle = findAccessibleWidget<QSlider>(dialog,
                                                     QStringLiteral("Partition size handle"));
    auto* locationHandle =
        findAccessibleWidget<QSlider>(dialog, QStringLiteral("Free space before handle"));
    auto* sizeSpin = findAccessibleWidget<QSpinBox>(dialog, QStringLiteral("Partition size"));
    auto* locationSpin =
        findAccessibleWidget<QSpinBox>(dialog, QStringLiteral("Free space before new partition"));
    auto* sizePreview =
        dialog->findChild<QWidget*>(QStringLiteral("partitionOperationSizePreview"));
    result->has_size_handle = sizeHandle != nullptr;
    result->has_location_handle = locationHandle != nullptr;
    if (!sizeHandle || !locationHandle || !sizeSpin || !locationSpin || !sizePreview) {
        return;
    }

    sizeHandle->setValue(kCreateDialogSizeMegabytes);
    locationHandle->setValue(kCreateDialogBeforeMegabytes);
    result->size_synced = sizeSpin->value() == kCreateDialogSizeMegabytes;
    result->location_synced = locationSpin->value() == kCreateDialogBeforeMegabytes;
    QApplication::processEvents();
    dragPreviewHandle(sizePreview);
    result->preview_drag_synced = sizeSpin->value() >= kPreviewDragExpectedSizeMegabytes &&
                                  locationSpin->value() == kCreateDialogBeforeMegabytes;
}

void inspectCreateDialog(QDialog* dialog, CreateDialogInspection* result) {
    inspectCreateFileSystems(dialog, result);
    inspectCreateHandleControls(dialog, result);
    result->inspected = true;
}

QColor averageColor(const QImage& image, const QRect& rect) {
    uint64_t red = 0;
    uint64_t green = 0;
    uint64_t blue = 0;
    uint64_t count = 0;
    const QRect bounds = rect.intersected(image.rect());
    for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            const QColor color = image.pixelColor(x, y);
            red += static_cast<uint64_t>(color.red());
            green += static_cast<uint64_t>(color.green());
            blue += static_cast<uint64_t>(color.blue());
            ++count;
        }
    }
    if (count == 0) {
        return {};
    }
    return {static_cast<int>(red / count),
            static_cast<int>(green / count),
            static_cast<int>(blue / count)};
}

// True when the widget's own paintEvent leaves the extreme (0,0) corner unpainted while filling
// its interior -- i.e. it actually paints a rounded fill. Forces the fill role(s) (Base, and
// AlternateBase for a gradient tile) to a distinct marker and selected=false, renders only this
// widget's paintEvent (empty flags: no child overpaint, no auto background fill) onto a
// contrasting ground, and samples center vs corner. Non-vacuous: a square fill would tint the
// corner the fill marker and fail cornerClipped, while the center pixel proves the body is filled.
bool rendersRoundedCorners(QWidget* widget) {
    const QColor fillMarker(255, 0, 0);
    const QColor groundMarker(0, 0, 255);
    QPalette pal = widget->palette();
    pal.setColor(QPalette::Base, fillMarker);
    pal.setColor(QPalette::AlternateBase, fillMarker);
    widget->setPalette(pal);
    widget->setProperty("selected", false);
    widget->resize(60, 40);
    const QSize sz = widget->size();
    QImage image(sz, QImage::Format_ARGB32);
    image.fill(groundMarker);
    widget->render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
    const bool interiorFilled = image.pixelColor(sz.width() / 2, sz.height() / 2) == fillMarker;
    const bool cornerClipped = image.pixelColor(0, 0) == groundMarker;
    return interiorFilled && cornerClipped;
}

// True when the widget paints NOTHING (no fill and no border) along its right edge -- i.e. it
// renders as a flat text link, not a filled/bordered button. The widget is made wide so the
// right-edge strip is clear of the left-aligned icon/text, then only its own paintEvent is
// rendered (empty flags: no auto background fill) over a ground marker and the strip is sampled.
// A filled or bordered button paints that strip a non-ground color and fails -- which is exactly
// the "should not render as filled buttons" counterfactual this certifies against.
bool paintsFlatRightEdge(QWidget* widget) {
    const QColor ground(0, 0, 255);
    widget->resize(200, 22);
    const QSize sz = widget->size();
    QImage image(sz, QImage::Format_ARGB32);
    image.fill(ground);
    widget->render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
    const int x = sz.width() - 1;
    return image.pixelColor(x, 1) == ground && image.pixelColor(x, sz.height() / 2) == ground &&
           image.pixelColor(x, sz.height() - 2) == ground;
}

int chroma(const QColor& color) {
    const int high = std::max({color.red(), color.green(), color.blue()});
    const int low = std::min({color.red(), color.green(), color.blue()});
    return high - low;
}

int colorDistance(const QColor& lhs, const QColor& rhs) {
    return std::abs(lhs.red() - rhs.red()) + std::abs(lhs.green() - rhs.green()) +
           std::abs(lhs.blue() - rhs.blue());
}

sak::PartitionInventory applyReviewInventoryFixture() {
    sak::PartitionVolumeInfo volume;
    volume.drive_letter = QStringLiteral("T");
    volume.volume_guid = QStringLiteral("target-device");
    volume.file_system = QStringLiteral("NTFS");
    volume.total_bytes = 128 * kTestMegabyteBytes;
    volume.free_bytes = 64 * kTestMegabyteBytes;

    sak::PartitionInfoEx partition;
    partition.disk_number = sak::DiskNumber{0};
    partition.partition_number = sak::PartitionNumber{1};
    partition.type_name = QStringLiteral("Basic");
    partition.size_bytes = volume.total_bytes;
    partition.volume = volume;

    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.partition_style = QStringLiteral("GPT");
    disk.health_status = QStringLiteral("Healthy");
    disk.operational_status = QStringLiteral("Online");
    disk.size_bytes = volume.total_bytes;
    disk.partitions.append(partition);

    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("panel-apply-review-layout");
    inventory.disks.append(disk);
    return inventory;
}

sak::PartitionInventory modalTargetBindingInventoryFixture() {
    auto inventory = applyReviewInventoryFixture();
    auto& disk = inventory.disks[0];
    sak::PartitionInfoEx second = disk.partitions.first();
    second.partition_number = sak::PartitionNumber{2};
    second.offset_bytes = disk.partitions.first().offset_bytes + disk.partitions.first().size_bytes;
    second.volume->drive_letter = QStringLiteral("D");
    second.volume->volume_guid = QStringLiteral("\\\\?\\Volume{SECOND}\\");
    disk.partitions.append(second);
    disk.size_bytes = second.offset_bytes + second.size_bytes;
    inventory.layout_hash = QStringLiteral("modal-target-binding-layout");
    return inventory;
}

// The drive letter of every volume in @p inventory, upper case.
QStringList fixtureDriveLetters(const sak::PartitionInventory& inventory) {
    QStringList letters;
    for (const auto& disk : inventory.disks) {
        for (const auto& partition : disk.partitions) {
            if (partition.volume) {
                letters.append(partition.volume->drive_letter.left(1).toUpper());
            }
        }
    }
    return letters;
}

// The first letter, from Z down, that is not in @p used.
QString spareDriveLetter(const QStringList& used) {
    for (char letter = 'Z'; letter >= 'A'; --letter) {
        const QString spare = QString(QLatin1Char(letter));
        if (!used.contains(spare)) {
            return spare;
        }
    }
    return {};
}

// Create Image refuses a destination on the source disk by its drive letter, and the fixture's
// volumes have letters of their own (D among them), while the test's temporary folder may be on
// any drive (a CI build tree is on D:). Each fixture volume on @p destination's drive takes a
// letter, from Z down, that no fixture volume has and that is not that drive.
void moveFixtureVolumesOffDrive(sak::PartitionInventory& inventory, const QString& destination) {
    if (destination.size() < 2 || !destination.at(0).isLetter() ||
        destination.at(1) != QLatin1Char(':')) {
        return;
    }
    const QString drive = destination.left(1).toUpper();
    QStringList used = fixtureDriveLetters(inventory);
    used.append(drive);
    for (auto& disk : inventory.disks) {
        for (auto& partition : disk.partitions) {
            if (partition.volume && partition.volume->drive_letter.left(1).toUpper() == drive) {
                partition.volume->drive_letter = spareDriveLetter(used);
                used.append(partition.volume->drive_letter);
            }
        }
    }
}

sak::PartitionInventory imageSourceMappingInventory() {
    auto inventory = applyReviewInventoryFixture();
    auto& target_volume = *inventory.disks[0].partitions[0].volume;
    target_volume.volume_guid = QStringLiteral("\\\\?\\Volume{TARGET}\\");
    target_volume.drive_letter = QStringLiteral("C");

    sak::PartitionDiskInfo other_disk = inventory.disks[0];
    other_disk.disk_number = sak::DiskNumber{1};
    other_disk.partitions[0].disk_number = other_disk.disk_number;
    other_disk.partitions[0].volume->volume_guid = QStringLiteral("\\\\?\\Volume{OTHER}\\");
    other_disk.partitions[0].volume->drive_letter = QStringLiteral("D");
    inventory.disks.append(other_disk);
    return inventory;
}

std::optional<bool> imageSourceRelation(const sak::PartitionInventory& inventory,
                                        const QString& path,
                                        const QString& device,
                                        const QString& root) {
    return sak::partitionImageSourceOnTargetDiskForTest(inventory, path, device, root, 0);
}

sak::PartitionInventory allocateFreeSpaceInventoryFixture() {
    auto inventory = applyReviewInventoryFixture();
    auto& disk = inventory.disks[0];
    auto& target = disk.partitions[0];
    target.offset_bytes = kTestMegabyteBytes;
    disk.size_bytes = 512 * kTestMegabyteBytes;

    sak::PartitionVolumeInfo donorVolume;
    donorVolume.drive_letter = QStringLiteral("D");
    donorVolume.volume_guid = QStringLiteral("donor-device");
    donorVolume.file_system = QStringLiteral("NTFS");
    donorVolume.label = QStringLiteral("Donor");
    donorVolume.total_bytes = 256 * kTestMegabyteBytes;
    donorVolume.free_bytes = 192 * kTestMegabyteBytes;
    donorVolume.health_status = QStringLiteral("Healthy");

    sak::PartitionInfoEx donor;
    donor.disk_number = disk.disk_number;
    donor.partition_number = sak::PartitionNumber{2};
    donor.type_name = QStringLiteral("Basic");
    donor.offset_bytes = target.offset_bytes + target.size_bytes;
    donor.size_bytes = donorVolume.total_bytes;
    donor.volume = donorVolume;
    disk.partitions.append(donor);
    return inventory;
}

sak::PartitionInventory metadataRebuildInventoryFixture(bool dynamicDisk = false) {
    sak::PartitionVolumeInfo volume;
    volume.drive_letter = QStringLiteral("T");
    volume.volume_guid = QStringLiteral("source-device");
    volume.file_system = QStringLiteral("NTFS");
    volume.label = dynamicDisk ? QStringLiteral("DynData") : QStringLiteral("Data");
    volume.total_bytes = 256 * kTestMegabyteBytes;
    volume.free_bytes = 192 * kTestMegabyteBytes;
    volume.health_status = QStringLiteral("Healthy");

    sak::PartitionInfoEx partition;
    partition.disk_number = sak::DiskNumber{0};
    partition.partition_number = sak::PartitionNumber{1};
    partition.type_name = dynamicDisk ? QStringLiteral("Simple Volume") : QStringLiteral("Basic");
    partition.offset_bytes = kTestMegabyteBytes;
    partition.size_bytes = volume.total_bytes;
    partition.volume = volume;

    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.partition_style = dynamicDisk ? QStringLiteral("Dynamic") : QStringLiteral("MBR");
    disk.is_dynamic = dynamicDisk;
    disk.health_status = QStringLiteral("Healthy");
    disk.operational_status = QStringLiteral("Online");
    disk.size_bytes = 1024 * kTestMegabyteBytes;
    disk.unallocated_regions.append(
        {disk.disk_number, kTestMegabyteBytes, disk.size_bytes - kTestMegabyteBytes});
    disk.partitions.append(partition);

    sak::PartitionInventory inventory;
    inventory.layout_hash = dynamicDisk ? QStringLiteral("dynamic-rebuild-layout")
                                        : QStringLiteral("metadata-rebuild-layout");
    inventory.disks.append(disk);
    return inventory;
}

sak::PartitionInventory unallocatedAllocateInventoryFixture() {
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.partition_style = QStringLiteral("MBR");
    disk.health_status = QStringLiteral("Healthy");
    disk.operational_status = QStringLiteral("Online");
    disk.size_bytes = 1024 * kTestMegabyteBytes;

    sak::PartitionVolumeInfo firstVolume;
    firstVolume.drive_letter = QStringLiteral("P");
    firstVolume.volume_guid = QStringLiteral("previous-device");
    firstVolume.file_system = QStringLiteral("NTFS");
    firstVolume.label = QStringLiteral("Previous");
    firstVolume.total_bytes = 256 * kTestMegabyteBytes;
    firstVolume.free_bytes = 192 * kTestMegabyteBytes;
    firstVolume.health_status = QStringLiteral("Healthy");

    sak::PartitionInfoEx first;
    first.disk_number = disk.disk_number;
    first.partition_number = sak::PartitionNumber{1};
    first.type_name = QStringLiteral("Basic");
    first.offset_bytes = kTestMegabyteBytes;
    first.size_bytes = firstVolume.total_bytes;
    first.volume = firstVolume;
    disk.partitions.append(first);

    disk.unallocated_regions.append(
        {disk.disk_number, first.offset_bytes + first.size_bytes, 128 * kTestMegabyteBytes});

    sak::PartitionVolumeInfo secondVolume;
    secondVolume.drive_letter = QStringLiteral("T");
    secondVolume.volume_guid = QStringLiteral("next-device");
    secondVolume.file_system = QStringLiteral("NTFS");
    secondVolume.label = QStringLiteral("Next");
    secondVolume.total_bytes = 256 * kTestMegabyteBytes;
    secondVolume.free_bytes = 192 * kTestMegabyteBytes;
    secondVolume.health_status = QStringLiteral("Healthy");

    sak::PartitionInfoEx second;
    second.disk_number = disk.disk_number;
    second.partition_number = sak::PartitionNumber{2};
    second.type_name = QStringLiteral("Basic");
    second.offset_bytes = disk.unallocated_regions.first().offset_bytes +
                          disk.unallocated_regions.first().size_bytes;
    second.size_bytes = secondVolume.total_bytes;
    second.volume = secondVolume;
    disk.partitions.append(second);

    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("unallocated-allocate-layout");
    inventory.disks.append(disk);
    return inventory;
}

sak::PartitionInfoEx rolePartition(uint32_t number,
                                   const QString& typeName,
                                   const QString& driveLetter,
                                   uint64_t offsetBytes) {
    sak::PartitionVolumeInfo volume;
    volume.drive_letter = driveLetter;
    volume.file_system = QStringLiteral("NTFS");
    volume.total_bytes = 96 * kTestMegabyteBytes;
    volume.free_bytes = 48 * kTestMegabyteBytes;

    sak::PartitionInfoEx partition;
    partition.disk_number = sak::DiskNumber{0};
    partition.partition_number = sak::PartitionNumber{number};
    partition.type_name = typeName;
    partition.offset_bytes = offsetBytes;
    partition.size_bytes = volume.total_bytes;
    partition.volume = volume;
    return partition;
}

sak::PartitionInventory allColorRolesInventoryFixture() {
    sak::PartitionDiskInfo basicDisk;
    basicDisk.disk_number = sak::DiskNumber{0};
    basicDisk.partition_style = QStringLiteral("MBR");
    basicDisk.health_status = QStringLiteral("Healthy");
    basicDisk.operational_status = QStringLiteral("Online");
    basicDisk.size_bytes = 384 * kTestMegabyteBytes;
    basicDisk.partitions.append(
        rolePartition(1, QStringLiteral("Basic"), QStringLiteral("P"), 1 * kTestMegabyteBytes));
    basicDisk.partitions.append(
        rolePartition(2, QStringLiteral("Logical"), QStringLiteral("L"), 128 * kTestMegabyteBytes));
    basicDisk.unallocated_regions.append(
        {sak::DiskNumber{0}, 256 * kTestMegabyteBytes, 64 * kTestMegabyteBytes});

    sak::PartitionDiskInfo dynamicDisk;
    dynamicDisk.disk_number = sak::DiskNumber{1};
    dynamicDisk.partition_style = QStringLiteral("Dynamic");
    dynamicDisk.is_dynamic = true;
    dynamicDisk.health_status = QStringLiteral("Healthy");
    dynamicDisk.operational_status = QStringLiteral("Online");
    dynamicDisk.size_bytes = 640 * kTestMegabyteBytes;
    dynamicDisk.partitions.append(rolePartition(
        1, QStringLiteral("Simple Volume"), QStringLiteral("S"), 1 * kTestMegabyteBytes));
    dynamicDisk.partitions.append(rolePartition(
        2, QStringLiteral("Spanned Volume"), QStringLiteral("N"), 128 * kTestMegabyteBytes));
    dynamicDisk.partitions.append(rolePartition(
        3, QStringLiteral("Striped Volume"), QStringLiteral("T"), 256 * kTestMegabyteBytes));
    dynamicDisk.partitions.append(rolePartition(
        4, QStringLiteral("Mirrored Volume"), QStringLiteral("M"), 384 * kTestMegabyteBytes));
    dynamicDisk.partitions.append(rolePartition(
        5, QStringLiteral("RAID5 Volume"), QStringLiteral("R"), 512 * kTestMegabyteBytes));
    for (auto& partition : dynamicDisk.partitions) {
        partition.disk_number = dynamicDisk.disk_number;
    }

    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("panel-all-color-roles");
    inventory.disks.append(basicDisk);
    inventory.disks.append(dynamicDisk);
    return inventory;
}

void setRawFileSystem(sak::PartitionVolumeInfo* volume,
                      const QString& fileSystem,
                      const QStringList& details = {}) {
    volume->file_system = fileSystem;
    volume->file_system_source = sak::PartitionFileSystemDetector::rawSignatureSource();
    volume->file_system_details = details;
}

void setRawExtVolumeForResize(sak::PartitionInventory* inventory, bool usePartitionReference) {
    auto& partition = inventory->disks[0].partitions[0];
    auto& volume = partition.volume.value();
    setRawFileSystem(&volume, QStringLiteral("ext4"));
    volume.drive_letter.clear();
    volume.total_bytes = usePartitionReference ? partition.size_bytes
                                               : inventory->disks[0].partitions[0].size_bytes;
    volume.free_bytes = inventory->disks[0].partitions[0].size_bytes / 2;
}

void configureRawHfsPanel(sak::PartitionManagerPanel* panel) {
    auto inventory = unallocatedAllocateInventoryFixture();
    setRawFileSystem(&inventory.disks[0].partitions[0].volume.value(),
                     QStringLiteral("HFS+"),
                     {QStringLiteral("HFS wrapper: Yes"),
                      QStringLiteral("Version: 4"),
                      QStringLiteral("Block size: 4096")});
    panel->setTestInventoryForReview(inventory);
}

void verifyRawHfsSidebarControls(sak::PartitionManagerPanel* panel) {
    auto* table = panel->findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();

    auto* inspect = findToolButtonByName(panel, QStringLiteral("Inspect Non-Windows File System"));
    auto* browse = findToolButtonByName(panel, QStringLiteral("Browse Non-Windows File System"));
    auto* check = findToolButtonByName(panel, QStringLiteral("Check Non-Windows File System"));
    auto* resize = findToolButtonByName(panel, QStringLiteral("Resize/Move Partition"));
    auto* nativeCheck = findToolButtonByName(panel, QStringLiteral("Check File System"));
    auto* changeCluster = findToolButtonByName(panel, QStringLiteral("Change Cluster Size"));
    auto* changeLabel = findToolButtonByName(panel, QStringLiteral("Change Label"));
    QVERIFY2(inspect != nullptr && browse != nullptr && check != nullptr, "HFS actions exist");
    QVERIFY2(resize != nullptr && nativeCheck != nullptr, "Native actions exist");
    QVERIFY2(changeCluster != nullptr && changeLabel != nullptr, "Metadata actions exist");
    // Every tooltip here is a DISABLED-reason or a capability claim the operator reads before
    // touching a foreign filesystem, and each is built by .arg(file_system) from a shared
    // template -- so a contains() on the prefix cannot see the wrong filesystem name
    // interpolated, nor the three "Non-Windows filesystem actions" reasons diverging.
    const QString nativeDisabledReason = QStringLiteral(
        "Use the Non-Windows filesystem actions for HFS+; Windows-native file-system action is "
        "disabled.");
    QVERIFY(inspect->isEnabled());
    QCOMPARE(inspect->toolTip(), QStringLiteral("Inspect captured read-only HFS+ metadata"));
    QVERIFY(browse->isEnabled());
    QCOMPARE(browse->toolTip(), QStringLiteral("Browse read-only HFS+ directory entries"));
    QVERIFY(check->isEnabled());
    QVERIFY(check->toolTip().contains(QStringLiteral("fsck_hfs")));
    QVERIFY(!resize->isEnabled());
    QCOMPARE(resize->toolTip(),
             QStringLiteral("S.A.K. cannot resize HFS+ partitions. Windows resizes NTFS and ReFS "
                            "partitions, S.A.K. resizes ext2, ext3 and ext4 with its bundled "
                            "tools, and grows APFS partitions in place."));
    QVERIFY(!nativeCheck->isEnabled());
    QCOMPARE(nativeCheck->toolTip(), nativeDisabledReason);
    QVERIFY(!changeCluster->isEnabled());
    QCOMPARE(changeCluster->toolTip(), nativeDisabledReason);
    QVERIFY(!changeLabel->isEnabled());
    QCOMPARE(changeLabel->toolTip(), nativeDisabledReason);
}

void verifyRawHfsInspectDialog(sak::PartitionManagerPanel* panel) {
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Inspect filesystem dialog should open");
        auto* properties =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionPropertiesTable"));
        QVERIFY2(properties != nullptr, "Inspect filesystem table should exist");
        const QString metadata = propertyTableValue(properties,
                                                    QStringLiteral("Read-only metadata"));
        // The whole read-only metadata block, in order: two contains() probes could not see a
        // third line appearing, a line dropping, or the values pairing with the wrong labels.
        QCOMPARE(metadata, QStringLiteral("HFS wrapper: Yes\nVersion: 4\nBlock size: 4096"));
        QCOMPARE(propertyTableValue(properties, QStringLiteral("File system")),
                 QStringLiteral("HFS+"));
        const QString cut = propertyTableCut(properties);
        QVERIFY2(cut.isEmpty(), qPrintable(cut));
        inspected = true;
        dialog->reject();
    });
    auto* inspect = findToolButtonByName(panel, QStringLiteral("Inspect Non-Windows File System"));
    QVERIFY2(inspect != nullptr, "Inspect Non-Windows File System action should exist");
    pressAction(inspect);
    QVERIFY(inspected);
}

void verifyRawHfsContextMenu(sak::PartitionManagerPanel* panel) {
    auto* segment = panel->findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY2(segment != nullptr, "Disk map should render a partition segment");
    const QStringList actions = contextMenuActionTexts(segment);
    QVERIFY(actions.contains(QStringLiteral("Inspect Non-Windows File System")));
    QVERIFY(actions.contains(QStringLiteral("Browse Non-Windows File System")));
    QVERIFY(actions.contains(QStringLiteral("Check Non-Windows File System")));
    const auto actionStates = contextMenuActionStates(segment);
    // These native actions must be PRESENT and disabled for a raw HFS+ partition. The default is
    // `true` so a MISSING key (the action dropped from the menu entirely) fails: QHash::value()
    // with no default returns a default-constructed false, which would make a removed action pass
    // this `== false` check just like a present-and-disabled one.
    QCOMPARE(actionStates.value(QStringLiteral("Resize/Move Partition"), true), false);
    QCOMPARE(actionStates.value(QStringLiteral("Check File System"), true), false);
    QCOMPARE(actionStates.value(QStringLiteral("Change Cluster Size"), true), false);
    QCOMPARE(actionStates.value(QStringLiteral("Change Label"), true), false);
    // These already expect `true`, so a removed action (default false) would fail them anyway.
    QCOMPARE(actionStates.value(QStringLiteral("Browse Non-Windows File System")), true);
    QCOMPARE(actionStates.value(QStringLiteral("Check Non-Windows File System")), true);
}

void configureRawMetadataPanel(sak::PartitionManagerPanel* panel,
                               const QString& fileSystem,
                               const QStringList& details) {
    auto inventory = applyReviewInventoryFixture();
    setRawFileSystem(&inventory.disks[0].partitions[0].volume.value(), fileSystem, details);
    panel->setTestInventoryForReview(inventory);
    auto* table = panel->findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
}

void verifyMetadataCheckDialog(QToolButton* button, const QString& expectedFinding) {
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Metadata check dialog should open");
        auto* properties =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionPropertiesTable"));
        QVERIFY2(properties != nullptr, "Metadata check table should exist");
        // The dialog shows the verdict the last disk scan computed; it does not re-read the
        // disk, so it must say so rather than present itself as a fresh check.
        QCOMPARE(propertyTableValue(properties, QStringLiteral("Check type")),
                 QStringLiteral("Metadata sanity results from the last disk scan"));
        QCOMPARE(propertyTableValue(properties, QStringLiteral("Re-run")),
                 QStringLiteral(
                     "Refresh Disks re-reads the metadata and recomputes these results"));
        QVERIFY2(dialog->windowTitle().endsWith(QStringLiteral("Metadata (Last Disk Scan)")),
                 qPrintable(dialog->windowTitle()));
        // Fix batch 4 (C): in the words every read-only check uses.
        QCOMPARE(propertyTableValue(properties, QStringLiteral("Result")),
                 QStringLiteral(
                     "No errors found (read-only, in the metadata the last disk scan read)"));
        // The findings cell is the check's ENTIRE verdict list. A contains() on the
        // "Metadata sanity: <FS>" prefix passed regardless of what the sentence went on to
        // say -- including a warning line the "No errors found" result contradicts.
        QCOMPARE(propertyTableValue(properties, QStringLiteral("Findings")), expectedFinding);
        inspected = true;
        dialog->reject();
    });
    pressAction(button);
    QVERIFY(inspected);
}

void verifyXfsPropertiesAndInspect(sak::PartitionManagerPanel* panel) {
    bool propertiesInspected = false;
    const ScopedModalInspection properties_inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Properties dialog should open");
        auto* properties =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionPropertiesTable"));
        QVERIFY2(properties != nullptr, "Properties table should exist");
        const QString metadata = propertyTableValue(properties,
                                                    QStringLiteral("File system metadata"));
        // All three captured probe lines, in order: the geometry values are what the sanity
        // verdict was computed FROM, so a verdict shown without them is unsupported.
        QCOMPARE(metadata,
                 QStringLiteral("Block size: 4096\nData blocks: 32768\nMetadata sanity: XFS "
                                "superblock geometry is internally consistent"));
        // No XFS tool ships, and the dialog says so plainly, with no "Required bundled tools"
        // row (it read "Format and repair remain blocked until the bundled tools have been
        // tested" beside "Required bundled tools: xfs_repair").
        QCOMPARE(propertyTableValue(properties, QStringLiteral("Blocked filesystem actions")),
                 QStringLiteral("XFS format, repair and the deep check (xfs_repair) are not "
                                "available because S.A.K. Utility includes no XFS tools"));
        QVERIFY(propertyTableValue(properties, QStringLiteral("Required bundled tools")).isEmpty());
        propertiesInspected = true;
        dialog->reject();
    });
    auto* propertiesButton = findToolButtonByName(panel, QStringLiteral("Properties"));
    QVERIFY2(propertiesButton != nullptr, "Properties action should exist");
    pressAction(propertiesButton);
    QVERIFY(propertiesInspected);

    bool inspectInspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Inspect filesystem dialog should open");
        auto* properties =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionPropertiesTable"));
        QVERIFY2(properties != nullptr, "Inspect filesystem table should exist");
        const QString metadata = propertyTableValue(properties,
                                                    QStringLiteral("Read-only metadata"));
        // Inspect must show the SAME captured block as Properties above, not a shortened one.
        QCOMPARE(metadata,
                 QStringLiteral("Block size: 4096\nData blocks: 32768\nMetadata sanity: XFS "
                                "superblock geometry is internally consistent"));
        // No XFS tool ships, and the dialog says so plainly, with no "Required bundled tools"
        // row (it read "Format and repair remain blocked until the bundled tools have been
        // tested" beside "Required bundled tools: xfs_repair").
        QCOMPARE(propertyTableValue(properties, QStringLiteral("Blocked filesystem actions")),
                 QStringLiteral("XFS format, repair and the deep check (xfs_repair) are not "
                                "available because S.A.K. Utility includes no XFS tools"));
        QVERIFY(propertyTableValue(properties, QStringLiteral("Required bundled tools")).isEmpty());
        inspectInspected = true;
        dialog->reject();
    });
    auto* inspectButton = findToolButtonByName(panel,
                                               QStringLiteral("Inspect Non-Windows File System"));
    QVERIFY2(inspectButton != nullptr, "Inspect Non-Windows File System action should exist");
    pressAction(inspectButton);
    QVERIFY(inspectInspected);
}

void configureRawWritePanel(sak::PartitionManagerPanel* panel, const QString& fileSystem) {
    auto inventory = applyReviewInventoryFixture();
    setRawFileSystem(&inventory.disks[0].partitions[0].volume.value(), fileSystem);
    panel->setTestInventoryForReview(inventory);
    auto* table = panel->findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
}

// The queued line is "<operation display name> - <target summary>", and a blocked operation
// appends " - BLOCKED: <reasons>" (partition_manager_panel.cpp refreshPendingOperations). Compare
// the WHOLE line: a contains() on the name half could not see the operation queued against the
// wrong disk/partition, nor a BLOCKED suffix appended to an operation the caller expects to run.
void verifySingleQueuedOperation(sak::PartitionManagerPanel* panel, const QString& text) {
    auto* queue = panel->findChild<QListWidget*>();
    QVERIFY2(queue != nullptr, "Pending operation queue should exist");
    QCOMPARE(queue->count(), 1);
    QCOMPARE(queue->item(0)->text(), text);
    // The count is the status bar's primary, not a label over the queue (owner, 2026-11-19).
    const sak::PanelChrome* chrome = sak::PanelChrome::find(panel);
    QVERIFY(chrome != nullptr);
    QCOMPARE(chrome->primary(), QStringLiteral("1 Operation Pending"));
}

void queueExtFormatAndVerify() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("ext4"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Format dialog should open");
        auto* fileSystem = findAccessibleWidget<QComboBox>(dialog, QStringLiteral("File system"));
        QVERIFY(fileSystem != nullptr);
        QCOMPARE(fileSystem->currentText(), QStringLiteral("ext4"));
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm ext filesystem format"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* format = findToolButtonByName(&panel, QStringLiteral("Format Partition"));
    QVERIFY2(format != nullptr, "Format action should exist");
    pressAction(format);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Format Partition - Disk 0 Partition 1"));
}

void queueLinuxSwapFormatAndVerify() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("Linux swap"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Format dialog should open");
        auto* fileSystem = findAccessibleWidget<QComboBox>(dialog, QStringLiteral("File system"));
        QVERIFY(fileSystem != nullptr);
        QCOMPARE(fileSystem->currentText(), QStringLiteral("Linux swap"));
        auto* pageSize = findAccessibleWidget<QComboBox>(dialog,
                                                         QStringLiteral("Linux swap page size"));
        QVERIFY(pageSize != nullptr);
        QCOMPARE(pageSize->currentText(), QStringLiteral("4096"));
        auto* confirm =
            findAccessibleWidget<QCheckBox>(dialog, QStringLiteral("Confirm Linux swap format"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* format = findToolButtonByName(&panel, QStringLiteral("Format Partition"));
    QVERIFY2(format != nullptr, "Format action should exist");
    pressAction(format);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Format Partition - Disk 0 Partition 1"));
}

void queueApfsFormatAndVerify() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("APFS"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Format dialog should open");
        auto* fileSystem = findAccessibleWidget<QComboBox>(dialog, QStringLiteral("File system"));
        QVERIFY(fileSystem != nullptr);
        QCOMPARE(fileSystem->currentText(), QStringLiteral("APFS"));
        // The fixture's volume has no label, and an APFS volume needs a name (Add to Queue
        // refuses one without: the writer would at Apply).
        auto* label = findAccessibleWidget<QLineEdit>(dialog, QStringLiteral("Volume label"));
        QVERIFY(label != nullptr);
        label->setText(QStringLiteral("SAKAPFS"));
        auto* confirm = findAccessibleWidget<QCheckBox>(dialog,
                                                        QStringLiteral("Confirm APFS format"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* format = findToolButtonByName(&panel, QStringLiteral("Format Partition"));
    QVERIFY2(format != nullptr, "Format action should exist");
    pressAction(format);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Format Partition - Disk 0 Partition 1"));
}

void queueExtRepairAndVerify() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("ext4"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Non-Windows check dialog should open");
        auto* mode = findAccessibleWidget<QComboBox>(
            dialog, QStringLiteral("Non-Windows filesystem check mode"));
        QVERIFY(mode != nullptr);
        const int repairIndex =
            mode->findData(sak::PartitionFileSystemToolRunner::repairOperation());
        QVERIFY(repairIndex >= 0);
        mode->setCurrentIndex(repairIndex);
        auto* targetPath = findAccessibleWidget<QLineEdit>(
            dialog, QStringLiteral("Non-Windows filesystem target path"));
        QVERIFY(targetPath != nullptr);
        QVERIFY(targetPath->isReadOnly());
        // The read-only field's tooltip is the reason it cannot be typed into: the target is
        // taken from the selection, never from operator input. The other branch of that same
        // ternary ("Run read-only check for %1.") also mentions no such phrase, so pin it whole.
        QCOMPARE(targetPath->toolTip(),
                 QStringLiteral("Queued repair uses the selected raw partition target."));
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm ext filesystem repair"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check Non-Windows File System"));
    QVERIFY2(check != nullptr, "Non-Windows check action should exist");
    pressAction(check);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Check File System - Disk 0 Partition 1"));
}

void queueHfsRepairAndVerify() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("HFS+"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Non-Windows check dialog should open");
        auto* mode = findAccessibleWidget<QComboBox>(
            dialog, QStringLiteral("Non-Windows filesystem check mode"));
        QVERIFY(mode != nullptr);
        // The mode list is the CLOSED set of things this dialog can do to an HFS+ volume, and
        // each entry's data value is what actually selects the operation. findText() >= 0
        // proved only presence: a fourth destructive mode, or a read-only entry carrying the
        // REPAIR operation payload, was invisible.
        QCOMPARE(mode->count(), 3);
        QCOMPARE(mode->itemText(0), QStringLiteral("Original HFS+ catalog check now"));
        QCOMPARE(mode->itemText(1), QStringLiteral("Read-only check now"));
        QCOMPARE(mode->itemData(1).toString(),
                 sak::PartitionFileSystemToolRunner::readOnlyCheckOperation());
        QCOMPARE(mode->itemText(2), QStringLiteral("Queue HFS+ repair"));
        QCOMPARE(mode->itemData(2).toString(),
                 sak::PartitionFileSystemToolRunner::repairOperation());
        const int repairIndex =
            mode->findData(sak::PartitionFileSystemToolRunner::repairOperation());
        QVERIFY(repairIndex >= 0);
        mode->setCurrentIndex(repairIndex);
        auto* targetPath = findAccessibleWidget<QLineEdit>(
            dialog, QStringLiteral("Non-Windows filesystem target path"));
        QVERIFY(targetPath != nullptr);
        QVERIFY(targetPath->isReadOnly());
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm HFS+ filesystem repair"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check Non-Windows File System"));
    QVERIFY2(check != nullptr, "Non-Windows check action should exist");
    pressAction(check);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Check File System - Disk 0 Partition 1"));
}

/// What the disk scan reads from a container S.A.K.'s writer really formatted (256 MiB, the size
/// the VM proof used), so the APFS repair gate is tested against the writer's own output, not a
/// fixed text: the fixed layout it used to look for was one the writer no longer produced.
/// The scan details of a container the app's writer formatted, @p container_bytes long, read by
/// the production detector. The generated repair handles up to 128 MiB (one space-manager chunk);
/// 64 MiB is inside that, 256 MiB (the VM's partition) is not.
constexpr uint64_t kRepairableApfsBytes = 64ULL * 1024ULL * 1024ULL;
constexpr uint64_t kLargeApfsBytes = 256ULL * 1024ULL * 1024ULL;

QStringList formattedApfsScanDetails(uint64_t container_bytes = kLargeApfsBytes) {
    QTemporaryDir dir;
    if (!dir.isValid()) {
        return {};
    }
    const uint64_t kContainerBytes = container_bytes;
    const QString image = QDir(dir.path()).filePath(QStringLiteral("generated-apfs.img"));
    // What the app's Format to APFS asks of the writer (its evidence ID), on an image file.
    sak::PartitionApfsWriteOptions options;
    options.writable = true;
    options.evidence_id = QStringLiteral("ui.apfs-generated-raw-format");
    const auto build = sak::PartitionApfsWriter::buildImageOnlyFormatImage(
        {.image_path = image,
         .target_container_bytes = kContainerBytes,
         .block_size_bytes = 4096,
         .volume_name = QStringLiteral("APFSPROOF"),
         .options = options});
    if (!build.ok) {
        return {QStringLiteral("format failed: ") + build.blockers.join(QStringLiteral("; "))};
    }
    QFile file(image);
    if (!file.open(QIODevice::ReadOnly)) {
        return {QStringLiteral("cannot open the image")};
    }
    const auto detection =
        sak::PartitionFileSystemDetector::detectFromDevice(&file, 0, kContainerBytes);
    if (!detection) {
        return {QStringLiteral("no file system detected")};
    }
    QStringList details = detection->details;
    details.prepend(
        QStringLiteral("Metadata sanity: APFS container block geometry is internally consistent"));
    return details;
}

void queueGeneratedApfsRepairAndVerify() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    setRawFileSystem(&inventory.disks[0].partitions[0].volume.value(),
                     QStringLiteral("APFS"),
                     formattedApfsScanDetails(kRepairableApfsBytes));
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Non-Windows check dialog should open");
        auto* mode = findAccessibleWidget<QComboBox>(
            dialog, QStringLiteral("Non-Windows filesystem check mode"));
        QVERIFY(mode != nullptr);
        // APFS offers exactly the read-only check and the generated repair -- no catalog-check
        // entry (that is HFS+ only). Pinning count + text + data payload is what shows the
        // read-only entry is not silently wired to the repair operation.
        QCOMPARE(mode->count(), 2);
        QCOMPARE(mode->itemText(0), QStringLiteral("Read-only check now"));
        QCOMPARE(mode->itemData(0).toString(),
                 sak::PartitionFileSystemToolRunner::readOnlyCheckOperation());
        QCOMPARE(mode->itemText(1), QStringLiteral("Queue generated APFS repair"));
        QCOMPARE(mode->itemData(1).toString(),
                 sak::PartitionFileSystemToolRunner::repairOperation());
        const int repairIndex =
            mode->findData(sak::PartitionFileSystemToolRunner::repairOperation());
        QVERIFY(repairIndex >= 0);
        mode->setCurrentIndex(repairIndex);
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm APFS filesystem repair"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check Non-Windows File System"));
    QVERIFY2(check != nullptr, "Non-Windows check action should exist");
    pressAction(check);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Check File System - Disk 0 Partition 1"));
}

/// Opens Check Non-Windows File System on Disk 0 partition 1 scanned as APFS with @p details,
/// and returns the title of the dialog that opened and its "Repair" row (empty when it has none).
/// Fails the test if the repair-mode dialog opened instead.
QPair<QString, QString> apfsCheckDialogTitleAndRepairRow(const QStringList& details) {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    setRawFileSystem(&inventory.disks[0].partitions[0].volume.value(),
                     QStringLiteral("APFS"),
                     details);
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    if (table == nullptr) {
        return {};
    }
    table->selectRow(1);
    QString title;
    QString repair_row;
    bool repair_mode_offered = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        title = dialog->windowTitle();
        repair_mode_offered = findAccessibleWidget<QComboBox>(
                                  dialog, QStringLiteral("Non-Windows filesystem check mode")) !=
                              nullptr;
        if (auto* properties =
                dialog->findChild<QTableWidget*>(QStringLiteral("partitionPropertiesTable"))) {
            repair_row = propertyTableValue(properties, QStringLiteral("Repair"));
        }
        dialog->reject();
    });
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check Non-Windows File System"));
    if (check == nullptr) {
        return {};
    }
    pressAction(check);
    return {repair_mode_offered ? QStringLiteral("(repair mode offered)") : title, repair_row};
}

// A container another program formatted gets no repair: the Check opens the read-only metadata
// dialog, as it did for every container before 2026-11-11, and says why in plain words.
void foreignApfsOffersOnlyTheMetadataCheck() {
    QStringList details = formattedApfsScanDetails(kRepairableApfsBytes);
    const QString sak_line = QStringLiteral("APFS volume formatted by: %1")
                                 .arg(sak::PartitionApfsWriter::sakFormatterName());
    QVERIFY2(details.contains(sak_line), qPrintable(details.join(QStringLiteral(" | "))));
    details.replaceInStrings(sak_line,
                             QStringLiteral("APFS volume formatted by: newfs_apfs (2142.1.1)"));
    const auto [title, repair_row] = apfsCheckDialogTitleAndRepairRow(details);
    QCOMPARE(title, QStringLiteral("APFS Metadata (Last Disk Scan)"));
    QCOMPARE(repair_row,
             QStringLiteral("S.A.K. can repair only APFS containers it formatted itself, up to "
                            "128.0 MB. This container was formatted by something else (a Mac, "
                            "for example), so only the read-only metadata check is offered."));
}

// A container the app formatted but larger than the writer's repair handles (one space-manager
// chunk, 128 MiB) gets no repair either: offering it made Apply fail with "APFS writer helper
// failed with exit code 1" on the VM (2026-11-11, a 256 MiB container). The window says why.
void largeGeneratedApfsSaysWhyNoRepair() {
    const QStringList details = formattedApfsScanDetails(kLargeApfsBytes);
    QVERIFY2(details.contains(QStringLiteral("APFS volume formatted by: %1")
                                  .arg(sak::PartitionApfsWriter::sakFormatterName())),
             qPrintable(details.join(QStringLiteral(" | "))));
    QVERIFY(
        !sak::PartitionApfsWriter::repairGeometryBlocker(4096, kLargeApfsBytes / 4096).isEmpty());
    QVERIFY(sak::PartitionApfsWriter::repairGeometryBlocker(4096, kRepairableApfsBytes / 4096)
                .isEmpty());
    const auto [title, repair_row] = apfsCheckDialogTitleAndRepairRow(details);
    QCOMPARE(title, QStringLiteral("APFS Metadata (Last Disk Scan)"));
    QCOMPARE(repair_row,
             QStringLiteral("S.A.K. can repair only APFS containers it formatted itself, up to "
                            "128.0 MB. This container is 256.0 MB, so only the read-only metadata "
                            "check is offered."));
}

sak::PartitionInventory generatedApfsInventoryFixture() {
    auto inventory = applyReviewInventoryFixture();
    setRawFileSystem(&inventory.disks[0].partitions[0].volume.value(),
                     QStringLiteral("APFS"),
                     formattedApfsScanDetails());
    return inventory;
}

void verifyApfsContainerModeItems(QComboBox* mode) {
    // Volume-label rename moved to the unified "Change Label" action, so the container
    // dialog now offers only snapshot and resize modes.
    QVERIFY(!comboHasItem(mode, QStringLiteral("Change volume label")));
    QCOMPARE(mode->currentText(), QStringLiteral("Create snapshot"));
    // The exact ordered set. Four presence probes plus one absence probe still allowed a FIFTH
    // container mode to appear, and could not see the four reordered -- which matters because
    // index 0 is the default the dialog opens on (asserted above).
    QCOMPARE(mode->count(), 4);
    QCOMPARE(comboItemsText(mode),
             QStringLiteral("Create snapshot|Delete snapshot|Revert to snapshot|Resize container "
                            "to fill partition"));
}

void queueApfsVolumeLabelChangeAndVerify() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(generatedApfsInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();

    // A generated APFS volume renames through the unified Change Label verb (no Windows
    // drive letter required); it routes to the certified COW volume-label commit.
    auto* changeLabel = findToolButtonByName(&panel, QStringLiteral("Change Label"));
    QVERIFY2(changeLabel != nullptr, "Change Label action should exist");
    QVERIFY2(changeLabel->isEnabled(), "Change Label should enable for a generated APFS volume");

    bool handled = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Change Label input dialog should open");
        dialog->setTextValue(QStringLiteral("Renamed"));
        handled = true;
        dialog->accept();
    });
    pressAction(changeLabel);
    QVERIFY(handled);
    verifySingleQueuedOperation(&panel,
                                QStringLiteral("APFS Change Volume Label - Disk 0 Partition 1"));
    const auto operations = panel.testQueuedOperationsForReview();
    QCOMPARE(operations.size(), 1);
    QVERIFY(
        operations.first().payload.value(QStringLiteral("apfs_cow_mutation_certified")).toBool());
    QVERIFY(
        !operations.first().payload.contains(QStringLiteral("apfs_generated_layout_confirmed")));
}

// Drives the APFS Container action dialog into snapshot-create mode (checking
// the resize/name-field visibility toggles on the way) and verifies the queued
// operation. The former per-file APFS/HFS mutation dialogs moved to the File
// Management explorer; their coverage lives in the explorer bridge suites.
void queueApfsContainerSnapshotAndVerify() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(generatedApfsInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();

    auto* button = findToolButtonByName(&panel, QStringLiteral("APFS Container"));
    QVERIFY2(button != nullptr, "APFS Container action should exist");
    QVERIFY(button->isEnabled());
    // Two different tooltips in production contain this fragment -- the enabled invitation and
    // the longer "snapshot or resize" static label -- so the fragment could not tell an enabled
    // action from a disabled one carrying a leftover reason string.
    QCOMPARE(button->toolTip(), QStringLiteral("Queue an APFS container action."));

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "APFS container dialog should open");
        auto* mode = findAccessibleWidget<QComboBox>(dialog,
                                                     QStringLiteral("APFS container action mode"));
        QVERIFY(mode != nullptr);
        verifyApfsContainerModeItems(mode);
        auto* name = findAccessibleWidget<QLineEdit>(dialog,
                                                     QStringLiteral("APFS container action name"));
        QVERIFY(name != nullptr);
        // Resize hides the name field; snapshot/label require it.
        mode->setCurrentText(QStringLiteral("Resize container to fill partition"));
        QVERIFY(!name->isVisible());
        mode->setCurrentText(QStringLiteral("Create snapshot"));
        QVERIFY(name->isVisible());
        name->setText(QStringLiteral("panel-snap"));
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm APFS container action"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    pressAction(button);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel,
                                QStringLiteral("APFS Snapshot Create - Disk 0 Partition 1"));
    const auto operations = panel.testQueuedOperationsForReview();
    QCOMPARE(operations.size(), 1);
    QVERIFY(
        operations.first().payload.value(QStringLiteral("apfs_cow_mutation_certified")).toBool());
    QVERIFY(
        !operations.first().payload.contains(QStringLiteral("apfs_generated_layout_confirmed")));
}

void queueExtResizeAndVerify(bool grow) {
    sak::PartitionManagerPanel panel;
    auto inventory = unallocatedAllocateInventoryFixture();
    setRawExtVolumeForResize(&inventory, grow);
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Resize dialog should open");
        auto* size = findAccessibleWidget<QSpinBox>(dialog,
                                                    QStringLiteral("Target partition size"));
        QVERIFY(size != nullptr);
        size->setValue(size->value() + (grow ? 64 : -64));
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm ext filesystem resize"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });
    auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
    QVERIFY2(resize != nullptr, "Resize action should exist");
    pressAction(resize);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Resize Partition - Disk 0 Partition 1"));
}

void queueUnallocatedAllocateAndVerifyResize() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    selectFirstUnallocatedRow(table);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Allocate Free Space To dialog should open");
        QCOMPARE(dialog->accessibleName(), QStringLiteral("Allocate Free Space To"));
        auto* target = findAccessibleWidget<QComboBox>(
            dialog, QStringLiteral("Allocate free space target partition"));
        QVERIFY(target != nullptr);
        // Which partitions are offered, and in which order, decides what index 0 (the default
        // this test then accepts) actually resizes. currentIndex()==0 alone said nothing about
        // that: an empty or reordered list satisfies it while allocating the free space to a
        // different partition than the operator expects.
        QCOMPARE(target->count(), 2);
        QCOMPARE(target->itemText(0), QStringLiteral("Extend Partition 1 (P:)"));
        QCOMPARE(target->itemText(1), QStringLiteral("Move/extend Partition 2 (T:)"));
        QCOMPARE(target->currentIndex(), 0);
        inspected = true;
        dialog->accept();
    });
    auto* button = findToolButtonByName(&panel, QStringLiteral("Allocate Free Space"));
    QVERIFY2(button != nullptr, "Allocate Free Space action should exist");
    pressAction(button);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Resize Partition - Disk 0 Partition 1"));
}

void queueUnallocatedAllocateAndVerifyMove() {
    QTemporaryDir backupRoot;
    QVERIFY(backupRoot.isValid());
    sak::setPartitionStorageDeviceFixturesForTest(
        {{QDir::fromNativeSeparators(backupRoot.path()), QStringLiteral("backup-device")}});
    const auto reset = qScopeGuard([]() { sak::setPartitionStorageDeviceFixturesForTest({}); });
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    selectFirstUnallocatedRow(table);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Allocate Free Space To dialog should open");
        QCOMPARE(dialog->accessibleName(), QStringLiteral("Allocate Free Space To"));
        auto* target = findAccessibleWidget<QComboBox>(
            dialog, QStringLiteral("Allocate free space target partition"));
        QVERIFY(target != nullptr);
        target->setCurrentIndex(1);
        auto* backup = findAccessibleWidget<QLineEdit>(
            dialog, QStringLiteral("Allocate free space to backup directory"));
        QVERIFY(backup != nullptr);
        backup->setText(backupRoot.path());
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm allocate free space to backup and restore"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        clickEnabledDialogAccept(dialog);
    });
    auto* button = findToolButtonByName(&panel, QStringLiteral("Allocate Free Space"));
    QVERIFY2(button != nullptr, "Allocate Free Space action should exist");
    pressAction(button);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Move Partition - Disk 0 Partition 2"));
}

struct ExpectedMetadataAction {
    QString button;
    QString dialog_name;
    QString backup_accessible_name;
    QString confirm_accessible_name;
    QString queued_text;
    QString tooltip;
    bool dynamic_disk{false};
    int selected_row{1};
};

QVector<ExpectedMetadataAction> expectedMetadataActions() {
    return {{QStringLiteral("Convert Primary/Logical"),
             QStringLiteral("Convert Primary/Logical"),
             QStringLiteral("Primary logical backup directory"),
             QStringLiteral("Confirm primary logical backup and restore"),
             QStringLiteral("Convert Primary/Logical - Disk 0 Partition 1"),
             QStringLiteral("Back up, rebuild MBR primary/logical layout, restore, and verify")},
            {QStringLiteral("Reformat for New Serial Number"),
             QStringLiteral("Reformat for New Serial Number"),
             QStringLiteral("Volume serial backup directory"),
             QStringLiteral("Confirm volume serial backup and restore"),
             QStringLiteral("Reformat for New Volume Serial - Disk 0 Partition 1"),
             QStringLiteral("Back up, reformat to regenerate volume serial, restore, and verify")},
            {QStringLiteral("Convert Dynamic Disk to Basic"),
             QStringLiteral("Convert Dynamic Disk to Basic"),
             QStringLiteral("Dynamic to basic backup directory"),
             QStringLiteral("Confirm dynamic to basic backup and restore"),
             QStringLiteral("Convert Dynamic Disk to Basic - Disk 0"),
             QStringLiteral("Back up dynamic volume, convert disk to basic, restore, and verify"),
             true,
             0}};
}

void queueMetadataActionAndVerify(const ExpectedMetadataAction& action,
                                  const QString& backupDirectory) {
    sak::setPartitionStorageDeviceFixturesForTest(
        {{QDir::fromNativeSeparators(backupDirectory), QStringLiteral("backup-device")}});
    const auto reset = qScopeGuard([]() { sak::setPartitionStorageDeviceFixturesForTest({}); });
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(metadataRebuildInventoryFixture(action.dynamic_disk));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(action.selected_row);
    auto* button = findToolButtonByName(&panel, action.button);
    QVERIFY2(button != nullptr, qPrintable(action.button));
    QVERIFY(button->isEnabled());
    // The tooltip is the operator's one-line summary of what the action DOES (back up, mutate,
    // restore, verify). "does not say blocked" was satisfied by an empty tooltip, or by one
    // copied from a different action -- either of which misdescribes a destructive rebuild.
    QCOMPARE(button->toolTip(), action.tooltip);

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Operation dialog should open");
        QCOMPARE(dialog->accessibleName(), action.dialog_name);
        auto* backup = findAccessibleWidget<QLineEdit>(dialog, action.backup_accessible_name);
        QVERIFY2(backup != nullptr, qPrintable(action.backup_accessible_name));
        backup->setText(backupDirectory);
        auto* confirm = findAccessibleWidget<QCheckBox>(dialog, action.confirm_accessible_name);
        QVERIFY2(confirm != nullptr, qPrintable(action.confirm_accessible_name));
        confirm->setChecked(true);
        inspected = true;
        clickEnabledDialogAccept(dialog);
    });
    pressAction(button);
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, action.queued_text);
}

}  // namespace

void PartitionManagerPanelTests::init() {
    m_modal_watchdog.stop();
    m_modal_watchdog.disconnect(this);
    m_modal_watchdog.setSingleShot(false);
    // Only what has stayed open from one tick to the next is unanswered. A dialog a test's driver
    // answers in milliseconds can be open at the moment a tick lands, and on a loaded machine it
    // is.
    QObject::connect(
        &m_modal_watchdog, &QTimer::timeout, this, [seen = QPointer<QWidget>()]() mutable {
            QWidget* open = QApplication::activePopupWidget();
            if (open == nullptr) {
                open = QApplication::activeModalWidget();
            }
            if (open != nullptr && open == seen) {
                failAndCloseUnexpectedInteraction("Unattended interaction deadline exceeded");
            }
            seen = open;
        });
    m_modal_watchdog.start(kModalWatchdogMs);
}

void PartitionManagerPanelTests::cleanup() {
    m_modal_watchdog.stop();
    failAndCloseUnexpectedInteraction("Test left an interaction open");
    flushDeferredDeletes();
}

void PartitionManagerPanelTests::modalCallbackGuardRejectsOnEarlyReturn() {
    QDialog dialog;
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    QTimer::singleShot(0, &dialog, [&dialog]() {
        const auto reject_on_return = rejectDialogOnReturn(&dialog);
        return;
    });
    QCOMPARE(dialog.exec(), QDialog::Rejected);
    QCOMPARE(rejected.count(), 1);
    QVERIFY(!dialog.isVisible());
}

void PartitionManagerPanelTests::modalInspectionCancelsWhenActionDoesNotOpen() {
    bool invoked = false;
    {
        const ScopedModalInspection inspection([&invoked]() { invoked = true; });
    }
    QApplication::processEvents();
    QVERIFY2(!invoked, "A refused action must not leave a callback capturing expired locals");
}

void PartitionManagerPanelTests::createImageAlwaysRequestsFullVerification_data() {
    QTest::addColumn<int>("source_row");
    QTest::addColumn<bool>("offline_source");
    QTest::addColumn<bool>("guid_source");
    QTest::addColumn<QString>("expected_source");
    QTest::addColumn<QString>("expected_offset");
    const QString physical = QStringLiteral("\\\\.\\PhysicalDrive0");
    const auto inventory = modalTargetBindingInventoryFixture();
    const QString second_offset = QString::number(inventory.disks[0].partitions[1].offset_bytes);
    QTest::newRow("online-disk") << 0 << false << false << physical << QStringLiteral("0");
    QTest::newRow("online-partition")
        << 1 << false << false << QStringLiteral("\\\\.\\T:") << QStringLiteral("0");
    QTest::newRow("offline-disk") << 0 << true << false << physical << QStringLiteral("0");
    QTest::newRow("offline-partition") << 2 << true << false << physical << second_offset;
    QTest::newRow("volume-guid-no-letter")
        << 1 << false << true
        << QStringLiteral("\\\\.\\Volume{11111111-2222-3333-4444-555555555555}")
        << QStringLiteral("0");
}

void PartitionManagerPanelTests::createImageAlwaysRequestsFullVerification() {
    QFETCH(int, source_row);
    QFETCH(bool, offline_source);
    QFETCH(bool, guid_source);
    QFETCH(QString, expected_source);
    QFETCH(QString, expected_offset);
    QTemporaryDir destination;
    QVERIFY(destination.isValid());
    const bool native_dialogs_disabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore_dialog_policy = qScopeGuard([native_dialogs_disabled]() {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, native_dialogs_disabled);
    });
    sak::PartitionManagerPanel panel;
    auto inventory = modalTargetBindingInventoryFixture();
    inventory.disks[0].is_offline = offline_source;
    if (guid_source) {
        auto& volume = *inventory.disks[0].partitions[0].volume;
        volume.drive_letter.clear();
        volume.volume_guid =
            QStringLiteral("\\\\?\\Volume{11111111-2222-3333-4444-555555555555}\\");
    }
    moveFixtureVolumesOffDrive(inventory, destination.path());
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(source_row);
    const QString image_path = destination.filePath(QStringLiteral("verified.img"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Create Image must open its destination dialog");
        dialog->setDirectory(destination.path());
        dialog->selectFile(QStringLiteral("verified.img"));
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        QVERIFY(buttons != nullptr);
        auto* save = buttons->button(QDialogButtonBox::Save);
        QVERIFY(save != nullptr && save->isEnabled());
        inspected = true;
        save->click();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onCreateImage", Qt::DirectConnection));
    QVERIFY(inspected);
    const auto operations = panel.testQueuedOperationsForReview();
    QCOMPARE(operations.size(), 1);
    QCOMPARE(operations.first().type, sak::PartitionOperationType::CreateImage);
    QCOMPARE(operations.first().payload.value(QStringLiteral("verify_mode")).toString(),
             QStringLiteral("Full"));
    QCOMPARE(operations.first().payload.value(QStringLiteral("source_capture_mode")).toString(),
             offline_source ? QStringLiteral("OfflineDisk") : QStringLiteral("LockedVolumes"));
    QCOMPARE(operations.first().payload.value(QStringLiteral("source_path")).toString(),
             expected_source);
    QCOMPARE(operations.first().payload.value(QStringLiteral("source_offset_bytes")).toString(),
             expected_offset);
    QCOMPARE(QDir::fromNativeSeparators(
                 operations.first().payload.value(QStringLiteral("target_path")).toString()),
             image_path);
    QVERIFY2(!QFileInfo::exists(image_path), "Queuing must not write the image");
}

void PartitionManagerPanelTests::createImageRefusesUnknownOfflineState() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(modalTargetBindingInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    QSignalSpy statuses(&panel, &sak::PartitionManagerPanel::statusMessage);
    bool dialog_opened = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        dialog_opened = dialog != nullptr;
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onCreateImage", Qt::DirectConnection));
    QVERIFY(!dialog_opened);
    QVERIFY(panel.testQueuedOperationsForReview().isEmpty());
    QCOMPARE(statuses.count(), 1);
    QCOMPARE(statuses[0][0].toString(),
             QStringLiteral("Source disk online/offline state is unknown. Refresh inventory "
                            "before creating an image."));
}

void PartitionManagerPanelTests::scanButtonIsStatefulAndInventorySummaryUsesStatusBar() {
    sak::PartitionManagerPanel panel;

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition Manager table should exist");
    QCOMPARE(table->rowCount(), 0);

    auto* scan = findToolButtonByName(&panel, QStringLiteral("Scan Disks"));
    QVERIFY2(scan != nullptr, "Initial inventory button should be Scan Disks");
    QCOMPARE(scan->toolTip(), QStringLiteral("Scan disk inventory"));
    QVERIFY(panel.findChild<QLabel*>(QStringLiteral("Partition manager summary")) == nullptr);

    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTest::qWait(50);
    QCOMPARE(table->rowCount(), 0);

    QSignalSpy statusSpy(&panel, &sak::PartitionManagerPanel::statusMessage);
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    // Exactly one status message: !isEmpty() tolerated a burst of intermediate messages, and
    // takeLast() then hid all but the final one -- so a spurious earlier status (or a duplicate
    // inventory summary) was invisible.
    QCOMPARE(statusSpy.count(), 1);
    const auto lastStatus = statusSpy.takeLast();
    QCOMPARE(lastStatus.at(0).toString(), QStringLiteral("1 disk, layout panel-appl"));
    QCOMPARE(lastStatus.at(1).toInt(), 0);

    auto* refresh = findToolButtonByName(&panel, QStringLiteral("Refresh Disks"));
    QVERIFY2(refresh != nullptr, "Inventory button should change to Refresh Disks after scan");
    QCOMPARE(refresh->toolTip(), QStringLiteral("Refresh disk inventory"));
}

// EFI, recovery and Linux partitions read "0 B" used and "0 B" free: Windows gives no size for a
// volume it does not mount, which is not known, never none (screen check, 2027-01-01).
void PartitionManagerPanelTests::aVolumeWindowsCannotReadHasNoKnownSpace() {
    sak::PartitionInventory inventory = applyReviewInventoryFixture();
    sak::PartitionInfoEx unread = inventory.disks.first().partitions.first();
    unread.partition_number = sak::PartitionNumber{2};
    unread.volume->drive_letter.clear();
    unread.volume->total_bytes = 0;
    unread.volume->free_bytes = 0;
    sak::PartitionInfoEx bare = unread;
    bare.partition_number = sak::PartitionNumber{3};
    bare.volume.reset();
    inventory.disks.first().partitions.append(unread);
    inventory.disks.first().partitions.append(bare);
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(inventory);

    const auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    int used = -1;
    int unused = -1;
    for (int column = 0; column < table->columnCount(); ++column) {
        const QString title = table->horizontalHeaderItem(column)->text();
        used = title == QStringLiteral("Used Space") ? column : used;
        unused = title == QStringLiteral("Free Space") ? column : unused;
    }
    QVERIFY(used >= 0 && unused >= 0);
    QStringList spaces;
    for (int row = 0; row < table->rowCount(); ++row) {
        const QVariantMap data = table->item(row, 0)->data(Qt::UserRole).toMap();
        if (data.value(QStringLiteral("kind")).toString() == QStringLiteral("partition")) {
            spaces << table->item(row, used)->text() + QLatin1Char('|') +
                          table->item(row, unused)->text();
        }
    }
    QCOMPARE(spaces.size(), 3);
    QVERIFY2(!spaces.at(0).contains(QStringLiteral("Not known")), qPrintable(spaces.at(0)));
    QCOMPARE(spaces.at(1), QStringLiteral("Not known|Not known"));
    QCOMPARE(spaces.at(2), QStringLiteral("Not known|Not known"));
}

void PartitionManagerPanelTests::partitionTableUsesAomeiListChrome() {
    sak::PartitionManagerPanel panel;

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition Manager table should exist");
    QVERIFY(!table->verticalHeader()->isVisible());
    QVERIFY(!table->showGrid());
    QVERIFY(!table->isCornerButtonEnabled());
    QCOMPARE(table->contextMenuPolicy(), Qt::CustomContextMenu);
    QCOMPARE(table->frameShape(), QFrame::NoFrame);
    QCOMPARE(table->lineWidth(), 0);
    QCOMPARE(table->midLineWidth(), 0);
    // Re-homed off the delegate's internal objectName (a pure test handle -- no QSS selector
    // references "partitionDiskSeparatorDelegate", so a rename would break this test while the
    // user sees the identical table) onto the delegate's actual visible contract: it paints a
    // 1px QPalette::Mid separator line along the bottom edge of a "disk" row and nothing on a
    // non-disk row. Drive the installed delegate's paint() over a synthetic one-column model
    // (column 0 == ColPartition) with a controlled palette whose Mid role is a distinctive red,
    // then sample the bottom-edge pixel. This survives a delegate rename and additionally pins
    // the kind-gating (disk vs partition) that the objectName check never verified.
    auto* delegate = table->itemDelegate();
    QVERIFY(delegate != nullptr);

    QTableWidget rows;
    rows.setColumnCount(1);
    rows.setRowCount(2);
    auto* diskItem = new QTableWidgetItem();
    diskItem->setData(Qt::UserRole, QVariantMap{{QStringLiteral("kind"), QStringLiteral("disk")}});
    rows.setItem(0, 0, diskItem);
    auto* partitionItem = new QTableWidgetItem();
    partitionItem->setData(Qt::UserRole,
                           QVariantMap{{QStringLiteral("kind"), QStringLiteral("partition")}});
    rows.setItem(1, 0, partitionItem);

    const QColor separatorColor(255, 0, 0);
    QStyleOptionViewItem option;
    option.rect = QRect(0, 0, 40, 16);
    option.palette.setColor(QPalette::Mid, separatorColor);
    const int sampleX = option.rect.width() / 2;
    const int bottomY = option.rect.bottom();

    // Paint the delegate for one model row into a white canvas and return the bottom-edge pixel.
    // The base QStyledItemDelegate::paint runs first and is identical for both rows, so the only
    // thing that can tint the bottom edge red is the disk separator drawn on top.
    const auto bottomPixelForRow = [&](int row) {
        QImage image(option.rect.size(), QImage::Format_ARGB32);
        image.fill(Qt::white);
        {
            QPainter painter(&image);
            delegate->paint(&painter, option, rows.model()->index(row, 0));
        }
        return image.pixelColor(sampleX, bottomY);
    };

    QCOMPARE(bottomPixelForRow(0), separatorColor);   // disk row: Mid separator painted
    QVERIFY(bottomPixelForRow(1) != separatorColor);  // partition row: kind-gated, no separator
}

void PartitionManagerPanelTests::sidebarIsFixedAndHasNoRedundantPreviewBox() {
    sak::PartitionManagerPanel panel;

    auto* actionsPane = panel.findChild<QFrame*>(QStringLiteral("partitionActionsPane"));
    QVERIFY2(actionsPane != nullptr, "Partition Manager action pane should exist");
    QCOMPARE(actionsPane->minimumWidth(), actionsPane->maximumWidth());
    QCOMPARE(actionsPane->sizePolicy().horizontalPolicy(), QSizePolicy::Fixed);

    const auto splitters = panel.findChildren<QSplitter*>();
    const auto hasHorizontalSplitter =
        std::any_of(splitters.cbegin(), splitters.cend(), [](const QSplitter* splitter) {
            return splitter->orientation() == Qt::Horizontal;
        });
    QVERIFY(!hasHorizontalSplitter);

    auto* redundantPreview =
        panel.findChild<QWidget*>(QStringLiteral("partitionApplyLayoutDiffPreview"));
    QVERIFY2(redundantPreview == nullptr, "Sidebar should not contain a queued layout preview box");

    const auto labels = panel.findChildren<QLabel*>();
    const auto hasQueuedPreviewLabel =
        std::any_of(labels.cbegin(), labels.cend(), [](const QLabel* label) {
            return label->text().contains(QStringLiteral("Queued Layout Preview"));
        });
    QVERIFY2(!hasQueuedPreviewLabel, "Sidebar should not show a Queued Layout Preview section");
}

void PartitionManagerPanelTests::sidebarActionsRenderAsCompactTextLinks() {
    sak::PartitionManagerPanel panel;

    const auto actions =
        panel.findChildren<QToolButton*>(QStringLiteral("partitionActionTextLink"));
    QVERIFY2(!actions.isEmpty(), "Sidebar actions should render as icon text links");
    const auto migrateIt =
        std::find_if(actions.cbegin(), actions.cend(), [](const QToolButton* button) {
            return button->accessibleName() == QStringLiteral("Migrate OS to SSD/HDD Wizard");
        });
    QVERIFY2(migrateIt != actions.cend(), "Wizard action should use text-link styling");
    // Re-homed off the raw QSS-string asserts (action->styleSheet().contains("background:
    // transparent"/"border: none")) -- brittle to a rephrase (background-color:, a merged rule,
    // moving the flat styling into a global sheet or a QStyle) that renders identically yet fails
    // the substring match. Assert the OBSERVABLE flat rendering instead: the link paints no fill
    // and no border along its right edge, so it reads as a text link rather than a filled button.
    for (auto* action : actions) {
        QVERIFY2(action->maximumHeight() <= 22, "Sidebar text links should be compact");
        QCOMPARE(action->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
        QVERIFY2(paintsFlatRightEdge(action),
                 "Sidebar text links should render flat (no button fill or border), not filled");
    }

    // Non-vacuity control: the same right-edge probe MUST reject an actually filled/bordered
    // button, proving the assertion above is not passing merely because render() never touches
    // the sampled strip.
    QToolButton filledControl;
    filledControl.setStyleSheet(
        QStringLiteral("QToolButton { background: #ff0000; border: 2px solid #ff0000; }"));
    QVERIFY2(!paintsFlatRightEdge(&filledControl),
             "Flat-render probe must reject a filled button (self-check)");
}

void PartitionManagerPanelTests::sidebarActionsGateBySelectedTargetKind() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");

    auto* quickPartition = findToolButtonByName(&panel, QStringLiteral("Quick Partition"));
    auto* copyDisk = findToolButtonByName(&panel, QStringLiteral("Copy Disk Wizard"));
    auto* copyPartition = findToolButtonByName(&panel, QStringLiteral("Copy Partition Wizard"));
    auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
    auto* create = findToolButtonByName(&panel, QStringLiteral("Create Partition"));
    auto* allocate = findToolButtonByName(&panel, QStringLiteral("Allocate Free Space"));
    auto* manageBitLocker = findToolButtonByName(&panel, QStringLiteral("Manage BitLocker"));
    auto* dataRecovery = findToolButtonByName(&panel, QStringLiteral("Data Recovery"));
    auto* properties = findToolButtonByName(&panel, QStringLiteral("Properties"));
    QVERIFY(quickPartition && copyDisk && copyPartition && resize && create && allocate &&
            manageBitLocker && dataRecovery && properties);

    QVERIFY(!quickPartition->isEnabled());
    QVERIFY(!copyDisk->isEnabled());
    QVERIFY(!resize->isEnabled());
    QVERIFY(!create->isEnabled());
    // Data Recovery asks for its own source (an image file or a raw volume), so it never needed
    // a row selected first.
    QVERIFY(dataRecovery->isEnabled());
    QVERIFY(!properties->isEnabled());

    table->selectRow(0);
    QApplication::processEvents();
    QVERIFY(quickPartition->isEnabled());
    QVERIFY(copyDisk->isEnabled());
    QVERIFY(dataRecovery->isEnabled());
    QVERIFY(properties->isEnabled());
    QVERIFY(!copyPartition->isEnabled());
    QVERIFY(!resize->isEnabled());
    QVERIFY(!create->isEnabled());
    QVERIFY(!manageBitLocker->isEnabled());

    table->selectRow(1);
    QApplication::processEvents();
    QVERIFY(copyPartition->isEnabled());
    QVERIFY(resize->isEnabled());
    QVERIFY(manageBitLocker->isEnabled());
    QVERIFY(dataRecovery->isEnabled());
    QVERIFY(properties->isEnabled());
    QVERIFY(!quickPartition->isEnabled());
    QVERIFY(!copyDisk->isEnabled());
    QVERIFY(!create->isEnabled());

    // The gap between the two partitions: the rows follow the disk, as the map does.
    table->selectRow(2);
    QApplication::processEvents();
    QCOMPARE(table->item(2, 0)->data(Qt::UserRole).toMap().value(QStringLiteral("kind")).toString(),
             QStringLiteral("unallocated"));
    QVERIFY(create->isEnabled());
    QVERIFY(allocate->isEnabled());
    QVERIFY(dataRecovery->isEnabled());
    QVERIFY(properties->isEnabled());
    QVERIFY(!quickPartition->isEnabled());
    QVERIFY(!copyPartition->isEnabled());
    QVERIFY(!resize->isEnabled());
}

// Restore Disk Image read the target's size from the selected row, and a disk row had none, so it
// refused every disk as "size is unknown". The rows also listed every partition and then every gap,
// so free space at the start of a disk sat at the bottom, while the map drew it first.
void PartitionManagerPanelTests::tableRowsFollowTheDiskAndCarryItsSize() {
    sak::PartitionManagerPanel panel;
    const auto inventory = unallocatedAllocateInventoryFixture();
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    QCOMPARE(table->rowCount(), 4);

    const auto disk_row = table->item(0, 0)->data(Qt::UserRole).toMap();
    QCOMPARE(disk_row.value(QStringLiteral("kind")).toString(), QStringLiteral("disk"));
    QCOMPARE(disk_row.value(QStringLiteral("size")).toString().toULongLong(),
             inventory.disks.first().size_bytes);

    const QStringList expected{QStringLiteral("partition"),
                               QStringLiteral("unallocated"),
                               QStringLiteral("partition")};
    uint64_t previous_offset = 0;
    for (int row = 1; row < table->rowCount(); ++row) {
        const auto data = table->item(row, 0)->data(Qt::UserRole).toMap();
        QCOMPARE(data.value(QStringLiteral("kind")).toString(), expected.at(row - 1));
        const uint64_t offset = data.value(QStringLiteral("offset")).toString().toULongLong();
        QVERIFY2(offset > previous_offset, qPrintable(QString::number(offset)));
        previous_offset = offset;
    }
}

void PartitionManagerPanelTests::nonNativeFilesystemActionsExposeReadOnlyHfsCheck() {
    sak::PartitionManagerPanel panel;
    configureRawHfsPanel(&panel);
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();
    verifyRawHfsSidebarControls(&panel);
    verifyRawHfsInspectDialog(&panel);
    verifyRawHfsContextMenu(&panel);
}

void PartitionManagerPanelTests::partitionOperationsScrollInsideGroup() {
    sak::PartitionManagerPanel panel;

    const auto scrollAreas = panel.findChildren<QScrollArea*>();
    const auto hasOperationsScroll =
        std::any_of(scrollAreas.cbegin(), scrollAreas.cend(), [](const QScrollArea* scroll) {
            return scroll->accessibleName() == QStringLiteral("Partition operations") &&
                   scroll->widgetResizable() && scroll->frameShape() == QFrame::NoFrame;
        });
    QVERIFY(hasOperationsScroll);
    const auto hasWholePaneScroll =
        std::any_of(scrollAreas.cbegin(), scrollAreas.cend(), [](const QScrollArea* scroll) {
            return scroll->accessibleName() == QStringLiteral("Partition actions");
        });
    QVERIFY(!hasWholePaneScroll);
}

void PartitionManagerPanelTests::diskMapLegendContainsCommercialColorRoles() {
    sak::PartitionManagerPanel panel;

    const QStringList expectedRoles{QStringLiteral("GPT/Primary"),
                                    QStringLiteral("Logical"),
                                    QStringLiteral("Simple"),
                                    QStringLiteral("Spanned"),
                                    QStringLiteral("Striped"),
                                    QStringLiteral("Mirrored"),
                                    QStringLiteral("RAID5"),
                                    QStringLiteral("Unallocated")};
    // The map's color key is the status bar's legend while the panel is shown (owner,
    // 2026-11-19), not swatches of the panel's own in the Log switch's row.
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    QStringList actualRoles;
    for (const auto& entry : chrome->legend()) {
        actualRoles.append(entry.label);
        QVERIFY2(!entry.tool_tip.isEmpty(), qPrintable(entry.label));
    }
    QCOMPARE(actualRoles, expectedRoles);
    QVERIFY(panel.findChildren<QFrame*>(QStringLiteral("partitionLegendSwatch")).isEmpty());
    // The footer row holds the Log switch, its stretch and the footer host: nothing a panel put
    // in it by hand after addLogFooter.
    const sak::LogToggleSwitch* toggle = panel.logToggle();
    QVERIFY(toggle != nullptr);
    const QHBoxLayout* footer = nullptr;
    for (const QHBoxLayout* row : panel.findChildren<QHBoxLayout*>()) {
        if (row->indexOf(toggle) >= 0) {
            footer = row;
        }
    }
    QVERIFY2(footer != nullptr, "the Log switch is in no row");
    int spacers = 0;
    for (int index = 0; index < footer->count(); ++index) {
        // Not const: QLayoutItem::spacerItem() is not a const member.
        QLayoutItem* item = footer->itemAt(index);
        if (item->spacerItem() != nullptr) {
            ++spacers;
            continue;
        }
        const QWidget* widget = item->widget();
        QVERIFY2(widget == toggle || qobject_cast<const sak::PanelFooterHost*>(widget) != nullptr,
                 qPrintable(widget == nullptr
                                ? QStringLiteral("a layout")
                                : QString::fromLatin1(widget->metaObject()->className())));
    }
    QCOMPARE(spacers, 1);
}

// "0 Operations Pending" was a label over the queue. A count is status (owner, 2026-11-19): it is
// the status bar's primary while the panel is shown (verifySingleQueuedOperation reads it after a
// queued operation).
void PartitionManagerPanelTests::thePendingCountIsInTheStatusBar() {
    sak::PartitionManagerPanel panel;
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    QCOMPARE(chrome->primary(), QStringLiteral("0 Operations Pending"));
    for (const QLabel* label : panel.findChildren<QLabel*>()) {
        QVERIFY2(!label->text().contains(QStringLiteral("Pending")), qPrintable(label->text()));
    }
}

void PartitionManagerPanelTests::diskMapLegendColorsMatchRenderedRoles() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(allColorRolesInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    QHash<QString, QColor> legendColors;
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    for (const auto& entry : chrome->legend()) {
        legendColors.insert(entry.label, entry.colour);
    }

    QHash<QString, QString> segmentColors;
    const auto segments = panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    for (auto* segment : segments) {
        const QString role = segment->property("innerColorRole").toString();
        const QString colorName = segment->property("innerColorValue").toString();
        const QColor expectedColor(colorName);
        const QImage image = segment->grab().toImage();
        const QRect sampleRect((image.width() * 3) / 4, sak::ui::kMarginSmall + 4, 8, 8);
        const QColor renderedColor = averageColor(image, sampleRect);
        QVERIFY2(colorDistance(renderedColor,
                               expectedColor.lighter(kRenderedSegmentFillLightness)) < 140,
                 qPrintable(
                     QStringLiteral("Disk-map segment for %1 is not visibly colored").arg(role)));
        segmentColors.insert(role, colorName);
        QCOMPARE(segment->property("outerColorRole").toString(), QStringLiteral("Neutral"));
    }

    const QStringList expectedRoles{QStringLiteral("GPT/Primary"),
                                    QStringLiteral("Logical"),
                                    QStringLiteral("Simple"),
                                    QStringLiteral("Spanned"),
                                    QStringLiteral("Striped"),
                                    QStringLiteral("Mirrored"),
                                    QStringLiteral("RAID5"),
                                    QStringLiteral("Unallocated")};
    for (const auto& role : expectedRoles) {
        QVERIFY2(segmentColors.contains(role),
                 qPrintable(QStringLiteral("Missing rendered disk-map role: %1").arg(role)));
        QVERIFY2(legendColors.contains(role),
                 qPrintable(QStringLiteral("Missing legend role: %1").arg(role)));
        // UI review F13: the key shows the shade the map fills its role with, not the base color
        // no segment is drawn in.
        const QColor fill =
            QColor(segmentColors.value(role)).lighter(kRenderedSegmentFillLightness);
        QVERIFY2(colorDistance(legendColors.value(role), fill) < 30,
                 qPrintable(QStringLiteral("the %1 key is %2, the map fills it %3")
                                .arg(role, legendColors.value(role).name(), fill.name())));
    }
}

void PartitionManagerPanelTests::unallocatedRoleUsesDarkGrayPalette() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(allColorRolesInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    std::optional<QColor> unallocated_key;
    for (const auto& entry : chrome->legend()) {
        if (entry.label == QStringLiteral("Unallocated")) {
            unallocated_key = entry.colour;
        }
    }
    QVERIFY2(unallocated_key.has_value(), "Unallocated legend entry should exist");
    QVERIFY2(unallocated_key->lightness() < 130,
             "the Unallocated key should be dark gray, not white");

    const auto segments = panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    const auto it = std::find_if(segments.cbegin(), segments.cend(), [](const QWidget* segment) {
        return segment->property("innerColorRole").toString() == QStringLiteral("Unallocated");
    });
    QVERIFY2(it != segments.cend(), "Unallocated disk-map segment should render");
    const QColor unallocated_color((*it)->property("innerColorValue").toString());
    QVERIFY2(unallocated_color.lightness() < 110, "Unallocated should be dark gray, not white");
    QVERIFY2(colorDistance(*unallocated_key,
                           unallocated_color.lighter(kRenderedSegmentFillLightness)) < 30,
             qPrintable(unallocated_key->name()));
}

namespace {

qint64 totalSaturation(const QImage& image) {
    qint64 total = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            total += pixel.alpha() > 0 ? pixel.hsvSaturation() : 0;
        }
    }
    return total;
}

qint64 totalAlpha(const QImage& image) {
    qint64 total = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            total += image.pixelColor(x, y).alpha();
        }
    }
    return total;
}

/// The gray is light, and on the dark ribbon still looked ready to press (screen check,
/// 2027-01-01): a disabled icon is about half as opaque as the normal one too.
bool disabledIconIsFaded(const QIcon& icon, const QSize& probe) {
    const qint64 normal = totalAlpha(icon.pixmap(probe, QIcon::Normal).toImage());
    const qint64 disabled = totalAlpha(icon.pixmap(probe, QIcon::Disabled).toImage());
    return disabled > 0 && disabled * 10 < normal * 7;
}

/// At the size the ribbon draws: an icon serves a pixmap added for a mode only at that pixmap's own
/// size, and renders the rest itself.
bool disabledIconIsGreyed(const QIcon& icon, const QSize& probe) {
    const qint64 normal = totalSaturation(icon.pixmap(probe, QIcon::Normal).toImage());
    const qint64 disabled = totalSaturation(icon.pixmap(probe, QIcon::Disabled).toImage());
    // The style's grayed pixmap has next to no color left; a scaled copy of the color artwork
    // keeps nearly all of it.
    return normal == 0 || disabled * 4 < normal;
}

/// What is wrong with @p button's icon in @p mode, asked for at the button's icon size and device
/// pixel ratio, as the style asks: its drawing is exactly iconSize * devicePixelRatio device
/// pixels (one built at the ratio applied twice is larger and Qt shrinks it to fit), it maps 1:1
/// onto the icon's box, and it has ink. Empty when nothing is.
QString ribbonIconDrawingProblem(const QToolButton& button, QIcon::Mode mode) {
    const qreal dpr = button.devicePixelRatioF();
    const QSize device_icon = (QSizeF(button.iconSize()) * dpr).toSize();
    const QPixmap drawing = button.icon().pixmap(button.iconSize(), dpr, mode, QIcon::Off);
    const QString which = QStringLiteral("%1 (%2)").arg(button.text(),
                                                        mode == QIcon::Normal
                                                            ? QStringLiteral("normal")
                                                            : QStringLiteral("disabled"));
    if (drawing.size() != device_icon) {
        return QStringLiteral("%1 is %2 x %3 device px, not %4 x %5 at ratio %6")
            .arg(which)
            .arg(drawing.width())
            .arg(drawing.height())
            .arg(device_icon.width())
            .arg(device_icon.height())
            .arg(dpr);
    }
    if (drawing.deviceIndependentSize().toSize() != button.iconSize()) {
        return which + QStringLiteral(" is not drawn 1:1 into its icon box");
    }
    const QImage image = drawing.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) > 0) {
                return {};
            }
        }
    }
    return which + QStringLiteral(" draws nothing");
}

}  // namespace

void PartitionManagerPanelTests::ribbonButtonsUseIcons8SvgSources() {
    // Run under the production tool-button style sheet: its padding is exactly
    // what fixed-width font-metrics sizing used to undercount, eliding wider
    // captions such as "Scan Disks".
    const QString previousStyleSheet = qApp->styleSheet();
    const auto restoreStyleSheet =
        qScopeGuard([previousStyleSheet] { qApp->setStyleSheet(previousStyleSheet); });
    qApp->setStyleSheet(sak::ui::actionButtonStyle("QPushButton, QToolButton",
                                                   sak::ui::kPrimaryButtonTone,
                                                   false,
                                                   sak::ui::kButtonPaddingCompactCss));

    sak::PartitionManagerPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    const QHash<QString, QString> expectedIcons{
        {QStringLiteral("Apply"), QStringLiteral(":/icons/icons/icons8-pm-apply.svg")},
        {QStringLiteral("Discard"), QStringLiteral(":/icons/icons/icons8-pm-discard.svg")},
        // UI review F15: Cancel shared Discard's red X.
        {QStringLiteral("Cancel"), QStringLiteral(":/icons/icons/icons8-close-window.svg")},
        {QStringLiteral("Undo"), QStringLiteral(":/icons/icons/icons8-pm-undo.svg")},
        {QStringLiteral("Redo"), QStringLiteral(":/icons/icons/icons8-pm-redo.svg")},
        {QStringLiteral("Scan Disks"), QStringLiteral(":/icons/icons/icons8-pm-refresh.svg")},
        {QStringLiteral("Dry Run"), QStringLiteral(":/icons/icons/icons8-pm-dry-run.svg")},
    };

    for (auto it = expectedIcons.cbegin(); it != expectedIcons.cend(); ++it) {
        const auto* button = findToolButtonByName(&panel, it.key());
        QVERIFY2(button != nullptr,
                 qPrintable(QStringLiteral("Missing ribbon button: %1").arg(it.key())));
        QCOMPARE(button->property("iconSource").toString(), QStringLiteral("Icons8 SVG"));
        QCOMPARE(button->property("iconPath").toString(), it.value());
        QFile iconFile(it.value());
        QVERIFY2(iconFile.open(QIODevice::ReadOnly),
                 qPrintable(QStringLiteral("Ribbon SVG resource missing: %1").arg(it.value())));
        const QByteArray iconBytes = iconFile.readAll();
        QVERIFY(iconBytes.contains("<svg") && iconBytes.contains("viewBox"));
        QCOMPARE(button->property("iconModes").toString(),
                 QStringLiteral("Normal,Disabled,Active,Selected"));
        // UI review F15: the disabled pixmap is the grayed artwork, not the color file again.
        QVERIFY2(disabledIconIsGreyed(button->icon(), button->iconSize()),
                 qPrintable(QStringLiteral("%1's disabled icon is as colorful as its normal one")
                                .arg(it.key())));
        // Scan Disks is a filled button: its drawing is white, as its caption is, and the fill
        // turning gray is what shows it cannot be pressed.
        QVERIFY2(it.key() == QStringLiteral("Scan Disks") ||
                     disabledIconIsFaded(button->icon(), button->iconSize()),
                 qPrintable(
                     QStringLiteral("%1's disabled icon looks ready to press").arg(it.key())));
        const auto disabledIconSize =
            button->icon().actualSize(QSize(30, 30), QIcon::Disabled, QIcon::Off);
        QVERIFY2(disabledIconSize.width() >= 24 && disabledIconSize.height() >= 24,
                 "Disabled ribbon icons should still come from crisp SVG resources");
        // Truncation-proof sizing: the layout hint must come from the active
        // style (which knows the style-sheet padding and current font), the
        // minimum hint must equal it so layouts can never shrink the button
        // below it, and the realized geometry must grant the full hint.
        QCOMPARE(button->minimumSizeHint(), button->sizeHint());
        QVERIFY2(button->sizeHint().height() >= 64,
                 "Ribbon buttons should have one consistent commercial-toolbar height");
        QVERIFY2(button->sizeHint().width() > button->fontMetrics().horizontalAdvance(it.key()),
                 qPrintable(QStringLiteral("Ribbon hint must exceed the bare caption width: %1")
                                .arg(it.key())));
        QVERIFY2(button->width() >= button->sizeHint().width() &&
                     button->height() >= button->sizeHint().height(),
                 qPrintable(
                     QStringLiteral("Ribbon label must not be truncated: %1").arg(it.key())));
    }
}

// Round S (N2): on the dark theme the Refresh Disks icon, a drawing all in one dark blue
// (#1565C0), all but vanished on its blue ribbon button: 1.04:1 on the gradient's middle stop
// (1.00:1 on the light theme's bottom stop). Its solid ink stands 3:1 or more, WCAG's bar for a
// graphic, from every stop of the button's gradient in both themes: over the ribbon's fill as the
// panel makes it (the window color, lighter), and over the page itself, which the theme's
// transparent QFrame rule may show through.
void PartitionManagerPanelTests::theRefreshIconStandsOutOnItsBlueButton() {
    // Put back exactly what was there: the tests after this one draw the disk map with no theme
    // applied, and a theme left behind changed their pixels (diskMapUsesCompactSpacing).
    const QString previous_style = qApp->styleSheet();
    const QPalette previous_palette = QApplication::palette();
    const QVariant previous_mode = qApp->property("sakThemeMode");
    const auto restore = qScopeGuard([previous_style, previous_palette, previous_mode] {
        qApp->setStyleSheet(previous_style);
        QApplication::setPalette(previous_palette);
        qApp->setProperty("sakThemeMode", previous_mode);
    });
    for (const auto mode : {sak::ui::AppThemeMode::Dark, sak::ui::AppThemeMode::Light}) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        const char* theme = mode == sak::ui::AppThemeMode::Dark ? "dark" : "light";
        sak::PartitionManagerPanel panel;
        const QToolButton* refresh = refreshRibbonButton(panel);
        QVERIFY2(refresh != nullptr, theme);
        const QImage icon =
            refresh->icon().pixmap(refresh->iconSize(), QIcon::Normal, QIcon::Off).toImage();
        const QColor page = QApplication::palette().color(QPalette::Window);
        for (const QColor& surface : {page.lighter(), page}) {
            for (const char* stop : {sak::ui::kColorPrimaryButtonNormalTop,
                                     sak::ui::kColorPrimaryButtonNormalMiddle,
                                     sak::ui::kColorPrimaryButtonNormalBottom}) {
                const QColor behind = cssOver(QString::fromLatin1(stop), surface);
                const SolidInk ink = solidInkOn(icon, behind);
                QVERIFY2(ink.pixels >= kLeastSolidInkPixels, theme);
                QVERIFY2(ink.weakest >= kWcagGraphicContrast,
                         qPrintable(QStringLiteral("%1 theme: ink at %2:1 on %3 (%4 over %5)")
                                        .arg(QLatin1String(theme))
                                        .arg(ink.weakest, 0, 'f', 2)
                                        .arg(behind.name(), QLatin1String(stop), surface.name())));
            }
        }
    }
}

// At scale 1.5 the ribbon's 30 px icons (45 device px) came from 68 px drawings: the shared
// ButtonIconEngine (Scan Disks' white glyph) asked its drawing for the device size it was handed
// with the application's ratio applied again, and Qt shrank the result to fit. Every ribbon
// button's icon, asked for at the button's icon size and ratio, enabled and disabled, is a drawing
// of exactly iconSize * devicePixelRatio device pixels, drawn 1:1 into the icon's box, with ink
// in it. Run at 1.5 as test_partition_manager_panel_icons_scaled.
void PartitionManagerPanelTests::ribbonIconsAreDrawnAtTheirDeviceSize() {
    sak::PartitionManagerPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const auto buttons = panel.findChildren<QToolButton*>(QStringLiteral("partitionRibbonButton"));
    QVERIFY(!buttons.isEmpty());
    QVERIFY2(refreshRibbonButton(panel) != nullptr, "Scan Disks (ButtonIconEngine) is missing");
    QStringList wrong;
    for (const QToolButton* button : buttons) {
        for (const QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled}) {
            const QString problem = ribbonIconDrawingProblem(*button, mode);
            if (!problem.isEmpty()) {
                wrong << problem;
            }
        }
    }
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

// ThemedIconEngine (themedIcon: Partition Manager's ribbon, menus, table and disk map) is handed a
// size already in device pixels by pixmap(), and asked its drawing for it through the QIcon
// overload that applies the application's ratio again: at 150 % a direct caller asking for 45
// device px got 68. Qt's own drawing goes through scaledPixmap, which was right. Both paths, at
// an explicit ratio of 1.5: through QIcon (scaledPixmap), exactly round(30 * 1.5) device px at
// ratio 1.5; straight from the engine at that device size, exactly that many px, with no ratio on
// top. The direct call can only go wrong where the application's ratio is not 1, so it is also
// run at scale 1.5 as test_partition_manager_panel_icons_scaled.
void PartitionManagerPanelTests::themedIconPixmapIsTheDeviceSizeAskedFor() {
    // The ribbon's icon size, at the ratio the bug was seen at; neither read from the platform.
    constexpr int kLogicalIconPx = 30;
    constexpr qreal kRatio = 1.5;
    const QString path = QStringLiteral(":/icons/icons/icons8-pm-disk.svg");
    const int device_px = qRound(kLogicalIconPx * kRatio);
    const QSize device(device_px, device_px);

    const QPixmap scaled = sak::themedIcon(path).pixmap(
        QSize(kLogicalIconPx, kLogicalIconPx), kRatio, QIcon::Normal, QIcon::Off);
    QCOMPARE(scaled.size(), device);
    QCOMPARE(scaled.devicePixelRatio(), kRatio);

    sak::ThemedIconEngine engine(path);
    const QPixmap direct = engine.pixmap(device, QIcon::Normal, QIcon::Off);
    QCOMPARE(direct.size(), device);
    QCOMPARE(direct.devicePixelRatio(), sak::kThemedIconSourceDevicePixelRatio);
}

void PartitionManagerPanelTests::diskMapUsesCompactSpacing() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());

    auto* pane = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapPane"));
    QVERIFY2(pane != nullptr, "Disk map pane should exist");
    auto* paneFrame = qobject_cast<QFrame*>(pane);
    QVERIFY2(paneFrame == nullptr || paneFrame->frameShape() == QFrame::NoFrame,
             "Disk map should not add an extra framed box around the map");

    const auto scrollAreas = panel.findChildren<QScrollArea*>();
    const auto diskMapScrollIt =
        std::find_if(scrollAreas.cbegin(), scrollAreas.cend(), [](const QScrollArea* scroll) {
            return scroll->accessibleName() == QStringLiteral("Partition disk map");
        });
    QVERIFY2(diskMapScrollIt != scrollAreas.cend(), "Disk map scroll area should exist");
    auto* diskMapScroll = *diskMapScrollIt;
    QVERIFY2(diskMapScroll != nullptr, "Disk map scroll area should exist");
    QVERIFY(diskMapScroll->widgetResizable());
    QCOMPARE(diskMapScroll->frameShape(), QFrame::NoFrame);

    auto* mapLayout = qobject_cast<QVBoxLayout*>(diskMapScroll->widget()->layout());
    QVERIFY2(mapLayout != nullptr, "Disk map container should use a vertical layout");
    const QMargins margins = mapLayout->contentsMargins();
    QVERIFY2(margins.left() <= 1 && margins.top() <= 1 && margins.right() <= 1 &&
                 margins.bottom() <= 1,
             "Disk map should keep only a very small outer margin");
    QVERIFY2(mapLayout->spacing() <= 2, "Disk map rows should have a compact gap");

    // Re-homed off the mirror `cornerRadius` dynamic property (a pure test handle). The row and
    // tile paintEvents round with the kDiskMapRowRadius constant directly via addRoundedRect; the
    // property only shadows that constant, so it could be renamed, removed, or left stale while
    // the widget still rounds -- and, worse, it would keep passing if the addRoundedRect were ever
    // replaced by a square fill. Assert the OBSERVABLE rounding via rendersRoundedCorners (renders
    // the widget's own fill onto a contrasting ground and proves the extreme corner is left
    // unpainted while the interior is filled). Strictly stronger and refactor-robust.
    auto* row = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapRow"));
    QVERIFY2(row != nullptr, "Disk map should render disk rows");
    QVERIFY2(rendersRoundedCorners(row),
             "Disk map row should paint a rounded fill (corner clipped, interior filled)");
    QCOMPARE(row->contextMenuPolicy(), Qt::CustomContextMenu);
    auto* diskTile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY2(diskTile != nullptr, "Disk map should render disk tiles");
    QVERIFY2(rendersRoundedCorners(diskTile),
             "Disk tile should paint a rounded fill (corner clipped, interior filled)");
    QCOMPARE(diskTile->contextMenuPolicy(), Qt::CustomContextMenu);
    auto* segment = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY2(segment != nullptr, "Disk map should render partition segments");
    QCOMPARE(segment->contextMenuPolicy(), Qt::CustomContextMenu);
    QCOMPARE(segment->minimumHeight(), diskTile->minimumHeight());
    QCOMPARE(segment->sizeHint().height(), diskTile->minimumHeight());
}

void PartitionManagerPanelTests::diskMapHighlightsOnlySelectedPartition() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());

    auto selectedSegments = panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY2(!selectedSegments.isEmpty(), "Disk map should render partition segments");
    const auto selectedBefore =
        std::count_if(selectedSegments.cbegin(), selectedSegments.cend(), [](const QWidget* item) {
            return item->property("selected").toBool();
        });
    QCOMPARE(selectedBefore, 0);
    QCOMPARE(selectedSegments.first()->property("colorRole").toString(),
             QStringLiteral("GPT/Primary"));
    QCOMPARE(selectedSegments.first()->property("outerColorRole").toString(),
             QStringLiteral("Neutral"));
    QCOMPARE(selectedSegments.first()->property("innerColorRole").toString(),
             QStringLiteral("GPT/Primary"));

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    // The fixture is exactly one disk with one partition and no unallocated regions, which
    // rebuildTable maps 1:1 to a disk row + a partition row = 2. `>= 2` would miss a spurious
    // extra/phantom row.
    QCOMPARE(table->rowCount(), 2);
    table->selectRow(1);
    QApplication::processEvents();
    flushDeferredDeletes();

    selectedSegments = panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    const auto selectedAfter =
        std::count_if(selectedSegments.cbegin(), selectedSegments.cend(), [](const QWidget* item) {
            return item->property("selected").toBool();
        });
    QCOMPARE(selectedAfter, 1);
}

void PartitionManagerPanelTests::diskMapHighlightsSelectedDiskRow() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");

    auto* row = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapRow"));
    auto* tile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY2(row != nullptr, "Disk map row should exist");
    QVERIFY2(tile != nullptr, "Disk tile should exist");
    QVERIFY(!row->property("selected").toBool());
    QVERIFY(!tile->property("selected").toBool());

    table->selectRow(0);
    QApplication::processEvents();
    flushDeferredDeletes();

    row = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapRow"));
    tile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY(row->property("selected").toBool());
    QVERIFY(tile->property("selected").toBool());
    QCOMPARE(row->property("selectedColorRole").toString(), QStringLiteral("GPT/Primary"));

    const auto selectedSegments =
        panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    const auto selectedSegmentCount =
        std::count_if(selectedSegments.cbegin(), selectedSegments.cend(), [](const QWidget* item) {
            return item->property("selected").toBool();
        });
    QCOMPARE(selectedSegmentCount, 0);
}

namespace {

/// A 256 GB GPT disk as Windows lays one out: EFI, MSR, C:, Recovery.
sak::PartitionDiskInfo windowsSystemDiskFixture() {
    constexpr uint64_t kMiB = 1024ULL * 1024ULL;
    constexpr uint64_t kGiB = 1024ULL * kMiB;
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{1};
    disk.partition_style = QStringLiteral("GPT");
    uint64_t offset = kMiB;
    struct Layout {
        uint64_t bytes;
        int role;  // 1 EFI, 2 MSR, 3 Recovery, 0 data
        const char* letter;
    };
    for (const Layout& layout : {Layout{100 * kMiB, 1, ""},
                                 Layout{16 * kMiB, 2, ""},
                                 Layout{254 * kGiB, 0, "C"},
                                 Layout{kGiB, 3, ""}}) {
        sak::PartitionInfoEx partition;
        partition.disk_number = disk.disk_number;
        partition.partition_number =
            sak::PartitionNumber{static_cast<uint32_t>(disk.partitions.size() + 1)};
        partition.offset_bytes = offset;
        partition.size_bytes = layout.bytes;
        partition.is_efi = layout.role == 1;
        partition.is_msr = layout.role == 2;
        partition.is_recovery = layout.role == 3;
        if (*layout.letter != '\0') {
            sak::PartitionVolumeInfo volume;
            volume.drive_letter = QString::fromLatin1(layout.letter);
            volume.file_system = QStringLiteral("NTFS");
            volume.total_bytes = layout.bytes;
            partition.volume = volume;
        }
        disk.partitions.append(partition);
        offset += layout.bytes;
    }
    disk.size_bytes = offset;
    return disk;
}

/// Runs of segment color along row @p y of @p bar, inset from its rounded ends; @p base between.
int segmentRunsAlong(const QImage& drawn, const QRect& bar, int y, const QColor& base) {
    int runs = 0;
    bool in_run = false;
    for (int x = bar.left() + 6; x < bar.right() - 6; ++x) {
        const bool segment = drawn.pixelColor(x, y).rgb() != base.rgb();
        runs += (segment && !in_run) ? 1 : 0;
        in_run = segment;
    }
    return runs;
}

/// The colors along row @p y of @p bar, each run once, for a failure message.
QString rowColours(const QImage& drawn, const QRect& bar, int y, const QColor& base) {
    QStringList runs;
    QRgb last = 0;
    for (int x = bar.left(); x <= bar.right(); ++x) {
        const QRgb pixel = drawn.pixel(x, y);
        if (runs.isEmpty() || pixel != last) {
            runs << QStringLiteral("%1@%2").arg(QColor(pixel).name()).arg(x);
            last = pixel;
        }
    }
    return QStringLiteral("image %1x%2, bar %3,%4 %5x%6, base %7: %8")
        .arg(drawn.width())
        .arg(drawn.height())
        .arg(bar.left())
        .arg(bar.top())
        .arg(bar.width())
        .arg(bar.height())
        .arg(base.name(), runs.join(QLatin1Char(' ')));
}

/// @p disk grown to twice its size, the second half unallocated.
sak::PartitionDiskInfo withFreeSecondHalf(const sak::PartitionDiskInfo& disk) {
    sak::PartitionDiskInfo with_free = disk;
    sak::UnallocatedRegion region;
    region.disk_number = disk.disk_number;
    region.offset_bytes = disk.size_bytes;
    region.size_bytes = disk.size_bytes;
    with_free.size_bytes = disk.size_bytes * 2;
    with_free.unallocated_regions.append(region);
    return with_free;
}

/// Every cell's text in @p table, trimmed.
QStringList tableTexts(const QTableWidget& table) {
    QStringList texts;
    for (int row = 0; row < table.rowCount(); ++row) {
        for (int column = 0; column < table.columnCount(); ++column) {
            if (const QTableWidgetItem* item = table.item(row, column)) {
                texts << item->text().trimmed();
            }
        }
    }
    return texts;
}

/// The first cell of @p row that shows an icon, or nullptr.
const QTableWidgetItem* firstIconCell(const QTableWidget& table, int row) {
    for (int column = 0; column < table.columnCount(); ++column) {
        const QTableWidgetItem* item = table.item(row, column);
        if (item != nullptr && !item->icon().isNull()) {
            return item;
        }
    }
    return nullptr;
}

/// The last tool button under @p parent with accessible name @p name, or nullptr.
QToolButton* toolButtonNamed(const QWidget& parent, const QString& name) {
    QToolButton* found = nullptr;
    for (auto* button : parent.findChildren<QToolButton*>()) {
        if (button->accessibleName() == name) {
            found = button;
        }
    }
    return found;
}

QImage smallIconImage(const QIcon& icon) {
    return icon.pixmap(QSize(16, 16)).toImage().convertToFormat(QImage::Format_ARGB32);
}

/// Opens @p target's context menu and returns the icon its @p text action shows, then closes it.
QImage contextMenuActionIcon(QWidget* target, const QString& text) {
    QImage icon;
    QTimer::singleShot(0, target, [&icon, &text]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        for (const QAction* action : menu->actions()) {
            if (action->text() == text) {
                icon = smallIconImage(action->icon());
            }
        }
        menu->close();
    });
    sendContextMenu(target);
    return icon;
}

}  // namespace

// Review 5 (RG5, Z7): the review bars named EFI, MSR and Recovery but drew them at a 24 px floor
// that fitted only "EFI"; neighboring partitions, one color there, ran together with no divider
// (EFI and MSR one block); and the free-space gray was #6a7685 in the bars and #707d8d on the map.
void PartitionManagerPanelTests::reviewBarsNameAndDivideEveryPartition() {
    const sak::PartitionDiskInfo disk = windowsSystemDiskFixture();
    constexpr int kBarWidth = 900;
    QCOMPARE(sak::partitionCopyTargetLabelsForTest(disk, disk.size_bytes, kBarWidth),
             (QStringList{QStringLiteral("EFI"),
                          QStringLiteral("MSR"),
                          QStringLiteral("C:"),
                          QStringLiteral("Recovery")}));

    // Four partitions, four runs of color along the source bar, a line of the color under the
    // bar between each two. Read above the labels, which can be white.
    QRect source_bar;
    QRect target_bar;
    const QImage drawn = sak::partitionCopyPreviewForTest(
        disk, disk.size_bytes * 2, kBarWidth, &source_bar, &target_bar);
    const int y = source_bar.top() + 2;
    const QColor base = QApplication::palette().color(QPalette::Base);
    QVERIFY2(segmentRunsAlong(drawn, source_bar, y, base) == 4,
             qPrintable(rowColours(drawn, source_bar, y, base)));

    // The target is twice the source: its last segment is free space, drawn in the map's gray.
    const QColor bar_free = drawn.pixelColor(target_bar.right() - 10, target_bar.top() + 2);
    sak::PartitionInventory inventory;
    inventory.disks = {withFreeSecondHalf(disk)};
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(inventory);
    panel.resize(1100, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();
    QWidget* map_free = nullptr;
    for (auto* segment : panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"))) {
        if (segment->property("colorRole").toString() == QStringLiteral("Unallocated")) {
            map_free = segment;
        }
    }
    QVERIFY(map_free != nullptr);
    const QImage map = map_free->grab().toImage();
    const QColor map_colour = map.pixelColor(map.width() / 2, sak::ui::kMarginSmall + 2);
    QCOMPARE(map_colour.name(), bar_free.name());

    // And the table names them as the bars do, not "*:".
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    panel.setTestInventoryForReview([&disk]() {
        sak::PartitionInventory named;
        named.disks = {disk};
        return named;
    }());
    QApplication::processEvents();
    const QStringList names = tableTexts(*table);
    for (const char* name : {"EFI", "MSR", "Recovery"}) {
        QVERIFY2(names.contains(QString::fromLatin1(name)), qPrintable(names.join(", ")));
    }
    QVERIFY2(!names.contains(QStringLiteral("*:")), qPrintable(names.join(", ")));
}

// Review 5 (RG7): the disk drawing was darkened for the light tab and its old drawing kept as the
// dark theme's, but the table, the action list, the menus and the disk map built QIcon(path) and
// so showed the light drawing on the dark theme (1.3-2.1:1). Each shows the theme's drawing, and
// changes with the theme.
void PartitionManagerPanelTests::theDiskDrawingFollowsTheTheme() {
    const auto light =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    const QString disk = QStringLiteral(":/icons/icons/icons8-pm-disk.svg");
    const QString disk_dark = QStringLiteral(":/icons/icons/icons8-pm-disk-dark.svg");
    QVERIFY(QFile::exists(disk_dark));
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    for (const auto mode : {sak::ui::AppThemeMode::Dark, sak::ui::AppThemeMode::Light}) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QApplication::processEvents();
        // Found again in each theme: the map and the table may be rebuilt meanwhile.
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        const QTableWidgetItem* disk_row = firstIconCell(*table, 0);
        QVERIFY2(disk_row != nullptr, "the disk row has no icon");
        QToolButton* link = toolButtonNamed(panel, QStringLiteral("Copy Disk Wizard"));
        QVERIFY2(link != nullptr, "no Copy Disk Wizard action");
        auto* tile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
        QVERIFY(tile != nullptr);
        const bool dark = mode == sak::ui::AppThemeMode::Dark;
        const QImage expected = smallIconImage(QIcon(dark ? disk_dark : disk));
        const char* theme = dark ? "dark" : "light";
        QVERIFY2(smallIconImage(disk_row->icon()) == expected, theme);
        QVERIFY2(smallIconImage(link->icon()) == expected, theme);
        QVERIFY2(contextMenuActionIcon(tile, QStringLiteral("Copy Disk Wizard")) == expected,
                 theme);
    }
    // The disk map's tile paints its icon itself, with nothing to read it back by: no icon the
    // panel shows is built straight from a path, every one goes through themedIcon. (The ribbon's
    // grayed Disabled drawing is made from a pixmap of its file; no ribbon icon has a dark one.)
    const QString source = readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    static const QRegularExpression kPlainIcon(
        QStringLiteral(R"(\bQIcon\((k\w+|\w*icon_path)\)(?!\.pixmap))"));
    const QRegularExpressionMatch plain = kPlainIcon.match(source);
    QVERIFY2(!plain.hasMatch(), qPrintable(plain.captured(0)));
}

void PartitionManagerPanelTests::diskMapContextMenuSelectsMatchingTargets() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    auto* table = panel.findChild<QTableWidget*>();
    auto* diskTile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY2(table != nullptr, "Partition table should exist");
    QVERIFY2(diskTile != nullptr, "Disk-map disk tile should exist");

    sendContextMenu(diskTile);
    QCOMPARE(table->currentRow(), 0);

    auto* segment = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY2(segment != nullptr, "Disk-map partition segment should exist");
    sendContextMenu(segment);
    QCOMPARE(table->currentRow(), 1);
}

namespace {

/// The panel's disk and partition table, by the name a screen reader gives it.
QTableWidget* diskTable(const QWidget& panel) {
    for (auto* table : panel.findChildren<QTableWidget*>()) {
        if (table->accessibleName() == QStringLiteral("Disk and partition table")) {
            return table;
        }
    }
    return nullptr;
}

QString focusName(const QWidget* widget) {
    if (widget == nullptr) {
        return QStringLiteral("(nothing)");
    }
    return QStringLiteral("%1 \"%2\"")
        .arg(QString::fromLatin1(widget->metaObject()->className()),
             widget->accessibleName().isEmpty() ? widget->objectName() : widget->accessibleName());
}

/// Where Tab (Shift+Tab when @p backwards) took the keyboard focus, press by press, until it
/// reached @p target or @p presses ran out; and whether each stop was @p bar or inside @p panel.
struct TabWalk {
    bool reached{false};
    bool stayed{true};
    QStringList path;
};

TabWalk tabUntil(
    const QWidget* target, const QWidget* panel, const QWidget* bar, bool backwards, int presses) {
    TabWalk walk;
    for (int press = 0; press < presses; ++press) {
        QWidget* from = QApplication::focusWidget();
        if (from == nullptr) {
            walk.path.append(focusName(nullptr));
            return walk;
        }
        QTest::keyClick(from, Qt::Key_Tab, backwards ? Qt::ShiftModifier : Qt::NoModifier);
        const QWidget* now = QApplication::focusWidget();
        walk.path.append(focusName(now));
        if (now != bar && (now == nullptr || !panel->isAncestorOf(now))) {
            walk.stayed = false;
        }
        if (now == target) {
            walk.reached = true;
            return walk;
        }
    }
    return walk;
}

/// The panel as the main window holds it: a page of a tab widget, shown and active.
struct HostedPanel {
    QTabWidget tabs;
    sak::PartitionManagerPanel* panel{nullptr};
    QTableWidget* table{nullptr};

    HostedPanel() {
        panel = new sak::PartitionManagerPanel;
        panel->setTestInventoryForReview(applyReviewInventoryFixture());
        tabs.addTab(panel, QStringLiteral("Partition Manager"));
        tabs.resize(1280, 800);
        tabs.show();
        table = diskTable(*panel);
    }
    ~HostedPanel() = default;
    HostedPanel(const HostedPanel&) = delete;
    HostedPanel& operator=(const HostedPanel&) = delete;
    HostedPanel(HostedPanel&&) = delete;
    HostedPanel& operator=(HostedPanel&&) = delete;
};

constexpr int kTabStopBound = 200;

/// The texts of the menu that opens while @p open runs, which is then closed.
template <typename Open>
QStringList menuOpenedBy(Open open) {
    QStringList texts;
    QTimer::singleShot(0, [&texts]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        for (const auto* action : menu->actions()) {
            if (!action->isSeparator()) {
                texts.append(action->text());
            }
        }
        menu->close();
    });
    open();
    QApplication::processEvents();
    flushDeferredDeletes();
    return texts;
}

}  // namespace

// The disk table is the keyboard route through the disks and partitions the map draws (the
// coordinator, after testpc1 and testpc2, 2026-11-13). Tab and Shift+Tab reach it from the main
// tab bar and from every control in the panel, and never leave the panel on the way.
void PartitionManagerPanelTests::keyboardReachesTheDiskTableFromEveryControl() {
    HostedPanel host;
    QVERIFY(QTest::qWaitForWindowActive(&host.tabs));
    QVERIFY(host.table != nullptr);
    QWidget* bar = host.tabs.tabBar();
    QList<QWidget*> starts{bar};
    for (auto* widget : host.panel->findChildren<QWidget*>()) {
        if (widget->isVisibleTo(&host.tabs) && widget->isEnabled() &&
            (widget->focusPolicy() & Qt::TabFocus) == Qt::TabFocus && widget != host.table) {
            starts.append(widget);
        }
    }
    QVERIFY(starts.size() > 1);
    for (QWidget* start : starts) {
        for (const bool backwards : {false, true}) {
            start->setFocus(Qt::TabFocusReason);
            QTRY_VERIFY(start->hasFocus());
            const TabWalk walk = tabUntil(host.table, host.panel, bar, backwards, kTabStopBound);
            QVERIFY2(walk.reached && walk.stayed,
                     qPrintable(
                         QStringLiteral("%1 from %2: %3")
                             .arg(backwards ? QStringLiteral("Shift+Tab") : QStringLiteral("Tab"),
                                  focusName(start),
                                  walk.path.join(QStringLiteral(" > ")))));
        }
    }
}

// Tab moves on from the table, not along a row's seven cells, and Shift+Tab comes back to it at
// the same row; the arrow keys move between rows.
void PartitionManagerPanelTests::tabMovesOnFromTheDiskTableAndBack() {
    HostedPanel host;
    QVERIFY(QTest::qWaitForWindowActive(&host.tabs));
    QVERIFY(host.table != nullptr);
    host.table->setFocus(Qt::TabFocusReason);
    QTRY_VERIFY(host.table->hasFocus());
    host.table->setCurrentCell(0, 0);
    QTest::keyClick(host.table, Qt::Key_Down);
    QCOMPARE(host.table->currentRow(), 1);
    QTest::keyClick(host.table, Qt::Key_Tab);
    QWidget* next = QApplication::focusWidget();
    QVERIFY2(next != host.table && next != nullptr && host.panel->isAncestorOf(next),
             qPrintable(focusName(next)));
    QTest::keyClick(next, Qt::Key_Tab, Qt::ShiftModifier);
    QCOMPARE(QApplication::focusWidget(), host.table);
    QCOMPARE(host.table->currentRow(), 1);
}

// testpc1: after a click on a disk map tile the focus stayed on "Partition disk map", and Tab went
// Log > Disk 0 tile > Disk 0 partition 1, never to the table: the map is drawn again for every
// selection, so the clicked tile was deleted with the focus on it, and the new tiles came at the
// end of the tab order. Nothing in the map takes the focus now; a click on a tile or a segment,
// wherever the focus was (the tab bar, testpc2; a control in the panel), and a tile's menu
// closing, give it to the table at the row selected, and Tab goes on from there in the panel.
void PartitionManagerPanelTests::mapClickGivesTheDiskTableTheKeyboard() {
    HostedPanel host;
    QVERIFY(QTest::qWaitForWindowActive(&host.tabs));
    QVERIFY(host.table != nullptr);
    auto* map = host.panel->findChild<QScrollArea*>();
    for (auto* scroll : host.panel->findChildren<QScrollArea*>()) {
        if (scroll->accessibleName() == QStringLiteral("Partition disk map")) {
            map = scroll;
        }
    }
    QVERIFY(map != nullptr && map->accessibleName() == QStringLiteral("Partition disk map"));
    QCOMPARE(map->focusPolicy(), Qt::NoFocus);
    for (const auto* name : {"partitionDiskMapDiskTile", "partitionDiskMapSegment"}) {
        for (const auto* piece : host.panel->findChildren<QWidget*>(QString::fromLatin1(name))) {
            QCOMPARE(piece->focusPolicy(), Qt::NoFocus);
        }
    }

    QWidget* bar = host.tabs.tabBar();
    auto* ribbon_button = findToolButtonByName(host.panel, QStringLiteral("Resize/Move Partition"));
    QVERIFY(ribbon_button != nullptr);
    struct Click {
        QWidget* focus_before;
        const char* piece;
        int row;
    };
    for (const Click& click : {Click{bar, "partitionDiskMapSegment", 1},
                               Click{ribbon_button, "partitionDiskMapDiskTile", 0},
                               Click{bar, "partitionDiskMapDiskTile", 0}}) {
        click.focus_before->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(click.focus_before->hasFocus());
        auto* piece = host.panel->findChild<QWidget*>(QString::fromLatin1(click.piece));
        QVERIFY(piece != nullptr);
        QTest::mouseClick(piece, Qt::LeftButton, Qt::NoModifier, piece->rect().center());
        flushDeferredDeletes();
        QCOMPARE(QApplication::focusWidget(), host.table);
        QCOMPARE(host.table->currentRow(), click.row);
        QTest::keyClick(host.table, Qt::Key_Tab);
        QWidget* next = QApplication::focusWidget();
        QVERIFY2(next != nullptr && host.panel->isAncestorOf(next), qPrintable(focusName(next)));
        QTest::keyClick(next, Qt::Key_Tab, Qt::ShiftModifier);
        QCOMPARE(QApplication::focusWidget(), host.table);
    }

    // A tile's menu, opened and closed without a choice, leaves the keyboard at the table too.
    bar->setFocus(Qt::TabFocusReason);
    QTRY_VERIFY(bar->hasFocus());
    auto* segment = host.panel->findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY(segment != nullptr);
    const QStringList actions = menuOpenedBy([segment]() {
        const QPoint point = segment->rect().center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, point, segment->mapToGlobal(point));
        QApplication::sendEvent(segment, &event);
    });
    QVERIFY(!actions.isEmpty());
    // The window's own keyboard focus: a closed menu can leave no window active offscreen.
    QCOMPARE(host.tabs.focusWidget(), host.table);
    QCOMPARE(host.table->currentRow(), 1);
}

// Shift+F10 and the Menu key on a row of the table open the menu a right-click on that row opens,
// for the current row; so does Windows' own keyboard menu request, whatever position it names.
void PartitionManagerPanelTests::keyboardOpensTheRowMenuARightClickOpens() {
    HostedPanel host;
    QVERIFY(QTest::qWaitForWindowActive(&host.tabs));
    QVERIFY(host.table != nullptr);
    for (const int row : {0, 1}) {
        const QRect cell = host.table->visualItemRect(host.table->item(row, 0));
        const QStringList right_click = menuOpenedBy([&host, cell]() {
            QContextMenuEvent event(QContextMenuEvent::Mouse,
                                    cell.center(),
                                    host.table->viewport()->mapToGlobal(cell.center()));
            QApplication::sendEvent(host.table->viewport(), &event);
        });
        QVERIFY2(right_click.contains(QStringLiteral("Properties")),
                 qPrintable(right_click.join(QStringLiteral(", "))));
        QCOMPARE(host.table->currentRow(), row);

        // A closed menu can leave no window active on the offscreen platform.
        host.tabs.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&host.tabs));
        host.table->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(host.table->hasFocus());
        QCOMPARE(menuOpenedBy(
                     [&host]() { QTest::keyClick(host.table, Qt::Key_F10, Qt::ShiftModifier); }),
                 right_click);
        QCOMPARE(menuOpenedBy([&host]() { QTest::keyClick(host.table, Qt::Key_Menu); }),
                 right_click);
        const QRect other = host.table->visualItemRect(host.table->item(1 - row, 0));
        QCOMPARE(menuOpenedBy([&host, other]() {
                     QContextMenuEvent event(QContextMenuEvent::Keyboard,
                                             other.center(),
                                             host.table->mapToGlobal(other.center()));
                     QApplication::sendEvent(host.table, &event);
                 }),
                 right_click);
        QCOMPARE(host.table->currentRow(), row);
        QCOMPARE(host.tabs.focusWidget(), host.table);
    }
}

void PartitionManagerPanelTests::contextMenuOmitsRibbonAndQueueControls() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    auto* diskTile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY2(diskTile != nullptr, "Disk-map disk tile should exist");
    const QStringList actions = contextMenuActionTexts(diskTile);
    QVERIFY2(actions.contains(QStringLiteral("Migrate OS to SSD/HDD Wizard")),
             "Target menu should still contain disk actions");

    const QStringList forbidden{QStringLiteral("Scan Disks"),
                                QStringLiteral("Refresh Disks"),
                                QStringLiteral("Apply Pending Changes"),
                                QStringLiteral("Dry Run Pending Changes"),
                                QStringLiteral("Cancel Running Operation"),
                                QStringLiteral("Undo"),
                                QStringLiteral("Redo"),
                                QStringLiteral("Discard")};
    for (const auto& text : forbidden) {
        QVERIFY2(!actions.contains(text),
                 qPrintable(QStringLiteral("Context menu should not contain %1").arg(text)));
    }
}

// Review 3 (testpc1): Convert Dynamic Disk to Basic was offered for a basic MBR disk with one
// volume, and its dialog went on as if the disk were dynamic ("I understand this will delete the
// dynamic volume and rebuild it as basic"). The ribbon, the disk menu and the action itself refuse
// a basic disk, and say why; the dynamic disk of the same shape is still offered
// (queueMetadataActions).
void PartitionManagerPanelTests::convertDynamicToBasicRefusesABasicDisk() {
    const QString action = QStringLiteral("Convert Dynamic Disk to Basic");
    const QString why = QStringLiteral("Disk 0 is a basic disk, so there is nothing to convert.");
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(metadataRebuildInventoryFixture(false));
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(0);
    QApplication::processEvents();

    auto* button = findToolButtonByName(&panel, action);
    QVERIFY2(button != nullptr, qPrintable(action));
    QVERIFY(!button->isEnabled());
    QVERIFY2(button->toolTip().startsWith(why), qPrintable(button->toolTip()));

    auto* diskTile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY2(diskTile != nullptr, "Disk-map disk tile should exist");
    const auto states = contextMenuActionStates(diskTile);
    QVERIFY2(states.contains(action), "The disk menu should still list the action");
    QVERIFY2(!states.value(action), "The disk menu offered the action for a basic disk");

    // Reached anyway (a stale menu, a shortcut): a warning, never the conversion dialog.
    QString shown;
    QString shown_class;
    const ScopedModalInspection inspection([&]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (modal == nullptr) {
            return;
        }
        shown_class = QString::fromLatin1(modal->metaObject()->className());
        if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            shown = box->text();
        }
        modal->close();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onConvertDynamicDiskToBasic", Qt::DirectConnection));
    QApplication::processEvents();
    flushDeferredDeletes();
    QCOMPARE(shown_class, QStringLiteral("QMessageBox"));
    QVERIFY2(shown.startsWith(why), qPrintable(shown));
    auto* queue = panel.findChild<QListWidget*>();
    QVERIFY2(queue != nullptr, "Pending operation queue should exist");
    QCOMPARE(queue->count(), 0);
}

// A scan that stopped did not find nothing: the panel says it did not finish, and why.
void PartitionManagerPanelTests::aScanThatDidNotFinishSaysSo() {
    sak::PartitionManagerPanel panel;
    QSignalSpy status(&panel, &sak::PartitionManagerPanel::statusMessage);
    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("unfinished-scan-layout");
    inventory.scan_did_not_finish = true;
    inventory.warnings = {QStringLiteral(
        "The disk scan did not finish: no progress for 30 s (last step: disk 2 of 5)")};
    panel.setTestInventoryForReview(inventory);
    QApplication::processEvents();
    const QString why = QStringLiteral(
        "The disk scan did not finish: no progress for 30 s (last step: disk 2 of 5). Click Scan "
        "Disks to try again.");
    int shown = 0;
    int wrong = 0;
    for (const auto* label : panel.findChildren<QLabel*>()) {
        shown += label->text() == why ? 1 : 0;
        wrong += label->text().contains(QStringLiteral("found no disks")) ? 1 : 0;
    }
    QVERIFY2(shown >= 2, "The disk map and the table should both say it did not finish");
    QCOMPARE(wrong, 0);
    const bool said = std::ranges::any_of(status, [&why](const QList<QVariant>& args) {
        return args.at(0).toString() == why;
    });
    QVERIFY2(said, "The status bar should say it did not finish");
}

// A slow scan shows it is still moving: which disk it is on, of how many.
void PartitionManagerPanelTests::aScanShowsWhichDiskItIsOn() {
    using namespace std::chrono_literals;
    sak::PartitionManagerPanel panel;
    QSignalSpy status(&panel, &sak::PartitionManagerPanel::statusMessage);
    std::atomic_bool release{false};
    const auto inventory = applyReviewInventoryFixture();
    panel.setTestInventoryScannerWithProgressForReview(
        [&release, inventory](const sak::CancelCheck&,
                              const sak::InventoryScanProgressCallback& on_progress) {
            on_progress({.disk = 1, .disks = 3});
            std::this_thread::sleep_for(100ms);
            on_progress({.disk = 2, .disks = 3});
            const auto deadline = std::chrono::steady_clock::now() + 20s;
            while (!release.load() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(10ms);
            }
            return sak::StorageInventoryScanResult{.inventory = inventory, .cancelled = false};
        });
    auto* scan = findToolButtonByName(&panel, QStringLiteral("Scan Disks"));
    QVERIFY2(scan != nullptr, "Scan Disks should exist");
    pressAction(scan);
    const QString expected = QStringLiteral("Scanning disk 2 of 3");
    const auto saidIt = [&status, &expected]() {
        return std::ranges::any_of(status, [&expected](const QList<QVariant>& args) {
            return args.at(0).toString() == expected;
        });
    };
    QTRY_VERIFY_WITH_TIMEOUT(saidIt(), 10'000);
    const auto overlays = panel.findChildren<sak::ui::ViewEmptyState*>();
    const bool over_the_table =
        std::ranges::any_of(overlays, [&expected](const sak::ui::ViewEmptyState* overlay) {
            return overlay->overlayText() == expected;
        });
    release.store(true);
    QVERIFY2(over_the_table, "The table's scanning message should say which disk");
    QTRY_VERIFY_WITH_TIMEOUT(scan->isEnabled(), 10'000);
}

// Review 3: a scan that timed out showed "No disks to map - click Scan Disks" and "Ready", like a
// PC with no disks; "Process timed out" went only to the Log.
void PartitionManagerPanelTests::aScanThatFoundNoDisksSaysWhy() {
    sak::PartitionManagerPanel panel;
    QSignalSpy status(&panel, &sak::PartitionManagerPanel::statusMessage);
    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("failed-scan-layout");
    inventory.warnings = {QStringLiteral("Process timed out")};
    panel.setTestInventoryForReview(inventory);
    QApplication::processEvents();
    const QString why = QStringLiteral(
        "The disk scan found no disks: Process timed out. Click Scan Disks to try "
        "again.");
    int shown = 0;
    for (const auto* label : panel.findChildren<QLabel*>()) {
        shown += label->text() == why ? 1 : 0;
    }
    QVERIFY2(shown >= 2, "The disk map and the table should both say why");
    const bool said = std::ranges::any_of(status, [&why](const QList<QVariant>& args) {
        return args.at(0).toString() == why;
    });
    QVERIFY2(said, "The status bar should say why");

    // A PC whose scan finished and found nothing still reads as before.
    sak::PartitionInventory none;
    none.layout_hash = QStringLiteral("no-disks-layout");
    panel.setTestInventoryForReview(none);
    QApplication::processEvents();
    // The map's old placeholder goes by deleteLater, which no event loop runs here.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    int plain = 0;
    for (const auto* label : panel.findChildren<QLabel*>()) {
        QVERIFY(label->text() != why);
        plain += label->text() == QStringLiteral("No disks to map - click Scan Disks") ? 1 : 0;
    }
    QCOMPARE(plain, 1);
}

// Review 3 (testpc1): on the 256 GB Disk 1 the Before/After bars showed only D: and the free space;
// the 3 GB E: and 2 GB F: were too thin to see, so a queued delete of F: did not show.
void PartitionManagerPanelTests::smallPartitionsStayVisibleInTheBars() {
    constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    const QVector<uint64_t> sizes{
        16ULL * 1024ULL * 1024ULL, 32 * kGiB, 3 * kGiB, 2 * kGiB, 201 * kGiB};
    const auto spans = sak::partitionSegmentSpansForTest(sizes, 600);
    QCOMPARE(spans.size(), sizes.size());
    int previous_end = 0;
    for (const auto& [left, width] : spans) {
        QVERIFY2(width >= 24, qPrintable(QStringLiteral("a segment %1 px wide").arg(width)));
        QCOMPARE(left, previous_end);
        previous_end = left + width;
    }
    QVERIFY2(std::abs(previous_end - 600) <= 1, qPrintable(QString::number(previous_end)));
    // The big ones keep their order of size.
    QVERIFY(spans.at(4).second > spans.at(1).second);
    // A bar too narrow for every minimum still fits its segments.
    const auto narrow = sak::partitionSegmentSpansForTest(sizes, 60);
    QCOMPARE(narrow.last().first + narrow.last().second, 60);
}

// Review 3 (Copy Disk): copying an 8 GB disk to an 8 TB one, the Target bar drew the copy as a
// 24 px sliver per partition with no name, then "Unallocated". It names the copy as one segment.
// A target near the source's size still shows the copied partitions one by one.
void PartitionManagerPanelTests::copyDiskTargetBarNamesTheCopy() {
    constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    sak::PartitionDiskInfo source;
    source.disk_number = sak::DiskNumber{1};
    source.partition_style = QStringLiteral("GPT");
    uint64_t offset = kTestMegabyteBytes;
    for (const auto& [letter, bytes] :
         {std::pair{QStringLiteral("E"), 3 * kGiB}, std::pair{QStringLiteral("F"), 2 * kGiB}}) {
        sak::PartitionVolumeInfo volume;
        volume.drive_letter = letter;
        volume.file_system = QStringLiteral("NTFS");
        volume.total_bytes = bytes;
        sak::PartitionInfoEx partition;
        partition.disk_number = source.disk_number;
        partition.partition_number =
            sak::PartitionNumber{static_cast<uint32_t>(source.partitions.size() + 1)};
        partition.offset_bytes = offset;
        partition.size_bytes = bytes;
        partition.volume = volume;
        source.partitions.append(partition);
        offset += bytes;
    }
    // The rig's free space after F:, as on the capture VM.
    sak::UnallocatedRegion free_space;
    free_space.offset_bytes = offset;
    free_space.size_bytes = 3 * kGiB;
    source.unallocated_regions.append(free_space);
    source.size_bytes = 8 * kGiB;
    constexpr int kBarWidth = 480;

    const QStringList onto_8tb =
        sak::partitionCopyTargetLabelsForTest(source, 8000ULL * kGiB, kBarWidth);
    QCOMPARE(onto_8tb,
             (QStringList{QStringLiteral("Copy of Disk 1"), QStringLiteral("Unallocated")}));

    const QStringList onto_same_size =
        sak::partitionCopyTargetLabelsForTest(source, 8 * kGiB, kBarWidth);
    QCOMPARE(
        onto_same_size,
        (QStringList{QStringLiteral("E:"), QStringLiteral("F:"), QStringLiteral("Unallocated")}));
}

// Review 4 (RG5): the Copy Disk and Migrate OS bars printed "*:" for every partition without a
// letter, which the 24 px floor gave the EFI and MSR slivers room for. They name what each is, as
// the Apply review does, and a letterless data partition by its number.
void PartitionManagerPanelTests::reviewBarsNamePartitionsWithoutALetter() {
    constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    sak::PartitionDiskInfo source;
    source.disk_number = sak::DiskNumber{1};
    source.partition_style = QStringLiteral("GPT");
    uint64_t offset = kTestMegabyteBytes;
    // Equal sizes, so every segment has room for its name on the bar.
    for (const auto& [letter, role] : {std::pair{QString(), 1},
                                       std::pair{QString(), 2},
                                       std::pair{QStringLiteral("C"), 0},
                                       std::pair{QString(), 3},
                                       std::pair{QString(), 0}}) {
        sak::PartitionInfoEx partition;
        partition.disk_number = source.disk_number;
        partition.partition_number =
            sak::PartitionNumber{static_cast<uint32_t>(source.partitions.size() + 1)};
        partition.offset_bytes = offset;
        partition.size_bytes = 2 * kGiB;
        partition.is_efi = role == 1;
        partition.is_msr = role == 2;
        partition.is_recovery = role == 3;
        if (!letter.isEmpty()) {
            sak::PartitionVolumeInfo volume;
            volume.drive_letter = letter;
            volume.file_system = QStringLiteral("NTFS");
            volume.total_bytes = partition.size_bytes;
            partition.volume = volume;
        }
        source.partitions.append(partition);
        offset += partition.size_bytes;
    }
    source.size_bytes = offset;
    constexpr int kBarWidth = 1200;
    const QStringList labels = sak::partitionCopyTargetLabelsForTest(source, offset, kBarWidth);
    QCOMPARE(labels,
             (QStringList{QStringLiteral("EFI"),
                          QStringLiteral("MSR"),
                          QStringLiteral("C:"),
                          QStringLiteral("Recovery"),
                          QStringLiteral("Partition 5")}));
}

// Review 4 (Y20): the File Types tab said "File type" on every row, and Largest Files "File".
void PartitionManagerPanelTests::spaceAnalyzerHidesATypeColumnWithOneValue() {
    QVERIFY(sak::partitionSpaceAnalyzerTypeColumnHiddenForTest(
        {QStringLiteral("File type"), QStringLiteral("File type")}));
    QVERIFY(!sak::partitionSpaceAnalyzerTypeColumnHiddenForTest(
        {QStringLiteral("Folder"), QStringLiteral("File")}));
}

// Review 4 (Y20): a Copy Partition target with no size of its own (a raw device or an image
// file) said "Target size: custom/unknown" on the review page.
void PartitionManagerPanelTests::aCopyTargetWithNoSizeSaysWhatItTakes() {
    QCOMPARE(sak::partitionCopyTargetSizeTextForTest(0), QStringLiteral("as large as the source"));
    QCOMPARE(sak::partitionCopyTargetSizeTextForTest(1'073'741'824ULL),
             sak::formatPartitionBytes(1'073'741'824ULL));
}

void PartitionManagerPanelTests::diskMapSegmentsSelectMatchingTableRows() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    QCOMPARE(table->currentRow(), -1);

    auto* segment = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY2(segment != nullptr, "Disk map should render a partition segment");
    const QPoint segmentCenter = segment->rect().center();
    sendMouse(segment, QEvent::MouseButtonPress, segmentCenter, Qt::LeftButton, Qt::LeftButton);
    sendMouse(segment, QEvent::MouseButtonRelease, segmentCenter, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    flushDeferredDeletes();
    QCOMPARE(table->currentRow(), 1);

    auto selectedSegments = panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    const auto selectedAfterMapClick =
        std::count_if(selectedSegments.cbegin(), selectedSegments.cend(), [](const QWidget* item) {
            return item->property("selected").toBool();
        });
    QCOMPARE(selectedAfterMapClick, 1);

    table->selectRow(0);
    QApplication::processEvents();
    flushDeferredDeletes();
    selectedSegments = panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    const auto selectedAfterDiskRow =
        std::count_if(selectedSegments.cbegin(), selectedSegments.cend(), [](const QWidget* item) {
            return item->property("selected").toBool();
        });
    QCOMPARE(selectedAfterDiskRow, 0);
}

void PartitionManagerPanelTests::redoButtonEnablesOnlyAfterUndo() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());

    auto* undo = findToolButtonByName(&panel, QStringLiteral("Undo"));
    auto* redo = findToolButtonByName(&panel, QStringLiteral("Redo"));
    QVERIFY2(undo != nullptr, "Undo ribbon button should exist");
    QVERIFY2(redo != nullptr, "Redo ribbon button should exist");
    QVERIFY(!redo->isEnabled());

    sak::PartitionTarget target;
    target.kind = sak::PartitionTargetKind::Disk;
    target.disk_number = sak::DiskNumber{0};
    panel.queueTestOperationForReview(sak::PartitionOperationType::OptimizeSsd, target);
    QApplication::processEvents();
    QVERIFY(undo->isEnabled());
    QVERIFY(!redo->isEnabled());

    undo->click();
    QApplication::processEvents();
    QVERIFY(!undo->isEnabled());
    QVERIFY(redo->isEnabled());

    redo->click();
    QApplication::processEvents();
    QVERIFY(undo->isEnabled());
    QVERIFY(!redo->isEnabled());
}

void PartitionManagerPanelTests::diskMapRendersTypeColorInsideNeutralShell() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();

    auto* segment = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY2(segment != nullptr, "Disk map should render a partition segment");
    const QImage image = segment->grab().toImage();
    QVERIFY2(image.width() > 30 && image.height() > 30,
             "Rendered segment should have measurable pixels");

    const QColor inner = averageColor(image,
                                      QRect(image.width() / 4, sak::ui::kMarginSmall + 4, 8, 8));
    const QColor outer = averageColor(image, QRect(4, image.height() / 2, 6, 6));
    QVERIFY2(chroma(inner) > chroma(outer) + 30,
             "Partition type color should be in the inner usage bar, not the neutral shell");
    QCOMPARE(segment->property("outerColorRole").toString(), QStringLiteral("Neutral"));
    QCOMPARE(segment->property("innerColorRole").toString(), QStringLiteral("GPT/Primary"));
}

void PartitionManagerPanelTests::bottomDiskMapCanResizeIntoTableSpace() {
    sak::PartitionManagerPanel panel;

    const auto splitters = panel.findChildren<QSplitter*>();
    const auto hasVerticalWorkspaceSplitter =
        std::any_of(splitters.cbegin(), splitters.cend(), [](const QSplitter* splitter) {
            return splitter->orientation() == Qt::Vertical && splitter->count() >= 2 &&
                   !splitter->childrenCollapsible();
        });
    QVERIFY(hasVerticalWorkspaceSplitter);
}

void PartitionManagerPanelTests::finalApplyReviewContainsLayoutDiff() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    sak::PartitionTarget target;
    target.kind = sak::PartitionTargetKind::Disk;
    target.disk_number = sak::DiskNumber{0};
    panel.queueTestOperationForReview(sak::PartitionOperationType::SurfaceTest, target);

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Apply review dialog should open");
        auto* preview =
            dialog->findChild<QWidget*>(QStringLiteral("partitionApplyLayoutDiffPreview"));
        QVERIFY2(preview != nullptr,
                 "Final Apply review should contain before and after layout diff");
        QCOMPARE(preview->accessibleName(),
                 QStringLiteral("Queued partition layout before and after preview"));
        QVERIFY(preview->minimumHeight() > 0);
        inspected = true;
        dialog->reject();
    });

    QVERIFY(!panel.showApplyReviewDialogForTest());
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::applyReviewRejectsQueueMutation() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    sak::PartitionTarget target;
    target.kind = sak::PartitionTargetKind::Disk;
    target.disk_number = sak::DiskNumber{0};
    panel.queueTestOperationForReview(sak::PartitionOperationType::SurfaceTest, target);

    bool mutated = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Apply review dialog should open");
        panel.queueTestOperationForReview(sak::PartitionOperationType::OptimizeSsd, target);
        mutated = true;
        QTimer::singleShot(0, []() {
            if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warning->accept();
            }
        });
        dialog->accept();
    });

    QVERIFY(!panel.showApplyReviewDialogForTest());
    QVERIFY(mutated);
    QCOMPARE(panel.testQueuedOperationsForReview().size(), 2);
}

void PartitionManagerPanelTests::applyPreviewPreservesTrailingFreeSpan() {
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.size_bytes = 1000;
    disk.unallocated_regions.append({sak::DiskNumber{0}, 100, 900});

    sak::PartitionOperation operation;
    operation.type = sak::PartitionOperationType::Create;
    operation.target.kind = sak::PartitionTargetKind::Unallocated;
    operation.target.disk_number = disk.disk_number;
    operation.target.offset_bytes = 300;
    operation.payload.insert(QStringLiteral("size_bytes"), QStringLiteral("200"));

    const QJsonArray segments = sak::partitionApplyPreviewSegmentsForTest(disk, {operation});
    QCOMPARE(segments.size(), 3);
    QCOMPARE(segments.at(0).toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("200"));
    QCOMPARE(segments.at(1).toObject().value(QStringLiteral("label")).toString(),
             QStringLiteral("New"));
    QCOMPARE(segments.at(1).toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("200"));
    QCOMPARE(segments.at(2).toObject().value(QStringLiteral("offset")).toString(),
             QStringLiteral("500"));
    QCOMPARE(segments.at(2).toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("500"));
}

// UI review F14, dark review DF5: the before/after bars drew partitions in a neon green no token
// names and free space in a palette shade that went pale in dark, under labels in the palette's
// text color, which vanished on it. They use the disk map's colors, and labels that read.
void PartitionManagerPanelTests::applyPreviewUsesTheMapColoursAndReadableLabels() {
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.size_bytes = 1000;
    sak::PartitionInfoEx data;
    data.disk_number = sak::DiskNumber{0};
    data.partition_number = sak::PartitionNumber{1};
    data.offset_bytes = 0;
    data.size_bytes = 300;
    disk.partitions.append(data);
    disk.unallocated_regions.append({sak::DiskNumber{0}, 300, 700});
    // A new partition is drawn in the full partition color, the case where white read 3.3:1.
    sak::PartitionOperation create;
    create.type = sak::PartitionOperationType::Create;
    create.target.kind = sak::PartitionTargetKind::Unallocated;
    create.target.disk_number = disk.disk_number;
    create.target.offset_bytes = 300;
    create.payload.insert(QStringLiteral("size_bytes"), QStringLiteral("200"));
    for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QJsonArray segments = sak::partitionApplyPreviewSegmentsForTest(disk, {});
        for (const auto& changed : sak::partitionApplyPreviewSegmentsForTest(disk, {create})) {
            segments.append(changed);
        }
        QVERIFY(!segments.isEmpty());
        for (const auto& value : segments) {
            const QJsonObject segment = value.toObject();
            const QString color = segment.value(QStringLiteral("color")).toString();
            QVERIFY2(color == QStringLiteral("#2a97cf") || color == QStringLiteral("#464e58"),
                     qPrintable(color));
            const QColor fill(segment.value(QStringLiteral("fill")).toString());
            const QColor label(segment.value(QStringLiteral("label_color")).toString());
            // WCAG AA for text. A lightness gap alone passed white on the blue fill at 3.3:1.
            QVERIFY2(wcagContrast(fill, label) >= kWcagTextContrast,
                     qPrintable(QStringLiteral("label %1 on %2: %3:1")
                                    .arg(label.name(), fill.name())
                                    .arg(wcagContrast(fill, label), 0, 'f', 2)));
        }
    }
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
}

void PartitionManagerPanelTests::applyPreviewRefusesOverflowingFreeSpan() {
    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.size_bytes = kMaximum;
    disk.unallocated_regions.append({sak::DiskNumber{0}, kMaximum - 50, 100});

    sak::PartitionOperation operation;
    operation.type = sak::PartitionOperationType::Create;
    operation.target.kind = sak::PartitionTargetKind::Unallocated;
    operation.target.disk_number = disk.disk_number;
    operation.target.offset_bytes = kMaximum - 50;
    operation.payload.insert(QStringLiteral("size_bytes"), QStringLiteral("10"));

    const QJsonArray segments = sak::partitionApplyPreviewSegmentsForTest(disk, {operation});
    QCOMPARE(segments.size(), 1);
    QCOMPARE(segments.first().toObject().value(QStringLiteral("offset")).toString(),
             QString::number(kMaximum - 50));
    QCOMPARE(segments.first().toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("100"));
    QVERIFY(segments.first().toObject().value(QStringLiteral("unallocated")).toBool());
}

void PartitionManagerPanelTests::applyPreviewRefusesResizeSplitAndMergeOverflow() {
    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    sak::PartitionDiskInfo resize_disk;
    resize_disk.disk_number = sak::DiskNumber{0};
    resize_disk.size_bytes = kMaximum;
    sak::PartitionInfoEx resize_partition;
    resize_partition.disk_number = resize_disk.disk_number;
    resize_partition.partition_number = sak::PartitionNumber{1};
    resize_partition.offset_bytes = kMaximum - 100;
    resize_partition.size_bytes = 200;
    resize_disk.partitions.append(resize_partition);
    sak::PartitionOperation resize;
    resize.type = sak::PartitionOperationType::Resize;
    resize.target.kind = sak::PartitionTargetKind::Partition;
    resize.target.disk_number = resize_disk.disk_number;
    resize.target.partition_number = resize_partition.partition_number;
    resize.payload.insert(QStringLiteral("target_size_bytes"), QStringLiteral("50"));
    const auto resized = sak::partitionApplyPreviewSegmentsForTest(resize_disk, {resize});
    QCOMPARE(resized.size(), 1);
    QCOMPARE(resized.first().toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("200"));

    sak::PartitionDiskInfo split_disk = resize_disk;
    split_disk.partitions[0].offset_bytes = kMaximum - 100;
    split_disk.partitions[0].size_bytes = 200;
    sak::PartitionOperation split = resize;
    split.type = sak::PartitionOperationType::Split;
    split.target.size_bytes = 200;
    split.payload = {{QStringLiteral("first_size_bytes"), QStringLiteral("50")}};
    const auto split_segments = sak::partitionApplyPreviewSegmentsForTest(split_disk, {split});
    QCOMPARE(split_segments.size(), 1);
    QCOMPARE(split_segments.first().toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("200"));

    sak::PartitionDiskInfo merge_disk = resize_disk;
    merge_disk.partitions[0].offset_bytes = 0;
    merge_disk.partitions[0].size_bytes = kMaximum - 10;
    sak::PartitionInfoEx merge_source = merge_disk.partitions.first();
    merge_source.partition_number = sak::PartitionNumber{2};
    merge_source.offset_bytes = kMaximum - 10;
    merge_source.size_bytes = 20;
    merge_disk.partitions.append(merge_source);
    sak::PartitionOperation merge = resize;
    merge.type = sak::PartitionOperationType::Merge;
    merge.payload = {{QStringLiteral("source_partition_number"), QStringLiteral("2")}};
    const auto merged = sak::partitionApplyPreviewSegmentsForTest(merge_disk, {merge});
    QCOMPARE(merged.size(), 2);
    QCOMPARE(merged.at(0).toObject().value(QStringLiteral("bytes")).toString(),
             QString::number(kMaximum - 10));
    QCOMPARE(merged.at(1).toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("20"));
}

void PartitionManagerPanelTests::consumePreviewRefusesOverflowingFreeSpan() {
    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    const QJsonArray segments =
        sak::partitionConsumeFreeSpanForTest(kMaximum - 50, 100, kMaximum - 10, 60);
    QCOMPARE(segments.size(), 1);
    QCOMPARE(segments.first().toObject().value(QStringLiteral("offset")).toString(),
             QString::number(kMaximum - 50));
    QCOMPARE(segments.first().toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("100"));
}

void PartitionManagerPanelTests::consumePreviewRefusesOverflowingRequest() {
    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    const QJsonArray segments =
        sak::partitionConsumeFreeSpanForTest(0, kMaximum, kMaximum - 10, 60);
    QCOMPARE(segments.size(), 1);
    QCOMPARE(segments.first().toObject().value(QStringLiteral("offset")).toString(),
             QStringLiteral("0"));
    QCOMPARE(segments.first().toObject().value(QStringLiteral("bytes")).toString(),
             QString::number(kMaximum));

    const QJsonArray out_of_range = sak::partitionConsumeFreeSpanForTest(0, 1000, 900, 200);
    QCOMPARE(out_of_range.size(), 1);
    QCOMPARE(out_of_range.first().toObject().value(QStringLiteral("offset")).toString(),
             QStringLiteral("0"));
    QCOMPARE(out_of_range.first().toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("1000"));
}

void PartitionManagerPanelTests::consumePreviewPreservesNormalRemainders() {
    const QJsonArray segments = sak::partitionConsumeFreeSpanForTest(100, 900, 300, 200);
    QCOMPARE(segments.size(), 2);
    QCOMPARE(segments.at(0).toObject().value(QStringLiteral("offset")).toString(),
             QStringLiteral("100"));
    QCOMPARE(segments.at(0).toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("200"));
    QCOMPARE(segments.at(1).toObject().value(QStringLiteral("offset")).toString(),
             QStringLiteral("500"));
    QCOMPARE(segments.at(1).toObject().value(QStringLiteral("bytes")).toString(),
             QStringLiteral("500"));
}

void PartitionManagerPanelTests::clusterBackupIdentityFailsClosed() {
    const auto reset = qScopeGuard([]() { sak::setPartitionStorageDeviceFixturesForTest({}); });
    sak::PartitionVolumeInfo volume;
    volume.drive_letter = QStringLiteral("T");
    const auto assess = [&volume](const QString& path) {
        return sak::partitionClusterBackupAvailabilityForTest(path, volume);
    };

    sak::setPartitionStorageDeviceFixturesForTest(
        {{QStringLiteral("C:/Backup"), QStringLiteral("\\\\?\\Volume{TARGET}\\")},
         {QStringLiteral("E:/Alias"), QStringLiteral("\\\\?\\Volume{TARGET}\\")},
         {QStringLiteral("G:/DonorAlias"), QStringLiteral("\\\\?\\Volume{DONOR}\\")},
         {QStringLiteral("D:/Backup"), QStringLiteral("\\\\?\\Volume{OTHER}\\")}});
    QVERIFY(!assess(QStringLiteral("D:/Backup")).value(QStringLiteral("enabled")).toBool());
    QVERIFY(assess(QStringLiteral("D:/Backup"))
                .value(QStringLiteral("reason"))
                .toString()
                .contains(QStringLiteral("Source volume identity")));

    volume.volume_guid = QStringLiteral("\\\\?\\Volume{TARGET}");
    QVERIFY(!assess(QStringLiteral("Z:/Unknown")).value(QStringLiteral("enabled")).toBool());
    QVERIFY(assess(QStringLiteral("Z:/Unknown"))
                .value(QStringLiteral("reason"))
                .toString()
                .contains(QStringLiteral("Backup volume identity")));
    QVERIFY(!assess(QStringLiteral("C:/Backup")).value(QStringLiteral("enabled")).toBool());
    QVERIFY(assess(QStringLiteral("C:/Backup"))
                .value(QStringLiteral("reason"))
                .toString()
                .contains(QStringLiteral("would be erased")));
    QVERIFY(!assess(QStringLiteral("E:/Alias")).value(QStringLiteral("enabled")).toBool());
    QVERIFY(assess(QStringLiteral("D:/Backup")).value(QStringLiteral("enabled")).toBool());

    sak::PartitionVolumeInfo donor;
    donor.volume_guid = QStringLiteral("\\\\?\\Volume{DONOR}");
    const QVector<sak::PartitionVolumeInfo> protected_volumes{volume, donor};
    QVERIFY(!sak::partitionDestructiveBackupAvailabilityForTest(QStringLiteral("G:/DonorAlias"),
                                                                protected_volumes)
                 .value(QStringLiteral("enabled"))
                 .toBool());
    QVERIFY(sak::partitionDestructiveBackupAvailabilityForTest(QStringLiteral("D:/Backup"),
                                                               protected_volumes)
                .value(QStringLiteral("enabled"))
                .toBool());
}

void PartitionManagerPanelTests::restoreImagePinsContentBeforeApproval() {
    const QString source = readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    QVERIFY2(!source.isEmpty(), "partition manager source could not be read");
    const qsizetype function_start =
        source.indexOf(QStringLiteral("void PartitionManagerPanel::onRestoreImage()"));
    const qsizetype function_end = source.indexOf(
        QStringLiteral("QString PartitionManagerPanel::pinRestoreImageDigest"), function_start);
    QVERIFY(function_start >= 0 && function_end > function_start);
    const QString body = source.mid(function_start, function_end - function_start);
    const qsizetype pin = body.indexOf(QStringLiteral("pinRestoreImageDigest(path)"));
    const qsizetype approval = body.indexOf(QStringLiteral("showQuestionLogged("));
    QVERIFY2(pin >= 0 && approval > pin, "restore image content must be pinned before approval");
    QVERIFY(body.contains(QStringLiteral("SHA-256: %5")));
}

void PartitionManagerPanelTests::restoreImageQueuesConfirmedTarget() {
    const QString source = readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    QVERIFY2(!source.isEmpty(), "partition manager source could not be read");
    const qsizetype function_start =
        source.indexOf(QStringLiteral("void PartitionManagerPanel::onRestoreImage()"));
    const qsizetype function_end = source.indexOf(
        QStringLiteral("QString PartitionManagerPanel::pinRestoreImageDigest"), function_start);
    QVERIFY(function_start >= 0 && function_end > function_start);
    const QString body = source.mid(function_start, function_end - function_start);
    QVERIFY(body.contains(
        QStringLiteral("restoreImagePayload(*selected, path, image_size, source_sha256)")));
    QVERIFY(body.contains(QStringLiteral("expected_layout_hash,")));
    QVERIFY(!body.contains(
        QStringLiteral("queueOperation(PartitionOperationType::RestoreImage, payload)")));
}

// The GPT prompt's example GUID broke at a hyphen at the prompt's own width (446 px, the capture of
// 1db87df4). It is on a line of its own now, in a label that never wraps, so the dialog is never
// narrower than the GUID; its hyphens are plain (no U+2011 to go along with a copy), and the label
// can be selected to copy it.
void PartitionManagerPanelTests::typeIdPromptKeepsTheExampleGuidWhole() {
    sak::PartitionManagerPanel panel;
    auto inventory = modalTargetBindingInventoryFixture();
    inventory.disks[0].partition_style = QStringLiteral("GPT");
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();
    const QString guid = QStringLiteral("{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}");
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Type ID prompt should open");
        QVERIFY2(dialog->labelText().endsWith(QStringLiteral("\n") + guid),
                 qPrintable(dialog->labelText()));
        QVERIFY(!dialog->labelText().contains(QChar(0x2011)));
        QVERIFY(!dialog->labelText().contains(QChar(0x2060)));
        QLabel* label = nullptr;
        for (auto* candidate : dialog->findChildren<QLabel*>()) {
            if (candidate->text() == dialog->labelText()) {
                label = candidate;
            }
        }
        QVERIFY(label != nullptr);
        QVERIFY(label->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));
        // Never wrapped, so never broken at a hyphen: made as narrow as the capture (446 px), or
        // narrower, the dialog stays as wide as the GUID, whatever the font.
        QVERIFY(!label->wordWrap());
        const int guid_width = label->fontMetrics().horizontalAdvance(guid);
        for (const int width : {446, 200}) {
            dialog->resize(width, dialog->height());
            QApplication::processEvents();
            QVERIFY2(guid_width <= label->contentsRect().width(),
                     qPrintable(QStringLiteral("%1 px: %2 > %3")
                                    .arg(width)
                                    .arg(guid_width)
                                    .arg(label->contentsRect().width())));
        }
        inspected = true;
        dialog->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onSetPartitionTypeId", Qt::DirectConnection));
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::modalQueueBindsReviewedTarget() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(modalTargetBindingInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();

    bool accepted = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Hidden-state input dialog should open");
        table->selectRow(2);
        accepted = true;
        dialog->accept();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onSetPartitionHidden", Qt::DirectConnection));
    QVERIFY(accepted);
    const auto operations = panel.testQueuedOperationsForReview();
    QCOMPARE(operations.size(), 1);
    QCOMPARE(operations.first().target.partition_number.value(), uint32_t{1});
}

void PartitionManagerPanelTests::modalQueueRefusesChangedLayout() {
    sak::PartitionManagerPanel panel;
    const auto inventory = modalTargetBindingInventoryFixture();
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();
    QSignalSpy statuses(&panel, &sak::PartitionManagerPanel::statusMessage);

    const ScopedModalInspection inspection([&]() {
        auto changed = inventory;
        changed.layout_hash = QStringLiteral("changed-during-modal");
        panel.setTestInventoryForReview(changed);
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Hidden-state input dialog should remain open");
        dialog->accept();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onSetPartitionHidden", Qt::DirectConnection));
    QVERIFY(panel.testQueuedOperationsForReview().isEmpty());
    const QString refusal = QStringLiteral(
        "Disk inventory changed while the operation was being reviewed. Refresh and confirm it "
        "again.");
    QVERIFY(std::ranges::any_of(statuses, [&refusal](const auto& arguments) {
        return arguments.at(0).toString() == refusal;
    }));
}

void PartitionManagerPanelTests::cloneAndUsedScalingDoNotOverflow() const {
    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum, kMaximum, kMaximum), kMaximum);
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum, 100, kMaximum), uint64_t{100});
    QCOMPARE(sak::partitionUsedPercentForTest(kMaximum, kMaximum), 100);
    QCOMPARE(sak::partitionUsedPercentForTest(kMaximum, kMaximum - 1), 0);
}

void PartitionManagerPanelTests::scaledBytesDivisionBoundaries() const {
    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    constexpr uint64_t kHighBit = uint64_t{1} << (std::numeric_limits<uint64_t>::digits - 1);
    QCOMPARE(sak::partitionScaledBytesForTest(0, kMaximum, 1), uint64_t{0});
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum, 0, kMaximum), uint64_t{0});
    QCOMPARE(sak::partitionScaledBytesForTest(1, 1, 0), kMaximum);
    QCOMPARE(sak::partitionScaledBytesForTest(0, 0, 0), kMaximum);
    QCOMPARE(sak::partitionScaledBytesForTest(7, 5, 3), uint64_t{11});
    QCOMPARE(sak::partitionScaledBytesForTest(7, 5, 5), uint64_t{7});
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum, kMaximum, kMaximum), kMaximum);
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum - 1, kMaximum - 1, kMaximum - 1),
             kMaximum - 1);
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum - 1, kMaximum - 1, kMaximum), kMaximum - 2);
    // Expected floors independently calculated using arbitrary-precision integer arithmetic.
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum, kHighBit, kHighBit + 1), kMaximum - 2);
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum - 2, kHighBit + 3, kHighBit + 7),
             kMaximum - 10);
    QCOMPARE(sak::partitionScaledBytesForTest(kHighBit, 2, 2), kHighBit);
    QCOMPARE(sak::partitionScaledBytesForTest(kHighBit, 2, 1), kMaximum);
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum, kHighBit + 2, 2), kMaximum);
    // Product high limb equals divisor; the true quotient is exactly 2^64 and must saturate.
    QCOMPARE(sak::partitionScaledBytesForTest(kMaximum - 3, kMaximum - 3, kMaximum - 7), kMaximum);
}

void PartitionManagerPanelTests::customRawCloneTargetsMustExist() const {
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].partitions[0].volume->volume_guid = QStringLiteral("\\\\?\\Volume{TARGET}");
    const auto assess = [&inventory](const QString& path) {
        return sak::partitionCustomRawCloneBlockerForTest(inventory, path, 1);
    };
    QCOMPARE(sak::partitionStorageIdentityForTest(QStringLiteral("\\\\?\\Volume{TARGET}")),
             sak::partitionStorageIdentityForTest(QStringLiteral("\\\\.\\Volume{TARGET}")));
    QVERIFY(assess(QStringLiteral("\\\\.\\T:")).isEmpty());
    const QString volume_guid_blocker = assess(QStringLiteral("\\\\?\\Volume{TARGET}"));
    QVERIFY2(volume_guid_blocker.isEmpty(), qPrintable(volume_guid_blocker));
    QVERIFY(assess(QStringLiteral("\\\\?\\PhysicalDrive0")).isEmpty());
    QVERIFY(assess(QStringLiteral("\\\\?\\T:\\images\\copy.img")).isEmpty());
    QVERIFY(assess(QStringLiteral("\\\\.\\Z:"))
                .contains(QStringLiteral("not present in the current disk inventory")));
    QVERIFY(assess(QStringLiteral("\\\\?\\PhysicalDrive99"))
                .contains(QStringLiteral("not present in the current disk inventory")));
    QVERIFY(assess(QStringLiteral("\\\\.\\not-a-device"))
                .contains(QStringLiteral("not present in the current disk inventory")));
    QCOMPARE(sak::partitionCanonicalCloneTargetForTest(QStringLiteral("  \\\\?\\PhysicalDrive7  ")),
             QStringLiteral("\\\\.\\PhysicalDrive7"));
    QCOMPARE(sak::partitionCanonicalCloneTargetForTest(
                 QStringLiteral("\\\\?\\T:\\images\\copy.img")),
             QStringLiteral("\\\\?\\T:\\images\\copy.img"));
}

void PartitionManagerPanelTests::apfsUnknownModeIsRefused() const {
    const auto known = sak::partitionApfsMutationTypeForTest(QStringLiteral("snapshot-create"));
    QVERIFY(known.has_value());
    QCOMPARE(static_cast<int>(*known),
             static_cast<int>(sak::PartitionOperationType::ApfsSnapshotCreate));
    QVERIFY(!sak::partitionApfsMutationTypeForTest(QStringLiteral("unknown-mode")).has_value());
    QVERIFY(!sak::partitionApfsMutationTypeForTest(QString()).has_value());
    const QString source = readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    const QString header = readRepoSource(QStringLiteral("include/sak/partition_manager_panel.h"));
    QVERIFY(!source.contains(QStringLiteral("ActionAction")));
    QVERIFY(source.contains(QStringLiteral("Requires a writable copy-on-write container")));
    QVERIFY(!source.contains(QStringLiteral("Requires a generated container")));
    const qsizetype slots = header.indexOf(QStringLiteral("private Q_SLOTS:"));
    const qsizetype private_section = header.indexOf(QStringLiteral("\nprivate:"), slots);
    QVERIFY(slots >= 0 && private_section > slots);
    QVERIFY(!header.mid(slots, private_section - slots)
                 .contains(QStringLiteral("onChangeApfsVolumeLabel")));
    QVERIFY(header.mid(private_section).contains(QStringLiteral("onChangeApfsVolumeLabel")));
}

// UI review F45: Initialize Disk asked for a partition style without naming the disk it erases.
void PartitionManagerPanelTests::initializeDiskNamesTheDisk() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    QString title;
    QString label;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "the Initialize Disk prompt should open");
        title = dialog->windowTitle();
        label = dialog->labelText();
        dialog->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onInitializeDisk", Qt::DirectConnection));
    QVERIFY2(title.contains(QStringLiteral("Disk 0")) && label.contains(QStringLiteral("Disk 0")),
             qPrintable(title + QStringLiteral(" | ") + label));
}

void PartitionManagerPanelTests::diskCopyWizardHasNoUnprobedCustomTarget() {
    sak::PartitionManagerPanel panel;
    auto inventory = imageSourceMappingInventory();
    sak::PartitionDiskInfo unknown_size = inventory.disks.last();
    unknown_size.disk_number = sak::DiskNumber{2};
    unknown_size.size_bytes = 0;
    inventory.disks.append(unknown_size);
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(0);

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY2(wizard != nullptr, "Copy Disk Wizard should open");
        auto* target = findAccessibleWidget<QComboBox>(wizard, QStringLiteral("Target disk"));
        QVERIFY2(target != nullptr, "Target disk selector should exist");
        QCOMPARE(target->count(), 1);
        QVERIFY(target->findText(QStringLiteral("Custom path")) < 0);
        // Review 4 (Y20): the review named the disks "\\.\PhysicalDrive1" under a bar that said
        // "Copy of Disk 1". It names them as the bar and the disk map do, with the path beside.
        bool named = false;
        QStringList reviews;
        for (const auto* label : wizard->findChildren<QLabel*>()) {
            if (label->text().contains(QStringLiteral("Source: "))) {
                reviews.append(label->text());
                named = named || (label->text().contains(QStringLiteral("Source: Disk ")) &&
                                  label->text().contains(QStringLiteral(" (\\\\.\\PhysicalDrive")));
            }
        }
        QVERIFY2(named, qPrintable(reviews.join(QStringLiteral(" | "))));
        QVERIFY(findAccessibleWidget<QLineEdit>(wizard, QStringLiteral("Custom target path")) ==
                nullptr);
        inspected = true;
        wizard->reject();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onCloneDisk", Qt::DirectConnection));
    QVERIFY(inspected);
}

// Certification builds a request's target with partitionSelectionTarget. If a row of the table came
// to mean something else, certification would be testing a request no person's click makes.
void PartitionManagerPanelTests::aSelectedRowQueuesWhatTheStepClientBuilds() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].partitions[0].offset_bytes = kTestMegabyteBytes;
    inventory.disks[0].size_bytes = 512 * kTestMegabyteBytes;
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(1);
    QVERIFY(QMetaObject::invokeMethod(&panel, "onDeletePartition", Qt::DirectConnection));

    const auto queued = panel.testQueuedOperationsForReview();
    QCOMPARE(queued.size(), 1);
    const auto built = sak::partitionSelectionTarget(inventory.disks[0].partitions[0]);
    const auto& target = queued.first().target;
    QCOMPARE(target.kind, built.kind);
    QCOMPARE(target.disk_number.value(), built.disk_number.value());
    QCOMPARE(target.partition_number.value(), built.partition_number.value());
    QCOMPARE(target.offset_bytes, built.offset_bytes);
    QCOMPARE(target.size_bytes, built.size_bytes);
    QCOMPARE(target.drive_letter, built.drive_letter);
}

// The safety checks refuse the disk this PC runs from, and that used to come only after Finish.
void PartitionManagerPanelTests::diskCopyWizardShowsTheRunningDiskTurnedOff() {
    sak::PartitionManagerPanel panel;
    auto inventory = imageSourceMappingInventory();
    inventory.disks[1].is_boot = true;
    sak::PartitionDiskInfo other = inventory.disks.last();
    other.is_boot = false;
    other.disk_number = sak::DiskNumber{2};
    inventory.disks.append(other);
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        auto* target = findAccessibleWidget<QComboBox>(wizard, QStringLiteral("Target disk"));
        QVERIFY(target != nullptr);
        QCOMPARE(target->count(), 2);
        const int running = target->findText(QStringLiteral("Disk 1"), Qt::MatchStartsWith);
        QVERIFY(running >= 0);
        QVERIFY2(target->itemText(running).contains(QStringLiteral("this PC runs from it")),
                 "the list should say why the disk is not a choice");
        const auto flags = target->model()->flags(target->model()->index(running, 0));
        QVERIFY2(!flags.testFlag(Qt::ItemIsEnabled), "the running disk should not be selectable");
        QVERIFY(target->itemData(running).toString().isEmpty());
        QCOMPARE(target->currentData().toString(), QStringLiteral("\\\\.\\PhysicalDrive2"));
        inspected = true;
        wizard->reject();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onCloneDisk", Qt::DirectConnection));
    QVERIFY(inspected);
}

// With the running disk the only other one there is nothing to copy to, and Finish would close the
// wizard having done nothing.
void PartitionManagerPanelTests::diskCopyWizardCannotFinishWithNoTarget() {
    sak::PartitionManagerPanel panel;
    auto inventory = imageSourceMappingInventory();
    inventory.disks[1].is_boot = true;
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        auto* target = findAccessibleWidget<QComboBox>(wizard, QStringLiteral("Target disk"));
        QVERIFY(target != nullptr);
        QCOMPARE(target->currentIndex(), -1);
        while (wizard->currentPage()->nextId() != -1) {
            wizard->next();
        }
        auto* review = wizard->currentPage();
        QVERIFY(review != nullptr);
        auto* confirm = findAccessibleWidget<QCheckBox>(
            wizard, QStringLiteral("Confirm target disk overwrite"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        QVERIFY2(!review->isComplete(), "Finish should stay off with no target to write to");
        const auto labels = wizard->findChildren<QLabel*>();
        const bool says_why = std::ranges::any_of(labels, [](const QLabel* label) {
            return label->text().contains(QStringLiteral("no other disk can be the target"));
        });
        QVERIFY2(says_why, "the review should say why Finish is off");
        inspected = true;
        wizard->reject();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onCloneDisk", Qt::DirectConnection));
    QVERIFY(inspected);
}

// Layout, Align partitions to 1 MB and Prefer GPT were read by nothing: the copy is byte for byte
// whatever they said, though the Layout choice changed the picture of the result.
void PartitionManagerPanelTests::diskCopyWizardOffersOnlyWhatTheCopyDoes() {
    for (const char* slot : {"onCloneDisk", "onMigrateOs"}) {
        sak::PartitionManagerPanel panel;
        auto inventory = imageSourceMappingInventory();
        inventory.disks.first().is_boot = true;
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(0);

        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(wizard);
            QVERIFY2(wizard != nullptr, "The disk copy wizard should open");
            QVERIFY(findAccessibleWidget<QComboBox>(wizard, QStringLiteral("Layout mode")) ==
                    nullptr);
            QVERIFY(findAccessibleWidget<QCheckBox>(
                        wizard, QStringLiteral("Align partitions to 1 MB")) == nullptr);
            QVERIFY(findAccessibleWidget<QCheckBox>(
                        wizard, QStringLiteral("Prefer GPT target boot layout")) == nullptr);
            QVERIFY(findAccessibleWidget<QComboBox>(wizard, QStringLiteral("Verification mode")) !=
                    nullptr);
            const auto labels = wizard->findChildren<QLabel*>();
            const bool byte_for_byte = std::ranges::any_of(labels, [](const QLabel* label) {
                return label->text().contains(QStringLiteral("byte for byte"));
            });
            QCOMPARE(byte_for_byte, qstrcmp(slot, "onCloneDisk") == 0);
            inspected = true;
            wizard->reject();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, slot, Qt::DirectConnection));
        QVERIFY(inspected);
    }
}

namespace {

constexpr uint64_t kMigrationGiB = 1024ULL * 1024ULL * 1024ULL;

/// Windows on a GPT disk with 34 GiB in use, and an empty disk of the size asked for.
sak::PartitionInventory migrationInventoryFixture(uint64_t target_bytes) {
    sak::PartitionInfoEx esp;
    esp.disk_number = sak::DiskNumber{0};
    esp.partition_number = sak::PartitionNumber{1};
    esp.type_name = QStringLiteral("System");
    esp.offset_bytes = kTestMegabyteBytes;
    esp.size_bytes = 200 * kTestMegabyteBytes;
    esp.is_efi = true;
    esp.is_system = true;
    sak::PartitionVolumeInfo volume;
    volume.drive_letter = QStringLiteral("C");
    volume.file_system = QStringLiteral("NTFS");
    volume.total_bytes = 255 * kMigrationGiB;
    volume.free_bytes = 221 * kMigrationGiB;
    volume.health_status = QStringLiteral("Healthy");
    volume.bitlocker_state_known = true;
    volume.dirty_bit_known = true;
    sak::PartitionInfoEx windows;
    windows.disk_number = sak::DiskNumber{0};
    windows.partition_number = sak::PartitionNumber{2};
    windows.type_name = QStringLiteral("Basic");
    windows.offset_bytes = 201 * kTestMegabyteBytes;
    windows.size_bytes = 255 * kMigrationGiB;
    windows.is_boot = true;
    windows.volume = volume;
    sak::PartitionDiskInfo source;
    source.disk_number = sak::DiskNumber{0};
    source.unique_id = QStringLiteral("SOURCE-ID");
    source.serial_number = QStringLiteral("SOURCE-SERIAL");
    source.model = QStringLiteral("Old Drive");
    source.partition_style = QStringLiteral("GPT");
    source.size_bytes = 256 * kMigrationGiB;
    source.is_boot = true;
    source.is_system = true;
    source.is_offline = false;
    source.health_status = QStringLiteral("Healthy");
    source.partitions = {esp, windows};
    sak::PartitionDiskInfo target;
    target.disk_number = sak::DiskNumber{1};
    target.unique_id = QStringLiteral("TARGET-ID");
    target.serial_number = QStringLiteral("TARGET-SERIAL");
    target.model = QStringLiteral("New Drive");
    target.partition_style = QStringLiteral("GPT");
    target.size_bytes = target_bytes;
    target.is_offline = false;
    target.health_status = QStringLiteral("Healthy");
    sak::PartitionInventory inventory;
    inventory.disks = {source, target};
    inventory.layout_hash = QStringLiteral("migration-fixture");
    inventory.captured_at = QDateTime::currentDateTimeUtc();
    return inventory;
}

QString wizardLabelsText(const QWizard* wizard) {
    QStringList texts;
    for (const auto* label : wizard->findChildren<QLabel*>()) {
        texts.append(label->text());
    }
    return texts.join(QLatin1Char('\n'));
}

}  // namespace

// It copies from snapshots now, so a wizard that says byte for byte would be untrue. Copying
// without a snapshot is a choice the technician makes here, off by default.
void PartitionManagerPanelTests::migrationWizardSaysSnapshotAndOffersTheChoice() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(512 * kMigrationGiB));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY2(wizard != nullptr, "The migration wizard should open");
        const QString text = wizardLabelsText(wizard);
        QVERIFY2(text.contains(QStringLiteral("snapshot")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("byte for byte")), qPrintable(text));
        auto* choice = findAccessibleWidget<QCheckBox>(
            wizard, QStringLiteral("Copy the running disk without a snapshot"));
        QVERIFY2(choice != nullptr, "The choice to copy without a snapshot should exist");
        QVERIFY(!choice->isChecked());
        inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onMigrateOs", Qt::DirectConnection));
    QVERIFY(inspected);

    sak::PartitionManagerPanel clone_panel;
    clone_panel.setTestInventoryForReview(migrationInventoryFixture(512 * kMigrationGiB));
    auto* clone_table = clone_panel.findChild<QTableWidget*>();
    QVERIFY(clone_table != nullptr);
    clone_table->selectRow(0);
    bool clone_inspected = false;
    const ScopedModalInspection clone_inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        QVERIFY(findAccessibleWidget<QCheckBox>(
                    wizard, QStringLiteral("Copy the running disk without a snapshot")) == nullptr);
        clone_inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&clone_panel, "onCloneDisk", Qt::DirectConnection));
    QVERIFY(clone_inspected);
}

// Capture notes item 66: left to the platform, these wizards took Windows' Aero frame in light and
// Qt's classic one ("< Back", "Next >") in dark, which no offscreen test can show. Each now sets
// the style the backup and restore wizards use, so the platform's choice no longer applies.
void PartitionManagerPanelTests::everyWizardUsesTheAppsWizardStyle() {
    struct Opening {
        const char* slot = nullptr;
        int row = 0;
        sak::PartitionInventory inventory;
    };
    const QList<Opening> openings = {
        {.slot = "onCloneDisk", .row = 0, .inventory = imageSourceMappingInventory()},
        {.slot = "onMigrateOs",
         .row = 0,
         .inventory = migrationInventoryFixture(512 * kMigrationGiB)},
        {.slot = "onCopyPartitionWizard",
         .row = 1,
         .inventory = modalTargetBindingInventoryFixture()},
        {.slot = "onPartitionRecoveryWizard", .row = 0, .inventory = applyReviewInventoryFixture()},
    };
    for (const Opening& opening : openings) {
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(opening.inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        table->selectRow(opening.row);
        QWizard::WizardStyle style = QWizard::NStyles;
        const ScopedModalInspection inspection([&]() {
            auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(wizard);
            QVERIFY2(wizard != nullptr, opening.slot);
            style = wizard->wizardStyle();
            wizard->reject();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, opening.slot, Qt::DirectConnection));
        QVERIFY2(style == QWizard::ModernStyle,
                 qPrintable(QStringLiteral("%1: style %2")
                                .arg(QString::fromLatin1(opening.slot))
                                .arg(int(style))));
    }
}

// UI re-check R3. Qt makes a back arrow for the Aero frame with every wizard, and under ModernStyle
// it still came up over the first letter of the title. A page with no subtitle put its title in
// the page, at another indent than the backup and restore wizards' header titles.
void PartitionManagerPanelTests::wizardsTitleEveryPageInTheHeader() {
    const QList<std::pair<const char*, int>> openings = {{"onCloneDisk", 0},
                                                         {"onMigrateOs", 0},
                                                         {"onCopyPartitionWizard", 1},
                                                         {"onPartitionRecoveryWizard", 0}};
    const QList<sak::PartitionInventory> inventories = {imageSourceMappingInventory(),
                                                        migrationInventoryFixture(512 *
                                                                                  kMigrationGiB),
                                                        modalTargetBindingInventoryFixture(),
                                                        applyReviewInventoryFixture()};
    for (int index = 0; index < openings.size(); ++index) {
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(inventories.at(index));
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        table->selectRow(openings.at(index).second);
        QStringList wrong;
        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(wizard);
            if (wizard == nullptr) {
                return;
            }
            inspected = true;
            for (const int id : wizard->pageIds()) {
                if (wizard->page(id)->subTitle().isEmpty()) {
                    wrong << QStringLiteral("page \"%1\" has no subtitle")
                                 .arg(wizard->page(id)->title());
                }
            }
            // The Aero arrow itself is not created offscreen, so only a real window shows it; the
            // capture in the VM is the check of that half.
            wizard->reject();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, openings.at(index).first, Qt::DirectConnection));
        QVERIFY2(inspected, openings.at(index).first);
        QVERIFY2(wrong.isEmpty(),
                 qPrintable(QString::fromLatin1(openings.at(index).first) + QStringLiteral(": ") +
                            wrong.join(QStringLiteral("; "))));
    }
}

// UI review F8 and round 8: the migrate review's text ran past the page, cutting "...on the
// target. Allow" and the "Blocked:" reason under it. Every line of it can be read.
void PartitionManagerPanelTests::wizardReviewTextIsNotCutOff() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(100 * kMigrationGiB));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    QString problem = QStringLiteral("not inspected");
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        if (wizard == nullptr) {
            return;
        }
        while (wizard->currentPage() != nullptr && !wizard->currentPage()->isFinalPage() &&
               wizard->nextId() != -1) {
            wizard->next();
        }
        QCoreApplication::processEvents();
        QLabel* review = nullptr;
        for (QLabel* label : wizard->currentPage()->findChildren<QLabel*>()) {
            if (label->accessibleDescription() == QStringLiteral("Wizard review")) {
                review = label;
            }
        }
        if (review == nullptr) {
            problem = QStringLiteral("no review text on the last page");
        } else {
            const int needed = review->heightForWidth(review->width());
            problem = review->height() >= needed && review->text().contains(QStringLiteral("Allow"))
                          ? QString()
                          : QStringLiteral("review %1 px tall, its text needs %2: %3")
                                .arg(review->height())
                                .arg(needed)
                                .arg(review->text());
        }
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onMigrateOs", Qt::DirectConnection));
    QVERIFY2(problem.isEmpty(), qPrintable(problem));
}

// Review 3 (X21): the prompt named no disk and said "partition type" for a partition style.
void PartitionManagerPanelTests::convertStylePromptNamesTheDiskAndItsStyle() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(metadataRebuildInventoryFixture(false));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    QApplication::processEvents();
    QString title;
    QString label;
    QString chosen;
    const ScopedModalInspection inspection([&]() {
        auto* prompt = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        if (prompt == nullptr) {
            return;
        }
        title = prompt->windowTitle();
        label = prompt->labelText();
        chosen = prompt->textValue();
        prompt->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onConvertStyle", Qt::DirectConnection));
    QApplication::processEvents();
    QCOMPARE(title, QStringLiteral("Convert Disk 0"));
    QCOMPARE(label, QStringLiteral("Partition style (now MBR):"));
    QCOMPARE(chosen, QStringLiteral("GPT"));
}

// Review 3 (X10, X9): the optimize dialog had four primary buttons in a row, and its "In-app HDD
// defrag execution" row held "Queue SSD ReTrim" on an SSD.
void PartitionManagerPanelTests::optimizeDialogHasOnePrimaryButtonAndOneLabel() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(1);
    QApplication::processEvents();
    QStringList secondary;
    QStringList rows;
    bool seen = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        seen = true;
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->styleSheet() == sak::ui::kSecondaryButtonStyle) {
                secondary.append(button->text());
            }
        }
        for (auto* cells : dialog->findChildren<QTableWidget*>()) {
            for (int row = 0; row < cells->rowCount(); ++row) {
                if (cells->item(row, 0) != nullptr) {
                    rows.append(cells->item(row, 0)->text());
                }
            }
        }
        dialog->reject();
    });
    auto* optimize = findToolButtonByName(&panel, QStringLiteral("Disk Defrag"));
    QVERIFY(optimize != nullptr);
    pressAction(optimize);
    QVERIFY(seen);
    QVERIFY2(secondary.contains(QStringLiteral("Copy Optimize Commands")) &&
                 secondary.contains(QStringLiteral("Open Windows Optimize Drives")),
             qPrintable(secondary.join(QStringLiteral(", "))));
    QVERIFY2(rows.contains(QStringLiteral("In-app optimization")),
             qPrintable(rows.join(QStringLiteral(", "))));
}

// Review 3 (R1): a horizontal scroll bar covered the operations list's last row.
void PartitionManagerPanelTests::operationsListScrollsDownOnly() {
    sak::PartitionManagerPanel panel;
    QScrollArea* list = nullptr;
    for (auto* scroll : panel.findChildren<QScrollArea*>()) {
        if (scroll->accessibleName() == QStringLiteral("Partition operations")) {
            list = scroll;
        }
    }
    QVERIFY(list != nullptr);
    QCOMPARE(list->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
}

// UI review F7: the resize preview's third row, "Max online", ran past the preview's 82 px.
void PartitionManagerPanelTests::resizePreviewShowsEveryRow() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(1);
    int height = -1;
    bool bare_status_row = true;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        QCoreApplication::processEvents();
        if (auto* preview =
                dialog->findChild<QWidget*>(QStringLiteral("partitionOperationSizePreview"))) {
            height = preview->height();
        }
        // Review 3 (X4): a "Status:" label stood alone; this dialog never sets that row.
        bare_status_row = false;
        for (const auto* label : dialog->findChildren<QLabel*>()) {
            bare_status_row = bare_status_row ||
                              (label->text() == QStringLiteral("Status:") && label->isVisible());
        }
        dialog->reject();
    });
    auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
    QVERIFY(resize != nullptr);
    pressAction(resize);
    // Three rows of 24 px, 6 px between them, 8 px above and below.
    constexpr int kThreeRows = (3 * kOperationSizePreviewRowHeight) + (2 * 6) + (2 * 8);
    QVERIFY2(height >= kThreeRows, qPrintable(QStringLiteral("preview %1 px").arg(height)));
    QVERIFY2(!bare_status_row, "Resize/Move shows an empty Status row");
}

namespace {

/// Review 4 (Y17): the Support text stood beside its label and again, word for word, in the
/// summary below. It is said once, and no label sits beside it. Empty when it is.
QStringList supportNotSaidOnce(const QDialog* dialog) {
    QStringList saying;
    for (const auto* label : dialog->findChildren<QLabel*>()) {
        if (label->isVisible() && label->text().contains(QStringLiteral("Offline move will"))) {
            saying.append(label->text());
        }
        if (label->isVisible() && label->text() == QStringLiteral("Support:")) {
            saying.append(QStringLiteral("a \"Support:\" label"));
        }
    }
    return saying.size() == 1 ? QStringList() : QStringList{saying.join(QStringLiteral(" | "))};
}

/// Each visible wrapped label in @p dialog shorter than its text needs at its width.
QStringList wrappedLabelsCut(const QDialog* dialog) {
    QStringList cut;
    for (const auto* label : dialog->findChildren<QLabel*>()) {
        if (label->isVisible() && label->wordWrap() && !label->text().isEmpty() &&
            label->height() < label->heightForWidth(label->width())) {
            cut.append(QStringLiteral("%1 (%2 < %3; dialog %4x%5, needs %6, screen %7)")
                           .arg(label->text())
                           .arg(label->height())
                           .arg(label->heightForWidth(label->width()))
                           .arg(dialog->width())
                           .arg(dialog->height())
                           .arg(dialog->layout()->totalHeightForWidth(dialog->width()))
                           .arg(dialog->screen()->availableGeometry().height()));
        }
    }
    return cut;
}

}  // namespace

// Review 3 (X4): picking "Move partition start" after the dialog opened turned the Support line
// into two lines, and the dialog kept its height, so the layout cut the second line at its
// descenders. Every wrapped line is as tall as its text at its width.
void PartitionManagerPanelTests::resizeSupportLineStaysWholeWhenItWraps() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(1);
    QStringList cut;
    bool seen = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        QComboBox* mode = nullptr;
        for (auto* combo : dialog->findChildren<QComboBox*>()) {
            if (combo->accessibleName() == QStringLiteral("Move resize mode")) {
                mode = combo;
            }
        }
        if (mode == nullptr) {
            return;
        }
        seen = true;
        mode->setCurrentIndex(mode->findText(QStringLiteral("Move partition start")));
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        cut << supportNotSaidOnce(dialog) << wrappedLabelsCut(dialog);
        dialog->reject();
    });
    auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
    QVERIFY(resize != nullptr);
    pressAction(resize);
    QVERIFY(seen);
    QVERIFY2(cut.isEmpty(), qPrintable(cut.join(u'\n')));
}

// UI review F43: the wipe dialogs' acknowledgments started 60 px and 21 px from the edge.
void PartitionManagerPanelTests::wipeAcknowledgementsShareOneIndent() {
    const auto confirmIndent = [](int row, const QString& confirm_name) {
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(applyReviewInventoryFixture());
        auto* table = panel.findChild<QTableWidget*>();
        table->selectRow(row);
        QApplication::processEvents();
        int indent = -1;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            if (dialog == nullptr) {
                return;
            }
            QCoreApplication::processEvents();
            if (auto* confirm = findAccessibleWidget<QCheckBox>(dialog, confirm_name)) {
                indent = confirm->mapTo(dialog, QPoint(0, 0)).x();
            }
            dialog->reject();
        });
        QMetaObject::invokeMethod(&panel, "onWipeSelected", Qt::DirectConnection);
        return indent;
    };
    const int disk = confirmIndent(0, QStringLiteral("Confirm wipe disk"));
    const int partition = confirmIndent(1, QStringLiteral("Confirm wipe partition"));
    QVERIFY2(disk >= 0 && partition >= 0,
             qPrintable(QStringLiteral("%1 %2").arg(disk).arg(partition)));
    QCOMPARE(disk, partition);
}

// UI re-check R2: the darkened success and warning fills left the size preview's dark label at
// 3.5:1. Over the fill the label takes the color that reads on it.
void PartitionManagerPanelTests::sizePreviewLabelsReadOnTheirFill() {
    sak::PartitionManagerPanel panel;
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition Manager table should exist");
    addUnallocatedTestSelection(table);
    double best = 0.0;
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        auto* size = findAccessibleWidget<QSpinBox>(dialog, QStringLiteral("Partition size"));
        auto* preview =
            dialog->findChild<QWidget*>(QStringLiteral("partitionOperationSizePreview"));
        if (size != nullptr && preview != nullptr) {
            size->setValue(size->maximum());  // the whole free space, so the label sits on fill
            QApplication::processEvents();
            const QImage image = preview->grab().toImage();
            const QColor fill(QString::fromLatin1(sak::ui::kColorSuccess));
            QRect filled;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    if (image.pixelColor(x, y) == fill) {
                        filled |= QRect(x, y, 1, 1);
                    }
                }
            }
            // The text's own pixels: the most contrasting color well inside the fill, away from
            // its edges and the drag handles at either end.
            constexpr int kAwayFromEdges = 12;
            const QRect inside = filled.adjusted(kAwayFromEdges, 2, -kAwayFromEdges, -2);
            for (int y = inside.top(); y <= inside.bottom(); ++y) {
                for (int x = inside.left(); x <= inside.right(); ++x) {
                    best = std::max(best, wcagContrast(image.pixelColor(x, y), fill));
                }
            }
            inspected = !inside.isEmpty();
        }
        dialog->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onCreatePartition", Qt::DirectConnection));
    QVERIFY(inspected);
    QVERIFY2(best >= kWcagTextContrast,
             qPrintable(QStringLiteral("label on the fill at %1:1").arg(best, 0, 'f', 2)));
}

void PartitionManagerPanelTests::migrationWizardQueuesItsPlanAndTheChoice() {
    for (const bool allow : {false, true}) {
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(migrationInventoryFixture(100 * kMigrationGiB));
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        table->selectRow(0);
        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(wizard);
            QVERIFY(wizard != nullptr);
            auto* choice = findAccessibleWidget<QCheckBox>(
                wizard, QStringLiteral("Copy the running disk without a snapshot"));
            QVERIFY(choice != nullptr);
            choice->setChecked(allow);
            auto* confirm = findAccessibleWidget<QCheckBox>(
                wizard, QStringLiteral("Confirm target disk overwrite"));
            QVERIFY(confirm != nullptr);
            confirm->setChecked(true);
            inspected = true;
            wizard->accept();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, "onMigrateOs", Qt::DirectConnection));
        QVERIFY(inspected);
        const auto operations = panel.testQueuedOperationsForReview();
        QCOMPARE(operations.size(), 1);
        const auto& payload = operations.first().payload;
        QCOMPARE(payload.value(QStringLiteral("allow_no_snapshot")).toBool(), allow);
        const auto plan = sak::osMigrationPlanFromJson(
            payload.value(QStringLiteral("migration_plan")).toObject());
        QVERIFY(plan.has_value());
        QCOMPARE(plan->route, sak::OsMigrationRoute::Image);
        QCOMPARE(plan->target_bytes, 100 * kMigrationGiB);
    }
}

// Qt's accessibility press on a tool button or menu item runs what it does inside the UI Automation
// call. A modal dialog opened there holds that call and every later one until it closes, so a
// screen reader cannot read the dialog it has just opened. In the VM, reading the migration wizard
// timed out every time it was opened that way.
void PartitionManagerPanelTests::actionsReturnBeforeTheirDialogsOpen() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(100 * kMigrationGiB));
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);

    const auto accessiblePress = [](QToolButton* button) {
        QAccessibleInterface* face = QAccessible::queryAccessibleInterface(button);
        QVERIFY(face != nullptr && face->actionInterface() != nullptr);
        face->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    };

    auto* sidebar = findToolButtonByName(&panel, QStringLiteral("Migrate OS to SSD/HDD Wizard"));
    QVERIFY(sidebar != nullptr);
    QTRY_VERIFY(sidebar->isEnabled());
    const PressOutcome from_sidebar = watchPressForDialog([&]() { accessiblePress(sidebar); });
    QVERIFY2(from_sidebar.dialog_opened, "the sidebar action opened no wizard");
    QVERIFY2(!from_sidebar.opened_inside_press, "the wizard ran inside the sidebar button's press");

    auto* tile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY(tile != nullptr);
    const PressOutcome from_menu = watchPressForDialog([&]() {
        QTimer::singleShot(0, []() {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            QVERIFY(menu != nullptr);
            const auto actions = menu->actions();
            for (QAction* action : actions) {
                if (action->text() == QStringLiteral("Migrate OS to SSD/HDD Wizard")) {
                    action->trigger();
                    break;
                }
            }
            menu->close();
        });
        const QPoint point = tile->rect().center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, point, tile->mapToGlobal(point));
        QApplication::sendEvent(tile, &event);
    });
    QVERIFY2(from_menu.dialog_opened, "the menu item opened no wizard");
    QVERIFY2(!from_menu.opened_inside_press, "the wizard ran inside the menu item's press");

    // Something in the queue, so Apply has a dialog to open.
    const ScopedModalInspection queueIt([]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        auto* confirm = findAccessibleWidget<QCheckBox>(
            wizard, QStringLiteral("Confirm target disk overwrite"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        wizard->accept();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onMigrateOs", Qt::DirectConnection));
    QCOMPARE(panel.testQueuedOperationsForReview().size(), 1);
    auto* apply = findToolButtonByName(&panel, QStringLiteral("Apply"));
    QVERIFY(apply != nullptr);
    QTRY_VERIFY(apply->isEnabled());
    const PressOutcome from_apply = watchPressForDialog([&]() { accessiblePress(apply); });
    QVERIFY2(from_apply.dialog_opened, "Apply opened no dialog");
    QVERIFY2(!from_apply.opened_inside_press, "Apply's dialog ran inside its press");
}

namespace {

// Walks a disk wizard to its last page and checks Finish there waits for the named box.
void checkFinishWaitsFor(sak::PartitionManagerPanel* panel,
                         const char* opener,
                         const QString& box_name,
                         bool* inspected) {
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        while (wizard->currentPage()->nextId() != -1) {
            wizard->next();
        }
        auto* review = wizard->currentPage();
        auto* box = findAccessibleWidget<QCheckBox>(wizard, box_name);
        QVERIFY2(box != nullptr, qPrintable(box_name));
        QCOMPARE(box->parentWidget(), static_cast<QWidget*>(review));
        QVERIFY2(!review->isComplete(), "Finish is on before the box is ticked");
        box->setChecked(true);
        QVERIFY2(review->isComplete(), "Finish stays off with the box ticked");
        *inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(panel, opener, Qt::DirectConnection));
}

}  // namespace

void PartitionManagerPanelTests::migrateWizardFinishWaitsForTheAcknowledgement() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(512 * kMigrationGiB));
    panel.findChild<QTableWidget*>()->selectRow(0);
    bool inspected = false;
    checkFinishWaitsFor(
        &panel, "onMigrateOs", QStringLiteral("Confirm target disk overwrite"), &inspected);
    QVERIFY(inspected);
}

// Review 6's first picture (Z7): in the real Copy Disk wizard the review bars had no line between
// EFI and MSR, or MSR and C:. The line took the preview's own Base color, which a wizard page's
// style sheet makes transparent. In the wizard, under the theme, in both themes: a line of the
// application's base color between the two partitions of the source bar.
void PartitionManagerPanelTests::copyDiskReviewDividesItsPartitionsInTheWizard() {
    const auto light =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(migrationInventoryFixture(512 * kMigrationGiB));
        panel.findChild<QTableWidget*>()->selectRow(0);
        int runs = 0;
        QString colours;
        const ScopedModalInspection inspection([&]() {
            auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(wizard);
            QVERIFY(wizard != nullptr);
            while (wizard->currentPage()->nextId() != -1) {
                wizard->next();
            }
            QCoreApplication::processEvents();
            auto* preview = wizard->findChild<QWidget*>(QStringLiteral("diskCopyLayoutPreview"));
            QVERIFY(preview != nullptr);
            const QImage drawn = preview->grab().toImage();
            const QRect bar = sak::partitionCopySourceBarForTest(preview->width());
            const QColor base = QApplication::palette().color(QPalette::Base);
            runs = segmentRunsAlong(drawn, bar, bar.top() + 2, base);
            colours = rowColours(drawn, bar, bar.top() + 2, base);
            wizard->reject();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, "onCloneDisk", Qt::DirectConnection));
        // The fixture's source: an EFI partition and C:, so two runs with one line between.
        QVERIFY2(runs == 2, qPrintable(colours));
    }
}

void PartitionManagerPanelTests::copyDiskWizardFinishWaitsForTheAcknowledgement() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(512 * kMigrationGiB));
    panel.findChild<QTableWidget*>()->selectRow(0);
    bool inspected = false;
    checkFinishWaitsFor(
        &panel, "onCloneDisk", QStringLiteral("Confirm target disk overwrite"), &inspected);
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::copyPartitionWizardFinishWaitsForTheAcknowledgement() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.findChild<QTableWidget*>()->selectRow(1);
    bool inspected = false;
    checkFinishWaitsFor(&panel,
                        "onCopyPartitionWizard",
                        QStringLiteral("Confirm partition clone target overwrite"),
                        &inspected);
    QVERIFY(inspected);
}

// With no target path the Copy Partition wizard ran to its end, and Finish queued nothing and said
// nothing. Next waits for the path.
void PartitionManagerPanelTests::copyPartitionWizardWaitsForATargetPath() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.findChild<QTableWidget*>()->selectRow(1);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        auto* path = findAccessibleWidget<QLineEdit>(wizard,
                                                     QStringLiteral("Target image or volume path"));
        QVERIFY(path != nullptr);
        while (wizard->currentPage() != path->parentWidget() &&
               wizard->currentPage()->nextId() != -1) {
            wizard->next();
        }
        QCOMPARE(wizard->currentPage(), path->parentWidget());
        path->clear();
        QVERIFY2(!wizard->button(QWizard::NextButton)->isEnabled(), "Next is on with no path");
        path->setText(QStringLiteral("  "));
        QVERIFY(!wizard->button(QWizard::NextButton)->isEnabled());
        path->setText(QStringLiteral("E:\\copy.img"));
        QVERIFY(wizard->button(QWizard::NextButton)->isEnabled());
        inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onCopyPartitionWizard", Qt::DirectConnection));
    QVERIFY(inspected);
}

// The sidebar's Extend Partition says when no free space follows the partition; the right-click
// menu's opened the resize dialog instead, where nothing could be extended.
void PartitionManagerPanelTests::rightClickExtendIsTheSidebarsExtend() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.findChild<QTableWidget*>()->selectRow(1);
    auto* segment = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
    QVERIFY(segment != nullptr);
    QString said;
    bool found = false;
    QTimer driver;
    driver.setInterval(10);
    QObject::connect(&driver, &QTimer::timeout, [&said]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            said = box->text();
            box->accept();
        } else if (auto* dialog = qobject_cast<QDialog*>(modal)) {
            said = QStringLiteral("dialog: ") + dialog->windowTitle();
            dialog->reject();
        }
    });
    driver.start();
    QTimer::singleShot(0, [&found]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu != nullptr);
        const auto actions = menu->actions();
        for (QAction* action : actions) {
            if (action->text() == QStringLiteral("Extend Partition")) {
                found = true;
                action->trigger();
                break;
            }
        }
        menu->close();
    });
    const QPoint point = segment->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, segment->mapToGlobal(point));
    QApplication::sendEvent(segment, &event);
    QTRY_VERIFY(!said.isEmpty());
    driver.stop();
    QVERIFY(found);
    QVERIFY2(said.startsWith(QStringLiteral("No free space follows the selected partition")),
             qPrintable(said));
}

// The erase button was gray on a disk this PC starts from, a read-only or a dynamic one, beside
// "Ready: queue ReTrim plus clear-level wipe through Apply".
void PartitionManagerPanelTests::ssdSecureEraseSaysWhyItIsBlocked() {
    using Change = void (*)(sak::PartitionDiskInfo&);
    const QVector<std::pair<Change, QString>> cases = {
        {[](sak::PartitionDiskInfo& disk) { disk.is_boot = true; },
         QStringLiteral("Blocked: this PC starts from the selected disk")},
        {[](sak::PartitionDiskInfo& disk) { disk.is_read_only = true; },
         QStringLiteral("Blocked: the selected disk is read-only")},
        {[](sak::PartitionDiskInfo& disk) { disk.is_dynamic = true; },
         QStringLiteral("Blocked: dynamic disks and Storage Spaces cannot be erased here")},
        {[](sak::PartitionDiskInfo& disk) { disk.is_storage_spaces = true; },
         QStringLiteral("Blocked: dynamic disks and Storage Spaces cannot be erased here")}};
    for (const auto& [change, expected] : cases) {
        sak::PartitionManagerPanel panel;
        auto inventory = applyReviewInventoryFixture();
        inventory.disks[0].model = QStringLiteral("Fixture NVMe");
        inventory.disks[0].bus_type = QStringLiteral("NVMe");
        inventory.disks[0].media_type = QStringLiteral("SSD");
        change(inventory.disks[0]);
        panel.setTestInventoryForReview(inventory);
        panel.findChild<QTableWidget*>()->selectRow(0);
        auto* button = findToolButtonByName(&panel, QStringLiteral("Erase SSD (TRIM + Overwrite)"));
        QVERIFY(button != nullptr);
        QString status_text;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY(dialog != nullptr);
            auto* status =
                dialog->findChild<QTableWidget*>(QStringLiteral("partitionSecureEraseStatusTable"));
            QVERIFY(status != nullptr);
            status_text = propertyTableValue(status, QStringLiteral("Erase status"));
            dialog->reject();
        });
        pressAction(button);
        QCOMPARE(status_text, expected);
    }
}

// Partition Recovery's Finish was on with its write-back ticked and "I understand..." not: the
// box sat on the page before, out of the gate the other three wizards have.
void PartitionManagerPanelTests::recoveryWizardWriteBackWaitsForTheAcknowledgement() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.findChild<QTableWidget*>()->selectRow(0);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        auto* write_back = findAccessibleWidget<QCheckBox>(
            wizard, QStringLiteral("Queue recovered partition write-back candidate"));
        auto* box = findAccessibleWidget<QCheckBox>(
            wizard, QStringLiteral("Acknowledge recovered partition write-back"));
        QVERIFY(write_back != nullptr && box != nullptr);
        while (wizard->currentPage()->nextId() != -1) {
            wizard->next();
        }
        auto* review = wizard->currentPage();
        QCOMPARE(box->parentWidget(), static_cast<QWidget*>(review));
        // The scan alone writes nothing and needs no acknowledgment.
        QVERIFY(review->isComplete());
        write_back->setChecked(true);
        QVERIFY2(!review->isComplete(), "Finish is on for a write-back nobody acknowledged");
        box->setChecked(true);
        QVERIFY(review->isComplete());
        inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onPartitionRecoveryWizard", Qt::DirectConnection));
    QVERIFY(inspected);
}

// Rig A as testpc1 has it: the MSR, then E: (3 GB at 16 MiB), then free space to the end.
sak::PartitionInventory recoveryLivePlaceInventory() {
    constexpr uint64_t kMiB = 1024ULL * 1024ULL;
    constexpr uint64_t kGiB = 1024ULL * kMiB;
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.partition_style = QStringLiteral("GPT");
    disk.health_status = QStringLiteral("Healthy");
    disk.operational_status = QStringLiteral("Online");
    disk.size_bytes = 8 * kGiB;
    sak::PartitionInfoEx msr;
    msr.disk_number = disk.disk_number;
    msr.partition_number = sak::PartitionNumber{1};
    msr.type_name = QStringLiteral("Reserved");
    msr.offset_bytes = kMiB;
    msr.size_bytes = 15 * kMiB;
    sak::PartitionVolumeInfo volume;
    volume.drive_letter = QStringLiteral("E");
    volume.file_system = QStringLiteral("NTFS");
    volume.total_bytes = 3 * kGiB;
    sak::PartitionInfoEx data = msr;
    data.partition_number = sak::PartitionNumber{2};
    data.type_name = QStringLiteral("Basic");
    data.offset_bytes = 16 * kMiB;
    data.size_bytes = 3 * kGiB;
    data.volume = volume;
    disk.partitions = {msr, data};
    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("recovery-live-place-layout");
    inventory.disks.append(disk);

    return inventory;
}

// Review 3 typed Rig A's live place (offset 1048576, size 1073741824: the MSR and E:) into the
// write-back and the wizard took it to a review saying Apply would create it; only the queue's
// check at Finish refused it. The page now refuses what the queue would, and says why.
void PartitionManagerPanelTests::recoveryWizardRefusesALivePartitionsPlace() {
    constexpr uint64_t kMiB = 1024ULL * 1024ULL;
    constexpr uint64_t kGiB = 1024ULL * kMiB;
    const sak::PartitionInventory inventory = recoveryLivePlaceInventory();

    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(inventory);
    panel.findChild<QTableWidget*>()->selectRow(0);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        auto* write_back = findAccessibleWidget<QCheckBox>(
            wizard, QStringLiteral("Queue recovered partition write-back candidate"));
        auto* offset = findAccessibleWidget<QLineEdit>(
            wizard, QStringLiteral("Recovered partition offset in bytes"));
        auto* size = findAccessibleWidget<QLineEdit>(
            wizard, QStringLiteral("Recovered partition size in bytes"));
        auto* type = findAccessibleWidget<QLineEdit>(wizard,
                                                     QStringLiteral("Recovered partition type ID"));
        auto* status = findAccessibleWidget<QLabel>(
            wizard, QStringLiteral("Recovered partition candidate status"));
        QVERIFY(write_back != nullptr && offset != nullptr && size != nullptr && type != nullptr &&
                status != nullptr);
        while (wizard->currentPage() != write_back->parentWidget()) {
            wizard->next();
        }
        QWizardPage* page = wizard->currentPage();
        QVERIFY(page->isComplete());  // no write-back asked for: the scan alone goes on

        write_back->setChecked(true);
        offset->setText(QStringLiteral("1048576"));
        size->setText(QStringLiteral("1073741824"));
        type->setText(QStringLiteral("{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}"));
        QVERIFY2(!page->isComplete(), "Next is on for a live partition's place");
        QVERIFY(!status->isHidden());
        QVERIFY2(status->text().contains(QStringLiteral(
                     "Recovered partition candidate overlaps an existing partition")),
                 qPrintable(status->text()));
        // Review 5 (Z23): "This candidate cannot be written back: Recovered partition candidate
        // overlaps..." said "candidate" twice, with a capital after its colon.
        QCOMPARE(status->text().count(QStringLiteral("candidate")), 1);
        QVERIFY2(!status->text().contains(QStringLiteral(": ")), qPrintable(status->text()));

        // The free space after E:, where a deleted volume would have been.
        offset->setText(QString::number(16 * kMiB + 3 * kGiB));
        size->setText(QString::number(2 * kGiB));
        QVERIFY2(page->isComplete(), qPrintable(status->text()));
        QVERIFY(status->isHidden());

        size->setText(QString::number(8 * kGiB));
        QVERIFY(!page->isComplete());
        QVERIFY2(status->text().contains(QStringLiteral("exceeds disk bounds")),
                 qPrintable(status->text()));

        write_back->setChecked(false);
        QVERIFY(page->isComplete());
        inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onPartitionRecoveryWizard", Qt::DirectConnection));
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::migrationWizardShowsWhyATargetIsRefused() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(30 * kMigrationGiB));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* wizard = qobject_cast<QWizard*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(wizard);
        QVERIFY(wizard != nullptr);
        // The only other disk is too small, so nothing is chosen for the person: the list used to
        // start on it, and the Review page then called the wizard's own choice Blocked.
        QComboBox* target = nullptr;
        for (auto* combo : wizard->findChildren<QComboBox*>()) {
            if (combo->accessibleName() == QStringLiteral("Target disk")) {
                target = combo;
            }
        }
        QVERIFY(target != nullptr);
        QCOMPARE(target->currentIndex(), -1);
        // Chosen anyway, it says why it is refused.
        target->setCurrentIndex(0);
        const QString text = wizardLabelsText(wizard);
        QVERIFY2(text.contains(QStringLiteral("Blocked: Target disk is too small for the data")),
                 qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("Windows partition:")), qPrintable(text));
        inspected = true;
        wizard->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onMigrateOs", Qt::DirectConnection));
    QVERIFY(inspected);
}

// It only ever repaired the running Windows, whichever disk was selected. A technician repairs the
// disk they pulled and attached, so that is what selecting another disk now means.
void PartitionManagerPanelTests::bootRepairOnAnAttachedDiskRepairsThatDisk() {
    for (const auto& [style, expected_mode] :
         {std::pair{QStringLiteral("MBR"), QStringLiteral("BIOS")},
          std::pair{QStringLiteral("GPT"), QStringLiteral("UEFI")}}) {
        sak::PartitionManagerPanel panel;
        auto inventory = migrationInventoryFixture(512 * kMigrationGiB);
        inventory.disks[1].partition_style = style;
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        for (int row = 0; row < table->rowCount() && table->selectedItems().isEmpty(); ++row) {
            for (int column = 0; column < table->columnCount(); ++column) {
                const auto* item = table->item(row, column);
                if (item != nullptr &&
                    item->data(Qt::UserRole).toMap().value(QStringLiteral("disk")).toInt() == 1 &&
                    item->data(Qt::UserRole).toMap().contains(QStringLiteral("kind"))) {
                    table->selectRow(row);
                    break;
                }
            }
        }
        QVERIFY(!table->selectedItems().isEmpty());
        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY2(dialog != nullptr, "The boot repair prompt should open");
            QVERIFY2(dialog->labelText().contains(QStringLiteral("the Windows on Disk 1")),
                     qPrintable(dialog->labelText()));
            QVERIFY2(!dialog->labelText().contains(QStringLiteral("whichever")),
                     qPrintable(dialog->labelText()));
            QCOMPARE(dialog->textValue(), expected_mode);
            inspected = true;
            dialog->accept();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, "onRepairBoot", Qt::DirectConnection));
        QVERIFY(inspected);
        const auto operations = panel.testQueuedOperationsForReview();
        QCOMPARE(operations.size(), 1);
        const auto& payload = operations.first().payload;
        QCOMPARE(operations.first().target.disk_number, sak::DiskNumber{1});
        QCOMPARE(payload.value(QStringLiteral("repair_scope")).toString(),
                 QStringLiteral("attached"));
        QCOMPARE(payload.value(QStringLiteral("boot_mode")).toString(), expected_mode);
        QVERIFY(!payload.contains(QStringLiteral("windows_path")));
    }
}

void PartitionManagerPanelTests::bootRepairOnTheRunningDiskRepairsTheRunningWindows() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(migrationInventoryFixture(512 * kMigrationGiB));
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "The boot repair prompt should open");
        QVERIFY2(dialog->labelText().contains(QStringLiteral("running now")),
                 qPrintable(dialog->labelText()));
        inspected = true;
        dialog->accept();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onRepairBoot", Qt::DirectConnection));
    QVERIFY(inspected);
    const auto operations = panel.testQueuedOperationsForReview();
    QCOMPARE(operations.size(), 1);
    const auto& payload = operations.first().payload;
    QVERIFY(!payload.contains(QStringLiteral("repair_scope")));
    QVERIFY(!payload.value(QStringLiteral("windows_path")).toString().isEmpty());
}

// The save dialog asks before it returns a file that is already there, and the script used to
// refuse the same file afterward because it was never told.
void PartitionManagerPanelTests::createImageOverAnExistingFileCarriesTheDialogsAnswer() {
    QTemporaryDir destination;
    QVERIFY(destination.isValid());
    const QString existing = destination.filePath(QStringLiteral("existing.img"));
    {
        QFile file(existing);
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_native =
        qScopeGuard([]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); });

    for (const bool replace : {false, true}) {
        sak::PartitionManagerPanel panel;
        auto inventory = modalTargetBindingInventoryFixture();
        inventory.disks[0].is_offline = false;
        moveFixtureVolumesOffDrive(inventory, destination.path());
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        table->selectRow(0);
        const QString name = replace ? QStringLiteral("existing.img") : QStringLiteral("new.img");
        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY2(dialog != nullptr, "Create Image must open its destination dialog");
            dialog->setDirectory(destination.path());
            dialog->selectFile(name);
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(buttons != nullptr);
            auto* save = buttons->button(QDialogButtonBox::Save);
            QVERIFY(save != nullptr && save->isEnabled());
            inspected = true;
            // Qt's own "already exists, replace it?" question, on a file that is there. Any other
            // box (the panel refusing the destination, say) has no Yes: the test fails quoting it.
            QTimer::singleShot(0, []() {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (box == nullptr) {
                    return;
                }
                const auto reject_on_return = rejectDialogOnReturn(box);
                if (auto* yes = box->button(QMessageBox::Yes)) {
                    yes->click();
                    return;
                }
                QFAIL(qPrintable(QStringLiteral("The box that opened has no Yes button: ") +
                                 box->text() + QLatin1Char(' ') + box->informativeText()));
            });
            save->click();
        });
        QVERIFY(QMetaObject::invokeMethod(&panel, "onCreateImage", Qt::DirectConnection));
        QVERIFY(inspected);
        const auto operations = panel.testQueuedOperationsForReview();
        QCOMPARE(operations.size(), 1);
        QCOMPARE(operations.first().payload.value(QStringLiteral("overwrite_confirmed")).toBool(),
                 replace);
    }
}

void PartitionManagerPanelTests::labelsSayWhatTheToolDoes() {
    const QString source = readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    for (const char* gone : {"Securely erases",
                             "securely erased",
                             "slow secure format",
                             "Create a partition image",
                             "Extend Partition Wizard"}) {
        QVERIFY2(!source.contains(QString::fromLatin1(gone)), gone);
    }
    QVERIFY(source.contains(QStringLiteral("Overwrites the entire disk once, with a full format")));
    QVERIFY(source.contains(QStringLiteral("Copy a partition to free space or to an image file")));
    QVERIFY(source.contains(QStringLiteral("rebuilds the boot files of the Windows that is")));
    QVERIFY(source.contains(QStringLiteral("looks for the Windows on Disk %1")));
}

// Partition Manager and File Explorer may not call anything certified in what a person reads. Only
// the string literals count: an internal payload key and a comment are not shown to anyone.
void PartitionManagerPanelTests::noVisibleTextSaysCertified() {
    const QRegularExpression literal(QStringLiteral("\"((?:[^\"\\\\\\n]|\\\\.)*)\""));
    for (const char* file : {"src/gui/partition_manager_panel.cpp",
                             "src/gui/file_management_explorer_panel.cpp",
                             "src/gui/main_window.cpp",
                             "src/core/partition_file_system_registry.cpp",
                             "src/core/partition_safety_validator.cpp",
                             "src/core/partition_script_builder.cpp",
                             "src/core/partition_apfs_writer.cpp",
                             "src/core/file_management_file_system.cpp"}) {
        const QString source = readRepoSource(QString::fromLatin1(file));
        QVERIFY2(!source.isEmpty(), file);
        for (QString line : source.split(QLatin1Char('\n'))) {
            line = line.trimmed();
            if (line.startsWith(QStringLiteral("//")) || line.startsWith(QLatin1Char('*'))) {
                continue;
            }
            auto matches = literal.globalMatch(line);
            while (matches.hasNext()) {
                const QString text = matches.next().captured(1);
                const bool internal = text == QStringLiteral("certification") ||
                                      text == QStringLiteral("apfs_cow_mutation_certified") ||
                                      text.startsWith(QStringLiteral("artifacts/"));
                QVERIFY2(internal || !text.contains(QStringLiteral("certif"), Qt::CaseInsensitive),
                         qPrintable(QStringLiteral("%1: %2").arg(QString::fromLatin1(file), text)));
            }
        }
    }
}

void PartitionManagerPanelTests::refusedOperationSaysWhy() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(imageSourceMappingInventory());
    sak::PartitionTarget absent;
    absent.kind = sak::PartitionTargetKind::Disk;
    absent.disk_number = sak::DiskNumber{42};
    QSignalSpy statuses(&panel, &sak::PartitionManagerPanel::statusMessage);

    QString shown;
    QString status_while_open;
    const ScopedModalInspection inspection([&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(box);
        QVERIFY2(box != nullptr, "A refusal should say why in a warning");
        shown = box->text();
        status_while_open = statuses.isEmpty() ? QString() : statuses.last().at(0).toString();
        box->accept();
    });
    panel.queueTestOperationForReview(sak::PartitionOperationType::InitializeDisk, absent);
    QVERIFY2(!shown.isEmpty(), "The warning should carry the reasons");
    QVERIFY(panel.testQueuedOperationsForReview().isEmpty());
    // Fix batch 5 (E): the box says the reasons; the status bar, which cut the controller's line
    // with them at 1024 px, says what happened while the box is read.
    QCOMPARE(status_while_open, QStringLiteral("Not added to the queue"));
}

// Fix batch 5 (E): an Apply refused at its pre-run check says the reasons in a box and, while the
// box is read, "Not applied" in the status bar, which the reasons ran past at 1024 px.
void PartitionManagerPanelTests::applyRefusalSaysNotAppliedWhileTheBoxSaysWhy() {
    sak::PartitionManagerPanel panel;
    auto* controller = panel.findChild<sak::PartitionManagerController*>();
    QVERIFY(controller != nullptr);
    QSignalSpy statuses(&panel, &sak::PartitionManagerPanel::statusMessage);
    QString shown;
    QString status_while_open;
    const ScopedModalInspection inspection([&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(box);
        QVERIFY2(box != nullptr, "A refused Apply should say why in a warning");
        shown = box->text();
        status_while_open = statuses.isEmpty() ? QString() : statuses.last().at(0).toString();
        box->accept();
    });
    const QString reason = QStringLiteral(
        "Disk 1 changed since the operations were queued: its layout no longer matches the plan, "
        "so nothing was applied. Refresh the disks and queue the operations again.");
    Q_EMIT controller->applyRefused({reason});
    QCOMPARE(shown, reason);
    QCOMPARE(status_while_open, QStringLiteral("Not applied"));
}

// Fix batch 5 (F): the controller ends the bar as when idle when Apply is refused or a run does not
// pass; the panel passes that on, as it passes on the bar's values.
void PartitionManagerPanelTests::theControllersResetReachesTheStatusBar() {
    sak::PartitionManagerPanel panel;
    auto* controller = panel.findChild<sak::PartitionManagerController*>();
    QVERIFY(controller != nullptr);
    QSignalSpy reset(&panel, &sak::PartitionManagerPanel::progressReset);
    Q_EMIT controller->progressReset();
    QCOMPARE(reset.count(), 1);
}

void PartitionManagerPanelTests::logShowsPlainTextWhenARunFinishes() {
    sak::PartitionManagerPanel panel;
    QSignalSpy log(&panel, &sak::PartitionManagerPanel::logOutput);
    sak::PartitionExecutionResult result;
    result.success = true;
    result.message = QStringLiteral("Dry run complete");
    result.report_text = QStringLiteral("plain text for the log");
    result.report_html = QStringLiteral("<html>not for the log</html>");
    const ScopedModalInspection inspection([&]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            box->accept();
        }
    });
    QVERIFY(QMetaObject::invokeMethod(&panel,
                                      "onExecutionFinished",
                                      Qt::DirectConnection,
                                      Q_ARG(sak::PartitionExecutionResult, result)));
    QVERIFY(log.count() >= 1);
    QCOMPARE(log.first().at(0).toString(), QStringLiteral("plain text for the log"));
}

void PartitionManagerPanelTests::createDialogHasNoTypeItCannotQueue() {
    sak::PartitionManagerPanel panel;
    auto inventory = unallocatedAllocateInventoryFixture();
    inventory.disks.first().partition_style = QStringLiteral("GPT");
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    bool selected = false;
    for (int row = 0; row < table->rowCount() && !selected; ++row) {
        const auto data = table->item(row, 0)->data(Qt::UserRole).toMap();
        if (data.value(QStringLiteral("kind"))
                .toString()
                .contains(QStringLiteral("unallocated"), Qt::CaseInsensitive)) {
            table->selectRow(row);
            selected = true;
        }
    }
    QVERIFY2(selected, "The fixture has free space to create in");

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY(dialog != nullptr);
        auto* type = findAccessibleWidget<QComboBox>(dialog, QStringLiteral("Partition type"));
        QVERIFY2(type != nullptr, "Create should offer partition types");
        QVERIFY(type->findText(QStringLiteral("GPT Basic Data")) >= 0);
        QCOMPARE(type->findText(QStringLiteral("GPT Apple APFS")), -1);
        inspected = true;
        dialog->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onCreatePartition", Qt::DirectConnection));
    QVERIFY(inspected);
}

// A read-only check runs at once and goes on no queue, so its button cannot say Add to Queue.
void PartitionManagerPanelTests::readOnlyCheckButtonSaysItRunsNow() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("ext4"));
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check Non-Windows File System"));
    QVERIFY(check != nullptr);

    QString read_only_text;
    QString repair_text;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY(dialog != nullptr);
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        QVERIFY(buttons != nullptr);
        auto* accept = buttons->button(QDialogButtonBox::Ok);
        QVERIFY(accept != nullptr);
        auto* mode = dialog->findChild<QComboBox*>();
        QVERIFY(mode != nullptr);
        for (int index = 0; index < mode->count(); ++index) {
            mode->setCurrentIndex(index);
            if (mode->currentText().contains(QStringLiteral("repair"), Qt::CaseInsensitive)) {
                repair_text = accept->text();
            } else {
                read_only_text = accept->text();
            }
        }
        dialog->reject();
    });
    pressAction(check);
    QCOMPARE(read_only_text, QStringLiteral("Check Now"));
    QCOMPARE(repair_text, QStringLiteral("Add to Queue"));
}

// A source that would not open read as "nothing found" before.
void PartitionManagerPanelTests::dataRecoverySaysWhenItCouldNotReadTheSource() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString missing = folder.filePath(QStringLiteral("absent.img"));
    QTemporaryDir destination;
    QVERIFY(destination.isValid());
    sak::PartitionManagerPanel panel;
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_native =
        qScopeGuard([]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); });

    QString warning;
    QTimer driver;
    driver.setInterval(10);
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* input = qobject_cast<QInputDialog*>(modal)) {
            input->setTextValue(missing);
            input->accept();
        } else if (auto* files = qobject_cast<QFileDialog*>(modal)) {
            files->setDirectory(destination.path());
            static_cast<QDialog*>(files)->accept();
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            for (QAbstractButton* button : box->buttons()) {
                if (button->text() == QStringLiteral("Raw Path")) {
                    button->click();
                    return;
                }
            }
            warning = box->text();
            box->accept();
        }
    });
    driver.start();
    QVERIFY(QMetaObject::invokeMethod(&panel, "onDataRecovery", Qt::DirectConnection));
    driver.stop();
    QVERIFY2(warning.contains(QStringLiteral("Could not open")), qPrintable(warning));
    QVERIFY2(!warning.contains(QStringLiteral("No recoverable")), qPrintable(warning));
}

// A destination the restore would refuse was asked for, then the whole source was scanned, then the
// box said 0 files were restored and the source was changed: "Source unchanged: no" of a restore
// that never started (code read for the website, 2027-01-01). Refused at once, with the reason.
void PartitionManagerPanelTests::dataRecoveryRefusesItsOwnSourceBeforeTheScan() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QString image_path = folder.filePath(QStringLiteral("source.img"));
    {
        QFile image(image_path);
        QVERIFY(image.open(QIODevice::WriteOnly));
        QVERIFY(image.write(QByteArrayLiteral("%PDF-1.7\n%%EOF")) > 0);
    }
    sak::PartitionManagerPanel panel;
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_native =
        qScopeGuard([]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); });

    QStringList said;
    bool scanned = false;
    QTimer driver;
    driver.setInterval(10);
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* input = qobject_cast<QInputDialog*>(modal)) {
            input->setTextValue(image_path);
            input->accept();
        } else if (auto* files = qobject_cast<QFileDialog*>(modal)) {
            files->setDirectory(folder.path());
            static_cast<QDialog*>(files)->accept();
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            for (QAbstractButton* button : box->buttons()) {
                if (button->text() == QStringLiteral("Raw Path")) {
                    button->click();
                    return;
                }
            }
            said.append(box->text());
            box->accept();
        } else if (auto* dialog = qobject_cast<QDialog*>(modal)) {
            scanned = true;
            dialog->reject();
        }
    });
    driver.start();
    QVERIFY(QMetaObject::invokeMethod(&panel, "onDataRecovery", Qt::DirectConnection));
    driver.stop();
    QVERIFY(!scanned);
    QCOMPARE(said,
             QStringList{QStringLiteral("Recovered files cannot be restored to the drive or folder "
                                        "they are recovered from. Choose another one")});
}

void PartitionManagerPanelTests::dataRecoveryShowsWhatItFound() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    QTemporaryDir destination;
    QVERIFY(destination.isValid());
    const QString image_path = folder.filePath(QStringLiteral("source.img"));
    {
        QFile image(image_path);
        QVERIFY(image.open(QIODevice::WriteOnly));
        QVERIFY(image.write(QByteArrayLiteral(
                    "lead-in%PDF-1.7\n1 0 obj\n<< /Type /Catalog >>\nendobj\n%%EOFtrail")) > 0);
    }
    sak::PartitionManagerPanel panel;
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_native =
        qScopeGuard([]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); });

    int rows = -1;
    bool partial_notice = true;
    QTimer driver;
    driver.setInterval(10);
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* input = qobject_cast<QInputDialog*>(modal)) {
            input->setTextValue(image_path);
            input->accept();
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            for (QAbstractButton* button : box->buttons()) {
                if (button->text() == QStringLiteral("Raw Path")) {
                    button->click();
                    return;
                }
            }
            box->accept();
        } else if (auto* files = qobject_cast<QFileDialog*>(modal)) {
            files->setDirectory(destination.path());
            static_cast<QDialog*>(files)->accept();
        } else if (auto* dialog = qobject_cast<QDialog*>(modal)) {
            auto* table = dialog->findChild<QTableWidget*>(
                QStringLiteral("partitionFileRecoveryCandidateTable"));
            if (table != nullptr) {
                rows = table->rowCount();
                partial_notice = dialog->findChild<QLabel*>(QStringLiteral(
                                     "partitionFileRecoveryPartialNotice")) != nullptr;
                dialog->reject();
            }
        }
    });
    driver.start();
    QVERIFY(QMetaObject::invokeMethod(&panel, "onDataRecovery", Qt::DirectConnection));
    driver.stop();
    QCOMPARE(rows, 1);
    QVERIFY2(!partial_notice, "A whole scan has nothing to warn about");
}

void PartitionManagerPanelTests::restoreImageSourceMapsDeviceGuid() {
    const auto inventory = imageSourceMappingInventory();
    QCOMPARE(imageSourceRelation(inventory,
                                 QStringLiteral("C:/Mount/Backup/image.img"),
                                 QStringLiteral("\\\\?\\Volume{TARGET}"),
                                 QStringLiteral("C:/Mount/Backup/")),
             std::optional<bool>{true});
    QCOMPARE(imageSourceRelation(inventory,
                                 QStringLiteral("D:/Mount/Backup/image.img"),
                                 QStringLiteral("\\\\?\\Volume{OTHER}"),
                                 QStringLiteral("D:/Mount/Backup/")),
             std::optional<bool>{false});
}

void PartitionManagerPanelTests::restoreImageSourceRefusesDriveRootWithoutIdentity() {
    const auto inventory = imageSourceMappingInventory();
    QVERIFY(!imageSourceRelation(
                 inventory, QStringLiteral("C:/image.img"), QString(), QStringLiteral("C:/"))
                 .has_value());
    QVERIFY(!imageSourceRelation(
                 inventory, QStringLiteral("D:/image.img"), QString(), QStringLiteral("D:/"))
                 .has_value());
}

void PartitionManagerPanelTests::restoreImageSourceMapsVolumeGuidRoot() {
    const auto inventory = imageSourceMappingInventory();
    QCOMPARE(imageSourceRelation(inventory,
                                 QStringLiteral("//?/Volume{TARGET}/image.img"),
                                 QString(),
                                 QStringLiteral("//?/Volume{TARGET}/")),
             std::optional<bool>{true});
}

void PartitionManagerPanelTests::restoreImageSourceRefusesAmbiguousIdentity() {
    auto inventory = imageSourceMappingInventory();
    inventory.disks[1].partitions[0].volume->volume_guid =
        QStringLiteral("\\\\?\\Volume{TARGET}\\");
    QVERIFY(!imageSourceRelation(inventory,
                                 QStringLiteral("C:/Mount/Backup/image.img"),
                                 QStringLiteral("\\\\?\\Volume{TARGET}"),
                                 QStringLiteral("C:/Mount/Backup/"))
                 .has_value());
}

void PartitionManagerPanelTests::restoreImageSourceRefusesUnmappedIdentity() {
    const auto inventory = imageSourceMappingInventory();
    QVERIFY(!imageSourceRelation(inventory,
                                 QStringLiteral("C:/Mount/Unknown/image.img"),
                                 QString(),
                                 QStringLiteral("C:/Mount/Unknown/"))
                 .has_value());
    QVERIFY(!imageSourceRelation(
                 inventory, QStringLiteral("Z:/image.img"), QString(), QStringLiteral("Z:/"))
                 .has_value());
    QVERIFY(!imageSourceRelation(inventory,
                                 QStringLiteral("C:/image.img"),
                                 QStringLiteral("\\\\?\\Volume{UNKNOWN}"),
                                 QStringLiteral("C:/"))
                 .has_value());
    auto missing_guid = inventory;
    missing_guid.disks[0].partitions[0].volume->volume_guid.clear();
    QVERIFY(!imageSourceRelation(missing_guid,
                                 QStringLiteral("C:/image.img"),
                                 QStringLiteral("\\\\?\\Volume{TARGET}"),
                                 QStringLiteral("C:/"))
                 .has_value());
}

void PartitionManagerPanelTests::restoreImageSourceRefusesUncAliases() {
    const auto inventory = imageSourceMappingInventory();
    for (const QString& path : {QStringLiteral("//server/share/image.img"),
                                QStringLiteral("//localhost/C$/image.img"),
                                QStringLiteral("//127.0.0.1/C$/image.img"),
                                QStringLiteral("//?/UNC/server/share/image.img")}) {
        QVERIFY(!imageSourceRelation(inventory, path, QString(), QString()).has_value());
    }
}

void PartitionManagerPanelTests::runtimeManifestUsesCanonicalTrustedResolver() {
    const QString source = readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    QVERIFY2(!source.isEmpty(), "partition manager source could not be read");
    QCOMPARE(source.count(
                 QStringLiteral("PartitionFileSystemToolManifest::resolveRuntimeManifestPath()")),
             1);
    QVERIFY(!source.contains(QStringLiteral("QString runtimeFilesystemManifestPath()")));
    QVERIFY(!source.contains(QStringLiteral("kRuntimeManifestSourceFallbackDepth")));
}

void PartitionManagerPanelTests::propertiesActionIsFirstClass() {
    sak::PartitionManagerPanel panel;

    const auto buttons = panel.findChildren<QToolButton*>();
    QVERIFY2(hasActionButton(
                 buttons, QStringLiteral("Properties"), QStringLiteral("Show selected properties")),
             "Properties should be a real sidebar action");
    QVERIFY2(hasActionButton(
                 buttons, QStringLiteral("Explore Partition"), QStringLiteral("Open in Explorer")),
             "Explore should be a real sidebar action");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Data Recovery"),
                             QStringLiteral("Standalone tool: scan an image or raw volume and "
                                            "restore found files now (runs immediately, not added "
                                            "to the queue)")),
             "Data Recovery should expose image and raw path recovery");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Disk Benchmark"),
                             QStringLiteral("Open Benchmark and Diagnostics")),
             "Disk Benchmark should route to the existing benchmark panel");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Make Bootable Media"),
                             QStringLiteral("Open Image Flasher")),
             "Bootable media should route to Image Flasher");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Space Analyzer"),
                             QStringLiteral("Analyze tree, file, and file-type usage")),
             "Space Analyzer should be a read-only action");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Quick Partition"),
                             QStringLiteral("Queue custom or equal-size disk layout")),
             "Quick Partition should be a real queued disk-layout action");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Extend Partition"),
                             QStringLiteral("Extend into adjacent free space")),
             "Extend Partition should be a queued resize path");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Manage BitLocker"),
                             QStringLiteral("Review BitLocker status and open Windows management")),
             "Manage BitLocker should show in-app status before Windows management");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Disk Defrag"),
                             QStringLiteral("Review defrag/ReTrim commands and open Windows "
                                            "Optimize Drives")),
             "Disk Defrag should show in-app guidance before Windows Optimize Drives");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Erase SSD (TRIM + Overwrite)"),
                             QStringLiteral("Queue SSD/NVMe ReTrim plus full-disk overwrite")),
             "SSD erase should expose a queued ReTrim and overwrite path");
    // Each name says what the action does. These three names promised something the code never
    // did: an alignment pass (it TRIMs one volume), a surface read (it scans file systems), and an
    // ATA/NVMe sanitize (it TRIMs and overwrites). None may come back.
    for (const QString& misleading : {QStringLiteral("Partition Alignment"),
                                      QStringLiteral("Surface Test"),
                                      QStringLiteral("SSD Secure Erase"),
                                      QStringLiteral("Change Serial Number")}) {
        QVERIFY2(findToolButtonByName(&panel, misleading) == nullptr, qPrintable(misleading));
    }
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("TRIM SSD Volume"),
                             QStringLiteral("Send TRIM for the selected volume "
                                            "(Optimize-Volume -ReTrim)")),
             "TRIM must be named for what it does");
    QVERIFY2(hasActionButton(buttons,
                             QStringLiteral("Scan File Systems"),
                             QStringLiteral("Scan every volume on the selected disk for "
                                            "file-system errors without repairing (runs "
                                            "immediately, not added to the queue)")),
             "The file-system scan must be named for what it does");
}

void PartitionManagerPanelTests::propertiesDialogShowsRawFilesystemMetadata() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    auto& volume = inventory.disks[0].partitions[0].volume.value();
    volume.file_system = QStringLiteral("ext4");
    volume.file_system_source = sak::PartitionFileSystemDetector::rawSignatureSource();
    volume.file_system_details = {QStringLiteral("Block size: 4096"),
                                  QStringLiteral("Total blocks: 2048"),
                                  QStringLiteral("Volume label: SAK_EXT4")};
    panel.setTestInventoryForReview(inventory);

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    auto* fileSystem = table->item(1, 1);
    QVERIFY2(fileSystem != nullptr, "File system cell should exist");
    QVERIFY(fileSystem->toolTip().contains(QStringLiteral("Block size: 4096")));
    auto* browseButton = findToolButtonByName(&panel,
                                              QStringLiteral("Browse Non-Windows File System"));
    QVERIFY2(browseButton != nullptr, "Non-native filesystem browse action should exist");
    QVERIFY(browseButton->isEnabled());
    QCOMPARE(browseButton->toolTip(), QStringLiteral("Browse read-only ext4 directory entries"));

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Properties dialog should open");
        auto* properties =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionPropertiesTable"));
        QVERIFY2(properties != nullptr, "Properties table should exist");
        const QString metadata = propertyTableValue(properties,
                                                    QStringLiteral("File system metadata"));
        // All three probe lines, in order. The two contains() checks skipped over the middle
        // line entirely, so a dropped or reordered detail was invisible.
        QCOMPARE(metadata,
                 QStringLiteral("Block size: 4096\nTotal blocks: 2048\nVolume label: SAK_EXT4"));
        inspected = true;
        dialog->reject();
    });

    auto* propertiesButton = findToolButtonByName(&panel, QStringLiteral("Properties"));
    QVERIFY2(propertiesButton != nullptr, "Properties action should exist");
    pressAction(propertiesButton);
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::propertiesAndInspectShowRawFilesystemSanityNotes() {
    sak::PartitionManagerPanel panel;
    configureRawMetadataPanel(
        &panel,
        QStringLiteral("XFS"),
        {QStringLiteral("Block size: 4096"),
         QStringLiteral("Data blocks: 32768"),
         QStringLiteral("Metadata sanity: XFS superblock geometry is internally consistent")});

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    auto* fileSystem = table->item(1, 1);
    QVERIFY2(fileSystem != nullptr, "File system cell should exist");
    QVERIFY(fileSystem->toolTip().contains(QStringLiteral("Metadata sanity: XFS")));

    auto* checkButton = findToolButtonByName(&panel,
                                             QStringLiteral("Check Non-Windows File System"));
    QVERIFY2(checkButton != nullptr, "Non-native filesystem check action should exist");
    QVERIFY(checkButton->isEnabled());
    // The tooltip is built by .arg(file_system) from one shared template, so the two fragments
    // held even if the WRONG filesystem name was interpolated into an XFS partition's action.
    QCOMPARE(checkButton->toolTip(),
             QStringLiteral("Show the XFS metadata sanity results from the last disk scan "
                            "(Refresh Disks re-runs the scan)"));
    verifyMetadataCheckDialog(checkButton,
                              QStringLiteral("Metadata sanity: XFS superblock geometry is "
                                             "internally consistent"));
    verifyXfsPropertiesAndInspect(&panel);

    sak::PartitionManagerPanel apfsPanel;
    configureRawMetadataPanel(
        &apfsPanel,
        QStringLiteral("APFS"),
        {QStringLiteral("Block size: 4096"),
         QStringLiteral("Container blocks: 4096"),
         QStringLiteral(
             "Metadata sanity: APFS container block geometry is internally consistent")});
    auto* apfsCheck = findToolButtonByName(&apfsPanel,
                                           QStringLiteral("Check Non-Windows File System"));
    QVERIFY2(apfsCheck != nullptr, "APFS non-native filesystem check action should exist");
    QVERIFY(apfsCheck->isEnabled());
    QCOMPARE(apfsCheck->toolTip(),
             QStringLiteral("Show the APFS metadata sanity results from the last disk scan "
                            "(Refresh Disks re-runs the scan)"));
    verifyMetadataCheckDialog(apfsCheck,
                              QStringLiteral("Metadata sanity: APFS container block geometry is "
                                             "internally consistent"));
}

// F4 (operation proof, 2026-11-11): Resize offered shrinking a FAT32 or exFAT partition, and Apply
// refused it ("Target size outside supported range"). Windows neither shrinks nor grows them
// (testpc1, 2026-11-12), so the dialog offers no other size, says why, and does not offer Add to
// Queue; nor does it speak of Windows online resize.
void PartitionManagerPanelTests::resizeSaysWindowsCannotResizeFat32() const {
    for (const QString& file_system : {QStringLiteral("FAT32"), QStringLiteral("exFAT")}) {
        for (const bool grow : {false, true}) {
            sak::PartitionManagerPanel panel;
            auto inventory = unallocatedAllocateInventoryFixture();
            inventory.disks[0].partitions[0].volume->file_system = file_system;
            panel.setTestInventoryForReview(inventory);
            auto* table = panel.findChild<QTableWidget*>();
            QVERIFY2(table != nullptr, "Partition table should exist");
            table->selectRow(1);
            bool inspected = false;
            QString status;
            bool accept_enabled = true;
            const ScopedModalInspection inspection([&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                const auto reject_on_return = rejectDialogOnReturn(dialog);
                QVERIFY2(dialog != nullptr, "Resize dialog should open");
                auto* size =
                    findAccessibleWidget<QSpinBox>(dialog, QStringLiteral("Target partition size"));
                QVERIFY(size != nullptr);
                const int current = size->value();
                QCOMPARE(size->minimum(), current);
                QCOMPARE(size->maximum(), current);
                size->setValue(current + (grow ? 64 : -64));
                QCOMPARE(size->value(), current);
                auto* label = findAccessibleWidget<QLabel>(
                    dialog, QStringLiteral("Move resize support status"));
                QVERIFY(label != nullptr);
                status = label->text();
                for (const auto* text : dialog->findChildren<QLabel*>()) {
                    QVERIFY2(!text->text().contains(QStringLiteral("Windows online resize")),
                             qPrintable(text->text()));
                }
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                QVERIFY(buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr);
                accept_enabled = buttons->button(QDialogButtonBox::Ok)->isEnabled();
                inspected = true;
                dialog->reject();
            });
            auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
            QVERIFY2(resize != nullptr, "Resize action should exist");
            pressAction(resize);
            QVERIFY(inspected);
            QVERIFY2(status == QStringLiteral("Windows cannot shrink or grow FAT32 or exFAT "
                                              "partitions. Back up the files, then delete and "
                                              "recreate the partition at the size you want."),
                     qPrintable(file_system + QStringLiteral(": ") + status));
            QVERIFY2(!accept_enabled, qPrintable(file_system));
        }
    }
}

// No file system's Resize dialog offers a size its queue then refuses (the capture of 1db87df4
// offered an APFS partition 1 MB): the smallest and the largest size each dialog offers are
// sizes the queue's rule takes (PartitionFileSystemRegistry::windowsResizeBlocker, which the
// safety validator applies; ext is resized by S.A.K.'s own tools, both ways). A file system the
// queue resizes neither way, or whose Resize is not offered at all, offers only its own size.
void PartitionManagerPanelTests::resizeOffersOnlySizesTheQueueTakes() const {
    for (const QString& file_system : {QStringLiteral("NTFS"),
                                       QStringLiteral("ReFS"),
                                       QStringLiteral("FAT32"),
                                       QStringLiteral("exFAT"),
                                       QStringLiteral("APFS"),
                                       QStringLiteral("ext4"),
                                       QStringLiteral("HFS+")}) {
        sak::PartitionManagerPanel panel;
        auto inventory = unallocatedAllocateInventoryFixture();
        inventory.disks[0].partitions[0].volume->file_system = file_system;
        const uint64_t current_bytes = inventory.disks[0].partitions[0].size_bytes;
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
        QVERIFY2(resize != nullptr, "Resize action should exist");
        if (!resize->isEnabled()) {
            continue;  // Not offered at all, so nothing is offered that the queue refuses.
        }
        int minimum = 0;
        int maximum = 0;
        int current = 0;
        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY2(dialog != nullptr, "Resize dialog should open");
            auto* size = findAccessibleWidget<QSpinBox>(dialog,
                                                        QStringLiteral("Target partition size"));
            QVERIFY(size != nullptr);
            current = size->value();
            minimum = size->minimum();
            maximum = size->maximum();
            inspected = true;
            dialog->reject();
        });
        pressAction(resize);
        QVERIFY2(inspected, qPrintable(file_system));
        constexpr uint64_t kMiB = 1024ULL * 1024ULL;
        for (const int offered : {minimum, maximum}) {
            if (offered == current) {
                continue;
            }
            const QString refusal =
                file_system == QStringLiteral("ext4")
                    ? QString()
                    : sak::PartitionFileSystemRegistry::windowsResizeBlocker(
                          file_system, current_bytes, static_cast<uint64_t>(offered) * kMiB);
            QVERIFY2(refusal.isEmpty(),
                     qPrintable(QStringLiteral("%1 offers %2 MB (current %3 MB): %4")
                                    .arg(file_system)
                                    .arg(offered)
                                    .arg(current)
                                    .arg(refusal)));
        }
        if (file_system == QStringLiteral("NTFS") || file_system == QStringLiteral("ext4")) {
            QVERIFY2(minimum < current && current < maximum, qPrintable(file_system));
        }
    }
}

namespace {

/// What the Resize dialog shows of a partition's size and the free space after it.
struct ResizeSizeLook {
    bool opened{false};
    bool size_enabled{false};
    bool handle_enabled{false};
    QString adjacent_free;
    QString preview;               ///< the size preview's rows, as it tells a screen reader
    int usable_colour_pixels{-1};  ///< pixels of the Max online bar's "can grow into" color
    QImage handle_image;           ///< the size handle as drawn
};

/// The pixels of @p image in exactly @p colour.
int pixelsOfColour(const QImage& image, const QColor& colour) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            count += image.pixel(x, y) == colour.rgb() ? 1 : 0;
        }
    }
    return count;
}

/// The pixels of @p widget drawn in exactly @p colour.
int pixelsOfColour(QWidget* widget, const QColor& colour) {
    return pixelsOfColour(widget->grab().toImage(), colour);
}

/// Applies the theme a fix batch 5 (G) paint test row asks for, and returns the color a disabled
/// control is drawn in there.
QColor applyThemeForRow(bool dark) {
    sak::ui::applyWindows11Theme(*qApp,
                                 dark ? sak::ui::AppThemeMode::Dark : sak::ui::AppThemeMode::Light);
    return QColor(
        QString::fromLatin1(dark ? sak::ui::kColorDarkTextDisabled : sak::ui::kColorTextDisabled));
}

/// The Resize dialog's size handle: whether it is on, and how it is drawn.
void readResizeSizeHandle(QDialog* dialog, ResizeSizeLook* look) {
    auto* handle = findAccessibleWidget<QSlider>(dialog,
                                                 QStringLiteral("Target partition size handle"));
    if (handle == nullptr) {
        return;
    }
    look->handle_enabled = handle->isEnabled();
    look->handle_image = handle->grab().toImage();
}

/// Opens Resize/Move on @p row of a panel holding @p inventory and reads it. Not opened when the
/// panel does not offer Resize there.
ResizeSizeLook lookAtResizeSize(const sak::PartitionInventory& inventory, int row) {
    ResizeSizeLook look;
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
    if (table == nullptr || resize == nullptr) {
        return look;
    }
    table->selectRow(row);
    if (!resize->isEnabled()) {
        return look;
    }
    const ScopedModalInspection inspection([&look]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        QCoreApplication::processEvents();
        look.opened = true;
        const auto* size = findAccessibleWidget<QSpinBox>(dialog,
                                                          QStringLiteral("Target partition size"));
        look.size_enabled = size != nullptr && size->isEnabled();
        readResizeSizeHandle(dialog, &look);
        for (const auto* label : dialog->findChildren<QLabel*>()) {
            if (label->accessibleDescription() ==
                QStringLiteral("Contiguous free space after selected partition")) {
                look.adjacent_free = label->text();
            }
        }
        if (auto* preview =
                dialog->findChild<QWidget*>(QStringLiteral("partitionOperationSizePreview"))) {
            look.preview = preview->accessibleDescription();
            look.usable_colour_pixels =
                pixelsOfColour(preview, QColor(QString::fromLatin1(sak::ui::kColorWarning)));
        }
        dialog->reject();
    });
    pressAction(resize);
    return look;
}

/// The texts a Resize dialog shows for a size that cannot change: Max online is @p current, and
/// any free space after the partition is not usable for @p file_system.
struct FixedSizeTexts {
    QString current;
    QString free_after;  ///< empty when nothing follows the partition
    QString file_system;
};

/// Why @p look does not show a size that cannot change plainly, or empty.
QString fixedSizeProblem(const ResizeSizeLook& look, const FixedSizeTexts& texts) {
    QStringList problems;
    if (look.size_enabled || look.handle_enabled) {
        problems.append(QStringLiteral("a size control is live"));
    }
    if (look.usable_colour_pixels != 0) {
        problems.append(QStringLiteral("Max online is drawn as space to grow into"));
    }
    if (!look.preview.contains(QStringLiteral("Max online: ") + texts.current +
                               QStringLiteral(", the current size"))) {
        problems.append(QStringLiteral("Max online is not the current size"));
    }
    const QString not_usable = QStringLiteral("not usable for ") + texts.file_system;
    if (!texts.free_after.isEmpty() &&
        (look.adjacent_free != texts.free_after + QStringLiteral(", ") + not_usable ||
         !look.preview.contains(QStringLiteral("free space ") + not_usable))) {
        problems.append(QStringLiteral("the free space is not said to be ") + not_usable);
    }
    return problems.join(QStringLiteral("; "));
}

/// Why @p look of a size that can change is not as it was before fix batch 4, or empty.
QString resizableSizeProblem(const ResizeSizeLook& look,
                             const QString& current,
                             const QString& free_after) {
    QStringList problems;
    if (!look.size_enabled || !look.handle_enabled) {
        problems.append(QStringLiteral("a size control is off"));
    }
    if (look.usable_colour_pixels <= 0) {
        problems.append(QStringLiteral("Max online is not drawn as space to grow into"));
    }
    if (look.adjacent_free != free_after ||
        !look.preview.contains(QStringLiteral("Max online: ") + current +
                               QStringLiteral(" current + ") + free_after +
                               QStringLiteral(" free"))) {
        problems.append(QStringLiteral("the free space reads differently"));
    }
    return problems.join(QStringLiteral("; "));
}

}  // namespace

// Fix batch 4 (B): the capture of d8c27a15 gave a FAT32 partition "Adjacent free after: 21.89 GB"
// and a Max online bar of "2.00 GB current + 21.89 GB free" across its whole width, in the color
// of space it can grow into, with a size handle that looked live. Where the queue refuses every
// size change (FAT32, exFAT, a file system S.A.K. does not resize or could not identify, and an
// APFS partition, which only grows, with nothing after it), Max online is the current size in a
// muted color, the free space is said to be not usable for that file system, and the size controls
// are off. HFS+ offers no Resize at all. NTFS, ReFS, ext4 and an APFS partition with room after it
// are as they were. Row 1 has 128 MB free after it; row 3, the disk's second partition, none.
void PartitionManagerPanelTests::resizeShowsNoUsableFreeSpaceWhereTheSizeCannotChange() const {
    struct Case {
        const char* file_system;
        int row;
        bool fixed;
    };
    const QString current = sak::formatPartitionBytes(256 * kTestMegabyteBytes);
    const QString free_after = sak::formatPartitionBytes(128 * kTestMegabyteBytes);
    for (const Case& test : {Case{"FAT32", 1, true},
                             Case{"exFAT", 1, true},
                             Case{"UDF", 1, true},
                             Case{"RAW", 1, true},
                             Case{"HFS+", 1, true},
                             Case{"APFS", 3, true},
                             Case{"APFS", 1, false},
                             Case{"NTFS", 1, false},
                             Case{"ReFS", 1, false},
                             Case{"ext4", 1, false}}) {
        const QString name = QString::fromLatin1(test.file_system);
        auto inventory = unallocatedAllocateInventoryFixture();
        inventory.disks[0].partitions[test.row == 1 ? 0 : 1].volume->file_system = name;
        const ResizeSizeLook look = lookAtResizeSize(inventory, test.row);
        if (!look.opened) {
            QVERIFY2(test.fixed, qPrintable(name + QStringLiteral(": Resize is not offered")));
            continue;
        }
        const FixedSizeTexts texts{
            .current = current,
            .free_after = test.row == 1 ? free_after : QString(),
            .file_system = name == QStringLiteral("RAW")
                               ? QStringLiteral("a file system S.A.K. could not identify")
                               : name};
        const QString problem = test.fixed ? fixedSizeProblem(look, texts)
                                           : resizableSizeProblem(look, current, free_after);
        QVERIFY2(problem.isEmpty(),
                 qPrintable(name + QStringLiteral(": ") + problem + QStringLiteral(" | ") +
                            look.adjacent_free + QStringLiteral(" | ") + look.preview));
    }
}

void PartitionManagerPanelTests::aDisabledSizeHandleKnobIsDrawnDisabled_data() const {
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

// Fix batch 5 (G): in Resize with a size that cannot change (FAT32), the size box was grayed and
// the size handle's knob was still the enabled blue: the theme's handle rule had no disabled
// state. A disabled slider's knob is drawn in the theme's disabled color, the color of the
// grayed box's text; an enabled one (NTFS) keeps the accent.
void PartitionManagerPanelTests::aDisabledSizeHandleKnobIsDrawnDisabled() const {
    QFETCH(bool, dark);
    const auto light =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    const QColor disabled = applyThemeForRow(dark);
    const QColor accent(QString::fromLatin1(sak::ui::kColorPrimary));
    for (const QString& file_system : {QStringLiteral("FAT32"), QStringLiteral("NTFS")}) {
        auto inventory = unallocatedAllocateInventoryFixture();
        inventory.disks[0].partitions[0].volume->file_system = file_system;
        const ResizeSizeLook look = lookAtResizeSize(inventory, 1);
        QVERIFY2(look.opened, qPrintable(file_system));
        const bool fixed = file_system == QStringLiteral("FAT32");
        QCOMPARE(look.handle_enabled, !fixed);
        const int accent_pixels = pixelsOfColour(look.handle_image, accent);
        const int disabled_pixels = pixelsOfColour(look.handle_image, disabled);
        QVERIFY2(fixed ? (accent_pixels == 0 && disabled_pixels > 0) : accent_pixels > 0,
                 qPrintable(QStringLiteral("%1 size handle: %2 accent, %3 disabled pixels")
                                .arg(file_system)
                                .arg(accent_pixels)
                                .arg(disabled_pixels)));
    }
}

void PartitionManagerPanelTests::aDisabledSizeBarDrawsItsHandlesDisabled_data() const {
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

// Fix batch 5 (G): the size bar draws its drag handles itself, in the palette's Highlight, which
// was the accent blue in the disabled state too. Create Partition's bar, with a handle at each
// end of the new partition, draws them in the theme's disabled color when it is disabled.
void PartitionManagerPanelTests::aDisabledSizeBarDrawsItsHandlesDisabled() const {
    QFETCH(bool, dark);
    const auto light =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    const QColor disabled = applyThemeForRow(dark);
    const QColor accent(QString::fromLatin1(sak::ui::kColorPrimary));
    sak::PartitionManagerPanel panel;
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition Manager table should exist");
    addUnallocatedTestSelection(table);
    int enabled_accent = -1;
    int disabled_accent = -1;
    int disabled_handles = -1;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (dialog == nullptr) {
            return;
        }
        QCoreApplication::processEvents();
        if (auto* preview =
                dialog->findChild<QWidget*>(QStringLiteral("partitionOperationSizePreview"))) {
            enabled_accent = pixelsOfColour(preview, accent);
            preview->setEnabled(false);
            disabled_accent = pixelsOfColour(preview, accent);
            disabled_handles = pixelsOfColour(preview, disabled);
        }
        dialog->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onCreatePartition", Qt::DirectConnection));
    QVERIFY2(enabled_accent > 0 && disabled_accent == 0 && disabled_handles > 0,
             qPrintable(QStringLiteral("%1 accent enabled; %2 accent and %3 disabled pixels "
                                       "disabled")
                            .arg(enabled_accent)
                            .arg(disabled_accent)
                            .arg(disabled_handles)));
}

void PartitionManagerPanelTests::aDisabledLogSwitchIsDrawnDisabled_data() const {
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

// Fix batch 5 (G): the Log switch draws itself, and its track, switched on, was the accent blue
// with the switch disabled as well. Disabled, it is drawn in the theme's disabled color.
void PartitionManagerPanelTests::aDisabledLogSwitchIsDrawnDisabled() const {
    QFETCH(bool, dark);
    const auto light =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    const QColor disabled = applyThemeForRow(dark);
    const QColor accent(QString::fromLatin1(sak::ui::kColorPrimary));
    sak::PartitionManagerPanel panel;
    sak::LogToggleSwitch* log = panel.logToggle();
    QVERIFY(log != nullptr);
    log->setChecked(true);
    QVERIFY(pixelsOfColour(log, accent) > 0);
    log->setEnabled(false);
    const int accent_pixels = pixelsOfColour(log, accent);
    const int disabled_pixels = pixelsOfColour(log, disabled);
    QVERIFY2(accent_pixels == 0 && disabled_pixels > 0,
             qPrintable(QStringLiteral("%1 accent, %2 disabled pixels")
                            .arg(accent_pixels)
                            .arg(disabled_pixels)));
}

// An APFS partition grows in place only (coordinator, 2026-11-12): the dialog accepts a grow and
// says the container is grown afterwards, and offers no size below the current one (the capture
// of 1db87df4 offered 1 MB, then refused it), nor speaks of Windows online resize.
void PartitionManagerPanelTests::resizeGrowsAnApfsPartitionOnly() const {
    for (const bool grow : {true, false}) {
        sak::PartitionManagerPanel panel;
        auto inventory = unallocatedAllocateInventoryFixture();
        inventory.disks[0].partitions[0].volume->file_system = QStringLiteral("APFS");
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        bool inspected = false;
        QString status;
        bool accept_enabled = !grow;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY2(dialog != nullptr, "Resize dialog should open");
            auto* size = findAccessibleWidget<QSpinBox>(dialog,
                                                        QStringLiteral("Target partition size"));
            QVERIFY(size != nullptr);
            const int current = size->value();
            QCOMPARE(size->minimum(), current);
            QVERIFY(size->maximum() > current);
            size->setValue(current + (grow ? 64 : -64));
            QCOMPARE(size->value(), grow ? current + 64 : current);
            auto* label =
                findAccessibleWidget<QLabel>(dialog, QStringLiteral("Move resize support status"));
            QVERIFY(label != nullptr);
            status = label->text();
            for (const auto* text : dialog->findChildren<QLabel*>()) {
                QVERIFY2(!text->text().contains(QStringLiteral("Windows online resize")),
                         qPrintable(text->text()));
            }
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr);
            accept_enabled = buttons->button(QDialogButtonBox::Ok)->isEnabled();
            inspected = true;
            dialog->reject();
        });
        auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
        QVERIFY2(resize != nullptr && resize->isEnabled(), "Resize is offered for APFS");
        pressAction(resize);
        QVERIFY(inspected);
        QCOMPARE(status,
                 grow ? QStringLiteral("This grows the partition only. Then use APFS container "
                                       "actions > Resize container to fill partition.")
                      : QStringLiteral("Choose a target size different from the current size."));
        QCOMPARE(accept_enabled, grow);
    }
}

void PartitionManagerPanelTests::extFilesystemWriteActionsQueueWithConfirmation() const {
    queueExtFormatAndVerify();
    queueLinuxSwapFormatAndVerify();
    queueApfsFormatAndVerify();
    queueExtRepairAndVerify();
    queueHfsRepairAndVerify();
    queueGeneratedApfsRepairAndVerify();
    foreignApfsOffersOnlyTheMetadataCheck();
    largeGeneratedApfsSaysWhyNoRepair();
    queueExtResizeAndVerify(true);
    queueExtResizeAndVerify(false);
}

void PartitionManagerPanelTests::apfsContainerActionAllowsWritableApfsVolumes() {
    queueApfsContainerSnapshotAndVerify();
    queueApfsVolumeLabelChangeAndVerify();

    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    setRawFileSystem(
        &inventory.disks[0].partitions[0].volume.value(),
        QStringLiteral("APFS"),
        {QStringLiteral(
            "Metadata sanity: APFS container block geometry is internally consistent")});
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();

    // A non-generated (real Apple) APFS volume: snapshot/resize and rename are all COW-certified
    // for foreign containers (host apfsck + macOS-kernel mount/listSnapshots/fsck), so the APFS
    // Container action now enables for it too.
    auto* button = findToolButtonByName(&panel, QStringLiteral("APFS Container"));
    QVERIFY2(button != nullptr, "APFS Container action should exist");
    QVERIFY2(button->isEnabled(), "APFS Container should enable for a foreign APFS volume");
    QVERIFY(button->toolTip().contains(QStringLiteral("Queue an APFS container action")));

    auto* changeLabel = findToolButtonByName(&panel, QStringLiteral("Change Label"));
    QVERIFY2(changeLabel != nullptr, "Change Label action should exist");
    QVERIFY2(changeLabel->isEnabled(), "Change Label should enable for a foreign APFS volume");
    QVERIFY(changeLabel->toolTip().contains(QStringLiteral("Rename this APFS volume")));

    bool handled = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Change Label input dialog should open");
        dialog->setTextValue(QStringLiteral("ForeignRenamed"));
        handled = true;
        dialog->accept();
    });
    pressAction(changeLabel);
    QVERIFY(handled);
    verifySingleQueuedOperation(&panel,
                                QStringLiteral("APFS Change Volume Label - Disk 0 Partition 1"));
    const auto operations = panel.testQueuedOperationsForReview();
    QCOMPARE(operations.size(), 1);
    QVERIFY(
        operations.first().payload.value(QStringLiteral("apfs_cow_mutation_certified")).toBool());
    QVERIFY(
        !operations.first().payload.contains(QStringLiteral("apfs_generated_layout_confirmed")));
}

// A scan without administrator rights cannot read BitLocker, so the dialog whose whole job is
// BitLocker said "Unknown until Apply" on a protected volume, and Queue Unlock stayed off even when
// it was locked. Opening it now reads the state with administrator rights, then shows it.
void PartitionManagerPanelTests::manageBitLockerReadsWhatAStandardScanCannot() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    auto& pending = *inventory.disks[0].partitions[0].volume;
    pending.bitlocker_state_known = false;
    pending.administrator_state_pending = true;
    panel.setTestInventoryForReview(inventory);

    auto read = inventory;
    auto& known = *read.disks[0].partitions[0].volume;
    known.bitlocker_state_known = true;
    known.bitlocker_enabled = true;
    known.bitlocker_locked = true;
    known.administrator_state_pending = false;
    read.layout_hash = sak::StorageInventoryWorker::layoutHash(read);
    int elevated_scans = 0;
    panel.setTestElevatedInventoryScannerForReview([&](const auto& /*should_cancel*/) {
        ++elevated_scans;
        return sak::StorageInventoryScanResult{.inventory = read, .cancelled = false};
    });

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    auto* button = findToolButtonByName(&panel, QStringLiteral("Manage BitLocker"));
    QVERIFY2(button != nullptr, "Manage BitLocker action should exist");

    QString protection;
    QString lock_state;
    bool unlock_enabled = false;
    QTimer watcher;
    QObject::connect(&watcher, &QTimer::timeout, &watcher, [&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr ||
            dialog->objectName() != QStringLiteral("partitionBitLockerDialog")) {
            return;
        }
        auto* status =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionBitLockerStatusTable"));
        if (status != nullptr) {
            protection = propertyTableValue(status, QStringLiteral("Protection"));
            lock_state = propertyTableValue(status, QStringLiteral("Lock state"));
        }
        for (auto* push : dialog->findChildren<QPushButton*>()) {
            if (push->text() == QStringLiteral("Queue Unlock")) {
                unlock_enabled = push->isEnabled();
            }
        }
        dialog->reject();
    });
    watcher.start(20);
    pressAction(button);
    QTRY_VERIFY_WITH_TIMEOUT(!protection.isEmpty(), 10'000);
    QCOMPARE(elevated_scans, 1);
    QCOMPARE(protection, QStringLiteral("Protection on"));
    QCOMPARE(lock_state, QStringLiteral("Locked"));
    QVERIFY(unlock_enabled);

    // Read once: the state is known now, so opening it again asks for nothing.
    protection.clear();
    table->selectRow(1);
    pressAction(button);
    QTRY_VERIFY_WITH_TIMEOUT(!protection.isEmpty(), 10'000);
    QCOMPARE(elevated_scans, 1);
}

// Round 8: a protected volume offered Suspend and Resume together. Only the action that applies
// is offered: Suspend while protection is on, Resume while it is suspended, Unlock while locked.
void PartitionManagerPanelTests::manageBitLockerOffersOnlyTheActionThatApplies() {
    struct Case {
        const char* name;
        bool enabled;
        bool encrypted;
        bool locked;
        bool unlock;
        bool suspend;
        bool resume;
        const char* protection;
    };
    const QList<Case> cases = {
        {"protected", true, true, false, false, true, false, "Protection on"},
        {"suspended", false, true, false, false, false, true, "Protection suspended"},
        {"locked", true, true, true, true, false, false, "Protection on"},
    };
    for (const Case& state : cases) {
        sak::PartitionManagerPanel panel;
        auto inventory = applyReviewInventoryFixture();
        auto& volume = *inventory.disks[0].partitions[0].volume;
        volume.bitlocker_state_known = true;
        volume.bitlocker_enabled = state.enabled;
        volume.bitlocker_encrypted = state.encrypted;
        volume.bitlocker_locked = state.locked;
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        table->selectRow(1);
        auto* button = findToolButtonByName(&panel, QStringLiteral("Manage BitLocker"));
        QVERIFY(button != nullptr);
        QString seen;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            if (dialog == nullptr) {
                return;
            }
            const auto enabled = [dialog](const char* name) {
                auto* action = findAccessibleWidget<QPushButton>(dialog, QString::fromLatin1(name));
                return action != nullptr && action->isEnabled();
            };
            auto* status =
                dialog->findChild<QTableWidget*>(QStringLiteral("partitionBitLockerStatusTable"));
            seen = QStringLiteral("unlock=%1 suspend=%2 resume=%3 protection=%4")
                       .arg(enabled("Queue BitLocker unlock"))
                       .arg(enabled("Queue BitLocker suspend"))
                       .arg(enabled("Queue BitLocker resume"))
                       .arg(status != nullptr
                                ? propertyTableValue(status, QStringLiteral("Protection"))
                                : QString());
            dialog->reject();
        });
        pressAction(button);
        const QString expected = QStringLiteral("unlock=%1 suspend=%2 resume=%3 protection=%4")
                                     .arg(state.unlock)
                                     .arg(state.suspend)
                                     .arg(state.resume)
                                     .arg(QString::fromLatin1(state.protection));
        QVERIFY2(seen == expected,
                 qPrintable(QStringLiteral("%1: %2, expected %3")
                                .arg(QString::fromLatin1(state.name), seen, expected)));
    }
}

// Review 2 (F30): the table's header stopped at "Status", with white beside it to the edge, because
// fitting the columns to their contents had taken the stretch off the last one.
void PartitionManagerPanelTests::theTableHeaderReachesTheRightEdge() {
    sak::PartitionManagerPanel panel;
    panel.resize(1280, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    QHeaderView* header = table->horizontalHeader();
    QTest::qWait(100);
    QCOMPARE(header->length(), header->viewport()->width());
    // Review 2 (F35): Pending Operations was an empty box with nothing to say what goes there.
    QListWidget* queue = nullptr;
    for (auto* list : panel.findChildren<QListWidget*>()) {
        if (list->accessibleName() == QStringLiteral("Pending operations")) {
            queue = list;
        }
    }
    QVERIFY(queue != nullptr);
    const QLabel* empty = queue->viewport()->findChild<QLabel*>();
    QVERIFY(empty != nullptr);
    QVERIFY2(empty->text().startsWith(QStringLiteral("Nothing queued.")),
             qPrintable(empty->text()));
}

void PartitionManagerPanelTests::manageBitLockerShowsStatusDialog() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].model = QStringLiteral("Fixture SSD");
    inventory.disks[0].partitions[0].volume->volume_guid = QStringLiteral("volume-guid");
    inventory.disks[0].partitions[0].volume->bitlocker_state_known = true;
    inventory.disks[0].partitions[0].volume->bitlocker_enabled = true;
    inventory.disks[0].partitions[0].volume->bitlocker_locked = true;
    panel.setTestInventoryForReview(inventory);

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);

    auto* button = findToolButtonByName(&panel, QStringLiteral("Manage BitLocker"));
    QVERIFY2(button != nullptr, "Manage BitLocker action should exist");

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "BitLocker dialog should open");
        QCOMPARE(dialog->objectName(), QStringLiteral("partitionBitLockerDialog"));
        QCOMPARE(dialog->accessibleName(), QStringLiteral("BitLocker management"));

        auto* status =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionBitLockerStatusTable"));
        QVERIFY2(status != nullptr, "BitLocker status table should exist");
        QCOMPARE(status->accessibleName(), QStringLiteral("BitLocker status table"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Protection")),
                 QStringLiteral("Protection on"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Lock state")),
                 QStringLiteral("Locked"));
        // These are commands an operator is invited to run by hand against an ENCRYPTED
        // volume, so the whole list matters: contains() on one line could not see the mount
        // point interpolated wrong (targeting a different drive), a command missing, or an
        // extra unvetted one appended. The recovery-password form is the dangerous one.
        QCOMPARE(propertyTableValue(status, QStringLiteral("Safe commands")),
                 QStringLiteral("manage-bde.exe -status T:\n"
                                "manage-bde.exe -protectors -disable T:\n"
                                "manage-bde.exe -protectors -enable T:\n"
                                "Suspend-BitLocker -MountPoint \"T:\" -RebootCount 1\n"
                                "Resume-BitLocker -MountPoint \"T:\"\n"
                                "Unlock-BitLocker -MountPoint \"T:\" -RecoveryPassword "
                                "\"<48-digit-recovery-key>\""));
        QCOMPARE(propertyTableValue(status, QStringLiteral("In-app mutation")),
                 QStringLiteral("Queue unlock, suspend, or resume through elevated Apply"));
        const QString cut = propertyTableCut(status);
        QVERIFY2(cut.isEmpty(), qPrintable(cut));
        auto* unlockButton =
            findAccessibleWidget<QPushButton>(dialog, QStringLiteral("Queue BitLocker unlock"));
        QVERIFY(unlockButton != nullptr);
        QVERIFY(unlockButton->isEnabled());
        auto* suspendButton =
            findAccessibleWidget<QPushButton>(dialog, QStringLiteral("Queue BitLocker suspend"));
        QVERIFY(suspendButton != nullptr);
        QVERIFY(!suspendButton->isEnabled());
        QVERIFY(findAccessibleWidget<QPushButton>(
                    dialog, QStringLiteral("Copy BitLocker commands")) != nullptr);
        QVERIFY(findAccessibleWidget<QPushButton>(
                    dialog, QStringLiteral("Open Windows BitLocker management")) != nullptr);
        inspected = true;
        dialog->reject();
    });

    pressAction(button);
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::diskDefragShowsOptimizeDialog() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].media_type = QStringLiteral("HDD");
    panel.setTestInventoryForReview(inventory);

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);

    auto* button = findToolButtonByName(&panel, QStringLiteral("Disk Defrag"));
    QVERIFY2(button != nullptr, "Disk Defrag action should exist");

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Optimize Drives dialog should open");
        QCOMPARE(dialog->objectName(), QStringLiteral("partitionOptimizeDrivesDialog"));
        QCOMPARE(dialog->accessibleName(), QStringLiteral("Disk defrag and optimization"));

        auto* status =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionOptimizeStatusTable"));
        QVERIFY2(status != nullptr, "Optimize status table should exist");
        QCOMPARE(status->accessibleName(), QStringLiteral("Disk optimization status table"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Optimization mode")),
                 QStringLiteral("HDD analyze and defrag"));
        // The command list is media-type dependent: an HDD gets Analyze + Defrag, an SSD gets
        // ReTrim instead. contains("-Defrag") passed even if the ReTrim line were ALSO listed
        // for this HDD -- which would invite an operator to trim a spinning disk.
        QCOMPARE(propertyTableValue(status, QStringLiteral("Safe commands")),
                 QStringLiteral("Optimize-Volume -DriveLetter T -Analyze -Verbose\n"
                                "Optimize-Volume -DriveLetter T -Defrag -Verbose"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("In-app optimization")),
                 QStringLiteral("Queue HDD defrag through elevated Apply"));
        const QString cut = propertyTableCut(status);
        QVERIFY2(cut.isEmpty(), qPrintable(cut));
        auto* defragButton = findAccessibleWidget<QPushButton>(dialog,
                                                               QStringLiteral("Queue HDD defrag"));
        QVERIFY(defragButton != nullptr);
        QVERIFY(defragButton->isEnabled());
        auto* retrimButton = findAccessibleWidget<QPushButton>(dialog,
                                                               QStringLiteral("Queue SSD ReTrim"));
        QVERIFY(retrimButton != nullptr);
        QVERIFY(!retrimButton->isEnabled());
        QVERIFY(findAccessibleWidget<QPushButton>(
                    dialog, QStringLiteral("Copy Optimize commands")) != nullptr);
        QVERIFY(findAccessibleWidget<QPushButton>(
                    dialog, QStringLiteral("Open Windows Optimize Drives")) != nullptr);
        inspected = true;
        dialog->reject();
    });

    pressAction(button);
    QVERIFY(inspected);
}

// Windows calls this drive Unspecified and a standard scan cannot ask it, so the dialog says so and
// lets the defrag queue. Apply's scan asks the drive, and that answer decides.
void PartitionManagerPanelTests::diskDefragWaitsForApplyOnADriveWindowsCannotName() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].model = QStringLiteral("Seagate Expansion Desk");
    inventory.disks[0].bus_type = QStringLiteral("USB");
    inventory.disks[0].media_type = QStringLiteral("Unspecified");
    inventory.disks[0].rotation_rate_pending = true;
    panel.setTestInventoryForReview(inventory);

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    auto* button = findToolButtonByName(&panel, QStringLiteral("Disk Defrag"));
    QVERIFY2(button != nullptr, "Disk Defrag action should exist");

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Optimize Drives dialog should open");
        auto* status =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionOptimizeStatusTable"));
        QVERIFY2(status != nullptr, "Optimize status table should exist");
        QCOMPARE(propertyTableValue(status, QStringLiteral("Media type")),
                 QStringLiteral("Unknown until Apply"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Optimization mode")),
                 QStringLiteral("Unknown until Apply"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("In-app optimization")),
                 QStringLiteral("Queue HDD defrag through elevated Apply"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Safe commands")),
                 QStringLiteral("Optimize-Volume -DriveLetter T -Analyze -Verbose\n"
                                "Optimize-Volume -DriveLetter T -Defrag -Verbose"));
        auto* defragButton = findAccessibleWidget<QPushButton>(dialog,
                                                               QStringLiteral("Queue HDD defrag"));
        QVERIFY(defragButton != nullptr);
        QVERIFY(defragButton->isEnabled());
        auto* retrimButton = findAccessibleWidget<QPushButton>(dialog,
                                                               QStringLiteral("Queue SSD ReTrim"));
        QVERIFY(retrimButton != nullptr);
        QVERIFY(!retrimButton->isEnabled());
        inspected = true;
        dialog->reject();
    });

    pressAction(button);
    QVERIFY(inspected);
}

// Review 3 (testpc1): an NVMe SSD in a USB enclosure read "Device class: ATA/SATA SSD". Windows
// sees only the USB adapter, so that is what the row says; a SATA drive still reads ATA/SATA.
void PartitionManagerPanelTests::ssdSecureEraseNamesTheBusItSees() {
    for (const auto& [bus, expected] :
         {std::pair{QStringLiteral("USB"), QStringLiteral("SSD behind a USB adapter")},
          std::pair{QStringLiteral("SATA"), QStringLiteral("ATA/SATA SSD")},
          std::pair{QStringLiteral("SAS"), QStringLiteral("SSD on a SAS bus")}}) {
        sak::PartitionManagerPanel panel;
        auto inventory = applyReviewInventoryFixture();
        inventory.disks[0].model = QStringLiteral("Fixture SSD");
        inventory.disks[0].bus_type = bus;
        inventory.disks[0].media_type = QStringLiteral("SSD");
        panel.setTestInventoryForReview(inventory);
        panel.findChild<QTableWidget*>()->selectRow(0);
        auto* button = findToolButtonByName(&panel, QStringLiteral("Erase SSD (TRIM + Overwrite)"));
        QVERIFY(button != nullptr);
        QString device_class;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY(dialog != nullptr);
            auto* status =
                dialog->findChild<QTableWidget*>(QStringLiteral("partitionSecureEraseStatusTable"));
            QVERIFY(status != nullptr);
            device_class = propertyTableValue(status, QStringLiteral("Device class"));
            dialog->reject();
        });
        pressAction(button);
        QCOMPARE(device_class, expected);
    }
}

void PartitionManagerPanelTests::ssdSecureEraseShowsQueueDialog() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].model = QStringLiteral("Fixture NVMe");
    inventory.disks[0].serial_number = QStringLiteral("SER123");
    inventory.disks[0].bus_type = QStringLiteral("NVMe");
    inventory.disks[0].media_type = QStringLiteral("SSD");
    panel.setTestInventoryForReview(inventory);

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(0);

    auto* button = findToolButtonByName(&panel, QStringLiteral("Erase SSD (TRIM + Overwrite)"));
    QVERIFY2(button != nullptr, "SSD erase action should exist");

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "SSD erase dialog should open");
        QCOMPARE(dialog->objectName(), QStringLiteral("partitionSecureEraseDialog"));
        QCOMPARE(dialog->windowTitle(), QStringLiteral("Erase SSD (TRIM + Overwrite)"));
        QCOMPARE(dialog->accessibleName(), QStringLiteral("Erase SSD readiness"));

        auto* status =
            dialog->findChild<QTableWidget*>(QStringLiteral("partitionSecureEraseStatusTable"));
        QVERIFY2(status != nullptr, "SSD erase readiness table should exist");
        QCOMPARE(status->accessibleName(), QStringLiteral("Erase SSD readiness table"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Model")),
                 QStringLiteral("Fixture NVMe"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Serial number")),
                 QStringLiteral("SER123"));
        QCOMPARE(propertyTableValue(status, QStringLiteral("Device class")),
                 QStringLiteral("NVMe SSD"));
        // "Ready" is a substring of the NOT-ready gate texts too, so it could not distinguish
        // a permitted erase from a refused one; pin the whole gate sentence.
        QCOMPARE(propertyTableValue(status, QStringLiteral("Erase status")),
                 QStringLiteral("Ready: queue ReTrim plus clear-level wipe through Apply"));
        // The method row is the honest description of an irreversible action: it must say what
        // runs AND what it is not, because "secure erase" reads as a firmware sanitize.
        QCOMPARE(propertyTableValue(status, QStringLiteral("Erase method")),
                 QStringLiteral("Windows ReTrim, then a full overwrite of the whole disk. This is "
                                "not an ATA Secure Erase or NVMe Sanitize/Format command."));
        const QString cut = propertyTableCut(status);
        QVERIFY2(cut.isEmpty(), qPrintable(cut));
        verifyEraseDialogShowsNoInternalChecklist(dialog, status);
        QVERIFY(findAccessibleWidget<QPushButton>(dialog, QStringLiteral("Queue SSD erase")) !=
                nullptr);
        inspected = true;
        dialog->reject();
    });

    pressAction(button);
    QVERIFY(inspected);
}

namespace {

/// An NVMe disk with no volume mounted, as Sanitize Disk may be queued for it, offering @p methods.
sak::PartitionInventory sanitizeInventoryFixture(const QStringList& methods) {
    auto inventory = applyReviewInventoryFixture();
    auto& disk = inventory.disks[0];
    disk.model = QStringLiteral("Fixture NVMe");
    disk.unique_id = QStringLiteral("panel-sanitize-disk");
    disk.serial_number = QStringLiteral("SANITIZE-FIXTURE");
    disk.bus_type = QStringLiteral("NVMe");
    disk.media_type = QStringLiteral("SSD");
    disk.nvme_sanitize_methods = methods;
    disk.partitions[0].volume->drive_letter.clear();
    return inventory;
}

}  // namespace

// Sanitize Disk offers only the methods the drive itself reports and Windows can send, says that
// the drive offers Overwrite when it does, and cannot be added to the queue while the scan knows
// a reason it would be refused (here, a volume mounted at a drive letter).
void PartitionManagerPanelTests::sanitizeDialogOffersOnlyWhatTheDriveReports() {
    for (const bool mounted : {false, true}) {
        sak::PartitionManagerPanel panel;
        auto inventory =
            sanitizeInventoryFixture({QStringLiteral("crypto-erase"), QStringLiteral("overwrite")});
        if (mounted) {
            inventory.disks[0].partitions[0].volume->drive_letter = QStringLiteral("T");
        }
        panel.setTestInventoryForReview(inventory);
        panel.findChild<QTableWidget*>()->selectRow(0);
        auto* button = findToolButtonByName(&panel,
                                            QStringLiteral("Sanitize Disk (Firmware Erase)"));
        QVERIFY(button != nullptr);
        bool inspected = false;
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY(dialog != nullptr);
            QCOMPARE(dialog->objectName(), QStringLiteral("partitionSanitizeDialog"));
            auto* method = dialog->findChild<QComboBox*>(QStringLiteral("partitionSanitizeMethod"));
            QVERIFY(method != nullptr);
            QCOMPARE(method->count(), 1);
            QCOMPARE(method->itemText(0), QStringLiteral("Crypto Erase"));
            QCOMPARE(method->itemData(0).toString(), QStringLiteral("crypto-erase"));
            bool says_overwrite = false;
            bool says_not_cancelled = false;
            for (const auto* label : dialog->findChildren<QLabel*>()) {
                says_overwrite = says_overwrite ||
                                 label->text().contains(QStringLiteral("also offers Overwrite"));
                says_not_cancelled = says_not_cancelled ||
                                     label->text().contains(
                                         QStringLiteral("cannot be canceled once it has started"));
            }
            QVERIFY(says_overwrite);
            QVERIFY(says_not_cancelled);
            auto* refusals =
                dialog->findChild<QLabel*>(QStringLiteral("partitionSanitizeRefusals"));
            QVERIFY(refusals != nullptr);
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(buttons != nullptr);
            auto* add = buttons->button(QDialogButtonBox::Ok);
            QVERIFY(add != nullptr);
            QCOMPARE(add->isEnabled(), !mounted);
            QCOMPARE(refusals->isVisibleTo(dialog), mounted);
            if (mounted) {
                QVERIFY2(refusals->text().contains(QStringLiteral("has mounted volumes (T:)")),
                         qPrintable(refusals->text()));
            }
            inspected = true;
            dialog->reject();
        });
        pressAction(button);
        QVERIFY(inspected);
        QVERIFY(panel.testQueuedOperationsForReview().isEmpty());
    }
}

// Like Erase SSD, the erase of a whole drive is queued only once its sentence is typed: the wrong
// one queues nothing, the right one queues Sanitize Disk with the method chosen.
void PartitionManagerPanelTests::sanitizeQueuesOnlyAfterTheTypedConfirmation() {
    for (const QString& typed :
         {QStringLiteral("ERASE DISK 0"), QStringLiteral("sanitize disk 0")}) {
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(sanitizeInventoryFixture({QStringLiteral("block-erase")}));
        panel.findChild<QTableWidget*>()->selectRow(0);
        QString prompt;
        QTimer driver;
        driver.setInterval(10);
        QObject::connect(&driver, &QTimer::timeout, [&]() {
            QWidget* modal = QApplication::activeModalWidget();
            if (auto* input = qobject_cast<QInputDialog*>(modal)) {
                prompt = input->labelText();
                input->setTextValue(typed);
                input->accept();
            } else if (auto* dialog = qobject_cast<QDialog*>(modal);
                       dialog != nullptr &&
                       dialog->objectName() == QStringLiteral("partitionSanitizeDialog")) {
                dialog->accept();
            } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
                box->accept();
            }
        });
        driver.start();
        QVERIFY(QMetaObject::invokeMethod(&panel, "onSanitizeDisk", Qt::DirectConnection));
        driver.stop();
        QCOMPARE(prompt, QStringLiteral("Type SANITIZE DISK 0 to queue:"));
        const auto queued = panel.testQueuedOperationsForReview();
        if (typed.startsWith(QStringLiteral("ERASE"))) {
            QVERIFY(queued.isEmpty());
            continue;
        }
        QCOMPARE(queued.size(), 1);
        QCOMPARE(queued.first().type, sak::PartitionOperationType::SanitizeDisk);
        QCOMPARE(queued.first().payload.value(QStringLiteral("sanitize_method")).toString(),
                 QStringLiteral("block-erase"));
        QVERIFY(queued.first().payload.value(QStringLiteral("sanitize_confirmed")).toBool());
        QCOMPARE(queued.first().target.kind, sak::PartitionTargetKind::Disk);
    }
}

// A scan changes nothing on the disk, so "Check File System" and "Scan File Systems" run the
// moment they are clicked. They used to land in the Apply queue and wait for Apply and its review
// dialog like a destructive operation.
void PartitionManagerPanelTests::readOnlyScansRunNowWithoutQueueing() {
    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].unique_id = QStringLiteral("panel-scan-disk");
    panel.setTestInventoryForReview(inventory);
    struct Executed {
        std::mutex mutex;
        QVector<sak::PartitionOperationType> types;
        int count{0};
    };
    const auto executed = std::make_shared<Executed>();
    panel.setTestApplyExecutorForReview([executed](const QVector<sak::PartitionOperation>& ops,
                                                   bool dry_run,
                                                   bool,
                                                   const sak::CancelCheck&) {
        const std::lock_guard<std::mutex> lock(executed->mutex);
        for (const auto& op : ops) {
            executed->types.append(op.type);
        }
        ++executed->count;
        sak::PartitionExecutionResult result;
        result.success = true;
        result.dry_run = dry_run;
        result.message = QStringLiteral("scan complete");
        return result;
    });
    const auto executionCount = [executed]() {
        const std::lock_guard<std::mutex> lock(executed->mutex);
        return executed->count;
    };
    // The finished run reports through an information box; accept each one as it opens. The
    // controller leaves its running state only after that box closes, so the count is also
    // what tells the loop below the run is completely over.
    int results_shown = 0;
    QTimer closer;
    closer.setInterval(1);
    QObject::connect(&closer, &QTimer::timeout, [&results_shown]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++results_shown;
            box->accept();
        }
    });
    closer.start();

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    int expected_runs = 0;
    // Check File System scans the selected partition (row 1); Scan File Systems is disk-level
    // and runs on the disk row (row 0).
    const QList<QPair<QString, int>> scans{{QStringLiteral("Check File System"), 1},
                                           {QStringLiteral("Scan File Systems"), 0}};
    for (const auto& [name, row] : scans) {
        table->selectRow(row);
        auto* button = findToolButtonByName(&panel, name);
        QVERIFY2(button != nullptr, qPrintable(name));
        QTRY_VERIFY2(button->isEnabled(), qPrintable(name));
        pressAction(button);
        ++expected_runs;
        QTRY_COMPARE(executionCount(), expected_runs);
        QTRY_COMPARE(results_shown, expected_runs);
        QCoreApplication::processEvents();
        QVERIFY2(panel.testQueuedOperationsForReview().isEmpty(), qPrintable(name));
    }
    const std::lock_guard<std::mutex> lock(executed->mutex);
    QCOMPARE(executed->types,
             QVector<sak::PartitionOperationType>({sak::PartitionOperationType::CheckFileSystem,
                                                   sak::PartitionOperationType::SurfaceTest}));
}

// A drive removed right after an online scan can crash Windows (volsnap, 2026-11-12). The script
// waits after the scan; Check File System's result also says to eject the drive before unplugging
// it, but only for a drive that can be pulled out: one on USB, or one Windows calls removable. An
// NVMe drive inside the PC gets no such line. The result is shown once the check has finished, so
// it no longer says "after this finishes" (the capture of 1db87df4).
namespace {

/// The plain-text labels of @p dialog whose text needs more room than they have.
QStringList cutOffLabels(const QWidget* dialog) {
    QStringList cut;
    for (const QLabel* label : dialog->findChildren<QLabel*>()) {
        if (!label->isVisibleTo(dialog) || label->text().isEmpty() ||
            Qt::mightBeRichText(label->text())) {
            continue;
        }
        const QRect room = label->contentsRect();
        const QSize needed = label->wordWrap()
                                 ? QSize(room.width(), label->heightForWidth(label->width()))
                                 : label->fontMetrics()
                                       .boundingRect(QRect(0, 0, QWIDGETSIZE_MAX, QWIDGETSIZE_MAX),
                                                     static_cast<int>(label->alignment()),
                                                     label->text())
                                       .size();
        if (needed.width() > room.width() ||
            needed.height() > (label->wordWrap() ? label->height() : room.height())) {
            cut.append(QStringLiteral("%1 (%2x%3 needed, %4x%5 given)")
                           .arg(label->text())
                           .arg(needed.width())
                           .arg(needed.height())
                           .arg(room.width())
                           .arg(room.height()));
        }
    }
    return cut;
}

/// Why @p dialog does not fit a 1024 px screen (and so a 1280 px one), or nothing.
QString dialogDoesNotFit(const QWidget* dialog) {
    constexpr int kNarrowScreenWidth = 1024;
    QStringList problems = cutOffLabels(dialog);
    if (dialog->width() + sak::kDialogWindowFrameAllowance > kNarrowScreenWidth) {
        problems.append(QStringLiteral("%1 px wide").arg(dialog->width()));
    }
    return problems.join(QStringLiteral("; "));
}

}  // namespace

// The texts this fix batch added fit where they are shown, at 1024 and 1280 px screens. Each
// dialog is narrower than a 1024 px screen, and no label is cut off: a wrapped one has the height
// its text needs at its width, and one that does not wrap has the width of its longest line. The
// offscreen test platform draws every glyph as a box as wide as the font is tall, wider than any
// real font's, so a text that fits here fits on screen. First Check File System's results on a USB
// drive: "in use", the snapshot one and problems found, each with the note to eject the drive.
void PartitionManagerPanelTests::newCheckTextsFitTheResultBox() {
    for (const QString& said :
         {QStringLiteral("D: is in use, so it was not checked. Close the files and programs using "
                         "it, then check it again. Nothing was changed."),
          QStringLiteral("Windows could not take the snapshot it reads D: through, so D: was not "
                         "checked. Nothing was changed."),
          QStringLiteral("chkdsk found problems on D: Reading only, it fixed none of them (exit "
                         "3).")}) {
        sak::PartitionManagerPanel panel;
        auto inventory = applyReviewInventoryFixture();
        inventory.disks[0].bus_type = QStringLiteral("USB");
        panel.setTestInventoryForReview(inventory);
        panel.setTestApplyExecutorForReview(
            [said](const QVector<sak::PartitionOperation>&, bool, bool, const sak::CancelCheck&) {
                sak::PartitionExecutionResult result;
                result.success = false;
                result.message = said;
                return result;
            });
        QString problems = QStringLiteral("no result shown");
        QTimer closer;
        closer.setInterval(1);
        QObject::connect(&closer, &QTimer::timeout, [&problems]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                QApplication::processEvents();
                problems = box->text().contains(QStringLiteral("Eject the drive"))
                               ? dialogDoesNotFit(box)
                               : QStringLiteral("no unplug note: ") + box->text();
                box->accept();
            }
        });
        closer.start();
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        auto* button = findToolButtonByName(&panel, QStringLiteral("Check File System"));
        QVERIFY(button != nullptr);
        QTRY_VERIFY(button->isEnabled());
        pressAction(button);
        QTRY_VERIFY2(problems != QStringLiteral("no result shown"), qPrintable(said));
        QVERIFY2(problems.isEmpty(), qPrintable(said + QStringLiteral(": ") + problems));
    }
}

namespace {

/// The next message box: its text and icon, once it has opened and been closed.
struct ResultBox {
    QString text;
    QMessageBox::Icon icon{QMessageBox::NoIcon};
    bool seen{false};
    QString status_while_open;  ///< The panel's last status message while the box was open.
};

/// Closes the next message box that opens, keeping what it said in @p box, and the last message
/// @p statuses (a spy on the panel's statusMessage) had caught by then.
void closeNextResultBox(QTimer* closer, ResultBox* box, const QSignalSpy* statuses = nullptr) {
    closer->setInterval(1);
    QObject::connect(closer, &QTimer::timeout, [box, statuses]() {
        if (auto* shown = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            box->text = shown->text();
            box->icon = shown->icon();
            box->seen = true;
            if (statuses != nullptr && !statuses->isEmpty()) {
                box->status_while_open = statuses->last().at(0).toString();
            }
            shown->accept();
        }
    });
    closer->start();
}

}  // namespace

// Fix batch 4 (C): Check File System's result on a USB stick said "Partition operation batch
// complete" and the note to eject the drive, and not what the check found. It now says it, as
// PartitionExecutor ends a run whose steps passed, with the eject note kept; errors found are a
// warning though the run passed.
void PartitionManagerPanelTests::checkFileSystemSaysWhatTheCheckFound() {
    struct Case {
        const char* output{nullptr};
        const char* said{nullptr};
        QMessageBox::Icon icon{QMessageBox::NoIcon};
        const char* status{nullptr};  ///< What the status bar says while the box is open.
    };
    for (const Case& test :
         {Case{"Volume check D: read-only chkdsk: None",
               "Drive D: No errors found (read-only chkdsk).",
               QMessageBox::Information,
               "Partition operation complete"},
          Case{"Volume check D: online scan: ScanErrorsFoundNeedSpotFix",
               "Drive D: Errors found (Windows reports ScanErrorsFoundNeedSpotFix). Repair "
               "recommended (this check does not modify the disk).",
               QMessageBox::Warning,
               "Partition check needs attention"}}) {
        sak::PartitionManagerPanel panel;
        auto inventory = applyReviewInventoryFixture();
        inventory.disks[0].bus_type = QStringLiteral("USB");
        panel.setTestInventoryForReview(inventory);
        const QString output = QString::fromLatin1(test.output);
        panel.setTestApplyExecutorForReview([output](
                                                const QVector<sak::PartitionOperation>& operations,
                                                bool,
                                                bool,
                                                const sak::CancelCheck&) {
            sak::PartitionExecutionResult result;
            sak::PartitionExecutionStep step;
            step.success = true;
            step.stdout_text = output;
            result.steps = {step};
            result.success = true;
            const auto summary = sak::PartitionExecutor::successSummary(operations, result.steps);
            result.message = summary.message;
            result.findings_need_attention = summary.needs_attention;
            return result;
        });
        ResultBox box;
        QTimer closer;
        QSignalSpy statuses(&panel, &sak::PartitionManagerPanel::statusMessage);
        closeNextResultBox(&closer, &box, &statuses);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        auto* button = findToolButtonByName(&panel, QStringLiteral("Check File System"));
        QVERIFY(button != nullptr);
        QTRY_VERIFY(button->isEnabled());
        pressAction(button);
        QTRY_VERIFY2(box.seen, test.said);
        QCOMPARE(box.text,
                 QString::fromLatin1(test.said) +
                     QStringLiteral("\n\nEject the drive in Windows before you unplug it."));
        QCOMPARE(box.icon, test.icon);
        // Fix batch 5 (E): the status bar says how the run ended; the box says what it found.
        QCOMPARE(box.status_while_open, QString::fromLatin1(test.status));
    }
}

// Check Non-Windows File System's read-only tool check ended in the status bar alone. Its end now
// opens a result that says what it found: no errors, or errors the check left, as a warning.
void PartitionManagerPanelTests::nonWindowsCheckSaysWhatItFound() {
    struct Case {
        bool success{false};
        const char* problem{nullptr};
        const char* said{nullptr};
        QMessageBox::Icon icon{QMessageBox::NoIcon};
        const char* status{nullptr};  ///< What the status bar says while the box is open.
    };
    for (const Case& test :
         {Case{true,
               "",
               "The ext4 file system: No errors found (read-only e2fsck).",
               QMessageBox::Information,
               "Filesystem check complete"},
          Case{
              false,
              "e2fsck: e2fsck found errors in the file system and left them uncorrected (exit "
              "code 4).",
              "The ext4 file system: Errors found by a read-only e2fsck, which fixed none of them. "
              "e2fsck found errors in the file system and left them uncorrected (exit code 4).",
              QMessageBox::Warning,
              "Filesystem check needs attention"}}) {
        sak::PartitionManagerPanel panel;
        panel.setTestInventoryForReview(applyReviewInventoryFixture());
        ResultBox box;
        QTimer closer;
        QSignalSpy statuses(&panel, &sak::PartitionManagerPanel::statusMessage);
        closeNextResultBox(&closer, &box, &statuses);
        const bool success = test.success;
        const QString problem = QString::fromLatin1(test.problem);
        panel.runTestReadOnlyFileSystemCheckForReview(
            [success, problem](const sak::PartitionFileSystemReadOnlyCheckRequest&,
                               const sak::CancelCheck&) {
                sak::PartitionFileSystemToolRunResult result;
                result.tool_id = QStringLiteral("e2fsck");
                result.success = success;
                result.problem = problem;
                return result;
            },
            QStringLiteral("ext4"),
            QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk0\\Partition1"));
        QTRY_VERIFY2(box.seen, test.said);
        QCOMPARE(box.text, QString::fromLatin1(test.said));
        QCOMPARE(box.icon, test.icon);
        // Fix batch 5 (E): the controller's line, "Filesystem check failed: " and the tool's
        // words, ran past the status bar's first permanent widget; the box says them.
        QCOMPARE(box.status_while_open, QString::fromLatin1(test.status));
    }
}

// The Resize dialog's reasons for a FAT32 partition and an APFS one with nothing after it fit it.
void PartitionManagerPanelTests::newResizeTextsFitTheResizeDialog() {
    for (const QString& file_system : {QStringLiteral("FAT32"), QStringLiteral("APFS")}) {
        sak::PartitionManagerPanel panel;
        auto inventory = unallocatedAllocateInventoryFixture();
        inventory.disks[0].partitions[0].volume->file_system = file_system;
        inventory.disks[0].unallocated_regions.clear();
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        QString status;
        QString problems = QStringLiteral("no dialog");
        const ScopedModalInspection inspection([&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY(dialog != nullptr);
            QApplication::processEvents();
            auto* label =
                findAccessibleWidget<QLabel>(dialog, QStringLiteral("Move resize support status"));
            QVERIFY(label != nullptr);
            status = label->text();
            problems = dialogDoesNotFit(dialog);
            dialog->reject();
        });
        auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
        QVERIFY(resize != nullptr);
        pressAction(resize);
        QVERIFY2(status.startsWith(file_system == QStringLiteral("APFS")
                                       ? QStringLiteral("S.A.K. grows an APFS partition only")
                                       : QStringLiteral("Windows cannot shrink or grow")),
                 qPrintable(file_system + QStringLiteral(": ") + status));
        QVERIFY2(problems.isEmpty(), qPrintable(file_system + QStringLiteral(": ") + problems));
    }
}

// Fix batch 4 (B): the longest "not usable" texts, an unidentified file system's with free space
// after it, fit the Resize dialog at 1024 and 1280 px.
void PartitionManagerPanelTests::newResizeFreeSpaceTextsFitTheResizeDialog() {
    for (const QString& file_system : {QStringLiteral("FAT32"), QStringLiteral("RAW")}) {
        sak::PartitionManagerPanel panel;
        auto inventory = unallocatedAllocateInventoryFixture();
        inventory.disks[0].partitions[0].volume->file_system = file_system;
        panel.setTestInventoryForReview(inventory);
        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        auto* resize = findToolButtonByName(&panel, QStringLiteral("Resize/Move Partition"));
        QVERIFY(resize != nullptr);
        if (!resize->isEnabled()) {
            continue;  // not offered, so nothing to fit
        }
        QString problems = QStringLiteral("no dialog");
        const ScopedModalInspection inspection([&problems]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto reject_on_return = rejectDialogOnReturn(dialog);
            QVERIFY(dialog != nullptr);
            QApplication::processEvents();
            problems = dialogDoesNotFit(dialog);
            dialog->reject();
        });
        pressAction(resize);
        QVERIFY2(problems.isEmpty(), qPrintable(file_system + QStringLiteral(": ") + problems));
    }
}

// The type ID prompt, its example GUID unwrapped, fits a 1024 px screen.
void PartitionManagerPanelTests::newTypeIdPromptFitsItsDialog() {
    sak::PartitionManagerPanel panel;
    auto inventory = modalTargetBindingInventoryFixture();
    inventory.disks[0].partition_style = QStringLiteral("GPT");
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QString problems = QStringLiteral("no prompt");
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY(dialog != nullptr);
        QApplication::processEvents();
        problems = dialogDoesNotFit(dialog);
        dialog->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&panel, "onSetPartitionTypeId", Qt::DirectConnection));
    QVERIFY2(problems.isEmpty(), qPrintable(problems));
}

void PartitionManagerPanelTests::checkFileSystemSaysToWaitBeforeUnplugging() {
    const QString note = QStringLiteral("Eject the drive in Windows before you unplug it.");
    struct Drive {
        const char* bus;
        bool removable;
        bool noted;
    };
    for (const Drive& drive :
         {Drive{"USB", false, true}, Drive{"SATA", true, true}, Drive{"NVMe", false, false}}) {
        sak::PartitionManagerPanel panel;
        auto inventory = applyReviewInventoryFixture();
        inventory.disks[0].unique_id = QStringLiteral("panel-unplug-disk");
        inventory.disks[0].bus_type = QString::fromLatin1(drive.bus);
        inventory.disks[0].is_removable = drive.removable;
        panel.setTestInventoryForReview(inventory);
        panel.setTestApplyExecutorForReview([](const QVector<sak::PartitionOperation>&,
                                               bool dry_run,
                                               bool,
                                               const sak::CancelCheck&) {
            sak::PartitionExecutionResult result;
            result.success = true;
            result.dry_run = dry_run;
            result.message = QStringLiteral("scan complete");
            return result;
        });
        QStringList shown;
        QTimer closer;
        closer.setInterval(1);
        QObject::connect(&closer, &QTimer::timeout, [&shown]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                shown.append(box->text());
                box->accept();
            }
        });
        closer.start();

        auto* table = panel.findChild<QTableWidget*>();
        QVERIFY2(table != nullptr, "Partition table should exist");
        table->selectRow(1);
        auto* button = findToolButtonByName(&panel, QStringLiteral("Check File System"));
        QVERIFY2(button != nullptr, drive.bus);
        QTRY_VERIFY2(button->isEnabled(), drive.bus);
        pressAction(button);
        QTRY_COMPARE(shown.size(), 1);
        QVERIFY2(shown.constFirst().startsWith(QStringLiteral("scan complete")),
                 qPrintable(shown.constFirst()));
        QVERIFY2(shown.constFirst().contains(note) == drive.noted,
                 qPrintable(QString::fromLatin1(drive.bus) + QStringLiteral(": ") +
                            shown.constFirst()));
        QCoreApplication::processEvents();
    }
}

namespace {

// An apply that runs until it is canceled, saying when it started and when it saw the cancel.
sak::PartitionManagerController::ApplyExecutor applyRunningUntilCancelled(
    std::atomic_bool* entered, std::atomic_bool* cancel_seen) {
    return [entered, cancel_seen](const QVector<sak::PartitionOperation>&,
                                  bool dry_run,
                                  bool,
                                  const sak::CancelCheck& should_cancel) {
        entered->store(true);
        while (!should_cancel()) {
            QThread::msleep(1);
        }
        cancel_seen->store(true);
        sak::PartitionExecutionResult result;
        result.cancelled = true;
        result.dry_run = dry_run;
        result.message = QStringLiteral("scan cancelled");
        return result;
    };
}

// The panel's notice of a step Windows is carrying out on its own.
QLabel* windowsPhaseNotice(QWidget* panel) {
    return panel->findChild<QLabel*>(QStringLiteral("partitionWindowsPhaseNotice"));
}

}  // namespace

// A file system scan is a Windows storage job: once it starts, killing its script does not stop
// it. While Windows has it, Cancel is off, the panel says why, and the close prompt's note says
// closing will not stop it; before and after, Cancel works as before.
void PartitionManagerPanelTests::windowsPhaseDisablesCancelAndSaysSo() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    std::atomic_bool entered{false};
    std::atomic_bool cancel_seen{false};
    panel.setTestApplyExecutorForReview(applyRunningUntilCancelled(&entered, &cancel_seen));
    QTimer closer;
    closer.setInterval(1);
    QObject::connect(&closer, &QTimer::timeout, []() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            box->accept();
        }
    });
    closer.start();

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(1);
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check File System"));
    QVERIFY(check != nullptr);
    QTRY_VERIFY(check->isEnabled());
    pressAction(check);
    QTRY_VERIFY(entered.load());

    auto* cancel = findToolButtonByName(&panel, QStringLiteral("Cancel"));
    QVERIFY(cancel != nullptr);
    QLabel* const notice = windowsPhaseNotice(&panel);
    QVERIFY2(notice != nullptr, "the panel has a place to say what Windows is carrying out");
    QTRY_VERIFY2(cancel->isEnabled(), "before the phase, Cancel stops the scan");
    QVERIFY(notice->isHidden());
    QVERIFY(sak::RunningOperations::cannotStopNotes().isEmpty());

    const sak::WindowsContinuedPhase phase{.step_summary = QStringLiteral(
                                               "Check File System - Disk 0 Partition 1"),
                                           .marker = {.begin = true,
                                                      .work = sak::WindowsContinuedWork::VolumeScan,
                                                      .size_bytes = 512ULL * 1024ULL * 1024ULL},
                                           .started_at = QDateTime::currentDateTime()};
    panel.reportTestWindowsPhaseForReview(phase);
    QVERIFY2(!cancel->isEnabled(), "Cancel cannot stop what Windows is carrying out");
    QVERIFY(!notice->isHidden());
    QCOMPARE(notice->text(), sak::windowsContinuedPhaseNotice(phase));
    QVERIFY(notice->text().contains(QStringLiteral("cannot be stopped once it has started")));
    QVERIFY(notice->text().contains(
        QStringLiteral("Windows continues it even if S.A.K. Utility is closed")));
    QCOMPARE(sak::RunningOperations::cannotStopNotes(),
             QStringList{sak::windowsContinuedExitNote(phase)});

    panel.reportTestWindowsPhaseForReview(std::nullopt);
    QVERIFY2(cancel->isEnabled(), "after the phase, Cancel works again");
    QVERIFY(notice->isHidden());
    QVERIFY(sak::RunningOperations::cannotStopNotes().isEmpty());

    cancel->click();
    QTRY_VERIFY(cancel_seen.load());
    QTRY_VERIFY(!cancel->isEnabled());
}

// The close prompt follows the run it asks about: told when the phase Windows carries out begins
// and ends, and told the run is over before that run's result opens -- the live check had a
// "complete" result open over a prompt still saying the work was running.
void PartitionManagerPanelTests::openClosePromptFollowsTheRun() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    std::atomic_bool entered{false};
    std::atomic_bool cancel_seen{false};
    panel.setTestApplyExecutorForReview(applyRunningUntilCancelled(&entered, &cancel_seen));
    struct Notice {
        const QObject* finished;
        bool result_open;
    };
    QVector<Notice> notices;
    sak::RunningOperations::setChangeListener([&notices](const QObject* finished) {
        notices.append({.finished = finished,
                        .result_open = qobject_cast<QMessageBox*>(
                                           QApplication::activeModalWidget()) != nullptr});
    });
    const auto stopListening = qScopeGuard([]() { sak::RunningOperations::setChangeListener({}); });
    int results_shown = 0;
    QTimer closer;
    closer.setInterval(1);
    QObject::connect(&closer, &QTimer::timeout, [&results_shown]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++results_shown;
            box->accept();
        }
    });
    closer.start();

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(1);
    auto* check = findToolButtonByName(&panel, QStringLiteral("Check File System"));
    QVERIFY(check != nullptr);
    QTRY_VERIFY(check->isEnabled());
    pressAction(check);
    QTRY_VERIFY(entered.load());

    const sak::WindowsContinuedPhase phase{
        .step_summary = QStringLiteral("Check File System - Disk 0 Partition 1"),
        .marker = {.begin = true, .work = sak::WindowsContinuedWork::VolumeScan, .size_bytes = 0},
        .started_at = QDateTime::currentDateTime()};
    panel.reportTestWindowsPhaseForReview(phase);
    panel.reportTestWindowsPhaseForReview(std::nullopt);
    QCOMPARE(notices.size(), 2);
    QVERIFY(notices.at(0).finished == nullptr && notices.at(1).finished == nullptr);

    auto* cancel = findToolButtonByName(&panel, QStringLiteral("Cancel"));
    QVERIFY(cancel != nullptr);
    cancel->click();
    QTRY_COMPARE(results_shown, 1);
    QCOMPARE(notices.size(), 3);
    QCOMPARE(notices.at(2).finished, static_cast<const QObject*>(&panel));
    QVERIFY2(!notices.at(2).result_open,
             "the prompt hears the run is over before its result opens");
}

// Owner decision 2026-10-25: Scan File Systems is a disk-level action and Check File System is
// the per-partition one. A partition used to offer both (two names for one chkdsk /scan), and an
// unallocated region offered a scan that could only fail for want of a drive letter.
void PartitionManagerPanelTests::scanFileSystemsIsDiskLevelOnly() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    panel.resize(900, 640);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QApplication::processEvents();
    const QString scan = QStringLiteral("Scan File Systems");
    const QString check = QStringLiteral("Check File System");

    auto* disk_tile = panel.findChild<QWidget*>(QStringLiteral("partitionDiskMapDiskTile"));
    QVERIFY2(disk_tile != nullptr, "Disk-map disk tile should exist");
    QVERIFY2(contextMenuActionTexts(disk_tile).contains(scan), "the disk menu scans the disk");
    auto* scan_button = findToolButtonByName(&panel, scan);
    QVERIFY2(scan_button != nullptr, "Scan File Systems stays on the ribbon");
    QTRY_VERIFY2(scan_button->isEnabled(), "a selected disk can be scanned");

    // Opening a segment's menu selects it, which rebuilds the disk map: look each segment up
    // again by position instead of holding pointers across the rebuild.
    const auto segmentAt = [&panel](qsizetype index) -> QWidget* {
        const auto segments =
            panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment"));
        return index < segments.size() ? segments.at(index) : nullptr;
    };
    const qsizetype segment_count =
        panel.findChildren<QWidget*>(QStringLiteral("partitionDiskMapSegment")).size();
    int partition_menus = 0;
    int unallocated_menus = 0;
    for (qsizetype index = 0; index < segment_count; ++index) {
        QWidget* segment = segmentAt(index);
        QVERIFY(segment != nullptr);
        const QString name = segment->accessibleName();
        const bool unallocated = segment->property("colorRole").toString() ==
                                 QStringLiteral("Unallocated");
        const QStringList actions = contextMenuActionTexts(segment);
        QVERIFY2(!actions.contains(scan), qPrintable(name));
        QTRY_VERIFY2(!findToolButtonByName(&panel, scan)->isEnabled(), qPrintable(name));
        if (unallocated) {
            ++unallocated_menus;
        } else {
            QVERIFY2(actions.contains(check), qPrintable(name));
            ++partition_menus;
        }
    }
    QVERIFY(partition_menus > 0);
    QVERIFY(unallocated_menus > 0);
}

void PartitionManagerPanelTests::spaceAnalyzerExposesCommercialViews() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QDir root(temp.path());
    QVERIFY(root.mkpath(QStringLiteral("Logs")));

    QFile logFile(root.filePath(QStringLiteral("Logs/install.log")));
    QVERIFY(logFile.open(QIODevice::WriteOnly));
    logFile.write(QByteArray(32, 'l'));
    logFile.close();

    QFile binFile(root.filePath(QStringLiteral("disk.bin")));
    QVERIFY(binFile.open(QIODevice::WriteOnly));
    binFile.write(QByteArray(64, 'b'));
    binFile.close();

    const QJsonObject result = sak::partitionManagerAnalyzeSpaceForTest(temp.path());
    QVERIFY(!result.value(QStringLiteral("root_missing")).toBool());
    QCOMPARE(result.value(QStringLiteral("top_level_count")).toInt(), 2);
    QCOMPARE(result.value(QStringLiteral("largest_file_count")).toInt(), 2);
    QCOMPARE(result.value(QStringLiteral("file_type_count")).toInt(), 2);
    QCOMPARE(result.value(QStringLiteral("scanned_entries")).toInt(), 2);

    // Both catalogs are the CLOSED sets the analyzer offers, in tab/menu order. Presence
    // probes could not see a fourth view or context action appearing, nor the order changing
    // (which decides the default tab and the top menu entry).
    const QJsonArray views = result.value(QStringLiteral("view_names")).toArray();
    QCOMPARE(views.size(), 3);
    QCOMPARE(views.at(0).toString(), QStringLiteral("Tree View"));
    QCOMPARE(views.at(1).toString(), QStringLiteral("Largest Files"));
    QCOMPARE(views.at(2).toString(), QStringLiteral("File Types"));

    const QJsonArray actions = result.value(QStringLiteral("context_actions")).toArray();
    QCOMPARE(actions.size(), 3);
    QCOMPARE(actions.at(0).toString(), QStringLiteral("Open"));
    QCOMPARE(actions.at(1).toString(), QStringLiteral("Explore in File Explorer"));
    QCOMPARE(actions.at(2).toString(), QStringLiteral("Copy Path"));

    // The rows carry the analysis itself. Collecting only the names threw away the byte and
    // count columns -- the numbers an operator uses to decide what to delete -- so a report
    // that attributed the 64-byte .bin total to .log passed unnoticed.
    const QJsonArray typeRows = result.value(QStringLiteral("file_types")).toArray();
    QCOMPARE(typeRows.size(), 2);
    const QJsonObject binRow = typeRows.at(0).toObject();
    QCOMPARE(binRow.value(QStringLiteral("name")).toString(), QStringLiteral(".bin"));
    QCOMPARE(binRow.value(QStringLiteral("bytes")).toString(), QStringLiteral("64"));
    QCOMPARE(binRow.value(QStringLiteral("count")).toString(), QStringLiteral("1 file"));
    const QJsonObject logRow = typeRows.at(1).toObject();
    QCOMPARE(logRow.value(QStringLiteral("name")).toString(), QStringLiteral(".log"));
    QCOMPARE(logRow.value(QStringLiteral("bytes")).toString(), QStringLiteral("32"));
    QCOMPARE(logRow.value(QStringLiteral("count")).toString(), QStringLiteral("1 file"));
    QCOMPARE(result.value(QStringLiteral("total_bytes")).toString(), QStringLiteral("96"));
}

// Largest Files promised largest first and sorted "9.0 KB" above "10.0 MB".
void PartitionManagerPanelTests::spaceAnalyzerSortsSizesByBytes() {
    const QStringList order = sak::partitionSpaceAnalyzerTableOrderForTest({
        {QStringLiteral("small.log"), 9ULL * 1024},
        {QStringLiteral("big.iso"), 10ULL * 1024 * 1024},
        {QStringLiteral("medium.zip"), 900ULL * 1024},
    });
    QCOMPARE(order,
             QStringList({QStringLiteral("big.iso"),
                          QStringLiteral("medium.zip"),
                          QStringLiteral("small.log")}));
}

void PartitionManagerPanelTests::formatDialogHidesWholeRowsAndShowsTheWholeConfirmation() {
    sak::PartitionManagerPanel panel;
    configureRawWritePanel(&panel, QStringLiteral("ext4"));
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Format dialog should open");
        auto* fileSystem = findAccessibleWidget<QComboBox>(dialog, QStringLiteral("File system"));
        QVERIFY(fileSystem != nullptr);
        const int apfs = fileSystem->findText(QStringLiteral("APFS"));
        QVERIFY2(apfs >= 0, "APFS should be offered");
        fileSystem->setCurrentIndex(apfs);
        QCoreApplication::processEvents();
        // Rows that do not apply are hidden with their labels: swap needs Linux swap, and the
        // password and recovery key need Encrypt ticked.
        for (const QString& hidden : {QStringLiteral("Swap page size:"),
                                      QStringLiteral("Volume password:"),
                                      QStringLiteral("Recovery key:")}) {
            for (const QLabel* label : dialog->findChildren<QLabel*>()) {
                if (label->text() == hidden) {
                    QVERIFY2(!label->isVisible(), qPrintable(hidden + QStringLiteral(" is shown")));
                }
            }
        }
        auto* confirm = findAccessibleWidget<QCheckBox>(dialog,
                                                        QStringLiteral("Confirm APFS format"));
        QVERIFY(confirm != nullptr);
        QVERIFY(confirm->isVisible());
        QVERIFY2(confirm->width() >= confirm->sizeHint().width(),
                 qPrintable(QStringLiteral("confirmation is %1 px of %2")
                                .arg(confirm->width())
                                .arg(confirm->sizeHint().width())));
        QVERIFY(confirm->mapTo(dialog, QPoint(confirm->width(), 0)).x() <= dialog->width());
        inspected = true;
    });
    auto* format = findToolButtonByName(&panel, QStringLiteral("Format Partition"));
    QVERIFY2(format != nullptr, "Format action should exist");
    pressAction(format);
    QVERIFY(inspected);
}

void PartitionManagerPanelTests::quickPartitionRowsFitTheirEditors() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(0);
    QApplication::processEvents();
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Quick Partition dialog should open");
        QTableWidget* rows = nullptr;
        for (QTableWidget* candidate : dialog->findChildren<QTableWidget*>()) {
            if (candidate->rowCount() > 0 && candidate->cellWidget(0, 0) != nullptr) {
                rows = candidate;
            }
        }
        QVERIFY2(rows != nullptr, "Quick Partition should list its partitions");
        for (int row = 0; row < rows->rowCount(); ++row) {
            for (int column = 0; column < rows->columnCount(); ++column) {
                if (QWidget* editor = rows->cellWidget(row, column)) {
                    QVERIFY2(rows->rowHeight(row) >= editor->sizeHint().height(),
                             qPrintable(QStringLiteral("row %1 is %2 px, its editor needs %3")
                                            .arg(row)
                                            .arg(rows->rowHeight(row))
                                            .arg(editor->sizeHint().height())));
                }
            }
        }
        inspected = true;
    });
    auto* quickPartition = findToolButtonByName(&panel, QStringLiteral("Quick Partition"));
    QVERIFY(quickPartition != nullptr);
    pressAction(quickPartition);
    QVERIFY(inspected);
}

// Review 4 (Y12), seen again in review 5's pictures: Quick Partition's preset Save was drawn in
// the primary tone beside Add to Queue. The preset buttons are secondary.
void PartitionManagerPanelTests::quickPartitionHasOnePrimaryButton() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(unallocatedAllocateInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(0);
    QApplication::processEvents();
    QStringList secondary;
    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Quick Partition dialog should open");
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->styleSheet() == sak::ui::kSecondaryButtonStyle) {
                secondary.append(button->text());
            }
        }
        inspected = true;
    });
    auto* quickPartition = findToolButtonByName(&panel, QStringLiteral("Quick Partition"));
    QVERIFY(quickPartition != nullptr);
    pressAction(quickPartition);
    QVERIFY(inspected);
    for (const QString& preset :
         {QStringLiteral("Load"), QStringLiteral("Save"), QStringLiteral("Delete")}) {
        QVERIFY2(secondary.contains(preset), qPrintable(secondary.join(QStringLiteral(", "))));
    }
}

void PartitionManagerPanelTests::changeClusterSizeQueuesVerifiedReformatOperation() {
    QTemporaryDir backupRoot;
    QVERIFY(backupRoot.isValid());

    sak::PartitionManagerPanel panel;
    auto inventory = applyReviewInventoryFixture();
    inventory.disks[0].partitions[0].volume->volume_guid = QStringLiteral("target-device");
    panel.setTestInventoryForReview(inventory);
    sak::setPartitionStorageDeviceFixturesForTest(
        {{QDir::fromNativeSeparators(backupRoot.path()), QStringLiteral("backup-device")}});
    const auto reset = qScopeGuard([]() { sak::setPartitionStorageDeviceFixturesForTest({}); });

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);

    auto* button = findToolButtonByName(&panel, QStringLiteral("Change Cluster Size"));
    QVERIFY2(button != nullptr, "Change Cluster Size action should exist");
    QCOMPARE(button->toolTip(),
             QStringLiteral("Back up, reformat with selected cluster size, restore, and verify"));

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Change Cluster Size dialog should open");
        QCOMPARE(dialog->accessibleName(), QStringLiteral("Change Cluster Size"));

        auto* cluster = findAccessibleWidget<QComboBox>(dialog,
                                                        QStringLiteral("Target cluster size"));
        QVERIFY(cluster != nullptr);
        // addClusterSizeControls pins the default selection to 4 KB (kAllocationUnit4KbBytes) via
        // setAllocationUnitBytes; `!= 0` only rejected the "Default" sentinel and would pass a
        // wrong-but-nonzero cluster size.
        QCOMPARE(cluster->currentData().toULongLong(), static_cast<qulonglong>(4 * 1024));

        auto* backup = findAccessibleWidget<QLineEdit>(dialog,
                                                       QStringLiteral("Cluster backup directory"));
        QVERIFY(backup != nullptr);
        backup->setText(backupRoot.path());
        const auto* browse = findAccessibleWidget<QPushButton>(
            dialog, QStringLiteral("Browse cluster backup directory"));
        QVERIFY(browse != nullptr);
        QCOMPARE(browse->styleSheet(), sak::ui::kSecondaryButtonStyle);

        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm cluster-size reformat backup and restore"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        QVERIFY(buttons != nullptr);
        auto* add_to_queue = buttons->button(QDialogButtonBox::Ok);
        QVERIFY(add_to_queue != nullptr);
        QVERIFY2(add_to_queue->isEnabled(), "proven different backup volume should be queueable");
        inspected = true;
        add_to_queue->click();
    });

    pressAction(button);
    QVERIFY(inspected);

    auto* queue = panel.findChild<QListWidget*>();
    QVERIFY2(queue != nullptr, "Pending operation queue should exist");
    QCOMPARE(queue->count(), 1);
    // Whole line: the target half is what proves the reformat was queued against the selected
    // partition, and a " - BLOCKED: ..." suffix would otherwise pass silently.
    QCOMPARE(queue->item(0)->text(), QStringLiteral("Change Cluster Size - Disk 0 Partition 1"));
}

void PartitionManagerPanelTests::allocateFreeSpaceQueuesAdjacentDonorOperation() {
    QTemporaryDir backupRoot;
    QVERIFY(backupRoot.isValid());

    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(allocateFreeSpaceInventoryFixture());
    sak::setPartitionStorageDeviceFixturesForTest(
        {{QDir::fromNativeSeparators(backupRoot.path()), QStringLiteral("backup-device")}});
    const auto reset = qScopeGuard([]() { sak::setPartitionStorageDeviceFixturesForTest({}); });

    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);

    auto* button = findToolButtonByName(&panel, QStringLiteral("Allocate Free Space"));
    QVERIFY2(button != nullptr, "Allocate Free Space action should exist");
    QCOMPARE(button->toolTip(),
             QStringLiteral(
                 "Back up adjacent donor, extend target, recreate donor, restore, and verify"));

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Allocate Free Space dialog should open");
        QCOMPARE(dialog->accessibleName(), QStringLiteral("Allocate Free Space"));

        auto* amount = findAccessibleWidget<QSpinBox>(dialog,
                                                      QStringLiteral("Allocate free space amount"));
        QVERIFY(amount != nullptr);
        amount->setValue(64);

        auto* backup = findAccessibleWidget<QLineEdit>(
            dialog, QStringLiteral("Allocate donor backup directory"));
        QVERIFY(backup != nullptr);
        backup->setText(backupRoot.path());

        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm allocate-free-space backup and restore"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        clickEnabledDialogAccept(dialog);
    });

    pressAction(button);
    QVERIFY(inspected);

    auto* queue = panel.findChild<QListWidget*>();
    QVERIFY2(queue != nullptr, "Pending operation queue should exist");
    QCOMPARE(queue->count(), 1);
    QCOMPARE(queue->item(0)->text(), QStringLiteral("Allocate Free Space - Disk 0 Partition 1"));
}

void PartitionManagerPanelTests::destructiveBackupIsRevalidatedAfterModal() {
    QTemporaryDir backup_root;
    QVERIFY(backup_root.isValid());
    sak::setPartitionStorageDeviceFixturesForTest(
        {{QDir::fromNativeSeparators(backup_root.path()), QStringLiteral("donor-device")}});
    const auto reset = qScopeGuard([]() { sak::setPartitionStorageDeviceFixturesForTest({}); });
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(allocateFreeSpaceInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);

    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Allocate Free Space dialog should open");
        auto* backup = findAccessibleWidget<QLineEdit>(
            dialog, QStringLiteral("Allocate donor backup directory"));
        auto* confirm = findAccessibleWidget<QCheckBox>(
            dialog, QStringLiteral("Confirm allocate-free-space backup and restore"));
        QVERIFY(backup != nullptr && confirm != nullptr);
        backup->setText(backup_root.path());
        confirm->setChecked(true);
        QTimer::singleShot(0, []() {
            if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warning->accept();
            }
        });
        dialog->accept();
    });

    auto* button = findToolButtonByName(&panel, QStringLiteral("Allocate Free Space"));
    QVERIFY2(button != nullptr, "Allocate Free Space action should exist");
    pressAction(button);
    QVERIFY(panel.testQueuedOperationsForReview().isEmpty());
}

void PartitionManagerPanelTests::unallocatedAllocateFreeSpaceQueuesAdjacentEngines() {
    queueUnallocatedAllocateAndVerifyResize();
    queueUnallocatedAllocateAndVerifyMove();
}

void PartitionManagerPanelTests::formerCommercialCompatibilityActionsQueueDirectEngines() {
    QTemporaryDir backupRoot;
    QVERIFY(backupRoot.isValid());

    for (const auto& action : expectedMetadataActions()) {
        queueMetadataActionAndVerify(action, backupRoot.path());
    }
}

void PartitionManagerPanelTests::createDialogExposesSynchronizedHandleControls() {
    sak::PartitionManagerPanel panel;
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition Manager table should exist");
    addUnallocatedTestSelection(table);

    CreateDialogInspection result;

    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        if (!dialog) {
            return;
        }
        inspectCreateDialog(dialog, &result);
        dialog->reject();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onCreatePartition", Qt::DirectConnection));
    QVERIFY(result.inspected);
    QVERIFY(result.has_size_handle);
    QVERIFY(result.has_location_handle);
    QVERIFY2(result.windows_native_file_systems_only, qPrintable(result.file_system_items));
    QVERIFY(result.size_synced);
    QVERIFY(result.location_synced);
    QVERIFY(result.preview_drag_synced);
}

void PartitionManagerPanelTests::wipeActionLetsUserChooseScope() {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(applyReviewInventoryFixture());
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(1);
    QApplication::processEvents();

    bool inspected = false;
    const ScopedModalInspection inspection([&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Wipe dialog should open");
        auto* mode = findAccessibleWidget<QComboBox>(dialog, QStringLiteral("Wipe scope"));
        QVERIFY2(mode != nullptr, "Wipe scope selector should exist for a partition target");
        const int index = mode->findText(QStringLiteral("Entire partition (erase all data)"));
        QVERIFY(index >= 0);
        mode->setCurrentIndex(index);
        auto* confirm = findAccessibleWidget<QCheckBox>(dialog,
                                                        QStringLiteral("Confirm wipe partition"));
        QVERIFY(confirm != nullptr);
        confirm->setChecked(true);
        inspected = true;
        dialog->accept();
    });

    QVERIFY(QMetaObject::invokeMethod(&panel, "onWipeSelected", Qt::DirectConnection));
    QVERIFY(inspected);
    verifySingleQueuedOperation(&panel, QStringLiteral("Wipe Partition - Disk 0 Partition 1"));
}

// Fail-closed rule for Quick Partition size derivation: malformed custom sizes must NOT be
// silently substituted with an equal-size layout, and adversarial near-UINT64_MAX sizes must not
// overflow the total into a value that slips past the "total <= usable" validity check.
void PartitionManagerPanelTests::quickPartitionSizesFailClosedOnMalformedCustomAndOverflow() {
    const uint64_t usable = 400 * kTestMegabyteBytes;

    // Equal mode yields a valid even split.
    const QJsonObject equalOpts{{QStringLiteral("partition_count"), 4},
                                {QStringLiteral("size_mode"), QStringLiteral("equal")}};
    const auto equalSizes = sak::partitionQuickSizesForOptionsForTest(equalOpts, usable);
    // "Even split" is the actual claim: a count of 4 plus the validity predicate (total <=
    // usable) is equally satisfied by 4 unequal sizes, or by 4 sizes that leave most of the
    // disk unallocated. 400 MiB / 4 = 100 MiB each, exactly.
    QCOMPARE(equalSizes,
             QVector<uint64_t>({100 * kTestMegabyteBytes,
                                100 * kTestMegabyteBytes,
                                100 * kTestMegabyteBytes,
                                100 * kTestMegabyteBytes}));
    QVERIFY(sak::partitionQuickSizesAreValidForTest(equalSizes, usable));

    // Custom mode with a malformed (zero) size fails closed: empty result, never an equal-size
    // substitution, and nothing enqueueable.
    const QJsonArray badSizes{QString::number(100ULL * kTestMegabyteBytes), QStringLiteral("0")};
    const QJsonObject badOpts{{QStringLiteral("partition_count"), 2},
                              {QStringLiteral("size_mode"), QStringLiteral("custom")},
                              {QStringLiteral("custom_size_bytes"), badSizes}};
    const auto bad = sak::partitionQuickSizesForOptionsForTest(badOpts, usable);
    QVERIFY(bad.isEmpty());
    QVERIFY(!sak::partitionQuickSizesAreValidForTest(bad, usable));

    // Custom array count mismatching partition_count is malformed -> refused.
    const QJsonArray shortSizes{QString::number(100ULL * kTestMegabyteBytes)};
    const QJsonObject mismatchOpts{{QStringLiteral("partition_count"), 2},
                                   {QStringLiteral("size_mode"), QStringLiteral("custom")},
                                   {QStringLiteral("custom_size_bytes"), shortSizes}};
    QVERIFY(sak::partitionQuickSizesForOptionsForTest(mismatchOpts, usable).isEmpty());

    // Overflow: two near-UINT64_MAX custom sizes parse fine but their saturated total must stay
    // greater than usable so validity is false (no wrap-around acceptance).
    const QString huge = QString::number(std::numeric_limits<uint64_t>::max() - 10);
    const QJsonArray overflowSizes{huge, huge};
    const QJsonObject overflowOpts{{QStringLiteral("partition_count"), 2},
                                   {QStringLiteral("size_mode"), QStringLiteral("custom")},
                                   {QStringLiteral("custom_size_bytes"), overflowSizes}};
    const auto overflow = sak::partitionQuickSizesForOptionsForTest(overflowOpts, usable);
    QCOMPARE(overflow.size(), 2);
    QVERIFY(!sak::partitionQuickSizesAreValidForTest(overflow, usable));
}

void PartitionManagerPanelTests::quickPartitionBatchHonorsCapacityAtomically() {
    sak::PartitionDiskInfo disk;
    disk.disk_number = sak::DiskNumber{0};
    disk.partition_style = QStringLiteral("RAW");
    disk.health_status = QStringLiteral("Healthy");
    disk.operational_status = QStringLiteral("Online");
    disk.size_bytes = 1024 * kTestMegabyteBytes;
    disk.unallocated_regions.append(
        {disk.disk_number, kTestMegabyteBytes, disk.size_bytes - kTestMegabyteBytes});
    sak::PartitionInventory inventory;
    inventory.layout_hash = QStringLiteral("quick-partition-capacity-layout");
    inventory.disks.append(disk);
    const QJsonObject options{{QStringLiteral("partition_count"), 1},
                              {QStringLiteral("partition_scheme"), QStringLiteral("GPT")},
                              {QStringLiteral("size_mode"), QStringLiteral("equal")},
                              {QStringLiteral("file_system"), QStringLiteral("NTFS")},
                              {QStringLiteral("allocation_unit_bytes"), QStringLiteral("0")},
                              {QStringLiteral("label_prefix"), QStringLiteral("Data")},
                              {QStringLiteral("full_format"), false}};
    sak::PartitionTarget target;
    target.kind = sak::PartitionTargetKind::Disk;
    target.disk_number = disk.disk_number;
    target.size_bytes = disk.size_bytes;

    const auto fill_queue = [&target](sak::PartitionManagerPanel* panel, qsizetype count) {
        for (qsizetype index = 0; index < count; ++index) {
            panel->queueTestOperationForReview(sak::PartitionOperationType::SurfaceTest, target);
        }
    };

    sak::PartitionManagerPanel refused;
    refused.setTestInventoryForReview(inventory);
    fill_queue(&refused, sak::PartitionOperationQueue::kMaxOperationCount - 1);
    QVERIFY(!refused.queueQuickPartitionOperationsForTest(disk, options, inventory.layout_hash));
    QCOMPARE(refused.testQueuedOperationsForReview().size(),
             sak::PartitionOperationQueue::kMaxOperationCount - 1);
    auto* refused_table = refused.findChild<QTableWidget*>();
    QVERIFY2(refused_table != nullptr, "Partition table should exist");
    refused_table->selectRow(0);
    QSignalSpy refused_statuses(&refused, &sak::PartitionManagerPanel::statusMessage);
    const ScopedModalInspection inspection([]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        const auto reject_on_return = rejectDialogOnReturn(dialog);
        QVERIFY2(dialog != nullptr, "Quick Partition dialog should open");
        dialog->accept();
    });
    QVERIFY(QMetaObject::invokeMethod(&refused, "onQuickPartition", Qt::DirectConnection));
    QVERIFY(std::ranges::none_of(refused_statuses, [](const auto& arguments) {
        return arguments.at(0).toString() == QStringLiteral("Quick Partition queued");
    }));

    sak::PartitionManagerPanel accepted;
    accepted.setTestInventoryForReview(inventory);
    fill_queue(&accepted, sak::PartitionOperationQueue::kMaxOperationCount - 2);
    QSignalSpy accepted_statuses(&accepted, &sak::PartitionManagerPanel::statusMessage);
    const bool accepted_batch =
        accepted.queueQuickPartitionOperationsForTest(disk, options, inventory.layout_hash);
    const QString accepted_status = accepted_statuses.isEmpty()
                                        ? QStringLiteral("no controller status")
                                        : accepted_statuses.last().at(0).toString();
    QVERIFY2(accepted_batch, qPrintable(accepted_status));
    const auto accepted_operations = accepted.testQueuedOperationsForReview();
    QCOMPARE(accepted_operations.size(), sak::PartitionOperationQueue::kMaxOperationCount);
    QCOMPARE(static_cast<int>(accepted_operations.at(accepted_operations.size() - 2).type),
             static_cast<int>(sak::PartitionOperationType::InitializeDisk));
    QCOMPARE(static_cast<int>(accepted_operations.last().type),
             static_cast<int>(sak::PartitionOperationType::Create));
}

namespace {

// Dismisses whatever modal is up and reports whether it was a WIZARD (a message box is a
// modal too, and an action that only warns has not opened its wizard).
void dismissModalAndRecordWizard(bool* wizard_opened) {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    if (dialog == nullptr) {
        return;
    }
    if (qobject_cast<QMessageBox*>(dialog) == nullptr) {
        *wizard_opened = true;
    }
    dialog->reject();
}

bool invokeWizardSlot(sak::PartitionManagerPanel* panel, const char* slot) {
    bool wizard_opened = false;
    QTimer::singleShot(0, [&wizard_opened]() { dismissModalAndRecordWizard(&wizard_opened); });
    const bool invoked = QMetaObject::invokeMethod(panel, slot, Qt::DirectConnection);
    QApplication::processEvents();
    flushDeferredDeletes();
    return invoked && wizard_opened;
}

// A wizard entry point must refuse while the executor is consuming the queue, and must still
// work from an idle controller (so the refusal came from the guard, not an unqualified
// fixture). Toolbar/context-menu enablement is deliberately not relied on: the context menu
// stays live during an Apply.
void verifyWizardGuardedWhileBusy(const char* slot,
                                  const sak::PartitionInventory& inventory,
                                  int select_row,
                                  sak::PartitionManagerState busy_state) {
    sak::PartitionManagerPanel panel;
    panel.setTestInventoryForReview(inventory);
    auto* table = panel.findChild<QTableWidget*>();
    QVERIFY2(table != nullptr, "Partition table should exist");
    table->selectRow(select_row);
    QApplication::processEvents();

    panel.setTestApplyStateForReview(busy_state);
    // The wizard not opening is necessary but not sufficient: a slot that silently did nothing
    // (a missing entry point, a null selection) also satisfies it. The guard is what must have
    // fired, and it announces itself exactly once through statusMessage.
    QSignalSpy guardSpy(&panel, &sak::PartitionManagerPanel::statusMessage);
    QVERIFY2(!invokeWizardSlot(&panel, slot), slot);
    QCOMPARE(guardSpy.count(), 1);
    QCOMPARE(guardSpy.takeFirst().at(0).toString(),
             QStringLiteral("Wait for the current disk scan or operation to finish before "
                            "changing the queue"));
    auto* queue = panel.findChild<QListWidget*>();
    QVERIFY2(queue != nullptr, "Pending operation queue should exist");
    QCOMPARE(queue->count(), 0);

    panel.setTestApplyStateForReview(sak::PartitionManagerState::Ready);
    QVERIFY2(invokeWizardSlot(&panel, slot), slot);
}

}  // namespace

// R5 p11_gui-3: onQuickPartition / onAllocateFreeSpace / onConvertDynamicDiskToBasic called
// the controller's queueOperation directly, bypassing queueMutationBlockedByRunningOperation.
// The controller queues unconditionally (PlanningOperation -> QueueDirty), so a wizard run
// during an Apply corrupted the state machine mid-apply and mutated the queue the executor
// was consuming. Every entry point now goes through the one central guard.
void PartitionManagerPanelTests::wizardEntryPointsRespectRunningOperationGuard() const {
    verifyWizardGuardedWhileBusy("onQuickPartition",
                                 unallocatedAllocateInventoryFixture(),
                                 0,
                                 sak::PartitionManagerState::Applying);
    verifyWizardGuardedWhileBusy("onAllocateFreeSpace",
                                 allocateFreeSpaceInventoryFixture(),
                                 1,
                                 sak::PartitionManagerState::Applying);
    verifyWizardGuardedWhileBusy("onConvertDynamicDiskToBasic",
                                 metadataRebuildInventoryFixture(true),
                                 0,
                                 sak::PartitionManagerState::Applying);
    verifyWizardGuardedWhileBusy("onQuickPartition",
                                 unallocatedAllocateInventoryFixture(),
                                 0,
                                 sak::PartitionManagerState::RefreshingInventory);
}

// readRepoSource feeds every source assertion here, so pin that it reads CRLF and LF text alike
// on any checkout: a CRLF source failed controllerWatcherLifetimeBlocksInteraction on CI while an
// LF working copy passed it.
void PartitionManagerPanelTests::sourceTextReadIgnoresLineEndings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString crlf_path = dir.filePath(QStringLiteral("crlf.cpp"));
    const QString lf_path = dir.filePath(QStringLiteral("lf.cpp"));
    QFile crlf(crlf_path);
    QVERIFY(crlf.open(QIODevice::WriteOnly));
    QCOMPARE(crlf.write("a ||\r\n    b;\r\n"), qint64(14));
    crlf.close();
    QFile lf(lf_path);
    QVERIFY(lf.open(QIODevice::WriteOnly));
    QCOMPARE(lf.write("a ||\n    b;\n"), qint64(12));
    lf.close();
    QCOMPARE(readSourceText(crlf_path), QStringLiteral("a ||\n    b;\n"));
    QCOMPARE(readSourceText(lf_path), QStringLiteral("a ||\n    b;\n"));
}

void PartitionManagerPanelTests::controllerWatcherLifetimeBlocksInteraction() {
    const QString source =
        readRepoSource(QStringLiteral("src/core/partition_manager_controller.cpp"));
    const QString panel_source =
        readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    QVERIFY2(!source.isEmpty(), "partition manager controller source could not be read");
    QVERIFY2(!panel_source.isEmpty(), "partition manager panel source could not be read");
    QVERIFY(source.contains(QStringLiteral(
        "const bool watcher_active = m_inventory_watcher != nullptr || m_apply_watcher != nullptr "
        "||\n                                m_file_system_check_watcher != nullptr;")));
    QVERIFY(source.contains(QStringLiteral("return watcher_active || phase_active;")));
    QVERIFY(source.contains(QStringLiteral("m_inventory_watcher = watcher;")));
    QVERIFY(source.contains(QStringLiteral("if (rejectQueueMutationIfBusy())")));
    QVERIFY(panel_source.contains(QStringLiteral("if (m_controller->interactionBlocked())")));
    QVERIFY(panel_source.contains(
        QStringLiteral("const bool operation_running = m_controller->interactionBlocked();")));
    QVERIFY(panel_source.contains(
        QStringLiteral("const bool operation_cancellable = m_controller->canCancel();")));
}

// The scan-completion report is a pure function of the inventory, so the honesty rule is
// asserted without a live PowerShell scan: a disk whose partition enumeration failed can never
// be announced as up to date.
void PartitionManagerPanelTests::inventoryStateIsHonestAboutFailedPartitionEnumeration() {
    sak::PartitionInventory healthy = applyReviewInventoryFixture();
    QVERIFY(!healthy.hasPartitionEnumerationFailure());
    QCOMPARE(sak::PartitionManagerController::inventoryReadyState(healthy),
             sak::PartitionManagerState::Ready);
    QCOMPARE(sak::PartitionManagerController::inventoryStatusMessage(healthy),
             QStringLiteral("Disks and partitions are up to date"));

    sak::PartitionInventory degraded = healthy;
    degraded.disks[0].partition_enumeration_failed = true;
    degraded.disks[0].partition_enumeration_error = QStringLiteral("Access is denied.");
    QVERIFY(degraded.hasPartitionEnumerationFailure());
    QCOMPARE(sak::PartitionManagerController::inventoryReadyState(degraded),
             sak::PartitionManagerState::ReadyPartial);

    // The honesty claim is the WHOLE sentence: it must name the failed disk AND state that
    // operations on it are refused. The three fragment checks were jointly satisfied by a
    // message that said "incomplete" and listed the disk while omitting the refusal promise
    // -- which is the part an operator acts on.
    QCOMPARE(sak::PartitionManagerController::inventoryStatusMessage(degraded),
             QStringLiteral("The partition list is incomplete: the partitions of disk 0 could not "
                            "be listed. Operations on it are refused until a refresh "
                            "succeeds."));
}

QTEST_MAIN(PartitionManagerPanelTests)

#include "test_partition_manager_panel.moc"
