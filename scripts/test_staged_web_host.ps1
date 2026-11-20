# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
<#
.SYNOPSIS
    The web host loads and runs from a staged portable package, and only from it (W3).

.DESCRIPTION
    Stages a package from this build with scripts/stage_portable_release.ps1, adds the page suites
    (test_web_engine_loadable, test_web_host_pages, test_web_host_app_folder) and only the test-only files
    they import that the package lacks (Qt6Test.dll and the like, and the offscreen platform plugin), and
    runs them from the package folder with QTWEBENGINEPROCESS_PATH, QTWEBENGINE_RESOURCES_PATH and
    QTWEBENGINE_LOCALES_PATH unset: Qt WebEngine must find its helper, resources and locale in the
    package, as it does for a user. While they run, every QtWebEngineProcess.exe they start is read:
    each must run from the package, a renderer must have run, and no GPU process may (the software
    default, W-D12). The suites refuse to start Qt WebEngine unless software rendering is settled
    (tests/support/web_host_page_suite.h); the GPU-process check is the second line, read from the
    processes that actually ran. A suite that fails is reported with its standard error. test_web_host_app_folder is the app-folder snapshot: a page session writes nothing
    outside the package's folder. None of the added test files may be a Qt WebEngine runtime file.
    The package is removed afterwards.

    Not in T2 (label web-runtime, run on a test PC): CI builds without the web host and its runner has
    no desktop session to render pages in; the page suites themselves carry the same label.
#>
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$BuildDirectory)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
. (Join-Path $repo 'scripts\windows_runtime_dlls.ps1')
. (Join-Path $repo 'scripts\web_engine_package_files.ps1')
. (Join-Path $repo 'scripts\web_engine_process_check.ps1')
. (Join-Path $repo 'scripts\developer_environment.ps1')
$release = Join-Path ([IO.Path]::GetFullPath($BuildDirectory)) 'Release'
$suites = @('test_web_engine_loadable.exe', 'test_web_host_pages.exe', 'test_web_host_app_folder.exe')
$name = "SAK-Staged-WebHost-$PID"
$package = Join-Path $release $name
$failures = New-Object System.Collections.Generic.List[string]
$process = $null
$cleanupWaitMs = 30000
function Check([string]$Label, [bool]$Condition, [string]$Detail = '') {
    if ($Condition) { Write-Host "ok: $Label" } else { $failures.Add("$Label $Detail") }
}

function Find-Dumpbin {
    # The Visual Studio this build was configured with (scripts/developer_environment.ps1 is the
    # one place that asks which one; a PC may hold several).
    $cache = Join-Path ([IO.Path]::GetFullPath($BuildDirectory)) 'CMakeCache.txt'
    $install = Resolve-SakVisualStudioRoot -CachePath $cache
    $found = @(Get-ChildItem -Path (Join-Path $install 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe') -ErrorAction Stop)
    if ($found.Count -eq 0) { throw 'dumpbin.exe was not found' }
    return $found[-1].FullName
}
function Get-Imports([string]$Dumpbin, [string]$File) {
    $inSection = $false
    $names = @()
    foreach ($line in (& $Dumpbin /DEPENDENTS $File)) {
        if ($line -match 'Image has the following( delay load)? dependencies:') { $inSection = $true; continue }
        if ($line -match '^\s+Summary') { $inSection = $false; continue }
        if ($inSection -and $line -match '^\s+(\S+\.\w+)\s*$') { $names += $Matches[1] }
    }
    return $names
}
function Test-IsWebEngineRuntimeFile([string]$Relative) {
    return $Relative -like 'Qt6WebEngine*' -or $Relative -ieq 'QtWebEngineProcess.exe' -or
        $Relative -like 'resources\*' -or $Relative -like 'translations\*' -or $Relative -ieq $SakWebHostGlue
}

try {
    if (Test-Path -LiteralPath $package) { throw "staged-package target unexpectedly exists: $package" }
    $stage = & (Get-Process -Id $PID).Path -NoProfile -NonInteractive -File (Join-Path $repo 'scripts\stage_portable_release.ps1') `
        -BuildDir $release -PackageName $name 2>&1 | Out-String
    Check 'the package stages' ($LASTEXITCODE -eq 0) $stage
    $runtime = @(@($SakWebHostGlue, 'CHROMIUM_NOTICES.txt') + $WebEnginePackageFiles | Where-Object {
            -not (Test-Path -LiteralPath (Join-Path $package $_) -PathType Leaf) })
    Check 'the staged package carries the glue and Qt WebEngine''s runtime' ($runtime.Count -eq 0) ($runtime -join ', ')
    if ($failures.Count -gt 0) { throw 'staging failed' }

    # The page suites and only the test-only files they import that the package lacks.
    $dumpbin = Find-Dumpbin
    $added = New-Object System.Collections.Generic.List[string]
    foreach ($suite in $suites) {
        Copy-Item -LiteralPath (Join-Path $release $suite) -Destination $package
        $added.Add($suite)
        foreach ($dll in Get-Imports $dumpbin (Join-Path $release $suite)) {
            if ((Test-IsSystemDll $dll) -or (Test-Path -LiteralPath (Join-Path $package $dll))) { continue }
            Copy-Item -LiteralPath (Join-Path $release $dll) -Destination $package -ErrorAction Stop
            $added.Add($dll)
        }
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $package 'platforms') | Out-Null
    Copy-Item -LiteralPath (Join-Path $release 'platforms\qoffscreen.dll') -Destination (Join-Path $package 'platforms')
    $added.Add('platforms\qoffscreen.dll')
    Write-Host "test-only files added: $($added -join ', ')"
    $runtimeAdded = @($added | Where-Object { Test-IsWebEngineRuntimeFile $_ })
    Check 'no added test file is a Qt WebEngine runtime file' ($runtimeAdded.Count -eq 0) ($runtimeAdded -join ', ')

    foreach ($variable in 'QTWEBENGINEPROCESS_PATH', 'QTWEBENGINE_RESOURCES_PATH', 'QTWEBENGINE_LOCALES_PATH') {
        [Environment]::SetEnvironmentVariable($variable, $null)
    }
    $env:QT_QPA_PLATFORM = 'offscreen'
    $env:QT_QPA_FONTDIR = Join-Path $repo 'tests\fixtures\web_host\fonts'
    # Every QtWebEngineProcess.exe a suite starts, by process id; the rule is Get-WebEngineProcessFindings
    # (scripts/web_engine_process_check.ps1, tested alone by scripts/test_web_engine_process_check.ps1).
    $records = @{}
    $unreadable = New-Object System.Collections.Generic.HashSet[int]
    foreach ($suite in $suites) {
        $results = Join-Path $package "$suite.txt"
        $errors = Join-Path $package "$suite.stderr.txt"
        $process = Start-Process -FilePath (Join-Path $package $suite) -ArgumentList @('-o', "$results,txt") `
            -WorkingDirectory $package -PassThru -NoNewWindow -RedirectStandardError $errors `
            -RedirectStandardOutput (Join-Path $package "$suite.stdout.txt")
        while (-not $process.HasExited) {
            foreach ($child in @(Get-CimInstance Win32_Process -Filter "Name='QtWebEngineProcess.exe' AND ParentProcessId=$($process.Id)" -ErrorAction SilentlyContinue)) {
                # A child that is exiting as it is read has no path or command line any more: read again from
                # the process itself, and count one that cannot be read at all instead of calling it foreign.
                # (Under strict mode a property of a process that has gone throws, so it is read only when found.)
                $path = [string]$child.ExecutablePath
                if (-not $path) {
                    $live = Get-Process -Id $child.ProcessId -ErrorAction SilentlyContinue
                    if ($null -ne $live) { $path = [string]$live.Path }
                }
                if (-not $path) { [void]$unreadable.Add($child.ProcessId); continue }
                $records[[int]$child.ProcessId] = New-WebEngineProcessRecord $child.ProcessId $path ([string]$child.CommandLine)
            }
            Start-Sleep -Milliseconds 250
        }
        $process.WaitForExit()
        $totals = @(Get-Content -LiteralPath $results -ErrorAction SilentlyContinue | Where-Object { $_ -like 'Totals:*' })
        Check "$suite passes from the staged package" ($process.ExitCode -eq 0 -and $totals.Count -eq 1 -and $totals[0] -match ' 0 failed') `
            ("exit $($process.ExitCode); $($totals -join ' '); " +
            "$(@(Get-Content -LiteralPath $results -ErrorAction SilentlyContinue | Where-Object { $_ -like 'FAIL*' }) -join ' | '); " +
            "stderr: $(@(Get-Content -LiteralPath $errors -ErrorAction SilentlyContinue | Select-Object -First 3) -join ' | ')")
    }
    $seen = @($records.Values | ForEach-Object { $_.Type } | Sort-Object -Unique)
    Write-Host "Qt WebEngine processes seen: $($seen -join ', '); exited before they could be read: $($unreadable.Count)"
    $findings = @(Get-WebEngineProcessFindings @($records.Values) $package)
    Check 'the Qt WebEngine processes ran from the staged package, a renderer among them, and no GPU process' `
        ($findings.Count -eq 0) ($findings -join '; ')
} catch {
    $failures.Add("the run stopped: $($_.Exception.Message)")
} finally {
    # A run that stopped while a suite ran leaves that suite, and the Qt WebEngine processes it started, holding
    # the package's run folder. Both were started from this run's own package folder: stop them, then remove
    # the package, giving Windows a bounded time to let go of it. A package that cannot be removed fails the run;
    # it never stops this script before the failures are reported.
    if ($null -ne $process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        [void]$process.WaitForExit($cleanupWaitMs)
    }
    foreach ($left in @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object {
                $_.ExecutablePath -and $_.ExecutablePath.StartsWith($package + '\', [StringComparison]::OrdinalIgnoreCase) })) {
        Stop-Process -Id $left.ProcessId -Force -ErrorAction SilentlyContinue
    }
    $deadline = [DateTime]::UtcNow.AddMilliseconds($cleanupWaitMs)
    while (Test-Path -LiteralPath $package) {
        try {
            Remove-Item -LiteralPath $package -Recurse -Force -ErrorAction Stop
        } catch {
            if ([DateTime]::UtcNow -ge $deadline) {
                $failures.Add("the staged package could not be removed: $($_.Exception.Message)")
                break
            }
            Start-Sleep -Milliseconds 500
        }
    }
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL: $_" }
    exit 1
}
Write-Host 'The web host loads and runs from the staged package.'
exit 0
