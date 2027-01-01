// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace sak::no_follow {
class HeldDirectory;
}  // namespace sak::no_follow

namespace sak::ai::detail {

/// @brief Limits and names for one AI store's directory-backed file format.
struct StoreFileLoadPolicy {
    QString store_name;
    QString file_extension;
    QString file_type_name;
    qint64 max_file_bytes{0};
    int max_files{0};
};

/// @brief Test-only race hooks invoked around native file open and read operations.
struct StoreFileLoadHooks {
    std::function<void(const QString&)> before_file_open;
    std::function<void(const QString&)> before_file_read;
    /// Before each child directory is opened (a load, or a pin component), with its path.
    std::function<void(const QString&)> before_child_open;
    /// writePinnedStoreFile only: with the staging file's path, once no_follow::StagedFile has
    /// created it (CREATE_NEW under a random name) and before any byte is written to it.
    std::function<void(const QString&)> before_leaf_temp_open;
    /// writePinnedStoreFile only: with the final path, just before the no-replace publish.
    std::function<void(const QString&)> before_leaf_publish;
};

using StoreFileConsumer = std::function<bool(const QString&, const QByteArray&)>;

/// @brief Enumerate and read one Qt-resource or native AI store directory.
/// @details Native paths are opened and verified by handle. Linked directories and files,
///          files whose realized parent differs from the opened directory, unstable reads,
///          oversized files, and over-broad directories are refused. Qt resources retain QFile
///          loading because they are not native filesystem objects.
[[nodiscard]] bool loadStoreDirectoryFiles(const QString& directory,
                                           const StoreFileLoadPolicy& policy,
                                           const StoreFileLoadHooks& hooks,
                                           const StoreFileConsumer& consume,
                                           QStringList* errors);

/// @brief Policy for `<root>/<child>/<fixed file>` stores such as AI session manifests.
struct StoreChildFileLoadPolicy {
    QString store_name;
    QString child_type_name;
    QString file_name;
    qint64 max_file_bytes{0};
    /// How many children are loaded. With max_enumerated_child_directories unset, more
    /// children than this refuses the whole enumeration.
    int max_child_directories{0};
    /// When set (it must be >= max_child_directories), up to this many children are
    /// enumerated and only the max_child_directories most recently written ones (by the child
    /// directory's last-write time) are loaded; more than this many still refuses.
    int max_enumerated_child_directories{0};
};

enum class StoreChildFileLoadResult {
    Loaded,
    Missing,
    Refused,
};

using StoreChildFileConsumer =
    std::function<bool(const QString&, const QString&, const QByteArray&)>;

struct StoreChildFileLoadOptions {
    StoreChildFileLoadPolicy policy;
    StoreFileLoadHooks hooks;
    StoreChildFileConsumer consume;
    /// When set, held around each child's fixed file (its open, read and consume) and released
    /// between children, never across a whole enumeration: ConversationStore's manifest lock, so
    /// no manifest is replaced while a handle has it open, and a write waits for one file at most.
    /// The hooks and the consumer then run under it.
    QMutex* file_lock{nullptr};
};

/// @brief Enumerate bounded direct child directories and load one fixed file from each.
/// @details Missing fixed files are ignored because a child without that file is not a record.
///          Any identity, reparse, cap, read, or consumer error refuses the whole enumeration.
[[nodiscard]] bool loadStoreChildDirectoryFiles(const QString& root_directory,
                                                const StoreChildFileLoadOptions& options,
                                                QStringList* errors);

/// @brief Load one `<root>/<child>/<fixed file>` record through pinned parent handles.
[[nodiscard]] StoreChildFileLoadResult loadStoreChildDirectoryFile(
    const QString& root_directory,
    const QString& child_name,
    const StoreChildFileLoadOptions& options,
    QStringList* errors);

/// @brief Lifetime pin for one verified native store directory: a sak::no_follow::HeldDirectory,
///        shared so the pin can be cached and copied. While any copy lives, neither the directory
///        nor any folder above it can be renamed, replaced or removed (it is held without
///        FILE_SHARE_DELETE).
class StoreDirectoryPin {
public:
    StoreDirectoryPin() = default;
    [[nodiscard]] bool valid() const { return !m_path.isEmpty() && m_directory != nullptr; }
    /// The held directory's real path, '/' separated.
    [[nodiscard]] QString path() const { return m_path; }

private:
    explicit StoreDirectoryPin(std::shared_ptr<const no_follow::HeldDirectory> directory);

    QString m_path;
    std::shared_ptr<const no_follow::HeldDirectory> m_directory;

    friend StoreDirectoryPin pinOrCreateStoreDirectory(const QString& /*root_directory*/,
                                                       const QStringList& /*components*/,
                                                       int /*required_component_count*/,
                                                       const StoreFileLoadHooks& /*hooks*/,
                                                       QString* /*error_message*/);
    friend QString writePinnedStoreFile(const StoreDirectoryPin& /*directory*/,
                                        const QString& /*filename*/,
                                        const QByteArray& /*bytes*/,
                                        const StoreFileLoadHooks& /*hooks*/,
                                        QString* /*error_message*/);
    friend QString copyPinnedStoreFile(const StoreDirectoryPin& /*directory*/,
                                       const QString& /*filename*/,
                                       const QString& /*source_path*/,
                                       QString* /*error_message*/);
};

/// @brief Hold @p root_directory with sak::app_paths::holdFolder (a missing root is refused, not
///        created; holdFolder itself makes "data" and the folder directly under it) and walk its
///        direct child @p components with sak::no_follow::HeldDirectory::child.
/// @param required_component_count Leading components that must already exist; later components
///        are created if absent. Each component is checked as it is opened: a link is refused.
///        A component ending in '.' or ' ', or naming a DOS device, is refused.
[[nodiscard]] StoreDirectoryPin pinOrCreateStoreDirectory(const QString& root_directory,
                                                          const QStringList& components,
                                                          int required_component_count,
                                                          const StoreFileLoadHooks& hooks,
                                                          QString* error_message);

/// @brief Atomically publish one new direct-child file under a retained directory pin.
/// @details A no_follow::StagedFile in the held directory, published with Publish::NoReplace:
///          a name that is already taken (a file, a folder, a junction, a dangling link) refuses
///          and is left untouched. A @p filename ending in '.' or ' ', or naming a DOS device
///          (CON, NUL.txt, COM1 ...), is refused. Returns the published path, '/' separated.
[[nodiscard]] QString writePinnedStoreFile(const StoreDirectoryPin& directory,
                                           const QString& filename,
                                           const QByteArray& bytes,
                                           const StoreFileLoadHooks& hooks,
                                           QString* error_message);
/// @brief Copy @p source_path into the pinned directory with no_follow::copyFileInto and
///        Publish::NoReplace, under the same @p filename rules as writePinnedStoreFile.
/// @details The source NAME must be an ordinary file (no_follow::entryKind): a link, a folder or
///          a missing name at @p source_path is refused before anything is read. The folders
///          above the source are not held, and CopyFileExW opens the path again, so a folder
///          above it swapped for a junction between the check and the copy is not caught.
[[nodiscard]] QString copyPinnedStoreFile(const StoreDirectoryPin& directory,
                                          const QString& filename,
                                          const QString& source_path,
                                          QString* error_message);

}  // namespace sak::ai::detail
