// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file own_file_entry.h
/// @brief A file's own directory entry, never what it points at. Qt's QFileInfo takes a .lnk
///        shortcut's existence, type and size from the program it opens (and calls it a symlink),
///        so a shortcut whose program was removed looks absent and one to a big program looks big.
///        Leftover scans and cleanup ask these instead.

#include <QString>

#include <windows.h>

namespace sak {

/// Whether @p path itself is absent. A path Windows cannot answer for (access denied) is not.
[[nodiscard]] inline bool ownEntryAbsent(const QString& path) {
    if (GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16())) != INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

/// Whether @p path itself carries a reparse point of any kind: a symbolic link, junction, mount
/// point, app execution alias, cloud placeholder and the rest. Read without following it. A .lnk
/// shortcut carries none (it is an ordinary file); an absent path is not one.
[[nodiscard]] inline bool ownEntryIsReparsePoint(const QString& path) {
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

/// The size of the file @p path itself, or -1 when it is not a file (absent, or a folder).
[[nodiscard]] inline qint64 ownFileSize(const QString& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(
            reinterpret_cast<LPCWSTR>(path.utf16()), GetFileExInfoStandard, &data) == 0 ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return -1;
    }
    ULARGE_INTEGER size{};
    size.HighPart = data.nFileSizeHigh;
    size.LowPart = data.nFileSizeLow;
    return static_cast<qint64>(size.QuadPart);
}

}  // namespace sak
