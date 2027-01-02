// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_loader.h
/// @brief Can this program load its web host, and what it hands the host (R5; library
///        sak_web_host_loader, static, linked by sak_link_web_host into every module that
///        delay-loads sak_web_host.dll).

#pragma once

#include "sak/web_host_view_api.h"

#include <QString>

namespace sak {

/// What the user is told when the web host's files cannot be loaded (owner's wording).
inline constexpr auto kWebHostUnavailableReason =
    "The built-in browser could not start because some of its files are missing or damaged. "
    "Re-copy S.A.K. from its download to fix this.";

struct WebHostAvailability {
    bool available{false};
    QString user_reason;  ///< kWebHostUnavailableReason when not available; shown to the user
    QString detail;       ///< the module and the error, for the log and a Details expander only
};

/// Loads sak_web_host.dll and everything it imports (Qt WebEngine included) once, the first time
/// it is asked, and caches the answer. Never crashes on a missing or damaged file.
[[nodiscard]] WebHostAvailability webHostAvailability();

/// The program's working directories and log for createWebHostView (and WebHostView in the page
/// suites): app_paths::childWorkingDirectory(), the run folder's webwd made by
/// app_paths::establishRunSubfolder, and sak::logWarning.
[[nodiscard]] WebHostServices webHostServices();

}  // namespace sak
