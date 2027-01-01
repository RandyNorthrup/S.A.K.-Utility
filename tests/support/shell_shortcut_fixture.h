// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file shell_shortcut_fixture.h
/// @brief Real .lnk shortcuts, saved by the Windows shell, for tests of code that must treat a
///        shortcut as the small file it is. Qt does not: QFileInfo reports a shortcut's size,
///        existence and type from its TARGET, and isSymLink() is true for it.

#include <QString>

#include <windows.h>

#include <objbase.h>
#include <shlguid.h>
#include <shobjidl.h>

namespace sak::test {

/// Save a shortcut at @p lnkPath pointing at @p target (which should exist when this is called,
/// as when an installer makes it). False on failure.
inline bool saveShellShortcut(const QString& lnkPath, const QString& target) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool saved = false;
    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink,
                                   nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_IShellLinkW,
                                   reinterpret_cast<void**>(&link)))) {
        IPersistFile* file = nullptr;
        if (SUCCEEDED(link->SetPath(reinterpret_cast<LPCWSTR>(target.utf16()))) &&
            SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
            saved = SUCCEEDED(file->Save(reinterpret_cast<LPCWSTR>(lnkPath.utf16()), TRUE));
            file->Release();
        }
        link->Release();
    }
    if (SUCCEEDED(init)) {
        CoUninitialize();
    }
    return saved;
}

}  // namespace sak::test
