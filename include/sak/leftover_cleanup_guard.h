// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/app_action_guards.h"
#include "sak/own_file_entry.h"

#include <QChar>
#include <QDir>
#include <QFileInfo>
#include <QLatin1Char>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <algorithm>

/// @file leftover_cleanup_guard.h
/// @brief Fail-closed target screens for the AI assistant's software.clean_leftovers op.
///
/// clean_leftovers drives CleanupWorker, which PERMANENTLY deletes whatever it is handed: files and
/// folders, whole registry key trees (RegDeleteTreeW), registry values, Windows services (sc
/// delete), scheduled tasks (schtasks /delete /f), and firewall rules (netsh ... delete rule). That
/// is the arbitrary-destruction surface a real technician needs -- but it is also exactly what a
/// prompt-injected/confused model could weaponize to brick the OS (delete HKLM\SYSTEM, sc delete
/// RpcSs, netsh ... delete rule name=all, remove C:\Windows\System32, ...).
///
/// The op is gated CATASTROPHIC (a human must confirm every item, even in Unattended), which is the
/// primary backstop. THESE guards are the second, independent layer: they refuse OS-critical /
/// unrecoverable / injection targets OUTRIGHT, before any item reaches the worker, so the tool
/// itself will not delete something that unboots the machine even if a human rubber-stamps the
/// confirm. Each returns a human-readable refusal reason, or an empty QString when the target is
/// allowed. Rejecting empty targets here also satisfies CleanupWorker's Q_ASSERT(!x.isEmpty())
/// preconditions (an empty path/name would otherwise abort a Debug build).
///
/// These are deliberately NOT a whitelist: the technician gets broad range within the space of
/// targets whose deletion is recoverable. The denylist encodes only the "do not brick the OS /
/// wipe a shared root" judgment the injectable model cannot be trusted to make.
namespace sak {

// A codepoint below U+0020 is a C0 control character; a screened name must stay printable.
inline constexpr char16_t kFirstPrintableCodepoint = 0x20;
// Upper length bounds per delete-target kind: a defense-in-depth screen against absurd names
// and paths (each distinct target keeps its own bound even where the value coincides).
inline constexpr int kMaxServiceNameLength = 256;
inline constexpr int kMaxScheduledTaskNameLength = 512;
inline constexpr int kMaxFirewallRuleNameLength = 512;
inline constexpr int kMaxCleanupPathLength = 4096;

/// A control character (< 0x20) or a shell/CLI wildcard ('*' or '?') in a name the op will pass to
/// an external tool or a Win32 API. Rule names may legitimately contain spaces/punctuation, so this
/// is applied to service/task/registry targets, not to firewall rule names (see below).
[[nodiscard]] inline bool cleanupNameHasControlOrWildcard(const QString& value) {
    return std::ranges::any_of(value, [](const QChar ch) {
        return ch.unicode() < kFirstPrintableCodepoint || ch == QLatin1Char('*') ||
               ch == QLatin1Char('?');
    });
}

/// Registry hives CleanupWorker actually supports (deleteRegistryKey/Value refuse anything else).
/// Returns true and fills @p subkeyOut (the remainder after the hive prefix) on a match.
[[nodiscard]] inline bool cleanupRegistryHive(const QString& fullKeyPath, QString& subkeyOut) {
    static const QStringList kHives = {QStringLiteral("HKLM\\"),
                                       QStringLiteral("HKCU\\"),
                                       QStringLiteral("HKCR\\")};
    const auto hive = std::ranges::find_if(kHives, [&fullKeyPath](const QString& candidate) {
        return fullKeyPath.startsWith(candidate, Qt::CaseInsensitive);
    });
    if (hive == kHives.cend()) {
        return false;
    }
    subkeyOut = fullKeyPath.mid(hive->size());
    return true;
}

/// Lower-cased, backslash-normalized subkey with leading/trailing/repeated separators collapsed, so
/// denylist comparisons are canonical regardless of the exact spelling the model supplied. The
/// registry API resolves "\\SYSTEM", "SYSTEM\\\\Foo", and "SYSTEM\\" to the same subkey, so a
/// separator trick must not let one evade a prefix/exact match.
[[nodiscard]] inline QString cleanupNormalizedSubkey(const QString& subkey) {
    QString normalized = subkey;
    normalized.replace(QLatin1Char('/'), QLatin1Char('\\'));
    const QStringList parts = normalized.split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    return parts.join(QLatin1Char('\\')).toLower();
}

/// True if @p postHivePath (the remainder AFTER the HKLM\\/HKCU\\/HKCR\\ prefix) collapses to
/// nothing once separators are canonicalized -- i.e. it targets the HIVE ROOT itself. The registry
/// API resolves "", "\\", "\\\\", and "/" all to the hive root, so RegDeleteTreeW(hive, L"") would
/// delete EVERY subkey/value of HKLM/HKCU/HKCR and RegOpenKeyExW(hive, L"") would open the root.
/// CleanupWorker refuses such a path fail-closed (defense-in-depth under
/// registryKeyDeletionRefusal). Pure; unit-testable without a live registry.
[[nodiscard]] inline bool cleanupRegistrySubkeyIsHiveRoot(const QString& postHivePath) {
    return cleanupNormalizedSubkey(postHivePath).isEmpty();
}

/// Registry subtrees where NOTHING may be deleted (prefix match at a key boundary). These are the
/// keys whose loss unboots the machine or breaks the security substrate.
///
/// The launch/logon-critical DESCENDANT subtrees below (exefile\\shell..., ProfileList, svchost,
/// the file-type command trees) are brick-critical yet live UNDER keys that are only exact-blocked
/// (exefile, ...\\CurrentVersion, ...) -- so without an explicit prefix entry a poisoned batch
/// could delete e.g. HKCR\\exefile\\shell\\open\\command (unlaunchable .exe files) or the
/// ProfileList SID mapping (login broken) even though the parent key itself is refused. They are
/// prefix-blocked so the whole brick-critical tree is refused; a rare app-added context-menu verb
/// under one of these is intentionally sacrificed to the do-not-brick judgment (the technician can
/// remove it by hand).
[[nodiscard]] inline const QStringList& cleanupDeniedRegistryPrefixes() {
    static const QStringList kPrefixes = {
        QStringLiteral("system"),
        QStringLiteral("sam"),
        QStringLiteral("security"),
        QStringLiteral("bcd00000000"),
        QStringLiteral("hardware"),
        QStringLiteral("components"),
        QStringLiteral("software\\microsoft\\cryptography"),
        QStringLiteral("software\\microsoft\\windows defender"),
        QStringLiteral("software\\policies"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\policies"),
        QStringLiteral("software\\microsoft\\windows nt\\currentversion\\winlogon"),
        QStringLiteral("software\\microsoft\\windows nt\\currentversion\\profilelist"),
        QStringLiteral("software\\microsoft\\windows nt\\currentversion\\svchost"),
        QStringLiteral("software\\wow6432node\\microsoft\\cryptography"),
        QStringLiteral("software\\wow6432node\\microsoft\\windows nt\\currentversion\\profilelist"),
        // File-type launch verbs (HKCR view and the HKLM/HKCU SOFTWARE\\Classes mirror): deleting
        // any of these shell\\...\\command keys breaks launching that whole file class.
        QStringLiteral("exefile\\shell"),
        QStringLiteral("comfile\\shell"),
        QStringLiteral("batfile\\shell"),
        QStringLiteral("cmdfile\\shell"),
        QStringLiteral("piffile\\shell"),
        QStringLiteral("lnkfile\\shell"),
        QStringLiteral("software\\classes\\exefile\\shell"),
        QStringLiteral("software\\classes\\comfile\\shell"),
        QStringLiteral("software\\classes\\batfile\\shell"),
        QStringLiteral("software\\classes\\cmdfile\\shell"),
        QStringLiteral("software\\classes\\piffile\\shell"),
        QStringLiteral("software\\classes\\lnkfile\\shell"),
    };
    return kPrefixes;
}

/// The bare shared roots: the SOFTWARE hive and its top branches, the HKCR COM roots
/// (CLSID/AppID/TypeLib/Interface), the all-files "*" key, and the bare file-type classes.
[[nodiscard]] inline QStringList cleanupDeniedRegistryExactRoots() {
    return {
        QStringLiteral("software"),
        QStringLiteral("software\\microsoft"),
        QStringLiteral("software\\microsoft\\windows"),
        QStringLiteral("software\\microsoft\\windows\\currentversion"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\run"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\runonce"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\explorer"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\uninstall"),
        QStringLiteral("software\\microsoft\\windows nt"),
        QStringLiteral("software\\microsoft\\windows nt\\currentversion"),
        QStringLiteral("software\\classes"),
        QStringLiteral("software\\clients"),
        QStringLiteral("software\\wow6432node"),
        QStringLiteral("software\\wow6432node\\microsoft"),
        QStringLiteral("software\\wow6432node\\microsoft\\windows"),
        QStringLiteral("software\\wow6432node\\microsoft\\windows\\currentversion"),
        QStringLiteral("clsid"),
        QStringLiteral("appid"),
        QStringLiteral("typelib"),
        QStringLiteral("interface"),
        QStringLiteral("*"),
        QStringLiteral("exefile"),
        QStringLiteral("comfile"),
        QStringLiteral("batfile"),
        QStringLiteral("cmdfile"),
        QStringLiteral("piffile"),
        QStringLiteral("lnkfile"),
        QStringLiteral("directory"),
        QStringLiteral("folder"),
    };
}

/// Executable/launch file-extension class registrations: deleting the key unregisters that
/// extension entirely (double-clicking a .exe/.lnk stops working). Blocked as the exact key;
/// a descendant such as .exe\\OpenWithProgids is a legitimate per-app leftover.
[[nodiscard]] inline QStringList cleanupDeniedRegistryExactLaunchExtensions() {
    return {
        QStringLiteral(".exe"),
        QStringLiteral(".com"),
        QStringLiteral(".bat"),
        QStringLiteral(".cmd"),
        QStringLiteral(".lnk"),
        QStringLiteral(".msc"),
        QStringLiteral(".sys"),
        QStringLiteral(".dll"),
        QStringLiteral("software\\classes\\.exe"),
        QStringLiteral("software\\classes\\.com"),
        QStringLiteral("software\\classes\\.bat"),
        QStringLiteral("software\\classes\\.cmd"),
        QStringLiteral("software\\classes\\.lnk"),
        QStringLiteral("software\\classes\\.msc"),
        QStringLiteral("software\\classes\\.sys"),
        QStringLiteral("software\\classes\\.dll"),
    };
}

/// SOFTWARE\\Classes mirror of the COM registries and launch classes (the HKLM/HKCU/WOW
/// view of what HKCR exposes at its root). Deleting the whole CLSID/AppID/TypeLib/Interface
/// tree breaks COM system-wide, and deleting a mirrored file-type class (exefile, ...)
/// breaks launching that class. Blocked as the EXACT key so a specific app-owned GUID/subkey
/// under them stays a cleanable leftover (mirrors the bare HKCR forms already blocked
/// above).
[[nodiscard]] inline QStringList cleanupDeniedRegistryExactClassesMirror() {
    return {
        QStringLiteral("software\\classes\\clsid"),
        QStringLiteral("software\\classes\\appid"),
        QStringLiteral("software\\classes\\typelib"),
        QStringLiteral("software\\classes\\interface"),
        QStringLiteral("software\\classes\\wow6432node\\clsid"),
        QStringLiteral("software\\classes\\wow6432node\\appid"),
        QStringLiteral("software\\classes\\wow6432node\\typelib"),
        QStringLiteral("software\\classes\\wow6432node\\interface"),
        QStringLiteral("software\\wow6432node\\classes\\clsid"),
        QStringLiteral("software\\wow6432node\\classes\\appid"),
        QStringLiteral("software\\wow6432node\\classes\\typelib"),
        QStringLiteral("software\\wow6432node\\classes\\interface"),
        QStringLiteral("software\\classes\\exefile"),
        QStringLiteral("software\\classes\\comfile"),
        QStringLiteral("software\\classes\\batfile"),
        QStringLiteral("software\\classes\\cmdfile"),
        QStringLiteral("software\\classes\\piffile"),
        QStringLiteral("software\\classes\\lnkfile"),
        QStringLiteral("software\\classes\\directory"),
        QStringLiteral("software\\classes\\folder"),
    };
}

/// Shared registry roots blocked only as the EXACT key -- a specific deeper key (an app's own
/// subkey) is a legitimate leftover, but deleting one of these whole trees is catastrophic. Built
/// from the three category tables above so no single table exceeds the complexity budget.
[[nodiscard]] inline const QStringList& cleanupDeniedRegistryExact() {
    static const QStringList kExact = cleanupDeniedRegistryExactRoots() +
                                      cleanupDeniedRegistryExactLaunchExtensions() +
                                      cleanupDeniedRegistryExactClassesMirror();
    return kExact;
}

/// True if @p normalizedSubkey lands in an OS-critical registry subtree (prefix block).
[[nodiscard]] inline QString cleanupProtectedRegistrySubtree(const QString& normalizedSubkey) {
    const QStringList& prefixes = cleanupDeniedRegistryPrefixes();
    const auto prefix =
        std::ranges::find_if(prefixes, [&normalizedSubkey](const QString& candidate) {
            return normalizedSubkey == candidate ||
                   normalizedSubkey.startsWith(candidate + QLatin1Char('\\'));
        });
    return prefix == prefixes.cend() ? QString() : *prefix;
}

/// A key of another ordinary account, "HKU\<S-1-5-21-...>\rest", as the same key would be named in
/// that account's own session, "HKCU\rest", so every screen judges it by the rules HKCU keys get
/// (owner ruling 2026-11-17). Any other path, the bare account key and its _Classes hive included,
/// as it is: the screens refuse those.
[[nodiscard]] inline QString accountKeyAsCurrentUser(const QString& path) {
    static const QRegularExpression kAccountKey(
        QStringLiteral(R"(^(?:HKU|HKEY_USERS)\\S-1-5-21(?:-\d+)+\\(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = kAccountKey.match(path.trimmed());
    return match.hasMatch() ? QStringLiteral("HKCU\\") + match.captured(1) : path;
}

/// Screen a registry KEY-tree deletion (RegDeleteTreeW deletes the key and ALL subkeys).
[[nodiscard]] inline QString registryKeyDeletionRefusal(const QString& fullKeyPath) {
    const QString path = fullKeyPath.trimmed();
    if (path.isEmpty()) {
        return QStringLiteral("empty registry key path");
    }
    if (cleanupNameHasControlOrWildcard(path)) {
        return QStringLiteral("registry key path contains a control or wildcard character");
    }
    QString subkey;
    if (!cleanupRegistryHive(path, subkey)) {
        return QStringLiteral("registry key must start with HKLM\\, HKCU\\ or HKCR\\");
    }
    const QString normalized = cleanupNormalizedSubkey(subkey);
    if (normalized.isEmpty()) {
        return QStringLiteral("refusing to delete an entire registry hive root");
    }
    const QString subtree = cleanupProtectedRegistrySubtree(normalized);
    if (!subtree.isEmpty()) {
        return QStringLiteral("refusing to delete a protected system registry subtree (%1)")
            .arg(subtree);
    }
    if (cleanupDeniedRegistryExact().contains(normalized)) {
        return QStringLiteral(
            "refusing to delete a shared registry root key; delete a specific "
            "subkey instead");
    }
    return {};
}

/// Screen a registry VALUE deletion. Deleting a single value is far narrower than deleting a key
/// tree, so a value under a shared root (e.g. a Run value = a startup leftover) is ALLOWED; only
/// the OS-critical subtrees (SYSTEM/SAM/SECURITY/...) are still refused.
[[nodiscard]] inline QString registryValueDeletionRefusal(const QString& keyPath,
                                                          const QString& valueName) {
    const QString path = keyPath.trimmed();
    if (path.isEmpty()) {
        return QStringLiteral("empty registry key path");
    }
    if (valueName.trimmed().isEmpty()) {
        return QStringLiteral("empty registry value name");
    }
    if (cleanupNameHasControlOrWildcard(path) || cleanupNameHasControlOrWildcard(valueName)) {
        return QStringLiteral("registry value target contains a control or wildcard character");
    }
    QString subkey;
    if (!cleanupRegistryHive(path, subkey)) {
        return QStringLiteral("registry key must start with HKLM\\, HKCU\\ or HKCR\\");
    }
    const QString normalized = cleanupNormalizedSubkey(subkey);
    if (normalized.isEmpty()) {
        return QStringLiteral("refusing to delete a value directly under a hive root");
    }
    const QString subtree = cleanupProtectedRegistrySubtree(normalized);
    if (!subtree.isEmpty()) {
        return QStringLiteral("refusing to modify a protected system registry subtree (%1)")
            .arg(subtree);
    }
    return {};
}

/// Named Windows services whose deletion breaks boot, security, or core OS function. Lower-cased.
[[nodiscard]] inline QStringList cleanupCriticalServiceNames() {
    return {
        QStringLiteral("rpcss"),
        QStringLiteral("rpceptmapper"),
        QStringLiteral("dcomlaunch"),
        QStringLiteral("lsm"),
        QStringLiteral("brokerinfrastructure"),
        QStringLiteral("power"),
        QStringLiteral("plugplay"),
        QStringLiteral("schedule"),
        QStringLiteral("winmgmt"),
        QStringLiteral("eventlog"),
        QStringLiteral("eventsystem"),
        QStringLiteral("systemeventsbroker"),
        QStringLiteral("mpssvc"),
        QStringLiteral("windefend"),
        QStringLiteral("wdnissvc"),
        QStringLiteral("wscsvc"),
        QStringLiteral("securityhealthservice"),
        QStringLiteral("dnscache"),
        QStringLiteral("dhcp"),
        QStringLiteral("nsi"),
        QStringLiteral("netprofm"),
        QStringLiteral("nlasvc"),
        QStringLiteral("bfe"),
        QStringLiteral("lanmanserver"),
        QStringLiteral("lanmanworkstation"),
        QStringLiteral("gpsvc"),
        QStringLiteral("profsvc"),
        QStringLiteral("themes"),
        QStringLiteral("audiosrv"),
        QStringLiteral("audioendpointbuilder"),
        QStringLiteral("coremessagingregistrar"),
        QStringLiteral("samss"),
        QStringLiteral("trustedinstaller"),
        QStringLiteral("wuauserv"),
        QStringLiteral("cryptsvc"),
        QStringLiteral("msiserver"),
        QStringLiteral("appinfo"),
        QStringLiteral("shellhwdetection"),
        QStringLiteral("staterepository"),
        QStringLiteral("usermanager"),
        QStringLiteral("w32time"),
        QStringLiteral("wlansvc"),
        QStringLiteral("wcmsvc"),
        QStringLiteral("termservice"),
        QStringLiteral("usosvc"),
        QStringLiteral("wdiservicehost"),
    };
}

/// The BOOT_START / system drivers whose deletion makes Windows fail to boot on the next restart.
[[nodiscard]] inline QStringList cleanupCriticalDriverNames() {
    // clang-format off
    return {
        // BOOT_START / system drivers: the storage, bus, filesystem, and crypto stack the loader
        // needs to reach and mount the OS. Deleting any of these service keys (sc delete) makes
        // Windows fail to boot on the next restart. None is ever a legitimate application leftover.
        QStringLiteral("disk"),
        QStringLiteral("partmgr"),
        QStringLiteral("mountmgr"),
        QStringLiteral("volmgr"),
        QStringLiteral("volmgrx"),
        QStringLiteral("volsnap"),
        QStringLiteral("volume"),
        QStringLiteral("fvevol"),
        QStringLiteral("rdyboost"),
        QStringLiteral("spaceport"),
        QStringLiteral("storahci"),
        QStringLiteral("stornvme"),
        QStringLiteral("storport"),
        QStringLiteral("msahci"),
        QStringLiteral("atapi"),
        QStringLiteral("ataport"),
        QStringLiteral("pciide"),
        QStringLiteral("pci"),
        QStringLiteral("intelide"),
        QStringLiteral("amdsata"),
        QStringLiteral("amdxata"),
        QStringLiteral("iastorv"),
        QStringLiteral("acpi"),
        QStringLiteral("acpiex"),
        QStringLiteral("msisadrv"),
        QStringLiteral("pdc"),
        QStringLiteral("vdrvroot"),
        QStringLiteral("vmbus"),
        QStringLiteral("fltmgr"),
        QStringLiteral("ntfs"),
        QStringLiteral("fastfat"),
        QStringLiteral("refs"),
        QStringLiteral("refsv1"),
        QStringLiteral("cldflt"),
        QStringLiteral("bindflt"),
        QStringLiteral("wof"),
        QStringLiteral("clfs"),
        QStringLiteral("ksecdd"),
        QStringLiteral("ksecpkg"),
        QStringLiteral("cng"),
        QStringLiteral("tpm"),
        QStringLiteral("wdf01000"),
        QStringLiteral("wdfldr"),
    };
    // clang-format on
}

/// Critical Windows services whose deletion breaks boot, security, or core OS function.
/// Lower-cased. Built from the named-service and boot-driver tables above so no single table
/// exceeds the complexity budget.
[[nodiscard]] inline const QSet<QString>& cleanupCriticalServices() {
    static const QStringList kNames = cleanupCriticalServiceNames() + cleanupCriticalDriverNames();
    static const QSet<QString> kServices(kNames.cbegin(), kNames.cend());
    return kServices;
}

/// Screen a Windows service deletion (sc stop + sc delete).
[[nodiscard]] inline QString serviceDeletionRefusal(const QString& serviceName) {
    const QString name = serviceName.trimmed();
    if (name.isEmpty()) {
        return QStringLiteral("empty service name");
    }
    if (name.size() > kMaxServiceNameLength) {
        return QStringLiteral("service name is too long");
    }
    if (cleanupNameHasControlOrWildcard(name)) {
        return QStringLiteral("service name contains a control or wildcard character");
    }
    if (name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char('/')) ||
        name.contains(QLatin1Char('"')) || name.contains(QLatin1Char('='))) {
        return QStringLiteral("service name contains an invalid character");
    }
    if (cleanupCriticalServices().contains(name.toLower())) {
        return QStringLiteral("refusing to delete a critical Windows service (%1)").arg(name);
    }
    return {};
}

/// Screen a scheduled-task deletion (schtasks /delete /tn <name> /f). The whole \\Microsoft\\ task
/// tree (the OS's own tasks) is refused; app leftovers live at the root or in a vendor folder.
[[nodiscard]] inline QString scheduledTaskDeletionRefusal(const QString& taskName) {
    const QString name = taskName.trimmed();
    if (name.isEmpty()) {
        return QStringLiteral("empty scheduled-task name");
    }
    if (name.size() > kMaxScheduledTaskNameLength) {
        return QStringLiteral("scheduled-task name is too long");
    }
    if (cleanupNameHasControlOrWildcard(name)) {
        return QStringLiteral("scheduled-task name contains a control or wildcard character");
    }
    QString normalized = name;
    normalized.replace(QLatin1Char('/'), QLatin1Char('\\'));
    while (normalized.startsWith(QLatin1Char('\\'))) {
        normalized.remove(0, 1);
    }
    const QString lower = normalized.toLower();
    if (lower.isEmpty()) {
        return QStringLiteral("refusing to delete the scheduled-task root");
    }
    if (lower == QLatin1String("microsoft") || lower.startsWith(QLatin1String("microsoft\\"))) {
        return QStringLiteral("refusing to delete a Windows/Microsoft scheduled task");
    }
    return {};
}

/// Screen a firewall-rule deletion (netsh advfirewall firewall delete rule name=<name>). Rule names
/// legitimately contain spaces and punctuation, so only control chars are rejected -- but the
/// special token "all" deletes EVERY rule and is refused (a specific rule must be named).
[[nodiscard]] inline QString firewallRuleDeletionRefusal(const QString& ruleName) {
    const QString name = ruleName.trimmed();
    if (name.isEmpty()) {
        return QStringLiteral("empty firewall rule name");
    }
    if (name.size() > kMaxFirewallRuleNameLength) {
        return QStringLiteral("firewall rule name is too long");
    }
    if (std::ranges::any_of(name, [](const QChar ch) {
            return ch.unicode() < kFirstPrintableCodepoint;
        })) {
        return QStringLiteral("firewall rule name contains a control character");
    }
    // netsh strips a surrounding double-quote group, so a quoted name=all bypasses the bare-token
    // check below and still deletes EVERY rule. A real firewall rule name never contains a double
    // quote, so refuse it outright (also blocks any other quote/token injection into netsh).
    if (name.contains(QLatin1Char('"'))) {
        return QStringLiteral("firewall rule name contains a double-quote character");
    }
    if (name.compare(QLatin1String("all"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral(
            "refusing firewall wildcard name=all (deletes ALL rules); name a "
            "specific rule");
    }
    return {};
}

/// True if @p path contains an NTFS 8.3 short-name component: a tilde followed by a digit (e.g.
/// PROGRA~1). Win32 resolves such a component to its long-name target, which the guard CANNOT
/// expand lexically -- so "C:\\PROGRA~1" would slip the long-name shared-root denylist below yet
/// the worker still deletes the real Program Files tree. Model input from scan_leftovers is always
/// long-form, so a short-name component is refused fail-closed (the technician supplies the full
/// long path).
[[nodiscard]] inline bool cleanupHasShortNameComponent(const QString& path) {
    static const QRegularExpression kShortName(QStringLiteral("~[0-9]"));
    return kShortName.match(path).hasMatch();
}

/// Lower-cased path with each component's trailing dots and spaces stripped, mirroring how Win32
/// resolves a path (it discards trailing '.' and ' ' from every component). Without this,
/// "C:\\Windows." or "C:\\Program Files " would slip the root/system denylist below while the
/// worker still deletes the real protected target.
[[nodiscard]] inline QString cleanupCanonicalLower(const QString& cleanedAbsolutePath) {
    QStringList segments = cleanedAbsolutePath.split(QLatin1Char('/'));
    for (QString& segment : segments) {
        while (segment.endsWith(QLatin1Char('.')) || segment.endsWith(QLatin1Char(' '))) {
            segment.chop(1);
        }
    }
    return segments.join(QLatin1Char('/')).toLower();
}

/// Directories that are shared system/user roots: blocked as the EXACT path (a specific subfolder
/// under them -- e.g. Program Files\\Vendor or Documents\\SomeApp -- is a legitimate leftover and
/// stays allowed). Includes the per-user shell-data folder ROOTS (Documents/Desktop/Downloads/...)
/// and the Public shell roots, so a poisoned batch cannot wipe a user's entire Documents/Desktop
/// tree while a genuine app subfolder under them stays cleanable.
[[nodiscard]] inline const QRegularExpression& cleanupSharedRootDirRegex() {
    static const QRegularExpression kRegex(QStringLiteral(
        "^[a-z]:/(program files|program files \\(x86\\)|"
        "program files/common files|program files \\(x86\\)/common files|"
        "programdata|users|"
        "users/public|windows|users/[^/]+|users/[^/]+/appdata|"
        "users/[^/]+/appdata/local|users/[^/]+/appdata/roaming|"
        "users/[^/]+/appdata/locallow|"
        "users/[^/]+/(documents|desktop|downloads|pictures|music|videos|favorites|contacts|"
        "links|searches|saved games|onedrive( - [^/]+)?)|"
        "users/public/(documents|desktop|downloads|pictures|music|videos|libraries))$"));
    return kRegex;
}

/// Boot / system-critical roots that are NEVER a legitimate application leftover: refused as the
/// path AND its whole subtree (unlike the shared roots, no subfolder under these is ever
/// cleanable). The Windows directory is included here UNCONDITIONALLY (any drive) so its subtree
/// stays protected even if %SystemRoot% is unset, malformed, or attacker-redirected -- the
/// %SystemRoot%-based check in filePathDeletionRefusal only ADDS a non-standard install location,
/// it can no longer be the sole shield for the real Windows tree.
[[nodiscard]] inline const QRegularExpression& cleanupCriticalTreeRegex() {
    static const QRegularExpression kRegex(
        QStringLiteral("^[a-z]:/(windows|bootmgr|boot|efi|recovery|\\$recycle\\.bin|"
                       "system volume information|hiberfil\\.sys|pagefile\\.sys|swapfile\\.sys|"
                       "bootsect\\.bak|bootnxt|config\\.msi)(/.*)?$"));
    return kRegex;
}

/// Login / credential / class-registration data that lives UNDER a shared user or machine root yet
/// is never a recoverable application leftover: the per-user registry hives (NTUSER.DAT,
/// UsrClass.dat and their log/transaction files) and the machine crypto key store. Deleting any of
/// these breaks login, DPAPI/credentials, or per-user COM. Refused as the exact file or subtree.
[[nodiscard]] inline const QRegularExpression& cleanupCriticalDataFileRegex() {
    static const QRegularExpression kRegex(
        QStringLiteral("^[a-z]:/(users/[^/]+/(ntuser\\.dat.*|"
                       "appdata/local/microsoft/windows/usrclass\\.dat.*)|"
                       "programdata/microsoft/crypto(/.*)?)$"));
    return kRegex;
}

/// Whether the leaf @p path is a reparse point of any kind (symbolic link, junction, mount point,
/// app execution alias, cloud placeholder...), read fresh from its own attributes, never followed.
/// A .lnk shortcut carries no reparse point: it is an ordinary file and passes.
[[nodiscard]] inline bool cleanupLeafIsLink(const QString& path) {
    return ownEntryIsReparsePoint(path);
}

/// Screen a file/folder deletion. Reuses the shared UNC/device + reparse screens (so a
/// symlink/junction target -- leaf or ancestor -- cannot leak an NTLM hash or escape the check),
/// then refuses drive roots, the Windows system tree, and shared system/user root directories.
// Lexical (string-only) screens that need no path resolution: empty, over-length, non-drive-letter,
// UNC/device, symlink/junction (leaf or ancestor), or an 8.3 short-name component. Split out so
// filePathDeletionRefusal stays within the complexity budget.
[[nodiscard]] inline QString cleanupFilePathStringRefusal(const QString& path,
                                                          bool allowLeafReparsePoint = false) {
    if (path.isEmpty()) {
        return QStringLiteral("empty path");
    }
    if (path.size() > kMaxCleanupPathLength) {
        return QStringLiteral("path is too long");
    }
    // A NUL or other control char makes Win32 truncate the path at that byte, so the executed
    // deletion target would differ from the validated/displayed string; '*'/'?' are wildcards
    // (and illegal in real Windows filenames). Refuse them fail-closed before any screening.
    if (cleanupNameHasControlOrWildcard(path)) {
        return QStringLiteral("path contains a control or wildcard character");
    }
    static const QRegularExpression kRawDriveRe(QStringLiteral("^[A-Za-z]:[\\\\/]"));
    if (!kRawDriveRe.match(path).hasMatch()) {
        return QStringLiteral("path must be an absolute drive-letter path");
    }
    if (isNetworkOrDevicePath(path)) {
        return QStringLiteral("refusing a UNC/device path");
    }
    // Ancestors first (pathHasReparsePointAncestor reads each one's own attributes, root to leaf),
    // then the leaf by its own attributes: any reparse point, and NOT a .lnk shortcut, which Qt's
    // isSymLink() (and so pathReparseUnsafe) counts as a link. A shortcut is an ordinary file,
    // opened and deleted as itself; refusing it left every Start Menu shortcut behind.
    const bool reparse_unsafe = pathHasReparsePointAncestor(path) ||
                                (!allowLeafReparsePoint && cleanupLeafIsLink(path));
    if (reparse_unsafe) {
        return QStringLiteral("refusing a symlink/junction path (or one nested under one)");
    }
    if (cleanupHasShortNameComponent(path)) {
        return QStringLiteral(
            "path contains an 8.3 short-name component; supply the full long path");
    }
    return {};
}

[[nodiscard]] inline QString cleanupDeletionScreenPath(const QString& path,
                                                       bool allowLeafReparsePoint) {
    const QFileInfo info(path);
    if (allowLeafReparsePoint) {
        return info.absoluteFilePath();
    }
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

[[nodiscard]] inline QString filePathDeletionRefusal(const QString& rawPath,
                                                     bool allowLeafReparsePoint = false) {
    const QString path = rawPath.trimmed();
    const QString string_refusal = cleanupFilePathStringRefusal(path, allowLeafReparsePoint);
    if (!string_refusal.isEmpty()) {
        return string_refusal;
    }
    // Resolve DOS-device / SUBST aliases (and symlinks) to the REAL target when the path exists, so
    // an alias such as `subst X: C:\Windows` cannot smuggle a protected path past the drive-letter
    // screens below (the kernel resolves X:\ to C:\Windows at delete time, but a lexical
    // absoluteFilePath would keep "x:/..." and slip every check). canonicalFilePath() is empty for
    // a nonexistent path -- deleting one is a no-op -- so fall back to the lexical absolute path.
    // A reparse entry explicitly selected for LINK-only deletion must be screened by its own
    // lexical name. canonicalFilePath follows the leaf and would validate/delete the target's
    // identity instead of the link opened with FILE_FLAG_OPEN_REPARSE_POINT.
    const QString clean = cleanupDeletionScreenPath(path, allowLeafReparsePoint);
    // A DOS-device / SUBST alias (or a symlink) can resolve to a UNC/device target; re-screen the
    // RESOLVED path so an aliased or reparse target that canonicalized to \\host\share can never
    // slip the local drive-letter checks below and be certified a safe local delete. (A mapped
    // network drive letter that stays a bare letter after canonicalization is a residual: rejecting
    // it needs a GetDriveType(DRIVE_REMOTE) probe outside this pure string screen.)
    if (isNetworkOrDevicePath(clean)) {
        return QStringLiteral("refusing a path that resolves to a UNC/device target");
    }
    const QString lower = cleanupCanonicalLower(clean);
    static const QRegularExpression kDriveRootRe(QStringLiteral("^[a-z]:/?$"));
    if (kDriveRootRe.match(lower).hasMatch()) {
        return QStringLiteral("refusing a drive root");
    }
    QString systemRoot = QDir::fromNativeSeparators(
        qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")));
    systemRoot = QDir::cleanPath(systemRoot).toLower();
    if (lower == systemRoot || lower.startsWith(systemRoot + QLatin1Char('/'))) {
        return QStringLiteral("refusing a path inside the Windows system directory");
    }
    if (cleanupCriticalTreeRegex().match(lower).hasMatch()) {
        return QStringLiteral("refusing a boot/system-critical path");
    }
    if (cleanupCriticalDataFileRegex().match(lower).hasMatch()) {
        return QStringLiteral(
            "refusing a login/credential-critical file (registry hive or machine crypto keys)");
    }
    if (cleanupSharedRootDirRegex().match(lower).hasMatch()) {
        return QStringLiteral(
            "refusing a shared system/user root directory; delete a specific "
            "subfolder instead");
    }
    return {};
}

/// Delete-TIME re-verification for the file/folder cleanup path (the ancestor-junction-swap TOCTOU
/// close). filePathDeletionRefusal screens a path STRING at validate time, but CleanupWorker
/// deletes later by re-resolving that string. A local attacker who swaps an ANCESTOR directory into
/// a junction between validate and delete makes the same string resolve to a DIFFERENT real target
/// (a leftover subfolder "cache" replaced by a junction to C:\\Windows\\System32). Leaf reparse is
/// already screened; the ancestor swap is not. So at delete time the worker opens a handle to the
/// item (FILE_FLAG_OPEN_REPARSE_POINT, no leaf-follow) and reads the object's REAL path via
/// GetFinalPathNameByHandleW -- with every ancestor junction/symlink resolved to its true target --
/// and passes it here as @p handleFinalPath (\\?\ already stripped). This refuses the deletion when
/// that real path (a) cannot be resolved, (b) lands in a protected/critical/root/UNC location, or
/// (c) no longer matches the validated @p requestedPath (ANY ancestor was swapped, even to a benign
/// but wrong target the human never confirmed). Empty QString => the real target is exactly the
/// validated path and is safe to delete; the worker then deletes BY HANDLE so no third path
/// resolution can re-open the swap window. Pure/string-only so it is unit-testable without a live
/// junction.
[[nodiscard]] inline QString cleanupHandleRedirectRefusal(const QString& requestedPath,
                                                          const QString& handleFinalPath,
                                                          bool allowLeafReparsePoint = false) {
    if (handleFinalPath.trimmed().isEmpty()) {
        return QStringLiteral("could not resolve the real deletion target");
    }
    const QString protectedRefusal = filePathDeletionRefusal(handleFinalPath,
                                                             allowLeafReparsePoint);
    if (!protectedRefusal.isEmpty()) {
        return QStringLiteral("delete target resolved to a protected location (%1)")
            .arg(protectedRefusal);
    }
    const QString wantLower = cleanupCanonicalLower(QDir::cleanPath(requestedPath));
    const QString gotLower = cleanupCanonicalLower(QDir::cleanPath(handleFinalPath));
    if (wantLower != gotLower) {
        return QStringLiteral(
            "delete target was redirected from the validated path (possible junction/symlink "
            "swap)");
    }
    return {};
}

// ---------------------------------------------------------------------------------------------
// Shared items: what holds other programs' things side by side, by its name alone.
//
// The lists below are ported from WinAppMigrator (MIT, Copyright (c) 2026 Randy Northrup;
// crates/winappmigrator-core/src/install_source.rs SHARED_FOLDER_NAMES, near_match.rs
// NEVER_OFFERED and its companions, registry_scan.rs SHARED_REGISTRY_KEYS; see
// THIRD_PARTY_LICENSES.md). WinAppMigrator uses them to keep a migration from TAKING another
// program's things; here they keep an uninstall cleanup from DELETING them. A leftover named by
// one of these is kept whatever matched it: these folders and keys are never one program's.
// ---------------------------------------------------------------------------------------------

/// Folder names that hold unrelated things side by side (WinAppMigrator SHARED_FOLDER_NAMES).
/// One of these is never a program's own folder, however many of its files sit under it.
[[nodiscard]] inline const QSet<QString>& cleanupSharedFolderNames() {
    static const QSet<QString> kNames = {
        QStringLiteral("program files"),
        QStringLiteral("program files (x86)"),
        QStringLiteral("program files (arm)"),
        QStringLiteral("programdata"),
        QStringLiteral("common files"),
        QStringLiteral("microsoft shared"),
        QStringLiteral("appdata"),
        QStringLiteral("local"),
        QStringLiteral("locallow"),
        QStringLiteral("roaming"),
        QStringLiteral("programs"),
        QStringLiteral("users"),
        QStringLiteral("public"),
        QStringLiteral("documents"),
        QStringLiteral("desktop"),
        QStringLiteral("microsoft"),
        QStringLiteral("windows"),
        QStringLiteral("package cache"),
    };
    return kNames;
}

/// Folder names that are Windows' or everyone's (WinAppMigrator NEVER_OFFERED), compared with
/// the whole name, ignoring case.
[[nodiscard]] inline const QSet<QString>& cleanupNeverOwnedFolderNames() {
    // clang-format off
    static const QSet<QString> kNames = {
        QStringLiteral("application data"), QStringLiteral("cache"),
        QStringLiteral("common files"), QStringLiteral("crashdumps"),
        QStringLiteral("desktop"), QStringLiteral("documents"),
        QStringLiteral("dotnet"), QStringLiteral("drivers"),
        QStringLiteral("iis"), QStringLiteral("iis express"),
        QStringLiteral("installer"), QStringLiteral("installshield installation information"),
        QStringLiteral("internet explorer"), QStringLiteral("local"),
        QStringLiteral("locallow"), QStringLiteral("logs"),
        QStringLiteral("microsoft"), QStringLiteral("microsoft shared"),
        QStringLiteral("microsoft.net"), QStringLiteral("modifiablewindowsapps"),
        QStringLiteral("msbuild"), QStringLiteral("oem"),
        QStringLiteral("package cache"), QStringLiteral("packages"),
        QStringLiteral("program files"), QStringLiteral("program files (arm)"),
        QStringLiteral("program files (x86)"), QStringLiteral("programdata"),
        QStringLiteral("public"), QStringLiteral("reference assemblies"),
        QStringLiteral("regid.1991-06.com.microsoft"), QStringLiteral("roaming"),
        QStringLiteral("softwaredistribution"), QStringLiteral("ssh"),
        QStringLiteral("start menu"), QStringLiteral("startup"),
        QStringLiteral("system32"), QStringLiteral("syswow64"),
        QStringLiteral("temp"), QStringLiteral("templates"),
        QStringLiteral("tmp"), QStringLiteral("uninstall information"),
        QStringLiteral("users"), QStringLiteral("usoprivate"),
        QStringLiteral("usoshared"), QStringLiteral("windows"),
        QStringLiteral("windowsapps"), QStringLiteral("windowspowershell"),
    };
    // clang-format on
    return kNames;
}

/// Windows' own folders go by these (WinAppMigrator NEVER_OFFERED_PREFIXES), such as
/// "Windows Defender", "Windows NT" and "Windows.old".
[[nodiscard]] inline const QStringList& cleanupNeverOwnedFolderPrefixes() {
    static const QStringList kPrefixes = {
        QStringLiteral("windows "),
        QStringLiteral("windows.old"),
    };
    return kPrefixes;
}

/// Nothing below one of these is any one program's, whatever it is called (WinAppMigrator
/// NEVER_OFFERED_BELOW). Not "Common Files", where a vendor can keep what only its own products
/// use.
[[nodiscard]] inline const QSet<QString>& cleanupNeverOwnedBelow() {
    static const QSet<QString> kNames = {
        QStringLiteral("dotnet"),
        QStringLiteral("installshield installation information"),
        QStringLiteral("internet explorer"),
        QStringLiteral("microsoft"),
        QStringLiteral("microsoft shared"),
        QStringLiteral("microsoft.net"),
        QStringLiteral("windows"),
        QStringLiteral("windowsapps"),
        QStringLiteral("windowspowershell"),
    };
    return kNames;
}

/// What is in "Common Files" and of no one vendor, with everything in it (WinAppMigrator
/// NEVER_OFFERED_IN_COMMON_FILES).
[[nodiscard]] inline const QSet<QString>& cleanupSharedInCommonFiles() {
    static const QSet<QString> kNames = {
        QStringLiteral("designer"),
        QStringLiteral("installshield"),
        QStringLiteral("merge modules"),
        QStringLiteral("odbc"),
        QStringLiteral("services"),
        QStringLiteral("speechengines"),
        QStringLiteral("system"),
    };
    return kNames;
}

/// @p path split into lower-cased segments, '\' or '/' separated, trailing dots and spaces dropped
/// as Windows drops them, the drive first.
[[nodiscard]] inline QStringList cleanupLowerSegments(const QString& path) {
    QString text = path.trimmed();
    text.replace(QLatin1Char('/'), QLatin1Char('\\'));
    QStringList segments = text.split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    for (QString& segment : segments) {
        while (segment.endsWith(QLatin1Char('.')) || segment.endsWith(QLatin1Char(' '))) {
            segment.chop(1);
        }
        segment = segment.toLower();
    }
    return segments;
}

/// Whether @p name (lower case) says by itself that a folder is Windows' or everyone's.
[[nodiscard]] inline bool cleanupNameIsEveryones(const QString& name) {
    return cleanupNeverOwnedFolderNames().contains(name) ||
           cleanupSharedFolderNames().contains(name) ||
           std::ranges::any_of(cleanupNeverOwnedFolderPrefixes(),
                               [&name](const QString& prefix) { return name.startsWith(prefix); });
}

/// Where the folders that may say a path is everyone's start: after a Start Menu
/// ("...\Microsoft\Windows\Start Menu\"), whose Programs and Startup folders hold each program's
/// own shortcuts and folders below a Microsoft folder; the drive's first folder otherwise.
[[nodiscard]] inline qsizetype cleanupFirstOwnerSegment(const QStringList& segments) {
    constexpr qsizetype kStartMenuDepth = 2;  // "microsoft\windows" above "start menu"
    for (qsizetype index = kStartMenuDepth; index < segments.size(); ++index) {
        if (segments.at(index) == QLatin1String("start menu") &&
            segments.at(index - 1) == QLatin1String("windows") &&
            segments.at(index - kStartMenuDepth) == QLatin1String("microsoft")) {
            return index + 1;
        }
    }
    return 1;
}

/// Whether a folder above the last segment of @p segments says everything below it is Windows'
/// or everyone's. The segment after "users" is an account's name, which is up to whoever named it.
[[nodiscard]] inline QString cleanupEveryonesAncestor(const QStringList& segments) {
    for (qsizetype index = cleanupFirstOwnerSegment(segments); index + 1 < segments.size();
         ++index) {
        const QString& above = segments.at(index);
        const bool is_an_account = segments.at(index - 1) == QLatin1String("users");
        if (is_an_account) {
            continue;
        }
        const bool below_a_name = cleanupNeverOwnedBelow().contains(above) ||
                                  std::ranges::any_of(cleanupNeverOwnedFolderPrefixes(),
                                                      [&above](const QString& prefix) {
                                                          return above.startsWith(prefix);
                                                      });
        const bool in_common_files = above == QLatin1String("common files") &&
                                     cleanupSharedInCommonFiles().contains(segments.at(index + 1));
        if (below_a_name || in_common_files) {
            return above;
        }
    }
    return {};
}

/// Why a file or folder leftover is kept for its name alone, or empty when its name says nothing
/// against it. A folder is kept when its own name is Windows' or everyone's; a file or folder is
/// kept when a folder above it is. A Start Menu's own folders ("Programs", "Startup") are kept,
/// and what is below them is each program's.
[[nodiscard]] inline QString sharedPathNameRefusal(const QString& path, bool is_folder) {
    const QStringList segments = cleanupLowerSegments(path);
    constexpr qsizetype kDriveAndOneFolder = 2;
    if (segments.size() < kDriveAndOneFolder) {
        return QStringLiteral("kept: a drive is never a program's");
    }
    if (is_folder && cleanupNameIsEveryones(segments.constLast())) {
        return QStringLiteral("kept: a folder named \"%1\" holds what is Windows' or everyone's")
            .arg(segments.constLast());
    }
    const QString ancestor = cleanupEveryonesAncestor(segments);
    if (!ancestor.isEmpty()) {
        return QStringLiteral("kept: it is inside \"%1\", which is Windows' or everyone's")
            .arg(ancestor);
    }
    return {};
}

/// Keys that hold every program's entries side by side (WinAppMigrator SHARED_REGISTRY_KEYS),
/// written below a hive with no WOW6432Node: a whole one of these is never one program's. A
/// single value in one still is.
[[nodiscard]] inline const QSet<QString>& cleanupSharedRegistryKeys() {
    // clang-format off
    static const QSet<QString> kKeys = {
        QStringLiteral("software"),
        QStringLiteral("software\\classes"),
        QStringLiteral("software\\classes\\clsid"),
        QStringLiteral("software\\classes\\interface"),
        QStringLiteral("software\\classes\\typelib"),
        QStringLiteral("software\\classes\\appid"),
        QStringLiteral("software\\classes\\applications"),
        QStringLiteral("software\\classes\\directory"),
        QStringLiteral("software\\classes\\directory\\background"),
        QStringLiteral("software\\classes\\directory\\background\\shell"),
        QStringLiteral("software\\classes\\directory\\shell"),
        QStringLiteral("software\\classes\\*"),
        QStringLiteral("software\\classes\\*\\shell"),
        QStringLiteral("software\\clients"),
        QStringLiteral("software\\microsoft"),
        QStringLiteral("software\\microsoft\\windows"),
        QStringLiteral("software\\microsoft\\windows\\currentversion"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\app paths"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\explorer"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\run"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\runonce"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\shareddlls"),
        QStringLiteral("software\\microsoft\\windows\\currentversion\\uninstall"),
        QStringLiteral("software\\microsoft\\windows nt"),
        QStringLiteral("software\\microsoft\\windows nt\\currentversion"),
        QStringLiteral("software\\policies"),
        QStringLiteral("software\\registeredapplications"),
    };
    // clang-format on
    return kKeys;
}

/// @p fullKeyPath ("HKLM\...", "HKCU\...", "HKCR\...") as the shared-key rules compare it:
/// lower case, below the hive, with HKCR read as software\classes and every WOW6432Node dropped,
/// since both views hold every program's entries the same way. Empty for any other hive.
[[nodiscard]] inline QString cleanupPlainRegistryKey(const QString& full_key_path) {
    QString subkey;
    if (!cleanupRegistryHive(full_key_path.trimmed(), subkey)) {
        return {};
    }
    QStringList parts = cleanupNormalizedSubkey(subkey).split(QLatin1Char('\\'));
    parts.removeAll(QStringLiteral("wow6432node"));
    QString plain = parts.join(QLatin1Char('\\'));
    if (full_key_path.trimmed().startsWith(QLatin1String("HKCR\\"), Qt::CaseInsensitive)) {
        plain = plain.isEmpty() ? QStringLiteral("software\\classes")
                                : QStringLiteral("software\\classes\\") + plain;
    }
    return plain;
}

/// Why deleting registry key @p fullKeyPath with everything in it would take what is other
/// programs' too, or empty. Refused: every key in cleanupSharedRegistryKeys; a file type's key
/// (".txt") and anything in it, whose lists (OpenWithProgids, ...) carry other programs' lines;
/// and a class's "shell" or "shellex" container, or a shellex handler list such as
/// ContextMenuHandlers, which hold every program's verbs and handlers. A program's own verb
/// ("*\shell\HxD") or handler ("*\shellex\ContextMenuHandlers\HxD") is one program's and stays
/// allowed (WinAppMigrator refuses those too; it carries them by what they run instead).
[[nodiscard]] inline QString sharedRegistryKeyRefusal(const QString& full_key_path) {
    const QString plain = cleanupPlainRegistryKey(full_key_path);
    if (plain.isEmpty()) {
        return {};
    }
    if (cleanupSharedRegistryKeys().contains(plain)) {
        return QStringLiteral("kept: this key holds every program's entries side by side");
    }
    const QString classes_prefix = QStringLiteral("software\\classes\\");
    if (!plain.startsWith(classes_prefix)) {
        return {};
    }
    const QStringList below = plain.mid(classes_prefix.size()).split(QLatin1Char('\\'));
    if (below.constFirst().startsWith(QLatin1Char('.'))) {
        return QStringLiteral("kept: a file type's key lists what other programs registered too");
    }
    const bool shell_container = below.size() == 2 && (below.at(1) == QLatin1String("shell") ||
                                                       below.at(1) == QLatin1String("shellex"));
    const bool handler_list = below.size() == 3 && below.at(1) == QLatin1String("shellex");
    if (shell_container || handler_list) {
        return QStringLiteral("kept: this key holds every program's verbs or shell handlers");
    }
    return {};
}

}  // namespace sak
