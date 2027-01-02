// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_search_controller.h
/// @brief Orchestrates search operations, manages state, and persists settings
///
/// Acts as the bridge between the AdvancedSearchPanel UI and the
/// AdvancedSearchWorker background thread. Manages search history,
/// user preferences, and the regex pattern library.

#pragma once

#include "sak/advanced_search_types.h"
#include "sak/regex_pattern_library.h"
#include "sak/worker_base.h"

#include <QObject>
#include <QStringList>

#include <cstdint>
#include <memory>
#include <type_traits>

namespace sak {

class AdvancedSearchWorker;

/// @brief Controller orchestrating advanced search operations
///
/// Manages the lifecycle of search workers, maintains search history,
/// persists preferences, and owns the regex pattern library.
class AdvancedSearchController : public QObject {
    Q_OBJECT

public:
    /// @brief Controller state machine
    enum class State : std::uint8_t {
        Idle,
        Searching,
        Cancelled,
    };

    explicit AdvancedSearchController(QObject* parent = nullptr);
    ~AdvancedSearchController() override;

    // Disable copy/move
    AdvancedSearchController(const AdvancedSearchController&) = delete;
    AdvancedSearchController& operator=(const AdvancedSearchController&) = delete;
    AdvancedSearchController(AdvancedSearchController&&) = delete;
    AdvancedSearchController& operator=(AdvancedSearchController&&) = delete;

    /// @brief Start a new search with the given configuration
    void startSearch(const SearchConfig& config);

    /// @brief Cancel the current search
    void cancelSearch();

    /// @brief Get current controller state
    [[nodiscard]] State currentState() const;

    // -- Search History --

    /// @brief Add a pattern to search history
    void addToHistory(const QString& pattern);

    /// @brief Clear all search history
    void clearHistory();

    /// @brief Get the search history list
    [[nodiscard]] QStringList searchHistory() const;

    // -- Preferences --

    /// @brief Set search preferences
    void setPreferences(const SearchPreferences& prefs);

    /// @brief Get current search preferences
    [[nodiscard]] const SearchPreferences& preferences() const;

    /// @brief Load preferences from persistent storage
    void loadPreferences();

    /// @brief Save preferences to persistent storage
    void savePreferences();

    // -- Regex Pattern Library --

    /// @brief Access the regex pattern library
    [[nodiscard]] RegexPatternLibrary* patternLibrary() const;

    /// What the last finished search could not search, one line each, as the worker recorded it
    /// (it keeps the first 32). Empty after a complete search.
    [[nodiscard]] QStringList incompleteReasons() const { return m_incomplete_reasons; }

Q_SIGNALS:
    /// @brief Emitted when controller state changes
    void stateChanged(sak::AdvancedSearchController::State new_state);

    /// @brief Emitted when search starts
    void searchStarted(const QString& pattern);

    /// @brief Emitted with batch search results
    void resultsReceived(QVector<sak::SearchMatch> matches);

    /// @brief Emitted per-file as search progresses
    void fileSearched(const QString& filePath, int matchCount);

    /// @brief Emitted when a search run ends without failing or being canceled
    /// @param totalMatches Matches delivered to the UI
    /// @param totalFiles   Files that produced at least one match
    /// @param complete     False when the run could not cover everything it was
    ///                     asked to cover (an unreadable/over-cap file, a failed
    ///                     or truncated listing, an archive whose entry chain
    ///                     stopped early, or a hit result cap). Every consumer
    ///                     MUST qualify what it reports on false: announcing an
    ///                     incomplete run as "complete" anywhere turns a missed
    ///                     match into a confident "not found".
    void searchFinished(int totalMatches, int totalFiles, bool complete);

    /// @brief Emitted when search fails
    void searchFailed(const QString& error);

    /// @brief Emitted when search is canceled
    void searchCancelled();

    /// @brief Status message for the UI status bar
    void statusMessage(const QString& message, int timeout);

    /// @brief Progress update for the UI progress bar
    void progressUpdate(int current, int maximum);

private Q_SLOTS:
    void onWorkerStarted();
    void onWorkerFinished();
    void onWorkerFailed(int errorCode, const QString& errorMessage);
    void onWorkerCancelled();
    void onWorkerProgress(int current, int total, const QString& message);
    void onResultsReady(QVector<sak::SearchMatch> matches);
    void onFileSearched(const QString& filePath, int matchCount);

private:
    QStringList m_incomplete_reasons;
    /// @brief Transition to a new state
    void setState(State new_state);

    /// @brief Clean up the current worker
    void cleanupWorker();

    /// @brief Wire the current worker's signals, guarded by the search generation
    ///
    /// A worker emits cancelled()/finished()/resultsReady() from its own thread
    /// as queued metacalls to this controller. Those events survive the worker's
    /// destruction (Qt only drops posted events whose receiver is destroyed, not
    /// whose sender is), so a stale worker from a superseded search could mutate
    /// the state of the replacement search. Each connection therefore captures
    /// the generation active when it was made and drops the signal if a newer
    /// search has since started.
    void connectWorkerSignals(AdvancedSearchWorker* worker, quint64 generation);

    State m_state = State::Idle;
    WorkerPtr<AdvancedSearchWorker> m_worker;
    quint64 m_worker_generation = 0;
    std::unique_ptr<RegexPatternLibrary> m_pattern_library;

    QStringList m_search_history;
    SearchPreferences m_preferences;

    int m_total_matches = 0;
    int m_total_files = 0;

    static constexpr int kMaxHistorySize = 50;
};

// -- Compile-Time Invariants --------------------------------------------------

/// AdvancedSearchController must inherit QObject.
static_assert(std::is_base_of_v<QObject, AdvancedSearchController>,
              "AdvancedSearchController must inherit QObject.");

/// AdvancedSearchController must not be copyable.
static_assert(!std::is_copy_constructible_v<AdvancedSearchController>,
              "AdvancedSearchController must not be copy-constructible.");

/// AdvancedSearchController must not be movable.
static_assert(!std::is_move_constructible_v<AdvancedSearchController>,
              "AdvancedSearchController must not be move-constructible.");

}  // namespace sak
