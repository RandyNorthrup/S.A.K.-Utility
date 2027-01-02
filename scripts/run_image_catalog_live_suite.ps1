# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    The download library's live suite: every image downloaded through the app's own pipeline,
    verified, booted in Hyper-V, and deleted, one at a time.

.DESCRIPTION
    Test-lab tooling (S.A.K. v0.9.4 lane L11). Run elevated on a test PC with Hyper-V and room on
    -Root for the largest image twice over (about 20 GB), never on a workstation. For each catalog
    entry it:

      1. runs test_image_catalog_live.exe downloadEveryImage_Network for that entry alone (the
         product's resolver, pipeline and bundled aria2c; one dead mirror is passed over by the
         pipeline's own failover, and only an image no mirror delivers fails);
      2. with -BootSmoke, boots the verified image through scripts/image_boot_smoke.ps1 (a
         Raspberry Pi image is not a PC image and is not booted; a .bz2 image is unpacked first);
      3. deletes the image.

    The results (resolver and pipeline per image, boot record per image) are written as JSON and a
    Markdown table to -ResultsDir.

.PARAMETER TestExe
    The built test_image_catalog_live.exe (its folder holds tools\uup\aria2c.exe).

.PARAMETER Catalog
    resources/image_catalog/catalog.json of the same source tree.

.PARAMETER Root
    Working folder for downloads, on a drive with room.

.PARAMETER ResultsDir
    Where the results and boot screenshots go.

.PARAMETER Only
    Catalog ids to run, comma-separated; all when empty.
#>
param(
    [Parameter(Mandatory = $true)] [string]$TestExe,
    [Parameter(Mandatory = $true)] [string]$Catalog,
    [Parameter(Mandatory = $true)] [string]$Root,
    [Parameter(Mandatory = $true)] [string]$ResultsDir,
    [string]$Only = '',
    [switch]$BootSmoke,
    [string]$Python = 'python.exe'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3

$entries = @((Get-Content -LiteralPath $Catalog -Raw | ConvertFrom-Json).entries)
$wanted = @($Only -split ',' | Where-Object { $_ })
New-Item -ItemType Directory -Force -Path $Root, $ResultsDir | Out-Null
$images = Join-Path $Root 'images'
$bootWork = Join-Path $Root 'boot'
$summary = New-Object System.Collections.Generic.List[object]

function Expand-Bzip2 {
    # A .bz2 disk image (OPNsense) is unpacked for the boot only; the flasher writes the .bz2 itself.
    param([string]$Path)
    $out = $Path.Substring(0, $Path.Length - 4)
    & $Python -I -c 'import bz2,shutil,sys; shutil.copyfileobj(bz2.open(sys.argv[1]), open(sys.argv[2],"wb"), 16*1024*1024)' $Path $out
    if ($LASTEXITCODE -ne 0) { throw "could not unpack $Path" }
    return $out
}

foreach ($entry in $entries) {
    if ($wanted.Count -gt 0 -and $wanted -notcontains $entry.id) { continue }
    $row = [ordered]@{ id = $entry.id; download = 'not run'; boot = 'not run' }
    $env:SAK_RUN_LIVE_IMAGE_DOWNLOADS = '1'
    $env:QTEST_FUNCTION_TIMEOUT = '14400000'  # QtTest stops a function after 5 minutes otherwise
    $env:SAK_LIVE_DOWNLOAD_DIR = $Root
    $env:SAK_LIVE_DOWNLOAD_ONLY = $entry.id
    $env:SAK_LIVE_DOWNLOAD_KEEP = '1'
    $log = Join-Path $ResultsDir "$($entry.id)-download.txt"
    $started = Get-Date
    & $TestExe downloadEveryImage_Network -o "$log,txt" | Out-Null
    $code = $LASTEXITCODE
    $row.minutes = [Math]::Round(((Get-Date) - $started).TotalMinutes, 1)
    $result = Get-ChildItem -LiteralPath $Root -Filter 'results-*.json' | Sort-Object LastWriteTime | Select-Object -Last 1
    $record = if ($result) { (Get-Content -LiteralPath $result.FullName -Raw | ConvertFrom-Json).entries | Where-Object { $_.id -eq $entry.id } } else { $null }
    if ($result) { Move-Item -LiteralPath $result.FullName -Destination (Join-Path $ResultsDir "$($entry.id)-results.json") -Force }
    $row.download = if ($code -eq 0 -and $record -and -not ($record.PSObject.Properties.Name -contains 'error')) { 'pass' } else { 'FAIL' }
    if ($record) {
        foreach ($field in 'version', 'integrity', 'served_by', 'bytes', 'sha256', 'error') {
            if ($record.PSObject.Properties.Name -contains $field) { $row[$field] = $record.$field }
        }
        if ($record.PSObject.Properties.Name -contains 'passed_over') { $row.passed_over = @($record.passed_over) -join '; ' }
    }
    $file = if ($record -and ($record.PSObject.Properties.Name -contains 'file')) { [string]$record.file } else { '' }
    if ($BootSmoke -and $row.download -eq 'pass' -and $entry.boot.firmware -notin 'arm', 'none') {
        $bootImage = if ($file.EndsWith('.bz2')) { Expand-Bzip2 -Path $file } else { $file }
        $boot = & (Join-Path $PSScriptRoot 'image_boot_smoke.ps1') -ImagePath $bootImage -Name $entry.id `
            -Firmware $entry.boot.firmware -SecureBoot ([bool]$entry.boot.secure_boot) `
            -OutDir (Join-Path $ResultsDir 'boot') -WorkDir $bootWork | ConvertFrom-Json
        $row.boot = if ($boot.PSObject.Properties.Name -contains 'error') { "FAIL: $($boot.error)" } else { 'shots taken (judge them)' }
        if ($bootImage -ne $file) { Remove-Item -LiteralPath $bootImage -Force }
    } elseif ($entry.boot.firmware -eq 'arm') {
        $row.boot = 'not a PC image (Raspberry Pi)'
    } elseif ($entry.boot.firmware -eq 'none') {
        $row.boot = 'not an image (a program S.A.K. runs)'
    }
    if ($file -and (Test-Path -LiteralPath $file)) { Remove-Item -LiteralPath $file -Force }
    Get-ChildItem -LiteralPath $Root -Directory -Filter 'work-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
    $summary.Add([pscustomobject]$row)
    "{0,-24} download {1,-5} boot {2} ({3} min)" -f $entry.id, $row.download, $row.boot, $row.minutes
}
foreach ($name in 'SAK_RUN_LIVE_IMAGE_DOWNLOADS', 'SAK_LIVE_DOWNLOAD_DIR', 'SAK_LIVE_DOWNLOAD_ONLY', 'SAK_LIVE_DOWNLOAD_KEEP', 'QTEST_FUNCTION_TIMEOUT') {
    Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue
}
if (Test-Path -LiteralPath $images) { Remove-Item -LiteralPath $images -Recurse -Force }
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$summary | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $ResultsDir "live-suite-$stamp.json") -Encoding UTF8
$lines = @('| Image | Version | Download | Served by | Passed over | Integrity | Boot |', '|---|---|---|---|---|---|---|')
foreach ($r in $summary) {
    $get = { param($n) if ($r.PSObject.Properties.Name -contains $n) { [string]$r.$n } else { '' } }
    $lines += "| $($r.id) | $(& $get 'version') | $($r.download) | $(& $get 'served_by') | $(& $get 'passed_over') | $(& $get 'integrity') | $($r.boot) |"
}
$lines | Set-Content -LiteralPath (Join-Path $ResultsDir "live-suite-$stamp.md") -Encoding UTF8
if (@($summary | Where-Object { $_.download -ne 'pass' }).Count -gt 0) { exit 1 }
exit 0
