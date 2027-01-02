# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Tests scripts/check_release_asset_contract.ps1, and that what the release writes passes it.

.DESCRIPTION
    The Scoop bucket and the Chocolatey package update from the release's SAK-Utility-Windows-x64.zip
    and its SHA256SUMS.txt (check_release_asset_contract.ps1 says how). Here:
      - the release's own producers, run as the release runs them: SHA256SUMS.txt from
        create_release_archive.ps1's template, then release.yml's "Create stable download alias" step
        (its run block, from the workflow file), and the checker passes what they leave;
      - each way the name or the format could change is refused: no zip, a second zip in the upload,
        a byte-order mark, the versioned name, a lower-case hash, other spacing, an extra line, and a
        hash that is not the zip's;
      - release.yml runs the checker in the verify job and on the publish job's upload folder.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
$Checker = Join-Path $ProjectRoot 'scripts\check_release_asset_contract.ps1'
$Archiver = Join-Path $ProjectRoot 'scripts\create_release_archive.ps1'
$Workflow = Join-Path $ProjectRoot '.github\workflows\release.yml'
$HostExecutable = (Get-Process -Id $PID).Path
$AssetName = 'SAK-Utility-Windows-x64.zip'
$Version = '0.9.4'
$script:Failures = 0

function Assert-Contract([bool]$Condition, [string]$Message) {
    if ($Condition) {
        Write-Host "PASS $Message"
    } else {
        Write-Host "FAIL $Message"
        $script:Failures++
    }
}

function Invoke-Checker([string]$Folder, [switch]$Uploaded) {
    $arguments = @('-NoProfile', '-NonInteractive', '-File', $Checker, '-Folder', $Folder)
    if ($Uploaded) { $arguments += '-Uploaded' }
    $output = & $HostExecutable @arguments 2>&1 | Out-String
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = $output }
}

function Get-Sha256Hex([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

# create_release_archive.ps1's SHA256SUMS template, filled as the archiver fills it.
function Get-ArchiverSums([string]$Package, [string]$ExeDigest, [string]$HelperDigest, [string]$ZipDigest) {
    $tokens = $null
    $errors = $null
    $ast = [Management.Automation.Language.Parser]::ParseFile($Archiver, [ref]$tokens, [ref]$errors)
    if ($errors.Count -gt 0) { throw "create_release_archive.ps1 does not parse" }
    $templates = @($ast.FindAll({ param($node)
        $node -is [Management.Automation.Language.ExpandableStringExpressionAst] -and
        $node.Value.StartsWith('SHA256 Checksums')
    }, $true))
    if ($templates.Count -ne 1) { throw "create_release_archive.ps1 has $($templates.Count) SHA256SUMS templates" }
    # The names the template uses.
    $exeHash = $ExeDigest
    $helperHash = $HelperDigest
    $zipHash = $ZipDigest
    $PackageName = $Package
    return $ExecutionContext.InvokeCommand.ExpandString($templates[0].Value)
}

# A release.yml step's "run: |" block with its indentation removed.
function Get-WorkflowRun([string]$Name) {
    $lines = [IO.File]::ReadAllLines($Workflow)
    $at = [Array]::IndexOf($lines, "    - name: $Name")
    if ($at -lt 0) { throw "release.yml has no step '$Name'" }
    $run = [Collections.Generic.List[string]]::new()
    $inRun = $false
    for ($i = $at + 1; $i -lt $lines.Count -and $lines[$i] -notmatch '^    - '; $i++) {
        if ($lines[$i] -ceq '      run: |') { $inRun = $true; continue }
        if (-not $inRun) { continue }
        if ($lines[$i] -match '^        (.*)$') { $run.Add($Matches[1]) }
        elseif ($lines[$i].Trim() -eq '') { $run.Add('') }
        else { break }
    }
    if ($run.Count -eq 0) { throw "release.yml's step '$Name' has no run block" }
    return ($run -join "`n")
}

# A release folder as the verify job leaves it: the versioned zip and SHA256SUMS from the archiver,
# then the stable alias step run in a child, from the root holding build/Release.
function New-ReleaseFolder([string]$Root) {
    $release = Join-Path $Root 'build\Release'
    New-Item -ItemType Directory -Force -Path $release | Out-Null
    $packageName = "SAK-Utility-v$Version"
    $versioned = Join-Path $release "$packageName-Windows-x64.zip"
    [IO.File]::WriteAllBytes($versioned, [Text.Encoding]::ASCII.GetBytes("release asset fixture $([guid]::NewGuid())"))
    $sums = Get-ArchiverSums $packageName ('A' * 64) ('B' * 64) (Get-Sha256Hex $versioned)
    [IO.File]::WriteAllText((Join-Path $release 'SHA256SUMS.txt'), $sums, [Text.UTF8Encoding]::new($false))
    $step = Join-Path $Root 'alias-step.ps1'
    [IO.File]::WriteAllText($step, (Get-WorkflowRun 'Create stable download alias'), [Text.UTF8Encoding]::new($false))
    $previous = $env:APP_VERSION
    $env:APP_VERSION = $Version
    Push-Location -LiteralPath $Root
    try {
        $output = & $HostExecutable -NoProfile -NonInteractive -File $step 2>&1 | Out-String
        if ($LASTEXITCODE -ne 0) { throw "The stable alias step failed (exit $LASTEXITCODE): $output" }
    } finally {
        Pop-Location
        $env:APP_VERSION = $previous
    }
    return $release
}

function Set-SumsLine([string]$Folder, [int]$Index, [string]$Line) {
    $path = Join-Path $Folder 'SHA256SUMS.txt'
    $lines = [IO.File]::ReadAllLines($path)
    $lines[$Index] = $Line
    [IO.File]::WriteAllLines($path, $lines, [Text.UTF8Encoding]::new($false))
}

$scratch = Join-Path ([IO.Path]::GetTempPath()) ("sak-release-asset-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null
try {
    $release = New-ReleaseFolder (Join-Path $scratch 'good')
    $zipHash = Get-Sha256Hex (Join-Path $release $AssetName)
    $good = Invoke-Checker $release
    Assert-Contract ($good.ExitCode -eq 0) "what the archiver and the alias step write passes: $($good.Output.Trim())"

    $upload = Join-Path $scratch 'upload'
    New-Item -ItemType Directory -Path $upload | Out-Null
    Copy-Item -LiteralPath (Join-Path $release $AssetName), (Join-Path $release 'SHA256SUMS.txt') -Destination $upload
    Assert-Contract ((Invoke-Checker $upload -Uploaded).ExitCode -eq 0) 'the upload folder of the zip and SHA256SUMS passes'
    Copy-Item -LiteralPath (Join-Path $release "SAK-Utility-v$Version-Windows-x64.zip") -Destination $upload
    $second = Invoke-Checker $upload -Uploaded
    Assert-Contract ($second.ExitCode -ne 0 -and $second.Output.Contains('a zip other than')) 'a second zip in the upload is refused'

    $cases = @(
        @{ Name = 'no zip under the published name'; Expect = 'is not in'; Edit = {
            param($f) Rename-Item -LiteralPath (Join-Path $f $AssetName) -NewName 'SAK-Utility-x64.zip' } },
        @{ Name = 'a byte-order mark'; Expect = 'byte-order mark'; Edit = {
            param($f) $p = Join-Path $f 'SHA256SUMS.txt'
            [IO.File]::WriteAllText($p, [IO.File]::ReadAllText($p), [Text.UTF8Encoding]::new($true)) } },
        @{ Name = 'the versioned zip name'; Expect = 'line 5'; Edit = {
            param($f) Set-SumsLine $f 4 "SAK-Utility-v$Version-Windows-x64.zip:  $zipHash" } },
        @{ Name = 'a lower-case hash'; Expect = 'line 5'; Edit = {
            param($f) Set-SumsLine $f 4 "${AssetName}:  $($zipHash.ToLowerInvariant())" } },
        @{ Name = 'other spacing'; Expect = 'line 3'; Edit = {
            param($f) Set-SumsLine $f 2 "sak_utility.exe: $('A' * 64)" } },
        @{ Name = 'an extra line'; Expect = 'has 6 lines'; Edit = {
            param($f) Add-Content -LiteralPath (Join-Path $f 'SHA256SUMS.txt') -Value 'extra' } },
        @{ Name = 'a hash that is not the zip''s'; Expect = 'but it is'; Edit = {
            param($f) Set-SumsLine $f 4 "${AssetName}:  $('C' * 64)" } }
    )
    $n = 0
    foreach ($case in $cases) {
        $n++
        $folder = Join-Path $scratch "case$n"
        Copy-Item -LiteralPath $release -Destination $folder -Recurse
        & $case.Edit $folder
        $result = Invoke-Checker $folder
        Assert-Contract ($result.ExitCode -ne 0 -and $result.Output.Contains($case.Expect)) (
            "$($case.Name) is refused ($($case.Expect)): $($result.Output.Trim())")
    }

    $workflowText = [IO.File]::ReadAllText($Workflow)
    Assert-Contract ($workflowText.Contains('& scripts/check_release_asset_contract.ps1 -Folder build/Release')) (
        'release.yml checks build/Release after the stable alias')
    Assert-Contract ($workflowText.Contains(
        "& scripts/check_release_asset_contract.ps1 -Folder (Join-Path `$env:GITHUB_WORKSPACE 'upload') -Uploaded")) (
        'release.yml checks the folder the publish job uploads')
} finally {
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}

if ($script:Failures -gt 0) {
    Write-Host "$script:Failures release asset contract check(s) failed"
    exit 1
}
Write-Host 'Release asset contract tests passed.'
exit 0
