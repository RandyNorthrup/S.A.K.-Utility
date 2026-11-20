// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_engine_modules.h
/// @brief Which modules of the web host's glue or of QtWebEngine this process has loaded: the
///        email preview's tests assert none is before the first HTML message (WEB_HOST_PLAN R5).

#pragma once

#include <QString>
#include <QStringList>

#include <windows.h>

#include <tlhelp32.h>

namespace sak::test_support {

/// The glue (sak_web_host.dll) and every Qt6WebEngine*.dll loaded in this process, by file name.
inline QStringList loadedWebEngineModules() {
    QStringList found;
    // A module snapshot fails with ERROR_BAD_LENGTH while the loader changes the module list (a
    // QtWebEngine thread loading a DLL); the documented answer is to ask again.
    constexpr int kSnapshotAttempts = 100;
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < kSnapshotAttempts && snapshot == INVALID_HANDLE_VALUE;
         ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snapshot == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
    }
    if (snapshot == INVALID_HANDLE_VALUE) {
        found << QStringLiteral("(the module list could not be read: %1)").arg(GetLastError());
        return found;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32FirstW(snapshot, &entry); more != FALSE;
         more = Module32NextW(snapshot, &entry)) {
        const QString name = QString::fromWCharArray(entry.szModule);
        if (name.compare(QStringLiteral("sak_web_host.dll"), Qt::CaseInsensitive) == 0 ||
            name.startsWith(QStringLiteral("Qt6WebEngine"), Qt::CaseInsensitive)) {
            found << name;
        }
    }
    CloseHandle(snapshot);
    return found;
}

}  // namespace sak::test_support
