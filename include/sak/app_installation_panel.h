// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/chocolatey_uninstall_worker.h"
#include "sak/worker_base.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardItemModel>
#include <QTableView>
#include <QTabWidget>
#include <QWidget>

#include <atomic>
#include <memory>

class QVBoxLayout;
class AppInstallationPanelTests;

namespace sak {

namespace ui {
class ViewEmptyState;
}  // namespace ui

class ChocolateyManager;
class AppInstallationWorker;
class MigrationReport;
class LogToggleSwitch;
class OfflineDeploymentWorker;
class PackageListManager;
struct BatchStats;

/**
 * @brief App Installation Panel (formerly App Migration)
 *
 * Provides a Chocolatey package manager UI for searching, browsing,
 * and installing software packages from the bundled Chocolatey repository.
 *
 * Features:
 * - Search Chocolatey package repository
 * - Category-based browsing
 * - Add packages to install queue
 * - Sequential installation with progress tracking
 * - Offline deployment: build internalized package bundles
 * - Install from local offline bundles
 * - Curated preset package lists
 * - Real-time log output
 *
 * The panel uses a tab layout:
 *   Tab 0 - Online Install (search, queue, install via Chocolatey)
 *   Tab 1 - Offline Deploy (build bundles, install from bundles, presets)
 *
 * Thread-Safety: UI updates occur on main thread.
 * Search and install operations run on background threads.
 */
class AppInstallationPanel : public QWidget {
    Q_OBJECT
    friend class ::AppInstallationPanelTests;

public:
    /**
     * @brief Package entry for queue display
     */
    struct QueueEntry {
        QString package_id;
        QString version;
        QString publisher;
    };

    explicit AppInstallationPanel(QWidget* parent = nullptr);
    ~AppInstallationPanel() override;

    // Disable copy and move
    AppInstallationPanel(const AppInstallationPanel&) = delete;
    AppInstallationPanel& operator=(const AppInstallationPanel&) = delete;
    AppInstallationPanel(AppInstallationPanel&&) = delete;
    AppInstallationPanel& operator=(AppInstallationPanel&&) = delete;

    /** @brief Access the log toggle switch for MainWindow connection */

    /// @brief What the status bar says when an offline run started by @p action is refused or
    ///        fails with @p error: "Build Offline Bundle: not enough free space on V:". The box
    ///        says @p error whole (OfflineDeploymentWorker::errorShortForm).
    [[nodiscard]] static QString offlineErrorStatus(const QString& action, const QString& error);

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdated(int current, int maximum);
    /// The operation ended without running to its end (refused, failed or cancelled): the
    /// status bar hides its progress bar at once, as when idle (MainWindow::resetProgress).
    void progressReset();
    void logOutput(const QString& message);

private Q_SLOTS:
    /** @brief Execute a Chocolatey package search with the current query */
    void onSearch();
    /** @brief Add the selected search result to the install queue */
    void onAddToQueue();
    /// Uninstall the package selected in the search results (ChocolateyUninstallWorker).
    void onUninstallSelected();
    /** @brief Remove the selected entry from the install queue */
    void onRemoveFromQueue();
    /** @brief Clear all entries from the install queue */
    void onClearQueue();
    /** @brief Begin sequential installation of all queued packages */
    void onInstallAll();
    /** @brief Abort the running installation sequence */
    void onCancelInstall();
    /** @brief Load a preset package list into the online install queue */
    void onOnlinePresetSelected(int index);

    // ------ Offline Deployment Slots ------

    /** @brief Load a preset package list into the offline deploy list */
    void onPresetSelected(int index);
    /** @brief Search Chocolatey packages for the offline deploy list */
    void onOfflineSearch();
    /** @brief Add selected search result to the offline deploy list */
    void onAddToOfflineList();
    /** @brief Remove selected packages from the offline deploy list */
    void onRemoveFromOfflineList();
    /** @brief Clear all entries from the offline deploy list */
    void onClearOfflineList();
    /** @brief Build an internalized deployment bundle from current list */
    void onBuildBundle();
    /** @brief Install packages from a local deployment bundle */
    void onInstallFromBundle();
    /** @brief Direct-download .nupkg files without internalization */
    void onDirectDownload();
    /** @brief Cancel the running offline deployment operation */
    void onCancelOfflineOperation();
    /** @brief Save current offline list to a JSON file */
    void onSaveOfflineList();
    /** @brief Load an offline list from a JSON file */
    void onLoadOfflineList();

private:
    /** @brief Build the panel layout and child widgets */
    void setupUi();
    /** @brief Build the search bar section */
    void setupUi_searchBar(QVBoxLayout* layout);
    /** @brief Build the package results table panel */
    void setupUi_packageTable(QHBoxLayout* side_by_side);
    /** @brief Build the install queue section panel */
    void setupUi_queueSection(QHBoxLayout* side_by_side);
    /** @brief Build the online install queue button row */
    void setupUi_queueButtons(QVBoxLayout* queue_layout);
    /** @brief Build the online install progress widgets */
    void setupUi_queueProgress(QVBoxLayout* queue_layout);
    /** @brief Build the bottom bar with log toggle */
    void setupUi_bottomBar(QVBoxLayout* layout);
    /** @brief Build the offline deployment tab content */
    void setupUi_offlineTab(QTabWidget* tabs);
    /** @brief Wire signals/slots between widgets and backend */
    void setupConnections();
    /** @brief Connect search, category, queue, and install button signals */
    void setupSearchAndQueueConnections();
    /** @brief Connect worker progress and completion signals */
    void setupWorkerConnections();
    void setupWorkerLifecycleConnections();
    void setupWorkerJobConnections();
    /** @brief Connect offline deployment signals */
    void setupOfflineConnections();
    void setupOfflineInputConnections();
    void setupOfflineListConnections();
    void setupOfflineActionConnections();
    void setupOfflineWorkerConnections();
    void setupOfflineWorkerProgressConnections();
    void setupOfflineWorkerCompletionConnections();
    [[nodiscard]] QString offlineStatusBarText(const QString& summary) const;
    /** @brief End an offline run: status label, status bar, and a warning box if any failed. */
    void onOfflineOperationCompleted(const BatchStats& stats);
    /** @brief End an offline run that was refused or failed as a whole: say why in view. */
    void onOfflineOperationError(const QString& error);
    /** @brief The action the offline run was started by, for the title of what it reports. */
    [[nodiscard]] QString offlineActionTitle() const;
    /** @brief The offline list's packages as (id, version) pairs. */
    [[nodiscard]] QVector<QPair<QString, QString>> offlineListPackages() const;
    /** @brief Claim the offline path for a run started by @p action_button. */
    void beginOfflineRun(const QPushButton* action_button);
    /** @brief Build Offline Bundle once its output folder is chosen. */
    void startBuildBundle(const QString& output_dir);
    /** @brief Direct Download once its output folder is chosen. */
    void startDirectDownload(const QString& output_dir);
    /** @brief Install from Bundle once its manifest is chosen, checked and confirmed. */
    void startInstallFromBundle(const QString& manifest_path, const QString& packages_dir);
    void setupOfflinePresetRow(QVBoxLayout* offline_layout);
    void setupOfflineSearchGroup(QHBoxLayout* side_by_side);
    void setupOfflineDeployListGroup(QHBoxLayout* side_by_side);
    void setupOfflineActionsGroup(QVBoxLayout* offline_layout);
    void setupPayloadModeControls(QVBoxLayout* actions_layout);
    /** @brief Handle NuGet search completion on the main thread */
    void onOfflineSearchCompleted(bool success,
                                  const QString& output,
                                  const QString& error_message);
    /** @brief Parse Chocolatey search output into the results model */
    void updateResultsFromSearch(const QString& output);
    /** @brief Handle search completion on the main thread */
    void onSearchCompleted(bool success, const QString& output, const QString& error_message);
    /** @brief Refresh the queue list widget from m_installQueue */
    void updateQueueDisplay();
    /** @brief Enable or disable interactive controls during install */
    void enableControls(bool enabled);
    /** @brief Persist the current install queue to a JSON file */
    void saveQueueToFile();
    /** @brief Load a previously saved install queue from disk */
    void loadQueueFromFile();
    bool parseQueueFile(const QString& file_path, QJsonArray& out_array);
    void importQueueEntries(const QJsonArray& arr, int& added, int& skipped);
    QIcon publisherIcon(const QString& package_id) const;
    static QString lookupPublisher(const QString& package_id);
    std::shared_ptr<MigrationReport> buildInstallMigrationReport() const;
    void setInstallInProgressUi(bool running);

    /** @brief Refresh the offline deploy list widget from m_offlineList */
    void updateOfflineListDisplay();
    /** @brief Enable/disable offline deployment controls during operations */
    void enableOfflineControls(bool enabled);
    /** @brief Claim/release the offline path and refresh both control groups. */
    void setOfflineInProgressUi(bool running);
    /**
     * @brief The ONE authority on whether package work is in flight.
     *
     * The online install queue and the offline deployment path both mutate machine
     * locations through Chocolatey, so they are mutually exclusive. Every entry point and
     * both control groups gate on this single predicate; separate per-path flags could
     * disagree and let an offline bundle install start on top of a running online install.
     */
    [[nodiscard]] bool packageOperationInFlight() const;
    /** @brief Run ChocolateyUninstallWorker for @p package_id (confirmed by the caller). */
    void startPackageUninstall(const QString& package_id);
    /** @brief An uninstall ended: give the controls back. */
    void finishPackageUninstall();
    /** @brief Enable both control groups iff no package operation is in flight. */
    void refreshPackageOperationControls();

    // Publisher icon cache
    static QHash<QString, QString> s_publisherMap;

    // Search section
    QLineEdit* m_searchEdit{nullptr};
    QComboBox* m_onlinePresetCombo{nullptr};
    QPushButton* m_searchButton{nullptr};

    // Results table
    QTableView* m_onlineResultsTable{nullptr};
    QStandardItemModel* m_onlineResultsModel{nullptr};
    ui::ViewEmptyState* m_onlineResultsState{nullptr};  ///< empty/loading overlay

    // Queue section
    QListWidget* m_queueList{nullptr};
    QPushButton* m_addToQueueButton{nullptr};
    QPushButton* m_uninstall_selected_button{nullptr};
    QPushButton* m_removeFromQueueButton{nullptr};
    QPushButton* m_clearQueueButton{nullptr};

    // Install section
    QPushButton* m_installButton{nullptr};
    QPushButton* m_cancelButton{nullptr};
    QProgressBar* m_progressBar{nullptr};
    QLabel* m_progressLabel{nullptr};

    // Bottom bar
    QPushButton* m_saveQueueButton{nullptr};

    // Tab widget
    QTabWidget* m_tabWidget{nullptr};

    // Offline deployment UI
    QComboBox* m_presetCombo{nullptr};
    QListWidget* m_offlineListWidget{nullptr};
    QLineEdit* m_offlinePackageEdit{nullptr};
    QPushButton* m_offlineSearchButton{nullptr};
    QTableView* m_offlineResultsTable{nullptr};
    QStandardItemModel* m_offlineResultsModel{nullptr};
    ui::ViewEmptyState* m_offlineResultsState{nullptr};  ///< empty/loading overlay
    QPushButton* m_offlineAddButton{nullptr};
    QPushButton* m_offlineRemoveButton{nullptr};
    QPushButton* m_offlineClearButton{nullptr};
    QComboBox* m_payloadModeCombo{nullptr};  ///< self-contained Bundle vs metadata List
    QCheckBox* m_airGapCheck{nullptr};       ///< install: air-gap (packed-only) switch
    QPushButton* m_buildBundleButton{nullptr};
    QPushButton* m_installFromBundleButton{nullptr};
    QPushButton* m_directDownloadButton{nullptr};
    QPushButton* m_cancelOfflineButton{nullptr};
    QPushButton* m_saveOfflineListButton{nullptr};
    QPushButton* m_loadOfflineListButton{nullptr};
    QProgressBar* m_offlineProgressBar{nullptr};
    QLabel* m_offlineProgressLabel{nullptr};
    QLabel* m_offlineStatusLabel{nullptr};

    // Data
    QVector<QueueEntry> m_installQueue;

    // Offline deployment data
    std::unique_ptr<PackageListManager> m_list_manager;

    // Backend
    std::shared_ptr<ChocolateyManager> m_choco_manager;
    std::shared_ptr<AppInstallationWorker> m_worker;
    /// The running package uninstall, if any (one at a time, like an install).
    WorkerPtr<ChocolateyUninstallWorker> m_uninstall_worker;
    bool m_uninstall_in_progress{false};
    std::shared_ptr<OfflineDeploymentWorker> m_offline_worker;
    // This run's package count and each failed package with its reason, for the end of run:
    // the reason was only ever in the log, and the status bar was left at the last success.
    int m_offline_total{0};
    QStringList m_offline_failures;
    // The button that started this run ("Build Offline Bundle", ...), and whether Cancel was
    // asked for: a refusal or failure is reported under the first, a cancel is not a failure.
    QString m_offline_action;
    bool m_offline_cancel_requested{false};

    // Async. A search runs as a pool task that cannot be joined within a bound: it holds only
    // raw pointers to its run and to m_choco_manager, and a search still running at teardown is
    // cancelled (its choco process stopped) and kept, with both, in sak::ThreadCustody until it
    // returns -- the GUI thread never waits for it.
    struct PackageSearchRun;
    /// Starts a search for @p query in the pool, watched by @p watcher; @p run is replaced by
    /// the new search's run.
    void startPackageSearch(QFutureWatcher<void>& watcher,
                            std::shared_ptr<PackageSearchRun>& run,
                            const QString& query,
                            int max_results);
    void connectSearchWatchers();
    /// Teardown: cancels a search still running and hands it to sak::ThreadCustody.
    void retainRunningSearch(const QFutureWatcher<void>& watcher,
                             const std::shared_ptr<PackageSearchRun>& run,
                             const QString& what);
    QFutureWatcher<void> m_search_watcher;
    QFutureWatcher<void> m_offline_search_watcher;
    std::shared_ptr<PackageSearchRun> m_search_run;
    std::shared_ptr<PackageSearchRun> m_offline_search_run;
    std::atomic<bool> m_search_in_progress{false};
    std::atomic<bool> m_offline_search_in_progress{false};
    bool m_install_in_progress{false};
    bool m_offline_in_progress{false};

};  // class AppInstallationPanel

}  // namespace sak
