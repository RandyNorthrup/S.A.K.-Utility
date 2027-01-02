// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_loader.cpp
/// @brief Whether the delay-loaded web host (sak_web_host.dll and everything it imports, Qt
///        WebEngine included) can be loaded, asked once, without crashing when it cannot (R5).
///
/// Compiled into each module that delay-loads sak_web_host.dll (the program and the page tests,
/// through sak_link_web_host), never into the policy DLL: the delay-load helper resolves imports
/// of the module it is linked into. A missing or damaged file makes the helper raise a structured
/// exception (VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND) and kin); here it is
/// caught, so the view says plainly that files are missing instead of the program stopping.

#include "sak/web_host_loader.h"

#include "sak/app_paths.h"
#include "sak/logger.h"
#include "sak/web_host_policy.h"

#include <QFileInfo>

#include <mutex>

#include <windows.h>

#include <delayimp.h>

namespace sak {

namespace {

constexpr auto kWebHostModule = "sak_web_host.dll";
/// An HRESULT or exception code as eight hex digits.
constexpr int kHexCodeDigits = 8;
constexpr int kHexBase = 16;

/// The delay-load helper's own exceptions: a module, or a function in one, it could not load.
/// Anything else (a crash inside a module being loaded) is not caught here.
int delayLoadFailure(DWORD code) {
    return code == VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND) ||
                   code == VcppException(ERROR_SEVERITY_ERROR, ERROR_PROC_NOT_FOUND)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

/// __HrLoadAllImportsForDll inside SEH (no C++ object with a destructor may live in this frame):
/// S_OK, the HRESULT it returned, or the delay-load exception's code.
/// (Not "exception_code": excpt.h defines that name as a macro for the intrinsic.)
HRESULT loadAllImports(DWORD* failure_code) {
    __try {
        return __HrLoadAllImportsForDll(kWebHostModule);
    } __except (delayLoadFailure(GetExceptionCode())) {
        *failure_code = GetExceptionCode();
        return E_FAIL;
    }
}

/// The Windows modules a Windows edition can lack that Qt WebEngine's core imports, which are not
/// in System32 (the delay-load failure names only sak_web_host.dll, never the module below it).
QStringList missingSystemModules() {
    std::array<wchar_t, MAX_PATH> system{};
    const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    if (length == 0 || length >= system.size()) {
        return {};
    }
    const QString folder = QString::fromWCharArray(system.data(), static_cast<qsizetype>(length));
    QStringList missing;
    for (const char* module : web_host::kMediaFoundationModules) {
        if (!QFileInfo::exists(folder + QLatin1Char('\\') + QLatin1String(module))) {
            missing.append(QLatin1String(module));
        }
    }
    return missing;
}

WebHostAvailability probe() {
    DWORD failure_code = 0;
    // A module that is missing or does not match (an entry point it lacks) is a Windows error
    // box by default; here it is the plain answer below, so this thread asks for none while the
    // web host loads.
    DWORD previous_mode = 0;
    const bool mode_set = SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX,
                                             &previous_mode) != 0;
    const HRESULT result = loadAllImports(&failure_code);
    if (mode_set) {
        SetThreadErrorMode(previous_mode, nullptr);
    }
    if (SUCCEEDED(result) && failure_code == 0) {
        return {.available = true, .user_reason = {}, .detail = {}};
    }
    const QStringList missing = missingSystemModules();
    return {
        .available = false,
        .user_reason = web_host::webHostUnavailableReason(
            missing, QString::fromLatin1(kWebHostUnavailableReason)),
        .detail =
            QStringLiteral("%1 or a module it needs did not load (HRESULT 0x%2, exception 0x%3; "
                           "missing from System32: %4).")
                .arg(QLatin1String(kWebHostModule))
                .arg(static_cast<quint32>(result), kHexCodeDigits, kHexBase, QLatin1Char('0'))
                .arg(static_cast<quint32>(failure_code), kHexCodeDigits, kHexBase, QLatin1Char('0'))
                .arg(missing.isEmpty() ? QStringLiteral("none of Media Foundation")
                                       : missing.join(QStringLiteral(", "))),
    };
}

}  // namespace

WebHostServices webHostServices() {
    return {
        .child_working_directory = app_paths::childWorkingDirectory(),
        .engine_folder =
            [] {
                return app_paths::establishRunSubfolder(QLatin1String(web_host::kEngineFolderName),
                                                        web_host::engineFolderReaderAces());
            },
        .log_warning = [](const QString& line) { sak::logWarning("{}", line.toStdString()); },
    };
}

WebHostAvailability webHostAvailability() {
    static std::once_flag once;
    static WebHostAvailability answer;
    std::call_once(once, [] { answer = probe(); });
    return answer;
}

}  // namespace sak
