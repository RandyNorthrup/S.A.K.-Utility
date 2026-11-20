# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Regression test for cmake/SakVcpkgVisualStudio.cmake.

.DESCRIPTION
    vcpkg chose its own Visual Studio, the newest on the PC, and built this tree's libraries with a
    toolset the build did not use (Build Tools 2026 beside Visual Studio 2022, 2026-11-28). The
    module gives vcpkg the build's instance before project() and fails the configure afterwards
    when vcpkg's compiler is in another one. Both functions run here for real, in CMake's script
    mode, on inputs this test makes: generator names, instance folders, a developer environment, a
    stand-in vswhere, and vcpkg install logs. No Visual Studio and no vcpkg is needed.
#>

[CmdletBinding()]
param(
    # The cmake to run the module with; the registered test passes the one that configured the tree.
    [string]$CMake = 'cmake'
)

$ErrorActionPreference = 'Stop'
$module = (Join-Path $PSScriptRoot '..\cmake\SakVcpkgVisualStudio.cmake') -replace '\\', '/'

$Script:Checks = 0
function Assert-Equal([string]$Actual, [string]$Expected, [string]$Name) {
    if ($Actual -cne $Expected) { throw "FAIL ${Name}: expected '$Expected', got '$Actual'" }
    $Script:Checks++
}
function Assert-Contains([string]$Text, [string]$Expected, [string]$Name) {
    # CMake wraps an error's text, inside a path with spaces too: compare with the wrapping undone.
    if (-not (($Text -replace '\s+', ' ').Contains(($Expected -replace '\s+', ' ')))) {
        throw "FAIL ${Name}: '$Expected' is not in: $Text"
    }
    $Script:Checks++
}

$base = Join-Path ([IO.Path]::GetTempPath()) ('sak-vcpkg-visual-studio-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $base -ErrorAction Stop | Out-Null
$failure = $null
$savedPin = $env:VCPKG_VISUAL_STUDIO_PATH
$savedInstall = $env:VSINSTALLDIR
try {
    # One driver, in script mode: the variables a configure would have come in as -D.
    $driver = Join-Path $base 'driver.cmake'
    [IO.File]::WriteAllText($driver, @"
include("$module")
if(CASE STREQUAL "pin")
    if(DEFINED STANDIN)
        sak_pin_vcpkg_visual_studio("`${STANDIN}")
    else()
        sak_pin_vcpkg_visual_studio()
    endif()
    message(STATUS "PIN=[`$ENV{VCPKG_VISUAL_STUDIO_PATH}]")
else()
    set(CMAKE_BINARY_DIR "`${TREE}")
    sak_check_vcpkg_visual_studio()
    message(STATUS "CHECKED")
endif()
"@)

    function Invoke-Module([string[]]$Definitions, [hashtable]$Environment = @{}) {
        $env:VCPKG_VISUAL_STUDIO_PATH = $null
        $env:VSINSTALLDIR = $null
        foreach ($name in $Environment.Keys) { [Environment]::SetEnvironmentVariable($name, $Environment[$name]) }
        $arguments = @($Definitions | ForEach-Object { "-D$_" }) + @('-P', $driver)
        $ErrorActionPreference = 'Continue'
        $text = (& $CMake @arguments 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $code = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        return [pscustomobject]@{ Code = $code; Text = $text }
    }
    function Get-Pin([object]$Run) {
        if ($Run.Text -match 'PIN=\[([^\]]*)\]') { return $Matches[1] }
        return "no PIN line: $($Run.Text)"
    }

    $community = 'C:/Program Files/Microsoft Visual Studio/2022/Community'
    $communityNative = 'C:\Program Files\Microsoft Visual Studio\2022\Community'
    $newer = 'C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools'
    $vs17 = 'CMAKE_GENERATOR=Visual Studio 17 2022'

    # -- Before project(): which instance vcpkg is given -------------------------------------------
    $run = Invoke-Module @('CASE=pin', $vs17, "CMAKE_GENERATOR_INSTANCE=$community")
    Assert-Equal (Get-Pin $run) $communityNative "the generator's instance is given to vcpkg"
    Assert-Contains $run.Text "(the generator's instance)" 'and the configure says why'
    $run = Invoke-Module @('CASE=pin', $vs17, "CMAKE_GENERATOR_INSTANCE=$community,version=17.14.36915.13")
    Assert-Equal (Get-Pin $run) $communityNative 'an instance given with its version is the folder alone'

    # A first configure has no instance yet: the generator's own version is asked for, never just the newest.
    $standIn = Join-Path $base 'vswhere.cmd'
    $asked = Join-Path $base 'asked.txt'
    [IO.File]::WriteAllText($standIn, "@echo off`r`necho %*> `"$asked`"`r`necho $communityNative`r`nexit /b 0`r`n")
    $run = Invoke-Module @('CASE=pin', $vs17, "STANDIN=$($standIn -replace '\\', '/')")
    Assert-Equal (Get-Pin $run) $communityNative 'a first configure asks vswhere for the instance the generator takes'
    $question = (Get-Content -LiteralPath $asked -Raw).Trim()
    Assert-Contains ($question -replace '"', '') '-latest -products * -version [17.0,18.0) ' "vswhere is asked for the generator's version only"
    Assert-Contains $question '-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64' 'with the x64 C++ toolset'
    Remove-Item -LiteralPath $asked
    $run = Invoke-Module @('CASE=pin', 'CMAKE_GENERATOR=Visual Studio 18 2026', "STANDIN=$($standIn -replace '\\', '/')")
    Assert-Contains ((Get-Content -LiteralPath $asked -Raw) -replace '"', '') '-version [18.0,19.0) ' 'the range follows the generator'
    [IO.File]::WriteAllText($standIn, "@echo off`r`nexit /b 1`r`n")
    $run = Invoke-Module @('CASE=pin', $vs17, "STANDIN=$($standIn -replace '\\', '/')")
    Assert-Equal (Get-Pin $run) '' 'a vswhere that fails gives vcpkg nothing'
    Assert-Contains $run.Text 'left to vcpkg' 'and the configure says so'

    # Ninja and the like compile with the developer environment the configure runs in.
    $run = Invoke-Module @('CASE=pin', 'CMAKE_GENERATOR=Ninja') @{ VSINSTALLDIR = "$communityNative\" }
    Assert-Equal (Get-Pin $run) $communityNative 'under Ninja the developer environment names the instance'
    $run = Invoke-Module @('CASE=pin', 'CMAKE_GENERATOR=Ninja')
    Assert-Equal (Get-Pin $run) '' 'with no developer environment nothing is given'

    # What the caller set is never replaced.
    $run = Invoke-Module @('CASE=pin', $vs17, "CMAKE_GENERATOR_INSTANCE=$community") @{ VCPKG_VISUAL_STUDIO_PATH = 'X:\chosen\by\the\caller' }
    Assert-Equal (Get-Pin $run) 'X:\chosen\by\the\caller' "the caller's VCPKG_VISUAL_STUDIO_PATH is kept"
    Assert-Contains $run.Text 'as the caller set it' 'and the configure says so'

    # -- After project(): vcpkg's compiler against the build's ---------------------------------------
    $cl = 'VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/cl.exe'
    function New-Tree([string]$Name, [string[]]$LogLines = @(), [switch]$NoLog) {
        $tree = Join-Path $base $Name
        New-Item -ItemType Directory -Path $tree | Out-Null
        if (-not $NoLog) { [IO.File]::WriteAllLines((Join-Path $tree 'vcpkg-manifest-install.log'), $LogLines) }
        return ($tree -replace '\\', '/')
    }
    $same = New-Tree 'same' @('Detecting compiler hash for triplet x64-windows...', "Compiler found: $community/$cl", 'Restored 9 package(s)')
    $other = New-Tree 'other' @('Detecting compiler hash for triplet x64-windows...',
        "Compiler found: $newer/VC/Tools/MSVC/14.52.37025/bin/Hostx64/x64/cl.exe")
    $mixed = New-Tree 'mixed' @("Compiler found: $newer/VC/Tools/MSVC/14.52.37025/bin/Hostx64/x64/cl.exe", "Compiler found: $community/$cl")
    $silent = New-Tree 'silent' @('All requested installations completed successfully')
    # An install with nothing to do, as vcpkg writes it: the compiler is named there too.
    $nothingToDo = @('Detecting compiler hash for triplet x64-windows...', 'COMPILER', 'The following packages are already installed:',
        '    zlib:x64-windows@1.3.2#2', 'All requested installations completed successfully in: 174 us')
    $idleSame = New-Tree 'idle-same' @($nothingToDo | ForEach-Object { $_ -replace '^COMPILER$', "Compiler found: $community/$cl" })
    $idleOther = New-Tree 'idle-other' @($nothingToDo | ForEach-Object {
            $_ -replace '^COMPILER$', "Compiler found: $newer/VC/Tools/MSVC/14.52.37025/bin/Hostx64/x64/cl.exe" })
    $noLog = New-Tree 'no-log' -NoLog
    $build = "CMAKE_CXX_COMPILER=$community/$cl"

    $run = Invoke-Module @('CASE=check', "TREE=$same", $build)
    Assert-Equal "$($run.Code)" '0' "vcpkg's compiler in the build's instance passes"
    Assert-Contains $run.Text "(the build's Visual Studio)" 'and the configure names it'
    $run = Invoke-Module @('CASE=check', "TREE=$same", "CMAKE_CXX_COMPILER=c:\program files\microsoft visual studio\2022\community\$($cl -replace '/', '\')")
    Assert-Equal "$($run.Code)" '0' 'whatever the case and the slashes of the two paths'

    $run = Invoke-Module @('CASE=check', "TREE=$other", $build)
    Assert-Equal "$($run.Code -ne 0)" 'True' "vcpkg's compiler in another instance fails the configure"
    Assert-Contains $run.Text "vcpkg built this tree's libraries with $newer/VC/Tools/MSVC/14.52.37025/bin/Hostx64/x64/cl.exe" 'naming its compiler'
    Assert-Contains $run.Text "the Visual Studio at $community" "and the build's instance"
    $run = Invoke-Module @('CASE=check', "TREE=$mixed", $build)
    Assert-Equal "$($run.Code -ne 0)" 'True' 'one triplet built in another instance fails it too'
    # Libraries already installed, by an earlier configure or with the install switched off since.
    $run = Invoke-Module @('CASE=check', "TREE=$idleSame", $build)
    Assert-Equal "$($run.Code)" '0' "an install with nothing to do, in the build's instance, passes"
    $run = Invoke-Module @('CASE=check', "TREE=$idleOther", $build)
    Assert-Equal "$($run.Code -ne 0)" 'True' 'libraries already installed by another instance fail the configure'

    # clang-cl is in no Visual Studio: the developer environment it compiles in is the build's.
    $clang = 'CMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang-cl.exe'
    $run = Invoke-Module @('CASE=check', "TREE=$same", $clang) @{ VSINSTALLDIR = "$communityNative\" }
    Assert-Equal "$($run.Code)" '0' 'a clang-cl build is compared through its developer environment'
    $run = Invoke-Module @('CASE=check', "TREE=$other", $clang) @{ VSINSTALLDIR = "$communityNative\" }
    Assert-Equal "$($run.Code -ne 0)" 'True' 'and fails the same way'

    # Nothing to compare is not a failure, and says so when vcpkg ran.
    $run = Invoke-Module @('CASE=check', "TREE=$noLog", $build)
    Assert-Equal "$($run.Code)" '0' 'a tree with no vcpkg install passes'
    $run = Invoke-Module @('CASE=check', "TREE=$silent", $build)
    Assert-Equal "$($run.Code)" '0' 'a log that names no compiler passes'
    Assert-Contains $run.Text 'so not compared' 'and the configure says it could not compare'
    $run = Invoke-Module @('CASE=check', "TREE=$other", $clang)
    Assert-Equal "$($run.Code)" '0' 'a build that names no Visual Studio has nothing to compare'

    # The configure calls both, the first before project() and the second straight after it.
    $lists = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\CMakeLists.txt') -Raw
    $pinAt = $lists.IndexOf('sak_pin_vcpkg_visual_studio()')
    $projectAt = $lists.IndexOf('project(SAK_Utility')
    $checkAt = $lists.IndexOf('sak_check_vcpkg_visual_studio()')
    Assert-Equal "$($pinAt -ge 0 -and $pinAt -lt $projectAt)" 'True' 'CMakeLists.txt gives vcpkg the instance before project()'
    Assert-Equal "$($checkAt -gt $projectAt)" 'True' 'and checks after it'
} catch {
    $failure = $_.Exception.Message
} finally {
    $env:VCPKG_VISUAL_STUDIO_PATH = $savedPin
    $env:VSINSTALLDIR = $savedInstall
    Remove-Item -LiteralPath $base -Recurse -Force
}

# One plain line names the check that failed.
if ($null -ne $failure) {
    Write-Host $failure
    exit 1
}
Write-Host "vcpkg's Visual Studio: $Script:Checks checks held."
