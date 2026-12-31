# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Vendor the shared browser-control extension: chrome-control-mcp's browser/extension, which
# serves both chrome-control-mcp and S.A.K. Utility, into browser/shared-extension, with the lock
# file browser/shared-extension.lock.json that the build and the tests check it against.
#
# The one change from the source: the manifest's "key" becomes chrome-control-mcp's Chrome Web
# Store public key (its browser/store-public-key.txt), so an unpacked load of this folder gets the
# store item's id, mbkacllnbffbadcajpkkpelifdkfgcbd -- the id S.A.K.'s native host allows and its
# installer force-installs. Only the key's value is replaced; every other byte is the source's.
# The key is the PUBLIC half; no private key is read or written.
#
# Deterministic: the bytes come from the named commit's blobs (git cat-file), never from a working
# tree whose line endings a checkout may have rewritten, and the lock is written in ordinal order.
# The checkout must be clean and at exactly -Commit; anything else is refused.
#
# Usage:
#   pwsh -File browser/vendor-shared-extension.ps1 -Source <chrome-control-mcp checkout> -Commit <sha>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$Commit
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$StoreExtensionId = 'mbkacllnbffbadcajpkkpelifdkfgcbd'
$SourceRepo = 'https://github.com/RandyNorthrup/chrome-control-mcp'
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$Target = Join-Path $ScriptDir 'shared-extension'
$LockPath = Join-Path $ScriptDir 'shared-extension.lock.json'

function Invoke-Git([string[]]$Arguments) {
    $output = & git -C $Source @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "git $($Arguments -join ' ') failed in $Source (exit $LASTEXITCODE)"
    }
    return $output
}

# A blob's exact bytes. PowerShell would decode a native command's stdout as text, so the bytes are
# read from the process stream.
function Get-BlobBytes([string]$Revision, [string]$Path) {
    $info = [Diagnostics.ProcessStartInfo]::new('git')
    foreach ($argument in @('-C', $Source, 'cat-file', 'blob', "${Revision}:$Path")) {
        $info.ArgumentList.Add($argument)
    }
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.UseShellExecute = $false
    $process = [Diagnostics.Process]::Start($info)
    $buffer = [IO.MemoryStream]::new()
    $process.StandardOutput.BaseStream.CopyTo($buffer)
    $errorText = $process.StandardError.ReadToEnd()
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) {
        throw "git cat-file blob ${Revision}:$Path failed: $errorText"
    }
    return , $buffer.ToArray()
}

# Chrome's id for a public key: SHA-256 of its DER SubjectPublicKeyInfo, the first 16 bytes, one
# letter per nibble over 'a'..'p'.
function ConvertTo-ExtensionId([string]$PublicKeyBase64) {
    $der = [Convert]::FromBase64String($PublicKeyBase64)
    $hash = [Security.Cryptography.SHA256]::HashData($der)
    $id = [Text.StringBuilder]::new()
    for ($i = 0; $i -lt 16; $i++) {
        [void]$id.Append([char]([int][char]'a' + ($hash[$i] -shr 4)))
        [void]$id.Append([char]([int][char]'a' + ($hash[$i] -band 15)))
    }
    return $id.ToString()
}

function Get-Sha256Hex([byte[]]$Bytes) {
    return ([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes))).ToLowerInvariant()
}

$status = Invoke-Git @('status', '--porcelain')
if ($status) {
    throw "The chrome-control-mcp checkout has uncommitted changes; vendor from a clean tree: $Source"
}
$head = [string](Invoke-Git @('rev-parse', 'HEAD'))
$wanted = [string](Invoke-Git @('rev-parse', '--verify', "$Commit^{commit}"))
if ($head.Trim() -ne $wanted.Trim()) {
    throw "The checkout is at $($head.Trim()), not the requested commit $($wanted.Trim())."
}
$commitSha = $wanted.Trim()
$branch = ([string](Invoke-Git @('rev-parse', '--abbrev-ref', 'HEAD'))).Trim()

$storeKey = [Text.Encoding]::ASCII.GetString((Get-BlobBytes $commitSha 'browser/store-public-key.txt')).Trim()
if ((ConvertTo-ExtensionId $storeKey) -ne $StoreExtensionId) {
    throw "browser/store-public-key.txt does not derive the store id $StoreExtensionId."
}

$paths = @(Invoke-Git @('ls-tree', '-r', '--name-only', $commitSha, '--', 'browser/extension/')) |
    Sort-Object -CaseSensitive
if ($paths.Count -lt 1) {
    throw "No files under browser/extension at $commitSha."
}
$files = [Collections.Generic.SortedDictionary[string, byte[]]]::new([StringComparer]::Ordinal)
foreach ($path in $paths) {
    $name = $path.Substring('browser/extension/'.Length)
    if ($name -match '\.(pem|key|p12|pfx)$') {
        throw "Refusing to vendor what looks like a private key: $path"
    }
    $files[$name] = Get-BlobBytes $commitSha $path
}

# The manifest: only the key's value changes.
$manifestText = [Text.UTF8Encoding]::new($false).GetString($files['manifest.json'])
$keyPattern = '("key"\s*:\s*")([A-Za-z0-9+/=]+)(")'
$found = [regex]::Matches($manifestText, $keyPattern)
if ($found.Count -ne 1) {
    throw "Expected exactly one ""key"" in browser/extension/manifest.json, found $($found.Count)."
}
$manifestText = [regex]::Replace($manifestText, $keyPattern, { param($m) $m.Groups[1].Value + $storeKey + $m.Groups[3].Value })
$files['manifest.json'] = [Text.UTF8Encoding]::new($false).GetBytes($manifestText)
$manifest = $manifestText | ConvertFrom-Json
if ($manifest.PSObject.Properties['update_url']) {
    throw 'The manifest names an update_url; an unpacked fallback must not.'
}

if (Test-Path -LiteralPath $Target) {
    Remove-Item -LiteralPath $Target -Recurse -Force
}
foreach ($pair in $files.GetEnumerator()) {
    $destination = Join-Path $Target $pair.Key
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
    [IO.File]::WriteAllBytes($destination, $pair.Value)
}

$lines = [Collections.Generic.List[string]]::new()
$lines.Add('{')
$lines.Add("  ""source_repo"": ""$SourceRepo"",")
$lines.Add("  ""source_branch"": ""$branch"",")
$lines.Add("  ""source_commit"": ""$commitSha"",")
$lines.Add("  ""version"": ""$($manifest.version)"",")
$lines.Add("  ""extension_id"": ""$StoreExtensionId"",")
$lines.Add('  "files": {')
$index = 0
foreach ($pair in $files.GetEnumerator()) {
    $index++
    $comma = if ($index -lt $files.Count) { ',' } else { '' }
    $lines.Add("    ""$($pair.Key)"": ""$(Get-Sha256Hex $pair.Value)""$comma")
}
$lines.Add('  }')
$lines.Add('}')
[IO.File]::WriteAllText($LockPath, (($lines -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))

"Vendored $($files.Count) files from $commitSha ($branch) into $Target"
"Version $($manifest.version), id $StoreExtensionId"
