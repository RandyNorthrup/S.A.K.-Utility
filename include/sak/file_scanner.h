// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_scanner.h
/// @brief Recursive directory scanning with filtering
/// @details Provides high-performance directory traversal with pattern matching and callbacks

#pragma once

#include "error_codes.h"
#include "path_utils.h"

#include <atomic>
#include <expected>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class FileScannerTests;

namespace sak {

/// @brief File type filter options
enum class file_type_filter {
    all,              ///< All file system entries
    files_only,       ///< Regular files only
    directories_only  ///< Directories only
};

/// @brief Scan result statistics
struct scan_statistics {
    std::size_t files_found = 0;         ///< Number of files found
    std::size_t directories_found = 0;   ///< Number of directories found
    std::size_t errors_encountered = 0;  ///< Number of errors during scan
    std::uintmax_t total_size = 0;       ///< Total size of all files (bytes)
    std::size_t skipped_by_filter = 0;   ///< Items skipped by filters

    /// @brief Explicit completeness indicator for callers that require a fully-walked tree.
    /// @return True only if no open/entry error was skipped (errors_encountered == 0); a caller
    ///         requiring completeness must treat a false result as an incomplete scan.
    [[nodiscard]] bool is_complete() const noexcept { return errors_encountered == 0; }
};

/// @brief Callback function for each found entry
/// @param path Path of the found entry
/// @param is_directory True if entry is a directory
/// @return True to continue scanning, false to stop
using scan_callback = std::function<bool(const std::filesystem::path& path, bool is_directory)>;

/// @brief Progress callback for scan operations
/// @param files_processed Number of files processed so far
/// @param total_size_processed Total size processed in bytes
using scan_progress_callback =
    std::function<void(std::size_t files_processed, std::uintmax_t total_size_processed)>;

/// @brief Injectable canonical-path resolver for deterministic traversal-gate tests.
using canonical_path_resolver =
    std::function<std::filesystem::path(const std::filesystem::path& path, std::error_code& error)>;

/// @brief Scan options for file scanner
struct scan_options {
    bool recursive = true;         ///< Recurse into subdirectories
    bool follow_symlinks = false;  ///< Follow symbolic links
    /// Skip reparse-point (symlink/junction) entries ENTIRELY -- neither emitted nor descended --
    /// via a non-following reparse-attribute check made BEFORE any target-following stat. Defaults
    /// to false (GUI behavior: symlink files are still stat'd/emitted). A headless/injectable
    /// caller sets this true so (a) a planted symlink whose target is a UNC share is never resolved
    /// (its first following stat would perform an SMB/NTLM handshake and leak the credential hash),
    /// and (b) a planted junction cannot steer the walk into an arbitrary local tree. Distinct from
    /// follow_symlinks, which governs only whether a symlinked DIRECTORY is descended (and, being
    /// is_symlink-based, does not even catch junctions).
    bool skip_symlinks = false;
    file_type_filter type_filter = file_type_filter::all;  ///< Filter by type
    std::vector<std::string> include_patterns;             ///< Patterns to include (e.g., "*.txt")
    std::vector<std::string> exclude_patterns;             ///< Patterns to exclude
    std::vector<std::string> exclude_dirs;     ///< Directory names to exclude (e.g., ".git")
    std::size_t max_depth = 0;                 ///< Maximum recursion depth (0 = unlimited)
    std::uintmax_t min_file_size = 0;          ///< Minimum file size to include (bytes)
    std::uintmax_t max_file_size = 0;          ///< Maximum file size to include (0 = unlimited)
    bool skip_hidden = false;                  ///< Skip hidden files/directories
    bool calculate_sizes = true;               ///< Calculate file sizes during scan
    scan_callback callback;                    ///< Callback for each found entry
    scan_progress_callback progress_callback;  ///< Progress callback
};

/// @brief High-performance recursive directory scanner
/// @details Filtering, pattern matching, and cooperative cancellation.
/// @warning NOT thread-safe: one scan() call at a time PER INSTANCE. Each scan
///          mutates per-scan instance state (the m_visited_dirs cycle set is a plain
///          unordered_set cleared at scan start and written during recursion; the
///          progress counters are reset per scan), so running two scans concurrently
///          on the same instance is a data race. Use a separate instance per thread.
///          The counters are std::atomic only so a DIFFERENT thread may read live
///          progress while a single scan runs -- not to permit concurrent scans.
class file_scanner {
    // Unit-test seam: exercise the traversal-gate decision (canDescendInto) directly, so the
    // fail-closed refusal to descend into a directory whose canonical identity cannot be
    // resolved is provable without a full scan. The test class lives in the global namespace,
    // so befriend ::FileScannerTests (not sak::FileScannerTests).
    friend class ::FileScannerTests;

public:
    /// @brief Default constructor
    file_scanner() = default;

    /// @brief Scan directory with options
    /// @param root_path Root directory to scan
    /// @param options Scan options
    /// @param stop_token Cancellation token
    /// @return Expected containing statistics or error code
    [[nodiscard]] auto scan(const std::filesystem::path& root_path,
                            const scan_options& options,
                            const std::stop_token& stop_token = {})
        -> std::expected<scan_statistics, error_code>;

    /// @brief Scan directory and collect all matching paths
    /// @param root_path Root directory to scan
    /// @param options Scan options
    /// @param stop_token Cancellation token
    /// @return Expected containing list of paths or error code
    [[nodiscard]] auto scanAndCollect(const std::filesystem::path& root_path,
                                      const scan_options& options,
                                      const std::stop_token& stop_token = {})
        -> std::expected<std::vector<std::filesystem::path>, error_code>;

    /// @brief Simple recursive file listing
    /// @param root_path Root directory to scan
    /// @param recursive Whether to recurse into subdirectories
    /// @return Expected containing list of file paths or error code
    [[nodiscard]] static auto listFiles(const std::filesystem::path& root_path,
                                        bool recursive = true)
        -> std::expected<std::vector<std::filesystem::path>, error_code>;

    /// @brief Find files matching patterns
    /// @param root_path Root directory to search
    /// @param patterns Filename patterns (e.g., "*.txt", "test_*")
    /// @param recursive Whether to recurse into subdirectories
    /// @return Expected containing list of matching paths or error code
    [[nodiscard]] static auto findFiles(const std::filesystem::path& root_path,
                                        const std::vector<std::string>& patterns,
                                        bool recursive = true)
        -> std::expected<std::vector<std::filesystem::path>, error_code>;

private:
    /// @brief Check if entry should be processed based on filters
    /// @param entry Directory entry
    /// @param options Scan options
    /// @param current_depth Current recursion depth
    /// @return True if should process, false if should skip
    [[nodiscard]] static bool shouldProcessEntry(const std::filesystem::directory_entry& entry,
                                                 const scan_options& options,
                                                 std::size_t current_depth) noexcept;

    [[nodiscard]] static bool passesDepthAndVisibility(const std::filesystem::path& path,
                                                       const scan_options& options,
                                                       std::size_t current_depth);

    /// @brief Check file-specific filters (patterns, size limits)
    [[nodiscard]] static bool shouldIncludeFile(const std::filesystem::directory_entry& entry,
                                                const std::filesystem::path& path,
                                                const scan_options& options) noexcept;

    /// @brief Update stats counters and progress for a file entry
    void updateFileStats(const std::filesystem::directory_entry& entry,
                         const scan_options& options,
                         scan_statistics& stats);

    /// @brief Check if path is hidden
    /// @param path Path to check
    /// @return True if hidden
    [[nodiscard]] static bool isHidden(const std::filesystem::path& path) noexcept;

    /// @brief Recursive scan implementation
    /// @param current_path Current directory path
    /// @param options Scan options
    /// @param stats Statistics accumulator
    /// @param current_depth Current recursion depth
    /// @param stop_token Cancellation token
    /// @return Error code if error occurred, success otherwise
    auto scanDirectoryRecursive(const std::filesystem::path& current_path,
                                const scan_options& options,
                                scan_statistics& stats,
                                std::size_t current_depth,
                                const std::stop_token& stop_token)
        -> std::expected<void, error_code>;

    /// @brief Process a single directory entry during recursive scan
    auto processScannedEntry(const std::filesystem::directory_entry& entry,
                             const scan_options& options,
                             scan_statistics& stats,
                             std::size_t current_depth,
                             const std::stop_token& stop_token) -> std::expected<void, error_code>;

    /// @brief Recurse into a subdirectory, handling cancellation and errors
    auto recurseIntoDirectory(const std::filesystem::path& dir_path,
                              const scan_options& options,
                              scan_statistics& stats,
                              std::size_t current_depth,
                              const std::stop_token& stop_token) -> std::expected<void, error_code>;

    /// @brief Decide whether a directory entry may be descended into.
    /// @details Independent of the output type filter (so a files_only scan still
    ///          recurses). Enforces depth/visibility, directory exclusions, the
    ///          follow-symlinks policy (a symlinked directory is not traversed
    ///          unless enabled), and cycle detection when following symlinks.
    ///          When following is enabled and the entry's canonical identity cannot
    ///          be resolved, the descent is REFUSED and stats.errors_encountered is
    ///          incremented -- descending without a cycle identity would drop the
    ///          confinement/loop guard entirely.
    [[nodiscard]] bool canDescendInto(const std::filesystem::directory_entry& entry,
                                      const scan_options& options,
                                      scan_statistics& stats,
                                      std::size_t current_depth,
                                      const canonical_path_resolver& canonical_resolver = {});

    /// @brief Process a single entry with exception handling (nesting reduction)
    auto processEntryWithErrorHandling(const std::filesystem::directory_entry& entry,
                                       const scan_options& options,
                                       scan_statistics& stats,
                                       std::size_t current_depth,
                                       const std::stop_token& stop_token)
        -> std::expected<void, error_code>;

    std::atomic<std::size_t> m_files_processed{0};    ///< Files processed counter
    std::atomic<std::uintmax_t> m_size_processed{0};  ///< Size processed counter
    /// Canonical paths of directories already descended into during the current
    /// scan; used only when follow_symlinks is set, to break symlink cycles.
    std::unordered_set<std::string> m_visited_dirs;
};

}  // namespace sak
