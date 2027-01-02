# Copyright (c) 2027 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# bundle_7zip.ps1 - The 7-Zip inside the Chocolatey bundle is 7-Zip's own release, not Chocolatey's copy.
#
# Chocolatey 2.8.0 ships 7-Zip 26.06, which has CVE-2026-163903 (uninitialized memory used while an XZ
# file is unpacked; fixed in 26.07). tools/chocolatey/tools/7z.exe and 7z.dll are therefore the ones of
# 7-Zip's 32-bit installer, the same build Chocolatey takes its copies from. Chocolatey uses them for
# package archives, and S.A.K. to look inside and unpack Windows ISOs.
#
# Without a switch, nothing is downloaded or changed: both files must be the pinned ones. So a Chocolatey
# update that brings its own older copies back fails here instead of shipping them.
#
# -Install puts the pinned files in place: the installer is downloaded from 7-Zip's GitHub release, must
# have the SHA-256 GitHub shows for it, and is unpacked (not run) by the 7z.exe already in the bundle.
# scripts/bundle_chocolatey.ps1 ends with it.
#
# When a Chocolatey release carries this 7-Zip version or a newer one, delete this script and what calls it.
#
# Usage: powershell -ExecutionPolicy Bypass -File scripts/bundle_7zip.ps1 [-Install] [-ChocolateyDir <folder>]

param(
    [string]$ChocolateyDir = (Join-Path $PSScriptRoot "..\tools\chocolatey"),
    [switch]$Install
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

$Version = "26.07"
$InstallerUrl = "https://github.com/ip7z/7zip/releases/download/26.07/7z2607.exe"
# The digest GitHub shows for the asset (gh api repos/ip7z/7zip/releases/tags/26.07). The same file is at
# https://www.7-zip.org/a/7z2607.exe; 7-zip.org shows no hash.
$InstallerSha256 = "7C6D5EF34280B52054B140A7879556BB355E409CA78614F5F93069B2BFE73506"
# The two files inside that installer.
$Pins = [ordered]@{
    "7z.exe" = "91DB54803B359050ACB8C772781CD7B43F4FA9E6BA6618DC7A5A2BEB7671FF99"
    "7z.dll" = "0822AF6F0851C38EAB89D3EB84A63E414A02CA12A9DEE89D6EC2A2D7E2D61D3C"
}

function Assert-Pin {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,
        [Parameter(Mandatory = $true)]
        [string]$Sha256
    )

    # -PathType Leaf so a folder bearing the file's name cannot satisfy the pin.
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Missing: $Path"
    }
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
    if ($actual -ne $Sha256) {
        throw "$Path is not the pinned file of 7-Zip ${Version}: expected $Sha256, got $actual. scripts/bundle_7zip.ps1 -Install puts it in place."
    }
}

function Install-PinnedSevenZip {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Folder
    )

    $present = (Get-Item -LiteralPath (Join-Path $Folder "7z.dll")).VersionInfo.FileVersion
    if ([version]$present -gt [version]$Version) {
        throw "Chocolatey brought 7-Zip $present, newer than the pinned ${Version}: take scripts/bundle_7zip.ps1 out."
    }

    $work = Join-Path ([System.IO.Path]::GetTempPath()) ("sak_7zip_" + [System.IO.Path]::GetRandomFileName())
    New-Item -ItemType Directory -Path $work | Out-Null
    try {
        $installer = Join-Path $work "installer.exe"
        Invoke-WebRequest -Uri $InstallerUrl -OutFile $installer -UseBasicParsing
        Assert-Pin -Path $installer -Sha256 $InstallerSha256

        $unpacked = Join-Path $work "unpacked"
        $output = & (Join-Path $Folder "7z.exe") e $installer "-o$unpacked" -y @($Pins.Keys) 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw "7z.exe ended with exit code ${LASTEXITCODE}: $($output -join ' ')"
        }
        foreach ($name in $Pins.Keys) {
            Assert-Pin -Path (Join-Path $unpacked $name) -Sha256 $Pins[$name]
        }
        foreach ($name in $Pins.Keys) {
            Copy-Item -LiteralPath (Join-Path $unpacked $name) -Destination (Join-Path $Folder $name) -Force
        }
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}

$folder = Join-Path (Resolve-Path -LiteralPath $ChocolateyDir).Path "tools"
if ($Install) {
    Install-PinnedSevenZip -Folder $folder
}
foreach ($name in $Pins.Keys) {
    Assert-Pin -Path (Join-Path $folder $name) -Sha256 $Pins[$name]
}
Write-Host "7z.exe and 7z.dll in $folder are 7-Zip $Version's own." -ForegroundColor Green
