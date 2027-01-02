// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/file_management_file_system.h"
#include "sak/location_picker.h"
#include "sak/organizer_worker.h"
#include "sak/panel_chrome.h"
#include "sak/widget_helpers.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFutureWatcher>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QPair>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextEdit>
#include <QWidget>

#include <memory>

class QVBoxLayout;
class QGroupBox;
class QDir;
class DuplicateFinderWorker;
class OrganizerPanelTests;  // unit-test friend (global namespace)

namespace sak {
class DetachableLogWindow;
class FileManagementExplorerPanel;
class LogToggleSwitch;

/**
 * @brief Unified file management panel with tabbed organizer and duplicate finder
 *
 * Tab 1 -- File Organizer: sorts files by extension into categorized subdirectories
 * Tab 2 -- Duplicate Finder: scans directories for duplicate files using content hashing
 */
class OrganizerPanel : public QWidget {
    Q_OBJECT
    friend class ::OrganizerPanelTests;

public:
    explicit OrganizerPanel(QWidget* parent = nullptr);
    ~OrganizerPanel() override;

    OrganizerPanel(const OrganizerPanel&) = delete;
    OrganizerPanel& operator=(const OrganizerPanel&) = delete;
    OrganizerPanel(OrganizerPanel&&) = delete;
    OrganizerPanel& operator=(OrganizerPanel&&) = delete;

    /** @brief Access the log toggle switch for MainWindow connection */
    [[nodiscard]] LogToggleSwitch* logToggle() const { return m_logToggle; }

    /** @brief Access the internal tab widget to add external tabs */
    [[nodiscard]] QTabWidget* tabWidget() const { return m_tabs; }

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    /// The operation ended without running to its end (refused, failed or canceled): the
    /// status bar hides its progress bar at once, as when idle (MainWindow::resetProgress).
    void progressReset();
    void logOutput(const QString& message);

private Q_SLOTS:
    // Organizer slots
    void onPreviewClicked();
    void onExecuteClicked();
    void onCancelClicked();
    void onAddCategoryClicked();
    void onRemoveCategoryClicked();
    void onResetCategoriesClicked();
    void onOrganizerLocationChanged();

    void onWorkerStarted();
    void onWorkerFinished();
    void onWorkerFailed(int error_code, const QString& error_message);
    void onWorkerCancelled();
    void onFileProgress(int current, int total, const QString& file_path);
    void onPreviewResults(const QString& summary, int operation_count);

    // Duplicate detection slots
    void onDedupAddDirectoryClicked();
    void onDedupRemoveDirectoryClicked();
    void onDedupClearAllClicked();
    void onDedupScanClicked();
    void onDedupCancelClicked();
    void onDedupSettingsClicked();
    void onDedupTargetChanged();
    /// Adds a folder on this PC to the list, once.
    void addDedupDirectory(const QString& dir);
    void onDedupWorkerStarted();
    void onDedupWorkerFinished();
    void onDedupWorkerFailed(int error_code, const QString& error_message);
    void onDedupWorkerCancelled();
    void onDedupScanProgress(int current, int total, const QString& path);
    void onDedupResultsReady(const QString& summary, int duplicate_count, qint64 wasted_space);

private:
    void setupUi();
    /// The quick targets (Home and the mounted volumes), listed once for both location rows.
    void loadFileSystemTargets();
    /// The target @p picker's location names, or an empty target when there is no picker.
    [[nodiscard]] static FileManagementTarget currentTargetOf(const LocationPicker* picker);
    [[nodiscard]] LocationPicker* createLocationPicker(const QString& name,
                                                       const QString& description);
    [[nodiscard]] FileManagementTarget currentOrganizerTarget() const;
    [[nodiscard]] FileManagementTarget currentDedupTarget() const;
    void updateHeaderForTab(int index);
    QWidget* createOrganizerTab();
    void connectOrganizerTabSignals();
    QGroupBox* createTargetDirectoryGroup();
    QGroupBox* createCategoryMappingGroup();
    void createOrganizerControls(QVBoxLayout* layout);
    /// "If a name exists" and "Create category subfolders", each with its info button, as Option
    /// widgets of the File Organizer page's Log footer row.
    void createOrganizerOptions();
    QWidget* createDuplicateFinderTab();
    void connectDuplicateFinderTabSignals(QPushButton* settings_btn);
    QGroupBox* createScanDirectoriesGroup();
    void createDedupControls(QVBoxLayout* layout, QPushButton*& settings_btn);
    void setupDefaultCategories();
    [[nodiscard]] QMap<QString, QStringList> getCategoryMapping() const;
    [[nodiscard]] bool validateCategoryMapping() const;
    bool validateOrganizerTarget();
    bool confirmOrganizerExecution(const QDir& target_dir);
    /// @brief Check the target, ask before a real run, and start the worker.
    void runOrganizer(bool preview);
    /// @brief The moved count and every file left behind, once a real run has finished.
    [[nodiscard]] QString organizerFailureReport(const QString& error_message) const;
    [[nodiscard]] OrganizerWorker::Config buildOrganizerConfig() const;
    void connectOrganizerWorkerSignals();
    void connectDedupWorkerSignals();
    void startOrganizerWorker(const OrganizerWorker::Config& config);
    void setOperationRunning(bool running);
    void setDedupRunning(bool running);
    /// Remove Selected, Clear All and Find Duplicates, live only when the list has folders.
    void updateDedupButtons();
    void updateDirectorySummary();
    void updateDedupDirectorySummary();
    /// The last scan's results in the Duplicate Finder page's status (empty removes them), in
    /// @p tone's color: duplicates found are a warning, none a success.
    void showDedupResults(const QString& text, StatusTone tone = StatusTone::Normal);
    void showScrollableResultsDialog(const QString& title, const QString& text);
    void logMessage(const QString& message);

    // Tab widget
    QTabWidget* m_tabs{nullptr};
    /// The File Organizer and Duplicate Finder sub-tab pages, each owning its status section.
    QWidget* m_organizer_page{nullptr};
    QWidget* m_dedup_page{nullptr};
    FileManagementExplorerPanel* m_file_explorer_panel{nullptr};

    // Dynamic header labels
    PanelHeaderWidgets m_headerWidgets{};

    // Organizer widgets
    /// The folder to organize and the target it is on (sak::LocationPicker).
    LocationPicker* m_organizer_location{nullptr};

    QTableWidget* m_category_table{nullptr};
    QPushButton* m_add_category_button{nullptr};
    QPushButton* m_remove_category_button{nullptr};
    QPushButton* m_reset_categories_button{nullptr};

    QComboBox* m_collision_strategy{nullptr};
    QCheckBox* m_create_subdirs_checkbox{nullptr};
    /// Whether the run in progress came from Preview, so nothing moves.
    bool m_preview_run{false};

    QPushButton* m_preview_button{nullptr};
    QPushButton* m_execute_button{nullptr};
    QPushButton* m_cancel_button{nullptr};
    QProgressBar* m_progress_bar{nullptr};

    // Shared
    LogToggleSwitch* m_logToggle{nullptr};

    WorkerPtr<OrganizerWorker> m_worker;

    // Duplicate detection widgets
    QListWidget* m_dedup_directory_list{nullptr};
    LocationPicker* m_dedup_location{nullptr};
    QPushButton* m_dedup_add_button{nullptr};
    QPushButton* m_dedup_remove_button{nullptr};
    QPushButton* m_dedup_clear_button{nullptr};
    QPushButton* m_dedup_scan_button{nullptr};
    QPushButton* m_dedup_cancel_button{nullptr};
    /// The summary's file count, read on a worker thread (L15): the count's generation and its
    /// line. setFuture drops an older count; the generation drops one the list has since outdated.
    QFutureWatcher<QPair<int, QString>> m_dedup_summary_watcher;
    int m_dedup_summary_generation{0};
    /// The raw disk or image the listed folders are inside, or nothing for folders on this PC.
    QString m_dedup_list_owner;
    QProgressBar* m_dedup_progress_bar{nullptr};
    QSpinBox* m_dedup_min_size{nullptr};
    QCheckBox* m_dedup_recursive{nullptr};
    QCheckBox* m_dedup_parallel_hashing{nullptr};
    QSpinBox* m_dedup_thread_count{nullptr};

    WorkerPtr<DuplicateFinderWorker> m_dedup_worker;
    bool m_dedup_running{false};
};

}  // namespace sak
