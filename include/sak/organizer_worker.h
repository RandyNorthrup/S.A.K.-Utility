// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/no_follow_fs.h"
#include "sak/worker_base.h"

#include <QMap>
#include <QString>
#include <QStringList>

#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

/**
 * @brief Worker thread for directory organization operations
 *
 * Organizes files by extension into categorized subdirectories.
 * Provides preview mode for dry-run testing and collision handling.
 *
 * Thread-Safety: All signals are emitted from worker thread and should
 * be connected with Qt::QueuedConnection.
 */
class OrganizerWorker : public WorkerBase {
    Q_OBJECT

public:
    /**
     * @brief File move operation result
     */
    struct MoveOperation {
        std::filesystem::path source;
        std::filesystem::path destination;
        QString category;
        bool would_overwrite{false};
    };

    /**
     * @brief Configuration for organization operation
     */
    struct Config {
        QString target_directory;                     ///< Directory to organize
        QMap<QString, QStringList> category_mapping;  ///< Category -> extensions
        bool preview_mode{false};                     ///< Dry run without moving
        bool create_subdirectories{true};             ///< Create category folders
        QString collision_strategy{"rename"};         ///< rename/skip/overwrite
        /// Preview-only ceiling on how many immediate files the dry run will collect and plan, to
        /// bound peak memory on a pathological directory. 0 = unlimited. Consulted ONLY when
        /// preview_mode is true; an apply (preview_mode=false) is always uncapped -- it must move
        /// every matching file. When the cap is hit, planTruncated() becomes true and the reported
        /// count is an honest lower bound.
        int max_preview_files{0};
    };

    /**
     * @brief Construct organizer worker
     * @param config Organization configuration
     * @param parent Parent QObject
     */
    explicit OrganizerWorker(const Config& config, QObject* parent = nullptr);

    // Join the worker thread while this class's members are still alive (the base
    // ~WorkerBase runs after they are destroyed). See WorkerBase::stopAndJoin.
    ~OrganizerWorker() override { stopAndJoin(); }

    /**
     * @brief Number of files actually relocated by the last run
     *
     * Counts only real moves (a skipped-collision file that stays in place is not
     * counted). Written on the worker thread before finished() is emitted, so it is
     * safe to read from a slot connected to finished().
     * @return Count of files moved
     */
    [[nodiscard]] int movedCount() const noexcept { return m_moved_count; }

    /**
     * @brief The files the last run could not move, each with the reason.
     *
     * One locked file does not stop the others, so the run finishes and then reports failure. These
     * files stayed where they were. Written on the worker thread before failed() is emitted, so it
     * is safe to read from a slot connected to failed().
     * @return One line per file
     */
    [[nodiscard]] const QStringList& failedMoves() const noexcept { return m_failed_moves; }

    /**
     * @brief The move operations planned by the last run (source, destination, category,
     *        would_overwrite), before any move is executed.
     *
     * In preview_mode the run stops right after planning, so this is the full plan of what an
     * apply WOULD do. Populated on the worker thread before finished() is emitted, so it is safe
     * to read from a slot connected to finished().
     * @return Planned move operations
     */
    [[nodiscard]] const std::vector<MoveOperation>& plannedOperations() const noexcept {
        return m_planned_operations;
    }

    /**
     * @brief Whether the last (preview) run stopped collecting at Config::max_preview_files.
     *
     * When true, plannedOperations()/movedCount reflect only the capped prefix, so any reported
     * file count is a lower bound. Always false for an uncapped run (apply, or preview with
     * max_preview_files == 0).
     * @return True if the preview cap was reached
     */
    [[nodiscard]] bool planTruncated() const noexcept { return m_plan_truncated; }

Q_SIGNALS:
    /**
     * @brief Emitted when file processing progresses
     * @param current_file Current file index
     * @param total_files Total number of files
     * @param current_file_path Path of current file
     */
    void fileProgress(int current_file, int total_files, const QString& current_file_path);

    /**
     * @brief Emitted in preview mode with summary of planned operations
     * @param summary Text summary of planned operations
     * @param operation_count Number of operations planned
     */
    void previewResults(const QString& summary, int operation_count);

protected:
    /**
     * @brief Execute organization workflow
     * @return Success or error code
     */
    auto execute() -> std::expected<void, sak::error_code> override;

private:
    /**
     * @brief Scan directory and collect files to organize
     * @return File list or error
     */
    auto scanDirectory() -> std::expected<std::vector<std::filesystem::path>, sak::error_code>;

    /**
     * @brief Categorize file by extension
     * @param file_path File to categorize
     * @return Category name or empty if no match
     */
    auto categorizeFile(const std::filesystem::path& file_path) -> QString;

    /**
     * @brief Plan move operation for a file
     * @param file_path File to move
     * @param category Target category
     * @return Move operation details
     */
    auto planMove(const std::filesystem::path& file_path, const QString& category) -> MoveOperation;

    /**
     * @brief Execute a single file move
     * @param operation Move operation to execute
     * @return Success or error code
     */
    auto executeMove(const MoveOperation& operation) -> std::expected<void, sak::error_code>;

    /// @brief The category folder below the target, opened and held without following a link
    ///        (created when create_subdirectories is set); cached for the run.
    auto categoryFolder(const QString& category)
        -> std::expected<const sak::no_follow::HeldDirectory*, QString>;

    /// @brief Execute all planned file move operations
    auto executePlannedMoves() -> std::expected<void, sak::error_code>;

    /**
     * @brief Handle file collision based on strategy
     * @param operation Move operation with collision
     * @return Modified destination path
     */
    auto handleCollision(const MoveOperation& operation) -> std::filesystem::path;

    /**
     * @brief Generate preview summary text
     * @return Summary string
     */
    auto generatePreviewSummary() -> QString;

    Config m_config;
    std::vector<MoveOperation> m_planned_operations;
    int m_moved_count{0};  ///< Files actually relocated by the current run
    QStringList m_failed_moves;
    std::optional<sak::no_follow::HeldDirectory> m_target_folder;         ///< held for an apply run
    std::map<QString, sak::no_follow::HeldDirectory> m_category_folders;  ///< held for the run
    bool m_plan_truncated{
        false,
    };  ///< Preview hit max_preview_files (reported count is a lower bound)
};
