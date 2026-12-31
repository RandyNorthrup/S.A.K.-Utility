// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_control_status.h"

#include <QDateTime>
#include <QVersionNumber>

#include <array>
#include <cstddef>

namespace sak::win32mcp {
namespace {

BrowserControlStatus status(BrowserControlKind kind,
                            const QString& headline,
                            const QString& next_step,
                            BrowserControlAction action,
                            BrowserControlAction secondary = BrowserControlAction::None) {
    return BrowserControlStatus{
        .kind = kind,
        .headline = headline,
        .next_step = next_step,
        .action = action,
        .secondary = secondary,
    };
}

// The manual fallback is offered only when the release's folder is there to load.
BrowserControlAction manualIfAvailable(const BrowserControlFacts& facts) {
    return facts.manual_folder ? BrowserControlAction::InstallManually : BrowserControlAction::None;
}

QString restartChromeStep() {
    return QStringLiteral(
        "Close Chrome completely (every window, and Chrome in the taskbar's notification area "
        "if it is there) and open it again. The extension connects within a minute.");
}

BrowserControlStatus blockedByOrganization(const BrowserControlFacts& facts) {
    QString next = QStringLiteral(
        "This PC's Chrome policy (set by whoever manages it) chooses its extensions, so S.A.K. "
        "cannot add one through Chrome's settings.");
    next += facts.manual_folder ? QStringLiteral(
                                      " Press Install manually to load it yourself, or ask the "
                                      "PC's administrator to allow the extension.")
                                : QStringLiteral(" Ask the PC's administrator to allow it.");
    return status(BrowserControlKind::BlockedByOrganization,
                  QStringLiteral("An organization controls Chrome's extensions on this PC."),
                  next,
                  manualIfAvailable(facts));
}

BrowserControlStatus notSetUp(const BrowserControlFacts& facts) {
    if (facts.organization_controls) {
        return blockedByOrganization(facts);
    }
    return status(BrowserControlKind::Off,
                  QStringLiteral("Browser control is off."),
                  QStringLiteral("Press Turn on. S.A.K. sets Chrome up for you; then close "
                                 "Chrome completely and open it again."),
                  BrowserControlAction::TurnOn);
}

BrowserControlStatus manualPending() {
    return status(BrowserControlKind::ManualPending,
                  QStringLiteral("Finish the manual install in Chrome."),
                  manualInstallSteps(),
                  BrowserControlAction::InstallManually,
                  BrowserControlAction::TurnOff);
}

BrowserControlStatus partlySetUp(const BrowserControlFacts& facts) {
    if (facts.manual_requested) {
        return manualPending();
    }
    return status(BrowserControlKind::Partial,
                  QStringLiteral("Browser control is only partly set up."),
                  QStringLiteral("Press Finish setup."),
                  BrowserControlAction::FinishSetup,
                  manualIfAvailable(facts));
}

BrowserControlStatus seenRecently(const BrowserControlFacts& facts, const ExtensionSighting& seen) {
    if (QVersionNumber::fromString(seen.extension_version) >=
        QVersionNumber::fromString(facts.expected_version)) {
        return status(BrowserControlKind::Connected,
                      QStringLiteral("Connected: Chrome is running the extension (version %1).")
                          .arg(seen.extension_version),
                      QStringLiteral("Ask the assistant to work in Chrome."),
                      BrowserControlAction::TurnOff);
    }
    return status(BrowserControlKind::VersionMismatch,
                  QStringLiteral("Chrome is running version %1 of the extension; this copy of "
                                 "S.A.K. Utility needs version %2 or newer.")
                      .arg(seen.extension_version, facts.expected_version),
                  QStringLiteral("Chrome updates it from the Chrome Web Store on its own. To do "
                                 "it now, press Update: on Chrome's Extensions page, turn on "
                                 "Developer mode and press Update."),
                  BrowserControlAction::Update,
                  BrowserControlAction::TurnOff);
}

BrowserControlStatus notSeenRecently(const BrowserControlFacts& facts) {
    if (facts.manual_requested) {
        return manualPending();
    }
    if (facts.organization_controls) {
        return blockedByOrganization(facts);
    }
    const bool seen_before = facts.sighting.has_value() &&
                             QVersionNumber::fromString(facts.sighting->extension_version) >=
                                 QVersionNumber::fromString(facts.expected_version);
    if (seen_before) {
        return status(BrowserControlKind::ChromeClosed,
                      QStringLiteral("Browser control is on."),
                      QStringLiteral("Open Chrome, and the extension connects within a minute. "
                                     "If it does not, close Chrome completely and open it "
                                     "again."),
                      BrowserControlAction::TurnOff);
    }
    QString next = restartChromeStep();
    if (facts.manual_folder) {
        next += QStringLiteral(
            " If it still does not connect a few minutes after Chrome opens, Chrome could not "
            "get it from the Chrome Web Store (no internet, or blocked): press Install manually.");
    }
    return status(BrowserControlKind::WaitingForChrome,
                  QStringLiteral("Browser control is on. Chrome has not picked it up yet."),
                  next,
                  BrowserControlAction::TurnOff,
                  manualIfAvailable(facts));
}

BrowserControlStatus setUp(const BrowserControlFacts& facts) {
    if (facts.copies.from_store && facts.copies.by_hand) {
        return status(BrowserControlKind::TwoCopies,
                      QStringLiteral("Chrome has two copies of the extension: one from the "
                                     "Chrome Web Store and one loaded by hand."),
                      QStringLiteral("Remove the one loaded by hand: on Chrome's Extensions "
                                     "page, find the copy marked Unpacked and press Remove. The "
                                     "Chrome Web Store copy stays and updates itself."),
                      BrowserControlAction::None,
                      BrowserControlAction::TurnOff);
    }
    if (facts.sighting.has_value() &&
        facts.now_ms - facts.sighting->seen_at_ms <= kSightingFreshMs) {
        return seenRecently(facts, *facts.sighting);
    }
    return notSeenRecently(facts);
}

}  // namespace

QString manualInstallSteps() {
    return QStringLiteral(
        "1. On the browser's Extensions page (S.A.K. opened it: chrome://extensions, or "
        "edge://extensions in Edge), turn on Developer mode. 2. Click Load unpacked. 3. Pick the "
        "browser-extension folder S.A.K. opened (its path is on the clipboard). 4. Close the "
        "browser completely and open it again, so it reads the setting that lets the extension "
        "connect to S.A.K. The browser may then show a notice about developer mode extensions: "
        "that is expected, and safe.");
}

BrowserControlStatus describeBrowserControl(const BrowserControlFacts& facts) {
    switch (facts.setup) {
    case ExtensionInstallState::NotInstalled:
        return notSetUp(facts);
    case ExtensionInstallState::Partial:
        return partlySetUp(facts);
    case ExtensionInstallState::Installed:
        return setUp(facts);
    case ExtensionInstallState::Error:
        break;
    }
    return status(BrowserControlKind::ReadError,
                  QStringLiteral("S.A.K. could not read whether browser control is set up."),
                  QStringLiteral("Nothing was changed. Close and reopen S.A.K. Utility; if this "
                                 "stays, sign out of Windows and back in."),
                  BrowserControlAction::None);
}

QString browserControlActionLabel(BrowserControlAction action) {
    switch (action) {
    case BrowserControlAction::TurnOn:
        return QStringLiteral("Turn on");
    case BrowserControlAction::FinishSetup:
        return QStringLiteral("Finish setup");
    case BrowserControlAction::Update:
        return QStringLiteral("Update");
    case BrowserControlAction::TurnOff:
        return QStringLiteral("Turn off");
    case BrowserControlAction::InstallManually:
        return QStringLiteral("Install manually");
    case BrowserControlAction::None:
        break;
    }
    return {};
}

QString browserControlKindString(BrowserControlKind kind) {
    // In BrowserControlKind's order.
    static constexpr std::array<const char*, 10> kNames{
        "read_error",
        "off",
        "blocked_by_organization",
        "partial",
        "manual_pending",
        "two_copies",
        "waiting_for_chrome",
        "chrome_closed",
        "connected",
        "version_mismatch",
    };
    const auto index = static_cast<std::size_t>(kind);
    return QString::fromLatin1(index < kNames.size() ? kNames.at(index) : kNames.front());
}

bool browserControlWaitsOnChrome(BrowserControlKind kind) {
    return kind == BrowserControlKind::WaitingForChrome ||
           kind == BrowserControlKind::ManualPending || kind == BrowserControlKind::ChromeClosed ||
           kind == BrowserControlKind::VersionMismatch;
}

BrowserControlFacts gatherBrowserControlFacts(const BrowserExtensionInstaller& installer,
                                              bool manual_requested) {
    BrowserControlFacts facts;
    facts.setup = installer.state();
    facts.copies = installer.installedCopies();
    facts.organization_controls = installer.organizationControlsExtensions();
    facts.manual_folder = installer.unpackedExtensionPresent();
    facts.manual_requested = manual_requested;
    if (!installer.config().sighting_path.isEmpty()) {
        facts.sighting = readExtensionSighting(installer.config().sighting_path);
    }
    facts.expected_version = QString::fromLatin1(kBrowserExtensionVersion);
    facts.now_ms = QDateTime::currentMSecsSinceEpoch();
    return facts;
}

}  // namespace sak::win32mcp
