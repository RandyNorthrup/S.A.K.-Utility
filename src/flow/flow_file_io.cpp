// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_file_io.h"

#include "sak/logger.h"

#include <QDeadlineTimer>
#include <QThread>

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

#include <windows.h>

namespace sak::flow {

namespace {

/// How long the lock wait sleeps between tries.
constexpr int kLockRetryMs = 10;
constexpr int kMillisecondsPerSecond = 1000;
/// Bits in the low half of a Windows 64-bit size or time.
constexpr unsigned kHighPartShift = 32U;
/// The two backslashes a UNC path starts with.
constexpr qsizetype kUncLeadLength = 2;

/// @p path in its extended form, so a deep data folder is not cut off at MAX_PATH. Held folders
/// name themselves by their real path: "C:\..." or "\\server\share\...".
std::wstring win32Path(const QString& path) {
    if (path.startsWith(QStringLiteral("\\\\?\\"))) {
        return path.toStdWString();
    }
    if (path.startsWith(QStringLiteral("\\\\"))) {
        return (QStringLiteral("\\\\?\\UNC\\") + path.mid(kUncLeadLength)).toStdWString();
    }
    return (QStringLiteral("\\\\?\\") + path).toStdWString();
}

QString win32ErrorText(DWORD error) {
    return QStringLiteral("Windows error %1").arg(error);
}

/// Refuse a handle that is not an ordinary file sitting exactly at @p expected.
std::expected<void, QString> requireOrdinaryFileAt(HANDLE handle, const QString& expected) {
    const std::expected<no_follow::EntryKind, QString> kind = no_follow::entryKindOfHandle(handle);
    if (!kind) {
        return std::unexpected(
            QStringLiteral("Cannot tell what %1 is: %2").arg(expected, kind.error()));
    }
    if (*kind != no_follow::EntryKind::File) {
        return std::unexpected(
            QStringLiteral("%1 is a link or a folder, not a workflow file; it was not opened")
                .arg(expected));
    }
    const QString real = no_follow::finalPathOfHandle(handle);
    if (!no_follow::samePath(real, expected)) {
        return std::unexpected(
            QStringLiteral("%1 was redirected to %2; it was not opened").arg(expected, real));
    }
    return {};
}

std::expected<QByteArray, QString> readAll(HANDLE handle, const QString& path, qint64 max_bytes) {
    LARGE_INTEGER size{};
    if (GetFileSizeEx(handle, &size) == 0) {
        return std::unexpected(QStringLiteral("Cannot read the size of %1: %2")
                                   .arg(path, win32ErrorText(GetLastError())));
    }
    if (size.QuadPart > max_bytes) {
        return std::unexpected(QStringLiteral("%1 is %2 bytes; the limit is %3")
                                   .arg(path)
                                   .arg(size.QuadPart)
                                   .arg(max_bytes));
    }
    QByteArray bytes(static_cast<qsizetype>(size.QuadPart), Qt::Uninitialized);
    qsizetype done = 0;
    while (done < bytes.size()) {
        DWORD got = 0;
        const auto want = static_cast<DWORD>(
            std::min<qsizetype>(bytes.size() - done, std::numeric_limits<DWORD>::max()));
        if (ReadFile(handle, bytes.data() + done, want, &got, nullptr) == 0 || got == 0) {
            return std::unexpected(
                QStringLiteral("Cannot read %1: %2").arg(path, win32ErrorText(GetLastError())));
        }
        done += got;
    }
    return bytes;
}

std::expected<void, QString> writeAll(HANDLE handle, const QByteArray& bytes, const QString& path) {
    qsizetype done = 0;
    while (done < bytes.size()) {
        DWORD wrote = 0;
        const auto want = static_cast<DWORD>(
            std::min<qsizetype>(bytes.size() - done, std::numeric_limits<DWORD>::max()));
        if (WriteFile(handle, bytes.constData() + done, want, &wrote, nullptr) == 0 || wrote == 0) {
            return std::unexpected(
                QStringLiteral("Cannot write %1: %2").arg(path, win32ErrorText(GetLastError())));
        }
        done += wrote;
    }
    if (FlushFileBuffers(handle) == 0) {
        return std::unexpected(
            QStringLiteral("Cannot flush %1: %2").arg(path, win32ErrorText(GetLastError())));
    }
    return {};
}

/// Whether the non-empty file open on @p handle ends with a newline.
std::expected<bool, QString> endsWithNewline(HANDLE handle, const QString& path) {
    LARGE_INTEGER size{};
    if (GetFileSizeEx(handle, &size) == 0) {
        return std::unexpected(QStringLiteral("Cannot read the size of the log %1").arg(path));
    }
    if (size.QuadPart == 0) {
        return true;
    }
    LARGE_INTEGER last{};
    last.QuadPart = size.QuadPart - 1;
    char byte = 0;
    DWORD got = 0;
    if (SetFilePointerEx(handle, last, nullptr, FILE_BEGIN) == 0 ||
        ReadFile(handle, &byte, 1, &got, nullptr) == 0 || got != 1) {
        return std::unexpected(QStringLiteral("Cannot read the end of the log %1").arg(path));
    }
    return byte == '\n';
}

qint64 fileTime(const FILETIME& time) {
    return static_cast<qint64>((static_cast<quint64>(time.dwHighDateTime) << kHighPartShift) |
                               time.dwLowDateTime);
}

qint64 fileSize(const WIN32_FIND_DATAW& data) {
    return static_cast<qint64>((static_cast<quint64>(data.nFileSizeHigh) << kHighPartShift) |
                               data.nFileSizeLow);
}

}  // namespace

FlowFileRead readFlowFile(const no_follow::HeldDirectory& directory,
                          const QString& name,
                          qint64 max_bytes) {
    const QString path = directory.filePath(name);
    const no_follow::UniqueHandle handle(CreateFileW(win32Path(path).c_str(),
                                                     GENERIC_READ,
                                                     FILE_SHARE_READ | FILE_SHARE_DELETE,
                                                     nullptr,
                                                     OPEN_EXISTING,
                                                     FILE_FLAG_OPEN_REPARSE_POINT,
                                                     nullptr));
    if (!handle.valid()) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) {
            return {.status = FlowReadStatus::Missing, .bytes = {}, .error = {}};
        }
        return {
            .status = FlowReadStatus::Failed,
            .bytes = {},
            .error = QStringLiteral("Cannot open %1: %2").arg(path, win32ErrorText(error)),
        };
    }
    if (auto where = requireOrdinaryFileAt(handle.get(), path); !where) {
        return {.status = FlowReadStatus::Failed, .bytes = {}, .error = where.error()};
    }
    std::expected<QByteArray, QString> bytes = readAll(handle.get(), path, max_bytes);
    if (!bytes) {
        return {.status = FlowReadStatus::Failed, .bytes = {}, .error = bytes.error()};
    }
    return {.status = FlowReadStatus::Ok, .bytes = std::move(*bytes), .error = {}};
}

std::expected<void, QString> writeFlowFile(const no_follow::HeldDirectory& directory,
                                           const QString& name,
                                           const QByteArray& bytes,
                                           no_follow::Publish mode) {
    std::expected<no_follow::StagedFile, QString> staged = no_follow::StagedFile::create(directory,
                                                                                         name);
    if (!staged) {
        return std::unexpected(staged.error());
    }
    QFile& device = staged->device();
    if (device.write(bytes) != bytes.size() || !device.flush()) {
        return std::unexpected(
            QStringLiteral("Cannot write %1: %2").arg(staged->finalPath(), device.errorString()));
    }
    return staged->publish(mode);
}

std::expected<void, QString> appendFlowLines(const no_follow::HeldDirectory& directory,
                                             const QString& name,
                                             const QList<QByteArray>& lines) {
    QByteArray data;
    for (const QByteArray& line : lines) {
        data += line;
        data += '\n';
    }
    if (data.isEmpty()) {
        return {};
    }
    const QString path = directory.filePath(name);
    const no_follow::UniqueHandle handle(
        CreateFileW(win32Path(path).c_str(),
                    FILE_APPEND_DATA | FILE_READ_DATA | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ,
                    nullptr,
                    OPEN_ALWAYS,
                    FILE_FLAG_OPEN_REPARSE_POINT,
                    nullptr));
    if (!handle.valid()) {
        return std::unexpected(
            QStringLiteral("Cannot open the log %1: %2").arg(path, win32ErrorText(GetLastError())));
    }
    if (auto where = requireOrdinaryFileAt(handle.get(), path); !where) {
        return std::unexpected(where.error());
    }
    const std::expected<bool, QString> newline = endsWithNewline(handle.get(), path);
    if (!newline) {
        return std::unexpected(newline.error());
    }
    if (!*newline) {
        data.prepend('\n');
    }
    return writeAll(handle.get(), data, path);
}

std::expected<QList<FlowFileEntry>, QString> listFlowFiles(
    const no_follow::HeldDirectory& directory, const QString& suffix, int max_files) {
    const QString pattern = directory.filePath(QStringLiteral("*") + suffix);
    WIN32_FIND_DATAW data{};
    auto* const find = FindFirstFileExW(win32Path(pattern).c_str(),
                                        FindExInfoBasic,
                                        &data,
                                        FindExSearchNameMatch,
                                        nullptr,
                                        FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) {
            return QList<FlowFileEntry>();
        }
        return std::unexpected(
            QStringLiteral("Cannot list %1: %2").arg(directory.path(), win32ErrorText(error)));
    }
    QList<FlowFileEntry> names;
    bool too_many = false;
    // FindFirstFileExW already holds the first entry; each pass asks for the next one unless the
    // folder already holds too many.
    for (bool more = true; more; more = !too_many && FindNextFileW(find, &data) != 0) {
        const bool skip = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
                          (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        const QString found = QString::fromWCharArray(data.cFileName);
        if (!skip && found.endsWith(suffix, Qt::CaseInsensitive)) {
            too_many = names.size() >= max_files;
            names.append({
                .name = found,
                .size = fileSize(data),
                .modified = fileTime(data.ftLastWriteTime),
            });
        }
    }
    FindClose(find);
    if (too_many) {
        return std::unexpected(QStringLiteral("%1 holds more than %2 workflow files")
                                   .arg(directory.path())
                                   .arg(max_files));
    }
    std::ranges::sort(names, [](const FlowFileEntry& left, const FlowFileEntry& right) {
        return left.name < right.name;
    });
    return names;
}

std::expected<QStringList, QString> listFlowFolders(const no_follow::HeldDirectory& directory,
                                                    int max_folders) {
    WIN32_FIND_DATAW data{};
    auto* const find = FindFirstFileExW(win32Path(directory.filePath(QStringLiteral("*"))).c_str(),
                                        FindExInfoBasic,
                                        &data,
                                        FindExSearchLimitToDirectories,
                                        nullptr,
                                        FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        return std::unexpected(QStringLiteral("Cannot list the folders of %1: %2")
                                   .arg(directory.path(), win32ErrorText(GetLastError())));
    }
    QStringList names;
    bool too_many = false;
    // FindFirstFileExW already holds the first entry; each pass asks for the next one unless the
    // folder already holds too many.
    for (bool more = true; more; more = !too_many && FindNextFileW(find, &data) != 0) {
        const QString found = QString::fromWCharArray(data.cFileName);
        const bool folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                            (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
        if (folder && found != QLatin1String(".") && found != QLatin1String("..")) {
            too_many = names.size() >= max_folders;
            names.append(found);
        }
    }
    FindClose(find);
    if (too_many) {
        return std::unexpected(
            QStringLiteral("%1 holds more than %2 folders").arg(directory.path()).arg(max_folders));
    }
    names.sort();
    return names;
}

std::expected<void, QString> removeFlowFile(const no_follow::HeldDirectory& directory,
                                            const QString& name) {
    return no_follow::removeTree(directory.filePath(name));
}

int sweepFlowStagingFiles(const no_follow::HeldDirectory& directory, int older_than_seconds) {
    constexpr int kMaxStagingFiles = 1000;
    constexpr qint64 kFileTimeUnitsPerSecond = 10'000'000;
    const std::expected<QList<FlowFileEntry>, QString> staged =
        listFlowFiles(directory, QStringLiteral(".sakpart"), kMaxStagingFiles);
    if (!staged) {
        sak::logWarning("Workflow staging sweep skipped: {}", staged.error().toStdString());
        return 0;
    }
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const qint64 cutoff = fileTime(now) - (qint64{older_than_seconds} * kFileTimeUnitsPerSecond);
    int removed = 0;
    for (const FlowFileEntry& entry : *staged) {
        if (entry.name.startsWith(u'.') && entry.modified < cutoff &&
            removeFlowFile(directory, entry.name)) {
            ++removed;
        }
    }
    return removed;
}

std::expected<FlowFileLock, QString> FlowFileLock::acquire(
    const no_follow::HeldDirectory& directory, const QString& name, int timeout_ms) {
    const QString path = directory.filePath(name);
    const QDeadlineTimer deadline(timeout_ms);
    while (true) {
        no_follow::UniqueHandle handle(CreateFileW(win32Path(path).c_str(),
                                                   GENERIC_READ | GENERIC_WRITE,
                                                   0,
                                                   nullptr,
                                                   OPEN_ALWAYS,
                                                   FILE_FLAG_OPEN_REPARSE_POINT,
                                                   nullptr));
        if (handle.valid()) {
            if (auto where = requireOrdinaryFileAt(handle.get(), path); !where) {
                return std::unexpected(where.error());
            }
            return FlowFileLock(std::move(handle));
        }
        const DWORD error = GetLastError();
        if (error != ERROR_SHARING_VIOLATION) {
            return std::unexpected(QStringLiteral("Cannot open the workflow lock %1: %2")
                                       .arg(path, win32ErrorText(error)));
        }
        if (deadline.hasExpired()) {
            return std::unexpected(
                QStringLiteral("Another S.A.K. window held the workflow lock %1 for more than %2 "
                               "seconds")
                    .arg(path)
                    .arg(timeout_ms / kMillisecondsPerSecond));
        }
        QThread::msleep(kLockRetryMs);
    }
}

}  // namespace sak::flow
