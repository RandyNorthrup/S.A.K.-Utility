// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_tool_artifacts.h"

#include "sak/ai/ai_artifact_store.h"
#include "sak/app_action_guards.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace sak::ai {

namespace {

// Bound on how many files one artifact enumeration walks. The directory can be chosen
// by the model, so an unbounded recursive walk (and the sort that follows it) could
// exhaust memory inside a tool call; the walk stops at the cap and reports truncation
// so the caller never presents a partial listing as a complete one.
constexpr int kMaxEnumeratedArtifactFiles = 5000;

constexpr int kManagedArtifactImportMaxFiles = 4096;

bool removeStagingDirectoryContents(const QString& directory, QString* error_message);

bool removeStagingEntry(const QFileInfo& info, QString* error_message) {
    const QString path = info.absoluteFilePath();
    bool removed = false;
    const bool redirected = info.isSymLink() || sak::pathReparseUnsafe(path);
    if (redirected) {
        removed = info.isDir() ? QDir().rmdir(path) : QFile::remove(path);
    } else if (info.isDir()) {
        removed = removeStagingDirectoryContents(path, error_message) && QDir().rmdir(path);
    } else {
        removed = QFile::remove(path);
    }
    if (!removed && QFileInfo::exists(path) && error_message != nullptr) {
        *error_message = QStringLiteral("Could not safely remove staging entry: %1").arg(path);
    }
    return removed || !QFileInfo::exists(path);
}

bool removeStagingDirectoryContents(const QString& directory, QString* error_message) {
    const QFileInfoList entries =
        QDir(directory).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
    return std::ranges::all_of(entries, [error_message](const QFileInfo& info) {
        return removeStagingEntry(info, error_message);
    });
}

std::optional<QStringList> stagedArtifactSources(const QString& staging_root,
                                                 QString* error_message) {
    QStringList sources;
    QDirIterator iterator(staging_root,
                          QDir::AllEntries | QDir::NoDotAndDotDot,
                          QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString path = iterator.next();
        const QFileInfo info = iterator.fileInfo();
        if (info.isSymLink() || sak::pathReparseUnsafe(path)) {
            if (error_message != nullptr) {
                *error_message =
                    QStringLiteral("Refusing redirected staged artifact: %1").arg(path);
            }
            return std::nullopt;
        }
        if (!info.isFile()) {
            continue;
        }
        if (sources.size() >= kManagedArtifactImportMaxFiles) {
            if (error_message != nullptr) {
                *error_message = QStringLiteral("Managed artifact import exceeds %1 files")
                                     .arg(kManagedArtifactImportMaxFiles);
            }
            return std::nullopt;
        }
        sources.append(info.absoluteFilePath());
    }
    std::ranges::sort(sources);
    return sources;
}

std::optional<QHash<QString, QString>> publishStagedSources(const IAiArtifactStore* store,
                                                            const QString& staging_root,
                                                            const QString& artifact_subdir,
                                                            const QStringList& sources,
                                                            QString* error_message) {
    QHash<QString, QString> published;
    const QDir staging(staging_root);
    for (const QString& source : sources) {
        const QString relative = QDir::cleanPath(staging.relativeFilePath(source));
        const QFileInfo relative_info(relative);
        const QString parent = relative_info.path() == QLatin1String(".")
                                   ? artifact_subdir
                                   : artifact_subdir + QLatin1Char('/') + relative_info.path();
        const QString target =
            store->copyArtifactFile(parent, relative_info.fileName(), source, error_message);
        if (target.isEmpty()) {
            return std::nullopt;
        }
        published.insert(QDir::cleanPath(source), target);
    }
    return published;
}

}  // namespace

QStringList filesUnderDirectory(const QString& dir_path, bool* truncated) {
    QStringList files;
    if (truncated != nullptr) {
        *truncated = false;
    }
    QDirIterator iter(dir_path, QDir::Files, QDirIterator::Subdirectories);
    while (iter.hasNext()) {
        if (files.size() >= kMaxEnumeratedArtifactFiles) {
            if (truncated != nullptr) {
                *truncated = true;
            }
            break;
        }
        files.append(QDir::toNativeSeparators(iter.next()));
    }
    files.sort(Qt::CaseInsensitive);
    return files;
}

bool removeStagingTreeWithoutFollowingReparse(const QString& root, QString* error_message) {
    if (!removeStagingDirectoryContents(root, error_message)) {
        return false;
    }
    if (!QDir().rmdir(root) && QDir(root).exists()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Could not safely remove staging root: %1").arg(root);
        }
        return false;
    }
    return true;
}

std::optional<QHash<QString, QString>> importManagedArtifactTree(const IAiArtifactStore* store,
                                                                 const QString& staging_root,
                                                                 const QString& artifact_subdir,
                                                                 QString* error_message) {
    if (store == nullptr || staging_root.isEmpty() || artifact_subdir.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Managed artifact import is not configured");
        }
        return std::nullopt;
    }
    const auto sources = stagedArtifactSources(staging_root, error_message);
    return sources
               ? publishStagedSources(store, staging_root, artifact_subdir, *sources, error_message)
               : std::nullopt;
}

}  // namespace sak::ai
