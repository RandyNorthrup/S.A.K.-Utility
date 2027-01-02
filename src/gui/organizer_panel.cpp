// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file organizer_panel.cpp
/// @brief Unified file management panel -- organizer + duplicate finder in tabs

#include "sak/organizer_panel.h"

#include "sak/detachable_log_window.h"
#include "sak/duplicate_finder_worker.h"
#include "sak/file_management_explorer_panel.h"
#include "sak/format_utils.h"
#include "sak/info_button.h"
#include "sak/layout_constants.h"
#include "sak/location_picker.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/organizer_worker.h"
#include "sak/panel_chrome.h"
#include "sak/running_operations.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QScrollArea>
#include <QSet>
#include <QtConcurrent>
#include <QThread>
#include <QVBoxLayout>

#include <array>
#include <utility>

namespace sak {

namespace {

constexpr int kCategoryTableMinHeight = 200;
constexpr int kCategoryTableColumnCount = 2;
constexpr int kProgressMaximum = 100;
constexpr int kDedupMinSizeMaxKb = 1'000'000;
constexpr int kDedupThreadCountMax = 64;
constexpr int kFallbackCpuCoreCount = 4;
// Upper bound for the on-UI-thread dedup summary walk: a deep recursive tree
// would otherwise freeze the GUI, so enumeration stops here and the totals are
// reported as a lower bound.
constexpr int kDedupSummaryMaxFiles = 20'000;

struct DedupScanTotals {
    qint64 bytes = 0;
    int files = 0;
    bool truncated = false;
};

// Bounded file walk for the dedup summary. Stops after kDedupSummaryMaxFiles so
// the GUI thread cannot be frozen enumerating a huge tree; a stopped walk sets
// @c truncated so the caller shows a lower bound, never a wrong exact figure.
DedupScanTotals scanDedupTotals(const QStringList& paths, const bool recursive) {
    DedupScanTotals totals;
    const auto flags = recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags;
    for (const QString& path : paths) {
        const QDir dir(path);
        if (!dir.exists()) {
            continue;
        }
        QDirIterator it(dir.absolutePath(), QDir::Files, flags);
        while (it.hasNext()) {
            if (totals.files >= kDedupSummaryMaxFiles) {
                totals.truncated = true;
                return totals;
            }
            it.next();
            totals.bytes += it.fileInfo().size();
            ++totals.files;
        }
    }
    return totals;
}

QString formatDedupBytes(const qint64 bytes) {
    return sak::formatBytes(bytes);
}

/// The summary line for @p folder_count folders and their counted files.
QString dedupTotalsText(int folder_count, const DedupScanTotals& totals) {
    const QString size_str = formatDedupBytes(totals.bytes);
    const QString folders =
        countOf(folder_count, OrganizerPanel::tr("folder"), OrganizerPanel::tr("folders"));
    const QString files =
        countOf(totals.files, OrganizerPanel::tr("file"), OrganizerPanel::tr("files"));
    // A truncated walk under-counts, so present files and size as a lower bound
    // rather than a wrong exact figure.
    return totals.truncated
               ? OrganizerPanel::tr("%1 | at least %2 (%3+) to scan").arg(folders, files, size_str)
               : OrganizerPanel::tr("%1 | %2 (%3) to scan").arg(folders, files, size_str);
}

struct DedupSettingsDefaults {
    int min_size_kb;
    bool recursive;
    bool parallel_hashing;
    int thread_count;
};

struct DedupSettingsWidgets {
    QSpinBox* min_size_spin{nullptr};
    QCheckBox* recursive_check{nullptr};
    QCheckBox* parallel_check{nullptr};
    QSpinBox* thread_spin{nullptr};
};

QString dedupTr(const char* text) {
    return QCoreApplication::translate("OrganizerPanel", text);
}

void addDialogButtonRow(QFormLayout* layout,
                        QDialog* dialog,
                        const QString& ok_text,
                        const QString& cancel_text) {
    auto* btn_layout = new QHBoxLayout();
    btn_layout->addStretch();

    auto* ok_btn = new QPushButton(ok_text, dialog);
    ok_btn->setStyleSheet(ui::kPrimaryButtonStyle);
    QObject::connect(ok_btn, &QPushButton::clicked, dialog, &QDialog::accept);
    btn_layout->addWidget(ok_btn);

    auto* cancel_btn = new QPushButton(cancel_text, dialog);
    cancel_btn->setStyleSheet(ui::kSecondaryButtonStyle);
    QObject::connect(cancel_btn, &QPushButton::clicked, dialog, &QDialog::reject);
    btn_layout->addWidget(cancel_btn);

    layout->addRow(btn_layout);
}

DedupSettingsWidgets addDedupSettingsRows(QFormLayout* layout,
                                          QDialog* dialog,
                                          const DedupSettingsDefaults& defaults) {
    DedupSettingsWidgets widgets;
    widgets.min_size_spin = new QSpinBox(dialog);
    widgets.min_size_spin->setMinimum(0);
    widgets.min_size_spin->setMaximum(kDedupMinSizeMaxKb);
    widgets.min_size_spin->setValue(defaults.min_size_kb);
    widgets.min_size_spin->setSuffix(dedupTr(" KB"));
    layout->addRow(InfoButton::createInfoLabel(
                       dedupTr("Minimum File Size:"),
                       dedupTr("Skip tiny files to speed up scanning (0 = check all files)"),
                       dialog),
                   widgets.min_size_spin);

    widgets.recursive_check = new QCheckBox(dedupTr("Include all nested subfolders"), dialog);
    widgets.recursive_check->setChecked(defaults.recursive);
    layout->addRow(
        InfoButton::createInfoLabel(
            dedupTr("Recursive Scan:"),
            dedupTr("Scan all subdirectories recursively, not just the top-level folder"),
            dialog),
        widgets.recursive_check);

    widgets.parallel_check = new QCheckBox(dedupTr("Use parallel hashing"), dialog);
    widgets.parallel_check->setChecked(defaults.parallel_hashing);
    layout->addRow(
        InfoButton::createInfoLabel(dedupTr("Parallel Hashing:"),
                                    dedupTr("Use multiple CPU cores for faster hash calculation. "
                                            "Disable for debugging or low-resource systems."),
                                    dialog),
        widgets.parallel_check);

    const int cpu_cores = QThread::idealThreadCount();
    widgets.thread_spin = new QSpinBox(dialog);
    widgets.thread_spin->setMinimum(0);
    widgets.thread_spin->setMaximum(kDedupThreadCountMax);
    widgets.thread_spin->setValue(defaults.thread_count);
    widgets.thread_spin->setSpecialValueText(
        dedupTr("Auto (%1 cores)").arg(cpu_cores > 0 ? cpu_cores : kFallbackCpuCoreCount));
    widgets.thread_spin->setEnabled(widgets.parallel_check->isChecked());
    QObject::connect(
        widgets.parallel_check, &QCheckBox::toggled, widgets.thread_spin, &QSpinBox::setEnabled);
    layout->addRow(InfoButton::createInfoLabel(dedupTr("Thread Count:"),
                                               dedupTr("Number of threads for parallel hashing. "
                                                       "0 = auto-detect from CPU cores."),
                                               dialog),
                   widgets.thread_spin);
    return widgets;
}

}  // namespace

OrganizerPanel::OrganizerPanel(QWidget* parent) : QWidget(parent), m_worker(nullptr) {
    connect(&m_dedup_summary_watcher, &QFutureWatcherBase::finished, this, [this] {
        const auto [generation, text] = m_dedup_summary_watcher.result();
        if (generation == m_dedup_summary_generation) {
            PanelChrome::of(m_dedup_page)->setPrimary(text);
        }
    });
    // Startup phase timings are debug-level breadcrumbs: the one info startup line is main's
    // "application ready in N ms".
    QElapsedTimer startup_timer;
    startup_timer.start();
    setupUi();
    logDebug("OrganizerPanel startup: setupUi took {} ms", startup_timer.restart());
    loadFileSystemTargets();
    logDebug("OrganizerPanel startup: mounted target refresh took {} ms", startup_timer.restart());
    setupDefaultCategories();
    logDebug("OrganizerPanel startup: default categories took {} ms", startup_timer.elapsed());
    // An organize run moves files; closing mid-run asks first and stops it at a file boundary.
    RunningOperations::add(
        this,
        tr("File organization"),
        [this] { return m_worker && m_worker->isRunning(); },
        [this] { onCancelClicked(); });
}

OrganizerPanel::~OrganizerPanel() {
    // Ask both to stop now so they wind down together; destroying the WorkerPtr members then
    // joins each within its stop deadline, or reports it and retains it until it finishes.
    if (m_worker) {
        m_worker->requestStop();
    }
    if (m_dedup_worker) {
        m_dedup_worker->requestStop();
    }
    logInfo("OrganizerPanel destroyed");
}

// ============================================================================
// Main setup -- panel header, tabbed layout, shared status bar
// ============================================================================

void OrganizerPanel::updateHeaderForTab(int index) {
    struct TabMeta {
        const char* icon;
        const char* title;
        const char* subtitle;
    };
    static constexpr std::array<TabMeta, 4> kTabs = {
        {
            {
                .icon = ":/icons/icons/panel_organizer.svg",
                .title = "File Organizer",
                .subtitle = "Organize files into categorized folders",
            },
            {
                .icon = ":/icons/icons/icons8-duplicate.svg",
                .title = "Duplicate Finder",
                .subtitle = "Find duplicate files to reclaim disk space",
            },
            {
                .icon = ":/icons/icons/panel_file_explorer.svg",
                .title = "File Explorer",
                .subtitle = "Browse mounted and supported non-Windows file systems",
            },
            {
                .icon = ":/icons/icons/panel_search.svg",
                .title = "Advanced Search",
                .subtitle = "Search file contents, metadata, archives, and binary data across "
                            "directory trees",
            },
        },
    };
    if (index >= 0 && std::cmp_less(index, std::size(kTabs))) {
        const auto& meta = kTabs[index];
        sak::updatePanelHeader(
            m_headerWidgets, QString::fromUtf8(meta.icon), tr(meta.title), tr(meta.subtitle));
    }
}

void OrganizerPanel::setupUi() {
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    root_layout->setSpacing(ui::kSpacingDefault);

    // Dynamic panel header -- updates when sub-tab changes
    m_headerWidgets =
        sak::createDynamicPanelHeader(this,
                                      QStringLiteral(":/icons/icons/panel_organizer.svg"),
                                      tr("File Organizer"),
                                      tr("Organize files into categorized folders"),
                                      root_layout);

    // Tabbed content
    m_tabs = new QTabWidget(this);
    m_tabs->addTab(createOrganizerTab(), tr("File Organizer"));
    m_tabs->addTab(createDuplicateFinderTab(), tr("Duplicate Finder"));
    m_file_explorer_panel = new FileManagementExplorerPanel(this);
    m_file_explorer_panel->enableTabSessionPersistence();
    m_tabs->addTab(m_file_explorer_panel, tr("File Explorer"));
    setAccessible(
        m_tabs,
        tr("File management tools"),
        tr("Switch between file organizer, duplicate finder, file explorer, and advanced search"));
    root_layout->addWidget(m_tabs, 1);

    // A message belongs to the tab that sent it. The File Explorer, still listing behind the File
    // Organizer sub-tab, put "Explorer loaded 32 items" there after the tab change had cleared the
    // bar (review 4, S22); it speaks only while it shows.
    connect(m_file_explorer_panel,
            &FileManagementExplorerPanel::statusMessage,
            this,
            [this](const QString& message, int timeout_ms) {
                if (m_file_explorer_panel->isVisible()) {
                    Q_EMIT statusMessage(message, timeout_ms);
                }
            });
    connect(m_file_explorer_panel,
            &FileManagementExplorerPanel::progressUpdate,
            this,
            &OrganizerPanel::progressUpdate);
    connect(m_file_explorer_panel,
            &FileManagementExplorerPanel::logOutput,
            this,
            &OrganizerPanel::logOutput);

    // Update header when sub-tab changes
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        updateHeaderForTab(index);
    });

    m_logToggle = new LogToggleSwitch(tr("Log"), this);
    sak::addLogFooter(root_layout, m_logToggle);
}

void OrganizerPanel::loadFileSystemTargets() {
    // Listed once for both rows at startup; each row reads them again when its list opens.
    const QVector<FileManagementTarget> mounted = FileManagementFileSystemBridge::mountedTargets();
    m_organizer_location->setFastTargets(mounted);
    m_dedup_location->setFastTargets(mounted);
}

FileManagementTarget OrganizerPanel::currentTargetOf(const LocationPicker* picker) {
    return (picker != nullptr) ? picker->currentTarget() : FileManagementTarget{};
}

FileManagementTarget OrganizerPanel::currentOrganizerTarget() const {
    return currentTargetOf(m_organizer_location);
}

FileManagementTarget OrganizerPanel::currentDedupTarget() const {
    return currentTargetOf(m_dedup_location);
}

LocationPicker* OrganizerPanel::createLocationPicker(const QString& name,
                                                     const QString& description) {
    auto* picker = new LocationPicker(this);
    picker->setAccessibleNames(name, description);
    // A scan's progress and result go to the status bar, as the Scan Disks button's did.
    connect(picker, &LocationPicker::statusMessage, this, &OrganizerPanel::statusMessage);
    return picker;
}

// ============================================================================
// Tab 1 -- File Organizer
// ============================================================================

// ============================================================================
// Organizer Tab -- Input Groups
// ============================================================================

QGroupBox* OrganizerPanel::createTargetDirectoryGroup() {
    auto* group = new QGroupBox(tr("File-System Target"), this);
    auto* group_layout = new QVBoxLayout(group);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);

    // One row: the folder or target to organize, its list (with Scan disks and Add raw disk or
    // image at the top) and Browse (sak::LocationPicker).
    m_organizer_location =
        createLocationPicker(QStringLiteral("Target Directory Path"),
                             tr("The folder to organize, or a mounted volume or raw/image target"));
    m_organizer_location->box()->lineEdit()->setPlaceholderText(
        tr("Select directory to organize..."));
    m_organizer_location->setBrowseCaption(tr("Select Directory to Organize"));
    group_layout->addWidget(m_organizer_location);

    // The directory's summary is the File Organizer page's status in the main window's status bar
    // (updateDirectorySummary), not a label under the path.
    return group;
}

QGroupBox* OrganizerPanel::createCategoryMappingGroup() {
    auto* group = new QGroupBox(tr("Category Mapping"), this);
    auto* group_layout = new QVBoxLayout(group);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);

    m_category_table = new QTableWidget(this);
    m_category_table->setColumnCount(kCategoryTableColumnCount);
    m_category_table->setHorizontalHeaderLabels(
        {tr("Category"), tr("Extensions (comma-separated)")});
    m_category_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    // Every column as wide as what it holds and the user's to resize; the extension lists, the
    // long column, take what is left (UI standard, column sizing). Category had it, half the
    // table empty beside lists cut short (screen check, 2027-01-01).
    fitColumnsToContents(m_category_table->horizontalHeader(), 1);
    m_category_table->setAlternatingRowColors(true);
    m_category_table->verticalHeader()->setVisible(false);  // no row numbers, as every other table
    m_category_table->setMinimumHeight(kCategoryTableMinHeight);
    m_category_table->setAccessibleName(QStringLiteral("Category Mappings Table"));
    m_category_table->setToolTip(QStringLiteral("File categories and their associated extensions"));
    group_layout->addWidget(m_category_table, 1);

    // The category edits sit at the left of the action row (createOrganizerControls), so the
    // table has the height their row took.
    m_add_category_button = new QPushButton(tr("Add Category"), this);
    m_add_category_button->setAccessibleName(QStringLiteral("Add Category"));
    m_add_category_button->setToolTip(QStringLiteral("Add a new file category row"));
    m_add_category_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_remove_category_button = new QPushButton(tr("Remove Selected"), this);
    m_remove_category_button->setAccessibleName(QStringLiteral("Remove Selected"));
    m_remove_category_button->setAccessibleDescription(QStringLiteral("Remove Category"));
    m_remove_category_button->setToolTip(
        QStringLiteral("Remove the selected category from the list"));
    m_remove_category_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_reset_categories_button = new QPushButton(tr("Reset to Defaults"), this);
    m_reset_categories_button->setAccessibleName(QStringLiteral("Reset to Defaults"));
    m_reset_categories_button->setAccessibleDescription(QStringLiteral("Reset Categories"));
    m_reset_categories_button->setToolTip(
        QStringLiteral("Restore the default category-to-extension mappings"));
    m_reset_categories_button->setStyleSheet(ui::kSecondaryButtonStyle);

    return group;
}

// ============================================================================
// Tab 1 -- File Organizer
// ============================================================================

QWidget* OrganizerPanel::createOrganizerTab() {
    auto* tab = new QWidget(this);
    auto* scroll_area = new QScrollArea(this);
    // The sub-tab's page owns its status, so the status bar shows it only while it is shown.
    m_organizer_page = scroll_area;
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);

    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    layout->setSpacing(ui::kSpacingDefault);

    layout->addWidget(createTargetDirectoryGroup());
    layout->addWidget(createCategoryMappingGroup(), 1);

    // Progress bar
    m_progress_bar = new QProgressBar(this);
    m_progress_bar->setRange(0, kProgressMaximum);
    m_progress_bar->setValue(0);
    m_progress_bar->setTextVisible(true);
    m_progress_bar->setVisible(false);
    m_progress_bar->setAccessibleName(QStringLiteral("Organization Progress"));
    layout->addWidget(m_progress_bar);

    createOrganizerControls(layout);
    createOrganizerOptions();

    connectOrganizerTabSignals();

    scroll_area->setWidget(tab);
    return scroll_area;
}

void OrganizerPanel::connectOrganizerTabSignals() {
    connect(m_organizer_location,
            &LocationPicker::locationChanged,
            this,
            &OrganizerPanel::onOrganizerLocationChanged);
    connect(m_organizer_location,
            &LocationPicker::locationBrowsed,
            this,
            [this](const QString& folder) {
                logMessage(QString("Target directory selected: %1").arg(folder));
            });
    connect(m_preview_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onPreviewClicked,
            Qt::QueuedConnection);
    connect(m_execute_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onExecuteClicked,
            Qt::QueuedConnection);
    connect(m_cancel_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onCancelClicked,
            Qt::QueuedConnection);
    connect(
        m_add_category_button, &QPushButton::clicked, this, &OrganizerPanel::onAddCategoryClicked);
    connect(m_remove_category_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onRemoveCategoryClicked,
            Qt::QueuedConnection);
    connect(m_reset_categories_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onResetCategoriesClicked,
            Qt::QueuedConnection);
}

void OrganizerPanel::createOrganizerControls(QVBoxLayout* layout) {
    Q_ASSERT(layout);
    Q_ASSERT(m_add_category_button);
    // One action row: the category edits at the left, the page's run buttons at the right.
    auto* row = new QHBoxLayout();
    row->addWidget(m_add_category_button);
    row->addWidget(m_remove_category_button);
    row->addWidget(m_reset_categories_button);
    row->addStretch();

    m_preview_button = new QPushButton(tr("Preview"), this);
    m_preview_button->setMinimumWidth(sak::kButtonWidthSmall);
    m_preview_button->setAccessibleName(QStringLiteral("Preview Organization"));
    m_preview_button->setToolTip(
        QStringLiteral("Preview file organization without making changes"));
    m_preview_button->setStyleSheet(ui::kSecondaryButtonStyle);
    row->addWidget(m_preview_button);

    m_execute_button = new QPushButton(tr("Organize Files"), this);
    m_execute_button->setMinimumWidth(sak::kButtonWidthMedium);
    m_execute_button->setAccessibleName(QStringLiteral("Organize Files"));
    m_execute_button->setAccessibleDescription(QStringLiteral("Execute Organization"));
    m_execute_button->setToolTip(QStringLiteral("Organize files into category folders"));
    // The page's one primary button. Scan, Manual, Browse, the category edits and Settings
    // were primary too, eight strong buttons on one page (review 4, Y12).
    m_execute_button->setStyleSheet(ui::kPrimaryButtonStyle);
    row->addWidget(m_execute_button);

    m_cancel_button = new QPushButton(tr("Cancel"), this);
    m_cancel_button->setMinimumWidth(sak::kButtonWidthSmall);
    m_cancel_button->setEnabled(false);
    m_cancel_button->setAccessibleName(QStringLiteral("Cancel Organization"));
    m_cancel_button->setToolTip(QStringLiteral("Cancel the current organization operation"));
    m_cancel_button->setStyleSheet(ui::kDangerButtonStyle);
    row->addWidget(m_cancel_button);

    layout->addLayout(row);
}

void OrganizerPanel::createOrganizerOptions() {
    Q_ASSERT(m_organizer_page);
    // The two settings the Settings dialog held, in the page's Log footer row (owner,
    // 2026-11-20). Neither was ever saved; each run reads them as they stand.
    auto* collision = new QWidget(this);
    auto* collision_row = new QHBoxLayout(collision);
    collision_row->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    collision_row->setSpacing(ui::kSpacingSmall);
    auto* collision_label = new QLabel(tr("If a name exists:"), collision);
    m_collision_strategy = new QComboBox(collision);
    m_collision_strategy->addItems({tr("Rename"), tr("Skip"), tr("Overwrite")});
    // Named by the words its label shows, so a voice user can say them (WCAG 2.5.3).
    m_collision_strategy->setAccessibleName(tr("If a name exists"));
    m_collision_strategy->setAccessibleDescription(tr("Collision strategy"));
    collision_label->setBuddy(m_collision_strategy);
    collision_row->addWidget(collision_label);
    collision_row->addWidget(m_collision_strategy);
    collision_row->addWidget(new InfoButton(
        tr("What to do with a file when its category folder already has a file of that name: "
           "rename the one being moved, skip it, or overwrite the one there"),
        collision));

    auto* subfolders = new QWidget(this);
    auto* subfolders_row = new QHBoxLayout(subfolders);
    subfolders_row->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    subfolders_row->setSpacing(ui::kSpacingSmall);
    m_create_subdirs_checkbox = new QCheckBox(tr("Create category subfolders"), subfolders);
    m_create_subdirs_checkbox->setAccessibleName(tr("Create category subfolders"));
    m_create_subdirs_checkbox->setAccessibleDescription(
        QStringLiteral("Create category subdirectories"));
    m_create_subdirs_checkbox->setChecked(true);
    subfolders_row->addWidget(m_create_subdirs_checkbox);
    subfolders_row->addWidget(new InfoButton(
        tr("Create each category's folder in the target folder when it does not exist yet"),
        subfolders));

    PanelChrome* chrome = PanelChrome::of(m_organizer_page);
    chrome->addFooterWidget(collision, FooterRole::Option);
    chrome->addFooterWidget(subfolders, FooterRole::Option);
}

// ============================================================================
// Duplicate Finder -- Group Builders
// ============================================================================

QGroupBox* OrganizerPanel::createScanDirectoriesGroup() {
    auto* group = new QGroupBox(tr("Scan Directories"), this);
    auto* group_layout = new QVBoxLayout(group);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);

    m_dedup_location =
        createLocationPicker(tr("Duplicate finder file-system target"),
                             tr("Choose a mounted volume or supported raw/image target"));
    m_dedup_location->setBrowseCaption(tr("Select Directory to Scan"));
    group_layout->addWidget(m_dedup_location);

    m_dedup_directory_list = new QListWidget(this);
    m_dedup_directory_list->setMinimumHeight(sak::kListAreaMinH);
    m_dedup_directory_list->setAccessibleName(QStringLiteral("Duplicate Scan Directories List"));
    m_dedup_directory_list->setToolTip(QStringLiteral("Directories to scan for duplicate files"));
    // Empty-only overlay (self-managed, parented to the list).
    new ui::ViewEmptyState(m_dedup_directory_list,
                           tr("Add a folder to scan with Browse or Add Directory"));
    group_layout->addWidget(m_dedup_directory_list);

    auto* btn_row = new QHBoxLayout();
    m_dedup_add_button = new QPushButton(tr("Add Directory"), this);
    m_dedup_add_button->setAccessibleName(QStringLiteral("Add Directory"));
    m_dedup_add_button->setAccessibleDescription(QStringLiteral("Add Scan Directory"));
    m_dedup_add_button->setToolTip(QStringLiteral("Add a directory to the scan list"));
    m_dedup_add_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_dedup_remove_button = new QPushButton(tr("Remove Selected"), this);
    m_dedup_remove_button->setAccessibleName(QStringLiteral("Remove Selected Directory"));
    m_dedup_remove_button->setToolTip(QStringLiteral("Remove highlighted directory from the list"));
    m_dedup_remove_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_dedup_clear_button = new QPushButton(tr("Clear All"), this);
    m_dedup_clear_button->setAccessibleName(QStringLiteral("Clear All Directories"));
    m_dedup_clear_button->setToolTip(QStringLiteral("Remove all directories from the scan list"));
    m_dedup_clear_button->setStyleSheet(ui::kSecondaryButtonStyle);
    btn_row->addWidget(m_dedup_add_button);
    btn_row->addWidget(m_dedup_remove_button);
    btn_row->addWidget(m_dedup_clear_button);
    btn_row->addStretch();
    group_layout->addLayout(btn_row);

    // What the list adds up to is the Duplicate Finder page's status in the main window's status
    // bar (updateDedupDirectorySummary), not a label under it.
    return group;
}

void OrganizerPanel::createDedupControls(QVBoxLayout* layout, QPushButton*& settings_btn) {
    Q_ASSERT(layout);
    auto* row = new QHBoxLayout();

    settings_btn = new QPushButton(tr("Settings"), this);
    settings_btn->setAccessibleName(QStringLiteral("Duplicate Finder Settings"));
    settings_btn->setToolTip(
        QStringLiteral("Configure minimum file size, recursion,"
                       " and hashing options"));
    settings_btn->setStyleSheet(ui::kSecondaryButtonStyle);
    row->addWidget(settings_btn);
    row->addStretch();

    m_dedup_scan_button = new QPushButton(tr("Find Duplicates"), this);
    m_dedup_scan_button->setMinimumWidth(sak::kButtonWidthMedium);
    m_dedup_scan_button->setStyleSheet(ui::kPrimaryButtonStyle);
    m_dedup_scan_button->setAccessibleName(QStringLiteral("Find Duplicates"));
    m_dedup_scan_button->setAccessibleDescription(QStringLiteral("Start Duplicate Scan"));
    m_dedup_scan_button->setToolTip(
        QStringLiteral("Scan the listed directories for duplicate files"
                       " using content hashing"));
    row->addWidget(m_dedup_scan_button);

    m_dedup_cancel_button = new QPushButton(tr("Cancel"), this);
    m_dedup_cancel_button->setMinimumWidth(sak::kButtonWidthSmall);
    m_dedup_cancel_button->setEnabled(false);
    m_dedup_cancel_button->setAccessibleName(QStringLiteral("Cancel Duplicate Scan"));
    m_dedup_cancel_button->setToolTip(QStringLiteral("Cancel the duplicate scan in progress"));
    m_dedup_cancel_button->setStyleSheet(ui::kDangerButtonStyle);
    row->addWidget(m_dedup_cancel_button);

    layout->addLayout(row);
}

// ============================================================================
// Tab 2 -- Duplicate Finder
// ============================================================================

QWidget* OrganizerPanel::createDuplicateFinderTab() {
    auto* tab = new QWidget(this);
    auto* scroll_area = new QScrollArea(this);
    m_dedup_page = scroll_area;
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    layout->setSpacing(ui::kSpacingDefault);
    layout->addWidget(createScanDirectoriesGroup());
    // Hidden options (managed via Settings dialog)
    m_dedup_min_size = new QSpinBox(this);
    m_dedup_min_size->setAccessibleName(QStringLiteral("Duplicate finder minimum file size"));
    m_dedup_min_size->setMinimum(0);
    m_dedup_min_size->setMaximum(kDedupMinSizeMaxKb);
    m_dedup_min_size->setValue(0);
    m_dedup_min_size->setVisible(false);
    m_dedup_recursive = new QCheckBox(tr("Recursive Scan"), this);
    m_dedup_recursive->setAccessibleName(QStringLiteral("Recursive Scan"));
    m_dedup_recursive->setAccessibleDescription(QStringLiteral("Recursive duplicate scan"));
    m_dedup_recursive->setChecked(true);
    m_dedup_recursive->setVisible(false);
    m_dedup_parallel_hashing = new QCheckBox(tr("Parallel Hashing"), this);
    m_dedup_parallel_hashing->setAccessibleName(QStringLiteral("Parallel Hashing"));
    m_dedup_parallel_hashing->setAccessibleDescription(
        QStringLiteral("Parallel duplicate hashing"));
    m_dedup_parallel_hashing->setChecked(true);
    m_dedup_parallel_hashing->setVisible(false);
    m_dedup_thread_count = new QSpinBox(this);
    m_dedup_thread_count->setAccessibleName(QStringLiteral("Duplicate finder thread count"));
    m_dedup_thread_count->setMinimum(0);
    m_dedup_thread_count->setMaximum(kDedupThreadCountMax);
    m_dedup_thread_count->setValue(0);
    m_dedup_thread_count->setVisible(false);

    // The last scan's results are a secondary of the page's status (onDedupResultsReady).

    // Progress bar
    m_dedup_progress_bar = new QProgressBar(this);
    m_dedup_progress_bar->setRange(0, kProgressMaximum);
    m_dedup_progress_bar->setValue(0);
    m_dedup_progress_bar->setTextVisible(true);
    m_dedup_progress_bar->setVisible(false);
    m_dedup_progress_bar->setAccessibleName(QStringLiteral("Duplicate Scan Progress"));
    layout->addWidget(m_dedup_progress_bar);

    QPushButton* settings_btn = nullptr;
    createDedupControls(layout, settings_btn);

    connectDuplicateFinderTabSignals(settings_btn);

    scroll_area->setWidget(tab);
    return scroll_area;
}

void OrganizerPanel::connectDuplicateFinderTabSignals(QPushButton* settings_btn) {
    connect(m_dedup_add_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onDedupAddDirectoryClicked,
            Qt::QueuedConnection);
    connect(m_dedup_location,
            &LocationPicker::targetChanged,
            this,
            &OrganizerPanel::onDedupTargetChanged);
    connect(m_dedup_location,
            &LocationPicker::locationBrowsed,
            this,
            &OrganizerPanel::addDedupDirectory);
    connect(m_dedup_remove_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onDedupRemoveDirectoryClicked,
            Qt::QueuedConnection);
    connect(m_dedup_clear_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onDedupClearAllClicked,
            Qt::QueuedConnection);
    connect(m_dedup_scan_button,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onDedupScanClicked,
            Qt::QueuedConnection);
    connect(
        m_dedup_cancel_button, &QPushButton::clicked, this, &OrganizerPanel::onDedupCancelClicked);
    connect(m_dedup_directory_list,
            &QListWidget::itemSelectionChanged,
            this,
            &OrganizerPanel::updateDedupButtons);
    updateDedupButtons();
    connect(settings_btn,
            &QPushButton::clicked,
            this,
            &OrganizerPanel::onDedupSettingsClicked,
            Qt::QueuedConnection);
}

// ============================================================================
// File Organizer -- logic
// ============================================================================

void OrganizerPanel::setupDefaultCategories() {
    Q_ASSERT(m_category_table);
    QMap<QString, QString> defaults = {
        {"Images", "jpg,jpeg,png,gif,bmp,svg,webp,ico,tiff,raw"},
        {"Documents", "pdf,doc,docx,txt,rtf,odt,xls,xlsx,ppt,pptx,csv"},
        {"Audio", "mp3,wav,flac,aac,ogg,m4a,wma,opus"},
        {"Video", "mp4,avi,mkv,mov,wmv,flv,webm,m4v"},
        {"Archives", "zip,rar,7z,tar,gz,bz2,xz,iso"},
        {"Code", "cpp,h,py,js,ts,java,cs,html,css,json,xml,yaml,yml"},
        {"Executables", "exe,msi,bat,cmd,ps1,sh"},
        {"Fonts", "ttf,otf,woff,woff2,eot"},
    };

    m_category_table->setRowCount(static_cast<int>(defaults.size()));
    int row = 0;
    for (auto it = defaults.begin(); it != defaults.end(); ++it) {
        m_category_table->setItem(row, 0, new QTableWidgetItem(it.key()));
        m_category_table->setItem(row, 1, new QTableWidgetItem(it.value()));
        ++row;
    }
}

void OrganizerPanel::onOrganizerLocationChanged() {
    // The picker shows a chosen local target as Windows writes it (review 2, N19) and keeps
    // Browse for folders on this PC.
    updateDirectorySummary();
}

void OrganizerPanel::updateDirectorySummary() {
    Q_ASSERT(m_organizer_location);
    Q_ASSERT(m_organizer_page);
    // Target blockers embed paths and device/volume names read off the medium; the status bar
    // draws its text as it is, never as markup.
    PanelChrome* chrome = PanelChrome::of(m_organizer_page);
    const QString path = m_organizer_location->workingPath().trimmed();
    const auto target = currentOrganizerTarget();
    if (path.isEmpty()) {
        // Nothing chosen is nothing to report; the path's placeholder asks for one.
        chrome->setPrimary(QString());
        return;
    }

    if (!target.root_path.isEmpty() && !target.can_organize) {
        chrome->setPrimary(target.blockers.join(QStringLiteral("; ")));
        return;
    }

    const QDir dir(path);
    if (!dir.exists()) {
        chrome->setPrimary(tr("Directory does not exist"));
        return;
    }

    const auto entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    qint64 total_size = 0;
    for (const auto& entry : entries) {
        total_size += entry.size();
    }

    const QString size_str = sak::formatBytes(total_size);

    const int subdir_count =
        static_cast<int>(dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot).size());
    chrome->setPrimary(tr("%1 (%2) | %3")
                           .arg(countOf(entries.size(), tr("file"), tr("files")),
                                size_str,
                                countOf(subdir_count, tr("subdirectory"), tr("subdirectories"))));
}

void OrganizerPanel::onPreviewClicked() {
    runOrganizer(true);
}

bool OrganizerPanel::validateOrganizerTarget() {
    const auto target = currentOrganizerTarget();
    if (!target.root_path.isEmpty() && !target.can_organize) {
        sak::showWarningLogged(this,
                               tr("Organizer Target Blocked"),
                               target.blockers.join(QStringLiteral("\n")));
        return false;
    }

    if (m_organizer_location->workingPath().isEmpty()) {
        sak::logWarning("Organization: no target directory selected");
        sak::showWarningLogged(this,
                               tr("Validation Error"),
                               tr("Please select a target directory."));
        return false;
    }

    const QDir target_dir(m_organizer_location->workingPath());
    if (!target_dir.exists()) {
        sak::logWarning("Organization: target directory does not exist: {}",
                        m_organizer_location->workingPath().toStdString());
        sak::showWarningLogged(this,
                               tr("Validation Error"),
                               tr("Target directory does not exist."));
        return false;
    }
    return validateCategoryMapping();
}

bool OrganizerPanel::confirmOrganizerExecution(const QDir& target_dir) {
    const int file_count =
        static_cast<int>(target_dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot).size());
    const auto result =
        sak::showQuestionLogged(this,
                                tr("Confirm Organization"),
                                tr("This will move up to %1 in:\n%2\n\n"
                                   "If a name exists: %3\n\n"
                                   "This operation cannot be automatically undone. Continue?")
                                    .arg(countOf(file_count, tr("file"), tr("files")),
                                         m_organizer_location->workingPath(),
                                         m_collision_strategy->currentText()),
                                QMessageBox::Yes | QMessageBox::No,
                                QMessageBox::No);
    return result == QMessageBox::Yes;
}

OrganizerWorker::Config OrganizerPanel::buildOrganizerConfig() const {
    OrganizerWorker::Config config;
    config.target_directory = m_organizer_location->workingPath();
    config.category_mapping = getCategoryMapping();
    config.preview_mode = m_preview_run;
    config.create_subdirectories = m_create_subdirs_checkbox->isChecked();

    const QString strategy = m_collision_strategy->currentText().toLower();
    config.collision_strategy = strategy;
    return config;
}

void OrganizerPanel::connectOrganizerWorkerSignals() {
    Q_ASSERT(m_worker);
    connect(m_worker.get(), &OrganizerWorker::started, this, &OrganizerPanel::onWorkerStarted);
    connect(m_worker.get(), &OrganizerWorker::finished, this, &OrganizerPanel::onWorkerFinished);
    connect(m_worker.get(), &OrganizerWorker::failed, this, &OrganizerPanel::onWorkerFailed);
    connect(m_worker.get(), &OrganizerWorker::cancelled, this, &OrganizerPanel::onWorkerCancelled);
    connect(m_worker.get(), &OrganizerWorker::fileProgress, this, &OrganizerPanel::onFileProgress);
    connect(
        m_worker.get(), &OrganizerWorker::previewResults, this, &OrganizerPanel::onPreviewResults);
}

void OrganizerPanel::connectDedupWorkerSignals() {
    Q_ASSERT(m_dedup_worker);
    connect(m_dedup_worker.get(),
            &DuplicateFinderWorker::started,
            this,
            &OrganizerPanel::onDedupWorkerStarted);
    connect(m_dedup_worker.get(),
            &DuplicateFinderWorker::finished,
            this,
            &OrganizerPanel::onDedupWorkerFinished);
    connect(m_dedup_worker.get(),
            &DuplicateFinderWorker::failed,
            this,
            &OrganizerPanel::onDedupWorkerFailed);
    connect(m_dedup_worker.get(),
            &DuplicateFinderWorker::cancelled,
            this,
            &OrganizerPanel::onDedupWorkerCancelled);
    connect(m_dedup_worker.get(),
            &DuplicateFinderWorker::scanProgress,
            this,
            &OrganizerPanel::onDedupScanProgress);
    connect(m_dedup_worker.get(),
            &DuplicateFinderWorker::resultsReady,
            this,
            &OrganizerPanel::onDedupResultsReady);
}

void OrganizerPanel::startOrganizerWorker(const OrganizerWorker::Config& config) {
    m_worker = makeWorker<OrganizerWorker>(config, this);
    connectOrganizerWorkerSignals();

    setOperationRunning(true);
    m_progress_bar->setValue(0);
    m_progress_bar->setVisible(true);
    Q_EMIT statusMessage(tr("Starting..."), 0);
    m_worker->start();

    const QString mode = config.preview_mode ? "Preview" : "Execute";
    logInfo("Organization operation initiated ({}): {}",
            mode.toStdString(),
            config.target_directory.toStdString());
}

void OrganizerPanel::onExecuteClicked() {
    runOrganizer(false);
}

void OrganizerPanel::runOrganizer(bool preview) {
    Q_ASSERT(m_organizer_location);
    if (!validateOrganizerTarget()) {
        return;
    }

    const QDir target_dir(m_organizer_location->workingPath());
    if (!preview && !confirmOrganizerExecution(target_dir)) {
        return;
    }

    m_preview_run = preview;
    m_worker.reset();
    startOrganizerWorker(buildOrganizerConfig());
}

void OrganizerPanel::onCancelClicked() {
    if (m_worker != nullptr) {
        m_worker->requestStop();
        logMessage(tr("Cancellation requested..."));
        Q_EMIT statusMessage(tr("Canceling..."), 0);
        logInfo("Organization cancellation requested by user");
    }
}

void OrganizerPanel::onAddCategoryClicked() {
    const int row = m_category_table->rowCount();
    m_category_table->insertRow(row);
    m_category_table->setItem(row, 0, new QTableWidgetItem(tr("New Category")));
    m_category_table->setItem(row, 1, new QTableWidgetItem(QString()));
    m_category_table->editItem(m_category_table->item(row, 0));
}

void OrganizerPanel::onResetCategoriesClicked() {
    const auto result = sak::showQuestionLogged(this,
                                                tr("Reset Categories"),
                                                tr("Reset all categories to their default values?\n"
                                                   "Any custom categories will be lost."),
                                                QMessageBox::Yes | QMessageBox::No,
                                                QMessageBox::No);
    if (result == QMessageBox::Yes) {
        setupDefaultCategories();
        logMessage(tr("Category mappings reset to defaults"));
    }
}

void OrganizerPanel::onRemoveCategoryClicked() {
    Q_ASSERT(m_category_table);
    const auto selected = m_category_table->selectedItems();
    if (selected.isEmpty()) {
        sak::showInformationLogged(this,
                                   tr("No Selection"),
                                   tr("Please select a category to remove."));
        return;
    }

    const int row = m_category_table->currentRow();
    if (row >= 0) {
        m_category_table->removeRow(row);
    }
}

void OrganizerPanel::onWorkerStarted() {
    const QString mode = m_preview_run ? "preview" : "organization";
    logMessage(QString("Starting %1...").arg(mode));
    Q_EMIT statusMessage(QString("%1 in progress").arg(mode), 0);
}

void OrganizerPanel::onWorkerFinished() {
    Q_ASSERT(m_progress_bar);
    setOperationRunning(false);
    m_progress_bar->setValue(kProgressMaximum);
    const QString mode = m_preview_run ? "Preview" : "Organization";
    Q_EMIT statusMessage(QString("%1 complete").arg(mode), sak::kTimerStatusDefaultMs);
    Q_EMIT progressUpdate(kProgressMaximum, kProgressMaximum);
    logMessage(QString("%1 completed successfully").arg(mode));
    sak::showInformationLogged(this,
                               QString("%1 Complete").arg(mode),
                               QString("%1 operation completed successfully.").arg(mode));
    logInfo("Organization operation completed successfully");
    updateDirectorySummary();
}

void OrganizerPanel::onWorkerFailed(int error_code, const QString& error_message) {
    Q_ASSERT(m_progress_bar);
    setOperationRunning(false);
    m_progress_bar->setVisible(false);
    const QString safe_error = error_message.trimmed().isEmpty()
                                   ? tr("the organizer reported no error detail")
                                   : error_message;
    // Ended without running to its end: the status bar's bar goes at once, as when idle, before
    // the message. Sent 0 of 100, it stayed at 0% beside "Ready" until the next run (fix batch
    // 5, F).
    Q_EMIT progressReset();
    Q_EMIT statusMessage(tr("Organization failed"), sak::kTimerStatusDefaultMs);
    logMessage(QString("Organization failed: Error %1: %2").arg(error_code).arg(safe_error));
    logError("Organization failed: {}", safe_error.toStdString());
    if (m_worker != nullptr && !m_worker->failedMoves().isEmpty()) {
        showScrollableResultsDialog(tr("Organization Finished With Errors"),
                                    organizerFailureReport(safe_error));
        updateDirectorySummary();
        return;
    }
    sak::showWarningLogged(this,
                           tr("Organization Failed"),
                           QString("Error %1: %2").arg(error_code).arg(safe_error));
}

QString OrganizerPanel::organizerFailureReport(const QString& error_message) const {
    const QStringList& failed = m_worker->failedMoves();
    const QString moved = countOf(m_worker->movedCount(), tr("file"), tr("files"));
    if (failed.size() == 1) {
        return tr("Moved %1.\n\n1 file could not be moved and stayed where it was (%2):"
                  "\n\n%3\n\nClose any program using it and run it again.")
            .arg(moved, error_message, failed.first());
    }
    return tr("Moved %1.\n\n%2 files could not be moved and stayed where they were (%3):"
              "\n\n%4\n\nClose any program using them and run it again.")
        .arg(moved, QString::number(failed.size()), error_message, failed.join(QLatin1Char('\n')));
}

void OrganizerPanel::onWorkerCancelled() {
    setOperationRunning(false);
    m_progress_bar->setVisible(false);
    logMessage(tr("Organization canceled by user"));
    Q_EMIT progressReset();
    Q_EMIT statusMessage(tr("Organization canceled"), sak::kTimerStatusMessageMs);
}

void OrganizerPanel::onFileProgress(int current, int total, const QString& file_path) {
    Q_ASSERT(m_progress_bar);
    Q_EMIT progressUpdate(current, total);

    if (total > 0) {
        const int pct = static_cast<int>(static_cast<double>(current) / total * kProgressMaximum);
        m_progress_bar->setValue(pct);
    }

    const QString filename = QFileInfo(file_path).fileName();
    Q_EMIT statusMessage(QString("Processing: %1").arg(filename), 0);
}

void OrganizerPanel::onPreviewResults(const QString& summary, int operation_count) {
    Q_ASSERT(m_progress_bar);
    m_progress_bar->setVisible(false);
    showScrollableResultsDialog(tr("Preview Results"), summary);
    logMessage(QString("Preview completed: %1 planned")
                   .arg(countOf(operation_count, tr("operation"), tr("operations"))));
}

QMap<QString, QStringList> OrganizerPanel::getCategoryMapping() const {
    Q_ASSERT(m_category_table);
    QMap<QString, QStringList> mapping;

    for (int row = 0; row < m_category_table->rowCount(); ++row) {
        const auto* category_item = m_category_table->item(row, 0);
        const auto* extensions_item = m_category_table->item(row, 1);

        if ((category_item == nullptr) || (extensions_item == nullptr)) {
            continue;
        }

        const QString category = category_item->text().trimmed();
        const QString extensions_str = extensions_item->text().trimmed();

        if (category.isEmpty() || extensions_str.isEmpty()) {
            continue;
        }

        QStringList extensions = extensions_str.split(',', Qt::SkipEmptyParts);
        for (auto& ext : extensions) {
            ext = ext.trimmed();
        }
        mapping[category] = extensions;
    }

    return mapping;
}

void OrganizerPanel::setOperationRunning(bool running) {
    Q_ASSERT(m_organizer_location);

    // Organizer controls. The picker itself keeps Browse off for a target not on this PC.
    m_organizer_location->setEnabled(!running);
    m_collision_strategy->setEnabled(!running);
    m_create_subdirs_checkbox->setEnabled(!running);
    m_category_table->setEnabled(!running);
    m_add_category_button->setEnabled(!running);
    m_remove_category_button->setEnabled(!running);
    m_reset_categories_button->setEnabled(!running);

    m_preview_button->setEnabled(!running);
    m_execute_button->setEnabled(!running);
    m_cancel_button->setEnabled(running);

    // Cross-lock: disable other file-management tabs while mutating organizer runs.
    for (int index = 0; index < m_tabs->count(); ++index) {
        if (index != 0) {
            m_tabs->setTabEnabled(index, !running);
        }
    }
}

void OrganizerPanel::logMessage(const QString& message) {
    if (message.trimmed().isEmpty()) {
        return;
    }
    Q_EMIT logOutput(message);
}

bool OrganizerPanel::validateCategoryMapping() const {
    const auto mapping = getCategoryMapping();
    if (mapping.isEmpty()) {
        sak::logWarning("No valid category mappings defined in organizer");
        sak::showWarningLogged(
            const_cast<OrganizerPanel*>(this),
            tr("Validation Error"),
            tr("No valid category mappings defined.\n"
               "Add at least one category with extensions, or reset to defaults."));
        return false;
    }

    QSet<QString> seen;
    for (auto it = mapping.cbegin(); it != mapping.cend(); ++it) {
        const QString lower = it.key().toLower();
        if (seen.contains(lower)) {
            sak::logWarning("Duplicate category name in organizer: {}", it.key().toStdString());
            sak::showWarningLogged(const_cast<OrganizerPanel*>(this),
                                   tr("Validation Error"),
                                   tr("Duplicate category name: \"%1\".\n"
                                      "Each category must have a unique name.")
                                       .arg(it.key()));
            return false;
        }
        seen.insert(lower);
    }
    return true;
}

void OrganizerPanel::showScrollableResultsDialog(const QString& title, const QString& text) {
    const QString safe_title = title.trimmed().isEmpty() ? tr("Results") : title;
    const QString safe_text = text.isEmpty() ? tr("No results to display.") : text;
    QDialog dialog(this);
    dialog.setWindowTitle(safe_title);
    dialog.setMinimumSize(sak::kDialogWidthLarge, sak::kDialogHeightMedium);
    dialog.resize(sak::kDialogWidthLarge, sak::kDialogHeightLarge);

    auto* layout = new QVBoxLayout(&dialog);

    auto* text_edit = new QTextEdit(&dialog);
    text_edit->setReadOnly(true);
    text_edit->setPlainText(safe_text);
    text_edit->setAccessibleName(QStringLiteral("Scan Results"));
    layout->addWidget(text_edit);

    auto* button_box = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    connect(button_box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(button_box);

    dialog.exec();
}

// ============================================================================
// Duplicate Finder -- logic
// ============================================================================

void OrganizerPanel::updateDedupDirectorySummary() {
    Q_ASSERT(m_dedup_directory_list);
    Q_ASSERT(m_dedup_page);
    // A mounted device/volume label is drawn as it is, never as markup.
    PanelChrome* chrome = PanelChrome::of(m_dedup_page);
    const int count = m_dedup_directory_list->count();
    updateDedupButtons();
    // Any count still being read describes an older list.
    ++m_dedup_summary_generation;
    if (count == 0) {
        // An empty list is nothing to report; Add Directory beside it is the next step.
        chrome->setPrimary(QString());
        return;
    }

    const auto target = currentDedupTarget();
    if (!target.root_path.isEmpty() && !target.local_file_system) {
        chrome->setPrimary(
            tr("%1 on %2 - %3")
                .arg(countOf(count, tr("virtual directory"), tr("virtual directories")),
                     target.label,
                     FileManagementFileSystemBridge::capabilitySummary(target)));
        return;
    }

    QStringList paths;
    paths.reserve(count);
    for (int i = 0; i < count; ++i) {
        paths.append(m_dedup_directory_list->item(i)->text());
    }
    // The walk reads up to 20,000 files' entries, seconds on a share or a slow disk: it runs on a
    // worker thread and the line says so meanwhile (L15). A newer list replaces an older count.
    chrome->setPrimary(
        tr("%1 | counting the files to scan...").arg(countOf(count, tr("folder"), tr("folders"))));
    const bool recursive = m_dedup_recursive->isChecked();
    const int generation = m_dedup_summary_generation;
    m_dedup_summary_watcher.setFuture(QtConcurrent::run([paths, recursive, count, generation] {
        return qMakePair(generation, dedupTotalsText(count, scanDedupTotals(paths, recursive)));
    }));
}

void OrganizerPanel::onDedupAddDirectoryClicked() {
    Q_ASSERT(m_dedup_directory_list);
    const auto target = currentDedupTarget();
    if (!target.root_path.isEmpty() && !target.local_file_system) {
        if (!target.can_duplicate_scan) {
            sak::showWarningLogged(this,
                                   tr("Duplicate Finder Target Blocked"),
                                   target.blockers.join(QStringLiteral("\n")));
            return;
        }
        bool ok = false;
        const QString virtual_path =
            QInputDialog::getText(this,
                                  tr("Add Target Directory"),
                                  tr("Directory path inside %1:").arg(target.label),
                                  QLineEdit::Normal,
                                  QStringLiteral("/"),
                                  &ok)
                .trimmed();
        if (!ok || virtual_path.isEmpty()) {
            return;
        }
        m_dedup_directory_list->addItem(virtual_path);
        updateDedupDirectorySummary();
        logMessage(QString("Added virtual scan directory: %1").arg(virtual_path));
        return;
    }

    const QString dir = QFileDialog::getExistingDirectory(this,
                                                          tr("Select Directory to Scan"),
                                                          m_dedup_location->workingPath(),
                                                          QFileDialog::ShowDirsOnly |
                                                              QFileDialog::DontResolveSymlinks);

    if (!dir.isEmpty()) {
        addDedupDirectory(dir);
    }
}

void OrganizerPanel::addDedupDirectory(const QString& dir) {
    Q_ASSERT(m_dedup_directory_list);
    for (int i = 0; i < m_dedup_directory_list->count(); ++i) {
        if (QDir(m_dedup_directory_list->item(i)->text()) == QDir(dir)) {
            sak::showInformationLogged(this,
                                       tr("Duplicate Directory"),
                                       tr("This directory is already in the scan list."));
            return;
        }
    }
    m_dedup_directory_list->addItem(QDir::toNativeSeparators(dir));
    updateDedupDirectorySummary();
    logMessage(QString("Added scan directory: %1").arg(dir));
}

void OrganizerPanel::onDedupRemoveDirectoryClicked() {
    Q_ASSERT(m_dedup_directory_list);
    const auto selected = m_dedup_directory_list->selectedItems();
    if (selected.isEmpty()) {
        sak::showInformationLogged(this,
                                   tr("No Selection"),
                                   tr("Please select a directory to remove."));
        return;
    }

    for (const auto* item : selected) {
        delete item;
    }
    updateDedupDirectorySummary();
}

void OrganizerPanel::onDedupClearAllClicked() {
    Q_ASSERT(m_dedup_directory_list);
    if (m_dedup_directory_list->count() == 0) {
        return;
    }

    const auto result = sak::showQuestionLogged(this,
                                                tr("Clear All"),
                                                tr("Remove all directories from the scan list?"),
                                                QMessageBox::Yes | QMessageBox::No,
                                                QMessageBox::No);
    if (result == QMessageBox::Yes) {
        m_dedup_directory_list->clear();
        updateDedupDirectorySummary();
        showDedupResults(QString());
        logMessage(tr("Scan directory list cleared"));
    }
}

void OrganizerPanel::onDedupScanClicked() {
    Q_ASSERT(m_dedup_directory_list);
    Q_ASSERT(m_dedup_min_size);
    if (m_dedup_directory_list->count() == 0) {
        sak::logWarning("Duplicate scan attempted with no directories selected");
        sak::showWarningLogged(this,
                               tr("Validation Error"),
                               tr("Please add at least one directory to scan for duplicates."));
        return;
    }

    m_dedup_worker.reset();

    DuplicateFinderWorker::Config config;
    const auto target = currentDedupTarget();
    if (!target.root_path.isEmpty() && !target.local_file_system) {
        if (!target.can_duplicate_scan) {
            sak::showWarningLogged(this,
                                   tr("Duplicate Finder Target Blocked"),
                                   target.blockers.join(QStringLiteral("\n")));
            return;
        }
        config.use_file_system_target = true;
        config.file_system_target = target;
        for (int i = 0; i < m_dedup_directory_list->count(); ++i) {
            config.virtual_directories.push_back(m_dedup_directory_list->item(i)->text());
        }
    } else {
        for (int i = 0; i < m_dedup_directory_list->count(); ++i) {
            config.scanDirectories.push_back(m_dedup_directory_list->item(i)->text());
        }
    }
    config.minimum_file_size = m_dedup_min_size->value() * sak::kBytesPerKB;
    config.recursive_scan = m_dedup_recursive->isChecked();
    config.parallel_hashing = m_dedup_parallel_hashing->isChecked();
    config.hash_thread_count = m_dedup_thread_count->value();

    m_dedup_worker = makeWorker<DuplicateFinderWorker>(config, this);

    connectDedupWorkerSignals();

    setDedupRunning(true);
    m_dedup_progress_bar->setValue(0);
    m_dedup_progress_bar->setVisible(true);
    showDedupResults(QString());
    Q_EMIT statusMessage(tr("Starting duplicate scan..."), 0);
    m_dedup_worker->start();

    logInfo("Duplicate finder scan initiated from organizer panel");
}

void OrganizerPanel::onDedupCancelClicked() {
    if (m_dedup_worker) {
        m_dedup_worker->requestStop();
        logMessage(tr("Duplicate scan cancellation requested..."));
        Q_EMIT statusMessage(tr("Canceling duplicate scan..."), 0);
    }
}

void OrganizerPanel::onDedupSettingsClicked() {
    Q_ASSERT(m_dedup_min_size);
    Q_ASSERT(m_dedup_recursive);
    Q_ASSERT(m_dedup_parallel_hashing);
    Q_ASSERT(m_dedup_thread_count);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Duplicate Finder Settings"));
    dialog.setMinimumWidth(sak::kDialogWidthSmall);

    auto* layout = new QFormLayout(&dialog);
    const DedupSettingsDefaults defaults{
        .min_size_kb = m_dedup_min_size->value(),
        .recursive = m_dedup_recursive->isChecked(),
        .parallel_hashing = m_dedup_parallel_hashing->isChecked(),
        .thread_count = m_dedup_thread_count->value(),
    };
    const auto widgets = addDedupSettingsRows(layout, &dialog, defaults);
    addDialogButtonRow(layout, &dialog, tr("OK"), tr("Cancel"));

    if (dialog.exec() == QDialog::Accepted) {
        m_dedup_min_size->setValue(widgets.min_size_spin->value());
        m_dedup_recursive->setChecked(widgets.recursive_check->isChecked());
        m_dedup_parallel_hashing->setChecked(widgets.parallel_check->isChecked());
        m_dedup_thread_count->setValue(widgets.thread_spin->value());
        updateDedupDirectorySummary();
    }
}

void OrganizerPanel::onDedupTargetChanged() {
    if (m_dedup_directory_list == nullptr) {
        return;  // No folder list yet: nothing to clear, and the summary is drawn from it.
    }
    // A folder on this PC names its drive, so a list of them holds for any other. A folder inside
    // a raw disk or an image means nothing outside it.
    const FileManagementTarget target = currentDedupTarget();
    const QString owner = target.root_path.isEmpty() || target.local_file_system ? QString()
                                                                                 : target.id;
    if (owner != m_dedup_list_owner) {
        m_dedup_list_owner = owner;
        m_dedup_directory_list->clear();
    }
    updateDedupDirectorySummary();
}

void OrganizerPanel::onDedupWorkerStarted() {
    logMessage(tr("Duplicate file scan started"));
    Q_EMIT statusMessage(tr("Duplicate scan in progress"), 0);
}

void OrganizerPanel::onDedupWorkerFinished() {
    setDedupRunning(false);
    m_dedup_progress_bar->setValue(kProgressMaximum);
    Q_EMIT statusMessage(tr("Duplicate scan complete"), sak::kTimerStatusDefaultMs);
    Q_EMIT progressUpdate(kProgressMaximum, kProgressMaximum);
    logMessage(tr("Duplicate scan completed successfully"));
    logInfo("Duplicate finder scan completed successfully");
}

void OrganizerPanel::onDedupWorkerFailed(int error_code, const QString& error_message) {
    Q_ASSERT(m_dedup_progress_bar);
    setDedupRunning(false);
    m_dedup_progress_bar->setVisible(false);
    const QString safe_error = error_message.trimmed().isEmpty()
                                   ? tr("the duplicate scan reported no error detail")
                                   : error_message;
    Q_EMIT progressReset();
    Q_EMIT statusMessage(tr("Duplicate scan failed"), sak::kTimerStatusDefaultMs);
    logMessage(QString("Duplicate scan failed: Error %1: %2").arg(error_code).arg(safe_error));
    sak::showWarningLogged(this,
                           tr("Scan Failed"),
                           QString("Error %1: %2").arg(error_code).arg(safe_error));
    logError("Duplicate finder scan failed: {}", safe_error.toStdString());
}

void OrganizerPanel::onDedupWorkerCancelled() {
    setDedupRunning(false);
    m_dedup_progress_bar->setVisible(false);
    logMessage(tr("Duplicate scan canceled by user"));
    Q_EMIT progressReset();
    Q_EMIT statusMessage(tr("Duplicate scan canceled"), sak::kTimerStatusMessageMs);
}

void OrganizerPanel::onDedupScanProgress(int current, int total, const QString& path) {
    Q_ASSERT(m_dedup_progress_bar);
    Q_EMIT progressUpdate(current, total);

    if (total > 0) {
        const int pct = static_cast<int>(static_cast<double>(current) / total * kProgressMaximum);
        m_dedup_progress_bar->setValue(pct);
    }

    const QFileInfo info(path);
    Q_EMIT statusMessage(QString("Scanning: %1").arg(info.fileName()), 0);
}

void OrganizerPanel::onDedupResultsReady(const QString& summary,
                                         int duplicate_count,
                                         qint64 wasted_space) {
    const QString size_str = sak::formatBytes(wasted_space);

    const QString results_text =
        tr("Found %1, %2 wasted space")
            .arg(countOf(duplicate_count, tr("duplicate file"), tr("duplicate files")), size_str);

    // The results stay in the page's status until the next scan or Clear All, in the colors its
    // results badge had: duplicates found are a warning, none a success.
    showDedupResults(results_text, duplicate_count > 0 ? StatusTone::Warning : StatusTone::Success);

    Q_EMIT statusMessage(results_text, sak::kTimerHealthPollMs);
    logMessage(results_text);

    showScrollableResultsDialog(tr("Duplicate Scan Results"), summary);
}

void OrganizerPanel::showDedupResults(const QString& text, StatusTone tone) {
    Q_ASSERT(m_dedup_page);
    PanelChrome::of(m_dedup_page)->setSecondary(QStringLiteral("results"), text, {}, tone);
}

void OrganizerPanel::updateDedupButtons() {
    // Each was live with an empty list and only said so when pressed (screen check, 2027-01-01).
    const bool has_folders = !m_dedup_running && m_dedup_directory_list->count() > 0;
    m_dedup_remove_button->setEnabled(has_folders &&
                                      !m_dedup_directory_list->selectedItems().isEmpty());
    m_dedup_clear_button->setEnabled(has_folders);
    m_dedup_scan_button->setEnabled(has_folders);
}

void OrganizerPanel::setDedupRunning(bool running) {
    Q_ASSERT(m_dedup_directory_list);
    Q_ASSERT(m_dedup_add_button);
    m_dedup_running = running;

    m_dedup_location->setEnabled(!running);
    m_dedup_directory_list->setEnabled(!running);
    m_dedup_add_button->setEnabled(!running);
    updateDedupButtons();
    m_dedup_cancel_button->setEnabled(running);

    // Cross-lock: disable other file-management tabs while duplicate scan runs.
    for (int index = 0; index < m_tabs->count(); ++index) {
        if (index != 1) {
            m_tabs->setTabEnabled(index, !running);
        }
    }
}

}  // namespace sak
