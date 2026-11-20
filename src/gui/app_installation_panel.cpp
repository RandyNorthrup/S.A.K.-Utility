// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file app_installation_panel.cpp
/// @brief Implements the application installation panel UI for software reinstallation

#include "sak/app_installation_panel.h"

#include "sak/app_installation_worker.h"
#include "sak/chocolatey_manager.h"
#include "sak/detachable_log_window.h"
#include "sak/install_summary_dialog.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/migration_report.h"
#include "sak/offline_deployment_worker.h"
#include "sak/package_list_manager.h"
#include "sak/running_operations.h"
#include "sak/style_constants.h"
#include "sak/thread_custody.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QScrollArea>
#include <QSplitter>
#include <QStyle>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

using sak::AppInstallationPanel;
using sak::AppInstallationWorker;
using sak::ChocolateyManager;
using sak::MigrationJob;
using sak::MigrationReport;
using sak::MigrationStatus;

// Results table columns
enum ResultColumn {
    RColCheck = 0,
    RColPackage,
    RColVersion,
    RColPublisher,
    RColCount
};

constexpr int kPackageResultColumnCount = 3;
constexpr int kPublisherResultColumn = 2;

namespace {

void applyCompactQueueButton(QPushButton* button, const QString& style) {
    button->setMinimumHeight(sak::ui::kUiButtonHeightDialog);
    button->setStyleSheet(style);
}

}  // namespace

AppInstallationPanel::AppInstallationPanel(QWidget* parent)
    : QWidget(parent)
    , m_list_manager(std::make_unique<PackageListManager>())
    , m_choco_manager(std::make_shared<ChocolateyManager>())
    , m_worker(std::make_shared<AppInstallationWorker>(m_choco_manager))
    , m_offline_worker(std::make_shared<OfflineDeploymentWorker>()) {
    // Construction breadcrumbs are debug-level; the one info startup line is main's
    // "application ready in N ms".
    sak::logDebug("[AppInstallationPanel] constructing");
    setupUi();
    sak::logDebug("[AppInstallationPanel] setupUi complete");
    // Every mode -- the accessibility audit and the startup smoke included -- runs the same
    // construction a user gets: connections and the bundled Chocolatey initialization.
    setupConnections();
    connectSearchWatchers();
    sak::logDebug("[AppInstallationPanel] setupConnections complete");

    // Initialize Chocolatey on startup
    const QString choco_path = QApplication::applicationDirPath() + "/tools/chocolatey";
    sak::logDebug("[AppInstallationPanel] Initializing Chocolatey from: {}",
                  choco_path.toStdString());
    const bool init_success = m_choco_manager->initialize(choco_path);
    if (!init_success) {
        sak::logWarning("[AppInstallationPanel] Chocolatey initialization failed");
        Q_EMIT logOutput(QString("WARNING: Chocolatey initialization failed"));
        Q_EMIT logOutput("Package installation will not be available.");
    } else {
        sak::logDebug("[AppInstallationPanel] Chocolatey initialized successfully");
        Q_EMIT logOutput("Chocolatey initialized successfully");
        Q_EMIT logOutput("Use the search bar to find packages or select a category.");
    }
    // Closing the app mid-install asks first and cancels through the same handlers as Cancel.
    RunningOperations::add(
        this,
        tr("App installation"),
        [this]() { return m_worker && m_worker->isRunning(); },
        [this]() { onCancelInstall(); });
    RunningOperations::add(
        this,
        tr("Offline package operation"),
        [this]() { return m_offline_worker && m_offline_worker->isRunning(); },
        [this]() { onCancelOfflineOperation(); });
    sak::logDebug("[AppInstallationPanel] constructed");
}

AppInstallationPanel::~AppInstallationPanel() {
    if (m_worker && m_worker->isRunning()) {
        m_worker->cancel();
    }
    if (m_offline_worker && m_offline_worker->isRunning()) {
        m_offline_worker->cancel();
    }
    // Not joined: a queue still installing after its cancel (one choco install in flight finishes
    // first) keeps the worker -- which its task reaches through `this` -- in custody until the
    // task returns, so the worker's own destructor never waits on this (the GUI) thread.
    if (m_worker && m_worker->queueTask().isRunning()) {
        sak::ThreadCustody::retainFuture(
            m_worker->queueTask(),
            m_worker,
            QStringLiteral("App installation queue running at App Installation teardown"));
    }
    // The same for an offline build, install or download still running after its cancel (one
    // choco install or download in flight, each with its own timeout, finishes first).
    if (m_offline_worker && !m_offline_worker->operationFuture().isFinished()) {
        sak::ThreadCustody::retainFuture(
            m_offline_worker->operationFuture(),
            m_offline_worker,
            QStringLiteral("Offline deployment operation running at App Installation teardown"));
    }
    // Not joined: a search still running is cancelled, which stops its choco process, and kept
    // with the run it writes and the manager it uses until it returns.
    retainRunningSearch(m_search_watcher, m_search_run, QStringLiteral("Package search"));
    retainRunningSearch(m_offline_search_watcher,
                        m_offline_search_run,
                        QStringLiteral("Offline package search"));
}

void AppInstallationPanel::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* scroll_area = new QScrollArea(this);
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);

    auto* content_widget = new QWidget(scroll_area);
    auto* main_layout = new QVBoxLayout(content_widget);
    main_layout->setSpacing(sak::ui::kSpacingDefault);
    main_layout->setContentsMargins(sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium);
    // A scroll area needs its content layout before setWidget(). Attach the
    // empty shell before filling it so startup avoids polishing a full tree.
    scroll_area->setWidget(content_widget);
    root_layout->addWidget(scroll_area);

    // === Tab Widget: Online Install | Offline Deploy ===
    m_tabWidget = new QTabWidget(content_widget);
    m_tabWidget->setAccessibleName(tr("Application installation mode tabs"));
    main_layout->addWidget(m_tabWidget, 1);

    // --- Tab 0: Online Install ---
    auto* online_tab = new QWidget(m_tabWidget);
    m_tabWidget->addTab(online_tab, tr("Online Install"));
    auto* online_layout = new QVBoxLayout(online_tab);
    online_layout->setContentsMargins(sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium);
    online_layout->setSpacing(sak::ui::kSpacingDefault);

    setupUi_searchBar(online_layout);

    auto* side_by_side = new QHBoxLayout();
    side_by_side->setSpacing(sak::ui::kSpacingDefault);
    setupUi_packageTable(side_by_side);
    setupUi_queueSection(side_by_side);
    online_layout->addLayout(side_by_side, 1);

    setupUi_offlineTab(m_tabWidget);
}

void AppInstallationPanel::setupUi_searchBar(QVBoxLayout* main_layout) {
    auto* top_row = new QHBoxLayout();

    auto* preset_label = new QLabel(tr("Preset:"), this);
    top_row->addWidget(preset_label);

    m_onlinePresetCombo = new QComboBox(this);
    m_onlinePresetCombo->addItem(tr("-- Select Preset --"));
    for (const auto& name : m_list_manager->presetNames()) {
        m_onlinePresetCombo->addItem(name);
    }
    m_onlinePresetCombo->setAccessibleName(QStringLiteral("Preset Package List"));
    m_onlinePresetCombo->setToolTip(tr("Select a preset package list to populate the queue"));
    top_row->addWidget(m_onlinePresetCombo, 1);

    main_layout->addLayout(top_row);
}

void AppInstallationPanel::setupUi_packageTable(QHBoxLayout* side_by_side) {
    auto* search_group = new QGroupBox(tr("Search Packages"), this);
    auto* search_layout = new QVBoxLayout(search_group);
    // The theme pads a group box (UI standard section 2).
    search_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* search_row = new QHBoxLayout();
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(tr("Search for packages (e.g., chrome, firefox)"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setAccessibleName(QStringLiteral("Package Search"));
    search_row->addWidget(m_searchEdit, 1);

    m_searchButton = new QPushButton(tr("Search"), this);
    m_searchButton->setAccessibleName(QStringLiteral("Search Packages"));
    m_searchButton->setToolTip(QStringLiteral("Search the Chocolatey repository"));
    // One primary button per page, the one that does the page's work (Install All, Build
    // Offline Bundle); search, list edits and Clear All are secondary (review 4, Y12).
    m_searchButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    search_row->addWidget(m_searchButton);
    search_layout->addLayout(search_row);

    m_onlineResultsModel = new QStandardItemModel(0, kPackageResultColumnCount, this);
    m_onlineResultsModel->setHorizontalHeaderLabels(
        {tr("Package"), tr("Version"), tr("Publisher")});

    m_onlineResultsTable = new QTableView(this);
    m_onlineResultsTable->setModel(m_onlineResultsModel);
    sak::configureStandardTable(m_onlineResultsTable, QAbstractItemView::SingleSelection);
    // Every column as wide as what it holds and the user's to resize; the last fills the row and
    // Package takes what is left (UI standard, column sizing).
    sak::fitColumnsToContents(m_onlineResultsTable->horizontalHeader(), 0);
    m_onlineResultsTable->setAccessibleName(QStringLiteral("Package Search Results"));
    m_onlineResultsTable->setToolTip(tr("Select a package and click Add to Queue"));
    // Designed empty/loading overlay (constructed after setModel, per the helper contract).
    m_onlineResultsState = new sak::ui::ViewEmptyState(
        m_onlineResultsTable, tr("No results yet - search for packages to install"));
    search_layout->addWidget(m_onlineResultsTable, 1);

    m_addToQueueButton = new QPushButton(tr("Add Selected to Queue"), this);
    m_addToQueueButton->setEnabled(false);
    m_addToQueueButton->setAccessibleName(QStringLiteral("Add Selected to Queue"));
    m_addToQueueButton->setAccessibleDescription(QStringLiteral("Add to Queue"));
    m_addToQueueButton->setToolTip(QStringLiteral("Add the selected package to the install queue"));
    m_addToQueueButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);

    // Uninstall a package Chocolatey installed, through the same core seam the assistant uses.
    m_uninstall_selected_button = new QPushButton(tr("Uninstall Selected"), this);
    m_uninstall_selected_button->setEnabled(false);
    m_uninstall_selected_button->setAccessibleName(QStringLiteral("Uninstall Selected Package"));
    m_uninstall_selected_button->setToolTip(
        tr("Uninstall the selected package with Chocolatey (it must have been installed by it)"));
    m_uninstall_selected_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    auto* result_buttons = new QHBoxLayout();
    result_buttons->addWidget(m_uninstall_selected_button);
    result_buttons->addStretch();
    result_buttons->addWidget(m_addToQueueButton);
    search_layout->addLayout(result_buttons);

    side_by_side->addWidget(search_group, 1);
}

void AppInstallationPanel::setupUi_queueSection(QHBoxLayout* side_by_side) {
    auto* queue_group = new QGroupBox(tr("Install Queue"), this);
    auto* queue_layout = new QVBoxLayout(queue_group);
    // The theme pads a group box (UI standard section 2).
    queue_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_queueList = new QListWidget(this);
    m_queueList->setAlternatingRowColors(true);
    m_queueList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_queueList->setAccessibleName(QStringLiteral("Install Queue List"));
    m_queueList->setToolTip(QStringLiteral("Packages queued for installation"));
    // Empty-only overlay (no scan): self-managed via the view parent, no stored member.
    new sak::ui::ViewEmptyState(m_queueList, tr("No packages queued - add from search results"));
    queue_layout->addWidget(m_queueList, 1);

    setupUi_queueButtons(queue_layout);
    setupUi_queueProgress(queue_layout);
    side_by_side->addWidget(queue_group, 1);
}

void AppInstallationPanel::setupUi_queueButtons(QVBoxLayout* queue_layout) {
    auto* queue_btn_row = new QHBoxLayout();
    m_removeFromQueueButton = new QPushButton(tr("Remove"), this);
    m_removeFromQueueButton->setEnabled(false);
    m_removeFromQueueButton->setAccessibleName(QStringLiteral("Remove from Queue"));
    m_removeFromQueueButton->setToolTip(QStringLiteral("Remove selected packages from the queue"));
    applyCompactQueueButton(m_removeFromQueueButton, sak::ui::kCompactSecondaryButtonStyle);
    queue_btn_row->addWidget(m_removeFromQueueButton);

    m_clearQueueButton = new QPushButton(tr("Clear All"), this);
    m_clearQueueButton->setEnabled(false);
    m_clearQueueButton->setAccessibleName(QStringLiteral("Clear All"));
    m_clearQueueButton->setAccessibleDescription(QStringLiteral("Clear Queue"));
    m_clearQueueButton->setToolTip(QStringLiteral("Remove all packages from the queue"));
    applyCompactQueueButton(m_clearQueueButton, sak::ui::kCompactSecondaryButtonStyle);
    queue_btn_row->addWidget(m_clearQueueButton);

    m_installButton = new QPushButton(tr("Install All"), this);
    m_installButton->setEnabled(false);
    m_installButton->setAccessibleName(QStringLiteral("Install All Packages"));
    m_installButton->setToolTip(QStringLiteral("Install all queued packages"));
    applyCompactQueueButton(m_installButton, sak::ui::kCompactPrimaryButtonStyle);
    queue_btn_row->addWidget(m_installButton);

    m_cancelButton = new QPushButton(tr("Cancel"), this);
    m_cancelButton->setEnabled(false);
    m_cancelButton->setVisible(false);
    m_cancelButton->setAccessibleName(QStringLiteral("Cancel Installation"));
    m_cancelButton->setToolTip(QStringLiteral("Cancel the current installation process"));
    applyCompactQueueButton(m_cancelButton, sak::ui::kCompactDangerButtonStyle);
    queue_btn_row->addWidget(m_cancelButton);

    queue_btn_row->addStretch();

    m_saveQueueButton = new QPushButton(tr("Save List"), this);
    m_saveQueueButton->setAccessibleName(QStringLiteral("Save List"));
    m_saveQueueButton->setAccessibleDescription(QStringLiteral("Save Install List"));
    m_saveQueueButton->setToolTip(
        tr("Save the current install queue to a JSON file for later use"));
    m_saveQueueButton->setEnabled(false);
    applyCompactQueueButton(m_saveQueueButton, sak::ui::kCompactSecondaryButtonStyle);
    connect(m_saveQueueButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::saveQueueToFile,
            Qt::QueuedConnection);
    queue_btn_row->addWidget(m_saveQueueButton);

    auto* load_queue_btn = new QPushButton(tr("Load List"), this);
    load_queue_btn->setAccessibleName(QStringLiteral("Load List"));
    load_queue_btn->setAccessibleDescription(QStringLiteral("Load Install List"));
    load_queue_btn->setToolTip(tr("Load a previously saved app list into the install queue"));
    applyCompactQueueButton(load_queue_btn, sak::ui::kCompactSecondaryButtonStyle);
    connect(load_queue_btn,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::loadQueueFromFile,
            Qt::QueuedConnection);
    queue_btn_row->addWidget(load_queue_btn);

    queue_layout->addLayout(queue_btn_row);
}

void AppInstallationPanel::setupUi_queueProgress(QVBoxLayout* queue_layout) {
    m_progressLabel = new QLabel(this);
    m_progressLabel->setAccessibleDescription(QStringLiteral("Installation Progress Status"));
    m_progressLabel->setVisible(false);
    queue_layout->addWidget(m_progressLabel);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setAccessibleName(QStringLiteral("Installation Progress"));
    m_progressBar->setVisible(false);
    m_progressBar->setTextVisible(true);
    m_progressBar->setFormat("%v / %m");
    queue_layout->addWidget(m_progressBar);
}

void AppInstallationPanel::setupConnections() {
    setupSearchAndQueueConnections();
    setupWorkerConnections();
    setupOfflineConnections();
}

void AppInstallationPanel::setupSearchAndQueueConnections() {
    // Preset
    connect(m_onlinePresetCombo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &AppInstallationPanel::onOnlinePresetSelected);

    // Search
    connect(m_searchButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onSearch,
            Qt::QueuedConnection);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &AppInstallationPanel::onSearch);

    // Queue management
    connect(m_addToQueueButton, &QPushButton::clicked, this, &AppInstallationPanel::onAddToQueue);
    connect(m_removeFromQueueButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onRemoveFromQueue);
    connect(m_clearQueueButton, &QPushButton::clicked, this, &AppInstallationPanel::onClearQueue);

    // Install
    connect(m_installButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onInstallAll,
            Qt::QueuedConnection);
    connect(m_cancelButton, &QPushButton::clicked, this, &AppInstallationPanel::onCancelInstall);

    // Queue selection
    // Selection-driven enablement reads the single in-flight authority, so a running
    // offline deployment operation keeps these online controls disabled too.
    connect(m_queueList, &QListWidget::itemSelectionChanged, this, [this]() {
        m_removeFromQueueButton->setEnabled(!m_queueList->selectedItems().isEmpty() &&
                                            !packageOperationInFlight());
    });

    // Results selection - enable Add button when a row is selected
    connect(m_onlineResultsTable->selectionModel(),
            &QItemSelectionModel::selectionChanged,
            this,
            [this]() {
                const bool can_act = m_onlineResultsTable->selectionModel()->hasSelection() &&
                                     !packageOperationInFlight();
                m_addToQueueButton->setEnabled(can_act);
                m_uninstall_selected_button->setEnabled(can_act);
            });
    // Queued, as every button here that opens a dialog: a dialog opened inside the press keeps a
    // screen reader on the button (check_dialog_buttons_deferred.py).
    connect(m_uninstall_selected_button,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onUninstallSelected,
            Qt::QueuedConnection);

    // Double-click a search result to add it directly
    connect(m_onlineResultsTable, &QTableView::doubleClicked, this, [this](const QModelIndex&) {
        onAddToQueue();
    });
}

void AppInstallationPanel::setupWorkerConnections() {
    setupWorkerLifecycleConnections();
    setupWorkerJobConnections();
}

void AppInstallationPanel::setupWorkerLifecycleConnections() {
    connect(m_worker.get(), &AppInstallationWorker::migrationStarted, this, [this](int total_jobs) {
        m_progressBar->setRange(0, total_jobs);
        m_progressBar->setValue(0);
        m_progressBar->setVisible(true);
        m_progressLabel->setText(tr("Installing 0 of %1...").arg(total_jobs));
        m_progressLabel->setVisible(true);
        Q_EMIT progressUpdated(0, total_jobs);
        Q_EMIT statusMessage("App Installation: Installing packages...", 0);
        Q_EMIT logOutput(QString("Installation started: %1")
                             .arg(sak::countOf(total_jobs,
                                               QStringLiteral("package"),
                                               QStringLiteral("packages"))));
    });

    connect(m_worker.get(),
            &AppInstallationWorker::migrationCompleted,
            this,
            [this](const AppInstallationWorker::Stats& stats) {
                sak::logInfo(
                    "[AppInstallationPanel] Installation complete: {} succeeded, "
                    "{} failed, {} skipped",
                    stats.success,
                    stats.failed,
                    stats.skipped);
                Q_EMIT logOutput(QString("Installation complete: %1 succeeded, %2 failed, %3 "
                                         "skipped")
                                     .arg(stats.success)
                                     .arg(stats.failed)
                                     .arg(stats.skipped));
                // Nothing installed or failed: every entry was skipped, or the run was cancelled
                // before its first package. The bar was left busy, or full from the cancelled
                // entries; it goes as when idle (fix batch 5, F).
                if (stats.success + stats.failed == 0) {
                    Q_EMIT progressReset();
                }
                Q_EMIT statusMessage(QString("App Installation: %1 succeeded, %2 failed")
                                         .arg(stats.success)
                                         .arg(stats.failed),
                                     sak::kTimerStatusDefaultMs);

                Q_EMIT statusMessage(tr("Installation complete"), sak::kTimerStatusDefaultMs);
                m_progressBar->setVisible(false);
                m_progressLabel->setVisible(false);
                // Releases the online claim and refreshes BOTH control groups from the
                // single in-flight authority (so the offline group comes back too).
                setInstallInProgressUi(false);

                // Show summary modal with per-package results
                auto jobs = m_worker->getJobs();
                sak::InstallSummaryDialog dialog(stats, jobs, this);
                dialog.exec();
            });
}

void AppInstallationPanel::setupWorkerJobConnections() {
    connect(m_worker.get(),
            &AppInstallationWorker::jobProgress,
            this,
            [this](int, const QString& message) {
                Q_EMIT logOutput(message);
                Q_EMIT statusMessage(message, 0);
            });

    connect(
        m_worker.get(),
        &AppInstallationWorker::jobStatusChanged,
        this,
        [this](int, const MigrationJob& job) {
            switch (job.status) {
            case MigrationStatus::Installing:
                Q_EMIT statusMessage(tr("Installing %1...").arg(job.packageId), 0);
                break;
            case MigrationStatus::Success:
                Q_EMIT logOutput(QString("%1 installed successfully").arg(job.packageId));
                break;
            case MigrationStatus::Failed:
                Q_EMIT logOutput(QString("[ ] %1 failed: %2").arg(job.packageId, job.errorMessage));
                break;
            default:
                break;
            }

            auto stats = m_worker->getStats();
            const int completed = stats.success + stats.failed + stats.skipped + stats.cancelled;
            m_progressBar->setValue(completed);
            m_progressLabel->setText(tr("Installing %1 of %2...").arg(completed).arg(stats.total));
            Q_EMIT progressUpdated(completed, stats.total);
        });
}

// ============================================================================
// Offline Deployment Tab
// ============================================================================

void AppInstallationPanel::setupOfflinePresetRow(QVBoxLayout* offline_layout) {
    auto* preset_row = new QHBoxLayout();
    auto* preset_label = new QLabel(tr("Preset:"), this);
    preset_row->addWidget(preset_label);

    m_presetCombo = new QComboBox(this);
    m_presetCombo->addItem(tr("-- Select Preset --"));
    for (const auto& name : m_list_manager->presetNames()) {
        m_presetCombo->addItem(name);
    }
    m_presetCombo->setAccessibleName(QStringLiteral("Preset Package List"));
    m_presetCombo->setToolTip(tr("Select a preset package list to populate"));
    preset_row->addWidget(m_presetCombo, 1);
    offline_layout->addLayout(preset_row);
}

void AppInstallationPanel::setupOfflineSearchGroup(QHBoxLayout* side_by_side) {
    auto* search_group = new QGroupBox(tr("Search Packages"), this);
    auto* search_layout = new QVBoxLayout(search_group);
    // The theme pads a group box (UI standard section 2).
    search_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* search_row = new QHBoxLayout();
    m_offlinePackageEdit = new QLineEdit(this);
    m_offlinePackageEdit->setPlaceholderText(tr("Search for packages (e.g., chrome, firefox)"));
    m_offlinePackageEdit->setClearButtonEnabled(true);
    m_offlinePackageEdit->setAccessibleName(QStringLiteral("Package Search Input"));
    search_row->addWidget(m_offlinePackageEdit, 1);

    m_offlineSearchButton = new QPushButton(tr("Search"), this);
    m_offlineSearchButton->setAccessibleName(QStringLiteral("Search Packages"));
    m_offlineSearchButton->setToolTip(tr("Search the Chocolatey repository for matching packages"));
    m_offlineSearchButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    search_row->addWidget(m_offlineSearchButton);
    search_layout->addLayout(search_row);

    m_offlineResultsModel = new QStandardItemModel(0, kPackageResultColumnCount, this);
    m_offlineResultsModel->setHorizontalHeaderLabels(
        {tr("Package"), tr("Version"), tr("Publisher")});

    m_offlineResultsTable = new QTableView(this);
    m_offlineResultsTable->setModel(m_offlineResultsModel);
    sak::configureStandardTable(m_offlineResultsTable, QAbstractItemView::SingleSelection);
    // Every column as wide as what it holds and the user's to resize; the last fills the row and
    // Package takes what is left (UI standard, column sizing).
    sak::fitColumnsToContents(m_offlineResultsTable->horizontalHeader(), 0);
    m_offlineResultsTable->setAccessibleName(QStringLiteral("Package Search Results"));
    m_offlineResultsTable->setToolTip(tr("Select a package from the search results and click Add"));
    // Designed empty/loading overlay (constructed after setModel, per the helper contract).
    m_offlineResultsState = new sak::ui::ViewEmptyState(
        m_offlineResultsTable, tr("No results yet - search for packages to bundle"));
    search_layout->addWidget(m_offlineResultsTable, 1);

    m_offlineAddButton = new QPushButton(tr("Add Selected"), this);
    m_offlineAddButton->setAccessibleName(QStringLiteral("Add Selected"));
    m_offlineAddButton->setAccessibleDescription(QStringLiteral("Add Package to List"));
    m_offlineAddButton->setToolTip(
        tr("Add the selected search result to the offline deployment list"));
    m_offlineAddButton->setEnabled(false);
    m_offlineAddButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    search_layout->addWidget(m_offlineAddButton);

    side_by_side->addWidget(search_group, 1);
}

void AppInstallationPanel::setupOfflineDeployListGroup(QHBoxLayout* side_by_side) {
    auto* list_group = new QGroupBox(tr("Packages to Deploy"), this);
    auto* list_layout = new QVBoxLayout(list_group);
    // The theme pads a group box (UI standard section 2).
    list_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_offlineListWidget = new QListWidget(this);
    m_offlineListWidget->setAlternatingRowColors(true);
    m_offlineListWidget->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_offlineListWidget->setAccessibleName(QStringLiteral("Offline Package List"));
    m_offlineListWidget->setToolTip(tr("Packages that will be included in the deployment bundle"));
    // Empty-only overlay (no scan): self-managed via the view parent, no stored member.
    new sak::ui::ViewEmptyState(m_offlineListWidget,
                                tr("No packages selected - add packages to deploy"));
    list_layout->addWidget(m_offlineListWidget, 1);

    auto* list_btn_row = new QHBoxLayout();
    m_offlineRemoveButton = new QPushButton(tr("Remove"), this);
    m_offlineRemoveButton->setEnabled(false);
    m_offlineRemoveButton->setAccessibleName(QStringLiteral("Remove from List"));
    m_offlineRemoveButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    list_btn_row->addWidget(m_offlineRemoveButton);

    m_offlineClearButton = new QPushButton(tr("Clear All"), this);
    m_offlineClearButton->setEnabled(false);
    m_offlineClearButton->setAccessibleName(QStringLiteral("Clear All"));
    m_offlineClearButton->setAccessibleDescription(QStringLiteral("Clear Offline List"));
    m_offlineClearButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    list_btn_row->addWidget(m_offlineClearButton);
    list_btn_row->addStretch();

    m_saveOfflineListButton = new QPushButton(tr("Save List"), this);
    m_saveOfflineListButton->setAccessibleName(QStringLiteral("Save List"));
    m_saveOfflineListButton->setAccessibleDescription(QStringLiteral("Save Offline List"));
    m_saveOfflineListButton->setToolTip(tr("Save the offline package list to a JSON file"));
    m_saveOfflineListButton->setEnabled(false);
    m_saveOfflineListButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    list_btn_row->addWidget(m_saveOfflineListButton);

    m_loadOfflineListButton = new QPushButton(tr("Load List"), this);
    m_loadOfflineListButton->setAccessibleName(QStringLiteral("Load List"));
    m_loadOfflineListButton->setAccessibleDescription(QStringLiteral("Load Offline List"));
    m_loadOfflineListButton->setToolTip(tr("Load a package list from a JSON file"));
    m_loadOfflineListButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    list_btn_row->addWidget(m_loadOfflineListButton);

    list_layout->addLayout(list_btn_row);
    side_by_side->addWidget(list_group, 1);
}

void AppInstallationPanel::setupPayloadModeControls(QVBoxLayout* actions_layout) {
    // Payload type selector + air-gap switch. (Provisional labels -- the final
    // user-facing naming is being workshopped; see docs Batch 14 B14-14.)
    auto* payload_row = new QHBoxLayout();
    payload_row->addWidget(new QLabel(tr("Payload type:"), this));
    m_payloadModeCombo = new QComboBox(this);
    m_payloadModeCombo->addItem(tr("Full Bundle (installers packed in)"),
                                static_cast<int>(sak::PayloadMode::Bundle));
    m_payloadModeCombo->addItem(tr("Thin Bundle (names only; downloaded at install)"),
                                static_cast<int>(sak::PayloadMode::List));
    m_payloadModeCombo->setToolTip(
        tr("Full Bundle: download and pack every installer now (bundle once, deploy many; "
           "minimal bandwidth at deploy).\nThin Bundle: record only package names/versions; the "
           "target fetches each installer at install time."));
    m_payloadModeCombo->setAccessibleName(tr("Deployment payload type"));
    payload_row->addWidget(m_payloadModeCombo, 1);

    m_airGapCheck = new QCheckBox(tr("Air-gap install (packed only)"), this);
    m_airGapCheck->setAccessibleName(tr("Air-gap install (packed only)"));
    m_airGapCheck->setToolTip(
        tr("When installing on a disconnected machine, install only fully-packed packages and "
           "skip any that would still need to download."));
    payload_row->addWidget(m_airGapCheck);
    actions_layout->addLayout(payload_row);
}

void AppInstallationPanel::setupOfflineActionsGroup(QVBoxLayout* offline_layout) {
    auto* actions_group = new QGroupBox(tr("Deployment Actions"), this);
    auto* actions_layout = new QVBoxLayout(actions_group);
    // The theme pads a group box (UI standard section 2).
    actions_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    setupPayloadModeControls(actions_layout);

    auto* action_btn_row = new QHBoxLayout();

    m_buildBundleButton = new QPushButton(tr("Build Offline Bundle"), this);
    m_buildBundleButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    m_buildBundleButton->setEnabled(false);
    m_buildBundleButton->setAccessibleName(QStringLiteral("Build Offline Bundle"));
    m_buildBundleButton->setToolTip(
        tr("Download and internalize all listed packages into a portable bundle"));
    action_btn_row->addWidget(m_buildBundleButton);

    m_directDownloadButton = new QPushButton(tr("Direct Download"), this);
    m_directDownloadButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    m_directDownloadButton->setEnabled(false);
    m_directDownloadButton->setAccessibleName(QStringLiteral("Direct Download"));
    m_directDownloadButton->setToolTip(
        tr("Download the raw installer binaries (.exe/.msi) for each package - for manual "
           "install, not a deployable offline bundle"));
    action_btn_row->addWidget(m_directDownloadButton);

    m_installFromBundleButton = new QPushButton(tr("Install from Bundle"), this);
    m_installFromBundleButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    m_installFromBundleButton->setAccessibleName(QStringLiteral("Install from Bundle"));
    m_installFromBundleButton->setToolTip(
        tr("Install packages from a previously built offline bundle"));
    action_btn_row->addWidget(m_installFromBundleButton);

    actions_layout->addLayout(action_btn_row);

    m_offlineProgressLabel = new QLabel(this);
    m_offlineProgressLabel->setVisible(false);
    actions_layout->addWidget(m_offlineProgressLabel);

    m_offlineProgressBar = new QProgressBar(this);
    m_offlineProgressBar->setVisible(false);
    m_offlineProgressBar->setTextVisible(true);
    m_offlineProgressBar->setFormat(QStringLiteral("%v / %m"));
    actions_layout->addWidget(m_offlineProgressBar);

    m_offlineStatusLabel = new QLabel(this);
    m_offlineStatusLabel->setVisible(false);
    m_offlineStatusLabel->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    // Since round 3 a failure names its package and why, which can be a download URL with no space
    // to break at. Unwrapped, at its own width, it made Offline Deploy about 2200 px wide and put
    // its buttons off screen (review 3, RG1). It wraps in the width the page has, and the whole
    // text is its tooltip.
    m_offlineStatusLabel->setWordWrap(true);
    m_offlineStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    actions_layout->addWidget(m_offlineStatusLabel);

    m_cancelOfflineButton = new QPushButton(tr("Cancel"), this);
    m_cancelOfflineButton->setStyleSheet(sak::ui::kDangerButtonStyle);
    m_cancelOfflineButton->setVisible(false);
    m_cancelOfflineButton->setAccessibleName(QStringLiteral("Cancel Offline Operation"));
    actions_layout->addWidget(m_cancelOfflineButton);

    offline_layout->addWidget(actions_group);
}

void AppInstallationPanel::setupUi_offlineTab(QTabWidget* tabs) {
    auto* offline_tab = new QWidget(tabs);
    tabs->addTab(offline_tab, tr("Offline Deploy"));
    auto* offline_layout = new QVBoxLayout(offline_tab);
    offline_layout->setContentsMargins(sak::ui::kMarginMedium,
                                       sak::ui::kMarginMedium,
                                       sak::ui::kMarginMedium,
                                       sak::ui::kMarginMedium);
    offline_layout->setSpacing(sak::ui::kSpacingDefault);

    setupOfflinePresetRow(offline_layout);

    auto* side_by_side = new QHBoxLayout();
    side_by_side->setSpacing(sak::ui::kSpacingDefault);
    setupOfflineSearchGroup(side_by_side);
    setupOfflineDeployListGroup(side_by_side);
    offline_layout->addLayout(side_by_side, 1);
    setupOfflineActionsGroup(offline_layout);
}

// ============================================================================
// Offline Deployment Connections
// ============================================================================

void AppInstallationPanel::setupOfflineConnections() {
    setupOfflineInputConnections();
    setupOfflineWorkerConnections();
}

void AppInstallationPanel::setupOfflineListConnections() {
    connect(m_offlineRemoveButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onRemoveFromOfflineList);
    connect(m_offlineClearButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onClearOfflineList);
    connect(m_saveOfflineListButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onSaveOfflineList,
            Qt::QueuedConnection);
    connect(m_loadOfflineListButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onLoadOfflineList,
            Qt::QueuedConnection);

    // Same single in-flight authority as the online side (see setupQueueConnections).
    connect(m_offlineListWidget, &QListWidget::itemSelectionChanged, this, [this]() {
        m_offlineRemoveButton->setEnabled(!m_offlineListWidget->selectedItems().isEmpty() &&
                                          !packageOperationInFlight());
    });
}

void AppInstallationPanel::setupOfflineInputConnections() {
    setupOfflineListConnections();

    connect(m_presetCombo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &AppInstallationPanel::onPresetSelected);

    connect(
        m_offlineAddButton, &QPushButton::clicked, this, &AppInstallationPanel::onAddToOfflineList);

    // Search button and Enter trigger offline search
    connect(m_offlineSearchButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onOfflineSearch,
            Qt::QueuedConnection);
    connect(m_offlinePackageEdit,
            &QLineEdit::returnPressed,
            this,
            &AppInstallationPanel::onOfflineSearch);

    // Double-click a search result to add it directly
    connect(m_offlineResultsTable, &QTableView::doubleClicked, this, [this](const QModelIndex&) {
        onAddToOfflineList();
    });

    // Enable/disable Add button based on selection
    connect(m_offlineResultsTable->selectionModel(),
            &QItemSelectionModel::selectionChanged,
            this,
            [this]() {
                m_offlineAddButton->setEnabled(
                    m_offlineResultsTable->selectionModel()->hasSelection());
            });

    connect(m_buildBundleButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onBuildBundle,
            Qt::QueuedConnection);
    connect(m_directDownloadButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onDirectDownload,
            Qt::QueuedConnection);
    connect(m_installFromBundleButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onInstallFromBundle,
            Qt::QueuedConnection);
    connect(m_cancelOfflineButton,
            &QPushButton::clicked,
            this,
            &AppInstallationPanel::onCancelOfflineOperation);
}

void AppInstallationPanel::setupOfflineWorkerConnections() {
    setupOfflineWorkerProgressConnections();
    setupOfflineWorkerCompletionConnections();
}

void AppInstallationPanel::setupOfflineWorkerProgressConnections() {
    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::operationStarted,
            this,
            [this](int total) {
                m_offline_total = total;
                m_offline_failures.clear();
                m_offlineProgressBar->setRange(0, total);
                m_offlineProgressBar->setValue(0);
                m_offlineProgressBar->setVisible(true);
                m_offlineProgressLabel->setText(tr("Processing 0 of %1...").arg(total));
                m_offlineProgressLabel->setVisible(true);
                m_cancelOfflineButton->setVisible(true);
                Q_EMIT progressUpdated(0, total);
            });

    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::batchProgress,
            this,
            [this](int completed, int total, const QString& current) {
                m_offlineProgressBar->setValue(completed);
                m_offlineProgressLabel->setText(
                    tr("Processing %1 of %2: %3").arg(completed).arg(total).arg(current));
                Q_EMIT progressUpdated(completed, total);
            });

    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::packageProgress,
            this,
            [this](const QString& pkg_id, bool success, const QString& msg) {
                const QString log_line = success ? QString("[OK] %1: %2").arg(pkg_id, msg)
                                                 : QString("[FAIL] %1: %2").arg(pkg_id, msg);
                Q_EMIT logOutput(log_line);
                if (!success) {
                    m_offline_failures.append(tr("%1 (%2)").arg(
                        pkg_id,
                        msg.trimmed().isEmpty() ? tr("no reason was given") : msg.trimmed()));
                }
            });

    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::logMessage,
            this,
            [this](const QString& msg) { Q_EMIT logOutput(msg); });
}

QString AppInstallationPanel::offlineStatusBarText(const QString& summary) const {
    // The counts, under the action's name. What failed, and why, is in the warning box a run with
    // a failure opens: named here too, the line ran past the status bar's first permanent widget
    // and was cut (fix batch 5, E).
    return tr("%1: %2").arg(offlineActionTitle(), summary);
}

QString AppInstallationPanel::offlineErrorStatus(const QString& action, const QString& error) {
    return tr("%1: %2").arg(action, OfflineDeploymentWorker::errorShortForm(error));
}

QString AppInstallationPanel::offlineActionTitle() const {
    return m_offline_action.isEmpty() ? tr("Offline Deploy") : m_offline_action;
}

void AppInstallationPanel::onOfflineOperationCompleted(const BatchStats& stats) {
    m_offlineProgressBar->setVisible(false);
    m_offlineProgressLabel->setVisible(false);
    m_cancelOfflineButton->setVisible(false);

    // Surface skipped/cancelled/pending too: an air-gap run can skip every requires-network
    // package, which "%1 succeeded, %2 failed" alone would misreport as a clean completion (e.g.
    // "0 succeeded, 0 failed"). Fail closed on the wording -- only call it "Complete" when
    // nothing was left undone.
    const int unfinished = stats.skipped + stats.cancelled + stats.pending + stats.failed;
    QString summary = tr("%1 succeeded, %2 failed").arg(stats.completed).arg(stats.failed);
    if (stats.skipped > 0) {
        summary += tr(", %1 skipped").arg(stats.skipped);
    }
    if (stats.cancelled > 0) {
        summary += tr(", %1 cancelled").arg(stats.cancelled);
    }
    if (stats.pending > 0) {
        summary += tr(", %1 not attempted").arg(stats.pending);
    }
    const QString headline = unfinished > 0 ? tr("Incomplete: %1") : tr("Complete: %1");
    QString status = headline.arg(summary);
    if (!m_offline_failures.isEmpty()) {
        status += tr("\nFailed: %1").arg(m_offline_failures.join(QStringLiteral("; ")));
    }
    m_offlineStatusLabel->setText(status);
    m_offlineStatusLabel->setToolTip(status);
    m_offlineStatusLabel->setVisible(true);

    setOfflineInProgressUi(false);
    // The status-bar bar follows successes, so a run with a failure ended short of full and
    // stayed on screen at 80%.
    Q_EMIT progressUpdated(std::max(m_offline_total, 1), std::max(m_offline_total, 1));

    Q_EMIT statusMessage(offlineStatusBarText(summary), sak::kTimerStatusDefaultMs);
    // The status label sits below the buttons, out of view at 1280x860, and the status bar's
    // message times out: a failure is said in a warning box, as Partition Manager does when an
    // apply fails (fix batch 4, A).
    if (stats.failed > 0) {
        sak::showWarningLogged(this, offlineActionTitle(), status);
    }
}

// Fix batch 4 (A): a Build Offline Bundle refused for want of space said so in the log and in a
// "Failed:" line below the buttons, out of view at 1280x860, while the status bar read "Ready".
// A refused or failed action is reported the way Partition Manager and the network panel report
// one: a warning box titled with the action (showWarningLogged), and here the status bar too. A
// run the person cancelled is not a failure, so it gets no box.
void AppInstallationPanel::onOfflineOperationError(const QString& error) {
    Q_EMIT logOutput(QString("ERROR: %1").arg(error));
    // operationError is terminal (no operationCompleted follows). Mirror the completion teardown
    // so an error after operationStarted does not strand the progress bar, its label, and the
    // Cancel button; the status label keeps the reason after the box is closed.
    m_offlineProgressBar->setVisible(false);
    m_offlineProgressLabel->setVisible(false);
    m_cancelOfflineButton->setVisible(false);
    m_offlineStatusLabel->setText(tr("Failed: %1").arg(error));
    m_offlineStatusLabel->setToolTip(error);
    m_offlineStatusLabel->setVisible(true);
    setOfflineInProgressUi(false);
    // Nothing ran to its end, so the status bar's bar goes at once, as when idle. Ended at its
    // maximum, a refusal read 100%: the worker reports a run started before it checks the work
    // space (fix batch 5, F).
    Q_EMIT progressReset();

    // The status bar says the refusal's short form, which fits at 1024 px; the box says it whole.
    // The message's time starts when the box closes (MainWindow::updateStatus, fix batch 5, E).
    const QString title = offlineActionTitle();
    Q_EMIT statusMessage(offlineErrorStatus(title, error), sak::kTimerStatusDefaultMs);
    if (m_offline_cancel_requested) {
        sak::logInfo("[AppInstallationPanel] {} cancelled: {}",
                     title.toStdString(),
                     error.toStdString());
        return;
    }
    sak::showWarningLogged(this, title, error);
}

void AppInstallationPanel::setupOfflineWorkerCompletionConnections() {
    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::operationCompleted,
            this,
            &AppInstallationPanel::onOfflineOperationCompleted);
    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::operationError,
            this,
            &AppInstallationPanel::onOfflineOperationError);

    connect(m_offline_worker.get(),
            &OfflineDeploymentWorker::manifestWritten,
            this,
            [this](const QString& path) {
                Q_EMIT logOutput(QString("Manifest written: %1").arg(path));
            });
}
