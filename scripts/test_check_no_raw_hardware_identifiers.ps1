# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Tests scripts/check_no_raw_hardware_identifiers.ps1: what it fails, what it lets through, and that
    the repository passes it.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$Script:Gate = Join-Path $PSScriptRoot 'check_no_raw_hardware_identifiers.ps1'
$Script:Failures = New-Object System.Collections.Generic.List[string]
$Script:Passes = 0

function Assert-That {
    param([bool]$Condition, [string]$Name, [string]$Detail = '')
    if ($Condition) { $Script:Passes++ } else { $Script:Failures.Add("$Name $Detail") }
}

function Invoke-Gate {
    # The gate on a tree of one script, with these lines, as pre-commit would run it on that file.
    param([string]$Name, [string[]]$Lines, [string]$RelativePath = 'scripts/sample.ps1')
    $root = Join-Path ([IO.Path]::GetTempPath()) "sak-raw-id-gate-$PID-$Name"
    $file = Join-Path $root $RelativePath
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $file) | Out-Null
    [IO.File]::WriteAllLines($file, $Lines)
    try {
        # The gate fails by throwing, which reaches this process as a line on the child's stderr.
        # Windows PowerShell 5.1 turns such a line, redirected with 2>&1 under 'Stop', into a
        # terminating NativeCommandError before $LASTEXITCODE can be read; 'Continue' here (this
        # function's scope only) keeps it as text, as PowerShell 7 does.
        $ErrorActionPreference = 'Continue'
        $output = & (Get-Process -Id $PID).Path -NoProfile -NonInteractive -File $Script:Gate -Root $root $file 2>&1
        return [pscustomobject]@{ code = $LASTEXITCODE; text = (@($output | ForEach-Object { "$_" }) -join "`n") }
    } finally { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
}

# What fails: a raw value written into a field, or copied out by Select-Object, or the BIOS serial read at all.
foreach ($case in @(
        @{ name = 'field'; line = '    serial_number = [string]$disk.SerialNumber' },
        @{ name = 'quoted-field'; line = '        serial_number = "$($disk.SerialNumber)"' },
        @{ name = 'inline-field'; line = '$row = [ordered]@{ model = $d.FriendlyName; unique_id = $d.UniqueId }' },
        @{ name = 'select'; line = 'Get-Disk | Select-Object Number, FriendlyName, SerialNumber | ConvertTo-Json' },
        @{ name = 'bios'; line = '$text = @([string]$bios.Manufacturer, [string]$bios.SerialNumber) -join " "' },
        @{ name = 'bios-cim'; line = '$s = (Get-CimInstance Win32_BIOS).SerialNumber' })) {
    $run = Invoke-Gate -Name $case.name -Lines @('$disk = Get-Disk -Number 1', $case.line)
    Assert-That ($run.code -ne 0 -and $run.text -match 'RAW IDENTIFIER scripts/sample\.ps1:2:') "A raw identifier write fails the gate [$($case.name)]" $run.text
}

# What passes: hashed, compared, marked as never written, or in a comment.
foreach ($case in @(
        @{ name = 'hashed'; line = '    serial_sha256 = ConvertTo-HardwareIdHash ([string]$disk.SerialNumber)' },
        @{ name = 'hashed-cert'; line = '    serial_sha256 = (Get-CertSha256OfText "$($disk.SerialNumber)".Trim())' },
        @{ name = 'compared'; line = 'if ("$($disk.SerialNumber)".Trim() -ceq "$($pin.serial_number)") { $ok = $true }' },
        @{ name = 'marked'; line = '    unique_id = "$($disk.UniqueId)".Trim()  # raw-identifier-ok: matched in memory' },
        @{ name = 'comment'; line = '# serial = $disk.SerialNumber was how it used to be written' })) {
    $run = Invoke-Gate -Name $case.name -Lines @('$disk = Get-Disk -Number 1', $case.line)
    Assert-That ($run.code -eq 0) "A line that does not publish an identifier passes [$($case.name)]" $run.text
}
$run = Invoke-Gate -Name 'empty-marker' -Lines @('    unique_id = $disk.UniqueId  # raw-identifier-ok:')
Assert-That ($run.code -ne 0) 'A marker must say why' $run.text
$run = Invoke-Gate -Name 'product' -Lines @('    serial = $disk.SerialNumber') -RelativePath 'src/core/partition_scripts/x.ps1'
Assert-That ($run.code -eq 0) 'The product scripts under src/ are out of scope' $run.text

# The repository as it is: nothing writes an identifier raw.
$output = & (Get-Process -Id $PID).Path -NoProfile -NonInteractive -File $Script:Gate 2>&1
Assert-That ($LASTEXITCODE -eq 0) 'The repository passes the gate' (@($output | ForEach-Object { "$_" }) -join "`n")

if ($Script:Failures.Count -gt 0) {
    $Script:Failures | ForEach-Object { Write-Host "FAIL $_" }
    throw "$($Script:Failures.Count) raw-identifier gate check(s) failed, $($Script:Passes) held"
}
Write-Host "Raw hardware identifier gate: $($Script:Passes) checks held."
