# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    The operation proof's preparation on the PC, run for real against a folder of stand-ins.

.DESCRIPTION
    run_partition_manager_operation_proof.ps1 sends the PC a script, Get-OpsRunPrepareCode, before a
    run's rows. It created the run's evidence folder with -Force, so a folder that already held a run's
    evidence was written into, and it read each stale virtual disk with Get-DiskImage -ErrorAction
    Stop, so one Windows could not read stopped the whole run (testpc2, 2026-11-13). The function is
    read out of the script, its output run in this PowerShell with stand-ins for Get-DiskImage and
    Dismount-DiskImage, and nothing outside a temporary folder is touched.
#>

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
$Script = Join-Path $ProjectRoot 'scripts\run_partition_manager_operation_proof.ps1'
$HostExecutable = (Get-Process -Id $PID).Path
$Failures = @()

function Assert-That([bool]$Condition, [string]$Case, [string]$Detail) {
    if ($Condition) { Write-Host "PASS $Case" } else { Write-Host "FAIL $Case`n$Detail"; $script:Failures += $Case }
}

$tokens = $null
$errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($Script, [ref]$tokens, [ref]$errors)
if ($errors.Count -gt 0) { throw "run_partition_manager_operation_proof.ps1 does not parse" }
$definition = @($ast.FindAll({ param($node)
            $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Get-OpsRunPrepareCode'
        }, $true))
if ($definition.Count -ne 1) { throw 'run_partition_manager_operation_proof.ps1 has no Get-OpsRunPrepareCode' }
. ([scriptblock]::Create($definition[0].Extent.Text))

$root = Join-Path ([IO.Path]::GetTempPath()) ("sak-ops-prepare-" + [guid]::NewGuid().ToString('N'))
# Run in a process of its own, as the PC runs it, after stand-ins for the two cmdlets it reads disks with.
function Invoke-Prepare([string]$Output) {
    $standIns = @'
function Get-DiskImage { param($ImagePath, $ErrorAction)
    if ($ImagePath -like '*corrupt*') { throw 'The file or directory is corrupted and unreadable.' }
    [pscustomobject]@{ ImagePath = $ImagePath; Attached = ($ImagePath -like '*attached*') } }
function Dismount-DiskImage { param($ImagePath, $ErrorAction) [Console]::Out.WriteLine("DETACHED $(Split-Path -Leaf $ImagePath)") }
$ErrorActionPreference = 'Stop'

'@
    $file = Join-Path $root 'prepare.ps1'
    [IO.File]::WriteAllText($file, $standIns + (Get-OpsRunPrepareCode -Root $root -Output $Output))
    $text = & $HostExecutable -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $file 2>&1 | Out-String
    return [pscustomobject]@{ Code = $LASTEXITCODE; Text = $text }
}

try {
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'work') | Out-Null
    foreach ($name in 'plain.vhdx', 'corrupt.vhdx', 'attached.vhd', 'notes.txt') {
        Set-Content -LiteralPath (Join-Path $root "work\$name") -Value 'x'
    }

    # A first run: its own evidence folder, every stale virtual disk gone, the unreadable one named.
    $first = Join-Path $root 'evidence\run-20261116-120000'
    $run = Invoke-Prepare $first
    Assert-That ($run.Code -eq 0) 'A run prepares' $run.Text
    Assert-That (Test-Path -LiteralPath $first -PathType Container) 'and has an evidence folder of its own' $run.Text
    Assert-That ($run.Text -match 'cannot read: corrupt\.vhdx') 'A virtual disk Windows cannot read is named' $run.Text
    Assert-That ($run.Text -match 'DETACHED attached\.vhd') 'An attached one is detached first' $run.Text
    $left = @(Get-ChildItem -LiteralPath (Join-Path $root 'work') -File | ForEach-Object Name)
    Assert-That (($left -join ',') -ceq 'notes.txt') 'and every stale virtual disk is removed, nothing else' ($left -join ',')

    # A second run given the same evidence folder stops before it writes or removes anything.
    Set-Content -LiteralPath (Join-Path $first 'report.json') -Value '{}'
    Set-Content -LiteralPath (Join-Path $root 'work\again.vhdx') -Value 'x'
    $again = Invoke-Prepare $first
    Assert-That ($again.Code -ne 0 -and $again.Text -match 'exists already') 'A run never writes into another run''s evidence folder' $again.Text
    Assert-That (Test-Path -LiteralPath (Join-Path $root 'work\again.vhdx')) 'and stops before it clears anything' $again.Text
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($Failures.Count -gt 0) { throw "$($Failures.Count) operation proof preparation check(s) failed" }
Write-Host 'Operation proof preparation checks passed.'
