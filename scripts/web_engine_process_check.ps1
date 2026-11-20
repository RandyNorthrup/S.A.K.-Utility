# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
# What a staged package's Qt WebEngine processes must show (W3c), as functions on plain records so the rule is tested
# on its own (scripts/test_web_engine_process_check.ps1) and the live run (scripts/test_staged_web_host.ps1) only
# collects the records. Dot-source this file.

# One QtWebEngineProcess.exe as the live run read it: its id, its executable's full path (empty when it could not be
# read) and its command line. The process type is Chromium's own --type switch; one without it is 'unknown'.
function New-WebEngineProcessRecord([int]$Id, [string]$Path, [string]$CommandLine) {
    $type = if ($CommandLine -match '--type=(\S+)') { $Matches[1] } else { 'unknown' }
    return [pscustomobject]@{ Id = $Id; Path = $Path; Type = $type }
}

# True when @p Path lies inside @p PackageRoot (a sibling folder that merely starts with the same name is outside).
function Test-PathInPackage([string]$Path, [string]$PackageRoot) {
    $root = $PackageRoot.TrimEnd('\') + '\'
    return $Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)
}

# The failures the records show, one string each; none means the run held. Every readable process must run from the
# package, a renderer must have run, and no GPU process may run (software rendering by default, W-D12). A record
# with no path is counted as unreadable, never as foreign.
function Get-WebEngineProcessFindings([object[]]$Records, [string]$PackageRoot) {
    $failures = New-Object System.Collections.Generic.List[string]
    $readable = @($Records | Where-Object { $_.Path })
    foreach ($record in $readable) {
        if (-not (Test-PathInPackage $record.Path $PackageRoot)) {
            $failures.Add("a Qt WebEngine process ran from outside the staged package: $($record.Type) from $($record.Path)")
        }
    }
    $types = @($readable | ForEach-Object { $_.Type })
    if ($types -notcontains 'renderer') { $failures.Add('no renderer ran from the staged package') }
    $gpu = @($readable | Where-Object { $_.Type -eq 'gpu-process' })
    if ($gpu.Count -gt 0) {
        $failures.Add("a GPU process ran (the default is software rendering): $(($gpu | ForEach-Object { $_.Path }) -join ', ')")
    }
    # Callers wrap the call in @(): no failure then reads as an empty array.
    return $failures.ToArray()
}
