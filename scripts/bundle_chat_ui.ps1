# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Vendors the chat UI bundle into resources/web/chat, pinned by SHA-256.
.DESCRIPTION
    The chat UI bundle is the AI chat's page (docs/AI_HARNESS_PORT_PLAN.md, UI1), compiled into
    S.A.K. under qrc:/web/chat/ (resources/web_chat.qrc). This script takes its release zip from a
    path given to it (nothing is downloaded), checks the zip against the pins below, and copies the
    zip's web/ folder byte for byte into resources/web/chat. It never edits the bundle: its
    manifest.json, its entry page's CSP and its scripts' integrity were written by the bundle's own
    build, and scripts/web_bundle_manifest.py is run here in --check mode only, which must pass on
    the bytes as they came.

    Provenance of the pinned zip:
      sak-chat-ui-0.18.2-sak.5.zip, 587,702 bytes: the extension's version 0.18.2 with S.A.K.'s
      own bundle tag sak.5 (owner, 2026-11-27: the bundle changes while the extension's version
      does not; the tag is S.A.K.'s own sequence, not SemVer order). Built by the chat UI bundle's
      S.A.K. host profile (npm ci; npm run schema:sak; npm run reference:generate; npm run
      package:sak, Node v24.20.0, npm 11.19.0) on the owner's workstation on 2026-12-05 (the
      fourth workstation build, under the owner's capped workstation-build ruling by the
      coordinator's ruling), from the harness's commit df16115c plus a 39-file source patch kept
      in the owner's local vendor-sources folder (SHA-256
      37537A4E878B857F78C876990E352A0AC531A69A18CA7BEAD99D9BB53C0E3A92, 71,637 bytes; checked by
      scripts/check_vendor_source_patch.ps1). Since 0.18.2: the editor's full "/" palette folded
      out with every string naming another agent or editor, /report shown (runReport), an
      Instructions row (hostAction showMemory), US spellings (sak.1); the host hide word
      rewindCode (sak.3), which hides the user-message menu's "Rewind Code to Here" and "Fork and
      Rewind", the two items that send rewindCode, so S.A.K. can show fork and rewind without
      them; the host hide words archiveSession and saveHistory (sak.4), which take the history
      palette's Archive/Unarchive button and its Delete key, and its Save (the header's and the
      row menu's), out of a history S.A.K. shows without them; and five more English display
      strings in US spelling (sak.5), with every key, value and enum the page and the host
      exchange left as it was.
      Layout: web/ (index.html, main.js, main.css, l10n/, schemas/, manifest.json listing only
      web/'s files) and THIRD_PARTY_NOTICES.txt at the zip's root.
    THIRD_PARTY_NOTICES.txt (pinned below) names the 74 packages compiled into main.js and main.css
    and their licenses. It is not a file a page loads, so it is not copied into resources/web/; the
    packages are listed in THIRD_PARTY_LICENSES.md under "Chat UI bundle components". A new zip
    changes the pins, that section and the files below in one commit.
.PARAMETER ZipPath
    The release zip. Its name, size and SHA-256 must equal the pins.
.PARAMETER Check
    Compare only: resources/web/chat must hold exactly the zip's web/ files, byte for byte.
    Nothing is written.
#>
param(
    [Parameter(Mandatory = $true)][string]$ZipPath,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$PinnedZipName = 'sak-chat-ui-0.18.2-sak.5.zip'
$PinnedZipBytes = 587702
$PinnedZipSha256 = '7AC62EEBE070369BA7FCA70C477A9420CCB8DD495D92DA8E7F16D58A680F4A04'
$PinnedNoticesSha256 = '0E8124B1E34FE753F88F5595C2F2EB99798165581606A83FFB043B82BD1E0EC2'
$NoticesName = 'THIRD_PARTY_NOTICES.txt'
$BundlePrefix = '/web/chat/'

$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$destination = Join-Path $repo 'resources\web\chat'

function Get-Sha256([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToUpperInvariant()
}

# Every file below $Root, as a path relative to it with forward slashes, sorted ordinally.
function Get-RelativeFiles([string]$Root) {
    $rootFull = (Resolve-Path -LiteralPath $Root).Path.TrimEnd('\') + '\'
    $files = @(Get-ChildItem -LiteralPath $Root -Recurse -File -Force | ForEach-Object {
            $_.FullName.Substring($rootFull.Length).Replace('\', '/')
        })
    [Array]::Sort($files, [StringComparer]::Ordinal)
    return , $files
}

if (-not (Test-Path -LiteralPath $ZipPath -PathType Leaf)) {
    throw "The chat UI bundle zip was not found: $ZipPath"
}
$zip = Get-Item -LiteralPath $ZipPath
if ($zip.Name -cne $PinnedZipName) {
    throw "The chat UI bundle zip is named '$($zip.Name)'; the pinned zip is '$PinnedZipName'."
}
if ($zip.Length -ne $PinnedZipBytes) {
    throw "The chat UI bundle zip is $($zip.Length) bytes; the pinned zip is $PinnedZipBytes."
}
$zipHash = Get-Sha256 $zip.FullName
if ($zipHash -ne $PinnedZipSha256) {
    throw "The chat UI bundle zip's SHA-256 is $zipHash; the pinned zip's is $PinnedZipSha256."
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('sak-chat-ui-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $zip.FullName -DestinationPath $work
    $top = @(Get-ChildItem -LiteralPath $work -Force | ForEach-Object { $_.Name } | Sort-Object)
    if (($top -join ',') -ne "$NoticesName,web") {
        throw "The chat UI bundle zip holds '$($top -join ', ')' at its root, not $NoticesName and web/."
    }
    $noticesHash = Get-Sha256 (Join-Path $work $NoticesName)
    if ($noticesHash -ne $PinnedNoticesSha256) {
        throw "The bundle's $NoticesName has SHA-256 $noticesHash; the pinned one is $PinnedNoticesSha256."
    }
    $source = Join-Path $work 'web'
    $wanted = Get-RelativeFiles $source

    if ($Check -or (Test-Path -LiteralPath $destination)) {
        $present = if (Test-Path -LiteralPath $destination) { Get-RelativeFiles $destination } else { @() }
        $extra = @($present | Where-Object { $wanted -notcontains $_ })
        if ($extra.Count -gt 0) {
            throw "resources/web/chat holds files the bundle does not: $($extra -join ', '). Remove them by name first."
        }
    }
    $differ = @()
    foreach ($relative in $wanted) {
        $from = Join-Path $source $relative
        $to = Join-Path $destination $relative
        $same = (Test-Path -LiteralPath $to -PathType Leaf) -and ((Get-Sha256 $from) -eq (Get-Sha256 $to))
        if ($same) { continue }
        if ($Check) { $differ += $relative; continue }
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
        Copy-Item -LiteralPath $from -Destination $to
        Write-Host "copied $relative"
    }
    if ($differ.Count -gt 0) {
        throw "resources/web/chat differs from the pinned bundle in: $($differ -join ', ')"
    }

    $python = if ($env:SAK_PYTHON) { $env:SAK_PYTHON } else { 'python' }
    & $python -I (Join-Path $repo 'scripts\web_bundle_manifest.py') $destination --prefix $BundlePrefix --check
    if ($LASTEXITCODE -ne 0) {
        throw "scripts/web_bundle_manifest.py --check refused resources/web/chat (exit $LASTEXITCODE)."
    }
    Write-Host "Chat UI bundle: resources/web/chat is the pinned bundle ($($wanted.Count) files)."
}
finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
