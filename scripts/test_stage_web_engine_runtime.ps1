# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
<#
.SYNOPSIS
    Self-test of the Qt WebEngine runtime rule in scripts/stage_portable_release.ps1.

.DESCRIPTION
    A package with the web host's glue (sak_web_host.dll) carries every file of
    scripts/web_engine_package_files.ps1 and Chromium's locale paks for exactly the UI languages S.A.K.
    ships; a package without the glue carries nothing of Qt WebEngine. The stager's own functions run on
    fixture packages: the two good layouts pass; a missing runtime file, a locale S.A.K. does not ship and
    Qt WebEngine without the glue are refused. The stager must stage the glue before the Qt deployment
    (so windeployqt's plan reaches it) and check every package once. The locale list must be en-US plus
    one per UI language S.A.K. ships, and S.A.K. ships English only: no Qt translation in the build and
    no compiled translation in the tree.
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
$stageScript = Join-Path $repo 'scripts\stage_portable_release.ps1'
$failures = New-Object System.Collections.Generic.List[string]
. (Join-Path $repo 'scripts\web_engine_package_files.ps1')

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
foreach ($name in 'Test-PackageCarriesQtWebEngine', 'Assert-PackageWebEngineRuntime') {
    $nodes = @($ast.FindAll({ param($n)
                $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -ceq $name }, $true))
    if ($nodes.Count -ne 1) { throw "stage_portable_release.ps1 defines $name $($nodes.Count) times" }
    . ([scriptblock]::Create($nodes[0].Extent.Text))
}
function Get-Calls([string]$Name) {
    return @($ast.FindAll({ param($n)
                $n -is [Management.Automation.Language.CommandAst] -and $n.GetCommandName() -ceq $Name }, $true))
}
Check 'the stager checks every package for the runtime once' (@(Get-Calls 'Assert-PackageWebEngineRuntime').Count -eq 1)
$glueCopies = @(Get-Calls 'Copy-RequiredFile' | Where-Object { $_.Extent.Text -ceq 'Copy-RequiredFile $webHostGlue $packageRoot' })
$deploys = @(Get-Calls 'Invoke-RequiredScript' | Where-Object { $_.Extent.Text -match 'deploy_qt_runtime\.ps1' })
Check 'the stager stages the glue once, before the Qt deployment' (
    $glueCopies.Count -eq 1 -and $deploys.Count -eq 1 -and $glueCopies[0].Extent.StartOffset -lt $deploys[0].Extent.StartOffset)

# S.A.K.'s UI languages: English only while the build compiles no Qt translation and the tree holds none.
$cmake = Get-Content -LiteralPath (Join-Path $repo 'CMakeLists.txt') -Raw
$compiled = @(& git -C $repo ls-files -- '*.qm')
if ($LASTEXITCODE -ne 0) { throw "git ls-files failed in $repo" }
$sakTranslations = @($compiled) + @([regex]::Matches($cmake, 'qt6?_add_(translations|lrelease)') | ForEach-Object { $_.Value })
Check 'S.A.K. ships English only, so Chromium ships en-US only' (
    $sakTranslations.Count -eq 0 -and (@($ChromiumLocalePaks) -join ',') -ceq 'en-US.pak') ($sakTranslations -join ', ')
Check 'the runtime list holds the locale paks' (
    @($ChromiumLocalePaks | Where-Object { $WebEnginePackageFiles -notcontains "$ChromiumLocaleFolder\$_" }).Count -eq 0)

$root = Join-Path ([IO.Path]::GetTempPath()) ('sak-web-engine-runtime-' + [Guid]::NewGuid().ToString('N'))
try {
    function New-Package([string]$Name, [string[]]$Files) {
        $package = Join-Path $root $Name
        foreach ($relative in @('sak_utility.exe', 'Qt6Core.dll') + $Files) {
            $path = Join-Path $package $relative
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
            [IO.File]::WriteAllText($path, 'fixture')
        }
        return $package
    }
    $full = @($SakWebHostGlue) + $WebEnginePackageFiles

    $plain = New-Package 'plain' @()
    Check 'a package without the glue and without Qt WebEngine passes' ((Get-Refusal { Assert-PackageWebEngineRuntime $plain }) -eq '')
    $whole = New-Package 'whole' $full
    Check 'the glue with the whole runtime and en-US passes' ((Get-Refusal { Assert-PackageWebEngineRuntime $whole }) -eq '')
    foreach ($left in 'QtWebEngineProcess.exe', 'resources\icudtl.dat', 'resources\v8_context_snapshot.bin', "$ChromiumLocaleFolder\en-US.pak") {
        $package = New-Package ('without-' + [IO.Path]::GetFileNameWithoutExtension($left)) @($full | Where-Object { $_ -ne $left })
        $refusal = Get-Refusal { Assert-PackageWebEngineRuntime $package }
        Check "the glue without $left is refused" ($refusal -like "*without Qt WebEngine's runtime*$left*") $refusal
    }
    $extra = New-Package 'extra-locale' ($full + "$ChromiumLocaleFolder\de.pak")
    $refusal = Get-Refusal { Assert-PackageWebEngineRuntime $extra }
    Check 'a locale S.A.K. does not ship is refused' ($refusal -like "*Chromium locales 'de.pak, en-US.pak'*") $refusal
    $orphan = New-Package 'no-glue' $WebEnginePackageFiles
    $refusal = Get-Refusal { Assert-PackageWebEngineRuntime $orphan }
    Check 'Qt WebEngine without the glue is refused' ($refusal -like '*Qt WebEngine without the web host glue*') $refusal
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL: $_" }
    exit 1
}
Write-Host 'Qt WebEngine runtime staging self-test passed.'
exit 0
