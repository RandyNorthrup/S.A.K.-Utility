// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_runtime.cpp
/// @brief The scoped working directory QtWebEngine's objects are made in (W-D7), with the
///        program's folders as WebHostServices hands them over (sak_web_host.dll links no
///        first-party library with state of its own, R5).

#include "sak/web_host_runtime.h"

#include "sak/web_host_internal.h"

#include <array>

#include <windows.h>

namespace sak::web_host {

namespace {

QString systemDirectory() {
    std::array<wchar_t, MAX_PATH> system{};
    const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    if (length == 0 || length >= system.size()) {
        return {};
    }
    return QString::fromWCharArray(system.data(), static_cast<qsizetype>(length));
}

}  // namespace

std::expected<void, QString> createEngineObjects(
    const WebHostServices& services, const std::function<std::expected<void, QString>()>& create) {
    // Chromium stops in a CHECK during its set-up (breakpoint, exit 0x80000003; Qt WebEngine
    // 6.11.3, Qt6WebEngineCore.dll +0x60558bc on every run) when the working directory is
    // System32, which hardenProcessStart makes it in an elevated run and a scheduled task starts
    // in; elevated or not alike. Only the set-up needs another folder (P0, 2026-11-20): the
    // renderer starts later, under the restored directory, and stays up. SetDllDirectory and
    // SetDefaultDllDirectories stay as hardenProcessStart set them.
    //
    // THE seam of W-D7 is the program's engine_folder: webwd in the run folder, with the run
    // folder's DACL (plus engineFolderReaderAces, none today).
    if (!services.engine_folder) {
        return std::unexpected(
            QStringLiteral("The web host was given no folder to start QtWebEngine in."));
    }
    const auto candidate = services.engine_folder();
    if (!candidate) {
        return std::unexpected(candidate.error());
    }
    // From here the render configuration is fixed for this run (W-D12).
    WebHostRuntime::noteEngineStarting();
    return runInEngineWorkingDirectory(
        *candidate, systemDirectory(), services.child_working_directory, create);
}

}  // namespace sak::web_host
