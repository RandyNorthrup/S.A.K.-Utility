# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Fails when a script writes a drive's serial number or Windows UniqueId, or a BIOS serial, into a
    report without hashing it.

.DESCRIPTION
    A drive's .SerialNumber or .UniqueId, or the BIOS serial, identifies the owner's hardware as surely
    as a name does (2026-11-17: a pinned drive's UniqueId was published raw in certification evidence).
    A report keeps only its SHA-256, through ConvertTo-HardwareIdHash (scripts/partition_manager_storage.ps1)
    or Get-CertSha256OfText.

    Checked, in PowerShell under scripts/ and tests/ (the tooling that writes reports and evidence):
      - a hashtable or object field set from .SerialNumber or .UniqueId:  serial = $disk.SerialNumber
      - Select-Object naming SerialNumber or UniqueId, which copies it into what is written
      - any read of the BIOS serial (Win32_BIOS ... SerialNumber): it is never needed raw
    A line that hashes the value passes. So does a line marked "# raw-identifier-ok: <why>": a value
    only compared or kept in memory to find a disk, written only to a pin file (which stays outside the
    repository), or a filesystem's volume serial, which a row creates and is not hardware. Comments are
    not checked.

    Scope: with file paths (pre-commit), those files; with none, the whole tree.
    The product's own scripts under src/ are out of scope: their output reaches evidence only through
    the step client, which hashes and scrubs identifiers itself.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$Root = '',
    [Parameter(ValueFromRemainingArguments = $true)] [string[]]$Files = @()
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($Root)) { $Root = Split-Path -Parent $PSScriptRoot }


$fieldPattern = '(?:^|[@{;(,]|\s)[A-Za-z_][A-Za-z0-9_]*\s*=\s*[^;\r\n]*\.(?:SerialNumber|UniqueId)\b'
$selectPattern = '\bSelect-Object\b[^|\r\n]*\b(?:SerialNumber|UniqueId)\b'
$biosPattern = '\$bios\b[^\r\n]*\.SerialNumber\b|Win32_BIOS\b[^\r\n]*\bSerialNumber\b'
$hashedPattern = 'ConvertTo-HardwareIdHash|Get-CertSha256OfText|sha256'
$markerPattern = '#\s*raw-identifier-ok:\s*\S'

function Get-RelativePath {
    param([string]$Path)
    $full = [IO.Path]::GetFullPath($Path)
    $base = [IO.Path]::GetFullPath($Root).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if ($full.StartsWith($base, [StringComparison]::OrdinalIgnoreCase)) { $full = $full.Substring($base.Length) }
    return ($full -replace '\\', '/')
}

function Find-RawIdentifierWrite {
    <#
    .SYNOPSIS
        The lines of one script that write an identifier raw: @{ line; text }.
    #>
    param([string]$Path)
    $found = @()
    $number = 0
    foreach ($line in [IO.File]::ReadAllLines($Path)) {
        $number++
        $code = $line.Trim()
        if ($code.StartsWith('#') -or $code.Length -eq 0) { continue }
        if ($line -match $markerPattern) { continue }
        $bios = $line -match $biosPattern
        $write = ($line -match $fieldPattern -or $line -match $selectPattern) -and $line -notmatch $hashedPattern
        if ($bios -or $write) { $found += [pscustomobject]@{ line = $number; text = $code } }
    }
    return $found
}

$targets = if ($Files.Count -gt 0) {
    @($Files | Where-Object { $_ -match '\.ps1$' } | ForEach-Object { if ([IO.Path]::IsPathRooted($_)) { $_ } else { Join-Path $Root $_ } })
} else {
    @(foreach ($folder in 'scripts', 'tests') {
            $path = Join-Path $Root $folder
            if (Test-Path -LiteralPath $path) { Get-ChildItem -LiteralPath $path -Recurse -File -Filter '*.ps1' | ForEach-Object FullName }
        })
}

$failures = @()
$self = Get-RelativePath -Path $PSCommandPath
foreach ($target in $targets) {
    $relative = Get-RelativePath -Path $target
    if ($relative -notmatch '^(scripts|tests)/') { continue }
    # The test of this gate writes raw identifiers on purpose, into its own temporary scripts.
    if ($relative -ceq $self -or $relative -ceq 'scripts/test_check_no_raw_hardware_identifiers.ps1') { continue }
    foreach ($hit in @(Find-RawIdentifierWrite -Path $target)) { $failures += "${relative}:$($hit.line): $($hit.text)" }
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "RAW IDENTIFIER $_" }
    Write-Host 'Hash it with ConvertTo-HardwareIdHash (scripts/partition_manager_storage.ps1), or, for a value never written to a report, mark the line "# raw-identifier-ok: <why>".'
    throw "$($failures.Count) raw hardware identifier write(s)"
}
Write-Host "No raw hardware identifier is written: $($targets.Count) script(s) checked."
