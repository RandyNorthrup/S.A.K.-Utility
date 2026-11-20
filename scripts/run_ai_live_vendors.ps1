# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Runs the capped live run of the model vendors once, then deletes every key file, pass or fail.

.DESCRIPTION
    docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md section 6 and decisions D9 and D14. The owner's temporary
    API keys are streamed by the coordinator into files in -SecretDir, one per vendor, named
    openai.key, anthropic.key, zai.key, openrouter.key, gemini.key and meta.key, with an ACL that
    lets only the signed-in technician read them. This script:

      1. refuses to run elevated: it is meant for a job started with a standard-user token (on
         testpc2, the lane's console-session task), as the suite runs on a technician's PC;
      2. points SAK_LIVE_<VENDOR>_KEY_FILE at each of those files that exists (the path only: no
         key is read, printed or passed as an argument here; the test program reads the file) and
         SAK_LIVE_RUN_DIR at -RunDir, a new folder for the record and the captures;
      3. runs test_ai_live_vendors (CTest label live-ai) once, with ctest's non-interactive error
         mode;
      4. in a finally, whatever happened, deletes each of the six key files by its exact path,
         checks each is gone, and writes the deletion time of each (never a value) to its log;
         then deletes whatever is left of the temporary key vaults the program makes in the run
         folder (-RunDir\vault, one passphrase-protected vault per vendor, which the program
         deletes itself when the vendor ends), file by file, and checks the folder is gone.

    It writes only in -RunDir, a folder outside the repository and the application's folders, which
    it creates and which must not exist yet; it never writes in -SecretDir.

    Exit code: ctest's, or 3 when a key file or the vault folder could not be deleted (which
    outranks everything).

.PARAMETER BuildDir
    The configured, built CMake tree holding test_ai_live_vendors.

.PARAMETER SecretDir
    The folder the key files are in.

.PARAMETER RunDir
    A new folder for this run's driver log, ctest log, record and captures.

.PARAMETER Only
    Scenarios to run for some vendors, "vendor=scenario,scenario;vendor=..." (one string: a
    -File call binds a single value), set as SAK_LIVE_<VENDOR>_SCENARIOS; a vendor not named runs
    every scenario. A second live run that repeats one check: -Only "anthropic=thinking-off-probe".

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run_ai_live_vendors.ps1 -BuildDir W:\l4\repo\build\release-qt612 -SecretDir W:\l4\secret -RunDir W:\l4\live\run-20261118
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [string]$SecretDir = 'W:\l4\secret',
    [Parameter(Mandatory = $true)][string]$RunDir,
    [string]$Only = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# The six key files, by vendor, and the variable each is named by. Nothing else in -SecretDir is
# read or touched.
$vendors = [ordered]@{
    openai     = 'SAK_LIVE_OPENAI_KEY_FILE'
    anthropic  = 'SAK_LIVE_ANTHROPIC_KEY_FILE'
    zai        = 'SAK_LIVE_ZAI_KEY_FILE'
    openrouter = 'SAK_LIVE_OPENROUTER_KEY_FILE'
    gemini     = 'SAK_LIVE_GEMINI_KEY_FILE'
    meta       = 'SAK_LIVE_META_KEY_FILE'
}
$keyFiles = @($vendors.Keys | ForEach-Object { Join-Path $SecretDir "$_.key" })

$script:logLines = New-Object System.Collections.Generic.List[string]
function Write-DriverLog([string]$Line) {
    $stamped = '{0} {1}' -f (Get-Date).ToString('yyyy-MM-ddTHH:mm:ss.fffK'), $Line
    $script:logLines.Add($stamped)
    [Console]::Out.WriteLine($stamped)
}

# Only into the run folder this run created: an existing folder (an earlier run's) is never written.
$script:createdRunDir = $false
function Save-DriverLog {
    if (-not $script:createdRunDir) { return }
    $logPath = Join-Path $RunDir 'driver.log'
    [IO.File]::WriteAllLines($logPath, $script:logLines.ToArray(), [Text.Encoding]::ASCII)
}

# Deletes each key file by its exact path (a link there is removed itself, never followed) and
# checks it is gone. Returns the number that are still there.
function Remove-KeyFiles {
    $left = 0
    foreach ($path in $keyFiles) {
        if (-not (Test-Path -LiteralPath $path)) {
            Write-DriverLog "key file absent: $path"
            continue
        }
        try {
            $item = Get-Item -LiteralPath $path -Force
            if ($item.Attributes -band [IO.FileAttributes]::ReadOnly) {
                $item.Attributes = $item.Attributes -bxor [IO.FileAttributes]::ReadOnly
            }
            [IO.File]::Delete($path)
        } catch {
            Write-DriverLog "key file NOT deleted: $path ($($_.Exception.GetType().Name))"
        }
        if (Test-Path -LiteralPath $path) {
            Write-DriverLog "key file STILL PRESENT: $path"
            $left++
        } else {
            Write-DriverLog "key file deleted: $path"
        }
    }
    return $left
}

# Deletes one folder's contents by exact path, never following a link: a link (file or folder) is
# removed itself, a real folder emptied first, then removed.
function Remove-FolderContents([string]$Folder) {
    foreach ($item in @(Get-ChildItem -LiteralPath $Folder -Force)) {
        $isLink = ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0
        if ($item.PSIsContainer) {
            if (-not $isLink) { Remove-FolderContents $item.FullName }
            [IO.Directory]::Delete($item.FullName, $false)
        } else {
            [IO.File]::Delete($item.FullName)
        }
        Write-DriverLog "vault entry deleted: $($item.FullName)"
    }
}

# Deletes what is left of the program's temporary key vaults in the run folder (-RunDir\vault),
# with the key files; checks the folder is gone. Returns 1 when it is still there, else 0.
function Remove-RunVault {
    if (-not $script:createdRunDir) { return 0 }
    $vault = Join-Path $RunDir 'vault'
    if (-not (Test-Path -LiteralPath $vault)) {
        Write-DriverLog "vault folder absent: $vault"
        return 0
    }
    try {
        $root = Get-Item -LiteralPath $vault -Force
        if (($root.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0) { Remove-FolderContents $vault }
        [IO.Directory]::Delete($vault, $false)
    } catch {
        Write-DriverLog "vault folder NOT deleted: $vault ($($_.Exception.GetType().Name))"
    }
    if (Test-Path -LiteralPath $vault) {
        Write-DriverLog "vault folder STILL PRESENT: $vault"
        return 1
    }
    Write-DriverLog "vault folder deleted: $vault"
    return 0
}

function Test-Elevated {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

$ctestExit = 1
$left = 0
try {
    if (Test-Path -LiteralPath $RunDir) { throw "the run folder already exists: $RunDir" }
    New-Item -ItemType Directory -Path $RunDir | Out-Null
    $script:createdRunDir = $true
    Write-DriverLog "live run driver; build $BuildDir; secrets $SecretDir; run folder $RunDir"
    if (Test-Elevated) { throw 'this runs with a standard-user token only, and this token is elevated' }
    if ($env:SAK_TEST_ALLOW_REAL_HARDWARE -eq '1') { throw 'SAK_TEST_ALLOW_REAL_HARDWARE is set' }
    $ctest = Get-Command ctest -CommandType Application -ErrorAction Stop | Select-Object -First 1
    foreach ($vendor in $vendors.Keys) {
        $variable = $vendors[$vendor]
        $path = Join-Path $SecretDir "$vendor.key"
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            Set-Item -LiteralPath "Env:$variable" -Value $path
            Write-DriverLog "$vendor key file present; $variable set"
        } else {
            Remove-Item -LiteralPath "Env:$variable" -ErrorAction SilentlyContinue
            Write-DriverLog "$vendor key file absent; $variable not set (the vendor is not run)"
        }
    }
    foreach ($entry in @($Only -split ';' | Where-Object { $_.Trim() -ne '' })) {
        $name, $list = $entry -split '=', 2
        $name = $name.Trim().ToLowerInvariant()
        if (-not $vendors.Contains($name) -or [string]::IsNullOrWhiteSpace($list)) {
            throw "-Only names no vendor's scenarios: $entry"
        }
        $scenarioVariable = $vendors[$name] -replace '_KEY_FILE$', '_SCENARIOS'
        Set-Item -LiteralPath "Env:$scenarioVariable" -Value $list.Trim()
        Write-DriverLog "$name runs only: $($list.Trim()) ($scenarioVariable)"
    }
    $env:SAK_LIVE_RUN_DIR = $RunDir
    $ctestLog = Join-Path $RunDir 'ctest.log'
    Write-DriverLog "running test_ai_live_vendors with $($ctest.Source)"
    # The exit code is read straight after ctest, before anything else runs (AGENTS.md, "Wrong exit
    # code"); its standard error stays on the console, so a failed test cannot end this script.
    $output = & $ctest.Source --interactive-debug-mode 0 --test-dir $BuildDir -C Release `
        -R '^test_ai_live_vendors$' -L '^live-ai$' --no-tests=error -V --output-log $ctestLog
    $ctestExit = $LASTEXITCODE
    foreach ($line in @($output)) {
        if ($line -match 'LIVE (VENDOR|RESULT|RECORD)') { Write-DriverLog "  $line" }
    }
    Write-DriverLog "CTEST EXIT: $ctestExit"
} catch {
    Write-DriverLog "STOPPED: $($_.Exception.Message)"
    $ctestExit = 1
} finally {
    foreach ($variable in $vendors.Values) {
        Remove-Item -LiteralPath "Env:$variable" -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath "Env:$($variable -replace '_KEY_FILE$', '_SCENARIOS')" -ErrorAction SilentlyContinue
    }
    $left = Remove-KeyFiles
    Write-DriverLog "key files left: $left"
    $left += Remove-RunVault
    Save-DriverLog
}
if ($left -gt 0) { exit 3 }
exit $ctestExit
