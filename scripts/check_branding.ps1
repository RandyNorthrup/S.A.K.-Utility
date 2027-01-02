# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Fails when S.A.K.'s own files name the owner's separate agent-harness product or cite that
    repository's paths as a source.

.DESCRIPTION
    Owner rule (2026-11-19, as corrected the same day): S.A.K. never names or brands itself after
    the owner's harness product and never cites that repository's paths as a source, in shipped
    files, UI or the public repository. Provenance is given by vendor documentation, the recorded
    captures under tests/fixtures, or "prior research (MIT, same owner)".

    Only these are refused, case-insensitively:
      - the product's name, written with a hyphen, an underscore, a space or nothing between its
        three words;
      - a repository-path citation: that product's name or its one-word short name followed by a
        source path (src/, tests/, scripts/, packages/, apps/, lib/, docs/).
    Nothing else: "Muse" is Meta's real name for its models and agents (Muse Spark, Wonder, Ember)
    and stays everywhere, as do Meta's API terms. The patterns are assembled from parts below so
    this file and its test do not match themselves.

    Scope: tracked text files under src/, include/, resources/ (prompt and template texts
    included), docs/, scripts/ and tests/ (T2: the whole tree; T1: the changed files given), and,
    with -BinaryRoot, every .exe and .dll below each root, read as ASCII and UTF-16LE string runs
    (not raw bytes). A third-party binary that carries a hit is allowed only when
    scripts/branding_binary_allowlist.json lists its file name and SHA-256 with a reason.

    The vendored chat UI bundle (resources/web/chat, docs/AI_HARNESS_PORT_PLAN.md D-C13) is in the
    text scope, its minified main.js and its translation tables included, and must stay there: rcc
    may store a resource compressed inside the program, where the binary scan cannot read it, so
    this scan of the files rcc compiles (byte for byte, pinned by the bundle's manifest.json) is the
    bundle's gate. Other gates leave the bundle out (lizard, the ASCII check); this one never does.

    The bundle also may not name another coding agent or editor in text it can show
    (coordinator, 2026-11-27). Only files under resources/web/chat are read for this, and the
    names are matched in their display forms, case-sensitively: the minified script's
    identifiers (--vscode-* variables, the "claude" and "codex" enum values, the "openai-" and
    "anthropic-" header names its redaction knows) are not hits. Two exact texts that match but
    name no product are allowed by file: the word "Cursor" in the insert action, and the font
    "JetBrains Mono". S.A.K.'s own files name the vendors it supports and are not read for this.

.PARAMETER Files
    Changed files (pre-commit). With none, the whole scope is scanned.

.PARAMETER BinaryRoot
    Folders whose shipped .exe and .dll files are scanned too (a build output or a package).
#>
# PositionalBinding=$false + ValueFromRemainingArguments: pre-commit passes the changed files as
# bare arguments through -File, which a plain [string[]] would cut to the first one (AGENTS.md).
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$Root = '',
    [string[]]$BinaryRoot = @(),
    [string]$AllowlistPath = '',
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Files = @()
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# Windows PowerShell leaves $PSScriptRoot empty in a parameter default, so the root is found here.
if (-not $Root) { $Root = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) '..' }
$rootPath = (Resolve-Path -LiteralPath $Root).Path
if (-not $AllowlistPath) { $AllowlistPath = Join-Path $rootPath 'scripts/branding_binary_allowlist.json' }

$short = 'mu' + 'se'
$product = $short + '[-_ ]?' + 'spa' + 'rk' + '[-_ ]?' + 'co' + 'de'
$pathWords = '(src|tests?|scripts|packages|apps|lib|docs)[/\\]'
$patterns = @(
    [regex]::new($product, 'IgnoreCase'),
    [regex]::new('\b(' + $short + '|' + $product + ')\s+' + $pathWords, 'IgnoreCase')
)
$scopeDirs = @('src', 'include', 'resources', 'docs', 'scripts', 'tests')
# The chat UI bundle names no other coding agent or editor in text it can show. Display forms,
# case-sensitive, so the minified script's lower-case identifiers are not hits.
$bundlePrefix = 'resources/web/chat/'
$vendorPattern = [regex]::new('\b(?:Claude(?: Code)?|Codex|Cursor|(?:GitHub )?Copilot|Gemini(?: CLI)?|ChatGPT|Windsurf|Kiro|Cline|OpenCode|Grok|Aider|Devin|VS ?Code|Visual Studio Code|Anthropic|OpenAI|JetBrains|Amp|Zed)\b')
# Exact texts the pattern matches that name no product, each allowed only in its file.
$vendorAllowed = @(
    @{ file = 'resources/web/chat/main.js'; text = 'insertCode:"Insert at Cursor"' },
    @{ file = 'resources/web/chat/main.css'; text = '"JetBrains Mono"' }
)
$binaryExtensions = @('.exe', '.dll')

function Get-Relative([string]$Path) {
    $full = [IO.Path]::GetFullPath($Path)
    if ($full.StartsWith($rootPath, [StringComparison]::OrdinalIgnoreCase)) {
        return $full.Substring($rootPath.Length).TrimStart('\', '/').Replace('\', '/')
    }
    return $full.Replace('\', '/')
}

function Test-InScope([string]$Relative) {
    $first = ($Relative -split '/')[0]
    return $scopeDirs -contains $first
}

function Get-Hits([string]$Text) {
    $found = @()
    foreach ($pattern in $patterns) {
        foreach ($m in $pattern.Matches($Text)) { $found += $m }
    }
    return $found
}

# A vendor-name match in a bundle line, unless it lies inside an allowed text of that file.
function Get-VendorHits([string]$Relative, [string]$Line) {
    $spans = @()
    foreach ($entry in $vendorAllowed) {
        if ($entry.file -ne $Relative) { continue }
        $at = $Line.IndexOf($entry.text, [StringComparison]::Ordinal)
        while ($at -ge 0) {
            $spans += , @($at, ($at + $entry.text.Length))
            $at = $Line.IndexOf($entry.text, $at + 1, [StringComparison]::Ordinal)
        }
    }
    foreach ($m in $vendorPattern.Matches($Line)) {
        $inside = @($spans | Where-Object { $m.Index -ge $_[0] -and ($m.Index + $m.Length) -le $_[1] })
        if ($inside.Count -eq 0) { $m }
    }
}

# A binary's text as ASCII and as UTF-16LE (both byte alignments), cut into its printable runs: a
# name in a resource or a string table is in one of those, and a run of raw bytes is not a string.
# Decoding whole buffers and splitting with a regex is fast enough for a full build's programs.
$printableRun = [regex]::new('[ -~]{4,}')
function Get-StringRuns([byte[]]$Bytes) {
    $texts = @([Text.Encoding]::GetEncoding(28591).GetString($Bytes))
    $texts += [Text.Encoding]::Unicode.GetString($Bytes)
    if ($Bytes.Length -gt 1) { $texts += [Text.Encoding]::Unicode.GetString($Bytes, 1, $Bytes.Length - 1) }
    foreach ($text in $texts) {
        foreach ($m in $printableRun.Matches($text)) { $m.Value }
    }
}

$problems = New-Object System.Collections.Generic.List[string]
$vendorProblems = New-Object System.Collections.Generic.List[string]
$scanned = 0

if ($Files.Count -gt 0) {
    $textFiles = @($Files | ForEach-Object { Join-Path $rootPath $_ } | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf })
} else {
    $listed = @(& git -C $rootPath ls-files -- @scopeDirs)
    if ($LASTEXITCODE -ne 0) { throw "git ls-files failed in $rootPath" }
    $textFiles = @($listed | ForEach-Object { Join-Path $rootPath $_ })
}
foreach ($file in $textFiles) {
    $relative = Get-Relative $file
    if (-not (Test-InScope $relative)) { continue }
    $bytes = [IO.File]::ReadAllBytes($file)
    $scanned++
    if ([Array]::IndexOf($bytes, [byte]0) -ge 0) {
        foreach ($run in (Get-StringRuns $bytes)) {
            foreach ($m in (Get-Hits $run)) { $problems.Add("${relative}: binary string run: $($m.Value)") }
        }
        continue
    }
    $lines = [Text.Encoding]::UTF8.GetString($bytes) -split "`r?`n"
    $isBundle = $relative.StartsWith($bundlePrefix, [StringComparison]::OrdinalIgnoreCase)
    for ($n = 0; $n -lt $lines.Count; $n++) {
        foreach ($m in (Get-Hits $lines[$n])) { $problems.Add("${relative}:$($n + 1): $($m.Value)") }
        if ($isBundle) {
            foreach ($m in (Get-VendorHits $relative $lines[$n])) {
                $vendorProblems.Add("${relative}:$($n + 1): $($m.Value)")
            }
        }
    }
}

$allowed = @()
if ($BinaryRoot.Count -gt 0 -and (Test-Path -LiteralPath $AllowlistPath)) {
    $allowed = @((Get-Content -LiteralPath $AllowlistPath -Raw | ConvertFrom-Json).binaries)
}
$binaries = 0
foreach ($folder in $BinaryRoot) {
    if (-not (Test-Path -LiteralPath $folder -PathType Container)) { throw "binary root not found: $folder" }
    foreach ($item in (Get-ChildItem -LiteralPath $folder -Recurse -File | Where-Object { $binaryExtensions -contains $_.Extension.ToLowerInvariant() })) {
        $binaries++
        $hits = @(Get-StringRuns ([IO.File]::ReadAllBytes($item.FullName)) | ForEach-Object { Get-Hits $_ })
        if ($hits.Count -eq 0) { continue }
        $hash = (Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
        $entry = @($allowed | Where-Object { $_.file -eq $item.Name -and $_.sha256 -eq $hash })
        if ($entry.Count -gt 0) {
            Write-Host "allowed third-party binary $($item.Name) $hash ($($entry[0].reason))"
            continue
        }
        foreach ($m in $hits) { $problems.Add("$($item.FullName) (SHA-256 $hash): binary string run: $($m.Value)") }
    }
}

$failed = $false
if ($problems.Count -gt 0) {
    Write-Host "Branding check FAILED: S.A.K.'s files name the owner's harness product or cite its repository's paths:"
    $problems | ForEach-Object { Write-Host "  $_" }
    Write-Host "Cite vendor documentation, a recorded capture under tests/fixtures, or 'prior research (MIT, same owner)'."
    $failed = $true
}
if ($vendorProblems.Count -gt 0) {
    Write-Host "Branding check FAILED: the chat UI bundle names another coding agent or editor:"
    $vendorProblems | ForEach-Object { Write-Host "  $_" }
    Write-Host "Fold the string out in the bundle's S.A.K. build (FOLDED_STRINGS) and re-vendor; never edit the bundle."
    $failed = $true
}
if ($failed) { exit 1 }
Write-Host "Branding check passed: $scanned text file(s), $binaries binary file(s)."
exit 0
