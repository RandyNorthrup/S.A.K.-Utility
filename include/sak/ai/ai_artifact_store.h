// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

/// @file ai_artifact_store.h
/// @brief Where a tool call's files go: the artifacts of the chat the call runs in, or of the
/// Workflows-tab run it runs in. download_file, the offline downloader, take_screenshot and the
/// app actions write through this, never through a chat's ConversationStore directly, so a
/// standalone run (no chat, no session store) keeps its files in its own run folder.
///
/// Both stores hold every folder they write in without following a link or junction, and publish
/// each file as a new name only (an existing name, file or folder, refuses).

namespace sak::ai {

class ConversationStore;
struct AiToolCallContext;

class IAiArtifactStore {
public:
    virtual ~IAiArtifactStore() = default;

    /// An artifact folder (created if absent): "downloads", "screenshots", "reports", or a nested
    /// path under one ("downloads/offline_bundle_..."). Empty, with @p error_message set (may be
    /// null), when it cannot be held or @p subdir leaves the artifacts.
    [[nodiscard]] virtual QString artifactSubdir(const QString& subdir,
                                                 QString* error_message) const = 0;
    /// The folder every artifact folder is under.
    [[nodiscard]] virtual QString artifactRootDirectory(QString* error_message) const = 0;
    /// Publishes @p bytes as the new file @p filename in @p subdir; its path, or empty.
    [[nodiscard]] virtual QString writeArtifactFile(const QString& subdir,
                                                    const QString& filename,
                                                    const QByteArray& bytes,
                                                    QString* error_message) const = 0;
    /// Copies the ordinary file @p source_path in as the new file @p filename in @p subdir.
    [[nodiscard]] virtual QString copyArtifactFile(const QString& subdir,
                                                   const QString& filename,
                                                   const QString& source_path,
                                                   QString* error_message) const = 0;

protected:
    IAiArtifactStore() = default;
    IAiArtifactStore(const IAiArtifactStore&) = default;
    IAiArtifactStore& operator=(const IAiArtifactStore&) = default;
    IAiArtifactStore(IAiArtifactStore&&) = default;
    IAiArtifactStore& operator=(IAiArtifactStore&&) = default;
};

/// A chat's artifacts: its ConversationStore snapshot's own folders, unchanged.
class AiChatArtifactStore final : public IAiArtifactStore {
public:
    /// @p store must not be null.
    explicit AiChatArtifactStore(std::shared_ptr<const ConversationStore> store);

    [[nodiscard]] QString artifactSubdir(const QString& subdir,
                                         QString* error_message) const override;
    [[nodiscard]] QString artifactRootDirectory(QString* error_message) const override;
    [[nodiscard]] QString writeArtifactFile(const QString& subdir,
                                            const QString& filename,
                                            const QByteArray& bytes,
                                            QString* error_message) const override;
    [[nodiscard]] QString copyArtifactFile(const QString& subdir,
                                           const QString& filename,
                                           const QString& source_path,
                                           QString* error_message) const override;

private:
    std::shared_ptr<const ConversationStore> m_store;
};

/// A Workflows-tab run's artifacts: `<root>/<run id>/<subdir>/`. The root must exist (the
/// Workflows engine's run folders, data/flows/runs); the run's folder and the artifact folders
/// below it are created as they are needed, each held as it is opened.
class AiRunArtifactStore final : public IAiArtifactStore {
public:
    AiRunArtifactStore(QString root_directory, QString run_id);

    [[nodiscard]] QString artifactSubdir(const QString& subdir,
                                         QString* error_message) const override;
    [[nodiscard]] QString artifactRootDirectory(QString* error_message) const override;
    [[nodiscard]] QString writeArtifactFile(const QString& subdir,
                                            const QString& filename,
                                            const QByteArray& bytes,
                                            QString* error_message) const override;
    [[nodiscard]] QString copyArtifactFile(const QString& subdir,
                                           const QString& filename,
                                           const QString& source_path,
                                           QString* error_message) const override;

private:
    QString m_root;
    QString m_run_id;
};

/// The store a call's files go to: its own (AiToolCallContext::artifacts) when set, else its
/// chat's (session_store). Null when it has neither.
[[nodiscard]] std::shared_ptr<const IAiArtifactStore> aiToolArtifactStore(
    const AiToolCallContext& context);

}  // namespace sak::ai
