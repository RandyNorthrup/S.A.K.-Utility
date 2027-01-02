# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Lists every form label that still ends with a colon, and fails on one that is not in the
    reviewed baseline.

.DESCRIPTION
    Owner rule (2026-11-19): form labels carry NO trailing colon. The labels written before the
    rule are removed in ONE post-merge pass on the integration line (scripts/remove_label_colons.py
    --apply). Until then this gate is REPORT-ONLY for them: they are listed in
    scripts/label_colon_baseline.txt, and only a label that is not there fails. A baseline entry
    whose label is gone fails too, so the list only shrinks; the post-merge pass empties it.

    What counts as a label, and what is never one (log text, message boxes, tool tips, format
    strings, URLs, times, drive letters, keyboard hints, sentences, ...), is decided by
    scripts/remove_label_colons.py; its docstring lists the rules. A label is identified by its
    file and its text, so it survives code moving above it.

    Scope: with file paths (pre-commit), those files and their baseline entries; with none, or when
    the baseline or remove_label_colons.py is among the files, the whole tree.
.PARAMETER UpdateBaseline
    Rewrite the baseline from the tree as it is (review the difference before committing it).
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$Root = '',
    [string]$BaselinePath = '',
    [string]$Python = '',
    [switch]$UpdateBaseline,
    [Parameter(ValueFromRemainingArguments = $true)] [string[]]$Files = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($Root)) { $Root = Split-Path -Parent $PSScriptRoot }
$Root = [IO.Path]::GetFullPath($Root)
if ([string]::IsNullOrWhiteSpace($BaselinePath)) {
    $BaselinePath = Join-Path $Root 'scripts/label_colon_baseline.txt'
}
$Tool = Join-Path $PSScriptRoot 'remove_label_colons.py'

function Get-RelativePath {
    param([string]$Path)
    $full = [IO.Path]::GetFullPath([IO.Path]::Combine($Root, $Path))
    $base = $Root.TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if ($full.StartsWith($base, [StringComparison]::OrdinalIgnoreCase)) { $full = $full.Substring($base.Length) }
    return ($full -replace '\\', '/')
}

function Resolve-Python {
    if (-not [string]::IsNullOrWhiteSpace($Python)) { return $Python }
    foreach ($name in @('python', 'python3', 'py')) {
        $command = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($null -ne $command) { return $command.Source }
    }
    throw 'Python was not found: the label-colon gate cannot run.'
}

function Invoke-LabelTool {
    <#
    .SYNOPSIS
        The tool's TSV list for the tree or these files: @{ entries; scanned }. Fails loudly when
        the tool fails or does not report what it scanned (a silent empty list is no evidence).
    #>
    param([string[]]$Scope)
    $env:PYTHONIOENCODING = 'utf-8'
    $previousEncoding = [Console]::OutputEncoding
    [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)
    try {
        $arguments = @('-I', $Tool, '--tsv', '--root', $Root) + @($Scope)
        $output = & (Resolve-Python) @arguments
        $code = $LASTEXITCODE
    } finally { [Console]::OutputEncoding = $previousEncoding }
    if ($code -ne 0) { throw "remove_label_colons.py failed with exit code $code" }
    $entries = New-Object System.Collections.Generic.List[string]
    $scanned = -1
    foreach ($line in @($output)) {
        $text = [string]$line
        if ($text.StartsWith("#scanned`t")) { $scanned = [int]$text.Substring(9); continue }
        if ($text.Length -gt 0) { $entries.Add($text) }
    }
    if ($scanned -lt 0) { throw 'remove_label_colons.py did not report the files it scanned.' }
    return [pscustomobject]@{ entries = $entries.ToArray(); scanned = $scanned }
}

function Read-Baseline {
    $entries = @{}
    if (-not (Test-Path -LiteralPath $BaselinePath)) { return $entries }
    foreach ($line in [IO.File]::ReadAllLines($BaselinePath, [Text.Encoding]::UTF8)) {
        if ($line.Trim().Length -eq 0 -or $line.TrimStart().StartsWith('#')) { continue }
        if ($line.Split("`t").Count -ne 2) { throw "Malformed baseline line (want path<TAB>label): $line" }
        if ($entries.ContainsKey($line)) { $entries[$line]++ } else { $entries[$line] = 1 }
    }
    return $entries
}

$baselineRelative = Get-RelativePath $BaselinePath
$relativeFiles = @($Files | Where-Object { -not [string]::IsNullOrWhiteSpace($_) } | ForEach-Object { Get-RelativePath $_ })
# A changed baseline or classifier is judged against the whole tree.
$scanAll = $relativeFiles.Count -eq 0 -or $relativeFiles -contains $baselineRelative -or
    $relativeFiles -contains 'scripts/remove_label_colons.py'
$scope = @()
if (-not $scanAll) {
    $scope = @($relativeFiles | Where-Object {
            $_ -match '^(src|include)/.*\.(cpp|h|hpp|ui)$' -and $_ -notmatch '/third_party/' -and
            (Test-Path -LiteralPath (Join-Path $Root $_))
        })
    if ($scope.Count -eq 0) {
        Write-Host 'Label-colon check passed: no source file in scope.'
        exit 0
    }
}

$result = Invoke-LabelTool $scope
if ($scanAll -and $result.scanned -eq 0) {
    # Written, not thrown: pwsh wraps a thrown message to the console width and colors it, and a
    # caller reading the text (the test, a log grep) would not find it whole.
    Write-Host "No C++ or .ui sources under $Root\src or include: refusing an empty scan."
    exit 2
}
if (-not $scanAll -and $result.scanned -ne $scope.Count) {
    throw "remove_label_colons.py scanned $($result.scanned) of the $($scope.Count) file(s) it was given."
}

if ($UpdateBaseline) {
    $header = @('# Form labels that still end with a colon (scripts/check_label_colons.ps1, scripts/remove_label_colons.py).',
        '# Owner rule 2026-11-19: form labels carry NO trailing colon. The post-merge pass (remove_label_colons.py --apply)',
        '# empties this list. Never add a line by hand: a new label has no colon.',
        '# path<TAB>label text as written in the source; a repeated label appears once per site.')
    [IO.File]::WriteAllLines($BaselinePath, [string[]]($header + @($result.entries | Sort-Object)), (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Baseline written: $(@($result.entries).Count) label(s) in $BaselinePath"
    exit 0
}

$found = @{}
foreach ($entry in $result.entries) { if ($found.ContainsKey($entry)) { $found[$entry]++ } else { $found[$entry] = 1 } }
$scopeSet = New-Object System.Collections.Generic.HashSet[string]
foreach ($path in $scope) { [void]$scopeSet.Add($path) }
$baseline = Read-Baseline
$problems = New-Object System.Collections.Generic.List[string]
foreach ($key in $found.Keys) {
    $allowed = 0
    if ($baseline.ContainsKey($key)) { $allowed = $baseline[$key] }
    if ($found[$key] -gt $allowed) {
        $problems.Add("NEW LABEL WITH A TRAILING COLON $($key -replace "`t", ': ') (form labels carry no colon; run scripts/remove_label_colons.py --dry-run $($key.Split("`t")[0]))")
    }
}
foreach ($key in $baseline.Keys) {
    $path = $key.Split("`t")[0]
    if (-not $scanAll -and -not $scopeSet.Contains($path)) { continue }
    $now = 0
    if ($found.ContainsKey($key)) { $now = $found[$key] }
    if ($now -lt $baseline[$key]) {
        $problems.Add("STALE BASELINE ENTRY $($key -replace "`t", ': ') (the colon is gone: lower the baseline)")
    }
}

$total = 0
foreach ($count in $found.Values) { $total += $count }
if ($problems.Count -gt 0) {
    $problems | Sort-Object | ForEach-Object { Write-Host $_ }
    Write-Host "Label-colon check FAILED: $($problems.Count) problem(s)."
    exit 1
}
Write-Host "Label-colon check passed: $total baselined label colon(s) in $($result.scanned) file(s), none new."
exit 0
