# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
<#
.SYNOPSIS
    Self-test of the staged package's Qt WebEngine process rule (scripts/web_engine_process_check.ps1, W3c).

.DESCRIPTION
    scripts/test_staged_web_host.ps1 reads every QtWebEngineProcess.exe the page suites start from a staged
    package and gives them to Get-WebEngineProcessFindings. That rule is checked here on synthetic records, no
    build and no process: a clean run (renderer and utility from the package) holds; a GPU process from the package
    is flagged; a process from outside the package is flagged, including one from a sibling folder whose name only
    starts like the package's; a run with no renderer is flagged; an unreadable record (no path) is not called
    foreign; the process type is read from Chromium's --type switch.
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
. (Join-Path $repo 'scripts\web_engine_process_check.ps1')
$failures = New-Object System.Collections.Generic.List[string]
function Check([string]$Label, [bool]$Condition, [string]$Detail = '') {
    if ($Condition) { Write-Host "ok: $Label" } else { $failures.Add("$Label $Detail") }
}

$package = 'C:\Build\Release\SAK-Staged-WebHost-1234'
$helper = Join-Path $package 'QtWebEngineProcess.exe'
function Rec([int]$Id, [string]$Path, [string]$Type) {
    New-WebEngineProcessRecord $Id $Path "`"$Path`" --type=$Type --lang=en-US"
}
# The comma keeps an empty result an empty array (a function's bare @() reaches the caller as $null).
function Findings([object[]]$Records) { , @(Get-WebEngineProcessFindings $Records $package) }

$clean = @((Rec 11 $helper 'renderer'), (Rec 12 $helper 'utility'))
$found = Findings $clean
Check 'a renderer and a utility process from the package hold' ($found.Count -eq 0) ($found -join '; ')

$found = Findings ($clean + (Rec 13 $helper 'gpu-process'))
Check 'a GPU process from the package is flagged' ($found.Count -eq 1 -and $found[0] -like 'a GPU process ran*') ($found -join '; ')

$outside = 'C:\Qt\6.11.3\msvc2022_64\bin\QtWebEngineProcess.exe'
$found = Findings ($clean + (Rec 14 $outside 'renderer'))
Check 'a process from outside the package is flagged' `
    ($found.Count -eq 1 -and $found[0] -like "*outside the staged package: renderer from $outside") ($found -join '; ')

$sibling = 'C:\Build\Release\SAK-Staged-WebHost-12345\QtWebEngineProcess.exe'
$found = Findings ($clean + (Rec 15 $sibling 'utility'))
Check 'a process from a sibling folder that only starts like the package is flagged' `
    ($found.Count -eq 1 -and $found[0] -like "*outside the staged package*$sibling") ($found -join '; ')

$found = Findings @((Rec 16 $helper 'utility'))
Check 'a run with no renderer is flagged' ($found.Count -eq 1 -and $found[0] -eq 'no renderer ran from the staged package') ($found -join '; ')

$found = Findings ($clean + (New-WebEngineProcessRecord 17 '' ''))
Check 'an unreadable process is not called foreign' ($found.Count -eq 0) ($found -join '; ')

$record = New-WebEngineProcessRecord 18 $helper "`"$helper`" --type=gpu-process --use-gl=disabled"
Check 'the type is Chromium''s --type switch' ($record.Type -eq 'gpu-process') $record.Type
Check 'a command line without --type is unknown' ((New-WebEngineProcessRecord 19 $helper "`"$helper`"").Type -eq 'unknown')

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL: $_" }
    exit 1
}
Write-Host 'The staged package''s Qt WebEngine process rule holds.'
exit 0
