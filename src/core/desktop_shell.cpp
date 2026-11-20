// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/desktop_shell.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>

// WIN32_LEAN_AND_MEAN leaves COM out of windows.h: ole2.h and shlobj.h come before the shell's
// automation headers (exdisp.h names its interfaces with COM's `interface` keyword), so this
// order is kept by hand.
// clang-format off
#include <ole2.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <wrl/client.h>
// clang-format on

namespace sak {

namespace {

using Microsoft::WRL::ComPtr;

/// An HRESULT as text: eight hexadecimal digits.
constexpr int kHresultHexDigits = 8;
constexpr int kHexBase = 16;

[[nodiscard]] QString hresultText(const char* step, HRESULT result) {
    return QStringLiteral("%1 failed, 0x%2")
        .arg(QLatin1StringView(step))
        .arg(static_cast<quint32>(result), kHresultHexDigits, kHexBase, QLatin1Char('0'));
}

/// The desktop window's dispatch from the shell windows (IShellWindows::FindWindowSW).
[[nodiscard]] std::expected<ComPtr<IDispatch>, QString> desktopWindow() {
    ComPtr<IShellWindows> windows;
    HRESULT result =
        CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    if (FAILED(result)) {
        return std::unexpected(hresultText("Finding the desktop shell", result));
    }
    VARIANT location{};
    VariantInit(&location);
    VARIANT root{};
    VariantInit(&root);
    LONG window = 0;
    ComPtr<IDispatch> desktop;
    result =
        windows->FindWindowSW(&location, &root, SWC_DESKTOP, &window, SWFO_NEEDDISPATCH, &desktop);
    if (result != S_OK || desktop.Get() == nullptr) {
        return std::unexpected(hresultText("Finding the desktop window", result));
    }
    return desktop;
}

/// The desktop's folder view, as Raymond Chen's "launch an unelevated process from an elevated
/// one" walks to it: the desktop window -> its top-level browser -> its view -> the shell.
[[nodiscard]] std::expected<ComPtr<IShellDispatch2>, QString> desktopShellDispatch() {
    auto desktop = desktopWindow();
    if (!desktop) {
        return std::unexpected(desktop.error());
    }
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background;
    ComPtr<IShellFolderViewDual> folder_view;
    ComPtr<IDispatch> application;
    ComPtr<IShellDispatch2> shell;
    // Each step runs only while every earlier one succeeded; the first failure is reported.
    HRESULT result = desktop->As(&services);
    if (SUCCEEDED(result)) {
        result = services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser));
    }
    if (SUCCEEDED(result)) {
        result = browser->QueryActiveShellView(&view);
    }
    if (SUCCEEDED(result)) {
        result = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background));
    }
    if (SUCCEEDED(result)) {
        result = background.As(&folder_view);
    }
    if (SUCCEEDED(result)) {
        result = folder_view->get_Application(&application);
    }
    if (SUCCEEDED(result)) {
        result = application.As(&shell);
    }
    if (FAILED(result)) {
        return std::unexpected(hresultText("Reaching the desktop shell", result));
    }
    return shell;
}

/// COM for this thread for one call: S_FALSE (already initialised) and RPC_E_CHANGED_MODE (the
/// thread is already in another apartment) both leave COM usable.
class ComScope {
public:
    ComScope() : m_result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(m_result)) {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    ComScope(ComScope&&) = delete;
    ComScope& operator=(ComScope&&) = delete;
    [[nodiscard]] bool usable() const {
        return SUCCEEDED(m_result) || m_result == RPC_E_CHANGED_MODE;
    }
    [[nodiscard]] HRESULT result() const { return m_result; }

private:
    HRESULT m_result;
};

}  // namespace

std::expected<void, QString> desktopShellExecute(const QString& target,
                                                 const QString& command_line,
                                                 const QString& out_of_memory) {
    const ComScope com;
    if (!com.usable()) {
        return std::unexpected(hresultText("Starting COM", com.result()));
    }
    auto shell = desktopShellDispatch();
    if (!shell) {
        return std::unexpected(shell.error());
    }
    BSTR file = SysAllocString(target.toStdWString().c_str());
    if (file == nullptr) {
        return std::unexpected(out_of_memory);
    }
    VARIANT arguments{};
    VariantInit(&arguments);
    if (!command_line.isEmpty()) {
        arguments.vt = VT_BSTR;
        arguments.bstrVal = SysAllocString(command_line.toStdWString().c_str());
    }
    VARIANT directory{};
    VariantInit(&directory);
    VARIANT operation{};
    VariantInit(&operation);
    operation.vt = VT_BSTR;
    operation.bstrVal = SysAllocString(L"open");
    VARIANT show{};
    VariantInit(&show);
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    // shellapi.h's ShellExecute macro (ShellExecuteW) would rename IShellDispatch2's own method,
    // which shldisp.h declared before that macro existed: undefined for this one call.
#pragma push_macro("ShellExecute")
#undef ShellExecute
    const HRESULT result = (*shell)->ShellExecute(file, arguments, directory, operation, show);
#pragma pop_macro("ShellExecute")
    VariantClear(&operation);
    VariantClear(&arguments);
    SysFreeString(file);
    if (FAILED(result)) {
        return std::unexpected(hresultText("The desktop shell's ShellExecute", result));
    }
    return {};
}

std::expected<void, QString> openPathThroughDesktopShell(const QString& path) {
    if (path.isEmpty()) {
        return std::unexpected(QStringLiteral("No file or folder was named to open"));
    }
    return desktopShellExecute(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()),
                               QString(),
                               QStringLiteral("Out of memory for the path to open"));
}

std::expected<void, QString> openUrlThroughDesktopShell(const QUrl& url) {
    return desktopShellExecute(url.toString(QUrl::FullyEncoded),
                               QString(),
                               QStringLiteral("Out of memory for the address to open"));
}

}  // namespace sak
