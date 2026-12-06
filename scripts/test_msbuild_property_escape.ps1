# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Runs the real MSBuild and pins, on the toolchain this tree builds with, how it parses a
    semicolon in a property value and how it parses the same character in the target switch.

.DESCRIPTION
    Five runs, each the counter-case for another, in both shells this repository's build steps
    use: the one CI runs (PowerShell 7) and Windows PowerShell, registered separately. Every
    argument is handed over exactly as a caller writes it, quoted as one argument, so what each
    run shows is that shell's parse plus MSBuild's own:
      escape-delivers: a property value that must arrive as ONE value needs its semicolon
      written as %3B, and the run shows the value whole.
      raw-splits: the same value spelled with a raw semicolon. MSBuild splits it, so the
      remainder is read as the next switch and the run is an error, not a second spelling.
      plain-value: a property value holding no semicolon needs no escape.
      target-list-separates: the target switch uses the raw semicolon as its separator, and
      every target named runs. This is the shape .github/workflows/ci.yml and nightly.yml use.
      target-escape-refused: %3B on the target switch is taken as part of the name and refused,
      so the property rule must NOT be applied to a target list.
    The two failing runs are the drills for the two passing ones, and each guard is drilled on
    its own: the case list names each guard, so a red says which guard it belongs to. What this
    proves is MSBuild's parse, not a project's text: the probe it runs holds no
    semicolon in its own source, so nothing a run prints is ambiguous. A machine with no
    MSBuild on PATH and nothing for vswhere to report exits 77, which CTest reports as skipped;
    the CI jobs that build this tree have the toolchain their build step uses, so the list runs
    there in full.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$TestCases = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# The probe project prints what MSBuild delivered for the property, and which targets ran.
# Its own text holds no semicolon, so nothing a run prints is ambiguous.
$probeProj = @'
<Project ToolsVersion="Current" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <Import Project="$(MSBuildToolsPath)\Microsoft.Common.CurrentVersion.targets"/>
  <Target Name="Show">
    <Message Importance="high" Text="PROBE prop=[$(ProbeValue)]"/>
  </Target>
  <Target Name="Second">
    <Message Importance="high" Text="PROBE second ran"/>
  </Target>
  <Target Name="Third">
    <Message Importance="high" Text="PROBE third ran"/>
  </Target>
</Project>
'@

function Resolve-InstalledMsBuild {
    param([Parameter(Mandatory = $true)][string]$Root)
    foreach ($relative in @('MSBuild\Current\Bin\amd64\MSBuild.exe', 'MSBuild\Current\Bin\MSBuild.exe')) {
        $full = Join-Path $Root $relative
        if (Test-Path -LiteralPath $full -PathType Leaf) { return (Resolve-Path -LiteralPath $full).Path }
    }
    return $null
}

# PATH first: that is how the CI jobs that build this tree reach MSBuild. Then the standard
# layouts of the toolset this tree is generated for, named rather than searched; a wide PATH
# search on a developer's machine would find some other toolset, and a guessed default finds
# nothing when the real one is missing.
function Get-MsBuildPath {
    $command = Get-Command MSBuild.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($command) { return (Resolve-Path -LiteralPath $command.Source).Path }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $install = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property path 2>$null |
            Select-Object -First 1
        if ($install) {
            $found = Resolve-InstalledMsBuild -Root $install
            if ($found) { return $found }
        }
    }
    foreach ($skuRoot in @('C:\Program Files (x86)\Microsoft Visual Studio\2022', 'C:\Program Files\Microsoft Visual Studio\2022')) {
        foreach ($sku in @('BuildTools', 'Community', 'Professional', 'Enterprise')) {
            $root = Join-Path $skuRoot $sku
            if (-not (Test-Path -LiteralPath $root -PathType Container)) { continue }
            $found = Resolve-InstalledMsBuild -Root $root
            if ($found) { return $found }
        }
    }
    return $null
}

function Get-ProbeDir {
    # The probe lives in this run's own scratch, the way the tests this file resembles keep theirs.
    $made = Join-Path ([IO.Path]::GetTempPath()) ('sak-msbuild-escape-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $made | Out-Null
    return $made
}

function Invoke-ProbeRun {
    param([string]$Exe, [string]$Proj, [string[]]$Switches)
    # Each element is one argument, the way a caller writes each switch; a list inside one
    # element is what ci.yml hands over ("/t:$targets").
    $output = @(& $Exe $Proj @Switches /nologo /verbosity:minimal 2>&1 | ForEach-Object { "$_" })
    $code = $LASTEXITCODE
    return [pscustomobject]@{ Given = ($Switches -join ' '); ExitCode = $code; Text = ($output -join "`n") }
}

$msBuildPath = Get-MsBuildPath
if (-not $msBuildPath) {
    Write-Host 'SKIP no MSBuild (nothing on PATH, and vswhere reported no install with Microsoft.Component.MSBuild)'
    exit 77
}

# The probe lives in this run's scratch, the way the tests this file resembles keep theirs.
$probeRoot = Get-ProbeDir
$probePath = Join-Path $probeRoot 'probe.proj'
Set-Content -LiteralPath $probePath -Value $probeProj

Write-Host "MSBuild: $msBuildPath"
Write-Host "Shell:   $((Get-Process -Id $PID).Path)"
Write-Host "Probe:   $probePath"
if ($TestCases.Count -gt 0) { Write-Host "Only:    $($TestCases -join ', ')" }

$allCases = [ordered]@{
    'escape-delivers' = @{ Args = @('/t:Show', '/p:ProbeValue=A%3BB'); Exit = 0; Says = @('PROBE prop=\[A;B\]') }
    'raw-splits' = @{ Args = @('/t:Show', '/p:ProbeValue=A;B'); Exit = 1; Says = @('MSB1006') }
    'plain-value' = @{ Args = @('/t:Show', '/p:ProbeValue=Plain'); Exit = 0; Says = @('PROBE prop=\[Plain\]') }
    'target-list-separates' = @{ Args = @('/t:Show;Second;Third'); Exit = 0; Says = @('PROBE second ran', 'PROBE third ran') }
    'target-escape-refused' = @{ Args = @('/t:Show%3BSecond'); Exit = 1; Says = @('MSB5016') }
}
$wanted = if ($TestCases.Count -eq 0) { @($allCases.Keys) } else { @($TestCases) }

try {
    foreach ($name in $wanted) {
        if (-not $allCases.Contains($name)) { throw "unknown case: $name" }
        $want = $allCases[$name]
        $run = Invoke-ProbeRun -Exe $msBuildPath -Proj $probePath -Switches $want.Args
        Write-Host ("  ran {0}: gave {1} -> exit {2}" -f $name, $run.Given, $run.ExitCode)
        $failed = @()
        if ($run.ExitCode -ne $want.Exit) { $failed += "expected exit $($want.Exit), got $($run.ExitCode)" }
        foreach ($say in $want.Says) {
            if ($run.Text -notmatch $say) { $failed += "the run does not say /$say/" }
        }
        if ($failed.Count -gt 0) { throw "[$name] $($failed -join '; '); the run printed: $($run.Text)" }
        Write-Host "PASS $name"
    }
} finally {
    Remove-Item -LiteralPath $probeRoot -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host 'test_msbuild_property_escape: all runs passed'
# Every case's MSBuild run leaves its own exit code behind, and two of them exit 1 on
# purpose, so the script must state its own result.
exit 0
