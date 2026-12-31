# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# The vendored shared browser-control extension (browser/shared-extension), which the release
# ships as its browser-extension folder: the unpacked build a technician loads by hand when Chrome
# cannot install chrome-control-mcp's Chrome Web Store copy.
#
# Pins:
#   1. the folder is exactly the lock's files (browser/shared-extension.lock.json), byte for byte;
#   2. the manifest's key derives the store item's id, mbkacllnbffbadcajpkkpelifdkfgcbd, so an
#      unpacked load is the extension S.A.K.'s native host allows -- and the lock says the same;
#   3. the manifest's version is the lock's and the one S.A.K. expects (kBrowserExtensionVersion);
#   4. no private key is in the folder (no .pem/.key/.p12/.pfx, no PEM private-key block);
#   5. no update_url (an unpacked fallback must not point Chrome at another update source);
#   6. the vendoring script derives ids the same way, and checkout keeps the exact bytes
#      (.gitattributes marks the folder -text).
#
# Drills (each mutation turns the named check red; restore after):
#   - append a byte to browser/shared-extension/options.js            -> check 1 ("is not the locked build")
#   - put a store-id-mismatched key in the manifest (e.g. the unpacked
#     key of chrome-control-mcp's own manifest)                          -> checks 1 and 2
#   - set kBrowserExtensionVersion to "1.15.0" in
#     include/sak/win32mcp/browser_extension_installer.h               -> check 3
#   - add browser/shared-extension/signing-key.pem                      -> checks 1 and 4
#   - drop the "browser/shared-extension/** -text" line of .gitattributes -> check 6

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$ProjectRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSCommandPath))
$Folder = Join-Path $ProjectRoot 'browser\shared-extension'
$LockPath = Join-Path $ProjectRoot 'browser\shared-extension.lock.json'
$InstallerHeader = Join-Path $ProjectRoot 'include\sak\win32mcp\browser_extension_installer.h'
$VendorScript = Join-Path $ProjectRoot 'browser\vendor-shared-extension.ps1'
$StoreExtensionId = 'mbkacllnbffbadcajpkkpelifdkfgcbd'

$script:Failures = 0
$script:Checks = 0
function Assert-That([bool]$Condition, [string]$Message) {
    $script:Checks++
    if (-not $Condition) {
        $script:Failures++
        Write-Host "FAIL: $Message" -ForegroundColor Red
    }
}

foreach ($required in @($LockPath, $InstallerHeader, $VendorScript, (Join-Path $Folder 'manifest.json'))) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        Write-Error "test_shared_extension cannot run: missing $required"
        exit 1
    }
}

# Chrome's id for a public key, computed here independently of the vendoring script.
function Get-ExtensionIdForKey([string]$PublicKeyBase64) {
    $hash = [Security.Cryptography.SHA256]::HashData([Convert]::FromBase64String($PublicKeyBase64))
    return -join (0..15 | ForEach-Object { [char](97 + ($hash[$_] -shr 4)); [char](97 + ($hash[$_] -band 15)) })
}

$lock = Get-Content -LiteralPath $LockPath -Raw | ConvertFrom-Json
$manifest = Get-Content -LiteralPath (Join-Path $Folder 'manifest.json') -Raw | ConvertFrom-Json

# 1. Exactly the lock's files, byte for byte.
$locked = @($lock.files.PSObject.Properties | ForEach-Object { $_.Name } | Sort-Object -CaseSensitive)
$present = @(Get-ChildItem -LiteralPath $Folder -Recurse -File -Force |
    ForEach-Object { $_.FullName.Substring($Folder.Length + 1).Replace('\', '/') } | Sort-Object -CaseSensitive)
Assert-That ($locked.Count -gt 0) 'the lock names no files'
Assert-That (($locked -join '|') -ceq ($present -join '|')) (
    "the folder's files are not the lock's: folder [$($present -join ', ')], lock [$($locked -join ', ')]")
foreach ($name in $locked) {
    $path = Join-Path $Folder $name
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        Assert-That ($actual -ceq [string]$lock.files.$name) "$name is not the locked build ($actual)"
    }
}

# 2. The manifest key derives the store id, and the lock says so too.
$key = [string]$manifest.key
Assert-That (-not [string]::IsNullOrWhiteSpace($key)) 'the manifest has no key, so an unpacked load would get a random id'
if ($key) {
    Assert-That ((Get-ExtensionIdForKey $key) -ceq $StoreExtensionId) (
        "the manifest key derives $(Get-ExtensionIdForKey $key), not the store id $StoreExtensionId")
}
Assert-That ([string]$lock.extension_id -ceq $StoreExtensionId) "the lock names id $($lock.extension_id)"

# 3. One version: the manifest's, the lock's, and the one S.A.K. expects.
$headerText = Get-Content -LiteralPath $InstallerHeader -Raw
$expected = [regex]::Match($headerText, 'kBrowserExtensionVersion\s*=\s*"([^"]+)"').Groups[1].Value
Assert-That ([string]$manifest.version -ceq [string]$lock.version) (
    "manifest version $($manifest.version) is not the lock's $($lock.version)")
Assert-That ([string]$manifest.version -ceq $expected) (
    "manifest version $($manifest.version) is not kBrowserExtensionVersion $expected")

# 4. No private key.
$keyFiles = @(Get-ChildItem -LiteralPath $Folder -Recurse -File -Force |
    Where-Object { $_.Extension -in '.pem', '.key', '.p12', '.pfx' })
Assert-That ($keyFiles.Count -eq 0) "a private-key file is in the folder: $($keyFiles | ForEach-Object Name)"
foreach ($file in Get-ChildItem -LiteralPath $Folder -Recurse -File -Force) {
    if ($file.Extension -in '.js', '.json', '.html', '.svg', '.txt') {
        $text = [IO.File]::ReadAllText($file.FullName)
        Assert-That (-not $text.Contains('PRIVATE KEY-----')) "$($file.Name) holds a PEM private-key block"
    }
}

# 5. No other update source.
Assert-That (-not $manifest.PSObject.Properties['update_url']) 'the manifest names an update_url'

# 6. The vendoring script derives ids as this test does, and checkout keeps the bytes.
$parseErrors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($VendorScript, [ref]$null, [ref]$parseErrors)
Assert-That ($parseErrors.Count -eq 0) 'browser/vendor-shared-extension.ps1 does not parse'
$definition = @($ast.FindAll({ param($node)
    $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -ceq 'ConvertTo-ExtensionId'
}, $true))
Assert-That ($definition.Count -eq 1) 'the vendoring script has no ConvertTo-ExtensionId'
if ($definition.Count -eq 1 -and $key) {
    . ([scriptblock]::Create($definition[0].Extent.Text))
    Assert-That ((ConvertTo-ExtensionId $key) -ceq (Get-ExtensionIdForKey $key)) 'the vendoring script derives another id'
}
$attributes = Get-Content -LiteralPath (Join-Path $ProjectRoot '.gitattributes') -Raw
Assert-That ($attributes -match '(?m)^browser/shared-extension/\*\* -text\s*$') (
    '.gitattributes does not keep browser/shared-extension byte-exact (-text)')

if ($script:Failures -gt 0) {
    Write-Error ("test_shared_extension: {0} of {1} checks failed." -f $script:Failures, $script:Checks)
    exit 1
}
Write-Host ("test_shared_extension: {0} checks passed." -f $script:Checks)
exit 0
