# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Stages a clean portable S.A.K. Utility release folder from a build output.

.DESCRIPTION
    This script is the single source of truth for portable package assembly.
    It copies only release runtime files, bundled tools, manifests, and docs,
    then removes machine-local runtime state before archive/signing steps.
#>

param(
    [string]$BuildDir = "build\Release",

    [Parameter(Mandatory = $true)]
    [string]$PackageName,

    [string]$RepoRoot = "",

    # The windeployqt that plans the Qt runtime. Empty means the one this build was configured
    # with: WINDEPLOYQT in the CMakeCache.txt beside the build directory (build/CMakeCache.txt for
    # build/Release). Never a PATH lookup.
    [string]$WindeployqtPath = ""
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "path_reparse_guard.ps1")
. (Join-Path $PSScriptRoot "web_engine_package_files.ps1")

function Resolve-RequiredPath([string]$Path, [string]$Description) {
    if (-not (Test-Path -LiteralPath $Path)) {
        throw "$Description not found: $Path"
    }
    return (Resolve-Path -LiteralPath $Path).Path
}

function Copy-RequiredFile([string]$Source, [string]$DestinationDirectory) {
    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
        throw "Required file missing: $Source"
    }
    New-Item -ItemType Directory -Force -Path $DestinationDirectory | Out-Null
    Copy-Item -LiteralPath $Source -Destination $DestinationDirectory -Force
    Write-Host "  Bundled: $([System.IO.Path]::GetFileName($Source))"
}

function Copy-OptionalFile([string]$Source, [string]$DestinationDirectory) {
    if (Test-Path -LiteralPath $Source -PathType Leaf) {
        New-Item -ItemType Directory -Force -Path $DestinationDirectory | Out-Null
        Copy-Item -LiteralPath $Source -Destination $DestinationDirectory -Force
        Write-Host "  Bundled: $([System.IO.Path]::GetFileName($Source))"
    }
}

function Copy-DirectoryExcludingBuildScratch([string]$SourceDirectory, [string]$DestinationDirectory, [string]$Description) {
    if (-not (Test-Path -LiteralPath $SourceDirectory -PathType Container)) {
        throw "$Description directory missing: $SourceDirectory"
    }

    $sourceRoot = (Resolve-Path -LiteralPath $SourceDirectory).Path.TrimEnd('\', '/')
    New-Item -ItemType Directory -Force -Path $DestinationDirectory | Out-Null
    $destinationRoot = (Resolve-Path -LiteralPath $DestinationDirectory).Path.TrimEnd('\', '/')

    $stack = [System.Collections.Generic.Stack[string]]::new()
    $stack.Push($sourceRoot)

    while ($stack.Count -gt 0) {
        $current = $stack.Pop()
        $relative = $current.Substring($sourceRoot.Length).TrimStart('\', '/')
        $targetDirectory = if ([string]::IsNullOrEmpty($relative)) {
            $destinationRoot
        } else {
            Join-Path $destinationRoot $relative
        }
        New-Item -ItemType Directory -Force -Path $targetDirectory | Out-Null

        Get-ChildItem -LiteralPath $current -File -Force | ForEach-Object {
            if ($_.Attributes.HasFlag([System.IO.FileAttributes]::ReparsePoint)) {
                throw "$Description contains a file reparse point: $($_.FullName)"
            }
            Copy-Item -LiteralPath $_.FullName -Destination $targetDirectory -Force
        }

        Get-ChildItem -LiteralPath $current -Directory -Force | ForEach-Object {
            # A junction or symlink here would copy files from outside the source tree, or
            # loop forever through a cycle. A build output has no legitimate reparse
            # points, so refuse instead of silently skipping (or following) one.
            if ($_.Attributes.HasFlag([System.IO.FileAttributes]::ReparsePoint)) {
                throw "$Description contains a directory reparse point: $($_.FullName)"
            }
            if (-not $_.FullName.StartsWith($sourceRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
                throw "$Description child escaped the source tree: $($_.FullName)"
            }
            if ($_.Name -ne "_build") {
                $stack.Push($_.FullName)
            }
        }
    }

    Write-Host "  Bundled: $Description"
}

# $ExpectedType is required at every call site. A staged path that exists with the wrong
# item type (a directory where the ZIP or checksum file is expected, or the reverse) means
# the layout is not what this script believes it is -- refuse rather than recursively
# deleting whatever happens to be sitting there.
# What the package never carries (deploy_qt_runtime.ps1 says why): Qt Quick's debugging plugins,
# Qt Positioning's plugins and Chromium's developer tools.
function Assert-PackageCarriesNothingNeverShipped([string]$PackageRoot) {
    $neverShipped = @(Get-ChildItem -LiteralPath $PackageRoot -Recurse -Force -ErrorAction Stop | Where-Object {
            ($_.PSIsContainer -and $_.Name -ieq 'qmltooling') -or
            $_.Name -like 'qtposition_*.dll' -or $_.Name -like 'qtwebengine_devtools_resources*.pak'
        })
    if ($neverShipped.Count -gt 0) {
        $names = @($neverShipped | ForEach-Object { $_.FullName.Substring($PackageRoot.Length + 1) })
        throw "Staged package carries files it never ships: $($names -join ', ')"
    }
}

# Chromium's notices (THIRD_PARTY_LICENSES.md, "Qt WebEngine (Chromium)"): Qt's binary packages carry
# none, so third_party/qtwebengine/CHROMIUM_NOTICES.txt, generated from Qt's qtwebengine source
# package for the same release (scripts/generate_chromium_notices.py), ships at the package root in
# every package that carries Qt WebEngine, and in no other: a notice for something the package does
# not ship would be a false claim.
function Test-PackageCarriesQtWebEngine([string]$PackageRoot) {
    $webEngine = @(Get-ChildItem -LiteralPath $PackageRoot -Recurse -File -Force -ErrorAction Stop | Where-Object {
            $_.Name -like 'Qt6WebEngine*.dll' -or $_.Name -ieq 'QtWebEngineProcess.exe'
        })
    return $webEngine.Count -gt 0
}

function Assert-PackageChromiumNotices([string]$PackageRoot, [string]$NoticesSource) {
    $noticesName = [IO.Path]::GetFileName($NoticesSource)
    $staged = Join-Path $PackageRoot $noticesName
    $present = Test-Path -LiteralPath $staged -PathType Leaf
    if (-not (Test-PackageCarriesQtWebEngine $PackageRoot)) {
        if ($present) { throw "Staged package carries $noticesName without Qt WebEngine" }
        return
    }
    if (-not $present) {
        throw "Staged package carries Qt WebEngine without its Chromium notices ($noticesName)"
    }
    $stagedHash = (Get-FileHash -LiteralPath $staged -Algorithm SHA256 -ErrorAction Stop).Hash
    if ($stagedHash -ne (Get-FileHash -LiteralPath $NoticesSource -Algorithm SHA256 -ErrorAction Stop).Hash) {
        throw "Staged $noticesName is not the repository's $NoticesSource"
    }
}

# A package with the web host glue carries Qt WebEngine's whole runtime and Chromium's locale paks for exactly the
# UI languages S.A.K. ships (web_engine_package_files.ps1); one without the glue carries nothing of Qt WebEngine.
function Assert-PackageWebEngineRuntime([string]$PackageRoot) {
    if (-not (Test-Path -LiteralPath (Join-Path $PackageRoot $SakWebHostGlue) -PathType Leaf)) {
        if (Test-PackageCarriesQtWebEngine $PackageRoot) {
            throw "Staged package carries Qt WebEngine without the web host glue ($SakWebHostGlue)"
        }
        return
    }
    $missing = @($WebEnginePackageFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $PackageRoot $_) -PathType Leaf) })
    if ($missing.Count -gt 0) {
        throw "Staged package carries the web host glue without Qt WebEngine's runtime: $($missing -join ', ')"
    }
    $locales = @(Get-ChildItem -LiteralPath (Join-Path $PackageRoot $ChromiumLocaleFolder) -Force -ErrorAction Stop |
        ForEach-Object { $_.Name } | Sort-Object)
    if (($locales -join ',') -cne ((@($ChromiumLocalePaks) | Sort-Object) -join ',')) {
        throw "Staged package carries Chromium locales '$($locales -join ', ')', not S.A.K.'s UI languages '$($ChromiumLocalePaks -join ', ')'"
    }
}

function Remove-PathIfExists([string]$Path, [string]$ExpectedType) {
    if (-not (Assert-StageSafeDeleteTarget $Path $ExpectedType)) {
        return
    }
    Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
}

# Chocolatey reads only the NAME of a shim marker (<program>.exe.ignore), and every marker it ships
# is 0 bytes. One with content (redirects\choco.exe.ignore once held a CRLF) made winget's archive
# scan of the release ZIP report "Archive scan detected malware" (winget-pkgs PR #482924), so every
# *.ignore in the staged package must be empty. Returns how many markers it checked.
function Assert-ShimMarkersEmpty([string]$PackageRoot) {
    $root = $PackageRoot.TrimEnd('\', '/')
    $markers = @(Get-ChildItem -LiteralPath $root -Recurse -File -Force -ErrorAction Stop |
        Where-Object { $_.Extension -ieq '.ignore' })
    $filled = @($markers | Where-Object { $_.Length -ne 0 } | ForEach-Object {
        "$($_.FullName.Substring($root.Length + 1)) ($($_.Length) bytes)" })
    if ($filled.Count -gt 0) {
        throw "Shim marker files must be empty in the staged package: $($filled -join ', ')"
    }
    return $markers.Count
}

# $ErrorActionPreference does not fail this script on a nonzero exit code coming out of a
# child script or the native tools it drives, so a failed runtime bundle or a failed
# dependency verification would otherwise fall through to "Package staged successfully".
function Invoke-RequiredScript([string]$ScriptPath, [hashtable]$ScriptArguments) {
    if (-not (Test-Path -LiteralPath $ScriptPath -PathType Leaf)) {
        throw "Required script missing: $ScriptPath"
    }
    $global:LASTEXITCODE = 0
    & $ScriptPath @ScriptArguments
    if ($LASTEXITCODE -ne 0) {
        throw "$([System.IO.Path]::GetFileName($ScriptPath)) failed with exit code $LASTEXITCODE"
    }
}

$selectedBuildRoot = if ([IO.Path]::IsPathRooted($BuildDir)) {
    $BuildDir
} else {
    Join-Path (Get-Location).ProviderPath $BuildDir
}
[void](Assert-StageDirectDirectoryPath -Path $selectedBuildRoot -Description 'Build directory' -RequireExisting $true)
$buildRoot = Resolve-RequiredPath $BuildDir "Build directory"
if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
    $RepoRoot = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
}
$repoRootPath = Resolve-RequiredPath $RepoRoot "Repository root"

# $PackageName names one folder directly under the build root and is fed to a recursive
# delete below. Anything but a single plain path segment -- a traversal segment, a
# separator, a drive or a root -- could aim that delete outside $buildRoot, so reject it
# here instead of canonicalizing something surprising into place.
if ($PackageName -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') {
    throw "PackageName must be a single plain name (letters, digits, '.', '_', '-'; no separators): $PackageName"
}

$packageRoot = Join-Path $buildRoot $PackageName

Remove-PathIfExists $packageRoot "Container"
[void](Assert-StageDirectDirectoryPath -Path $packageRoot -Description 'Staging root' -RequireExisting $false)
New-Item -ItemType Directory -Force -Path $packageRoot | Out-Null
$packageRoot = (Resolve-Path -LiteralPath $packageRoot).Path
[void](Assert-StageDirectDirectoryPath -Path $packageRoot -Description 'Staging root' -RequireExisting $true)
if (-not $packageRoot.StartsWith($buildRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Staging root escaped the build directory: $packageRoot"
}

Write-Host "Staging portable release: $packageRoot"

Copy-RequiredFile (Join-Path $buildRoot "sak_utility.exe") $packageRoot
Copy-RequiredFile (Join-Path $buildRoot "sak_elevated_helper.exe") $packageRoot
Copy-RequiredFile (Join-Path $buildRoot "sak_apfs_writer_cli.exe") $packageRoot
Copy-RequiredFile (Join-Path $buildRoot "sak_hfs_writer_cli.exe") $packageRoot
# The elevated scripts' native types (security brief 4a), loaded from this verified file.
Copy-RequiredFile (Join-Path $buildRoot "sak_script_types.dll") $packageRoot
# The web host's policy DLL (R5): sak_utility.exe imports it and prepares the web host from it at
# start. Pinned by this build's SHA-256 (cmake/web_host_pin.cmake), signed with the rest.
Copy-RequiredFile (Join-Path $buildRoot "sak_web_host_policy.dll") $packageRoot
# The QtWebEngine glue (sak_web_host.dll), which a build with SAK_WEB_HOST makes and the programs delay-load. It is
# staged before the Qt deployment below, so windeployqt's plan for the staged program reaches it and brings Qt
# WebEngine's runtime (docs/WEB_HOST_PLAN.md, W3). A build without the web host stages a package without it; a
# release refuses that package (create_release_archive.ps1 and verify_authenticode_signatures.ps1 require the glue).
$webHostGlue = Join-Path $buildRoot $SakWebHostGlue
$stagesWebHost = Test-Path -LiteralPath $webHostGlue -PathType Leaf
if ($stagesWebHost) {
    Copy-RequiredFile $webHostGlue $packageRoot
}
Copy-RequiredFile (Join-Path $buildRoot "sak_splash.png") $packageRoot
Copy-OptionalFile (Join-Path $buildRoot "icon.ico") $packageRoot
# The shared browser extension (chrome-control-mcp's, which serves S.A.K. too), unpacked: the folder
# a technician loads by hand when Chrome cannot install the Chrome Web Store copy. The build staged
# it from the vendored, hash-locked copy (cmake/verify_shared_extension.cmake).
Copy-DirectoryExcludingBuildScratch (Join-Path $buildRoot "browser-extension") (Join-Path $packageRoot "browser-extension") "browser-extension/"

# The Qt runtime comes from windeployqt's validated plan for the staged executable, copied from
# the Qt installation (scripts/deploy_qt_runtime.ps1, the one Qt deployment route): exactly the Qt
# DLLs and plugins the plan names, no OS-named shim, no reparse path, every copy hash-checked.
# The build directory's own Qt files are not copied -- they also hold what the test suites add
# (the offscreen platform plugin, Qt6Test.dll).
if ([string]::IsNullOrWhiteSpace($WindeployqtPath)) {
    $cachePath = Join-Path (Split-Path -Parent $buildRoot) "CMakeCache.txt"
    if (-not (Test-Path -LiteralPath $cachePath -PathType Leaf)) {
        throw "No CMakeCache.txt beside the build directory ($cachePath); pass -WindeployqtPath"
    }
    $configured = @(Get-Content -LiteralPath $cachePath -ErrorAction Stop |
        Where-Object { $_ -cmatch '^WINDEPLOYQT:FILEPATH=' })
    if ($configured.Count -ne 1) {
        throw "The configured windeployqt is absent or ambiguous in $cachePath; pass -WindeployqtPath"
    }
    $WindeployqtPath = $configured[0].Substring("WINDEPLOYQT:FILEPATH=".Length).Replace('/', '\')
}
Invoke-RequiredScript (Join-Path $repoRootPath "scripts/deploy_qt_runtime.ps1") @{
    WindeployqtPath = $WindeployqtPath
    ApplicationPath = (Join-Path $packageRoot "sak_utility.exe")
    WithWebEngine = $stagesWebHost
}
$chromiumNotices = Join-Path $repoRootPath "third_party\qtwebengine\CHROMIUM_NOTICES.txt"
if (Test-PackageCarriesQtWebEngine $packageRoot) {
    Copy-RequiredFile $chromiumNotices $packageRoot
}

# The MSVC runtime DLLs some packaged binary imports (dumpbin over every exe, DLL and Qt plugin in
# the package, 2026-11-01). The build directory also holds concrt140.dll and
# msvcp140_codecvt_ids.dll, which nothing imports. The whole-package dependency check at the end
# refuses a package that imports a runtime this list leaves out.
foreach ($runtime in @("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
        "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll")) {
    Copy-RequiredFile (Join-Path $buildRoot $runtime) $packageRoot
}

# zlib, bzip2 and liblzma: the build copies them from its own vcpkg_installed tree (vcpkg.json
# baseline) next to sak_utility.exe, so the package takes exactly the DLLs the app was linked
# and tested against. Each group lists the names vcpkg has used for one library.
foreach ($group in @(@("z.dll", "zlib1.dll"), @("bz2.dll", "libbz2.dll"), @("liblzma.dll", "lzma.dll"))) {
    $present = @($group | Where-Object { Test-Path -LiteralPath (Join-Path $buildRoot $_) -PathType Leaf })
    if ($present.Count -ne 1) {
        throw "Expected exactly one of $($group -join ' / ') in $buildRoot, found $($present.Count)"
    }
    Copy-RequiredFile (Join-Path $buildRoot $present[0]) $packageRoot
}

$toolsSource = Join-Path $buildRoot "tools"
if (-not (Test-Path -LiteralPath $toolsSource -PathType Container)) {
    throw "Bundled tools directory missing from build output: $toolsSource"
}
Copy-DirectoryExcludingBuildScratch $toolsSource (Join-Path $packageRoot "tools") "tools/"

$toolsRoot = Join-Path $packageRoot "tools"

Remove-PathIfExists (Join-Path $toolsRoot "filesystem/_build") "Container"
# A suppressed enumeration error here would read as "no machine-local configs found" and
# ship them; let the failure surface instead.
$toolLocalFiles = @(Get-StageDirectTreeItem -Root $toolsRoot -Description 'Bundled tools' |
    Where-Object { -not $_.PSIsContainer -and $_.Name -like '*.local.json' })
foreach ($localFile in $toolLocalFiles) {
    if (Assert-StageSafeDeleteTarget $localFile.FullName 'Leaf') {
        Remove-Item -LiteralPath $localFile.FullName -Force -ErrorAction Stop
    }
}

$chocoPath = Join-Path $toolsRoot "chocolatey"
if (Test-Path -LiteralPath $chocoPath -PathType Container) {
    foreach ($sub in @("lib-bad", "cache", "temp", "logs")) {
        Remove-PathIfExists (Join-Path $chocoPath $sub) "Container"
    }
    # Files Chocolatey writes into bin\ when it runs from a checkout; the bundle does not ship them.
    foreach ($runtimeFile in @("bin/_processed.txt", "bin/RefreshEnv.cmd")) {
        Remove-PathIfExists (Join-Path $chocoPath $runtimeFile) "Leaf"
    }
    foreach ($sub in @("lib", ".chocolatey", "logs")) {
        New-Item -ItemType Directory -Force -Path (Join-Path $chocoPath $sub) | Out-Null
    }
}

# The assistant's provider policy is compiled into sak_utility.exe (resources/ai.qrc) and is the
# only copy it reads, so no data/ai folder is staged.

Copy-RequiredFile (Join-Path $repoRootPath "README.md") $packageRoot
Copy-RequiredFile (Join-Path $repoRootPath "LICENSE") $packageRoot
Copy-OptionalFile (Join-Path $repoRootPath "CONTRIBUTING.md") $packageRoot
Copy-RequiredFile (Join-Path $repoRootPath "THIRD_PARTY_LICENSES.md") $packageRoot

# Nothing staged above creates a data folder, so a missing parent means there is nothing to clean.
foreach ($relativePath in @("data/ai_sessions", "data/temp", "data/logs", "_logs")) {
    $mutablePath = Join-Path $packageRoot $relativePath
    if (Test-Path -LiteralPath (Split-Path -Parent $mutablePath) -PathType Container) {
        Remove-PathIfExists $mutablePath "Container"
    }
}

$critical = @(
    "sak_utility.exe",
    "sak_elevated_helper.exe",
    "sak_script_types.dll",
    "sak_web_host_policy.dll",
    "browser-extension/manifest.json",
    "sak_splash.png",
    "Qt6Core.dll",
    "Qt6Widgets.dll",
    "platforms/qwindows.dll",
    "tools/filesystem/manifest.json"
)
$missing = $critical | Where-Object { -not (Test-Path -LiteralPath (Join-Path $packageRoot $_) -PathType Leaf) }
if ($missing) {
    throw "Critical files missing from staged package: $($missing -join ', ')"
}
Assert-PackageCarriesNothingNeverShipped $packageRoot
Assert-PackageChromiumNotices $packageRoot $chromiumNotices
Assert-PackageWebEngineRuntime $packageRoot

# Existence is not integrity: a zero-byte or truncated manifest passes a Test-Path check
# and then fails at runtime on the technician's machine. Parse the critical configs here.
foreach ($criticalJson in ($critical | Where-Object { $_.EndsWith(".json") })) {
    $criticalJsonPath = Join-Path $packageRoot $criticalJson
    $criticalJsonText = Get-Content -LiteralPath $criticalJsonPath -Raw -ErrorAction Stop
    if ([string]::IsNullOrWhiteSpace($criticalJsonText)) {
        throw "Critical config is empty in staged package: $criticalJson"
    }
    try {
        $criticalJsonObject = $criticalJsonText | ConvertFrom-Json -ErrorAction Stop
    }
    catch {
        throw "Critical config is not valid JSON in staged package: $criticalJson ($($_.Exception.Message))"
    }
    if ($null -eq $criticalJsonObject) {
        throw "Critical config parsed to nothing in staged package: $criticalJson"
    }
}

$localFiles = Get-ChildItem -LiteralPath $packageRoot -Recurse -Filter "*.local.json" -ErrorAction Stop
if ($localFiles) {
    throw "Local provider/app config leaked into package: $($localFiles[0].FullName)"
}

# No private key ships: the browser extension carries only the store's PUBLIC key in its manifest.
$keyFiles = @(Get-ChildItem -LiteralPath $packageRoot -Recurse -File -Force -ErrorAction Stop |
    Where-Object { $_.Extension -in ".pem", ".p12", ".pfx" })
if ($keyFiles) {
    throw "A private-key file is in the package: $($keyFiles[0].FullName)"
}

[void](Assert-ShimMarkersEmpty $packageRoot)

Invoke-RequiredScript (Join-Path $repoRootPath "scripts/verify_windows_runtime_dependencies.ps1") `
    @{ RootDir = $packageRoot; PrimaryExe = "sak_utility.exe"; RequireNoSystemDlls = $true; WholePackage = $true }

$files = Get-ChildItem -LiteralPath $packageRoot -Recurse -File
$totalSize = ($files | Measure-Object -Property Length -Sum).Sum
Write-Host ""
Write-Host "Package staged successfully:"
Write-Host "  Path:       $packageRoot"
Write-Host "  Files:      $($files.Count)"
Write-Host "  Total size: $([math]::Round($totalSize / 1MB, 1)) MB"
