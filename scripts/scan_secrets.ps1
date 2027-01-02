# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Local secret and machine-path scan for S.A.K. Utility.

.DESCRIPTION
    Fails on key-shaped literals and developer-machine paths in tracked files.
    If gitleaks or trufflehog are installed, also runs those tools.
#>

param(
    [switch]$SkipExternalTools
)

$ErrorActionPreference = "Stop"

$ProjectRoot = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
Set-Location $ProjectRoot

$WindowsUserPathRegex = "C:[\\/]+Users[\\/]+(?!Username\b|Public\b|Default\b|All Users\b)[^\\/\s""']+"

$Patterns = @(
    # Require a token start: an embedded suffix of an identifier is not an API key.
    # Punctuation, whitespace and string boundaries still admit real key-shaped values.
    @{ Name = "OpenAI/API key"; Regex = "(?<![A-Za-z0-9_])sk-(proj-)?[A-Za-z0-9_-]{20,}" },
    @{ Name = "Context7 API key"; Regex = "ctx7sk-[A-Za-z0-9-]{20,}" },
    @{ Name = "GitHub token"; Regex = "gh[pousr]_[A-Za-z0-9_]{30,}" },
    @{ Name = "AWS access key"; Regex = "(AKIA|ASIA)[0-9A-Z]{16}" },
    @{ Name = "Google API key"; Regex = "AIza[0-9A-Za-z_-]{35}" },
    @{ Name = "Slack token"; Regex = "xox[baprs]-[0-9A-Za-z-]{20,}" },
    @{ Name = "Stripe key"; Regex = "[rs]k_(live|test)_[0-9A-Za-z]{20,}" },
    @{ Name = "SendGrid key"; Regex = "SG\.[0-9A-Za-z_-]{20,}\.[0-9A-Za-z_-]{20,}" },
    @{ Name = "Private key block"; Regex = "-----BEGIN [A-Z ]*PRIVATE KEY-----" },
    @{ Name = "JWT"; Regex = "eyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}" },
    @{ Name = "Bearer token"; Regex = "Bearer\s+[A-Za-z0-9._~+/-]{20,}" },
    @{ Name = "Developer user path"; Regex = $WindowsUserPathRegex }
)

$ExcludedPrefixes = @(
    "artifacts/",
    "build/",
    ".git/",
    "temp/",
    "_archived/"
)

function Convert-ToRepoPath {
    param([string]$Path)
    return ($Path -replace "\\", "/")
}

function Test-IsScannableFile {
    param([string]$Path)
    $repoPath = Convert-ToRepoPath $Path
    foreach ($prefix in $ExcludedPrefixes) {
        if ($repoPath.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $false
        }
    }
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $false
    }
    $extension = [System.IO.Path]::GetExtension($Path).ToLowerInvariant()
    return $extension -notin @(".exe", ".dll", ".lib", ".pdb", ".png", ".jpg", ".jpeg", ".ico",
                               ".zip", ".7z", ".gz", ".bz2", ".xz", ".pdf")
}

# $ErrorActionPreference does not turn a native nonzero exit into a terminating error, so
# check it explicitly: a failed/wrong-directory git invocation must not yield an empty list
# that then reports "clean".
$trackedFiles = git ls-files -c -m -o --exclude-standard
if ($LASTEXITCODE -ne 0) {
    throw "git ls-files failed with exit code $LASTEXITCODE; cannot perform a complete secret scan."
}
$Files = $trackedFiles |
    ForEach-Object { Convert-ToRepoPath $_ } |
    Where-Object { Test-IsScannableFile $_ } |
    Sort-Object -Unique

$Findings = @()
foreach ($file in $Files) {
    # A tracked, scannable file that cannot be read must fail closed rather than be
    # silently skipped -- a suppressed read error could hide a secret.
    try {
        $text = Get-Content -LiteralPath $file -Raw -ErrorAction Stop
    }
    catch {
        throw "Secret scan cannot read tracked file '$file': $($_.Exception.Message)"
    }
    if ($null -eq $text) {
        # Genuinely empty file: nothing to scan.
        continue
    }
    foreach ($pattern in $Patterns) {
        if ($text -match $pattern.Regex) {
            $Findings += [pscustomobject]@{
                File = $file
                Rule = $pattern.Name
            }
        }
    }
}

if ($Findings.Count -gt 0) {
    Write-Host "Secret/path scan failed:" -ForegroundColor Red
    $Findings | Format-Table -AutoSize | Out-String | Write-Host
    exit 1
}

Write-Host "Regex secret/path scan clean." -ForegroundColor Green

if ($SkipExternalTools) {
    exit 0
}

# -TotalCount 1: a tool reachable through two PATH entries (e.g. a hardlink plus its install
# directory) otherwise yields an array, whose .Source joins both paths into one bogus command.
$gitleaks = Get-Command gitleaks -CommandType Application -TotalCount 1 -ErrorAction SilentlyContinue
if ($gitleaks) {
    & $gitleaks.Source detect --source . --config .gitleaks.toml --redact --verbose
    $gitleaksExit = $LASTEXITCODE
    if ($gitleaksExit -ne 0) {
        # gitleaks exits 1 for a finding and for a failure of its own: its lines above say which.
        Write-Host "Secret scan failed: gitleaks exited $gitleaksExit (a finding it lists above, or its own error if it lists none)." -ForegroundColor Red
        exit $gitleaksExit
    }
} else {
    # Fail closed (R5-G21-4): the external scan was requested (no -SkipExternalTools), so a
    # missing gitleaks is a gate that cannot run, not a pass. Install gitleaks, or pass
    # -SkipExternalTools (as pre-commit and CI do) to run only the regex/path scan.
    Write-Error "gitleaks is required for the external secret scan but was not found on PATH. Install gitleaks, or pass -SkipExternalTools to run only the regex/path scan."
    exit 1
}

$trufflehog = Get-Command trufflehog -CommandType Application -TotalCount 1 -ErrorAction SilentlyContinue
if ($trufflehog) {
    # "file://." and NOT "file://$ProjectRoot". trufflehog mangles a Windows ABSOLUTE path in
    # every other form: backslashes get percent-encoded into an ssh:// URI with a bogus
    # hostname, and forward slashes get the drive letter prepended a second time. Both fail to
    # clone, so this arm of the gate could never run on this platform. It fails CLOSED --
    # blocking the push rather than skipping the scan -- which is why nothing surfaced it until
    # a push was first attempted. The script has already Set-Location'd to $ProjectRoot, so the
    # relative form names the same repository.
    #
    # A temporary folder of this scan's own, for trufflehog alone. trufflehog 3.99.7 clones into
    # %TEMP%\trufflehog-<pid>-<n> and, when it starts and when it ends, deletes every OTHER
    # trufflehog-* folder there as "orphaned", the clone of a trufflehog that is still running
    # included. Two pushes at once on one PC so failed each other's scan with exit 1 ("error
    # cleaning temporary artifacts ... index.lock: ... being used by another process",
    # 2026-11-29). With TEMP and TMP pointing at a folder nothing else uses, it has no other
    # scan's folder to delete. The folder is PID-local in the system temporary directory, as the
    # other scripts' captures are, and goes when the scan ends, however it ends.
    $scanTemp = Join-Path ([System.IO.Path]::GetTempPath()) ("sak-secret-scan-$PID-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $scanTemp -ErrorAction Stop | Out-Null
    $savedTemp = $env:TEMP
    $savedTmp = $env:TMP
    $trufflehogExit = -1
    try {
        $env:TEMP = $scanTemp
        $env:TMP = $scanTemp
        & $trufflehog.Source git "file://." --only-verified --fail --no-update
        $trufflehogExit = $LASTEXITCODE
    } finally {
        $env:TEMP = $savedTemp
        $env:TMP = $savedTmp
        # A clone's objects are read-only: -Force. A folder that will not go is named, and is not
        # a reason to fail a scan that has its answer.
        Remove-Item -LiteralPath $scanTemp -Recurse -Force -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $scanTemp) {
            Write-Warning "Could not remove the secret scan's temporary folder $scanTemp"
        }
    }
    # trufflehog --fail exits 183 for a verified secret; any other nonzero code is the tool
    # failing, which blocks the push just the same and must not be read as a finding.
    $trufflehogFindingExit = 183
    if ($trufflehogExit -eq $trufflehogFindingExit) {
        Write-Host "Secret scan failed: trufflehog found a verified secret in this repository's history (exit $trufflehogExit). Its report is above." -ForegroundColor Red
        exit $trufflehogExit
    }
    if ($trufflehogExit -ne 0) {
        Write-Host "Secret scan could not run: trufflehog itself failed (exit $trufflehogExit). This is a tool error, not a finding; its message is above." -ForegroundColor Red
        exit $trufflehogExit
    }
} else {
    # Fail closed (R5-G21-4): same rule as gitleaks above -- a requested external scan whose
    # tool is absent must fail loudly, never silently skip.
    Write-Error "trufflehog is required for the external secret scan but was not found on PATH. Install trufflehog, or pass -SkipExternalTools to run only the regex/path scan."
    exit 1
}
