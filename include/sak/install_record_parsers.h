// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <optional>

/// @file install_record_parsers.h
/// @brief Pure readers of what an installer recorded: an Inno Setup uninstall log, an NSIS
///        AdvUninstLog uninstall.log, and the folders a list of recorded files reduces to.
///
/// Ported from WinAppMigrator, MIT, Copyright (c) 2026 Randy Northrup
/// (crates/winappmigrator-core/src/install_source.rs: parse_inno_log, inno_strings,
/// inno_registry_key, minimal_install_roots and its helpers; see THIRD_PARTY_LICENSES.md), with one
/// difference that matters for a tool that deletes: where WinAppMigrator falls back to scanning an
/// unrecognized log for path text, these refuse the log (std::nullopt) and nothing it names is
/// used.
namespace sak {

/// A registry key or value an install record names, under a root and in a view.
struct RecordedRegistryEntry {
    /// The full key path, "HKLM\Software\Foo" (HKLM, HKCU or HKCR).
    QString key_path;
    /// The value it names; empty with wholeKey set for the key itself.
    QString value_name;
    bool whole_key = true;
    /// Recorded in the 32-bit view (WOW6432Node on 64-bit Windows).
    bool wow32 = false;

    [[nodiscard]] bool operator==(const RecordedRegistryEntry& other) const = default;
};

/// What an Inno Setup uninstall log's records name, before the disk is asked.
struct InnoLogRecords {
    QStringList files;  ///< utDeleteFile paths, "\\?\" dropped, each once
    QVector<RecordedRegistryEntry> registry;
};

/// Parse an Inno Setup uninstall log (unins000.dat): the 448-byte header, then size-checked blocks
/// whose joined bodies are records of a 16-bit type, 32-bit extra data, a 32-bit size and a list of
/// length-prefixed strings (UTF-16 for a negative length, ANSI read as Latin-1 for a positive one).
/// std::nullopt -- refused, nothing used -- when the header is not an Inno log's, the end offset
/// lies past the data, a block fails its size check, a record or string runs past what holds it,
/// or the log names nothing at all.
[[nodiscard]] std::optional<InnoLogRecords> parseInnoUninstallLog(const QByteArray& data);

/// Whether @p name (a file name, any case) is an Inno log's: "unins" + three digits + ".dat".
[[nodiscard]] bool isInnoLogName(const QString& name);

/// The paths an NSIS AdvUninstLog uninstall.log lists, one per line: UTF-16LE with its byte-order
/// mark, or 8-bit text. Blank lines and lines starting ';' or '=' (the macro's header) are skipped.
/// std::nullopt -- refused -- when any other line is not a plain absolute local path (a drive, a
/// colon and a separator; no "..", wildcard, control character or alternate stream), or when the
/// log lists nothing.
[[nodiscard]] std::optional<QStringList> parseNsisUninstallLog(const QByteArray& data);

/// The names a program goes by, for deciding which recorded folders are its own.
struct ProductNames {
    QString display_name;
    QString publisher;

    /// Whether folder name @p leaf is named for the program: its display name, with or without a
    /// trailing version or architecture, compared without case or punctuation.
    [[nodiscard]] bool matchesFolder(const QString& leaf) const;
    /// Whether folder name @p leaf is the publisher's alone ("NVIDIA Corporation" for
    /// "NVIDIA Corporation", "Acme" for "Acme Corp"), so it may hold the publisher's other
    /// products.
    [[nodiscard]] bool isVendorOnlyFolder(const QString& leaf) const;
};

/// Recorded files reduced to the deepest folders that hold them, and the files no folder covers.
struct InstallRoots {
    QStringList folders;
    QStringList loose_files;
};

/// Reduce @p files (absolute Windows paths; a path ending in '\' is a folder an MSI component is
/// keyed on) to the folders that hold them. A shared folder (Program Files, Common Files,
/// ProgramData, AppData, a profile, Microsoft, ...) is never a root: what is under it splits into a
/// root per child. A folder that only joins subfolders splits the same way unless it is named for
/// the program. A root named like "bin" moves up one level unless that reaches a shared folder or
/// the publisher's own. A file directly in a shared folder or on a drive is a loose file. Pure.
[[nodiscard]] InstallRoots minimalInstallRoots(const QStringList& files, const ProductNames& names);

}  // namespace sak
