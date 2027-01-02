# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Fails when the release's download name or its SHA256SUMS.txt format changed.

.DESCRIPTION
    Two package managers update from what a release publishes, and both read it by name and by shape:
      - the Scoop bucket (RandyNorthrup/scoop-bucket, bucket/sak-utility.json) downloads
        .../releases/download/v<version>/SAK-Utility-Windows-x64.zip and takes its hash from
        SHA256SUMS.txt with the regex "$basename:\s+$sha256";
      - the Chocolatey package (RandyNorthrup/chocolatey-packages, sak-utility) installs the same zip
        into C:\tools\sak-utility, checked against the same hash.
    A renamed asset or a reworded checksum file breaks both silently, at their next update.

    In -Folder this checks:
      - SAK-Utility-Windows-x64.zip is there; with -Uploaded (the folder the release uploads), it is
        the only zip there;
      - SHA256SUMS.txt is UTF-8 without a byte-order mark and is exactly these five lines, as
        create_release_archive.ps1 writes it and the release's "Create stable download alias" step
        renames its zip line, with upper-case hashes:
            SHA256 Checksums
            ================
            sak_utility.exe:          <64 hex>
            sak_elevated_helper.exe:  <64 hex>
            SAK-Utility-Windows-x64.zip:  <64 hex>
      - Scoop's regex finds the zip's line exactly once, and its hash is the zip's SHA-256.
    Exit 0 when all hold; otherwise every failure is printed and the exit code is 1.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)] [string]$Folder,
    [switch]$Uploaded
)

$ErrorActionPreference = 'Stop'

$AssetName = 'SAK-Utility-Windows-x64.zip'
$SumsName = 'SHA256SUMS.txt'
$Hex = '[0-9A-F]{64}'
$ExpectedLines = @(
    '^SHA256 Checksums$',
    '^================$',
    "^sak_utility\.exe:          $Hex$",
    "^sak_elevated_helper\.exe:  $Hex$",
    "^$([regex]::Escape($AssetName)):  $Hex$"
)
# Scoop's autoupdate regex for this asset, "$basename:\s+$sha256", as Scoop expands it.
$ScoopPattern = [regex]::Escape($AssetName) + ':\s+([a-fA-F0-9]{64})'

$failures = [Collections.Generic.List[string]]::new()
$root = [IO.Path]::GetFullPath($Folder)
$zip = Join-Path $root $AssetName
$sums = Join-Path $root $SumsName

if (-not (Test-Path -LiteralPath $zip -PathType Leaf)) {
    $failures.Add("The release asset $AssetName is not in $root")
}
if ($Uploaded) {
    $zips = @(Get-ChildItem -LiteralPath $root -File -Filter '*.zip' -ErrorAction Stop |
        Where-Object { $_.Name -cne $AssetName })
    if ($zips.Count -gt 0) {
        $failures.Add("The upload holds a zip other than ${AssetName}: $($zips.Name -join ', ')")
    }
}

if (-not (Test-Path -LiteralPath $sums -PathType Leaf)) {
    $failures.Add("$SumsName is not in $root")
} else {
    $bytes = [IO.File]::ReadAllBytes($sums)
    if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) {
        $failures.Add("$SumsName starts with a UTF-8 byte-order mark")
    }
    $text = [Text.UTF8Encoding]::new($false, $true).GetString($bytes).TrimStart([char]0xFEFF)
    $lines = @($text -split "`r?`n")
    while ($lines.Count -gt 0 -and $lines[-1] -eq '') {
        $lines = @($lines | Select-Object -SkipLast 1)
    }
    if ($lines.Count -ne $ExpectedLines.Count) {
        $failures.Add("$SumsName has $($lines.Count) lines, not $($ExpectedLines.Count)")
    }
    for ($i = 0; $i -lt [Math]::Min($lines.Count, $ExpectedLines.Count); $i++) {
        if ($lines[$i] -cnotmatch $ExpectedLines[$i]) {
            $failures.Add("$SumsName line $($i + 1) is not in the published format: $($lines[$i])")
        }
    }
    $found = [regex]::Matches($text, $ScoopPattern)
    if ($found.Count -ne 1) {
        $failures.Add("Scoop's hash regex finds $AssetName $($found.Count) time(s) in $SumsName, not once")
    } elseif (Test-Path -LiteralPath $zip -PathType Leaf) {
        $actual = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
        if ($found[0].Groups[1].Value -ne $actual) {
            $failures.Add("$SumsName gives $AssetName as $($found[0].Groups[1].Value), but it is $actual")
        }
    }
}

if ($failures.Count -gt 0) {
    foreach ($failure in $failures) { Write-Host "RELEASE ASSET CONTRACT: $failure" }
    exit 1
}
Write-Host "Release asset contract holds: $AssetName and the $SumsName format (Scoop and Chocolatey)."
exit 0
