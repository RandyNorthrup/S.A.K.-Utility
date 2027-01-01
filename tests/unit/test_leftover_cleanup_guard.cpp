// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_leftover_cleanup_guard.cpp
/// @brief Unit tests for the fail-closed target screens behind software.clean_leftovers.
///
/// These guards are the second, independent security layer under the catastrophic human gate: they
/// refuse OS-critical / unrecoverable / injection deletion targets OUTRIGHT. An empty refusal
/// string means "allowed"; a non-empty one is the reason the target is blocked. Every assertion
/// here is pure (no filesystem/registry mutation), so the suite has no destructive side effects.

#include "sak/leftover_cleanup_guard.h"

#include <QtTest/QtTest>

using namespace sak;

namespace {
// A refusal reason is expected (blocked); an empty string means it was allowed.
[[nodiscard]] bool blocked(const QString& reason) {
    return !reason.isEmpty();
}
}  // namespace

class TestLeftoverCleanupGuard : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Registry key trees --
    void registryKeyRefusesHiveRootAndBadHive();
    void registryKeyRefusesOsCriticalSubtree();
    void registryKeyRefusesSharedRootExact();
    void registryKeyAllowsSpecificVendorKey();
    void registryKeyRefusesControlChar();
    void registryKeyRefusesSeparatorTricks();
    void registryKeyRefusesBrickCriticalDescendants();
    void registrySubkeyHiveRootDetection();

    // -- Registry values --
    void registryValueRefusesEmptyNameAndSubtree();
    void registryValueAllowsRunValue();

    // -- Services --
    void serviceRefusesCriticalAndMalformed();
    void serviceRefusesBootStartDriverNames();  // R5-G10-9
    void serviceAllowsVendorService();

    // -- Scheduled tasks --
    void scheduledTaskRefusesMicrosoftTree();
    void scheduledTaskAllowsVendorTask();

    // -- Firewall rules --
    void firewallRefusesAllWildcard();
    void firewallAllowsNamedRule();
    void firewallRefusesDoubleQuoteBypass();  // R5-G10-9

    // -- Files / folders --
    void fileRefusesSystemAndRoots();
    void fileRefusesTrailingDotSpaceEvasion();
    void fileRefusesShortNameEvasion();
    void fileRefusesUserShellFolderRoots();
    void fileRefusesBootAndCriticalTree();
    void fileAllowsSpecificLeftoverSubfolder();
    void fileRefusesUncAndRelative();
    void fileRefusesWildcardAndControlChar();       // R5-G10-9
    void fileRefusesCredentialCriticalDataFiles();  // R5-G10-9

    // -- Delete-time ancestor-junction-swap re-verification --
    void handleRedirectAllowsExactMatch();
    void handleRedirectRefusesSwapAndProtected();

    // -- Shared items by name (WinAppMigrator's lists) --
    void sharedFolderNameKeepsSharedFolder();
    void neverOwnedFolderNameKeepsWindowsFolder();
    void neverOwnedPrefixKeepsWindowsPrefixedFolder();
    void neverOwnedBelowKeepsWhatIsInside();
    void commonFilesSharedChildKeepsItsTree();
    void accountNameNeverCountsAsShared();
    void startMenuProgramFolderStaysOwned();
    void programFoldersStayAllowed();
    void sharedRegistryKeyKeepsWholeKey();
    void sharedRegistryKeyIgnoresWowAndHkcrSpelling();
    void fileTypeKeyKeepsItsLists();
    void shellContainerKeepsEveryVerb();
    void programsOwnVerbAndKeyStayAllowed();
};

void TestLeftoverCleanupGuard::registryKeyRefusesHiveRootAndBadHive() {
    QCOMPARE(registryKeyDeletionRefusal(QString()),
             QStringLiteral("empty registry key path"));                          // empty
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\")),
             QStringLiteral("refusing to delete an entire registry hive root"));  // hive root
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKCU\\"))));
    // A hive spelling CleanupWorker does not support is refused (it would otherwise fail silently).
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Vendor")),
             QStringLiteral("registry key must start with HKLM\\, HKCU\\ or HKCR\\"));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKU\\.DEFAULT\\Foo"))));
}

void TestLeftoverCleanupGuard::registryKeyRefusesOsCriticalSubtree() {
    QCOMPARE(registryKeyDeletionRefusal(
                 QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services\\RpcSs")),
             QStringLiteral("refusing to delete a protected system registry subtree (system)"));
    // Pin WHICH denylist entry fired: an entry narrowed to the tested key itself (e.g.
    // "hardware\\description" instead of "hardware") keeps a bare blocked() green while
    // HKLM\\HARDWARE\\DEVICEMAP silently becomes deletable.
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SAM\\SAM")),
             QStringLiteral("refusing to delete a protected system registry subtree (sam)"));
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SECURITY")),
             QStringLiteral("refusing to delete a protected system registry subtree (security)"));
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\BCD00000000\\Objects")),
             QStringLiteral(
                 "refusing to delete a protected system registry subtree (bcd00000000)"));
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\HARDWARE\\DESCRIPTION")),
             QStringLiteral("refusing to delete a protected system registry subtree (hardware)"));
    // Case- and separator-insensitive: this is the file's ONLY lower-case hive spelling, so a
    // case-SENSITIVE hive match would fall through to the "must start with HKLM\\" refusal --
    // still non-empty, so a bare blocked() cannot tell the two apart.
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("hklm\\system\\foo\\")),
             QStringLiteral("refusing to delete a protected system registry subtree (system)"));
    QCOMPARE(registryKeyDeletionRefusal(
                 QStringLiteral("HKLM\\SOFTWARE\\Policies\\Microsoft\\Windows Defender")),
             QStringLiteral(
                 "refusing to delete a protected system registry subtree (software\\policies)"));
    // The whole Policies tree (group policy), not merely the Defender leaf under it.
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Policies")),
             QStringLiteral(
                 "refusing to delete a protected system registry subtree (software\\policies)"));
}

void TestLeftoverCleanupGuard::registryKeyRefusesSharedRootExact() {
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Microsoft"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"))));
    QCOMPARE(
        registryKeyDeletionRefusal(QStringLiteral("HKCR\\CLSID")),
        QStringLiteral(
            "refusing to delete a shared registry root key; delete a specific subkey instead"));
    // ...and blocked ONLY as the exact root: an app's own COM registration under it is the
    // commonest leftover of all and must stay cleanable. Promoting "clsid" to the PREFIX table
    // keeps the pin above green while silently refusing every per-app GUID.
    QVERIFY(!blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKCR\\CLSID\\{12345678-1234-1234-1234-1234567890ab}"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Classes"))));
}

void TestLeftoverCleanupGuard::registryKeyAllowsSpecificVendorKey() {
    QVERIFY(!blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\AcmeCorp\\App"))));
    QVERIFY(!blocked(registryKeyDeletionRefusal(QStringLiteral("HKCU\\SOFTWARE\\AcmeCorp"))));
    // A specific shell-extension / uninstall subkey (deeper than the blocked shared roots) is fine.
    QVERIFY(!blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKLM\\SOFTWARE\\Classes\\CLSID\\{12345678-1234-1234-1234-1234567890ab}"))));
    QVERIFY(!blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AcmeApp"))));
}

void TestLeftoverCleanupGuard::registryKeyRefusesControlChar() {
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Acme\nEvil"))));
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Acme*")),
             QStringLiteral("registry key path contains a control or wildcard character"));
}

void TestLeftoverCleanupGuard::registryKeyRefusesSeparatorTricks() {
    // Leading, doubled, trailing, and forward-slash separators must not evade the prefix match --
    // the registry API resolves them all to the same subkey.
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\\\SYSTEM"))));
    QVERIFY(
        blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SYSTEM\\\\CurrentControlSet"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SYSTEM\\"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\/SYSTEM"))));
    // A shared root reached via a doubled separator is still the exact shared root.
    QCOMPARE(
        registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\\\")),
        QStringLiteral(
            "refusing to delete a shared registry root key; delete a specific subkey instead"));
}

void TestLeftoverCleanupGuard::registryKeyRefusesBrickCriticalDescendants() {
    // Launch/logon-critical DESCENDANTS that live under keys blocked only exact-at-parent: deleting
    // these bricks .exe launching or breaks login, so they are prefix-blocked (not just the
    // parent).
    QVERIFY(
        blocked(registryKeyDeletionRefusal(QStringLiteral("HKCR\\exefile\\shell\\open\\command"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKLM\\SOFTWARE\\Classes\\exefile\\shell\\open\\command"))));
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral("HKCR\\lnkfile\\shell\\open")),
             QStringLiteral(
                 "refusing to delete a protected system registry subtree (lnkfile\\shell)"));
    // Scoped to the shell-verb tree: widening that entry to "lnkfile" keeps the pin above green
    // while every app-added .lnk context-menu handler becomes un-cleanable.
    QVERIFY(!blocked(registryKeyDeletionRefusal(
        QStringLiteral("HKCR\\lnkfile\\shellex\\ContextMenuHandlers\\Acme"))));
    QCOMPARE(
        registryKeyDeletionRefusal(QStringLiteral(
            "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\S-1-5-21-1-2-3")),
        QStringLiteral("refusing to delete a protected system registry subtree "
                       "(software\\microsoft\\windows nt\\currentversion\\profilelist)"));
    QCOMPARE(registryKeyDeletionRefusal(QStringLiteral(
                 "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SvcHost\\netsvcs")),
             QStringLiteral("refusing to delete a protected system registry subtree "
                            "(software\\microsoft\\windows nt\\currentversion\\svchost)"));
    // The entry is the svchost subtree, NOT its parent: truncating it to
    // ...\\Windows NT\\CurrentVersion keeps the pin above green while refusing every ordinary app
    // key under Windows NT\\CurrentVersion.
    QVERIFY(!blocked(registryKeyDeletionRefusal(QStringLiteral(
        "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers"))));
    // File-extension class registrations: the exact key unregisters the whole association.
    QCOMPARE(
        registryKeyDeletionRefusal(QStringLiteral("HKCR\\.exe")),
        QStringLiteral(
            "refusing to delete a shared registry root key; delete a specific subkey instead"));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKCR\\.lnk"))));
    QVERIFY(blocked(registryKeyDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Classes\\.exe"))));
    // A NON-launch descendant of a file class (e.g. context-menu-handler / icon subkeys) stays a
    // cleanable app leftover -- the prefix block is scoped to the shell-verb tree only.
    QVERIFY(!blocked(
        registryKeyDeletionRefusal(QStringLiteral("HKCR\\exefile\\shellex\\ContextMenuHandlers"))));
    QVERIFY(!blocked(registryKeyDeletionRefusal(QStringLiteral("HKCR\\.exe\\OpenWithProgids"))));
}

void TestLeftoverCleanupGuard::registrySubkeyHiveRootDetection() {
    // CleanupWorker's defense-in-depth screen: a post-hive subkey that collapses to nothing targets
    // the hive ROOT, so RegDeleteTreeW(hive, L"") would wipe the entire hive. It MUST be flagged
    // regardless of the separator spelling the caller supplied.
    QVERIFY(cleanupRegistrySubkeyIsHiveRoot(QString()));               // "HKLM\\" -> ""
    QVERIFY(cleanupRegistrySubkeyIsHiveRoot(QStringLiteral("\\")));    // trailing sep only
    QVERIFY(cleanupRegistrySubkeyIsHiveRoot(QStringLiteral("\\\\")));  // doubled sep
    QVERIFY(cleanupRegistrySubkeyIsHiveRoot(QStringLiteral("/")));     // forward slash
    // A real subkey (even one wrapped in stray separators) is NOT the hive root.
    QVERIFY(!cleanupRegistrySubkeyIsHiveRoot(QStringLiteral("SOFTWARE\\Acme")));
    QVERIFY(!cleanupRegistrySubkeyIsHiveRoot(QStringLiteral("\\SYSTEM\\")));
}

void TestLeftoverCleanupGuard::registryValueRefusesEmptyNameAndSubtree() {
    // Empty value name is refused (also guards CleanupWorker's Q_ASSERT(!valueName.isEmpty())).
    QCOMPARE(registryValueDeletionRefusal(QStringLiteral("HKLM\\SOFTWARE\\Acme"), QString()),
             QStringLiteral("empty registry value name"));
    QCOMPARE(registryValueDeletionRefusal(QString(), QStringLiteral("Val")),
             QStringLiteral("empty registry key path"));
    // A value under an OS-critical subtree is still refused.
    QCOMPARE(registryValueDeletionRefusal(
                 QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Control"), QStringLiteral("Foo")),
             QStringLiteral("refusing to modify a protected system registry subtree (system)"));
}

void TestLeftoverCleanupGuard::registryValueAllowsRunValue() {
    // Deleting a single Run value (a startup leftover) is allowed even though the KEY itself is a
    // blocked shared root for key-tree deletion.
    QVERIFY(!blocked(registryValueDeletionRefusal(
        QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"),
        QStringLiteral("AcmeUpdater"))));
    QVERIFY(!blocked(registryValueDeletionRefusal(QStringLiteral("HKCU\\SOFTWARE\\Acme"),
                                                  QStringLiteral("LastRun"))));
}

void TestLeftoverCleanupGuard::serviceRefusesCriticalAndMalformed() {
    QCOMPARE(serviceDeletionRefusal(QStringLiteral("RpcSs")),
             QStringLiteral("refusing to delete a critical Windows service (RpcSs)"));
    QVERIFY(blocked(serviceDeletionRefusal(QStringLiteral("windefend"))));  // case-insensitive
    QVERIFY(blocked(serviceDeletionRefusal(QStringLiteral("Dnscache"))));
    QVERIFY(blocked(serviceDeletionRefusal(QStringLiteral("Schedule"))));
    QVERIFY(blocked(serviceDeletionRefusal(QString())));
    QCOMPARE(serviceDeletionRefusal(QStringLiteral("bad\\name")),
             QStringLiteral("service name contains an invalid character"));
    QCOMPARE(serviceDeletionRefusal(QStringLiteral("wild*card")),
             QStringLiteral("service name contains a control or wildcard character"));
    QVERIFY(blocked(serviceDeletionRefusal(QStringLiteral("has=equals"))));
}

void TestLeftoverCleanupGuard::serviceRefusesBootStartDriverNames() {
    // cleanupCriticalServices() unions the named-service table AND the boot-start DRIVER table, so
    // serviceDeletionRefusal must refuse `sc delete <driver>` for a boot driver too -- deleting any
    // of these unboots the machine. serviceRefusesCriticalAndMalformed only drives named SERVICES
    // (RpcSs, windefend, ...), so dropping the driver-table union term would leave it green while
    // `sc delete ntfs` became permitted. Pin a representative set of boot-start driver services.
    for (const QString& driver : {QStringLiteral("ntfs"),
                                  QStringLiteral("acpi"),
                                  QStringLiteral("fltmgr"),
                                  QStringLiteral("ksecdd"),
                                  QStringLiteral("storport"),
                                  QStringLiteral("refs"),
                                  QStringLiteral("NTFS")}) {  // case-insensitive
        QCOMPARE(serviceDeletionRefusal(driver),
                 QStringLiteral("refusing to delete a critical Windows service (%1)").arg(driver));
    }
}

void TestLeftoverCleanupGuard::serviceAllowsVendorService() {
    QVERIFY(!blocked(serviceDeletionRefusal(QStringLiteral("AcmeUpdateService"))));
    QVERIFY(!blocked(serviceDeletionRefusal(QStringLiteral("Acme_Helper_1"))));
}

void TestLeftoverCleanupGuard::scheduledTaskRefusesMicrosoftTree() {
    QCOMPARE(scheduledTaskDeletionRefusal(
                 QStringLiteral("\\Microsoft\\Windows\\Defrag\\ScheduledDefrag")),
             QStringLiteral("refusing to delete a Windows/Microsoft scheduled task"));
    QCOMPARE(scheduledTaskDeletionRefusal(  // no leading slash
                 QStringLiteral("Microsoft\\Windows\\UpdateOrchestrator\\Reboot")),
             QStringLiteral("refusing to delete a Windows/Microsoft scheduled task"));
    // schtasks resolves all three spellings to the SAME task, so neither the '/' -> '\\'
    // normalization nor the LOOPING leading-separator strip may be dropped: without them these
    // two are permitted while every assertion above stays green.
    QCOMPARE(scheduledTaskDeletionRefusal(QStringLiteral("/Microsoft/Windows/Defrag")),
             QStringLiteral("refusing to delete a Windows/Microsoft scheduled task"));
    QCOMPARE(scheduledTaskDeletionRefusal(QStringLiteral("\\\\Microsoft\\Windows\\Defrag")),
             QStringLiteral("refusing to delete a Windows/Microsoft scheduled task"));
    QCOMPARE(scheduledTaskDeletionRefusal(QString()), QStringLiteral("empty scheduled-task name"));
    QCOMPARE(scheduledTaskDeletionRefusal(QStringLiteral("\\")),
             QStringLiteral("refusing to delete the scheduled-task root"));  // root
    QCOMPARE(scheduledTaskDeletionRefusal(QStringLiteral("has*wild")),
             QStringLiteral("scheduled-task name contains a control or wildcard character"));
}

void TestLeftoverCleanupGuard::scheduledTaskAllowsVendorTask() {
    QVERIFY(!blocked(scheduledTaskDeletionRefusal(QStringLiteral("AcmeUpdateTask"))));
    QVERIFY(!blocked(scheduledTaskDeletionRefusal(QStringLiteral("\\AcmeCorp\\Updater"))));
}

void TestLeftoverCleanupGuard::firewallRefusesAllWildcard() {
    QCOMPARE(firewallRuleDeletionRefusal(QStringLiteral("all")),
             QStringLiteral(
                 "refusing firewall wildcard name=all (deletes ALL rules); name a specific rule"));
    QVERIFY(blocked(firewallRuleDeletionRefusal(QStringLiteral("ALL"))));
    QCOMPARE(firewallRuleDeletionRefusal(QString()), QStringLiteral("empty firewall rule name"));
    QCOMPARE(firewallRuleDeletionRefusal(QStringLiteral("bad\nrule")),
             QStringLiteral("firewall rule name contains a control character"));
}

void TestLeftoverCleanupGuard::firewallAllowsNamedRule() {
    // Rule names legitimately contain spaces and punctuation.
    QVERIFY(!blocked(firewallRuleDeletionRefusal(QStringLiteral("Acme App (TCP-In)"))));
    QVERIFY(!blocked(firewallRuleDeletionRefusal(QStringLiteral("AcmeUpdater"))));
}

void TestLeftoverCleanupGuard::fileRefusesSystemAndRoots() {
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Windows\\System32\\drivers"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Windows"))));
    QCOMPARE(filePathDeletionRefusal(QStringLiteral("C:\\")),
             QStringLiteral("refusing a drive root"));
    QCOMPARE(filePathDeletionRefusal(QStringLiteral("D:")),
             QStringLiteral("path must be an absolute drive-letter path"));
    QCOMPARE(
        filePathDeletionRefusal(QStringLiteral("C:\\Program Files")),
        QStringLiteral(
            "refusing a shared system/user root directory; delete a specific subfolder instead"));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Program Files (x86)"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\ProgramData"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Users"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Users\\Public"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Users\\Public\\AppData\\Local"))));
    QVERIFY(blocked(filePathDeletionRefusal(QString())));
}

void TestLeftoverCleanupGuard::fileRefusesTrailingDotSpaceEvasion() {
    // Win32 strips trailing dots/spaces per component, so these resolve to the protected roots and
    // must be refused despite the literal trailing character.
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Windows."))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Windows "))));
    // A trailing space at the END of the string is removed by trimmed() before the guard runs, so
    // the line above proves nothing about the per-component space strip. The real evasion puts the
    // space on an INTERIOR component of a path that does not exist (nothing to canonicalize).
    QCOMPARE(
        filePathDeletionRefusal(QStringLiteral("C:\\Users\\Username\\AppData \\Local")),
        QStringLiteral(
            "refusing a shared system/user root directory; delete a specific subfolder instead"));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Program Files."))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Windows.\\System32"))));
}

void TestLeftoverCleanupGuard::fileRefusesShortNameEvasion() {
    // An 8.3 short name resolves (via Win32) to a protected long-name root that the guard cannot
    // expand lexically, so any short-name component is refused fail-closed.
    QCOMPARE(filePathDeletionRefusal(QStringLiteral("C:\\PROGRA~1")),
             QStringLiteral(
                 "path contains an 8.3 short-name component; supply the full long path"));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\PROGRA~2"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\PROGRA~1\\AcmeCorp"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Vendor\\ACMEAP~1\\data"))));
    // A normal long path with a literal tilde but no 8.3 digit marker is still allowed.
    QVERIFY(
        !blocked(filePathDeletionRefusal(QStringLiteral("C:\\ProgramData\\Acme~Vendor\\data"))));
}

void TestLeftoverCleanupGuard::fileRefusesUserShellFolderRoots() {
    // A user's shell-data folder ROOT is never an app leftover: refusing it stops a poisoned batch
    // from wiping the whole Documents/Desktop/Downloads/... tree (previously only the profile root
    // and AppData roots were exact-blocked, so these passed).
    for (const auto* leaf : {"Documents",
                             "Desktop",
                             "Downloads",
                             "Pictures",
                             "Music",
                             "Videos",
                             "Favorites",
                             "Contacts",
                             "Links",
                             "Saved Games",
                             "OneDrive"}) {
        const QString path =
            QStringLiteral("C:\\Users\\Username\\%1").arg(QString::fromLatin1(leaf));
        // Pin the REASON: a leaf promoted out of the exact shared-root regex into the
        // boot/critical-SUBTREE regex keeps a bare blocked() green while silently refusing every
        // app subfolder under that shell folder.
        QVERIFY2(filePathDeletionRefusal(path) ==
                     QStringLiteral("refusing a shared system/user root directory; delete a "
                                    "specific subfolder instead"),
                 qPrintable(path));
    }
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Users\\Public\\Documents"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Users\\Public\\Pictures"))));
}

void TestLeftoverCleanupGuard::fileRefusesBootAndCriticalTree() {
    // Boot / system-critical roots are refused for the whole subtree (no subfolder is ever a
    // legitimate leftover), unlike shared roots which block only the exact path.
    QCOMPARE(filePathDeletionRefusal(QStringLiteral("C:\\bootmgr")),
             QStringLiteral("refusing a boot/system-critical path"));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Boot"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\Boot\\BCD"))));
    QCOMPARE(filePathDeletionRefusal(QStringLiteral("C:\\Recovery")),
             QStringLiteral("refusing a boot/system-critical path"));
    // Subtree, not just the exact root -- WinRE lives under it. Demoting "recovery" to the exact
    // shared-root table keeps the pin above green while C:\\Recovery\\WindowsRE turns deletable.
    QCOMPARE(filePathDeletionRefusal(QStringLiteral("C:\\Recovery\\WindowsRE\\Winre.wim")),
             QStringLiteral("refusing a boot/system-critical path"));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("D:\\EFI\\Microsoft\\Boot"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\$Recycle.Bin\\S-1-5-21"))));
    QVERIFY(blocked(
        filePathDeletionRefusal(QStringLiteral("D:\\System Volume Information\\tracking.log"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\pagefile.sys"))));
}

void TestLeftoverCleanupGuard::fileAllowsSpecificLeftoverSubfolder() {
    QVERIFY(!blocked(filePathDeletionRefusal(QStringLiteral("C:\\Program Files\\AcmeCorp\\App"))));
    QVERIFY(!blocked(filePathDeletionRefusal(
        QStringLiteral("C:\\Users\\Public\\AppData\\Local\\AcmeCorp\\cache.db"))));
    QVERIFY(!blocked(filePathDeletionRefusal(QStringLiteral("C:\\ProgramData\\AcmeCorp"))));
    // A per-app subfolder UNDER a shell folder stays cleanable (the block is the folder root only).
    QVERIFY(!blocked(filePathDeletionRefusal(
        QStringLiteral("C:\\Users\\Username\\Documents\\AcmeApp\\save.dat"))));
    QVERIFY(!blocked(
        filePathDeletionRefusal(QStringLiteral("C:\\Users\\Username\\Downloads\\AcmeSetup"))));
}

void TestLeftoverCleanupGuard::fileRefusesUncAndRelative() {
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("\\\\host\\share\\file"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("relative\\path"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("\\\\.\\PhysicalDrive0"))));
}

void TestLeftoverCleanupGuard::handleRedirectAllowsExactMatch() {
    // The object's real resolved path equals the validated path and is not protected -> safe.
    QVERIFY(!blocked(cleanupHandleRedirectRefusal(
        QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\stale.dll"),
        QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\stale.dll"))));
    // Case- and separator-insensitive: GetFinalPathNameByHandleW returns the on-disk case / native
    // separators, which must still match the validated path.
    QVERIFY(
        !blocked(cleanupHandleRedirectRefusal(QStringLiteral("C:\\ProgramData\\AcmeCorp\\cache"),
                                              QStringLiteral("c:\\programdata\\acmecorp\\cache"))));
    QVERIFY(
        !blocked(cleanupHandleRedirectRefusal(QStringLiteral("C:/ProgramData/AcmeCorp/cache"),
                                              QStringLiteral("C:\\ProgramData\\AcmeCorp\\cache"))));
}

void TestLeftoverCleanupGuard::handleRedirectRefusesSwapAndProtected() {
    // Ancestor junction swapped the leftover subfolder to a junction pointing at System32: the real
    // resolved path lands in the Windows tree -> refused as protected.
    QVERIFY(blocked(
        cleanupHandleRedirectRefusal(QStringLiteral("C:\\Program Files\\AcmeCorp\\cache\\data.bin"),
                                     QStringLiteral("C:\\Windows\\System32\\data.bin"))));
    // The line above is satisfied by the redirect-MISMATCH arm too, so it cannot prove the
    // protected screen ran at all. Pin the composed reason on a boot-critical target (the Windows
    // tree wording varies with %SystemRoot%; this one does not).
    QCOMPARE(
        cleanupHandleRedirectRefusal(QStringLiteral("C:\\Program Files\\AcmeCorp\\cache\\data.bin"),
                                     QStringLiteral("C:\\Boot\\BCD")),
        QStringLiteral(
            "delete target resolved to a protected location (refusing a boot/system-critical "
            "path)"));
    // Ancestor junction redirects to a DIFFERENT but benign location the human never confirmed:
    // still refused (the real target must equal the validated target).
    QCOMPARE(cleanupHandleRedirectRefusal(
                 QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\stale.dll"),
                 QStringLiteral("C:\\Users\\Username\\Documents\\important\\stale.dll")),
             QStringLiteral("delete target was redirected from the validated path (possible "
                            "junction/symlink swap)"));
    // Redirected onto a drive root or a UNC target -> refused.
    QCOMPARE(cleanupHandleRedirectRefusal(QStringLiteral("C:\\Program Files\\AcmeCorp\\App"),
                                          QStringLiteral("C:\\")),
             QStringLiteral(
                 "delete target resolved to a protected location (refusing a drive root)"));
    QVERIFY(
        blocked(cleanupHandleRedirectRefusal(QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\x"),
                                             QStringLiteral("\\\\attacker\\share\\x"))));
    // Handle could not be resolved (GetFinalPathNameByHandleW failed) -> refused, never delete
    // blind.
    QCOMPARE(cleanupHandleRedirectRefusal(QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\x"),
                                          QString()),
             QStringLiteral("could not resolve the real deletion target"));
}

// ============================================================================
// R5-G10-9: three fail-closed screens the existing suite had left unproven.
// ============================================================================

// netsh strips a surrounding double-quote group, so a quoted name="all" (or any quote/token
// injection) would bypass the bare-token "all" check and delete EVERY firewall rule. The existing
// firewall test covers the bare "all" and a control char, but never a double quote.
void TestLeftoverCleanupGuard::firewallRefusesDoubleQuoteBypass() {
    QCOMPARE(firewallRuleDeletionRefusal(QStringLiteral("\"all\"")),
             QStringLiteral("firewall rule name contains a double-quote character"));
    QVERIFY(blocked(firewallRuleDeletionRefusal(QStringLiteral("rule\" name=all profile=any"))));
    QVERIFY(blocked(firewallRuleDeletionRefusal(QStringLiteral("has\"quote"))));
    // Non-vacuity: a legitimate rule name with spaces and parentheses is still allowed.
    QVERIFY(!blocked(firewallRuleDeletionRefusal(QStringLiteral("Acme App (TCP-In)"))));
}

// A '*'/'?' wildcard or a control/NUL char in a delete path is refused before any path
// resolution: a NUL makes Win32 truncate the target at that byte (so the executed deletion
// target differs from the validated/displayed string), and '*'/'?' are wildcards illegal in
// real Windows filenames.
void TestLeftoverCleanupGuard::fileRefusesWildcardAndControlChar() {
    QVERIFY(blocked(
        filePathDeletionRefusal(QStringLiteral("C:\\Users\\Username\\AppData\\Local\\Acme\\*"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\temp\\file?.log"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\temp\\a\x01."))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\temp\\a") + QChar(u'\0') +
                                            QStringLiteral("b.txt"))));  // embedded NUL
    // Non-vacuity: the same leftover folder without the wildcard/control char is deletable.
    QVERIFY(!blocked(filePathDeletionRefusal(
        QStringLiteral("C:\\Users\\Username\\AppData\\Local\\Acme\\cache.tmp"))));
}

// The per-user registry hives (NTUSER.DAT / UsrClass.dat and their logs) and the machine crypto
// key store live UNDER a shared user/machine root yet are never recoverable application leftovers:
// deleting any of them breaks login, DPAPI/credentials, or per-user COM. Refused as the exact file
// or subtree, on any drive.
void TestLeftoverCleanupGuard::fileRefusesCredentialCriticalDataFiles() {
    QCOMPARE(
        filePathDeletionRefusal(QStringLiteral("C:\\Users\\Username\\ntuser.dat")),
        QStringLiteral(
            "refusing a login/credential-critical file (registry hive or machine crypto keys)"));
    QVERIFY(
        blocked(filePathDeletionRefusal(QStringLiteral("C:\\Users\\Username\\ntuser.dat.LOG1"))));
    QVERIFY(blocked(filePathDeletionRefusal(
        QStringLiteral("C:\\Users\\Username\\AppData\\Local\\Microsoft\\Windows\\UsrClass.dat"))));
    QVERIFY(blocked(filePathDeletionRefusal(QStringLiteral("C:\\ProgramData\\Microsoft\\Crypto"))));
    QVERIFY(blocked(filePathDeletionRefusal(
        QStringLiteral("C:\\ProgramData\\Microsoft\\Crypto\\RSA\\MachineKeys"))));
    // Non-vacuity: an ordinary app leftover under the same AppData tree is still deletable.
    QVERIFY(!blocked(filePathDeletionRefusal(
        QStringLiteral("C:\\Users\\Username\\AppData\\Local\\AcmeCorp\\cache.dat"))));
}

// -- Shared items by name ------------------------------------------------------------------------

void TestLeftoverCleanupGuard::sharedFolderNameKeepsSharedFolder() {
    // WinAppMigrator SHARED_FOLDER_NAMES: never one program's folder, however it was matched.
    for (const char* path : {"X:\\Users\\Pat\\AppData\\Local\\Programs",
                             "D:\\Apps\\Program Files (Arm)",
                             "C:\\ProgramData\\Package Cache"}) {
        const QString refusal = sharedPathNameRefusal(QString::fromLatin1(path), true);
        QVERIFY2(refusal.contains(QStringLiteral("holds what is Windows' or everyone's")), path);
    }
}

void TestLeftoverCleanupGuard::neverOwnedFolderNameKeepsWindowsFolder() {
    // WinAppMigrator NEVER_OFFERED: a folder named for what is everyone's is kept.
    for (const char* path : {"X:\\Users\\Pat\\AppData\\Local\\CrashDumps",
                             "C:\\Program Files\\Reference Assemblies",
                             "C:\\ProgramData\\regid.1991-06.com.microsoft",
                             "C:\\Program Files\\MSBuild"}) {
        QVERIFY2(blocked(sharedPathNameRefusal(QString::fromLatin1(path), true)), path);
    }
    // The name rule is for folders: a FILE called "logs" says nothing by its own name.
    QVERIFY(
        !blocked(sharedPathNameRefusal(QStringLiteral("C:\\Program Files\\Acme\\logs"), false)));
}

void TestLeftoverCleanupGuard::neverOwnedPrefixKeepsWindowsPrefixedFolder() {
    QVERIFY(blocked(
        sharedPathNameRefusal(QStringLiteral("C:\\Program Files\\Windows Defender"), true)));
    QVERIFY(blocked(
        sharedPathNameRefusal(QStringLiteral("C:\\Program Files (x86)\\Windows NT"), true)));
    QVERIFY(blocked(sharedPathNameRefusal(QStringLiteral("D:\\Windows.old\\Acme\\a.dll"), false)));
}

void TestLeftoverCleanupGuard::neverOwnedBelowKeepsWhatIsInside() {
    // NEVER_OFFERED_BELOW: nothing below these is one program's, whatever it is called.
    QCOMPARE(sharedPathNameRefusal(QStringLiteral("C:\\ProgramData\\Microsoft\\AcmeHelper"), true),
             QStringLiteral("kept: it is inside \"microsoft\", which is Windows' or everyone's"));
    QVERIFY(blocked(sharedPathNameRefusal(
        QStringLiteral("C:\\Program Files\\dotnet\\shared\\Acme.App"), true)));
    QVERIFY(blocked(sharedPathNameRefusal(
        QStringLiteral("X:\\Users\\Pat\\AppData\\Roaming\\Microsoft\\Acme\\x.dat"), false)));
}

void TestLeftoverCleanupGuard::commonFilesSharedChildKeepsItsTree() {
    QVERIFY(blocked(sharedPathNameRefusal(
        QStringLiteral("C:\\Program Files\\Common Files\\System\\ado"), true)));
    QVERIFY(blocked(sharedPathNameRefusal(
        QStringLiteral("C:\\Program Files (x86)\\Common Files\\Merge Modules"), true)));
    // A vendor's own folder in Common Files is still that vendor's.
    QVERIFY(!blocked(sharedPathNameRefusal(
        QStringLiteral("C:\\Program Files\\Common Files\\Acme Shared"), true)));
}

void TestLeftoverCleanupGuard::accountNameNeverCountsAsShared() {
    // What an account is called is up to whoever named it: "Windows" as a user name is no reason.
    QVERIFY(!blocked(
        sharedPathNameRefusal(QStringLiteral("X:\\Users\\Windows\\AppData\\Roaming\\Acme"), true)));
}

void TestLeftoverCleanupGuard::startMenuProgramFolderStaysOwned() {
    QVERIFY(!blocked(sharedPathNameRefusal(
        QStringLiteral("C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\7-Zip"), true)));
    QVERIFY(!blocked(sharedPathNameRefusal(
        QStringLiteral("X:\\Users\\Pat\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\"
                       "Programs\\Startup\\Acme.lnk"),
        false)));
    // ...but the Start Menu's own folders are everyone's.
    QVERIFY(blocked(sharedPathNameRefusal(
        QStringLiteral("C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs"), true)));
}

void TestLeftoverCleanupGuard::programFoldersStayAllowed() {
    for (const char* path : {"C:\\Program Files\\7-Zip",
                             "C:\\Program Files (x86)\\VideoLAN\\VLC",
                             "X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme",
                             "C:\\ProgramData\\Acme"}) {
        QVERIFY2(!blocked(sharedPathNameRefusal(QString::fromLatin1(path), true)), path);
    }
}

void TestLeftoverCleanupGuard::sharedRegistryKeyKeepsWholeKey() {
    for (const char* key : {"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths",
                            "HKCU\\Software\\RegisteredApplications",
                            "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\SharedDLLs",
                            "HKCR\\Applications"}) {
        QCOMPARE(sharedRegistryKeyRefusal(QString::fromLatin1(key)),
                 QStringLiteral("kept: this key holds every program's entries side by side"));
    }
}

void TestLeftoverCleanupGuard::sharedRegistryKeyIgnoresWowAndHkcrSpelling() {
    QVERIFY(blocked(sharedRegistryKeyRefusal(QStringLiteral(
        "HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\App Paths"))));
    QVERIFY(
        blocked(sharedRegistryKeyRefusal(QStringLiteral("HKCR\\Directory\\Background\\shell"))));
    QVERIFY(
        blocked(sharedRegistryKeyRefusal(QStringLiteral("HKLM\\SOFTWARE\\Classes\\Applications"))));
}

void TestLeftoverCleanupGuard::fileTypeKeyKeepsItsLists() {
    QCOMPARE(sharedRegistryKeyRefusal(QStringLiteral("HKCR\\.txt\\OpenWithProgids")),
             QStringLiteral("kept: a file type's key lists what other programs registered too"));
    QVERIFY(blocked(sharedRegistryKeyRefusal(QStringLiteral("HKCU\\Software\\Classes\\.7z"))));
}

void TestLeftoverCleanupGuard::shellContainerKeepsEveryVerb() {
    QCOMPARE(sharedRegistryKeyRefusal(QStringLiteral("HKCR\\Drive\\shell")),
             QStringLiteral("kept: this key holds every program's verbs or shell handlers"));
    QVERIFY(blocked(
        sharedRegistryKeyRefusal(QStringLiteral("HKCR\\Directory\\shellex\\ContextMenuHandlers"))));
}

void TestLeftoverCleanupGuard::programsOwnVerbAndKeyStayAllowed() {
    QVERIFY(!blocked(sharedRegistryKeyRefusal(QStringLiteral("HKCR\\*\\shell\\HxD"))));
    QVERIFY(!blocked(
        sharedRegistryKeyRefusal(QStringLiteral("HKCR\\*\\shellex\\ContextMenuHandlers\\7-Zip"))));
    QVERIFY(!blocked(sharedRegistryKeyRefusal(QStringLiteral("HKLM\\SOFTWARE\\7-Zip"))));
    QVERIFY(!blocked(sharedRegistryKeyRefusal(QStringLiteral("HKCR\\7-Zip.7z"))));
}

QTEST_MAIN(TestLeftoverCleanupGuard)
#include "test_leftover_cleanup_guard.moc"
