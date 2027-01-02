# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Self-test of scripts/check_vendor_source_patch.ps1 against planted patches.

.DESCRIPTION
    Without -PatchPath the check skips and passes. A planted patch passes only while its byte
    count, SHA-256 and number of file sections equal the pins given to it; a changed byte, a
    different size or a missing file section fails, and so does a path with no file. The real
    pins' defaults are checked for their shape (a 64-digit upper-case hash, a positive size and
    file count). Each case runs the check in a process of its own, as pre-commit would.
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$check = Join-Path $PSScriptRoot 'check_vendor_source_patch.ps1'
$shell = (Get-Process -Id $PID).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ('sak-vendor-patch-' + [Guid]::NewGuid().ToString('N'))
$failures = New-Object System.Collections.Generic.List[string]

function Expect([string]$Name, [int]$Code, [string]$Contains, [string[]]$Arguments) {
    $output = & $shell -NoProfile -NonInteractive -File $check @Arguments 2>&1 | Out-String
    $got = $LASTEXITCODE
    if ($got -ne $Code) {
        $failures.Add("${Name}: exit $got, expected $Code. Output: $output")
    } elseif ($Contains -and -not $output.Contains($Contains)) {
        $failures.Add("${Name}: output lacks '$Contains'. Output: $output")
    } else {
        Write-Host "ok   $Name"
    }
}

New-Item -ItemType Directory -Path $root | Out-Null
try {
    Expect 'no path skips' 0 'skipped' @()

    $patch = Join-Path $root 'planted.patch'
    $body = "diff --git a/one.txt b/one.txt`n+one`ndiff --git a/two.txt b/two.txt`n+two`n"
    [IO.File]::WriteAllBytes($patch, [Text.Encoding]::ASCII.GetBytes($body))
    $bytes = (Get-Item -LiteralPath $patch).Length
    $sha = (Get-FileHash -LiteralPath $patch -Algorithm SHA256).Hash.ToUpperInvariant()
    $pins = @('-PinnedSha256', $sha, '-PinnedBytes', "$bytes", '-PinnedFiles', '2')

    Expect 'the pinned patch passes' 0 'passed' (@('-PatchPath', $patch) + $pins)
    Expect 'a lower-case pin still matches' 0 'passed' (@('-PatchPath', $patch, '-PinnedSha256', $sha.ToLowerInvariant(), '-PinnedBytes', "$bytes", '-PinnedFiles', '2'))

    $changed = Join-Path $root 'changed.patch'
    [IO.File]::WriteAllBytes($changed, [Text.Encoding]::ASCII.GetBytes($body.Replace('+two', '+tw0')))
    Expect 'a changed byte fails on the hash' 1 'SHA-256' (@('-PatchPath', $changed) + $pins)

    $longer = Join-Path $root 'longer.patch'
    [IO.File]::WriteAllBytes($longer, [Text.Encoding]::ASCII.GetBytes($body + "+three`n"))
    Expect 'a longer patch fails on its size' 1 'bytes' (@('-PatchPath', $longer) + $pins)

    Expect 'a missing file section fails' 1 'file(s)' (@('-PatchPath', $patch, '-PinnedSha256', $sha, '-PinnedBytes', "$bytes", '-PinnedFiles', '3'))
    Expect 'a path with no file fails' 1 'no file' (@('-PatchPath', (Join-Path $root 'absent.patch')))

    $text = [IO.File]::ReadAllText($check)
    $shaPin = [regex]::Match($text, "PinnedSha256 = '([0-9A-F]{64})'")
    $bytesPin = [regex]::Match($text, '\[long\]\$PinnedBytes = (\d+)')
    $filesPin = [regex]::Match($text, '\[int\]\$PinnedFiles = (\d+)')
    if (-not ($shaPin.Success -and $bytesPin.Success -and $filesPin.Success -and
            [long]$bytesPin.Groups[1].Value -gt 0 -and [int]$filesPin.Groups[1].Value -gt 0)) {
        $failures.Add('the script pins no 64-digit upper-case SHA-256, positive byte count and file count')
    } else {
        Write-Host 'ok   the real pins are well formed'
    }
}
finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL $_" }
    exit 1
}
Write-Host 'check_vendor_source_patch.ps1 self-test passed.'
exit 0
