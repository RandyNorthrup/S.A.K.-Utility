# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Regression test for the external-tool half of scripts/scan_secrets.ps1.

.DESCRIPTION
    Two pushes at once on one PC failed each other's pre-push scan (2026-11-29): trufflehog 3.99.7
    clones into %TEMP%\trufflehog-<pid>-<n> and deletes every other trufflehog-* folder there as
    orphaned, a running scan's clone included. scan_secrets.ps1 now gives trufflehog a temporary
    folder of the scan's own, and says whether a nonzero exit was a finding (183) or the tool
    failing.

    The real scan_secrets.ps1 runs here, under Windows PowerShell as the pre-push hook runs it, in a
    small repository this test makes, with stand-ins for the two tools first on the PATH. The
    trufflehog stand-in does what the real one was seen to do: it makes its folder in TEMP, deletes
    every other trufflehog-* folder there, and fails when its own is gone. Two scans are started
    together and each stand-in waits for the other before it deletes, so without the fix they
    always collide. No secret and no real scanner is involved.
#>

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

$Script:Checks = 0
function Assert-Equal([string]$Actual, [string]$Expected, [string]$Name) {
    if ($Actual -cne $Expected) { throw "FAIL ${Name}: expected '$Expected', got '$Actual'" }
    $Script:Checks++
}
function Assert-Contains([string]$Text, [string]$Expected, [string]$Name) {
    if (-not $Text.Contains($Expected)) { throw "FAIL ${Name}: '$Expected' is not in: $Text" }
    $Script:Checks++
}

$windowsPowerShell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$git = (Get-Command git -CommandType Application -TotalCount 1 -ErrorAction Stop).Source
$base = Join-Path ([IO.Path]::GetTempPath()) ('sak-scan-secrets-temp-' + [guid]::NewGuid().ToString('N'))
$repo = Join-Path $base 'repo'
$bin = Join-Path $base 'bin'
$sharedTemp = Join-Path $base 'tmp'
New-Item -ItemType Directory -Path (Join-Path $repo 'scripts'), $bin, $sharedTemp -ErrorAction Stop | Out-Null
$saved = @{}
foreach ($name in 'PATH', 'TEMP', 'TMP', 'SAK_TEST_RENDEZVOUS', 'SAK_TEST_PARTNERS', 'SAK_TEST_TRUFFLEHOG_EXIT', 'SAK_TEST_GITLEAKS_EXIT') {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name)
}
$failure = $null
try {
    # The repository the scan runs in: the real script, where it expects to be, and one tracked file.
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'scan_secrets.ps1') -Destination (Join-Path $repo 'scripts\scan_secrets.ps1')
    [IO.File]::WriteAllText((Join-Path $repo 'README.txt'), "a fixture`n")
    & $git -C $repo init --quiet
    if ($LASTEXITCODE -ne 0) { throw "git init exited $LASTEXITCODE" }
    & $git -C $repo add --all
    if ($LASTEXITCODE -ne 0) { throw "git add exited $LASTEXITCODE" }

    # The stand-ins. A .cmd first on the PATH is the application Get-Command finds.
    [IO.File]::WriteAllText((Join-Path $bin 'gitleaks.cmd'), "@echo off`r`nif not `"%SAK_TEST_GITLEAKS_EXIT%`"==`"`" exit /b %SAK_TEST_GITLEAKS_EXIT%`r`nexit /b 0`r`n")
    [IO.File]::WriteAllText((Join-Path $bin 'trufflehog.cmd'),
        "@echo off`r`n`"$windowsPowerShell`" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"%~dp0trufflehog_standin.ps1`"`r`nexit /b %ERRORLEVEL%`r`n")
    [IO.File]::WriteAllText((Join-Path $bin 'trufflehog_standin.ps1'), @'
$ErrorActionPreference = 'Stop'
$rendezvous = $env:SAK_TEST_RENDEZVOUS
$partners = [int]$env:SAK_TEST_PARTNERS
# Where a Go program's os.TempDir() is on Windows: TMP, then TEMP.
$temp = [IO.Path]::GetTempPath().TrimEnd([char]92)
$mine = Join-Path $temp "trufflehog-$PID-1"
New-Item -ItemType Directory -Path $mine | Out-Null
Set-Content -LiteralPath (Join-Path $mine 'index.lock') -Value 'a clone in use'
Set-Content -LiteralPath (Join-Path $rendezvous "temp-$PID.txt") -Value $temp
function Wait-Partners([string]$Filter) {
    $limit = (Get-Date).AddSeconds(60)
    while (@(Get-ChildItem -LiteralPath $rendezvous -Filter $Filter).Count -lt $partners -and (Get-Date) -lt $limit) {
        Start-Sleep -Milliseconds 100
    }
}
# Every scan has its folder before any of them cleans, as two pushes started together have.
Wait-Partners 'temp-*.txt'
# As trufflehog 3.99.7: every other trufflehog-* folder in TEMP is taken for an orphan and deleted.
Get-ChildItem -LiteralPath $temp -Directory -Filter 'trufflehog-*' |
    Where-Object { $_.FullName -ne $mine } |
    ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force -ErrorAction SilentlyContinue }
Set-Content -LiteralPath (Join-Path $rendezvous "cleaned-$PID.txt") -Value 'done'
Wait-Partners 'cleaned-*.txt'
if (-not (Test-Path -LiteralPath (Join-Path $mine 'index.lock'))) {
    [Console]::Error.WriteLine("error cleaning temporary artifacts: $mine was deleted by another scan")
    exit 1
}
Remove-Item -LiteralPath $mine -Recurse -Force
if ($env:SAK_TEST_TRUFFLEHOG_EXIT) { exit [int]$env:SAK_TEST_TRUFFLEHOG_EXIT }
exit 0
'@)

    $env:PATH = "$bin;$($saved['PATH'])"
    $env:TEMP = $sharedTemp
    $env:TMP = $sharedTemp
    $Script:Round = 0
    # Starts @p Count scans together, as the hook starts one, and waits for them all.
    function Invoke-Scans([int]$Count, [string]$TrufflehogExit = '', [string]$GitleaksExit = '') {
        $Script:Round++
        $rendezvous = Join-Path $base "rendezvous-$Script:Round"
        New-Item -ItemType Directory -Path $rendezvous | Out-Null
        $env:SAK_TEST_RENDEZVOUS = $rendezvous
        $env:SAK_TEST_PARTNERS = "$Count"
        $env:SAK_TEST_TRUFFLEHOG_EXIT = $TrufflehogExit
        $env:SAK_TEST_GITLEAKS_EXIT = $GitleaksExit
        $started = @(1..$Count | ForEach-Object {
                $out = Join-Path $base "scan-$Script:Round-$_.out"
                $process = Start-Process -FilePath $windowsPowerShell -WindowStyle Hidden -PassThru `
                    -ArgumentList "-NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$repo\scripts\scan_secrets.ps1`"" `
                    -RedirectStandardOutput $out -RedirectStandardError "$out.err"
                $null = $process.Handle  # or Windows PowerShell and .NET lose the exit code
                [pscustomobject]@{ Process = $process; Out = $out }
            })
        $results = foreach ($scan in $started) {
            if (-not $scan.Process.WaitForExit(180000)) { $scan.Process.Kill(); throw "a scan did not end in 180 s" }
            $scan.Process.WaitForExit()
            $text = (@(Get-Content -LiteralPath $scan.Out -ErrorAction SilentlyContinue) +
                @(Get-Content -LiteralPath "$($scan.Out).err" -ErrorAction SilentlyContinue)) -join "`n"
            [pscustomobject]@{ Code = $scan.Process.ExitCode; Text = $text }
        }
        $temps = @(Get-ChildItem -LiteralPath $rendezvous -Filter 'temp-*.txt' | ForEach-Object { (Get-Content -LiteralPath $_.FullName -Raw).Trim() })
        return [pscustomobject]@{ Scans = @($results); Temps = $temps }
    }
    function Get-LeftBehind {
        # The scan's own folders and trufflehog's; Windows PowerShell's passing start-up files are not counted.
        return (@(Get-ChildItem -LiteralPath $sharedTemp -Force | Where-Object { $_.Name -match '^(sak-secret-scan-|trufflehog-)' } |
                ForEach-Object { $_.Name }) -join ', ')
    }

    # -- Two scans at once ---------------------------------------------------------------------------
    $pair = Invoke-Scans 2
    Assert-Equal (($pair.Scans | ForEach-Object { $_.Code }) -join ',') '0,0' "two scans at once both pass: $(($pair.Scans | ForEach-Object { $_.Text }) -join ' | ')"
    Assert-Equal "$($pair.Temps.Count)" '2' 'both ran trufflehog'
    Assert-Equal "$(@($pair.Temps | Select-Object -Unique).Count)" '2' 'each scan gave trufflehog a folder of its own'
    foreach ($temp in $pair.Temps) {
        Assert-Equal "$($temp -like "$sharedTemp\sak-secret-scan-*")" 'True' "the folder is the scan's own, in the temporary directory ($temp)"
    }
    Assert-Equal (Get-LeftBehind) '' 'nothing is left in the temporary directory afterwards'

    # -- What a nonzero exit was ---------------------------------------------------------------------
    $finding = (Invoke-Scans 1 -TrufflehogExit '183').Scans[0]
    Assert-Equal "$($finding.Code)" '183' "a verified secret keeps trufflehog's exit code"
    Assert-Contains $finding.Text 'trufflehog found a verified secret' 'and is called a finding'
    Assert-Equal (Get-LeftBehind) '' 'the folder goes after a finding too'
    $broken = (Invoke-Scans 1 -TrufflehogExit '2').Scans[0]
    Assert-Equal "$($broken.Code)" '2' "a failing trufflehog keeps its exit code"
    Assert-Contains $broken.Text 'trufflehog itself failed (exit 2). This is a tool error, not a finding' 'and is called a tool error'
    Assert-Equal (Get-LeftBehind) '' 'the folder goes after a tool error too'
    $leak = (Invoke-Scans 1 -GitleaksExit '1').Scans[0]
    Assert-Equal "$($leak.Code)" '1' "a failing gitleaks keeps its exit code"
    Assert-Contains $leak.Text 'gitleaks exited 1' 'and the scan names it'
} catch {
    $failure = $_.Exception.Message
} finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name]) }
    Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue
}

# One plain line names the check that failed.
if ($null -ne $failure) {
    Write-Host $failure
    exit 1
}
Write-Host "Secret scan temporary folders: $Script:Checks checks held."
