// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file organizer_worker.cpp
/// @brief Implements the background worker thread for file organization operations

#include "sak/organizer_worker.h"

#include "sak/app_organizer_helpers.h"
#include "sak/format_utils.h"
#include "sak/input_validator.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/path_utils.h"

#include <QFile>
#include <QScopeGuard>
#include <QtGlobal>
#include <QVector>

#include <algorithm>
#include <tuple>

namespace {
constexpr qsizetype kInitialFileReserveCount = 256;

// The three policies handleCollision() actually implements. Anything else is a malformed
// configuration: coercing it into the "rename" default would silently apply a policy the caller
// never asked for (an "overwite" typo would quietly rename instead of overwriting).
bool isKnownCollisionStrategy(const QString& strategy) {
    return strategy == QLatin1String("rename") || strategy == QLatin1String("skip") ||
           strategy == QLatin1String("overwrite");
}

// Fail closed on a configuration that cannot be applied as asked, BEFORE anything is scanned or
// moved. Each of these was previously coerced into a working default: an unknown collision
// strategy became "rename"; a category name became a path component that std::filesystem's
// operator/ resolves OUTSIDE the target (an absolute name REPLACES the target, ".." walks out of
// it, an empty one collapses the destination onto the source and renames the file in place); an
// empty mapping ran to an empty "success"; and a negative preview cap silently meant "unlimited".
// The AI organize/preview ops screen a model-supplied mapping the same way (app_organizer_helpers
// .h) -- this is the independent worker-side layer that covers every other caller too.
std::expected<void, sak::error_code> validateOrganizerConfig(
    const OrganizerWorker::Config& config) {
    if (config.category_mapping.isEmpty()) {
        sak::logError("Organizer refused: the category mapping is empty");
        return std::unexpected(sak::error_code::invalid_configuration);
    }
    for (auto it = config.category_mapping.begin(); it != config.category_mapping.end(); ++it) {
        if (it.key().isEmpty() || !sak::isSafeCategoryName(it.key())) {
            sak::logError("Organizer refused: category '{}' is not a valid subfolder name",
                          it.key().toStdString());
            return std::unexpected(sak::error_code::invalid_configuration);
        }
    }
    if (!isKnownCollisionStrategy(config.collision_strategy)) {
        sak::logError("Organizer refused: unknown collision strategy '{}'",
                      config.collision_strategy.toStdString());
        return std::unexpected(sak::error_code::invalid_configuration);
    }
    if (config.max_preview_files < 0) {
        sak::logError("Organizer refused: negative preview cap {}", config.max_preview_files);
        return std::unexpected(sak::error_code::invalid_configuration);
    }
    return {};
}

// Decide whether the target directory can serve THIS run. A preview is a pure dry run that writes
// NOTHING, so it must not require write access -- otherwise a read-only inspection fails on
// directories the user can fully read (notably folders carrying FILE_ATTRIBUTE_READONLY, which
// Windows sets on many ordinary user folders and does not actually enforce for directories). An
// apply still requires write permission.
std::expected<void, sak::error_code> validateTargetDirectory(
    const OrganizerWorker::Config& config) {
    sak::path_validation_config dir_cfg;
    dir_cfg.must_exist = true;
    dir_cfg.must_be_directory = true;
    dir_cfg.check_read_permission = true;
    dir_cfg.check_write_permission = !config.preview_mode;
    const auto dir_result = sak::input_validator::validatePath(
        std::filesystem::path(config.target_directory.toStdWString()), dir_cfg);
    if (!dir_result) {
        sak::logError("Target directory validation failed: {}", dir_result.error_message);
        return std::unexpected(sak::error_code::invalid_path);
    }
    return {};
}
}  // namespace

// An empty target_directory is not asserted here: execute() validates the path (must_exist +
// must_be_directory) and fails the run with invalid_path, which is the contract.
OrganizerWorker::OrganizerWorker(const Config& config, QObject* parent)
    : WorkerBase(parent), m_config(config) {}

auto OrganizerWorker::execute() -> std::expected<void, sak::error_code> {
    sak::logInfo("Starting directory organization: {}", m_config.target_directory.toStdString());
    m_moved_count = 0;
    m_failed_moves.clear();
    m_plan_truncated = false;
    m_category_folders.clear();
    m_target_folder.reset();

    // Refuse a malformed configuration before touching the filesystem (see
    // validateOrganizerConfig): every field it screens used to fall back to a working default.
    if (const auto config_ok = validateOrganizerConfig(m_config); !config_ok) {
        return std::unexpected(config_ok.error());
    }

    // An apply needs a writable target; a preview deliberately does not.
    if (const auto dir_ok = validateTargetDirectory(m_config); !dir_ok) {
        return std::unexpected(dir_ok.error());
    }

    // Scan directory for files
    auto files_result = scanDirectory();
    if (!files_result) {
        return std::unexpected(files_result.error());
    }

    const auto& files = files_result.value();
    sak::logInfo("Found {} files to organize", files.size());

    // Plan moves for all files
    m_planned_operations.clear();
    const size_t file_count = files.size();
    m_planned_operations.reserve(file_count);

    for (size_t i = 0; i < file_count; ++i) {
        if (checkStop()) {
            return std::unexpected(sak::error_code::operation_cancelled);
        }

        const auto& file = files[i];
        const auto category = categorizeFile(file);

        if (!category.isEmpty()) {
            const auto operation = planMove(file, category);
            m_planned_operations.push_back(operation);
        }

        Q_EMIT fileProgress(static_cast<int>(i + 1),
                            static_cast<int>(files.size()),
                            QString::fromStdWString(file.wstring()));
    }

    sak::logInfo("Planned {} move operations", m_planned_operations.size());

    // If preview mode, emit results and exit
    if (m_config.preview_mode) {
        const QString summary = generatePreviewSummary();
        Q_EMIT previewResults(summary, static_cast<int>(m_planned_operations.size()));
        sak::logInfo("Preview mode complete");
        return {};
    }

    // Execute moves
    return executePlannedMoves();
}

auto OrganizerWorker::executePlannedMoves() -> std::expected<void, sak::error_code> {
    // The folders held for the moves are let go when the run ends, however it ends.
    const auto release_folders = qScopeGuard([this] {
        m_category_folders.clear();
        m_target_folder.reset();
    });
    const size_t op_count = m_planned_operations.size();
    for (size_t i = 0; i < op_count; ++i) {
        if (checkStop()) {
            return std::unexpected(sak::error_code::operation_cancelled);
        }

        const auto& operation = m_planned_operations[i];
        // A file another program has open must not stop the rest. It stays where it is, and the
        // run reports it by name when everything else is done.
        std::ignore = executeMove(operation);

        Q_EMIT fileProgress(static_cast<int>(i + 1),
                            static_cast<int>(m_planned_operations.size()),
                            QString::fromStdWString(operation.source.wstring()));
    }

    if (!m_failed_moves.isEmpty()) {
        const QString failed =
            sak::countOf(m_failed_moves.size(), QStringLiteral("file"), QStringLiteral("files"));
        sak::logError("Organizer could not move {}", failed.toStdString());
        return std::unexpected(sak::error_code::write_error);
    }
    sak::logInfo("Directory organization complete");
    return {};
}

auto OrganizerWorker::scanDirectory()
    -> std::expected<std::vector<std::filesystem::path>, sak::error_code> {
    std::vector<std::filesystem::path> files;
    const std::filesystem::path target_path(m_config.target_directory.toStdWString());

    if (!std::filesystem::exists(target_path)) {
        sak::logError("Target directory does not exist: {}", sak::pathAsUtf8(target_path));
        return std::unexpected(sak::error_code::file_not_found);
    }

    if (!std::filesystem::is_directory(target_path)) {
        sak::logError("Target path is not a directory: {}", sak::pathAsUtf8(target_path));
        return std::unexpected(sak::error_code::invalid_path);
    }

    // Only scan immediate files, not subdirectories
    // Reserve capacity to reduce allocations
    files.reserve(kInitialFileReserveCount);

    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(target_path, ec)) {
        if (checkStop()) {
            return std::unexpected(sak::error_code::operation_cancelled);
        }

        if (entry.is_regular_file()) {
            files.push_back(entry.path());
            // Preview mode bounds peak memory: a model-reachable dry run on a pathological
            // directory (hundreds of thousands of immediate files) must not spike RSS building the
            // file list plus one MoveOperation per file. Stop collecting at the cap and mark the
            // plan truncated so the reported count is an honest lower bound. An apply
            // (preview_mode=false, so max_preview_files unused) stays uncapped -- it must move
            // every matching file.
            if (m_config.preview_mode && m_config.max_preview_files > 0 &&
                files.size() >= static_cast<size_t>(m_config.max_preview_files)) {
                m_plan_truncated = true;
                sak::logInfo("Preview scan capped at {} files", m_config.max_preview_files);
                break;
            }
        }
    }

    if (ec) {
        sak::logError("Filesystem error during scan: {}", ec.message());
        return std::unexpected(sak::error_code::scan_failed);
    }

    return files;
}

auto OrganizerWorker::categorizeFile(const std::filesystem::path& file_path) -> QString {
    const QString extension = QString::fromStdWString(file_path.extension().wstring());
    if (extension.isEmpty()) {
        return {};
    }

    // Remove leading dot and convert to lowercase
    const QString ext_lower =
        (extension.startsWith(QLatin1Char('.')) ? extension.mid(1) : extension).toLower();

    // Find matching category
    for (auto it = m_config.category_mapping.begin(); it != m_config.category_mapping.end(); ++it) {
        const auto& extensions = it.value();
        if (extensions.contains(ext_lower, Qt::CaseInsensitive)) {
            return it.key();
        }
    }

    return {};
}

auto OrganizerWorker::planMove(const std::filesystem::path& file_path, const QString& category)
    -> MoveOperation {
    MoveOperation op;
    op.source = file_path;
    op.category = category;

    // Build destination path
    const std::filesystem::path target_dir(m_config.target_directory.toStdWString());
    const std::filesystem::path category_dir = target_dir / category.toStdWString();
    op.destination = category_dir / file_path.filename();

    // Check for collision
    op.would_overwrite = std::filesystem::exists(op.destination);

    return op;
}

auto OrganizerWorker::categoryFolder(const QString& category)
    -> std::expected<const sak::no_follow::HeldDirectory*, QString> {
    if (const auto found = m_category_folders.find(category); found != m_category_folders.end()) {
        return &found->second;
    }
    // The folder the person picked, opened without following a link, and every category folder
    // below it the same way: a junction planted as (or above) a category folder by another
    // account is refused, never followed. Both stay held for the run, so neither can be swapped.
    if (!m_target_folder) {
        auto target = sak::no_follow::HeldDirectory::open(m_config.target_directory);
        if (!target) {
            return std::unexpected(target.error());
        }
        m_target_folder.emplace(std::move(*target));
    }
    auto folder = m_target_folder->descend(category, m_config.create_subdirectories);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    const auto inserted = m_category_folders.emplace(category, std::move(*folder));
    return &inserted.first->second;
}

auto OrganizerWorker::executeMove(const MoveOperation& operation)
    -> std::expected<void, sak::error_code> {
    // Handle collision. Re-check existence at EXECUTE time, not just the plan-time would_overwrite
    // flag: a file may have appeared at the destination between planning and this move. Only
    // "overwrite" may replace what is there; the rename below refuses otherwise.
    std::filesystem::path final_dest = operation.destination;
    std::error_code exists_ec;
    if (std::filesystem::exists(operation.destination, exists_ec)) {
        final_dest = handleCollision(operation);
    }
    // A "skip" collision resolves back to the source: nothing moves, and it is not counted.
    if (final_dest == operation.source) {
        return {};
    }
    const QString source = QString::fromStdWString(operation.source.wstring());
    const auto failed = [this, &source](const QString& why) {
        sak::logError("Failed to move file {}: {}", source.toStdString(), why.toStdString());
        m_failed_moves.append(QStringLiteral("%1: %2").arg(source, why));
        return std::unexpected(sak::error_code::write_error);
    };
    const auto folder = categoryFolder(operation.category);
    if (!folder) {
        return failed(folder.error());
    }
    // The move is a rename relative to the held category folder's handle (no_follow::moveInto):
    // the file lands in that folder or nowhere. A link at the source moves as a link.
    const auto mode = m_config.collision_strategy == QLatin1String("overwrite")
                          ? sak::no_follow::Publish::ReplaceName
                          : sak::no_follow::Publish::NoReplace;
    const auto moved = sak::no_follow::moveInto(
        source, **folder, QString::fromStdWString(final_dest.filename().wstring()), mode);
    if (!moved) {
        return failed(moved.error());
    }
    ++m_moved_count;
    sak::logInfo("Moved: {} -> {}", sak::pathAsUtf8(operation.source), sak::pathAsUtf8(final_dest));
    return {};
}

auto OrganizerWorker::handleCollision(const MoveOperation& operation) -> std::filesystem::path {
    if (m_config.collision_strategy == "skip") {
        return operation.source;  // Don't move
    }

    if (m_config.collision_strategy == "overwrite") {
        return operation.destination;  // Use original destination
    }

    // Default: rename with counter
    auto dest = operation.destination;
    const auto stem = dest.stem();
    const auto extension = dest.extension();
    const auto parent = dest.parent_path();

    int counter = 1;
    while (std::filesystem::exists(dest)) {
        const auto new_filename = stem.wstring() + L"_" + std::to_wstring(counter) +
                                  extension.wstring();
        dest = parent / new_filename;
        ++counter;
    }

    return dest;
}

auto OrganizerWorker::generatePreviewSummary() -> QString {
    QString summary;
    summary += "Preview Results:\n\n";
    summary += QString("Total files to organize: %1\n\n").arg(m_planned_operations.size());

    QMap<QString, int> category_counts;
    for (const auto& op : m_planned_operations) {
        category_counts[op.category]++;
    }

    summary += "Files by category:\n";
    for (auto it = category_counts.begin(); it != category_counts.end(); ++it) {
        summary +=
            QString("  %1: %2\n")
                .arg(it.key(),
                     sak::countOf(it.value(), QStringLiteral("file"), QStringLiteral("files")));
    }

    const int collisions = static_cast<int>(
        std::count_if(m_planned_operations.begin(), m_planned_operations.end(), [](const auto& op) {
            return op.would_overwrite;
        }));

    if (collisions > 0) {
        summary +=
            QString("\nWarning: %1 would have collisions\n")
                .arg(sak::countOf(collisions, QStringLiteral("file"), QStringLiteral("files")));
    }

    return summary;
}
