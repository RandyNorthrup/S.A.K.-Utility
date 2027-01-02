# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Fails on every product process launch that does not name its child's working directory.

.DESCRIPTION
    A child started without a working directory inherits S.A.K.'s own of that moment. That is System32
    (elevated) or the folder S.A.K. was started from, except while the web host makes a page's
    QtWebEngine objects: then it is webwd in the run folder (W-D7 in docs/WEB_HOST_PLAN.md), and a
    child another thread starts in that window would start there, keep the folder in use if it
    outlives S.A.K., and resolve a relative path against it. Ruling W-D9: every launch passes
    app_paths::childWorkingDirectory(), the working directory captured right after hardenProcessStart,
    explicitly. The post-merge sweep (2026-11-22) moved the 24 launches of 2026-11-20 over and retired
    their baseline, so the gate ASSERTS: any launch that names no working directory fails (W-S2: no
    release enables the web host until it does). A scripts/child_working_directory_baseline.txt that
    comes back (a merge of an older branch) fails too: there is nothing left to excuse.

    Found in C++ under src/ and include/ (whole-line comments are skipped):
      - QProcess::startDetached(program, arguments) with no working-directory argument;
      - start() or startDetached() on a QProcess variable of the file (declared as QProcess, made with
        new QProcess, or a QProcess& parameter) when the file never calls setWorkingDirectory on it;
      - CreateProcessW / CreateProcessAsUserW whose lpCurrentDirectory argument is null;
      - ShellExecuteW whose lpDirectory argument is null, and ShellExecuteExW(&info) when the file never
        sets info.lpDirectory;
      - QDesktopServices::openUrl on anything: a local file (sak::openLocalPathInShell opens one) or
        a web address (sak::openWebUrlInShell opens one; ruling 2026-11-22: the browser the shell
        starts for a link inherits our working directory too, the program's folder on a flash drive);
      - setOpenExternalLinks with anything but false (a QLabel or QTextBrowser that opens its own
        links does it with QDesktopServices::openUrl): turn it off and connect linkActivated or
        anchorClicked to sak::openWebUrlInShell.

    Scope: with file paths (pre-commit), those files; with none, the tree.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$Root = '',
    [Parameter(ValueFromRemainingArguments = $true)] [string[]]$Files = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($Root)) { $Root = Split-Path -Parent $PSScriptRoot }
$Root = [IO.Path]::GetFullPath($Root)
$RetiredBaseline = Join-Path $Root 'scripts/child_working_directory_baseline.txt'

function Get-RelativePath {
    param([string]$Path)
    $full = [IO.Path]::GetFullPath($Path)
    $base = $Root.TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if ($full.StartsWith($base, [StringComparison]::OrdinalIgnoreCase)) { $full = $full.Substring($base.Length) }
    return ($full -replace '\\', '/')
}

function Get-CallArguments {
    <#
    .SYNOPSIS
        The top-level arguments of the call whose '(' is at $Open in $Text, or $null when it does not
        close. String and character literals are skipped.
    #>
    param([string]$Text, [int]$Open)
    $depth = 0
    $start = $Open + 1
    $arguments = New-Object System.Collections.Generic.List[string]
    $quote = [char]0
    for ($i = $Open; $i -lt $Text.Length; $i++) {
        $c = $Text[$i]
        if ($quote -ne [char]0) {
            if ($c -eq '\') { $i++; continue }
            if ($c -eq $quote) { $quote = [char]0 }
            continue
        }
        if ($c -eq '"' -or $c -eq "'") { $quote = $c; continue }
        if ('([{'.Contains([string]$c)) { $depth++; continue }
        if (')]}'.Contains([string]$c)) {
            $depth--
            if ($depth -eq 0) {
                $last = $Text.Substring($start, $i - $start).Trim()
                if ($last.Length -gt 0 -or $arguments.Count -gt 0) { $arguments.Add($last) }
                return , $arguments.ToArray()
            }
            continue
        }
        if ($c -eq ',' -and $depth -eq 1) {
            $arguments.Add($Text.Substring($start, $i - $start).Trim())
            $start = $i + 1
        }
    }
    return $null
}

function Test-NullArgument {
    param([string[]]$Arguments, [int]$Index)
    if ($null -eq $Arguments -or $Arguments.Count -le $Index) { return $true }
    return $Arguments[$Index] -match '^(nullptr|NULL|0)$'
}

function Get-QProcessNames {
    param([string]$Text)
    $names = New-Object System.Collections.Generic.HashSet[string]
    $patterns = @(
        '\bQProcess\s*[*&]?\s*([A-Za-z_]\w*)\s*[;=({,)]',
        '\b([A-Za-z_]\w*)\s*=\s*new\s+QProcess\b',
        '\b(?:std::unique_ptr|QPointer|QScopedPointer)<QProcess>\s+([A-Za-z_]\w*)')
    foreach ($pattern in $patterns) {
        foreach ($m in [regex]::Matches($Text, $pattern)) { [void]$names.Add($m.Groups[1].Value) }
    }
    return , $names
}

function Get-SourceText {
    param([string]$Path)
    # Whole-line comments only: a "//" inside a string literal (a URL) must not end the line.
    $lines = [IO.File]::ReadAllLines($Path)
    $kept = foreach ($line in $lines) { if ($line.TrimStart().StartsWith('//')) { '' } else { $line } }
    return (@($kept) -join "`n")
}

function Get-LineOf {
    param([string]$Text, [int]$Index)
    return ($Text.Substring(0, $Index).Split("`n")).Count
}

function Get-SiteKey {
    param([string]$Text, [int]$Index)
    $lineStart = $Text.LastIndexOf("`n", [Math]::Max(0, $Index - 1)) + 1
    $lineEnd = $Text.IndexOf("`n", $Index)
    if ($lineEnd -lt 0) { $lineEnd = $Text.Length }
    return (($Text.Substring($lineStart, $lineEnd - $lineStart).Trim()) -replace '\s+', ' ')
}

function Find-LaunchSites {
    <#
    .SYNOPSIS
        Every launch in one file that names no working directory: @{ line; key; kind }.
    #>
    param([string]$Path)
    $text = Get-SourceText $Path
    # Members are declared in the class's header: include/sak/**/<name>.h or <name>.h beside the source.
    $header = ''
    if ($Path -like '*.cpp') {
        $headerName = [IO.Path]::GetFileNameWithoutExtension($Path) + '.h'
        $candidates = @(Join-Path ([IO.Path]::GetDirectoryName($Path)) $headerName)
        $include = Join-Path $Root 'include'
        if (Test-Path -LiteralPath $include) {
            $candidates += @(Get-ChildItem -LiteralPath $include -Recurse -File -Filter $headerName | ForEach-Object { $_.FullName })
        }
        foreach ($candidate in $candidates) {
            if (Test-Path -LiteralPath $candidate) { $header += "`n" + (Get-SourceText $candidate) }
        }
    }
    $names = Get-QProcessNames ($text + "`n" + $header)
    $sites = New-Object System.Collections.Generic.List[object]
    $add = { param($index, $kind) $sites.Add([pscustomobject]@{ line = (Get-LineOf $text $index); key = (Get-SiteKey $text $index); kind = $kind }) }

    foreach ($m in [regex]::Matches($text, '\bQProcess::startDetached\s*\(')) {
        $arguments = Get-CallArguments $text ($m.Index + $m.Length - 1)
        if ($null -ne $arguments -and $arguments.Count -lt 3) { & $add $m.Index 'QProcess::startDetached without a working directory' }
    }
    foreach ($m in [regex]::Matches($text, '\b([A-Za-z_]\w*)\s*(?:\.|->)\s*(?:start|startDetached)\s*\(')) {
        $name = $m.Groups[1].Value
        if (-not $names.Contains($name)) { continue }
        $set = '\b' + [regex]::Escape($name) + '\s*(?:\.|->)\s*setWorkingDirectory\s*\('
        if ($text -notmatch $set) { & $add $m.Index "QProcess '$name' started with no setWorkingDirectory" }
    }
    foreach ($m in [regex]::Matches($text, '\bCreateProcess(AsUser)?W?\s*\(')) {
        $arguments = Get-CallArguments $text ($m.Index + $m.Length - 1)
        $index = if ($m.Groups[1].Success) { 8 } else { 7 }
        if (Test-NullArgument $arguments $index) { & $add $m.Index 'CreateProcess with a null lpCurrentDirectory' }
    }
    foreach ($m in [regex]::Matches($text, '\bShellExecuteW\s*\(')) {
        $arguments = Get-CallArguments $text ($m.Index + $m.Length - 1)
        if (Test-NullArgument $arguments 4) { & $add $m.Index 'ShellExecuteW with a null lpDirectory' }
    }
    foreach ($m in [regex]::Matches($text, '\bShellExecuteExW\s*\(\s*&\s*([A-Za-z_]\w*)\s*\)')) {
        $set = '\b' + [regex]::Escape($m.Groups[1].Value) + '\s*\.\s*lpDirectory\s*='
        if ($text -notmatch $set) { & $add $m.Index 'ShellExecuteExW with no lpDirectory' }
    }
    foreach ($m in [regex]::Matches($text, '\bQDesktopServices::openUrl\s*\(')) {
        # Every openUrl fails; the argument only decides which helper the message names.
        $arguments = Get-CallArguments $text ($m.Index + $m.Length - 1)
        if ($null -eq $arguments) { $arguments = @() }
        $local = ($arguments -join ',') -match 'fromLocalFile'
        if (-not $local -and $arguments.Count -eq 1 -and $arguments[0] -match '^[A-Za-z_]\w*$') {
            # A QUrl variable made from a local path in the file (onExploreSelected's drive root was one).
            $made = '\b' + [regex]::Escape($arguments[0]) + '\s*(?:=|\(|\{)[^;]*?\bQUrl::fromLocalFile\b'
            $local = $text -match $made
        }
        if ($local) { & $add $m.Index 'QDesktopServices::openUrl on a local file (use sak::openLocalPathInShell)' }
        else { & $add $m.Index 'QDesktopServices::openUrl (use sak::openWebUrlInShell for a web address)' }
    }
    foreach ($m in [regex]::Matches($text, '\bsetOpenExternalLinks\s*\(')) {
        $arguments = Get-CallArguments $text ($m.Index + $m.Length - 1)
        if ($null -ne $arguments -and $arguments.Count -eq 1 -and $arguments[0] -eq 'false') { continue }
        & $add $m.Index 'setOpenExternalLinks opens links with QDesktopServices::openUrl (pass false; connect the link signal to sak::openWebUrlInShell)'
    }
    return $sites.ToArray()
}

$scanAll = $Files.Count -eq 0
$targets = if ($scanAll) {
    @('src', 'include') | ForEach-Object { Join-Path $Root $_ } | Where-Object { Test-Path $_ } |
        ForEach-Object { Get-ChildItem -LiteralPath $_ -Recurse -File } |
        Where-Object { $_.Extension -eq '.cpp' -or $_.Extension -eq '.h' } |
        Where-Object { $_.FullName -notmatch '[\\/]third_party[\\/]' } | ForEach-Object { $_.FullName }
} else {
    $Files | ForEach-Object { [IO.Path]::GetFullPath([IO.Path]::Combine($Root, $_)) } |
        Where-Object { (Get-RelativePath $_) -match '^(src|include)/.*\.(cpp|h)$' -and (Test-Path -LiteralPath $_) }
}
if ($scanAll -and @($targets).Count -eq 0) { throw "No C++ sources under $Root\src or include: refusing an empty scan." }

$problems = New-Object System.Collections.Generic.List[string]
$scanned = 0
foreach ($file in @($targets)) {
    $relative = Get-RelativePath $file
    $scanned++
    foreach ($site in @(Find-LaunchSites $file)) {
        $problems.Add("LAUNCH WITHOUT A WORKING DIRECTORY ${relative}:$($site.line): $($site.kind): $($site.key) (pass app_paths::childWorkingDirectory())")
    }
}
if (Test-Path -LiteralPath $RetiredBaseline) {
    $problems.Add("RETIRED BASELINE IS BACK: scripts/child_working_directory_baseline.txt (the gate asserts since the post-merge sweep; delete the file and give each launch a working directory)")
}

if ($problems.Count -gt 0) {
    $problems | Sort-Object | ForEach-Object { Write-Host $_ }
    Write-Host "Child working-directory check FAILED: $($problems.Count) problem(s)."
    exit 1
}
Write-Host "Child working-directory check passed: every launch names a working directory ($scanned file(s))."
exit 0
