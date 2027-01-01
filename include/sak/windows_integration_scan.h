// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/advanced_uninstall_types.h"
#include "sak/system_records.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <optional>

/// @file windows_integration_scan.h
/// @brief What ties a program into Windows, found by what each entry POINTS AT, never by its name.
///
/// Services, drivers, scheduled tasks, COM classes and what hangs off them, URL protocols and
/// verbs, shell extensions, firewall rules, fonts, ODBC drivers and data sources, Run values and
/// shortcuts sit side by side with every other program's, so an entry's name says nothing of
/// whose it is. Each is read for the file it names, and it is the program's when that file is in
/// one of the program's own folders (its install record's folders and its proven install folder).
///
/// Ported from WinAppMigrator, MIT, Copyright (c) 2026 Randy Northrup
/// (crates/winappmigrator-core/src/integration_scan.rs, service_scan.rs parse_image_path,
/// task_scan.rs, shortcut_scan.rs read_lnk; see THIRD_PARTY_LICENSES.md).
namespace sak {

/// The program's own folders and files, comparableRecordPath form. An entry is the program's
/// when what it names is one of these files or inside one of these folders.
struct ProgramOwnership {
    QStringList folders;
    QStringList files;

    /// Whether @p path (any spelling) is one of the program's files or inside its folders.
    [[nodiscard]] bool owns(const QString& path) const;
    /// The ownership a set of folders and files gives, leaving out any folder that holds others'
    /// things (Program Files, a profile, Windows, ...): such a folder can never stand for one
    /// program, and a pointer into it says nothing.
    [[nodiscard]] static ProgramOwnership of(const QStringList& folders, const QStringList& files);
    [[nodiscard]] bool isEmpty() const { return folders.isEmpty() && files.isEmpty(); }
};

/// A service's or driver's ImagePath, quoted or not, with arguments or not, as an NT path
/// ("\??\C:\...", "\SystemRoot\...") or relative to the Windows folder: the file it runs.
[[nodiscard]] QString serviceImageFile(const QString& image_path, const QString& windows_directory);

/// The program a command line runs: the quoted first token, or what an unquoted one runs up to
/// the first ".exe" (or ".dll", ".com", ".bat", ".cmd") that ends a word. "rundll32.exe x.dll,F"
/// gives the DLL, since rundll32 is Windows' and the DLL is what runs. Variables (%ProgramFiles%,
/// %SystemRoot%, ...) are expanded with this PC's values.
[[nodiscard]] QString commandProgram(const QString& command_line);

/// The programs a Task Scheduler task's XML runs (every Actions/Exec/Command), from UTF-16 (with
/// or without a byte-order mark) or UTF-8 text. Empty when it is not task XML.
[[nodiscard]] QStringList taskCommands(const QByteArray& xml);

/// The local path a .lnk file's LinkInfo names (MS-SHLLINK), or nothing for a shortcut that only
/// has a shell item list or is an installer's "advertised" one.
[[nodiscard]] std::optional<QString> lnkTargetPath(const QByteArray& data);

/// One field of a Windows Firewall rule definition ("v2.30|Action=Allow|Dir=In|App=...|").
[[nodiscard]] QString firewallRuleField(const QString& definition, const QString& field);

/// Whether a scan read everything it looked at. A read that failed (access refused, a key that
/// would not open) may have hidden an entry, so the scan is reported incomplete, never as an
/// honest "nothing found".
struct IntegrationReadGaps {
    bool complete = true;
    QString first_failure;  ///< what the first failed read was of
};

/// What ties the program into Windows, from @p records: every entry that points into @p owned.
/// Stops early, with what it has, when @p stopRequested is set. Read-only. When @p gaps is given,
/// it says whether every read succeeded.
[[nodiscard]] QVector<LeftoverItem> scanWindowsIntegration(const SystemRecords& records,
                                                           const ProgramOwnership& owned,
                                                           const std::atomic<bool>& stop_requested,
                                                           IntegrationReadGaps* gaps = nullptr);

}  // namespace sak
