// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_file_io.h
/// @brief The file operations the workflow store makes, each inside a folder held by
/// sak::no_follow::HeldDirectory and never through a link.
///
/// The store lives in the program's data folder, which can be on a drive other accounts can
/// write to while S.A.K. runs elevated. So a file is opened with FILE_FLAG_OPEN_REPARSE_POINT and
/// refused unless it is an ordinary file whose real path is exactly the name inside the held
/// folder; replacement goes through a staged file published by a rename relative to the folder's
/// handle; and the cross-process lock is a file opened without sharing, never a lock file by
/// name.

#include "sak/no_follow_fs.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>

namespace sak::flow {

/// How a read ended.
enum class FlowReadStatus : std::uint8_t {
    Ok,
    Missing,
    Failed,
};

struct FlowFileRead {
    FlowReadStatus status{FlowReadStatus::Failed};
    QByteArray bytes;
    QString error;
};

/// Read the ordinary file @p name in @p directory, refusing a link and anything over
/// @p max_bytes.
[[nodiscard]] FlowFileRead readFlowFile(const no_follow::HeldDirectory& directory,
                                        const QString& name,
                                        qint64 max_bytes);

/// Write @p name in @p directory with @p bytes in one step: readers see the old bytes or the new
/// ones, never a part. @p mode says whether an existing name is replaced or refused.
[[nodiscard]] std::expected<void, QString> writeFlowFile(const no_follow::HeldDirectory& directory,
                                                         const QString& name,
                                                         const QByteArray& bytes,
                                                         no_follow::Publish mode);

/// Append @p lines (each without its newline) to @p name, created when missing, in one write
/// with LF endings. A file whose last line lost its newline gets one first, so a record is never
/// glued to the one before it.
[[nodiscard]] std::expected<void, QString> appendFlowLines(
    const no_follow::HeldDirectory& directory, const QString& name, const QList<QByteArray>& lines);

/// One ordinary file found by listFlowFiles().
struct FlowFileEntry {
    QString name;
    qint64 size{0};
    qint64 modified{0};  ///< last write time, in Windows file-time units
};

/// The ordinary files in @p directory whose names end with @p suffix, sorted by name. Folders
/// and links are left out. More than @p max_files refuses.
[[nodiscard]] std::expected<QList<FlowFileEntry>, QString> listFlowFiles(
    const no_follow::HeldDirectory& directory, const QString& suffix, int max_files);

/// The names of the ordinary folders directly in @p directory, sorted. Links are left out. More
/// than @p max_folders refuses.
[[nodiscard]] std::expected<QStringList, QString> listFlowFolders(
    const no_follow::HeldDirectory& directory, int max_folders);

/// Remove @p name from @p directory (a link there is removed itself, never what it points at).
[[nodiscard]] std::expected<void, QString> removeFlowFile(const no_follow::HeldDirectory& directory,
                                                          const QString& name);

/// Remove the staging files (".<name>.<hex>.sakpart") a killed writer left in @p directory, when
/// older than @p older_than_seconds, so a write in progress is never touched. Returns how many.
[[nodiscard]] int sweepFlowStagingFiles(const no_follow::HeldDirectory& directory,
                                        int older_than_seconds);

/// A lock shared by every thread and process that opens the same lock file: the file is held
/// open with no sharing. Windows releases it when the process ends, however it ends.
class FlowFileLock {
public:
    /// Wait up to @p timeout_ms for the lock file @p name in @p directory.
    [[nodiscard]] static std::expected<FlowFileLock, QString> acquire(
        const no_follow::HeldDirectory& directory, const QString& name, int timeout_ms);

    FlowFileLock(FlowFileLock&&) noexcept = default;
    FlowFileLock& operator=(FlowFileLock&&) noexcept = default;
    FlowFileLock(const FlowFileLock&) = delete;
    FlowFileLock& operator=(const FlowFileLock&) = delete;
    ~FlowFileLock() = default;

private:
    explicit FlowFileLock(no_follow::UniqueHandle handle) : m_handle(std::move(handle)) {}
    no_follow::UniqueHandle m_handle;
};

}  // namespace sak::flow
