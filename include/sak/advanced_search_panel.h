// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_search_panel.h
/// @brief Three-panel Advanced Search UI with file explorer, results tree,
///        and preview pane
///
/// Provides enterprise-grade grep-style file content searching with regex,
/// metadata, archive, and binary search modes within a unified three-panel
/// interface matching the SAK UI theme.

#pragma once

#include "sak/advanced_search_types.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSplitter>
#include <QTextCharFormat>
#include <QTextEdit>
#include <QTreeWidget>
#include <QWidget>

#include <memory>
#include <type_traits>

class QVBoxLayout;
class QHBoxLayout;
class AdvancedSearchPanelTests;  // unit-test friend (global namespace)

namespace sak {

class AdvancedSearchController;
class LocationPicker;
class LogToggleSwitch;

namespace ui {
class ViewEmptyState;
}  // namespace ui

/// @brief Advanced Search Panel -- three-panel grep-style file search UI
///
/// Layout: Search Bar -> [File Explorer | Results Tree | Preview Pane]
///
/// Supports text content, regex, image metadata, file metadata, archive
/// content, and binary/hex search modes with real-time results and
/// match highlighting in the preview pane.
class AdvancedSearchPanel : public QWidget {
    Q_OBJECT
    friend class ::AdvancedSearchPanelTests;

public:
    explicit AdvancedSearchPanel(QWidget* parent = nullptr);
    ~AdvancedSearchPanel() override;

    // Disable copy/move
    AdvancedSearchPanel(const AdvancedSearchPanel&) = delete;
    AdvancedSearchPanel& operator=(const AdvancedSearchPanel&) = delete;
    AdvancedSearchPanel(AdvancedSearchPanel&&) = delete;
    AdvancedSearchPanel& operator=(AdvancedSearchPanel&&) = delete;

    /// @brief Access the log toggle switch for MainWindow connection
    [[nodiscard]] LogToggleSwitch* logToggle() const { return m_log_toggle; }

    /// @brief How a match is marked in the preview: a yellow or, for the current one, orange
    ///        fill, with dark text on it in either theme.
    [[nodiscard]] static QTextCharFormat matchHighlightFormat(bool current);

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    /// The operation ended without running to its end (refused, failed or canceled): the
    /// status bar hides its progress bar at once, as when idle (MainWindow::resetProgress).
    void progressReset();
    void logOutput(const QString& message);

private Q_SLOTS:
    // Search controls
    void onSearchClicked();
    void onStopClicked();
    void onPreferencesClicked();

    // Controller signals
    void onSearchStarted(const QString& pattern);
    void onResultsReceived(QVector<sak::SearchMatch> matches);
    /// @param complete False when the run omitted files/results; the log line must
    ///        then say INCOMPLETE rather than claim the search covered everything.
    void onSearchFinished(int total_matches, int total_files, bool complete);
    void onSearchFailed(const QString& error);
    void onSearchCancelled();

    // File explorer
    void onFileExplorerItemClicked(QTreeWidgetItem* item, int column);
    void onFileExplorerItemExpanded(QTreeWidgetItem* item);
    void onFileExplorerContextMenu(const QPoint& pos);

    // Results tree
    void onResultItemClicked(QTreeWidgetItem* item, int column);
    void onResultItemDoubleClicked(QTreeWidgetItem* item, int column);
    void onResultContextMenu(const QPoint& pos);
    void onSortChanged(int index);

    // Preview navigation
    void onPreviousMatch();
    void onNextMatch();

protected:
    void showEvent(QShowEvent* event) override;

private:
    // -- UI Setup --
    void setupUi();
    void createSearchBar(QVBoxLayout* layout);
    void createSearchTargetRow(QVBoxLayout* search_layout);
    void connectSearchBarSignals();
    void createThreePanelSplitter(QVBoxLayout* layout);
    void createFileExplorer();
    void createResultsTree();
    void createPreviewPane();
    void createFooterActions();
    void createRegexPatternMenu();

    // -- File Explorer Helpers --
    /// The target the location row names (sak::LocationPicker), or an empty target.
    [[nodiscard]] FileManagementTarget currentSearchTarget() const;
    /// The folder the location row names, or "/" in a raw disk or an image; empty when it names
    /// none.
    [[nodiscard]] QString locationRootPath() const;
    void populateFileExplorerRoot();
    void populateDirectoryChildren(QTreeWidgetItem* parent_item, const QString& dir_path);
    void addPlaceholderChild(QTreeWidgetItem* parent_item);
    static void removePlaceholderChildren(QTreeWidgetItem* parent_item);

    // -- Results Helpers --
    void clearResults();
    void sortResults();
    QTreeWidgetItem* findOrCreateFileItem(const QString& file_path,
                                          const QVector<SearchMatch>& file_matches);

    // -- Preview Helpers --
    void showFilePreview(const QString& file_path, const QVector<SearchMatch>& matches);
    /// The numbered lines of @p stream in the preview, matches highlighted, at the first match.
    void showTextPreview(QTextStream& stream,
                         const QString& file_path,
                         const QVector<SearchMatch>& matches);
    void showMetadataPreview(const QString& file_path, const QVector<SearchMatch>& matches);
    void showMetadataDialog(const QString& file_path);
    void showMetadataTreeDialog(const QString& title, const QMap<QString, QString>& metadata);
    [[nodiscard]] QMap<QString, QString> collectRemoteMetadata(const QString& file_path) const;
    [[nodiscard]] QMap<QString, QString> collectLocalMetadata(const QString& file_path) const;

public:
    /// @brief A file time in the metadata view: as File Explorer's lists show one
    ///        ("2026-11-06 18:02"), not ISO 8601 (review 3, X16); empty for an invalid time.
    [[nodiscard]] static QString metadataTimeText(const QDateTime& time);

private:
    void highlightMatches();
    void highlightMetadataMatches();
    void navigateToMatch(int match_index);
    void updateMatchCounter();

    // -- Utility --
    void setSearchRunning(bool running);
    void logMessage(const QString& message);
    [[nodiscard]] SearchConfig buildSearchConfig() const;

    // -- Controller --
    std::unique_ptr<AdvancedSearchController> m_controller;

    // -- Search Bar Widgets --
    QComboBox* m_search_combo{nullptr};
    QPushButton* m_search_button{nullptr};
    QPushButton* m_stop_button{nullptr};
    QComboBox* m_context_lines_combo{nullptr};
    QPushButton* m_regex_patterns_button{nullptr};
    QPushButton* m_preferences_button{nullptr};
    QCheckBox* m_case_sensitive_check{nullptr};
    QCheckBox* m_whole_word_check{nullptr};
    QCheckBox* m_use_regex_check{nullptr};
    QCheckBox* m_image_metadata_check{nullptr};
    QLineEdit* m_extensions_edit{nullptr};
    QCheckBox* m_file_metadata_check{nullptr};
    QCheckBox* m_archive_search_check{nullptr};
    QCheckBox* m_binary_hex_check{nullptr};
    /// A multi-select menu (sak::MultiSelectMenu): its button reads "Regex Patterns (N)".
    QMenu* m_regex_menu{nullptr};
    /// Where to search: a folder, or a mounted volume or raw/image target, and Browse.
    LocationPicker* m_location{nullptr};

    // -- Three-Panel Splitter --
    QSplitter* m_splitter{nullptr};

    // -- File Explorer (Left Panel) --
    QTreeWidget* m_file_explorer{nullptr};
    // Root population is deferred while the panel is hidden (it lists the
    // target's root directory synchronously); showEvent completes it.
    bool m_file_explorer_pending{false};

    // -- Results Tree (Middle Panel) --
    QTreeWidget* m_results_tree{nullptr};
    QComboBox* m_sort_combo{nullptr};
    // Shared empty/loading overlay for the results tree (R5-G20-7).
    ui::ViewEmptyState* m_results_empty{nullptr};

    // -- Preview Pane (Right Panel) --
    QTextEdit* m_preview_edit{nullptr};
    QPushButton* m_prev_match_button{nullptr};
    QPushButton* m_next_match_button{nullptr};
    QLabel* m_match_counter_label{nullptr};
    QLabel* m_preview_header_label{nullptr};

    // -- Status Bar (progress routed via statusMessage/progressUpdate signals) --

    // -- Preview State --
    QString m_current_preview_file;
    QVector<SearchMatch> m_current_matches;
    int m_current_match_index = -1;

    // -- All results (for sorting) --
    QMap<QString, QVector<SearchMatch>> m_all_results;

    // -- Log toggle switch --
    LogToggleSwitch* m_log_toggle{nullptr};

    // -- File Explorer placeholder sentinel --
    static constexpr const char* kPlaceholderText = "Loading...";
};

// -- Compile-Time Invariants --------------------------------------------------

/// AdvancedSearchPanel must inherit QWidget.
static_assert(std::is_base_of_v<QWidget, AdvancedSearchPanel>,
              "AdvancedSearchPanel must inherit QWidget.");

/// AdvancedSearchPanel must not be copyable.
static_assert(!std::is_copy_constructible_v<AdvancedSearchPanel>,
              "AdvancedSearchPanel must not be copy-constructible.");

}  // namespace sak
