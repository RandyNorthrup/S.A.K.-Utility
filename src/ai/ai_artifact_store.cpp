// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_artifact_store.h"

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_store_file_loader.h"
#include "sak/ai/ai_tool_call_context.h"

#include <QDir>
#include <QStringList>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

void setError(QString* error_message, const QString& text) {
    if (error_message != nullptr) {
        *error_message = text;
    }
}

/// @p subdir as folder components under the run's folder: relative, and no component that is
/// empty, ".", "..", or names a drive or a stream (":").
std::optional<QStringList> subdirComponents(const QString& subdir, QString* error_message) {
    const QString normalized = QDir::fromNativeSeparators(subdir.trimmed());
    const QString refusal =
        QStringLiteral("Artifact subdir escapes the run's artifacts: %1").arg(subdir);
    if (normalized.isEmpty() || QDir::isAbsolutePath(normalized)) {
        setError(error_message, refusal);
        return std::nullopt;
    }
    QStringList components = normalized.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const QString& component : components) {
        if (component.isEmpty() || component == QLatin1String(".") ||
            component == QLatin1String("..") || component.contains(QLatin1Char(':'))) {
            setError(error_message, refusal);
            return std::nullopt;
        }
    }
    return components;
}

/// The run id as one folder name: not empty, no separator, no ".", "..", or ":".
bool runIdIsOneFolder(const QString& run_id) {
    return !run_id.isEmpty() && run_id != QLatin1String(".") && run_id != QLatin1String("..") &&
           !run_id.contains(QLatin1Char('/')) && !run_id.contains(QLatin1Char('\\')) &&
           !run_id.contains(QLatin1Char(':'));
}

/// `<root>/<run id>[/<subdir>]`, created as needed and held; invalid (with @p error_message set)
/// when the run id or @p subdir is refused or a folder cannot be held. No @p subdir: the run's own
/// folder.
detail::StoreDirectoryPin pinRunFolder(const QString& root,
                                       const QString& run_id,
                                       const std::optional<QString>& subdir,
                                       QString* error_message) {
    if (!runIdIsOneFolder(run_id)) {
        setError(error_message,
                 QStringLiteral("The run id is not one folder name: %1").arg(run_id));
        return {};
    }
    QStringList components{run_id};
    if (subdir) {
        const std::optional<QStringList> nested = subdirComponents(*subdir, error_message);
        if (!nested) {
            return {};
        }
        components.append(*nested);
    }
    return detail::pinOrCreateStoreDirectory(
        root, components, 0, detail::StoreFileLoadHooks(), error_message);
}

}  // namespace

// ======================================================================
// AiChatArtifactStore
// ======================================================================

AiChatArtifactStore::AiChatArtifactStore(std::shared_ptr<const ConversationStore> store)
    : m_store(std::move(store)) {}

QString AiChatArtifactStore::artifactSubdir(const QString& subdir, QString* error_message) const {
    return m_store->artifactSubdir(subdir, error_message);
}

QString AiChatArtifactStore::artifactRootDirectory(QString* error_message) const {
    return m_store->artifactRootDirectory(error_message);
}

QString AiChatArtifactStore::writeArtifactFile(const QString& subdir,
                                               const QString& filename,
                                               const QByteArray& bytes,
                                               QString* error_message) const {
    return m_store->writeArtifactFile(subdir, filename, bytes, error_message);
}

QString AiChatArtifactStore::copyArtifactFile(const QString& subdir,
                                              const QString& filename,
                                              const QString& source_path,
                                              QString* error_message) const {
    return m_store->copyArtifactFile(subdir, filename, source_path, error_message);
}

// ======================================================================
// AiRunArtifactStore
// ======================================================================

AiRunArtifactStore::AiRunArtifactStore(QString root_directory, QString run_id)
    : m_root(std::move(root_directory)), m_run_id(std::move(run_id)) {}

QString AiRunArtifactStore::artifactRootDirectory(QString* error_message) const {
    return pinRunFolder(m_root, m_run_id, std::nullopt, error_message).path();
}

QString AiRunArtifactStore::artifactSubdir(const QString& subdir, QString* error_message) const {
    return pinRunFolder(m_root, m_run_id, subdir, error_message).path();
}

QString AiRunArtifactStore::writeArtifactFile(const QString& subdir,
                                              const QString& filename,
                                              const QByteArray& bytes,
                                              QString* error_message) const {
    const detail::StoreDirectoryPin folder = pinRunFolder(m_root, m_run_id, subdir, error_message);
    if (!folder.valid()) {
        return {};
    }
    return detail::writePinnedStoreFile(
        folder, filename, bytes, detail::StoreFileLoadHooks(), error_message);
}

QString AiRunArtifactStore::copyArtifactFile(const QString& subdir,
                                             const QString& filename,
                                             const QString& source_path,
                                             QString* error_message) const {
    const detail::StoreDirectoryPin folder = pinRunFolder(m_root, m_run_id, subdir, error_message);
    if (!folder.valid()) {
        return {};
    }
    return detail::copyPinnedStoreFile(folder, filename, source_path, error_message);
}

std::shared_ptr<const IAiArtifactStore> aiToolArtifactStore(const AiToolCallContext& context) {
    if (context.artifacts) {
        return context.artifacts;
    }
    if (context.session_store) {
        return std::make_shared<const AiChatArtifactStore>(context.session_store);
    }
    return {};
}

}  // namespace sak::ai
