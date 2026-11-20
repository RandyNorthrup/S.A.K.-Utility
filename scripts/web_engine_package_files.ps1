# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
<#
.SYNOPSIS
    The files of Qt WebEngine's runtime a S.A.K. package carries beside the web host's glue.

.DESCRIPTION
    Dot-sourced by stage_portable_release.ps1 (it stages them with sak_web_host.dll and refuses a
    package that lacks one), create_release_archive.ps1 (a release is refused without them) and
    verify_authenticode_signatures.ps1 (each program among them must be validly signed, by Qt for
    Qt's own files). The Qt deployment (deploy_qt_runtime.ps1, windeployqt's plan) is what copies
    them; this list is what each of those scripts requires to be there afterwards
    (docs/WEB_HOST_PLAN.md, W3).

    Chromium's locale paks: exactly the UI languages S.A.K. ships translations for, en-US always.
    S.A.K. ships English only, so en-US.pak is the one locale (coordinator ruling, 2026-11-24).
#>

# The glue, S.A.K.'s own: signed by the release publisher with the other sak_* binaries.
$SakWebHostGlue = 'sak_web_host.dll'

# Qt WebEngine's runtime as the package carries it, relative to the package root. Qt's files keep
# Qt's own signature (they are never re-signed), as every Qt DLL the package carries does.
$WebEnginePackageFiles = @(
    'QtWebEngineProcess.exe',
    'Qt6WebEngineCore.dll',
    'Qt6WebEngineWidgets.dll',
    'Qt6WebChannel.dll',
    'resources\icudtl.dat',
    'resources\qtwebengine_resources.pak',
    'resources\qtwebengine_resources_100p.pak',
    'resources\qtwebengine_resources_200p.pak',
    'resources\v8_context_snapshot.bin',
    'translations\qtwebengine_locales\en-US.pak'
)

# Where Chromium reads its locale paks, and the only ones a package may carry there.
$ChromiumLocaleFolder = 'translations\qtwebengine_locales'
$ChromiumLocalePaks = @('en-US.pak')
