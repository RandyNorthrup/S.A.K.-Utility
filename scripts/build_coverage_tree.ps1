# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Configure and build the clang-cl source-based coverage tree the coverage ledger measures.

.DESCRIPTION
    MSVC emits no coverage mapping, so line AND branch coverage come from a separate clang-cl
    tree configured with -DENABLE_COVERAGE=ON (CMakeLists.txt refuses that option under MSVC).
    This script is the one recipe for that tree, used by the nightly's coverage job and on a test
    PC alike:

      1. imports the MSVC developer environment (vcvars64) into this process, so clang-cl finds the
         Windows SDK and the STL; LIB entries that name a missing folder are dropped (a Build Tools
         install without ATL lists one, and csc refuses it under /warnaserror+);
      2. configures <BuildDir> with Ninja, clang-cl, RelWithDebInfo and ENABLE_COVERAGE=ON;
      3. builds the executable tests CTest runs under -Label, minus the excluded_tests that
         scripts/coverage_subsystems.json records with a reason (scripts/coverage_ledger.py targets),
         past any failed compile (ninja -k 0), so a red build lists every failing file.

    Then run scripts/run_branch_coverage.ps1 -BuildDir <BuildDir> -TestRegex <the tests regex>
    -SummaryJson ..., and scripts/coverage_ledger.py check.

.EXAMPLE
    scripts/build_coverage_tree.ps1 -BuildDir build-cov -QtPrefix C:/Qt/6.12.0/msvc2022_64 -Jobs 3
#>

[CmdletBinding()]
param(
    [string]$BuildDir = 'build-cov',
    [string]$QtPrefix = 'C:/Qt/6.12.0/msvc2022_64',
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$Triplet = 'x64-windows',
    [string]$PythonExecutable = '',
    [string]$LlvmBin = 'C:\Program Files\LLVM\bin',
    [string]$Label = 'product',
    [int]$Jobs = 0,
    # Test time limits multiply by this (tests/CMakeLists.txt); a test PC shared with other builds needs more.
    [ValidateRange(1, 10)]
    [int]$TestTimeoutScale = 3,
    [switch]$ConfigureOnly
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$RepoRoot = Split-Path -Parent $PSScriptRoot

. (Join-Path $PSScriptRoot 'developer_environment.ps1')

foreach ($tool in @('clang-cl.exe', 'llvm-rc.exe', 'llvm-mt.exe', 'llvm-cov.exe', 'llvm-profdata.exe')) {
    if (-not (Test-Path -LiteralPath (Join-Path $LlvmBin $tool))) { throw "$tool not found in $LlvmBin" }
}
if (-not $VcpkgRoot -or -not (Test-Path -LiteralPath (Join-Path $VcpkgRoot 'scripts\buildsystems\vcpkg.cmake'))) {
    throw "No vcpkg toolchain under VcpkgRoot='$VcpkgRoot'. Pass -VcpkgRoot or set VCPKG_ROOT."
}
if (-not $PythonExecutable) {
    $PythonExecutable = (Get-Command python.exe -CommandType Application -TotalCount 1 -ErrorAction Stop).Source
}
if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }

$null = Import-SakDeveloperEnvironment
$env:PATH = "$LlvmBin;$env:PATH"
if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) { throw 'ninja.exe not found' }

$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $RepoRoot $BuildDir }
$llvm = $LlvmBin.Replace('\', '/')
$configure = @(
    '-S', $RepoRoot, '-B', $build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=RelWithDebInfo',
    "-DCMAKE_C_COMPILER=$llvm/clang-cl.exe", "-DCMAKE_CXX_COMPILER=$llvm/clang-cl.exe",
    "-DCMAKE_RC_COMPILER=$llvm/llvm-rc.exe", "-DCMAKE_MT=$llvm/llvm-mt.exe",
    "-DCMAKE_PREFIX_PATH=$QtPrefix",
    "-DCMAKE_TOOLCHAIN_FILE=$($VcpkgRoot.Replace('\', '/'))/scripts/buildsystems/vcpkg.cmake",
    "-DVCPKG_TARGET_TRIPLET=$Triplet", '-DVCPKG_APPLOCAL_DEPS=OFF',
    '-DENABLE_COVERAGE=ON', '-DENABLE_ASAN=OFF', "-DSAK_TEST_TIMEOUT_SCALE=$TestTimeoutScale",
    "-DSAK_PYTHON_EXECUTABLE=$PythonExecutable"
)
& cmake @configure
$configureExit = $LASTEXITCODE
"CONFIGURE EXIT: $configureExit"
if ($configureExit -ne 0) { exit $configureExit }
if ($ConfigureOnly) { exit 0 }

$targetText = & $PythonExecutable (Join-Path $PSScriptRoot 'coverage_ledger.py') targets `
    --build-dir $build --label $Label
if ($LASTEXITCODE -ne 0 -or -not $targetText) { throw "coverage_ledger.py targets failed ($LASTEXITCODE)" }
$targets = @(([string]$targetText).Trim() -split ';' | Where-Object { $_ })
"Building $($targets.Count) test targets labeled $Label with $Jobs jobs"
# -k 0: keep going past a failed compile, so one run lists every failing source file. Without it
# ninja stops at the first failure: the 0b6286416 nightly reported six errors in one file and
# left the rest of the tree uncompiled. The exit code is still non-zero on any failure.
& ninja -C $build -j $Jobs -k 0 @targets
$buildExit = $LASTEXITCODE
"BUILD EXIT: $buildExit"
exit $buildExit
