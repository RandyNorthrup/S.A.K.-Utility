<#
.SYNOPSIS
    Checks a copy of the chat UI bundle's source patch against its pins.

.DESCRIPTION
    The chat UI bundle 0.18.2-sak.3 (scripts/bundle_chat_ui.ps1) was built from the reference
    repo's commit df16115c plus a 35-file source patch that was never committed there (owner:
    built on the workstation, nothing committed or pushed upstream). The patch is kept in the
    owner's local vendor-sources folder, outside every repository, with its build record; S.A.K.
    records only its SHA-256, byte count and file count, pinned below.

    Given -PatchPath, the file must equal the pins: its byte count, its SHA-256 and its number of
    "diff --git" file sections. Without -PatchPath the check is skipped with a message (CI and
    other machines do not hold the private copy), and the exit code is 0.

.PARAMETER PatchPath
    A copy of the source patch. Empty: skip.

.PARAMETER PinnedSha256
    The pins, overridable for the script's own test only.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$PatchPath = '',
    [string]$PinnedSha256 = '4C65EF961F116AE54B2B097717476D9117C9E0647B9B3098187F92DFB3F004DC',
    [long]$PinnedBytes = 56346,
    [int]$PinnedFiles = 35
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (-not $PatchPath) {
    Write-Host ("Vendor source patch check skipped: no -PatchPath given (the patch is kept in the " +
        "owner's local vendor-sources folder).")
    exit 0
}
if (-not (Test-Path -LiteralPath $PatchPath -PathType Leaf)) {
    Write-Host "Vendor source patch check FAILED: no file at $PatchPath."
    exit 1
}

$problems = New-Object System.Collections.Generic.List[string]
$item = Get-Item -LiteralPath $PatchPath
if ($item.Length -ne $PinnedBytes) {
    $problems.Add("it is $($item.Length) bytes; the pinned patch is $PinnedBytes")
}
$hash = (Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash.ToUpperInvariant()
if ($hash -cne $PinnedSha256.ToUpperInvariant()) {
    $problems.Add("its SHA-256 is $hash; the pinned patch's is $($PinnedSha256.ToUpperInvariant())")
}
$text = [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes($item.FullName))
$sections = [regex]::Matches($text, '(?m)^diff --git ').Count
if ($sections -ne $PinnedFiles) {
    $problems.Add("it changes $sections file(s); the pinned patch changes $PinnedFiles")
}

if ($problems.Count -gt 0) {
    Write-Host "Vendor source patch check FAILED for $($item.Name):"
    $problems | ForEach-Object { Write-Host "  $_" }
    exit 1
}
Write-Host "Vendor source patch check passed: $($item.Name), $PinnedBytes bytes, $PinnedFiles files."
exit 0
