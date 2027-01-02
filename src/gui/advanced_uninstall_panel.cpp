// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_uninstall_panel.cpp
/// @brief Main UI panel for Advanced Uninstall -- program list, leftover
///        scanner, and cleanup workflow

#include "sak/advanced_uninstall_panel.h"

#include "sak/advanced_uninstall_controller.h"
#include "sak/detachable_log_window.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/panel_chrome.h"
#include "sak/process_runner.h"
#include "sak/restore_point_manager.h"
#include "sak/rich_text_safety.h"
#include "sak/running_operations.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPair>
#include <QPixmap>
#include <QProcess>
#include <QRadioButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace sak {

namespace {
constexpr int kOriginalIndexRole = Qt::UserRole + 100;
constexpr int kProgramKeyRole = Qt::UserRole + 101;
constexpr int kProgramTableStretch = 3;
constexpr int kLeftoverSectionStretch = 2;
constexpr qint64 kEstimatedSizeBytesPerKb = sak::kBytesPerKB;

// Reads a row's original-index payload fail-closed. A missing or wrong-typed
// kOriginalIndexRole value must NOT silently coerce to 0 (QVariant::toInt()'s
// default), which would target the FIRST program/leftover instead of the one the
// row actually maps to. Returns -1 on any missing/invalid payload so the caller's
// range check rejects it rather than acting on a mis-resolved row.
int originalRowIndex(const QTableWidgetItem* item) {
    if (item == nullptr) {
        return -1;
    }
    bool ok = false;
    const int idx = item->data(kOriginalIndexRole).toInt(&ok);
    return ok ? idx : -1;
}

struct ToolbarUi {
    QLineEdit* search_edit = nullptr;
    QComboBox* view_filter_combo = nullptr;
    QPushButton* refresh_button = nullptr;
    QPushButton* uninstall_button = nullptr;
    QPushButton* forced_uninstall_button = nullptr;
    QPushButton* batch_button = nullptr;
    QPushButton* settings_button = nullptr;
};

QString cleanupItemDisplayIdentity(const LeftoverItem& item) {
    if (!item.registryValueName.isEmpty()) {
        return QStringLiteral("%1 [registry value: %2]").arg(item.path, item.registryValueName);
    }
    QStringList qualifiers;
    if (!item.firewallDirection.isEmpty()) {
        qualifiers.append(QStringLiteral("dir=%1").arg(item.firewallDirection));
    }
    if (!item.firewallProfile.isEmpty()) {
        qualifiers.append(QStringLiteral("profile=%1").arg(item.firewallProfile));
    }
    if (!item.firewallProgram.isEmpty()) {
        qualifiers.append(QStringLiteral("program=%1").arg(item.firewallProgram));
    }
    return qualifiers.isEmpty()
               ? item.path
               : QStringLiteral("%1 [%2]").arg(item.path, qualifiers.join(QStringLiteral(", ")));
}

void addToolbarFilters(AdvancedUninstallPanel* panel, QHBoxLayout* toolbar, ToolbarUi* controls) {
    controls->search_edit = new QLineEdit(panel);
    controls->search_edit->setPlaceholderText(QObject::tr("Search programs..."));
    controls->search_edit->setClearButtonEnabled(true);
    controls->search_edit->setToolTip(
        QObject::tr("Filter programs by name, publisher, or version"));
    setAccessible(controls->search_edit,
                  QObject::tr("Search programs"),
                  QObject::tr("Filter the program list by name, publisher, or version"));
    toolbar->addWidget(controls->search_edit, 1);

    controls->view_filter_combo = new QComboBox(panel);
    controls->view_filter_combo->addItem(QObject::tr("All Programs"),
                                         static_cast<int>(ViewFilter::All));
    controls->view_filter_combo->addItem(QObject::tr("Win32 Only"),
                                         static_cast<int>(ViewFilter::Win32Only));
    controls->view_filter_combo->addItem(QObject::tr("UWP Only"),
                                         static_cast<int>(ViewFilter::UwpOnly));
    controls->view_filter_combo->addItem(QObject::tr("Bloatware"),
                                         static_cast<int>(ViewFilter::BloatwareOnly));
    controls->view_filter_combo->addItem(QObject::tr("Orphaned"),
                                         static_cast<int>(ViewFilter::OrphanedOnly));
    controls->view_filter_combo->setToolTip(QObject::tr("Filter programs by category"));
    setAccessible(controls->view_filter_combo,
                  QObject::tr("View filter"),
                  QObject::tr("Show all programs, Win32 only, UWP only, bloatware, or orphaned"));
    toolbar->addWidget(controls->view_filter_combo);
}

void addToolbarActions(AdvancedUninstallPanel* panel, QHBoxLayout* toolbar, ToolbarUi* controls) {
    toolbar->addSpacing(ui::kSpacingMedium);

    controls->refresh_button = new QPushButton(QObject::tr("Refresh"), panel);
    controls->refresh_button->setStyleSheet(ui::kSecondaryButtonStyle);
    controls->refresh_button->setToolTip(QObject::tr("Refresh the list of installed programs"));
    setAccessible(controls->refresh_button,
                  QObject::tr("Refresh programs"),
                  QObject::tr("Re-scan for installed programs"));
    toolbar->addWidget(controls->refresh_button);

    controls->uninstall_button = new QPushButton(QObject::tr("Uninstall"), panel);
    controls->uninstall_button->setStyleSheet(ui::kDangerButtonStyle);
    controls->uninstall_button->setToolTip(
        QObject::tr("Uninstall selected program and scan for leftovers"));
    controls->uninstall_button->setEnabled(false);
    setAccessible(
        controls->uninstall_button,
        QObject::tr("Uninstall program"),
        QObject::tr(
            "Run the native uninstaller then scan for leftover files and registry entries"));
    toolbar->addWidget(controls->uninstall_button);

    controls->forced_uninstall_button = new QPushButton(QObject::tr("Forced"), panel);
    controls->forced_uninstall_button->setStyleSheet(ui::kDangerButtonStyle);
    controls->forced_uninstall_button->setToolTip(
        QObject::tr("Force uninstall - skip native uninstaller, scan and remove all traces"));
    controls->forced_uninstall_button->setEnabled(false);
    setAccessible(controls->forced_uninstall_button,
                  QObject::tr("Forced uninstall"),
                  QObject::tr("Skip native uninstaller and remove all program traces directly"));
    toolbar->addWidget(controls->forced_uninstall_button);

    controls->batch_button = new QPushButton(QObject::tr("Batch"), panel);
    controls->batch_button->setStyleSheet(ui::kSecondaryButtonStyle);
    controls->batch_button->setToolTip(
        QObject::tr("Queue multiple programs for sequential uninstall"));
    controls->batch_button->setEnabled(false);
    setAccessible(controls->batch_button,
                  QObject::tr("Batch uninstall"),
                  QObject::tr(
                      "Add checked programs to the uninstall queue and process them sequentially"));
    toolbar->addWidget(controls->batch_button);
}

ToolbarUi buildToolbarUi(AdvancedUninstallPanel* panel, QHBoxLayout* toolbar) {
    ToolbarUi ui;
    addToolbarFilters(panel, toolbar, &ui);
    addToolbarActions(panel, toolbar, &ui);

    return ui;
}

struct ProgramTableColumns {
    int check = 0;
    int icon = 0;
    int name = 0;
    int publisher = 0;
    int version = 0;
    int size = 0;
    int date = 0;
    int count = 0;
};

struct ProgramTableUi {
    QTableWidget* program_table = nullptr;
};

ProgramTableUi buildProgramTableUi(AdvancedUninstallPanel* panel,
                                   QVBoxLayout* group_layout,
                                   const ProgramTableColumns& cols) {
    ProgramTableUi ui;

    ui.program_table = new QTableWidget(panel);
    ui.program_table->setColumnCount(cols.count);
    ui.program_table->setHorizontalHeaderLabels({QString(),  // Check column (no header text)
                                                 QString(),  // Icon column
                                                 QObject::tr("Name"),
                                                 QObject::tr("Publisher"),
                                                 QObject::tr("Version"),
                                                 QObject::tr("Size"),
                                                 QObject::tr("Install Date")});

    configureStandardTable(ui.program_table, QAbstractItemView::SingleSelection);
    ui.program_table->setSortingEnabled(true);
    ui.program_table->setContextMenuPolicy(Qt::CustomContextMenu);

    // Every column as wide as what it holds and the user's to resize; the last fills the row and
    // the name takes what is left (UI standard, column sizing).
    fitColumnsToContents(ui.program_table->horizontalHeader(), cols.name);

    setAccessible(ui.program_table,
                  QObject::tr("Program list"),
                  QObject::tr("List of installed programs with details"));
    group_layout->addWidget(ui.program_table);
    // The program count, the name-color key and the total size are the panel's status, in the
    // main window's status bar (updateStatusCounts); the list keeps no count row of its own.
    return ui;
}

struct LeftoverTableColumns {
    int check = 0;
    int risk = 0;
    int type = 0;
    int path = 0;
    int size = 0;
    int details = 0;
    int count = 0;
};

struct LeftoverSectionUi {
    QGroupBox* section = nullptr;
    QTableWidget* table = nullptr;
    QPushButton* select_all_button = nullptr;
    QPushButton* select_safe_button = nullptr;
    QPushButton* deselect_all_button = nullptr;
    QPushButton* delete_selected_button = nullptr;
};

void addLeftoverTable(AdvancedUninstallPanel* panel,
                      QVBoxLayout* section_layout,
                      const LeftoverTableColumns& cols,
                      LeftoverSectionUi* ui) {
    ui->table = new QTableWidget(panel);
    ui->table->setColumnCount(cols.count);
    ui->table->setHorizontalHeaderLabels({QString(),
                                          QObject::tr("Risk"),
                                          QObject::tr("Type"),
                                          QObject::tr("Path"),
                                          QObject::tr("Size"),
                                          QObject::tr("Details")});
    configureStandardTable(ui->table, QAbstractItemView::ExtendedSelection);
    ui->table->setSortingEnabled(true);
    fitColumnsToContents(ui->table->horizontalHeader(), cols.path);
    setAccessible(
        ui->table,
        QObject::tr("Leftover items"),
        QObject::tr(
            "Files, folders, registry entries, and system objects left behind after uninstall"));
    section_layout->addWidget(ui->table);
}

void addLeftoverButtons(AdvancedUninstallPanel* panel,
                        QVBoxLayout* section_layout,
                        LeftoverSectionUi* ui) {
    auto* button_row = new QHBoxLayout();
    ui->select_all_button = new QPushButton(QObject::tr("Select All"), panel);
    ui->select_all_button->setStyleSheet(ui::kSecondaryButtonStyle);
    ui->select_all_button->setToolTip(
        QObject::tr("Select all leftover items regardless of risk level"));
    setAccessible(ui->select_all_button, QObject::tr("Select all items"));
    button_row->addWidget(ui->select_all_button);

    ui->select_safe_button = new QPushButton(QObject::tr("Select Safe"), panel);
    ui->select_safe_button->setStyleSheet(ui::kSuccessButtonStyle);
    ui->select_safe_button->setToolTip(
        QObject::tr("Select all items classified as Safe for removal"));
    setAccessible(ui->select_safe_button, QObject::tr("Select safe items"));
    button_row->addWidget(ui->select_safe_button);

    ui->deselect_all_button = new QPushButton(QObject::tr("Deselect All"), panel);
    ui->deselect_all_button->setStyleSheet(ui::kSecondaryButtonStyle);
    ui->deselect_all_button->setToolTip(QObject::tr("Deselect all leftover items"));
    setAccessible(ui->deselect_all_button, QObject::tr("Deselect all"));
    button_row->addWidget(ui->deselect_all_button);

    button_row->addStretch();

    ui->delete_selected_button = new QPushButton(QObject::tr("Delete Selected"), panel);
    ui->delete_selected_button->setStyleSheet(ui::kDangerButtonStyle);
    ui->delete_selected_button->setToolTip(
        QObject::tr("Permanently delete all checked leftover items"));
    ui->delete_selected_button->setEnabled(false);
    setAccessible(ui->delete_selected_button,
                  QObject::tr("Delete selected leftovers"),
                  QObject::tr("Permanently remove checked files, folders, and registry entries"));
    button_row->addWidget(ui->delete_selected_button);

    section_layout->addLayout(button_row);
}

LeftoverSectionUi buildLeftoverSectionUi(AdvancedUninstallPanel* panel,
                                         const LeftoverTableColumns& cols) {
    LeftoverSectionUi ui;

    ui.section = new QGroupBox(QObject::tr("Leftover Items"), panel);
    auto* section_layout = new QVBoxLayout(ui.section);
    useGroupBoxPadding(section_layout);
    section_layout->setSpacing(ui::kSpacingSmall);

    // The section's name is its group box's title, as Installed Programs' is: a bold label of
    // its own read as another kind of section (review 5, Z19). Its count is a status secondary.
    addLeftoverTable(panel, section_layout, cols, &ui);
    addLeftoverButtons(panel, section_layout, &ui);
    return ui;
}
}  // namespace

// -- Construction ------------------------------------------------------------

AdvancedUninstallPanel::AdvancedUninstallPanel(QWidget* parent)
    : QWidget(parent), m_controller(std::make_unique<AdvancedUninstallController>(this)) {
    setupUi();
    connectEnumerationSignals();
    connectUninstallSignals();
    connectCleanupSignals();
    connectStatusSignals();
    // Uninstalling and leftover cleanup change the machine; closing asks first and cancels.
    RunningOperations::add(
        this,
        tr("Program uninstall"),
        [this]() {
            const AdvancedUninstallController::State state = m_controller->currentState();
            return state == AdvancedUninstallController::State::Uninstalling ||
                   state == AdvancedUninstallController::State::Cleaning;
        },
        [this]() { m_controller->cancelOperation(); });

    logMessage("Advanced Uninstall panel initialized.");
}

AdvancedUninstallPanel::~AdvancedUninstallPanel() {
    logMessage("Advanced Uninstall panel destroyed.");
}

void AdvancedUninstallPanel::connectEnumerationSignals() {
    connect(m_controller.get(),
            &AdvancedUninstallController::enumerationStarted,
            this,
            &AdvancedUninstallPanel::onEnumerationStarted);
    connect(m_controller.get(),
            &AdvancedUninstallController::enumerationProgress,
            this,
            &AdvancedUninstallPanel::onEnumerationProgress);
    connect(m_controller.get(),
            &AdvancedUninstallController::enumerationFinished,
            this,
            &AdvancedUninstallPanel::onEnumerationFinished);
    connect(m_controller.get(),
            &AdvancedUninstallController::enumerationFailed,
            this,
            &AdvancedUninstallPanel::onEnumerationFailed);
    connect(m_controller.get(),
            &AdvancedUninstallController::enumerationCancelled,
            this,
            &AdvancedUninstallPanel::onEnumerationCancelled);
}

void AdvancedUninstallPanel::connectUninstallSignals() {
    connect(m_controller.get(),
            &AdvancedUninstallController::uninstallStarted,
            this,
            &AdvancedUninstallPanel::onUninstallStarted);
    connect(m_controller.get(),
            &AdvancedUninstallController::uninstallProgress,
            this,
            &AdvancedUninstallPanel::onUninstallProgress);
    connect(m_controller.get(),
            &AdvancedUninstallController::leftoverScanFinished,
            this,
            &AdvancedUninstallPanel::onLeftoverScanFinished);
    connect(m_controller.get(),
            &AdvancedUninstallController::leftoversUpdated,
            this,
            &AdvancedUninstallPanel::onLeftoversUpdated);
    connect(m_controller.get(),
            &AdvancedUninstallController::uninstallFinished,
            this,
            &AdvancedUninstallPanel::onUninstallFinished);
    connect(m_controller.get(),
            &AdvancedUninstallController::uninstallFailed,
            this,
            &AdvancedUninstallPanel::onUninstallFailed);
    connect(m_controller.get(),
            &AdvancedUninstallController::uninstallCancelled,
            this,
            &AdvancedUninstallPanel::onUninstallCancelled);
    connect(m_controller.get(),
            &AdvancedUninstallController::batchItemFailed,
            this,
            [this](int index, int error_code, const QString& message) {
                const QVector<UninstallQueueItem> queued = m_controller->queue();
                const QString item_name = index >= 0 && index < queued.size()
                                              ? queued.at(index).program.displayName
                                              : tr("item %1").arg(index + 1);
                const QString detail = tr("Batch item %1 failed (error %2): %3")
                                           .arg(item_name)
                                           .arg(error_code)
                                           .arg(message);
                logMessage(detail);
                Q_EMIT statusMessage(detail, sak::kTimerStatusDefaultMs);
            });
}

void AdvancedUninstallPanel::connectCleanupSignals() {
    connect(m_controller.get(),
            &AdvancedUninstallController::autoCleanSafeStarted,
            this,
            [this](int) { m_auto_cleanup_in_progress = true; });
    connect(m_controller.get(),
            &AdvancedUninstallController::cleanupStarted,
            this,
            &AdvancedUninstallPanel::onCleanupStarted);
    connect(m_controller.get(),
            &AdvancedUninstallController::itemCleaned,
            this,
            &AdvancedUninstallPanel::onItemCleaned);
    connect(m_controller.get(),
            &AdvancedUninstallController::cleanupFinished,
            this,
            &AdvancedUninstallPanel::onCleanupFinished);
    connect(m_controller.get(),
            &AdvancedUninstallController::cleanupCancelled,
            this,
            &AdvancedUninstallPanel::onCleanupCancelled);
    connect(m_controller.get(),
            &AdvancedUninstallController::cleanupFailed,
            this,
            &AdvancedUninstallPanel::onCleanupFailed);
    connect(m_controller.get(),
            &AdvancedUninstallController::itemCleanupError,
            this,
            &AdvancedUninstallPanel::onItemCleanupError);
    connect(m_controller.get(),
            &AdvancedUninstallController::batchFailed,
            this,
            &AdvancedUninstallPanel::onBatchFailed);
}

void AdvancedUninstallPanel::connectStatusSignals() {
    connect(m_controller.get(),
            &AdvancedUninstallController::statusMessage,
            this,
            &AdvancedUninstallPanel::statusMessage);
    connect(m_controller.get(),
            &AdvancedUninstallController::progressUpdate,
            this,
            &AdvancedUninstallPanel::progressUpdate);
    connect(m_controller.get(),
            &AdvancedUninstallController::settingsError,
            this,
            [this](const QString& error) {
                logMessage(tr("Settings error: %1").arg(error));
                Q_EMIT statusMessage(tr("Advanced Uninstall settings error"),
                                     sak::kTimerStatusDefaultMs);
            });
    connect(m_controller.get(),
            &AdvancedUninstallController::batchFinished,
            this,
            [this](int succeeded,
                   int failed,
                   int cleanup_succeeded,
                   int cleanup_failed,
                   qint64 cleanup_bytes) {
                m_auto_cleanup_in_progress = false;
                m_auto_cleanup_failure_reported = false;
                setOperationRunning(false);
                logMessage(QString("Batch complete: %1 succeeded, %2 failed; cleanup "
                                   "removed %3, %4 failed (%5 recovered)")
                               .arg(countOf(succeeded,
                                            QStringLiteral("uninstall"),
                                            QStringLiteral("uninstalls")))
                               .arg(failed)
                               .arg(countOf(cleanup_succeeded,
                                            QStringLiteral("item"),
                                            QStringLiteral("items")))
                               .arg(cleanup_failed)
                               .arg(formatSize(cleanup_bytes)));
            });
}

// -- UI Setup ----------------------------------------------------------------

void AdvancedUninstallPanel::setupUi() {
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    root_layout->setSpacing(sak::ui::kSpacingNone);

    auto* content_widget = new QWidget(this);
    auto* main_layout = new QVBoxLayout(content_widget);
    main_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    main_layout->setSpacing(ui::kSpacingDefault);

    root_layout->addWidget(content_widget);

    createToolbar(main_layout);
    createProgramTable(main_layout);
    createLeftoverSection(main_layout);
    createFooterActions();
    // No count until the first scan reports one: "0 programs" before it would say none exist.
    showNameColourLegend();
}

void AdvancedUninstallPanel::createToolbar(QVBoxLayout* layout) {
    Q_ASSERT(layout);
    auto* toolbar = new QHBoxLayout();
    toolbar->setSpacing(ui::kSpacingSmall);

    {
        const ToolbarUi ui = buildToolbarUi(this, toolbar);
        m_search_edit = ui.search_edit;
        m_view_filter_combo = ui.view_filter_combo;
        m_refresh_button = ui.refresh_button;
        m_uninstall_button = ui.uninstall_button;
        m_forced_uninstall_button = ui.forced_uninstall_button;
        m_batch_button = ui.batch_button;
    }

    layout->addLayout(toolbar);

    // Connect toolbar signals
    connect(
        m_search_edit, &QLineEdit::textChanged, this, &AdvancedUninstallPanel::onSearchTextChanged);
    connect(m_view_filter_combo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &AdvancedUninstallPanel::onViewFilterChanged);
    connect(
        m_refresh_button, &QPushButton::clicked, this, &AdvancedUninstallPanel::onRefreshClicked);
    connect(m_uninstall_button,
            &QPushButton::clicked,
            this,
            &AdvancedUninstallPanel::onUninstallClicked,
            Qt::QueuedConnection);
    connect(m_forced_uninstall_button,
            &QPushButton::clicked,
            this,
            &AdvancedUninstallPanel::onForcedUninstallClicked,
            Qt::QueuedConnection);
    connect(m_batch_button,
            &QPushButton::clicked,
            this,
            &AdvancedUninstallPanel::onBatchUninstallClicked,
            Qt::QueuedConnection);
}

void AdvancedUninstallPanel::createProgramTable(QVBoxLayout* layout) {
    Q_ASSERT(layout);
    auto* group = new QGroupBox(tr("Installed Programs"), this);
    auto* group_layout = new QVBoxLayout(group);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    group_layout->setSpacing(ui::kSpacingSmall);

    const ProgramTableColumns cols{
        .check = kColCheck,
        .icon = kColIcon,
        .name = kColName,
        .publisher = kColPublisher,
        .version = kColVersion,
        .size = kColSize,
        .date = kColDate,
        .count = kProgramColumnCount,
    };

    {
        const ProgramTableUi ui = buildProgramTableUi(this, group_layout, cols);
        m_program_table = ui.program_table;
    }

    // Designed empty state over the table body; the loading message is raised/cleared from the
    // enumeration handlers. The QTableWidget's model exists as soon as the widget is built.
    m_program_empty_state = new sak::ui::ViewEmptyState(
        m_program_table, tr("Click Refresh to list the installed programs"));

    layout->addWidget(group, kProgramTableStretch);

    // Connections
    connect(m_program_table,
            &QTableWidget::itemSelectionChanged,
            this,
            &AdvancedUninstallPanel::onProgramSelectionChanged);
    connect(m_program_table,
            &QTableWidget::cellDoubleClicked,
            this,
            &AdvancedUninstallPanel::onProgramDoubleClicked);
    connect(m_program_table,
            &QTableWidget::customContextMenuRequested,
            this,
            &AdvancedUninstallPanel::onProgramContextMenu);
}

void AdvancedUninstallPanel::createLeftoverSection(QVBoxLayout* layout) {
    Q_ASSERT(layout);
    const LeftoverTableColumns cols{
        .check = kLeftoverColCheck,
        .risk = kLeftoverColRisk,
        .type = kLeftoverColType,
        .path = kLeftoverColPath,
        .size = kLeftoverColSize,
        .details = kLeftoverColDetails,
        .count = kLeftoverColumnCount,
    };

    {
        const LeftoverSectionUi ui = buildLeftoverSectionUi(this, cols);
        m_leftover_section = ui.section;
        m_leftover_table = ui.table;
        m_select_all_button = ui.select_all_button;
        m_select_safe_button = ui.select_safe_button;
        m_deselect_all_button = ui.deselect_all_button;
        m_delete_selected_button = ui.delete_selected_button;
    }

    // Empty state for the leftover table. No scan runs on this table directly, so it needs no
    // loading state; parented to the table, the overlay self-manages its lifetime.
    new sak::ui::ViewEmptyState(m_leftover_table, tr("No leftover items found"));

    layout->addWidget(m_leftover_section, kLeftoverSectionStretch);

    // Initially hidden
    m_leftover_section->setVisible(false);

    // Connections
    connect(m_select_all_button, &QPushButton::clicked, this, &AdvancedUninstallPanel::onSelectAll);
    connect(m_select_safe_button,
            &QPushButton::clicked,
            this,
            &AdvancedUninstallPanel::onSelectAllSafe);
    connect(
        m_deselect_all_button, &QPushButton::clicked, this, &AdvancedUninstallPanel::onDeselectAll);
    connect(m_delete_selected_button,
            &QPushButton::clicked,
            this,
            &AdvancedUninstallPanel::onDeleteSelectedLeftovers,
            Qt::QueuedConnection);
    connect(m_leftover_table,
            &QTableWidget::itemChanged,
            this,
            &AdvancedUninstallPanel::onLeftoverSelectionChanged);
    connect(m_program_table,
            &QTableWidget::itemChanged,
            this,
            &AdvancedUninstallPanel::onProgramTickChanged);
}

void AdvancedUninstallPanel::createFooterActions() {
    // Settings and Cancel sit in the Log footer row under the Application Management tabs, not in
    // a row of the panel's own.
    PanelChrome* chrome = PanelChrome::of(this);
    m_settings_button = new QPushButton(tr("Settings"), this);
    m_settings_button->setToolTip(
        tr("Configure uninstall preferences - recycle bin, restore points, "
           "default scan level, and more"));
    m_settings_button->setAccessibleName(tr("Uninstall settings"));
    m_settings_button->setStyleSheet(ui::kSecondaryButtonStyle);
    chrome->addFooterWidget(m_settings_button, FooterRole::Action);
    connect(m_settings_button,
            &QPushButton::clicked,
            this,
            &AdvancedUninstallPanel::showSettingsDialog,
            Qt::QueuedConnection);

    // R5-G20-2: in-panel Stop for the running enumeration/uninstall/cleanup. It is the single
    // control setOperationRunning(true) leaves enabled (every other control is disabled), so the
    // technician can halt work mid-run. Clicking it calls the controller's cooperative
    // cancelOperation() (requestCancel/requestStop on the workers -- a real stop, not a detach).
    // Hidden+disabled until an op starts; setOperationRunning drives its visible/enabled state.
    m_cancel_button = new QPushButton(tr("Cancel"), this);
    m_cancel_button->setToolTip(tr("Stop the running operation"));
    m_cancel_button->setAccessibleName(tr("Cancel current operation"));
    m_cancel_button->setStyleSheet(ui::kDangerButtonStyle);
    m_cancel_button->setVisible(false);
    m_cancel_button->setEnabled(false);
    chrome->addFooterWidget(m_cancel_button, FooterRole::Cancel);
    connect(m_cancel_button,
            &QPushButton::clicked,
            m_controller.get(),
            &AdvancedUninstallController::cancelOperation);
}

// -- Toolbar Slots -----------------------------------------------------------

void AdvancedUninstallPanel::onRefreshClicked() {
    logMessage("Refreshing installed programs...");
    m_controller->refreshPrograms();
}

void AdvancedUninstallPanel::onUninstallClicked() {
    auto program = selectedProgram();
    if (program.displayName.isEmpty()) {
        Q_EMIT statusMessage(tr("No program selected."), sak::kTimerStatusMessageMs);
        return;
    }
    showUninstallConfirmation(program);
}

void AdvancedUninstallPanel::onForcedUninstallClicked() {
    auto program = selectedProgram();
    if (program.displayName.isEmpty()) {
        Q_EMIT statusMessage(tr("No program selected."), sak::kTimerStatusMessageMs);
        return;
    }
    showForcedUninstallDialog(program);
}

void AdvancedUninstallPanel::onBatchUninstallClicked() {
    // Collect checked programs
    bool all_resolved = true;
    auto programs = selectedPrograms(&all_resolved);
    if (!all_resolved) {
        // Fail closed: queueing only the rows that still resolve would uninstall a SUBSET of the
        // checked programs without telling anyone which ones were dropped.
        sak::showWarningLogged(
            this,
            tr("Selection Out Of Date"),
            tr("One or more checked programs could not be resolved from the current list. "
               "Refresh and check them again - no batch was queued."));
        return;
    }
    if (programs.isEmpty()) {
        Q_EMIT statusMessage(tr("No programs checked for batch uninstall."),
                             sak::kTimerStatusMessageMs);
        return;
    }

    // Add all checked to queue
    if (!m_controller->clearQueue()) {
        return;
    }
    for (const auto& p : programs) {
        if (!m_controller->addToQueue(
                p, m_controller->defaultScanLevel(), m_controller->autoCleanSafe())) {
            if (!m_controller->clearQueue()) {
                sak::logError("Failed to clear a partially admitted uninstall batch");
            }
            sak::showWarningLogged(
                this,
                tr("Batch Queue Refused"),
                tr("The selected programs could not all be admitted to the batch. No partial "
                   "batch was kept."));
            return;
        }
    }

    showBatchUninstallDialog();
}

void AdvancedUninstallPanel::onSearchTextChanged(const QString& text) {
    m_search_filter = text;
    applyFilter();
}

void AdvancedUninstallPanel::onViewFilterChanged(int index) {
    m_view_filter = static_cast<ViewFilter>(m_view_filter_combo->itemData(index).toInt());
    applyFilter();
}

// -- Controller Signal Handlers ----------------------------------------------

void AdvancedUninstallPanel::onEnumerationStarted() {
    setOperationRunning(true);
    // On an empty list only: over the rows of the last scan it was drawn across the removed
    // program's selected row (review 5, Z19). A refresh keeps those rows until it ends, as the
    // status bar says.
    if (m_program_table->rowCount() == 0) {
        m_program_empty_state->setLoading(tr("Loading installed programs..."));
    }
    Q_EMIT statusMessage(tr("Scanning installed programs..."), 0);
    Q_EMIT progressUpdate(0, 0);
    logMessage("Program enumeration started.");
}

void AdvancedUninstallPanel::onEnumerationProgress(int current, int total) {
    Q_EMIT progressUpdate(current, total);
}

void AdvancedUninstallPanel::onEnumerationFinished(QVector<ProgramInfo> programs) {
    m_all_programs = programs;
    // A tick outlives a refresh only on a program that is still installed.
    QSet<QString> still_there;
    for (const auto& program : m_all_programs) {
        if (m_ticked_programs.contains(programKey(program))) {
            still_there.insert(programKey(program));
        }
    }
    m_ticked_programs = still_there;
    applyFilter();
    m_program_empty_state->finishLoading(tr("No programs match"));
    setOperationRunning(false);
    endStatusBarProgress();
    Q_EMIT statusMessage(tr("Ready"), sak::kTimerStatusMessageMs);
    logMessage(QString("Found %1 installed programs.").arg(programs.size()));
}

void AdvancedUninstallPanel::onEnumerationFailed(const QString& error) {
    m_program_empty_state->clearLoading();
    setOperationRunning(false);
    resetStatusBarProgress();
    Q_EMIT statusMessage(tr("Enumeration failed"), sak::kTimerStatusDefaultMs);
    logMessage(QString("ERROR: Enumeration failed: %1").arg(error));
    sak::logError("Enumeration failed: {}", error.toStdString());
    // error may carry registry-derived (HKCU-writable) text, and the warning box renders in
    // AutoText mode, so escape it to markup rather than let it spoof the dialog.
    sak::showWarningLogged(
        this,
        tr("Enumeration Error"),
        tr("Failed to enumerate installed programs:\n%1").arg(error.toHtmlEscaped()));
}

void AdvancedUninstallPanel::onEnumerationCancelled() {
    m_program_empty_state->clearLoading();
    setOperationRunning(false);
    resetStatusBarProgress();
    Q_EMIT statusMessage(tr("Enumeration canceled"), sak::kTimerStatusDefaultMs);
    logMessage("Program enumeration canceled.");
}

void AdvancedUninstallPanel::onUninstallStarted(const QString& program_name) {
    m_auto_cleanup_failure_reported = false;
    setOperationRunning(true);
    // Invalidate any leftovers still shown from a PRIOR scan before this operation runs: they
    // belong to a different program, and if this uninstall later fails or is canceled the UI
    // re-enables with those stale, now-misattributed delete targets still present. A fresh scan
    // repopulates the section for this program.
    clearLeftoverTable();
    m_leftover_section->setVisible(false);
    Q_EMIT statusMessage(tr("Uninstalling: %1").arg(program_name), 0);
    Q_EMIT progressUpdate(0, kPercentMax);
    logMessage(QString("Uninstall started: %1").arg(program_name));
}

void AdvancedUninstallPanel::onUninstallProgress(int percent, const QString& phase) {
    Q_EMIT progressUpdate(percent, kPercentMax);
    Q_EMIT statusMessage(phase, 0);
}

void AdvancedUninstallPanel::onLeftoverScanFinished(QVector<LeftoverItem> leftovers) {
    displayLeftovers(leftovers);
    logMessage(QString("Leftover scan complete: %1 found.")
                   .arg(countOf(leftovers.size(), tr("item"), tr("items"))));
}

void AdvancedUninstallPanel::onLeftoversUpdated(QVector<LeftoverItem> leftovers) {
    displayLeftovers(leftovers);
    logMessage(QString("Leftovers remaining after cleanup: %1.").arg(leftovers.size()));
}

void AdvancedUninstallPanel::displayLeftovers(const QVector<LeftoverItem>& leftovers) {
    m_current_leftovers = leftovers;
    populateLeftoverTable(leftovers);
    m_leftover_section->setVisible(!leftovers.isEmpty());

    // Auto-select items based on user preference
    if (!leftovers.isEmpty()) {
        if (m_controller->selectAllByDefault()) {
            onSelectAll();
        } else {
            onSelectAllSafe();
        }
    }
}

void AdvancedUninstallPanel::onUninstallFinished(UninstallReport report) {
    m_auto_cleanup_in_progress = false;
    m_auto_cleanup_failure_reported = false;
    setOperationRunning(false);
    endStatusBarProgress();

    QString result_str;
    switch (report.uninstallResult) {
    case UninstallReport::UninstallResult::Success:
        result_str = "Success";
        break;
    case UninstallReport::UninstallResult::Failed:
        result_str = "Failed";
        break;
    case UninstallReport::UninstallResult::Cancelled:
        result_str = "Canceled";
        break;
    case UninstallReport::UninstallResult::Skipped:
        result_str = "Skipped";
        break;
    }

    Q_EMIT statusMessage(tr("Uninstall %1: %2").arg(result_str, report.programName),
                         sak::kTimerStatusDefaultMs);

    logMessage(QString("Uninstall complete: %1 -- %2 (exit code: %3)")
                   .arg(report.programName, result_str)
                   .arg(report.nativeExitCode));
    const int total_cleaned = report.filesDeleted + report.foldersDeleted +
                              report.registryKeysDeleted + report.registryValuesDeleted +
                              report.servicesRemoved + report.tasksRemoved +
                              report.firewallRulesRemoved + report.startupEntriesRemoved;
    logMessage(QString("  Leftovers found: %1, Cleaned: %2, Failed: %3")
                   .arg(report.foundLeftovers.size())
                   .arg(total_cleaned)
                   .arg(report.failedDeletions));

    // Refresh program list to reflect removal
    m_controller->refreshPrograms();
}

void AdvancedUninstallPanel::onUninstallFailed(int error_code, const QString& error) {
    m_auto_cleanup_in_progress = false;
    m_auto_cleanup_failure_reported = false;
    setOperationRunning(false);
    resetStatusBarProgress();
    Q_EMIT statusMessage(tr("Uninstall failed"), sak::kTimerStatusDefaultMs);
    logMessage(QString("ERROR: Uninstall failed (%1): %2").arg(error_code).arg(error));
    sak::logError("Uninstall failed ({}): {}", error_code, error.toStdString());
    // error may carry registry-derived (HKCU-writable) text, and the warning box renders in
    // AutoText mode, so escape it to markup rather than let it spoof the dialog.
    sak::showWarningLogged(this,
                           tr("Uninstall Error"),
                           tr("The uninstall operation failed (error %1):\n%2")
                               .arg(error_code)
                               .arg(error.toHtmlEscaped()));
}

void AdvancedUninstallPanel::onUninstallCancelled() {
    m_auto_cleanup_in_progress = false;
    m_auto_cleanup_failure_reported = false;
    setOperationRunning(false);
    resetStatusBarProgress();
    Q_EMIT statusMessage(tr("Uninstall canceled"), sak::kTimerStatusDefaultMs);
    logMessage("Uninstall operation canceled by user.");
}

void AdvancedUninstallPanel::onCleanupStarted(int total_items) {
    setOperationRunning(true);
    m_cleanup_progress = 0;
    m_cleanup_total = total_items;
    Q_EMIT progressUpdate(0, total_items);
    Q_EMIT statusMessage(tr("Cleaning %1...").arg(countOf(total_items, tr("item"), tr("items"))),
                         0);
    logMessage(QString("Cleanup started: %1 to remove.")
                   .arg(countOf(total_items, tr("item"), tr("items"))));
}

void AdvancedUninstallPanel::onItemCleaned(LeftoverItem item, bool success) {
    ++m_cleanup_progress;
    Q_EMIT progressUpdate(m_cleanup_progress, m_cleanup_total);
    const QString identity = cleanupItemDisplayIdentity(item);
    if (success) {
        logMessage(QString("  Removed: %1").arg(identity));
    } else {
        logMessage(QString("  FAILED to remove: %1").arg(identity));
    }
}

void AdvancedUninstallPanel::onItemCleanupError(LeftoverItem item, const QString& reason) {
    logMessage(tr("  Cleanup error for %1: %2").arg(cleanupItemDisplayIdentity(item), reason));
}

void AdvancedUninstallPanel::onCleanupFinished(int succeeded, int failed, qint64 bytes_recovered) {
    QString msg = tr("Cleanup complete: %1 removed").arg(succeeded);
    if (failed > 0) {
        msg += tr(", %1 failed").arg(failed);
    }
    if (bytes_recovered > 0) {
        msg += tr(" (%1 recovered)").arg(formatSize(bytes_recovered));
    }
    if (m_auto_cleanup_in_progress) {
        m_auto_cleanup_in_progress = false;
        logMessage(tr("Automatic %1").arg(msg));
        return;
    }

    setOperationRunning(false);
    endStatusBarProgress();
    Q_EMIT statusMessage(msg, sak::kTimerStatusDefaultMs);
    logMessage(msg);

    if (failed > 0) {
        sak::showWarningLogged(
            this,
            tr("Cleanup Incomplete"),
            tr("One or more items could not be removed. Close applications using them, review "
               "the cleanup log, and retry."));
    }

    // Only tear down the leftover view when everything actually cleaned. If any item failed, keep
    // the table and section visible so the failures stay on screen and remain retryable instead
    // of being silently erased under a "Cleanup complete" message.
    if (failed == 0) {
        clearLeftoverTable();
        m_leftover_section->setVisible(false);
    }

    // Refresh program list
    m_controller->refreshPrograms();
}

void AdvancedUninstallPanel::onCleanupCancelled() {
    // A canceled cleanup must un-busy the UI (otherwise the panel stays stuck "running") and leave
    // the leftover table as-is for the user to retry. The controller re-emits the leftovers still
    // present if this cancel ended a deferred auto-clean.
    m_auto_cleanup_in_progress = false;
    m_auto_cleanup_failure_reported = false;
    setOperationRunning(false);
    resetStatusBarProgress();
    Q_EMIT statusMessage(tr("Cleanup canceled"), sak::kTimerStatusDefaultMs);
    logMessage("Cleanup canceled.");
}

void AdvancedUninstallPanel::onCleanupFailed(int error_code, const QString& error) {
    m_auto_cleanup_failure_reported = m_auto_cleanup_in_progress;
    m_auto_cleanup_in_progress = false;
    setOperationRunning(false);
    resetStatusBarProgress();
    Q_EMIT statusMessage(tr("Cleanup failed"), sak::kTimerStatusDefaultMs);
    logMessage(tr("Cleanup failed (error %1): %2").arg(error_code).arg(error));
    sak::showWarningLogged(
        this,
        tr("Cleanup Failed"),
        tr("Cleanup stopped before completion (error %1). Review the cleanup log and retry.")
            .arg(error_code));
}

void AdvancedUninstallPanel::onBatchFailed(const QString& error) {
    const bool cleanup_failure_reported = m_auto_cleanup_failure_reported;
    if (m_controller->currentState() == AdvancedUninstallController::State::Idle) {
        m_auto_cleanup_in_progress = false;
        setOperationRunning(false);
        resetStatusBarProgress();
    }
    m_auto_cleanup_failure_reported = false;
    Q_EMIT statusMessage(tr("Batch uninstall failed"), sak::kTimerStatusDefaultMs);
    logMessage(tr("Batch uninstall failed: %1").arg(error));
    if (cleanup_failure_reported) {
        return;
    }
    sak::showWarningLogged(this,
                           tr("Batch Uninstall Failed"),
                           tr("The batch could not complete: %1").arg(error.toHtmlEscaped()));
}

// -- Program Table Slots -----------------------------------------------------

void AdvancedUninstallPanel::onProgramSelectionChanged() {
    const bool has_selection = m_program_table->currentRow() >= 0;
    m_uninstall_button->setEnabled(has_selection);
    m_forced_uninstall_button->setEnabled(has_selection);
}

void AdvancedUninstallPanel::onProgramDoubleClicked(int row, int /*column*/) {
    auto* name_item = m_program_table->item(row, kColName);
    if (name_item == nullptr) {
        return;
    }
    const int idx = originalRowIndex(name_item);
    if (idx >= 0 && idx < m_filtered_programs.size()) {
        showProgramProperties(m_filtered_programs[idx]);
    }
}

void AdvancedUninstallPanel::onProgramContextMenu(const QPoint& pos) {
    auto* item = m_program_table->itemAt(pos);
    if (item == nullptr) {
        return;
    }

    const int row = item->row();
    auto* name_item = m_program_table->item(row, kColName);
    if (name_item == nullptr) {
        return;
    }
    const int idx = originalRowIndex(name_item);
    if (idx < 0 || idx >= m_filtered_programs.size()) {
        return;
    }

    // Select this row so context actions work correctly
    m_program_table->setCurrentCell(row, 0);

    const auto& program = m_filtered_programs[idx];

    QMenu menu(this);
    menu.addAction(tr("Uninstall"), this, &AdvancedUninstallPanel::contextUninstall);
    menu.addAction(tr("Forced Uninstall"), this, &AdvancedUninstallPanel::contextForcedUninstall);
    menu.addSeparator();
    menu.addAction(tr("Add to Batch Queue"), this, &AdvancedUninstallPanel::contextAddToQueue);
    menu.addSeparator();

    auto* open_loc_action = menu.addAction(tr("Open Install Location"),
                                           this,
                                           &AdvancedUninstallPanel::contextOpenInstallLocation);
    open_loc_action->setEnabled(!program.installLocation.isEmpty());

    menu.addAction(tr("Copy Program Name"), this, &AdvancedUninstallPanel::contextCopyProgramName);

    auto* copy_uninstall_action = menu.addAction(
        tr("Copy Uninstall Command"), this, &AdvancedUninstallPanel::contextCopyUninstallCommand);
    copy_uninstall_action->setEnabled(!program.uninstallString.isEmpty());

    menu.addSeparator();
    menu.addAction(tr("Remove Registry Entry"),
                   this,
                   &AdvancedUninstallPanel::contextRemoveRegistryEntry);
    menu.addSeparator();
    menu.addAction(tr("Properties..."), this, &AdvancedUninstallPanel::contextShowProperties);

    menu.exec(m_program_table->viewport()->mapToGlobal(pos));
}

// -- Leftover Table Slots ----------------------------------------------------

void AdvancedUninstallPanel::onLeftoverSelectionChanged() {
    // Update delete button state based on checked items
    bool any_checked = false;
    for (int row = 0; row < m_leftover_table->rowCount(); ++row) {
        auto* check_item = m_leftover_table->item(row, kLeftoverColCheck);
        if ((check_item != nullptr) && check_item->checkState() == Qt::Checked) {
            any_checked = true;
            break;
        }
    }
    m_delete_selected_button->setEnabled(any_checked);
    updateStatusCounts();
}

void AdvancedUninstallPanel::onSelectAll() {
    m_leftover_table->blockSignals(true);
    for (int row = 0; row < m_leftover_table->rowCount(); ++row) {
        auto* check_item = m_leftover_table->item(row, kLeftoverColCheck);
        if (check_item == nullptr) {
            continue;
        }

        check_item->setCheckState(Qt::Checked);

        auto* type_item = m_leftover_table->item(row, kLeftoverColType);
        if (type_item == nullptr) {
            continue;
        }

        const int idx = originalRowIndex(type_item);
        if (idx < 0 || idx >= m_current_leftovers.size()) {
            continue;
        }
        m_current_leftovers[idx].selected = true;
    }
    m_leftover_table->blockSignals(false);
    onLeftoverSelectionChanged();
    logMessage("Selected all leftover items.");
}

void AdvancedUninstallPanel::onSelectAllSafe() {
    m_leftover_table->blockSignals(true);
    for (int row = 0; row < m_leftover_table->rowCount(); ++row) {
        auto* type_item = m_leftover_table->item(row, kLeftoverColType);
        if (type_item == nullptr) {
            continue;
        }
        const int idx = originalRowIndex(type_item);
        if (idx >= 0 && idx < m_current_leftovers.size() && m_current_leftovers[idx].deletable &&
            m_current_leftovers[idx].risk == LeftoverItem::RiskLevel::Safe) {
            auto* check_item = m_leftover_table->item(row, kLeftoverColCheck);
            if (check_item != nullptr) {
                check_item->setCheckState(Qt::Checked);
                m_current_leftovers[idx].selected = true;
            }
        }
    }
    m_leftover_table->blockSignals(false);
    onLeftoverSelectionChanged();
    logMessage("Selected all safe leftover items.");
}

void AdvancedUninstallPanel::onDeselectAll() {
    m_leftover_table->blockSignals(true);
    for (int row = 0; row < m_leftover_table->rowCount(); ++row) {
        auto* check_item = m_leftover_table->item(row, kLeftoverColCheck);
        if (check_item == nullptr) {
            continue;
        }

        check_item->setCheckState(Qt::Unchecked);

        auto* type_item = m_leftover_table->item(row, kLeftoverColType);
        if (type_item == nullptr) {
            continue;
        }

        const int idx = originalRowIndex(type_item);
        if (idx < 0 || idx >= m_current_leftovers.size()) {
            continue;
        }
        m_current_leftovers[idx].selected = false;
    }
    m_leftover_table->blockSignals(false);
    onLeftoverSelectionChanged();
}

namespace {

/// What a delete means for the items, with "Use Recycle Bin" on or off.
QString deletionConsequence(bool use_recycle_bin) {
    return use_recycle_bin ? QObject::tr(
                                 "Files and folders go to the Recycle Bin. Registry entries, "
                                 "services, scheduled tasks and firewall rules do not.")
                           : QObject::tr("This action cannot be undone.");
}

}  // namespace

void AdvancedUninstallPanel::onDeleteSelectedLeftovers() {
    bool all_resolved = true;
    auto leftovers = selectedLeftovers(&all_resolved);
    if (!all_resolved) {
        // Fail closed: deleting only the rows that still resolve would act on part of the
        // selection the user confirmed, and the rest would vanish silently.
        sak::showWarningLogged(
            this,
            tr("Selection Out Of Date"),
            tr("One or more checked leftover items could not be resolved from the current scan "
               "results. Re-scan and check them again - nothing was deleted."));
        return;
    }
    if (leftovers.isEmpty()) {
        return;
    }

    // Count items by risk
    int safe = 0, review = 0, risky = 0;
    for (const auto& item : leftovers) {
        switch (item.risk) {
        case LeftoverItem::RiskLevel::Safe:
            ++safe;
            break;
        case LeftoverItem::RiskLevel::Review:
            ++review;
            break;
        case LeftoverItem::RiskLevel::Risky:
            ++risky;
            break;
        }
    }

    QString msg = tr("Delete %1?\n\n"
                     "Safe: %2  |  Review: %3  |  Risky: %4\n\n%5")
                      .arg(countOf(leftovers.size(),
                                   tr("selected leftover item"),
                                   tr("selected leftover items")))
                      .arg(safe)
                      .arg(review)
                      .arg(risky)
                      .arg(deletionConsequence(m_controller->useRecycleBin()));

    if (risky > 0) {
        msg += risky == 1 ? tr("\n\nWARNING: 1 item is classified as RISKY. "
                               "Removing it may affect system stability.")
                          : tr("\n\nWARNING: %1 items are classified as RISKY. "
                               "Removing them may affect system stability.")
                                .arg(risky);
    }

    auto result = sak::showWarningLogged(
        this, tr("Confirm Deletion"), msg, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (result == QMessageBox::Yes) {
        m_controller->cleanLeftovers(leftovers, confirmAccounts(leftovers));
    }
}

QStringList AdvancedUninstallPanel::confirmAccounts(const QVector<LeftoverItem>& leftovers) {
    // Owner ruling 2026-11-17: another account's leftovers are deleted only when the technician
    // confirms that account, one account at a time.
    QMap<QString, QPair<QString, int>> accounts;  // SID -> (name, items)
    for (const LeftoverItem& item : leftovers) {
        if (!item.account_sid.isEmpty()) {
            auto entry = accounts.find(item.account_sid);
            if (entry == accounts.end()) {
                entry = accounts.insert(item.account_sid, {});
            }
            entry->first = item.account_name.isEmpty() ? item.account_sid : item.account_name;
            ++entry->second;
        }
    }
    QStringList confirmed;
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        const auto answer = sak::showQuestionLogged(
            this,
            tr("Another Account's Leftovers"),
            it.value().second == 1
                ? tr("1 of the selected items belongs to the account %1, not to you. Delete it "
                     "too?\n\nNo leaves it in place; the rest are still cleaned.")
                      .arg(it.value().first)
                : tr("%1 of the selected items belong to the account %2, not to you. Delete them "
                     "too?\n\nNo leaves them in place; the rest are still cleaned.")
                      .arg(QString::number(it.value().second), it.value().first),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer == QMessageBox::Yes) {
            confirmed.append(it.key());
        }
    }
    return confirmed;
}

// -- Context Menu Actions ----------------------------------------------------

void AdvancedUninstallPanel::contextUninstall() {
    auto program = selectedProgram();
    if (!program.displayName.isEmpty()) {
        showUninstallConfirmation(program);
    }
}

void AdvancedUninstallPanel::contextForcedUninstall() {
    auto program = selectedProgram();
    if (!program.displayName.isEmpty()) {
        showForcedUninstallDialog(program);
    }
}

void AdvancedUninstallPanel::contextAddToQueue() {
    // The batch is the ticked rows: pressing Batch builds it from them. So adding a program means
    // ticking its row, where it can be seen and taken back. A separate hidden queue was emptied by
    // Batch before it ever ran.
    const auto program = selectedProgram();
    auto* check_item = m_program_table->item(m_program_table->currentRow(), kColCheck);
    if (program.displayName.isEmpty() || check_item == nullptr) {
        return;
    }
    check_item->setCheckState(Qt::Checked);
    logMessage(QString("Added to batch: %1").arg(program.displayName));
    Q_EMIT statusMessage(
        tr("Added %1 to the batch. Press Batch to start.").arg(program.displayName),
        sak::kTimerStatusMessageMs);
}

void AdvancedUninstallPanel::contextOpenInstallLocation() {
    auto program = selectedProgram();
    if (program.installLocation.isEmpty()) {
        return;
    }

    // installLocation comes from the uninstall registry, and HKCU is writable without elevation,
    // so it is untrusted. "Open Install Location" must open a local DIRECTORY only: handing a
    // file, .exe, .lnk, .url, or a UNC/device path to the shell would launch or fetch attacker-
    // controlled content with this (possibly elevated) process's rights, or trigger network
    // authentication. Fail closed on anything that is not an existing on-disk folder.
    const QString& location = program.installLocation;
    if (location.startsWith(QLatin1String("\\\\")) || location.startsWith(QLatin1String("//"))) {
        sak::showWarningLogged(
            this,
            tr("Cannot Open Location"),
            tr("The install location is a network or device path and was not opened."));
        return;
    }

    const QFileInfo info(location);
    if (!info.exists() || !info.isDir()) {
        sak::showWarningLogged(this,
                               tr("Cannot Open Location"),
                               tr("The install location for this program is not a valid folder."));
        return;
    }

    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        sak::showWarningLogged(this,
                               tr("Cannot Open Location"),
                               tr("The install location could not be opened."));
        return;
    }
    if (auto opened = sak::openLocalPathInShell(canonical); !opened) {
        sak::showOpenFailureLogged(this, opened.error());
    }
}

void AdvancedUninstallPanel::contextCopyProgramName() {
    auto program = selectedProgram();
    if (!program.displayName.isEmpty()) {
        QApplication::clipboard()->setText(program.displayName);
        Q_EMIT statusMessage(tr("Program name copied to clipboard."), sak::kTimerStatusBriefMs);
    }
}

void AdvancedUninstallPanel::contextCopyUninstallCommand() {
    auto program = selectedProgram();
    if (!program.uninstallString.isEmpty()) {
        QApplication::clipboard()->setText(program.uninstallString);
        Q_EMIT statusMessage(tr("Uninstall command copied to clipboard."),
                             sak::kTimerStatusBriefMs);
    }
}

void AdvancedUninstallPanel::contextShowProperties() {
    auto program = selectedProgram();
    if (!program.displayName.isEmpty()) {
        showProgramProperties(program);
    }
}

void AdvancedUninstallPanel::contextRemoveRegistryEntry() {
    auto program = selectedProgram();
    if (program.displayName.isEmpty()) {
        return;
    }

    auto result =
        sak::showWarningLogged(this,
                               tr("Remove Registry Entry"),
                               tr("Remove the registry entry for '%1'?\n\n"
                                  "This will only remove the program's registration in Windows. "
                                  "Program files will NOT be deleted.\n\n"
                                  "This is useful for orphaned entries where the program "
                                  "is already uninstalled.")
                                   .arg(program.displayName.toHtmlEscaped()),
                               QMessageBox::Yes | QMessageBox::No,
                               QMessageBox::No);

    if (result == QMessageBox::Yes) {
        m_controller->removeRegistryEntry(program);
    }
}

// -- Table Population --------------------------------------------------------

void AdvancedUninstallPanel::populateProgramTable(const QVector<ProgramInfo>& programs) {
    m_program_table->setSortingEnabled(false);
    m_program_table->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_program_table);
    m_program_table->setRowCount(0);
    m_program_table->setRowCount(static_cast<int>(programs.size()));

    for (int row = 0; row < programs.size(); ++row) {
        const auto& prog = programs[row];

        // Check column
        auto* check_item = new QTableWidgetItem();
        check_item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        const QString key = programKey(prog);
        check_item->setData(kProgramKeyRole, key);
        check_item->setCheckState(m_ticked_programs.contains(key) ? Qt::Checked : Qt::Unchecked);
        m_program_table->setItem(row, kColCheck, check_item);

        // Icon column
        auto* icon_item = new QTableWidgetItem();
        if (!prog.cachedImage.isNull()) {
            icon_item->setIcon(QIcon(QPixmap::fromImage(prog.cachedImage)));
        }
        icon_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_program_table->setItem(row, kColIcon, icon_item);

        m_program_table->setItem(row, kColName, programNameItem(prog, row));

        // Publisher
        auto* pub_item = new QTableWidgetItem(prog.publisher);
        pub_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_program_table->setItem(row, kColPublisher, pub_item);

        // Version
        auto* ver_item = new QTableWidgetItem(prog.displayVersion);
        ver_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_program_table->setItem(row, kColVersion, ver_item);

        // Size sorts by bytes, not by its text
        auto* size_item = new NumericSortTableItem(
            formatSize(prog.estimatedSizeKB * kEstimatedSizeBytesPerKb),
            static_cast<qlonglong>(prog.estimatedSizeKB * kEstimatedSizeBytesPerKb));
        size_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        size_item->setData(Qt::UserRole, prog.estimatedSizeKB * kEstimatedSizeBytesPerKb);
        size_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_program_table->setItem(row, kColSize, size_item);

        // Install date
        auto* date_item = new QTableWidgetItem(readableRegistryDate(prog.installDate));
        date_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_program_table->setItem(row, kColDate, date_item);
    }

    m_program_table->setUpdatesEnabled(true);
    m_program_table->setSortingEnabled(true);
    m_program_table->sortByColumn(kColName, Qt::AscendingOrder);

    updateStatusCounts();
}

void AdvancedUninstallPanel::populateLeftoverTable(const QVector<LeftoverItem>& leftovers) {
    m_leftover_table->setSortingEnabled(false);
    m_leftover_table->setUpdatesEnabled(false);
    const QSignalBlocker leftover_blocker(m_leftover_table);
    m_leftover_table->setRowCount(0);
    m_leftover_table->setRowCount(static_cast<int>(leftovers.size()));

    for (int row = 0; row < leftovers.size(); ++row) {
        populateLeftoverRow(row, leftovers[row]);
    }

    m_leftover_table->setUpdatesEnabled(true);
    m_leftover_table->setSortingEnabled(true);

    int safe_count = 0;
    for (const auto& item : leftovers) {
        if (item.risk == LeftoverItem::RiskLevel::Safe) {
            ++safe_count;
        }
    }
    // The count is a status secondary while the section shows; an empty scan hides the section.
    PanelChrome::of(this)->setSecondary(
        QStringLiteral("leftovers"),
        leftovers.isEmpty()
            ? QString()
            : tr("%1 (%2 safe)")
                  .arg(countOf(leftovers.size(), tr("leftover item"), tr("leftover items")))
                  .arg(safe_count));
}

QString AdvancedUninstallPanel::leftoverTypeText(LeftoverItem::Type type) const {
    switch (type) {
    case LeftoverItem::Type::File:
        return tr("File");
    case LeftoverItem::Type::Folder:
        return tr("Folder");
    case LeftoverItem::Type::RegistryKey:
        return tr("Registry Key");
    case LeftoverItem::Type::RegistryValue:
        return tr("Registry Value");
    case LeftoverItem::Type::Service:
        return tr("Service");
    case LeftoverItem::Type::ScheduledTask:
        return tr("Scheduled Task");
    case LeftoverItem::Type::FirewallRule:
        return tr("Firewall Rule");
    case LeftoverItem::Type::StartupEntry:
        return tr("Startup Entry");
    case LeftoverItem::Type::ShellExtension:
        return tr("Shell Extension");
    }
    return {};
}

void AdvancedUninstallPanel::populateLeftoverRow(int row, const LeftoverItem& item) {
    auto* check_item = new QTableWidgetItem();
    // A report-only leftover is shown but must not be checkable at all: the scanner could
    // not tie that path to this program, so it carries no deletion authority (the
    // controller and CleanupWorker refuse it again regardless of what the table says).
    check_item->setFlags(item.deletable ? (Qt::ItemIsUserCheckable | Qt::ItemIsEnabled)
                                        : Qt::ItemIsEnabled);
    check_item->setCheckState(item.selected && item.deletable ? Qt::Checked : Qt::Unchecked);
    m_leftover_table->setItem(row, kLeftoverColCheck, check_item);

    // Risk level
    QString risk_text;
    QColor risk_color;
    switch (item.risk) {
    case LeftoverItem::RiskLevel::Safe:
        risk_text = tr("Safe");
        risk_color = ui::themedColor(ui::kColorSuccess);
        break;
    case LeftoverItem::RiskLevel::Review:
        risk_text = tr("Review");
        risk_color = ui::themedColor(ui::kColorWarning);
        break;
    case LeftoverItem::RiskLevel::Risky:
        risk_text = tr("Risky");
        risk_color = ui::themedColor(ui::kColorError);
        break;
    }
    auto* risk_item = new QTableWidgetItem(risk_text);
    risk_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    risk_item->setForeground(risk_color);
    QFont risk_font = risk_item->font();
    risk_font.setBold(true);
    risk_item->setFont(risk_font);
    m_leftover_table->setItem(row, kLeftoverColRisk, risk_item);

    // Type
    auto* type_item = new QTableWidgetItem(leftoverTypeText(item.type));
    type_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    type_item->setData(kOriginalIndexRole, row);  // Store original index for sort-safe lookup
    m_leftover_table->setItem(row, kLeftoverColType, type_item);

    // Path
    auto* path_item = new QTableWidgetItem(item.path);
    path_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    // Leftover paths come from disk and from the (HKCU-writable) uninstall registry keys, and a
    // tooltip has no plain-text mode, so wrap it to be shown literally.
    path_item->setToolTip(ui::asLiteralRichText(item.path));
    m_leftover_table->setItem(row, kLeftoverColPath, path_item);

    // Size sorts by bytes, not by its text
    auto* size_item = new NumericSortTableItem(formatSize(item.sizeBytes),
                                               static_cast<qlonglong>(item.sizeBytes));
    size_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    size_item->setData(Qt::UserRole, item.sizeBytes);
    size_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_leftover_table->setItem(row, kLeftoverColSize, size_item);

    // What it is, whose account it is in, and why it cannot be ticked or was not (owner,
    // 2026-11-17: show which account each leftover belongs to).
    const QString details =
        QString(item.description).replace(QLatin1String(" -- "), QLatin1String(" - "));
    auto* details_item = new QTableWidgetItem(details);
    details_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    details_item->setToolTip(ui::asLiteralRichText(details));
    m_leftover_table->setItem(row, kLeftoverColDetails, details_item);
}

void AdvancedUninstallPanel::clearLeftoverTable() {
    m_leftover_table->setRowCount(0);
    m_current_leftovers.clear();
    PanelChrome::of(this)->setSecondary(QStringLiteral("leftovers"), QString());
}

// -- Filtering ---------------------------------------------------------------

void AdvancedUninstallPanel::applyFilter() {
    m_filtered_programs.clear();

    for (const auto& prog : m_all_programs) {
        if (matchesFilter(prog)) {
            m_filtered_programs.append(prog);
        }
    }

    populateProgramTable(m_filtered_programs);

    // Update batch button
    m_batch_button->setEnabled(!m_filtered_programs.isEmpty());
}

static bool passesViewFilter(const ProgramInfo& program, ViewFilter view_filter) {
    switch (view_filter) {
    case ViewFilter::All:
        return true;
    case ViewFilter::Win32Only:
        return program.source != ProgramInfo::Source::UWP &&
               program.source != ProgramInfo::Source::Provisioned;
    case ViewFilter::UwpOnly:
        return program.source == ProgramInfo::Source::UWP ||
               program.source == ProgramInfo::Source::Provisioned;
    case ViewFilter::BloatwareOnly:
        return program.isBloatware;
    case ViewFilter::OrphanedOnly:
        return program.isOrphaned;
    }
    return true;
}

bool AdvancedUninstallPanel::matchesFilter(const ProgramInfo& program) const {
    if (!passesViewFilter(program, m_view_filter)) {
        return false;
    }

    if (program.isSystemComponent && !m_controller->showSystemComponents()) {
        return false;
    }

    if (!m_search_filter.isEmpty()) {
        const bool matches = program.displayName.contains(m_search_filter, Qt::CaseInsensitive) ||
                             program.publisher.contains(m_search_filter, Qt::CaseInsensitive) ||
                             program.displayVersion.contains(m_search_filter, Qt::CaseInsensitive);
        if (!matches) {
            return false;
        }
    }

    return true;
}

// -- Utility -----------------------------------------------------------------

QString AdvancedUninstallPanel::formatSize(qint64 bytes) const {
    if (bytes <= 0) {
        return QString();
    }
    return sak::formatBytes(bytes);
}

QString AdvancedUninstallPanel::totalSizeText(qint64 bytes) const {
    return bytes > 0 ? tr("Total size: %1").arg(formatSize(bytes))
                     : tr("Total size: not reported by these programs");
}

void AdvancedUninstallPanel::logMessage(const QString& message) {
    Q_EMIT logOutput(message);
}

void AdvancedUninstallPanel::endStatusBarProgress() {
    // The work has ended, so the status bar's bar is told it reached its end and hides it. Each end
    // used to send 0 of 1, which the status bar showed as a 0% bar beside "Ready" until the next
    // operation.
    Q_EMIT progressUpdate(1, 1);
}

void AdvancedUninstallPanel::resetStatusBarProgress() {
    // A failed or canceled operation did not reach its end: sent 1 of 1, it read 100% (fix batch
    // 5, F).
    Q_EMIT progressReset();
}

void AdvancedUninstallPanel::setOperationRunning(bool running) {
    // R5-G20-2: the Cancel/Stop button is the inverse of every other control -- shown and enabled
    // only WHILE an op runs, hidden+disabled otherwise. Every start handler passes running=true
    // and every terminal handler (success, error, and cancel alike) passes running=false, so it is
    // never stranded enabled after the op ends nor stuck disabled while one is in flight.
    m_cancel_button->setVisible(running);
    m_cancel_button->setEnabled(running);

    m_refresh_button->setEnabled(!running);
    m_batch_button->setEnabled(!running);
    m_search_edit->setEnabled(!running);
    m_view_filter_combo->setEnabled(!running);
    m_settings_button->setEnabled(!running);
    m_program_table->setEnabled(!running);

    // Leftover action buttons
    m_select_all_button->setEnabled(!running);
    m_select_safe_button->setEnabled(!running);
    m_deselect_all_button->setEnabled(!running);
    if (running) {
        m_delete_selected_button->setEnabled(false);
        m_uninstall_button->setEnabled(false);
        m_forced_uninstall_button->setEnabled(false);
    } else {
        // Re-sync button states based on actual selection
        onProgramSelectionChanged();
        onLeftoverSelectionChanged();
    }
}

ProgramInfo AdvancedUninstallPanel::selectedProgram() const {
    const int row = m_program_table->currentRow();
    if (row < 0) {
        return {};
    }
    auto* name_item = m_program_table->item(row, kColName);
    if (name_item == nullptr) {
        return {};
    }
    const int idx = originalRowIndex(name_item);
    if (idx >= 0 && idx < m_filtered_programs.size()) {
        return m_filtered_programs[idx];
    }
    return {};
}

QVector<ProgramInfo> AdvancedUninstallPanel::selectedPrograms(bool* all_resolved) const {
    // Every ticked program, including those the search text hides now: a tick is the person's
    // choice, and a filter is only what they are looking at.
    QVector<ProgramInfo> result;
    QSet<QString> found;
    for (const auto& program : m_all_programs) {
        const QString key = programKey(program);
        if (m_ticked_programs.contains(key) && !found.contains(key)) {
            found.insert(key);
            result.append(program);
        }
    }
    // A tick that no longer resolves to a program is reported, never quietly skipped: dropping
    // it would run the batch against a subset of what was ticked.
    if (all_resolved != nullptr) {
        *all_resolved = found.size() == m_ticked_programs.size();
    }
    return result;
}

QTableWidgetItem* AdvancedUninstallPanel::programNameItem(const ProgramInfo& prog, int row) {
    // A provisioned package is the copy Windows installs for each new account, and it often has
    // the same name as the installed one: shown bare, it read as a duplicate.
    auto* name_item =
        new QTableWidgetItem(prog.source == ProgramInfo::Source::Provisioned
                                 ? tr("%1 (provisioned for new accounts)").arg(prog.displayName)
                                 : prog.displayName);
    name_item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    name_item->setData(kOriginalIndexRole, row);  // Store original index for sort-safe lookup
    // Color code bloatware and orphaned
    if (prog.isBloatware) {
        name_item->setForeground(ui::themedColor(ui::kColorWarning));
        name_item->setToolTip(tr("Potential bloatware"));
    }
    if (prog.isOrphaned) {
        name_item->setForeground(ui::themedColor(ui::kColorError));
        name_item->setToolTip(tr("Orphaned - program files not found"));
    }
    return name_item;
}

QString AdvancedUninstallPanel::programKey(const ProgramInfo& program) {
    return QStringLiteral("%1|%2|%3|%4")
        .arg(static_cast<int>(program.source))
        .arg(program.registryKeyPath, program.packageFullName, program.displayName);
}

void AdvancedUninstallPanel::onProgramTickChanged(QTableWidgetItem* item) {
    if (item == nullptr || item->column() != kColCheck) {
        return;
    }
    const QString key = item->data(kProgramKeyRole).toString();
    if (key.isEmpty()) {
        return;
    }
    if (item->checkState() == Qt::Checked) {
        m_ticked_programs.insert(key);
    } else {
        m_ticked_programs.remove(key);
    }
}

QVector<LeftoverItem> AdvancedUninstallPanel::selectedLeftovers(bool* all_resolved) const {
    QVector<LeftoverItem> result;
    if (all_resolved != nullptr) {
        *all_resolved = true;
    }
    for (int row = 0; row < m_leftover_table->rowCount(); ++row) {
        auto* check_item = m_leftover_table->item(row, kLeftoverColCheck);
        if ((check_item != nullptr) && check_item->checkState() == Qt::Checked) {
            // Same all-or-nothing contract as selectedPrograms: an unresolvable checked row is
            // surfaced so the deletion can refuse rather than act on part of the selection.
            auto* type_item = m_leftover_table->item(row, kLeftoverColType);
            const int idx = (type_item != nullptr) ? originalRowIndex(type_item) : -1;
            if (idx >= 0 && idx < m_current_leftovers.size()) {
                auto item = m_current_leftovers[idx];
                item.selected = true;
                result.append(item);
            } else if (all_resolved != nullptr) {
                *all_resolved = false;
            }
        }
    }
    return result;
}

void AdvancedUninstallPanel::showNameColourLegend() {
    // What the name colors mean, in those colors: a red or orange name with nothing to say why
    // read as an error (review 2, DF10). The same words are each name's tooltip. Set again with
    // each count, so the dots take the theme the names were last colored in.
    PanelChrome::of(this)->setLegend({
        StatusLegendEntry{
            .colour = ui::themedColor(ui::kColorWarning),
            .label = tr("Potential bloatware"),
            .tool_tip = tr("A program name in this color may be bloatware"),
        },
        StatusLegendEntry{
            .colour = ui::themedColor(ui::kColorError),
            .label = tr("Orphaned - program files not found"),
            .tool_tip = tr("A program name in this color has no program files"),
        },
    });
}

void AdvancedUninstallPanel::updateStatusCounts() {
    PanelChrome* chrome = PanelChrome::of(this);
    chrome->setPrimary(countOf(m_filtered_programs.size(), tr("program"), tr("programs")));
    showNameColourLegend();

    qint64 total_size = 0;
    for (const auto& prog : m_filtered_programs) {
        total_size += prog.estimatedSizeKB * kEstimatedSizeBytesPerKb;
    }

    chrome->setSecondary(QStringLiteral("total"),
                         total_size > 0 ? tr("Total: %1").arg(formatSize(total_size)) : QString());
}

}  // namespace sak
