# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Proves that a certification row waits for the step client's exit code instead of tripping over it.

.DESCRIPTION
    The client's task writes its exit code to <job>.done, and the row polls for that file. On
    2026-12-31 a row looked while the task still held the file, and the certification run stopped on
    "being used by another process" although the operation had passed. A look a moment later could
    have read the file empty, which converts to exit code 0.

    Read-RbClientExitCode is run on a file that is missing, held open, empty and complete. Then the
    rows script's own Invoke-CertClient waits on a file that is listed, held, then left empty, and
    only then written. Nothing here starts a task, the client or touches a disk.
#>

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'partition_manager_readback.ps1')
$RowsScript = Join-Path $PSScriptRoot 'run_partition_manager_app_certification.ps1'

function Assert-Condition {
    param(
        [Parameter(Mandatory = $true)] [bool]$Condition,
        [Parameter(Mandatory = $true)] [string]$Message
    )
    if (-not $Condition) { throw $Message }
}

# How long the stand-in task holds the file, and then leaves it empty: each spans several polls.
$HoldMilliseconds = 1500
$EmptyMilliseconds = 1500
# A code no default gives.
$ClientExitCode = 7

$root = Join-Path ([IO.Path]::GetTempPath()) "sak-client-exit-code-$PID"
New-Item -ItemType Directory -Force -Path $root | Out-Null
try {
    $file = Join-Path $root 'one.done'
    Assert-Condition ($null -eq (Read-RbClientExitCode -Path $file)) 'A missing file gave an exit code'

    foreach ($share in [IO.FileShare]::None, [IO.FileShare]::Read) {
        $held = [IO.File]::Open($file, [IO.FileMode]::Create, [IO.FileAccess]::Write, $share)
        try {
            Assert-Condition ($null -eq (Read-RbClientExitCode -Path $file)) "A file its writer holds (sharing $share) gave an exit code"
        } finally { $held.Dispose() }
    }
    Assert-Condition ($null -eq (Read-RbClientExitCode -Path $file)) 'An empty file gave an exit code'

    foreach ($code in 0, $ClientExitCode, -1073741819) {
        "$code" | Set-Content -LiteralPath $file
        $read = Read-RbClientExitCode -Path $file
        Assert-Condition ($null -ne $read -and $read -eq $code) "Exit code $code was read as '$read'"
    }

    # The rows script's own wait, lifted out of it: the script itself runs only on a certification machine.
    $errors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile($RowsScript, [ref]$null, [ref]$errors)
    Assert-Condition (@($errors).Count -eq 0) 'The rows script does not parse'
    $wait = @($ast.FindAll({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -ceq 'Invoke-CertClient' }, $true))
    Assert-Condition ($wait.Count -eq 1) "The rows script has $($wait.Count) Invoke-CertClient functions, not 1"
    . ([scriptblock]::Create($wait[0].Extent.Text))

    $WorkRoot = $root
    $Script:ClientTask = 'stand-in'
    $Script:Writer = [powershell]::Create()
    $Script:Writing = $null
    function Get-CertHelperObservation { param([string]$ClientPidPath, [hashtable]$Seen) }
    function schtasks.exe {
        # The task's part: the file is there at once, held, then empty, then complete.
        $ready = New-Object Threading.ManualResetEventSlim $false
        [void]$Script:Writer.AddScript({
                param($Path, $Hold, $Empty, $Code, $Listed)
                $stream = [IO.File]::Open($Path, [IO.FileMode]::Create, [IO.FileAccess]::Write, [IO.FileShare]::None)
                $Listed.Set()
                Start-Sleep -Milliseconds $Hold
                $stream.Dispose()
                Start-Sleep -Milliseconds $Empty
                [IO.File]::WriteAllText($Path, "$Code`r`n")
            }).AddArgument("$root\job.done").AddArgument($HoldMilliseconds).AddArgument($EmptyMilliseconds).AddArgument($ClientExitCode).AddArgument($ready)
        $Script:Writing = $Script:Writer.BeginInvoke()
        if (-not $ready.Wait(30000)) { throw 'The stand-in task never made the file' }
        $global:LASTEXITCODE = 0
    }
    try {
        $seen = Invoke-CertClient -JobPath (Join-Path $root 'job') -TimeoutSeconds 30
        [void]$Script:Writer.EndInvoke($Script:Writing)
    } finally {
        # Let the stand-in finish first, or the cleanup below trips over its file and hides the cause.
        if ($Script:Writing) { [void]$Script:Writing.AsyncWaitHandle.WaitOne($HoldMilliseconds + $EmptyMilliseconds + 30000) }
        $Script:Writer.Dispose()
    }
    Assert-Condition ($seen.exit_code -eq $ClientExitCode) "The row read exit code '$($seen.exit_code)', and the client ended with $ClientExitCode"

    Write-Host 'PASS: a row waits for the step client exit code while its file is held or empty.'
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force
}
