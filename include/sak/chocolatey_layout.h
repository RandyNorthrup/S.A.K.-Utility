// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <expected>

/// @file chocolatey_layout.h
/// @brief Where the bundled Chocolatey keeps what it installs: never among S.A.K.'s program files.
///
/// S.A.K. carries Chocolatey in tools\chocolatey, and that folder is part of its program files:
/// before every elevation each .exe and .dll there is verified (program_integrity.h). Chocolatey
/// writes into its install root (%ChocolateyInstall%): packages under lib, a shim .exe per program
/// under bin, extensions, backups. With the install root at tools\chocolatey, one `choco install`
/// put unsigned shims (7z.exe, 7zG.exe) beside S.A.K., and every later elevation was refused,
/// Advanced Uninstall included (L5's live run on v0.9.3, 2026-11-16).
///
/// So the install root is data\chocolatey (S.A.K.'s data folder, which the integrity walk does
/// not cover and from which no S.A.K. process loads anything). tools\chocolatey stays the bundled,
/// verified copy: choco.exe is started from there by its full path, after its own signature check.
/// The helper scripts a package's install script uses, and the tools choco.exe runs from its
/// install root (shimgen, 7z, checksum), are copied from the bundle into the install root before
/// every run (prepareInstallRoot), so what runs is always the bundle's.
///
/// A copy of S.A.K. that already ran a `choco install` has that state in tools\chocolatey;
/// migrateLegacyState moves it to data\chocolatey at startup, before any integrity check, so the
/// technician is not locked out. Only what Chocolatey itself makes is moved: what is inside its
/// state folders (but the bundle's own lib\chocolatey) and the bin\ shims of programs a package
/// installed. The folders themselves stay, since a package ships some of them; any other .exe or
/// .dll there stays too, and the integrity check still refuses it, naming it.
namespace sak::chocolatey_layout {

/// Folders Chocolatey makes in its install root to hold packages and their state (not
/// redirects\, which the bundle ships).
[[nodiscard]] const QStringList& stateFolderNames();

/// The bin\ entries of a legacy install root that are Chocolatey's shims: each .exe in
/// @p binNames other than choco.exe whose name is a program some package in lib\ holds
/// (@p libFileNames, every file name under lib\, any case). Pure.
[[nodiscard]] QStringList legacyShims(const QStringList& bin_names,
                                      const QStringList& lib_file_names);

/// The shims a package's PowerShell script asks for with Install-BinFile ("7z" -> "7z.exe"), lower
/// case: how a package that runs an installer (7zip.install) gets bin\ shims of programs that are
/// not in its lib\ folder. Pure.
[[nodiscard]] QStringList binFilesDeclaredIn(const QString& script);

/// What migrateLegacyState did.
struct Migration {
    QStringList moved;   ///< relative to the bundle ("lib\\7zip.portable", "bin\\7z.exe")
    QStringList failed;  ///< what could not be moved, and why
};

/// Move Chocolatey's state out of @p bundleDir (tools\chocolatey) into @p installRoot
/// (data\chocolatey), creating it when missing: each entry of a state folder into the same folder
/// there, and the shims. A folder whose name is already taken there is merged one entry at a
/// time; an entry already there is left and reported. A bundle as shipped is left untouched.
[[nodiscard]] Migration migrateLegacyState(const QString& bundle_dir, const QString& install_root);

/// The install root for a program folder: <data root>\chocolatey.
[[nodiscard]] QString installRootFor(const QString& data_root);

/// Make @p installRoot ready for a run of the bundle's choco.exe: create it, copy the bundle's
/// helpers\ and tools\ over what is there when the bytes differ, and the bundle's config and
/// lib\chocolatey the first time.
/// Returns the install root, or why it could not be prepared (choco must not run then).
[[nodiscard]] std::expected<QString, QString> prepareInstallRoot(const QString& bundle_dir,
                                                                 const QString& install_root);

/// The environment every start of the bundled choco.exe in @p bundleDir gets: @p base with
/// ChocolateyInstall set to the install root in @p dataRoot (installRootFor), prepared
/// (prepareInstallRoot). Never the bundle itself: what Chocolatey writes there would sit among
/// S.A.K.'s program files, and the program-file check then refuses every elevated start.
/// Application Management, the offline deployment install and the installed-apps scan all
/// start choco through this, so all three read and write the same store.
/// Returns why it could not be made (no data folder, or the root could not be prepared);
/// choco must not run then.
[[nodiscard]] std::expected<QProcessEnvironment, QString> chocoRunEnvironment(
    const QString& bundle_dir, const QString& data_root, QProcessEnvironment base);

/// What a person is told when a Chocolatey file could not be moved out of S.A.K.'s folder.
[[nodiscard]] QString manualMoveAdvice(const QString& bundle_dir, const QString& install_root);

}  // namespace sak::chocolatey_layout
