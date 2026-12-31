// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "sak/win32mcp/browser_bridge_security.h"
#include "sak/win32mcp/browser_extension_installer.h"

#include <QString>

#include <cstdint>
#include <optional>

namespace sak::win32mcp {

/// What a technician is told about browser control, in the words the app shows: one state, a
/// headline, what to do next, and the actions the panel's buttons offer. Built from facts the app
/// can read without asking Chrome anything (BrowserControlFacts), by a pure function, so every
/// state and its wording is tested without a browser.

/// How long after the relay last heard from the extension the app still calls Chrome connected.
/// The relay records a sighting at least every two minutes while Chrome runs with the extension
/// (the extension's longest reconnect interval) and once a minute while a port stays open.
inline constexpr qint64 kSightingFreshMs = qint64{5} * 60 * 1000;

enum class BrowserControlKind : std::uint8_t {
    ReadError,              // the setup could not be read; nothing is done
    Off,                    // not set up; can be turned on
    BlockedByOrganization,  // the machine's Chrome policy overrides or blocks S.A.K.'s entry
    Partial,                // half set up (an interrupted turn-on or turn-off)
    ManualPending,          // the manual install was started; Chrome has not connected yet
    TwoCopies,              // a store copy and a copy loaded by hand at once
    WaitingForChrome,       // set up; Chrome has not picked it up (restart, or the store failed)
    ChromeClosed,           // set up and seen before; Chrome is not running now
    Connected,              // Chrome is running the extension, at the version needed or newer
    VersionMismatch,        // Chrome is running an older extension than this S.A.K. needs
};

enum class BrowserControlAction : std::uint8_t {
    None,
    TurnOn,
    FinishSetup,
    Update,           // open Chrome's Extensions page, where the update is
    TurnOff,
    InstallManually,  // the manual fallback: open the folder, copy its path, open Extensions
};

struct BrowserControlFacts {
    ExtensionInstallState setup{ExtensionInstallState::Error};
    ExtensionCopies copies;
    bool organization_controls{false};  // machine policy overrides or blocks the user's entry
    bool manual_folder{false};          // the release's browser-extension folder is there
    bool manual_requested{false};       // the technician started the manual install
    std::optional<ExtensionSighting> sighting;
    QString expected_version;  // the oldest extension version this copy of S.A.K. works with
    qint64 now_ms{0};
};

struct BrowserControlStatus {
    BrowserControlKind kind{BrowserControlKind::ReadError};
    QString headline;
    QString next_step;
    BrowserControlAction action{BrowserControlAction::None};
    BrowserControlAction secondary{BrowserControlAction::None};
};

[[nodiscard]] BrowserControlStatus describeBrowserControl(const BrowserControlFacts& facts);

/// The button caption for @p action (empty for None: the panel hides the button).
[[nodiscard]] QString browserControlActionLabel(BrowserControlAction action);

/// A stable name for @p kind ("connected", "two_copies", ...) for the MCP status tool.
[[nodiscard]] QString browserControlKindString(BrowserControlKind kind);

/// True for the states that change on their own when Chrome acts (restarts, installs, connects):
/// the panel reads the status again every few seconds while one is showing.
[[nodiscard]] bool browserControlWaitsOnChrome(BrowserControlKind kind);

/// The facts for @p installer's configuration, read now: its setup state, the copies in Chrome's
/// profiles, the machine policy, the manual folder, and the relay's last sighting.
/// @p manual_requested is the panel's own memory of a started manual install.
[[nodiscard]] BrowserControlFacts gatherBrowserControlFacts(
    const BrowserExtensionInstaller& installer, bool manual_requested = false);

/// The three steps of the manual install, as the panel shows them.
[[nodiscard]] QString manualInstallSteps();

}  // namespace sak::win32mcp
