// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_uninstall_panel.h
/// @brief Main UI panel for Advanced Uninstall -- Revo Uninstaller-style
///        deep application removal with leftover scanning and cleanup

#pragma once

#include "sak/advanced_uninstall_types.h"

#include <QComboBox>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QTableWidget>
#include <QWidget>

#include <memory>
#include <type_traits>

class QVBoxLayout;
class QDialog;
class QCheckBox;
class QRadioButton;
class QListWidget;
class QFormLayout;
class QDialogButtonBox;
class AdvancedUninstallPanelTests;

namespace sak {

namespace ui {
class ViewEmptyState;
}  // namespace ui

class AdvancedUninstallController;
class LogToggleSwitch;

/// @brief Advanced Uninstall Panel -- deep program removal with leftover scanning
///
/// Layout: Toolbar -> Program List Table -> Leftover Results Table -> Status Bar
///
/// Supports standard uninstall, forced uninstall, UWP removal, batch
/// uninstall, restore point creation, and multi-level leftover scanning.
class AdvancedUninstallPanel : public QWidget {
    Q_OBJECT
    friend class ::AdvancedUninstallPanelTests;  // drives the install-folder size row directly

public:
    explicit AdvancedUninstallPanel(QWidget* parent = nullptr);
    ~AdvancedUninstallPanel() override;

    AdvancedUninstallPanel(const AdvancedUninstallPanel&) = delete;
    AdvancedUninstallPanel& operator=(const AdvancedUninstallPanel&) = delete;
    AdvancedUninstallPanel(AdvancedUninstallPanel&&) = delete;
    AdvancedUninstallPanel& operator=(AdvancedUninstallPanel&&) = delete;

    /// @brief Access the log toggle switch for MainWindow connection

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    /// The operation ended without running to its end (refused, failed or canceled): the
    /// status bar hides its progress bar at once, as when idle (MainWindow::resetProgress).
    void progressReset();
    void logOutput(const QString& message);

private Q_SLOTS:
    // Toolbar actions
    void onRefreshClicked();
    void onUninstallClicked();
    void onForcedUninstallClicked();
    void onBatchUninstallClicked();
    void onSearchTextChanged(const QString& text);
    void onViewFilterChanged(int index);

    // Controller signals
    void onEnumerationStarted();
    void onEnumerationProgress(int current, int total);
    void onEnumerationFinished(QVector<sak::ProgramInfo> programs);
    void onEnumerationFailed(const QString& error);
    void onEnumerationCancelled();

    void onUninstallStarted(const QString& program_name);
    void onUninstallProgress(int percent, const QString& phase);
    void onLeftoverScanFinished(QVector<sak::LeftoverItem> leftovers);
    void onLeftoversUpdated(QVector<sak::LeftoverItem> leftovers);
    void onUninstallFinished(sak::UninstallReport report);
    void onUninstallFailed(int error_code, const QString& error);
    void onUninstallCancelled();

    void onCleanupStarted(int total_items);
    void onItemCleaned(sak::LeftoverItem item, bool success);
    void onItemCleanupError(sak::LeftoverItem item, const QString& reason);
    void onCleanupFinished(int succeeded, int failed, qint64 bytes_recovered);
    void onCleanupCancelled();
    void onCleanupFailed(int error_code, const QString& error);
    void onBatchFailed(const QString& error);

    // Program table
    void onProgramSelectionChanged();
    void onProgramDoubleClicked(int row, int column);
    void onProgramContextMenu(const QPoint& pos);

    // Leftover table
    void onLeftoverSelectionChanged();
    void onProgramTickChanged(QTableWidgetItem* item);
    void onSelectAll();
    void onSelectAllSafe();
    void onDeselectAll();
    void onDeleteSelectedLeftovers();

private:
    /// Ask, one other account at a time, whether its leftovers among @p leftovers may be deleted;
    /// the SIDs the technician confirmed.
    [[nodiscard]] QStringList confirmAccounts(const QVector<LeftoverItem>& leftovers);

    // -- UI Setup --
    void setupUi();
    void createToolbar(QVBoxLayout* layout);
    void createProgramTable(QVBoxLayout* layout);
    void createLeftoverSection(QVBoxLayout* layout);
    void createFooterActions();
    void connectEnumerationSignals();
    void connectUninstallSignals();
    void connectCleanupSignals();
    void connectStatusSignals();

    // -- Context Menu Actions --
    void contextUninstall();
    void contextForcedUninstall();
    void contextAddToQueue();
    void contextOpenInstallLocation();
    void contextCopyProgramName();
    void contextCopyUninstallCommand();
    void contextShowProperties();
    void contextRemoveRegistryEntry();

    // -- Dialog Helpers --
    void showUninstallConfirmation(const ProgramInfo& program);
    void showForcedUninstallDialog(const ProgramInfo& program);
    void showBatchUninstallDialog();
    void showProgramProperties(const ProgramInfo& program);
    void showSettingsDialog();

    // Dialog helper builders -- split to stay under the 70-line function gate
    void populateBatchUninstallQueueList(const QVector<UninstallQueueItem>& queue,
                                         QListWidget* queue_list,
                                         qint64* total_bytes_out) const;
    /// @brief Widget pointers for batch uninstall queue dialog
    struct BatchQueueWidgets {
        QListWidget* queue_list;
        QLabel* header_label;
        QLabel* total_label;
        QPushButton* remove_btn;
        QPushButton* clear_btn;
    };

    void wireBatchUninstallQueueActions(const BatchQueueWidgets& widgets, QDialog* dialog);

    /// @brief The row under the queue: Remove Selected, Clear Queue and the total size. Fills
    ///        @p widgets' remove_btn, clear_btn and total_label.
    void addBatchUninstallQueueActions(QDialog* dialog,
                                       QVBoxLayout* layout,
                                       qint64 total_size,
                                       BatchQueueWidgets* widgets) const;
    QCheckBox* addBatchUninstallOptions(QDialog* dialog, QVBoxLayout* layout) const;
    QDialogButtonBox* addBatchUninstallButtons(QDialog* dialog, QVBoxLayout* layout) const;

    void populateProgramPropertiesForm(const ProgramInfo& program,
                                       QWidget* scroll_widget,
                                       QFormLayout* form_layout) const;
    /// @brief "Install Folder Size" row with a Measure button: the folder is walked only when
    ///        asked, off the GUI thread, and the result is cached for the session.
    void addInstallFolderSizeRow(const ProgramInfo& program,
                                 QDialog* dialog,
                                 QFormLayout* form_layout);

    QCheckBox* addSettingsSelectionGroup(QDialog* dialog, QVBoxLayout* layout) const;
    QCheckBox* addSettingsDeletionGroup(QDialog* dialog, QVBoxLayout* layout) const;
    QCheckBox* addSettingsRestorePointGroup(QDialog* dialog, QVBoxLayout* layout) const;
    void addSettingsScanLevelGroup(QDialog* dialog,
                                   QVBoxLayout* layout,
                                   QRadioButton*& safe_radio,
                                   QRadioButton*& moderate_radio,
                                   QRadioButton*& advanced_radio) const;
    QCheckBox* addSettingsDisplayGroup(QDialog* dialog, QVBoxLayout* layout) const;

    // -- Table Population --
    void populateProgramTable(const QVector<ProgramInfo>& programs);
    void populateLeftoverTable(const QVector<LeftoverItem>& leftovers);
    void displayLeftovers(const QVector<LeftoverItem>& leftovers);
    void populateLeftoverRow(int row, const LeftoverItem& item);
    QString leftoverTypeText(LeftoverItem::Type type) const;
    void clearLeftoverTable();

    // -- Filtering & Sorting --
    void applyFilter();
    [[nodiscard]] bool matchesFilter(const ProgramInfo& program) const;
    [[nodiscard]] QString formatSize(qint64 bytes) const;
    /// "Total size: 12.3 MB", or that the programs report none (a bare "Total size:" otherwise).
    [[nodiscard]] QString totalSizeText(qint64 bytes) const;

    // -- Utility --
    void logMessage(const QString& message);
    void setOperationRunning(bool running);
    /// Tells the status bar the current operation ended, so it hides its progress bar.
    void endStatusBarProgress();
    /// Tells the status bar the current operation failed or was canceled: its progress bar
    /// goes at once, as when idle, and never reads 100%.
    void resetStatusBarProgress();
    [[nodiscard]] ProgramInfo selectedProgram() const;
    /// The checked programs. When @p all_resolved is non-null it is set to false if any CHECKED
    /// row could not be resolved back to a program, so a destructive batch is never run against a
    /// silently reduced subset of what the user checked.
    [[nodiscard]] QVector<ProgramInfo> selectedPrograms(bool* all_resolved = nullptr) const;
    /// The checked leftover items, with the same all-or-nothing contract as @ref selectedPrograms.
    [[nodiscard]] QVector<LeftoverItem> selectedLeftovers(bool* all_resolved = nullptr) const;
    void updateStatusCounts();
    void showNameColourLegend();

    // -- Controller --
    std::unique_ptr<AdvancedUninstallController> m_controller;
    /// Install-folder sizes measured on demand this session, keyed by normalized path.
    QHash<QString, qint64> m_install_folder_bytes;

    // -- Toolbar Widgets --
    QLineEdit* m_search_edit{nullptr};
    QComboBox* m_view_filter_combo{nullptr};
    QPushButton* m_refresh_button{nullptr};
    QPushButton* m_uninstall_button{nullptr};
    QPushButton* m_forced_uninstall_button{nullptr};
    QPushButton* m_batch_button{nullptr};
    QPushButton* m_settings_button{nullptr};
    // R5-G20-2 in-panel Stop. The one control setOperationRunning(true) leaves ENABLED so a
    // technician can halt a running enumeration/uninstall/cleanup; clicking it invokes the
    // controller's cooperative cancelOperation(). Shown+enabled at every start, hidden+disabled
    // at every terminal (success/error/cancel all reach setOperationRunning(false)).
    QPushButton* m_cancel_button{nullptr};

    // -- Program Table --
    QTableWidget* m_program_table{nullptr};
    // Designed empty/loading overlay for the program table (R5-G20-7); driven from the
    // enumeration handlers. Parented to the table, so it self-manages its lifetime.
    ui::ViewEmptyState* m_program_empty_state{nullptr};

    // -- Leftover Section --
    QWidget* m_leftover_section{nullptr};
    QTableWidget* m_leftover_table{nullptr};
    QPushButton* m_select_all_button{nullptr};
    QPushButton* m_select_safe_button{nullptr};
    QPushButton* m_deselect_all_button{nullptr};
    QPushButton* m_delete_selected_button{nullptr};

    // -- Status Bar --
    int m_cleanup_progress{0};
    int m_cleanup_total{0};
    bool m_auto_cleanup_in_progress{false};
    bool m_auto_cleanup_failure_reported{false};

    // -- Log toggle --

    // -- Data --
    QVector<ProgramInfo> m_all_programs;       ///< Full unfiltered list
    QVector<ProgramInfo> m_filtered_programs;  ///< Currently displayed programs
    /// Ticked programs by programKey(), whether the search shows them or not. The table was the
    /// only record, so a new search text, which rebuilds it, unticked everything.
    QSet<QString> m_ticked_programs;
    [[nodiscard]] static QString programKey(const ProgramInfo& program);
    [[nodiscard]] static QTableWidgetItem* programNameItem(const ProgramInfo& prog, int row);
    QVector<LeftoverItem> m_current_leftovers;  ///< Current leftover scan results
    QString m_search_filter;
    ViewFilter m_view_filter = ViewFilter::All;

    // -- Table Column Indices --
    static constexpr int kColCheck = 0;
    static constexpr int kColIcon = 1;
    static constexpr int kColName = 2;
    static constexpr int kColPublisher = 3;
    static constexpr int kColVersion = 4;
    static constexpr int kColSize = 5;
    static constexpr int kColDate = 6;
    static constexpr int kProgramColumnCount = 7;

    static constexpr int kLeftoverColCheck = 0;
    static constexpr int kLeftoverColRisk = 1;
    static constexpr int kLeftoverColType = 2;
    static constexpr int kLeftoverColPath = 3;
    static constexpr int kLeftoverColSize = 4;
    static constexpr int kLeftoverColDetails = 5;
    static constexpr int kLeftoverColumnCount = 6;
};

// -- Compile-Time Invariants -------------------------------------------------

static_assert(std::is_base_of_v<QWidget, AdvancedUninstallPanel>,
              "AdvancedUninstallPanel must inherit QWidget.");
static_assert(!std::is_copy_constructible_v<AdvancedUninstallPanel>,
              "AdvancedUninstallPanel must not be copy-constructible.");

}  // namespace sak
