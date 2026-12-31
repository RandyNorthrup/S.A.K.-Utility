// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_browser_launch.h"

#include "sak/ai/ai_model_transport.h"
#include "sak/desktop_shell.h"
#include "sak/elevation_manager.h"
#include "sak/process_runner.h"

namespace sak::ai {
namespace {

/// Only https, or http to a loopback address (a test's fake issuer), is opened.
[[nodiscard]] QString addressRefusal(const QUrl& url) {
    if (!url.isValid() || url.host().isEmpty()) {
        return QStringLiteral("the sign-in address is not valid");
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1StringView("https")) {
        return {};
    }
    if (scheme == QLatin1StringView("http") && ModelTransport::isLoopbackAddress(url.host())) {
        return {};
    }
    return QStringLiteral("only an https sign-in address is opened");
}

/// Unelevated: the browser opens as any app opens a link, through the W-D9 shell-open helper, so
/// the browser the shell starts gets app_paths::childWorkingDirectory() as its working directory,
/// never S.A.K.'s own (the program's folder on a flash drive, which it would keep in use). The
/// helper logs why it failed; its address log drops the query, which holds the sign-in state.
[[nodiscard]] std::expected<void, QString> openDirect(const QUrl& url) {
    if (!sak::openWebUrlInShell(url)) {
        return std::unexpected(QStringLiteral("Windows could not open the sign-in address"));
    }
    return {};
}

}  // namespace

std::expected<void, QString> openUrlThroughDesktopShell(const QUrl& url) {
    // The sign-in page's own words when the address cannot be handed over.
    return sak::desktopShellExecute(url.toString(QUrl::FullyEncoded),
                                    QString(),
                                    QStringLiteral("Out of memory for the sign-in address"));
}

BrowserLaunchSeams systemBrowserLaunchSeams() {
    BrowserLaunchSeams seams;
    seams.is_elevated = [] {
        return ElevationManager::isElevated();
    };
    seams.open_direct = openDirect;
    seams.open_through_desktop_shell = openUrlThroughDesktopShell;
    return seams;
}

std::expected<BrowserLaunchRoute, QString> openSignInPage(const QUrl& url,
                                                          const BrowserLaunchSeams& seams) {
    const QString refusal = addressRefusal(url);
    if (!refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (!seams.is_elevated || !seams.open_direct || !seams.open_through_desktop_shell) {
        return std::unexpected(QStringLiteral("no way to open a browser was given"));
    }
    if (seams.is_elevated()) {
        // Never a browser with S.A.K.'s administrator token: the shell or nothing.
        auto opened = seams.open_through_desktop_shell(url);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        return BrowserLaunchRoute::DesktopShell;
    }
    auto opened = seams.open_direct(url);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    return BrowserLaunchRoute::Direct;
}

}  // namespace sak::ai
