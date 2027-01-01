// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What the panel and the browser_extension_status tool tell a technician about browser control:
// every state describeBrowserControl can reach, the actions each offers, the manual install's
// transitions, and the facts it is built from (gatherBrowserControlFacts over an injected
// configuration: a throwaway registry key and a temp folder of the test's own, never the PC's
// own Chrome setup).

#include "sak/win32mcp/browser_control_status.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <windows.h>

using namespace sak::win32mcp;

namespace {

constexpr qint64 kNow = 1'800'000'000'000;  // a fixed "now", in UTC milliseconds
constexpr qint64 kOneMinuteMs = 60'000;

const QString kExpected = QStringLiteral("1.16.0");
const QString kTestKey = QStringLiteral("Software\\SAK_Test\\BrowserControlStatus");

BrowserControlFacts facts(ExtensionInstallState setup) {
    BrowserControlFacts f;
    f.setup = setup;
    f.manual_folder = true;
    f.expected_version = kExpected;
    f.now_ms = kNow;
    return f;
}

BrowserControlFacts seen(const QString& version, qint64 age_ms) {
    BrowserControlFacts f = facts(ExtensionInstallState::Installed);
    f.copies.from_store = true;
    f.sighting = ExtensionSighting{.extension_version = version, .seen_at_ms = kNow - age_ms};
    return f;
}

}  // namespace

class BrowserControlStatusTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup() { RegDeleteTreeW(HKEY_CURRENT_USER, kTestKey.toStdWString().c_str()); }

    void unreadableSetupOffersNothing() {
        const BrowserControlStatus s = describeBrowserControl(facts(ExtensionInstallState::Error));
        QCOMPARE(s.kind, BrowserControlKind::ReadError);
        QCOMPARE(s.action, BrowserControlAction::None);
        QCOMPARE(s.secondary, BrowserControlAction::None);
        QVERIFY(s.next_step.contains(QStringLiteral("Nothing was changed")));
    }

    void offOffersTurnOn() {
        const BrowserControlStatus s =
            describeBrowserControl(facts(ExtensionInstallState::NotInstalled));
        QCOMPARE(s.kind, BrowserControlKind::Off);
        QCOMPARE(s.action, BrowserControlAction::TurnOn);
        QCOMPARE(browserControlActionLabel(s.action), QStringLiteral("Turn on"));
    }

    // A machine policy that sets its own extension list, or blocks extensions, wins over the
    // per-user entry: the panel says an organization decides, and offers the manual install.
    void organizationPolicyOffersTheManualInstall() {
        BrowserControlFacts f = facts(ExtensionInstallState::NotInstalled);
        f.organization_controls = true;
        BrowserControlStatus s = describeBrowserControl(f);
        QCOMPARE(s.kind, BrowserControlKind::BlockedByOrganization);
        QCOMPARE(s.action, BrowserControlAction::InstallManually);
        QVERIFY(s.next_step.contains(QStringLiteral("Install manually")));
        f.manual_folder = false;  // no folder to load: only the administrator can help
        s = describeBrowserControl(f);
        QCOMPARE(s.action, BrowserControlAction::None);
        QVERIFY(s.next_step.contains(QStringLiteral("administrator")));
        // Set up, never seen, and the organization in the way: the same.
        f = facts(ExtensionInstallState::Installed);
        f.organization_controls = true;
        QCOMPARE(describeBrowserControl(f).kind, BrowserControlKind::BlockedByOrganization);
    }

    void partialOffersFinishSetupAndTheManualInstall() {
        const BrowserControlStatus s =
            describeBrowserControl(facts(ExtensionInstallState::Partial));
        QCOMPARE(s.kind, BrowserControlKind::Partial);
        QCOMPARE(s.action, BrowserControlAction::FinishSetup);
        QCOMPARE(s.secondary, BrowserControlAction::InstallManually);
    }

    void setUpButNeverSeenAsksForARestartThenTheManualInstall() {
        const BrowserControlStatus s =
            describeBrowserControl(facts(ExtensionInstallState::Installed));
        QCOMPARE(s.kind, BrowserControlKind::WaitingForChrome);
        QCOMPARE(s.action, BrowserControlAction::TurnOff);
        QCOMPARE(s.secondary, BrowserControlAction::InstallManually);
        QVERIFY(s.next_step.contains(QStringLiteral("Close Chrome completely")));
        QVERIFY(s.next_step.contains(QStringLiteral("Chrome Web Store")));
        BrowserControlFacts no_folder = facts(ExtensionInstallState::Installed);
        no_folder.manual_folder = false;
        QCOMPARE(describeBrowserControl(no_folder).secondary, BrowserControlAction::None);
    }

    // The manual install: started (host registered, nothing loaded yet) -> the steps stay up,
    // with a way to open the folder again and to turn off -> Chrome loads the folder and the
    // relay hears from it -> Connected.
    void manualInstallMovesFromStepsToConnected() {
        BrowserControlFacts f = facts(ExtensionInstallState::Partial);
        f.manual_requested = true;
        BrowserControlStatus s = describeBrowserControl(f);
        QCOMPARE(s.kind, BrowserControlKind::ManualPending);
        QCOMPARE(s.action, BrowserControlAction::InstallManually);
        QCOMPARE(s.secondary, BrowserControlAction::TurnOff);
        QCOMPARE(s.next_step, manualInstallSteps());
        QVERIFY(s.next_step.contains(QStringLiteral("Developer mode")));
        QVERIFY(s.next_step.contains(QStringLiteral("Load unpacked")));
        QVERIFY(s.next_step.contains(QStringLiteral("safe")));

        f.setup = ExtensionInstallState::Installed;  // Chrome holds the copy loaded by hand
        f.copies.by_hand = true;
        QCOMPARE(describeBrowserControl(f).kind, BrowserControlKind::ManualPending);
        f.sighting = ExtensionSighting{.extension_version = kExpected, .seen_at_ms = kNow};
        QCOMPARE(describeBrowserControl(f).kind, BrowserControlKind::Connected);
    }

    // A copy loaded into Edge by hand is set up and connects; beside Chrome's store copy it is not
    // "two copies" (that is about one browser).
    void anEdgeCopyConnectsAndIsNotASecondCopy() {
        BrowserControlFacts f = seen(kExpected, kOneMinuteMs);
        f.copies.in_edge = true;
        QCOMPARE(describeBrowserControl(f).kind, BrowserControlKind::Connected);
        QVERIFY(manualInstallSteps().contains(QStringLiteral("edge://extensions")));
    }

    void storeCopyAndHandLoadedCopyAreTwoCopies() {
        BrowserControlFacts f = seen(kExpected, kOneMinuteMs);
        f.copies.by_hand = true;
        const BrowserControlStatus s = describeBrowserControl(f);
        QCOMPARE(s.kind, BrowserControlKind::TwoCopies);
        QVERIFY(s.next_step.contains(QStringLiteral("Unpacked")));
        QCOMPARE(s.secondary, BrowserControlAction::TurnOff);
    }

    void freshSightingAtOrPastTheVersionIsConnected() {
        BrowserControlStatus s = describeBrowserControl(seen(kExpected, kOneMinuteMs));
        QCOMPARE(s.kind, BrowserControlKind::Connected);
        QCOMPARE(s.action, BrowserControlAction::TurnOff);
        QVERIFY(s.headline.contains(kExpected));
        // The store updated it past this S.A.K.: still connected. Right at the limit counts.
        QCOMPARE(describeBrowserControl(seen(QStringLiteral("1.17.2"), kOneMinuteMs)).kind,
                 BrowserControlKind::Connected);
        QCOMPARE(describeBrowserControl(seen(kExpected, kSightingFreshMs)).kind,
                 BrowserControlKind::Connected);
    }

    void freshSightingOfAnOlderVersionOffersUpdate() {
        const BrowserControlStatus s =
            describeBrowserControl(seen(QStringLiteral("1.15.0"), kOneMinuteMs));
        QCOMPARE(s.kind, BrowserControlKind::VersionMismatch);
        QCOMPARE(s.action, BrowserControlAction::Update);
        QVERIFY(s.headline.contains(QStringLiteral("1.15.0")));
        QVERIFY(s.headline.contains(kExpected));
        QCOMPARE(browserControlActionLabel(s.action), QStringLiteral("Update"));
    }

    void staleSightingMeansChromeIsClosedOrNeedsARestart() {
        QCOMPARE(describeBrowserControl(seen(kExpected, kSightingFreshMs + 1)).kind,
                 BrowserControlKind::ChromeClosed);
        QCOMPARE(describeBrowserControl(seen(QStringLiteral("1.15.0"), kSightingFreshMs + 1)).kind,
                 BrowserControlKind::WaitingForChrome);
    }

    void everyKindAndActionHasAName() {
        for (const BrowserControlKind kind : {BrowserControlKind::ReadError,
                                              BrowserControlKind::Off,
                                              BrowserControlKind::BlockedByOrganization,
                                              BrowserControlKind::Partial,
                                              BrowserControlKind::ManualPending,
                                              BrowserControlKind::TwoCopies,
                                              BrowserControlKind::WaitingForChrome,
                                              BrowserControlKind::ChromeClosed,
                                              BrowserControlKind::Connected,
                                              BrowserControlKind::VersionMismatch}) {
            QVERIFY(!browserControlKindString(kind).isEmpty());
        }
        QCOMPARE(browserControlKindString(BrowserControlKind::TwoCopies),
                 QStringLiteral("two_copies"));
        QCOMPARE(browserControlActionLabel(BrowserControlAction::InstallManually),
                 QStringLiteral("Install manually"));
        QVERIFY(browserControlActionLabel(BrowserControlAction::None).isEmpty());
    }

    // gatherBrowserControlFacts reads the injected configuration, not the PC.
    void gatherReadsTheConfiguredFacts() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ExtensionInstallConfig c;
        c.data_dir = dir.filePath(QStringLiteral("data"));
        c.legacy_dir = dir.filePath(QStringLiteral("legacy"));
        c.host_exe_path = dir.filePath(QStringLiteral("sak_utility.exe"));
        c.forcelist_key_path = kTestKey + QStringLiteral("\\Forcelist");
        c.host_policy_key_path = kTestKey + QStringLiteral("\\ChromePolicy");
        c.edge_host_policy_key_path = kTestKey + QStringLiteral("\\EdgePolicy");
        c.native_host_key_path = kTestKey + QStringLiteral("\\NativeHost");
        c.edge_native_host_key_path = kTestKey + QStringLiteral("\\EdgeHost");
        c.sighting_path = dir.filePath(QStringLiteral("bridge/extension_seen.json"));
        c.unpacked_dir = dir.filePath(QStringLiteral("browser-extension"));
        c.chrome_user_data_dir = dir.filePath(QStringLiteral("chrome"));
        c.edge_user_data_dir = dir.filePath(QStringLiteral("edge"));
        c.machine_policy_key_path = kTestKey + QStringLiteral("\\Machine");
        c.machine_policy_in_hkcu = true;
        const BrowserExtensionInstaller installer(c);

        BrowserControlFacts got = gatherBrowserControlFacts(installer, true);
        QCOMPARE(got.setup, ExtensionInstallState::NotInstalled);
        QVERIFY(!got.manual_folder && !got.organization_controls && got.manual_requested);
        QVERIFY(!got.copies.from_store && !got.sighting.has_value());
        QCOMPARE(got.expected_version, QString::fromLatin1(kBrowserExtensionVersion));

        QVERIFY(QDir().mkpath(c.unpacked_dir));
        QFile manifest(QDir(c.unpacked_dir).filePath(QStringLiteral("manifest.json")));
        QVERIFY(manifest.open(QIODevice::WriteOnly));
        manifest.write("{}");
        manifest.close();
        const qint64 at = QDateTime::currentMSecsSinceEpoch();
        QVERIFY(writeExtensionSighting(
            c.sighting_path, {.extension_version = QStringLiteral("1.16.0"), .seen_at_ms = at}));
        got = gatherBrowserControlFacts(installer);
        QVERIFY(got.manual_folder && !got.manual_requested);
        QVERIFY(got.sighting.has_value());
        QCOMPARE(got.sighting->seen_at_ms, at);
    }
};

QTEST_GUILESS_MAIN(BrowserControlStatusTest)
#include "test_browser_control_status.moc"
