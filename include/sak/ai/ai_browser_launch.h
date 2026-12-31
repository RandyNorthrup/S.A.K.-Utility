// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_browser_launch.h
/// @brief Opens a sign-in page in the technician's browser, never with S.A.K.'s administrator
///        rights.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.4. S.A.K.'s manifest is asInvoker, but a technician
/// may start it as administrator, and a browser started from an elevated process inherits that
/// token. So when S.A.K. is elevated the page is opened by the desktop shell (Explorer's own
/// ShellExecute, through its desktop folder view), which runs it at the desktop user's level;
/// when that fails the launch fails, and nothing is tried in its place (no elevated browser).
/// Unelevated, the page is opened directly. Only an https address, or http to a loopback address
/// (a test's fake issuer), is opened at all. The dialog always shows the address with a Copy
/// button, and a failed launch is said plainly (kBrowserLaunchFailedNote).
///
/// The three steps are seams (BrowserLaunchSeams) so a test can prove which one ran.

#include <QString>
#include <QUrl>

#include <cstdint>
#include <expected>
#include <functional>

namespace sak::ai {

/// How the page was opened.
enum class BrowserLaunchRoute : std::uint8_t {
    Direct,        ///< S.A.K. is not elevated: opened as any app opens a link
    DesktopShell,  ///< S.A.K. is elevated: opened by the desktop shell, at the user's level
};

/// The dialog's line when the browser did not open; %1 is the reason.
inline constexpr const char* kBrowserLaunchFailedNote =
    "The browser could not be opened (%1). Copy the address below into a browser to sign in.";

struct BrowserLaunchSeams {
    std::function<bool()> is_elevated;
    std::function<std::expected<void, QString>(const QUrl&)> open_direct;
    std::function<std::expected<void, QString>(const QUrl&)> open_through_desktop_shell;
};

/// The real ones: ElevationManager::isElevated, sak::openWebUrlInShell (W-D9: the browser starts
/// in app_paths::childWorkingDirectory()), the desktop shell.
[[nodiscard]] BrowserLaunchSeams systemBrowserLaunchSeams();

/// Opens @p url by the route S.A.K.'s elevation calls for. Refused, nothing opened, for an
/// address that is not https (or http to a loopback address) and for missing seams; the
/// desktop shell's failure is returned as it is, never retried directly.
[[nodiscard]] std::expected<BrowserLaunchRoute, QString> openSignInPage(
    const QUrl& url, const BrowserLaunchSeams& seams);

/// The desktop shell's ShellExecute of @p url (IShellWindows -> the desktop's folder view ->
/// IShellDispatch2::ShellExecute): the page opens in Explorer's process, at the desktop user's
/// level. Fails when there is no desktop shell (a service session, Explorer not running).
[[nodiscard]] std::expected<void, QString> openUrlThroughDesktopShell(const QUrl& url);

}  // namespace sak::ai
