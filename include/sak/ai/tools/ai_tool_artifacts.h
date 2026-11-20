// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

#include <optional>

/// @file ai_tool_artifacts.h
/// @brief What the tool families write into a chat's artifacts: a bounded listing of the files a
/// call left in a folder, and the managed staging folder a call works in, published into the
/// chat's artifacts and removed without following a link or junction planted inside it.

namespace sak::ai {

class IAiArtifactStore;

/// The files under @p dir_path, sorted, at most a bounded number; @p truncated (may be null) is
/// set when the walk stopped at that bound, so a partial listing is never read as complete.
[[nodiscard]] QStringList filesUnderDirectory(const QString& dir_path, bool* truncated = nullptr);

/// Removes the staging tree @p root without following a link or junction inside it.
[[nodiscard]] bool removeStagingTreeWithoutFollowingReparse(const QString& root,
                                                            QString* error_message);

/// Copies every file under @p staging_root into @p artifact_subdir of @p store, refusing
/// a redirected entry and a tree over its file bound. Maps each source path to where it landed.
[[nodiscard]] std::optional<QHash<QString, QString>> importManagedArtifactTree(
    const IAiArtifactStore* store,
    const QString& staging_root,
    const QString& artifact_subdir,
    QString* error_message);

}  // namespace sak::ai
