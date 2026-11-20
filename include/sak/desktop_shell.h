// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file desktop_shell.h
/// @brief Opens a file, a folder or an address through the desktop shell: Explorer's own
///        ShellExecute (IShellWindows -> the desktop's folder view -> IShellDispatch2), so the
///        program it starts runs at the desktop user's level, never with S.A.K.'s administrator
///        token (owner ruling 2026-11-27). Raymond Chen's "launch an unelevated process from an
///        elevated one". sak::openLocalPathInShell, openWebUrlInShell, openMailtoInShell and
///        openInExplorer (process_runner.h) take this route whenever S.A.K. is elevated.
///
/// Fails, with the step and its HRESULT, when there is no desktop shell (a service session,
/// Explorer not running); the caller refuses then, and never opens the target directly instead.

#include <QString>
#include <QUrl>

#include <expected>

namespace sak {

/// The desktop shell's ShellExecute ("open") of @p target (a local path, a program or an
/// address) with @p command_line (its arguments as one string, empty for none). @p out_of_memory is
/// the reason given if the target cannot be handed over (it names what the target is).
[[nodiscard]] std::expected<void, QString> desktopShellExecute(const QString& target,
                                                               const QString& command_line,
                                                               const QString& out_of_memory);

/// desktopShellExecute of the local file or folder @p path (absolute, native separators).
[[nodiscard]] std::expected<void, QString> openPathThroughDesktopShell(const QString& path);

/// desktopShellExecute of the address @p url (FullyEncoded).
[[nodiscard]] std::expected<void, QString> openUrlThroughDesktopShell(const QUrl& url);

}  // namespace sak
