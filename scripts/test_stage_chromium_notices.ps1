# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
<#
.SYNOPSIS
    Self-test of the Chromium notices rule in scripts/stage_portable_release.ps1.

.DESCRIPTION
    A package that carries Qt WebEngine (a Qt6WebEngine*.dll or QtWebEngineProcess.exe anywhere in it)
    ships third_party/qtwebengine/CHROMIUM_NOTICES.txt at its root, byte for byte; one without Qt
    WebEngine ships no such file. The stager's own functions are taken from its source and run on
    fixture packages: Qt WebEngine without the notices is refused (the DLL, and the process alone),
    a changed notices file is refused, the notices without Qt WebEngine are refused, and the two
    good layouts pass. The stager must copy the notices only when the package carries Qt WebEngine
    and check every package once. The committed notices file must name the Qt WebEngine release that
    THIRD_PARTY_LICENSES.md names.
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
$stageScript = Join-Path $repo 'scripts\stage_portable_release.ps1'
$noticesPath = Join-Path $repo 'third_party\qtwebengine\CHROMIUM_NOTICES.txt'
$failures = New-Object System.Collections.Generic.List[string]

function Check([string]$Label, [bool]$Condition, [string]$Detail = '') {
    if ($Condition) { Write-Host "ok: $Label" } else { $failures.Add("$Label $Detail") }
}
function Get-Refusal([scriptblock]$Body) {
    try { & $Body | Out-Null; return '' } catch { return $_.Exception.Message }
}

$tokens = $null
$errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($stageScript, [ref]$tokens, [ref]$errors)
if ($errors.Count -gt 0) { throw "stage_portable_release.ps1 does not parse: $($errors[0].Message)" }
foreach ($name in 'Test-PackageCarriesQtWebEngine', 'Assert-PackageChromiumNotices') {
    $nodes = @($ast.FindAll({ param($n)
                $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -ceq $name }, $true))
    if ($nodes.Count -ne 1) { throw "stage_portable_release.ps1 defines $name $($nodes.Count) times" }
    . ([scriptblock]::Create($nodes[0].Extent.Text))
}
function Get-Calls([string]$Name) {
    return @($ast.FindAll({ param($n)
                $n -is [Management.Automation.Language.CommandAst] -and $n.GetCommandName() -ceq $Name }, $true))
}
Check 'the stager checks every package for the notices once' (@(Get-Calls 'Assert-PackageChromiumNotices').Count -eq 1)
$guardedCopies = @($ast.FindAll({ param($n)
            $n -is [Management.Automation.Language.IfStatementAst] -and
            $n.Clauses.Count -eq 1 -and $n.Clauses[0].Item1.Extent.Text -match '^Test-PackageCarriesQtWebEngine ' -and
            $n.Clauses[0].Item2.Extent.Text -match 'Copy-RequiredFile \$chromiumNotices ' }, $true))
Check 'the stager copies the notices only into a package that carries Qt WebEngine' ($guardedCopies.Count -eq 1)
Check 'the stager takes the notices from third_party/qtwebengine' (
    (Get-Content -LiteralPath $stageScript -Raw).Contains('"third_party\qtwebengine\CHROMIUM_NOTICES.txt"'))

$root = Join-Path ([IO.Path]::GetTempPath()) ('sak-chromium-notices-' + [Guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Path $root | Out-Null
    $source = Join-Path $root 'CHROMIUM_NOTICES.txt'
    [IO.File]::WriteAllText($source, "Chromium notices fixture`r`n")
    function New-Package([string]$Name, [string[]]$Files) {
        $package = Join-Path $root $Name
        foreach ($relative in @('sak_utility.exe') + $Files) {
            $path = Join-Path $package $relative
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
            [IO.File]::WriteAllText($path, 'fixture')
        }
        return $package
    }

    $plain = New-Package 'plain' @('Qt6Core.dll')
    Check 'a package without Qt WebEngine and without the notices passes' ((Get-Refusal { Assert-PackageChromiumNotices $plain $source }) -eq '')
    $dll = New-Package 'dll' @('Qt6WebEngineCore.dll')
    $refusal = Get-Refusal { Assert-PackageChromiumNotices $dll $source }
    Check 'Qt WebEngine without the notices is refused' ($refusal -like '*carries Qt WebEngine without its Chromium notices*') $refusal
    $process = New-Package 'process' @('bin\QtWebEngineProcess.exe')
    $refusal = Get-Refusal { Assert-PackageChromiumNotices $process $source }
    Check 'QtWebEngineProcess.exe alone without the notices is refused' ($refusal -like '*without its Chromium notices*') $refusal
    Copy-Item -LiteralPath $source -Destination $dll
    Check 'Qt WebEngine with the notices passes' ((Get-Refusal { Assert-PackageChromiumNotices $dll $source }) -eq '')
    [IO.File]::WriteAllText((Join-Path $dll 'CHROMIUM_NOTICES.txt'), "Chromium notices fixture, edited`r`n")
    $refusal = Get-Refusal { Assert-PackageChromiumNotices $dll $source }
    Check 'a changed notices file is refused' ($refusal -like '*is not the repository*') $refusal
    Copy-Item -LiteralPath $source -Destination $plain
    $refusal = Get-Refusal { Assert-PackageChromiumNotices $plain $source }
    Check 'the notices without Qt WebEngine are refused' ($refusal -like '*without Qt WebEngine*') $refusal
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
}

# The committed notices are for the Qt WebEngine release the licences section names.
$section = [regex]::Match((Get-Content -LiteralPath (Join-Path $repo 'THIRD_PARTY_LICENSES.md') -Raw),
    '\*\*Version:\*\* Qt WebEngine (\d+\.\d+\.\d+)')
Check 'THIRD_PARTY_LICENSES.md names the Qt WebEngine release' $section.Success
if ((Test-Path -LiteralPath $noticesPath -PathType Leaf) -and $section.Success) {
    $head = @(Get-Content -LiteralPath $noticesPath -TotalCount 12 -Encoding UTF8)
    $named = @($head | Where-Object { $_ -match "^Qt WebEngine $([regex]::Escape($section.Groups[1].Value)) " })
    Check "the committed notices are Qt WebEngine $($section.Groups[1].Value)'s" ($named.Count -eq 1) ($head -join ' | ')
} else {
    $failures.Add("the committed notices file is missing: $noticesPath")
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL: $_" }
    exit 1
}
Write-Host 'Chromium notices staging self-test passed.'
exit 0
