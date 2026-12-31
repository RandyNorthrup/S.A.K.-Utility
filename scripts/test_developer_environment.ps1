# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Regression test for the Visual Studio choice in scripts/developer_environment.ps1.

.DESCRIPTION
    A PC with Build Tools 2026 (no AddressSanitizer component) beside Visual Studio 2022 gave every
    script that took "vswhere -latest" the wrong toolset, and the clang-tidy ratchet could not
    configure (2026-11-28). The cases here are that PC, with no Visual Studio needed to run them:
    the instances are given to the pure selection, the caches are files this test writes, and one
    pass goes through a stand-in vswhere that answers as that PC's does. They hold the order (the
    build's own instance, then the newest with AddressSanitizer when the build wants it, then the
    newest), the refusals, and that no other script asks vswhere for itself. Registered for both
    PowerShell 7 and Windows PowerShell 5.1: the ratchet runs these scripts under 5.1, which
    reads a JSON array differently.
#>

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'developer_environment.ps1')

$Script:Checks = 0
function Assert-Equal([string]$Actual, [string]$Expected, [string]$Name) {
    if ($Actual -cne $Expected) { throw "FAIL ${Name}: expected '$Expected', got '$Actual'" }
    $Script:Checks++
}

function Assert-Refused([scriptblock]$Body, [string]$Expected, [string]$Name) {
    $message = $null
    try { $null = & $Body } catch { $message = $_.Exception.Message }
    if ($null -eq $message -or -not $message.Contains($Expected)) {
        throw "FAIL ${Name}: not refused with '$Expected': $message"
    }
    $Script:Checks++
}

$buildTools2026 = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools'
$community2022 = 'C:\Program Files\Microsoft Visual Studio\2022\Community'
$buildTools2019 = 'C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools'
$instances = @(
    [pscustomobject]@{ Path = $buildTools2019; Version = '16.11.36631.11'; HasAsan = $true }
    [pscustomobject]@{ Path = $buildTools2026; Version = '18.12.12412.261'; HasAsan = $false }
    [pscustomobject]@{ Path = $community2022; Version = '17.14.36915.13'; HasAsan = $true }
)

$base = Join-Path ([IO.Path]::GetTempPath()) ('sak-developer-environment-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $base -ErrorAction Stop | Out-Null
$failure = $null
try {
    function New-Cache([string]$Name, [string[]]$Lines) {
        $path = Join-Path $base $Name
        [IO.File]::WriteAllLines($path, $Lines)
        return $path
    }
    # As CMake writes them: forward slashes, and an empty CMAKE_GENERATOR_INSTANCE under Ninja.
    $vsCache = New-Cache 'vs.txt' @(
        'ENABLE_ASAN:BOOL=ON'
        'CMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022'
        'CMAKE_GENERATOR_INSTANCE:INTERNAL=C:/Program Files/Microsoft Visual Studio/2022/Community'
        'CMAKE_LINKER:FILEPATH=C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/link.exe')
    $ninjaCache = New-Cache 'ninja.txt' @(
        'ENABLE_ASAN:BOOL=ON'
        'CMAKE_GENERATOR:INTERNAL=Ninja'
        'CMAKE_GENERATOR_INSTANCE:INTERNAL='
        'CMAKE_LINKER:FILEPATH=C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/link.exe')
    $compilerCache = New-Cache 'compiler.txt' @(
        'CMAKE_GENERATOR_INSTANCE:INTERNAL='
        'CMAKE_CXX_COMPILER:STRING=C:/Program Files (x86)/Microsoft Visual Studio/2019/BuildTools/VC/Tools/MSVC/14.29.30133/bin/Hostx64/x64/cl.exe')
    $clangAsanCache = New-Cache 'clang-asan.txt' @(
        'ENABLE_ASAN:BOOL=ON'
        'CMAKE_CXX_COMPILER:FILEPATH=C:/Program Files/LLVM/bin/clang-cl.exe'
        'CMAKE_LINKER:FILEPATH=C:/Program Files/LLVM/bin/lld-link.exe')
    $clangPlainCache = New-Cache 'clang-plain.txt' @(
        'ENABLE_ASAN:BOOL=OFF'
        'CMAKE_CXX_COMPILER:FILEPATH=C:/Program Files/LLVM/bin/clang-cl.exe')
    $goneCache = New-Cache 'gone.txt' @(
        'CMAKE_GENERATOR_INSTANCE:INTERNAL=C:/Program Files/Microsoft Visual Studio/2022/Enterprise')

    # -- What a cache says its build was configured with -----------------------------------------
    Assert-Equal (Get-SakBuildVisualStudioInstance -CachePath $vsCache) `
        'C:/Program Files/Microsoft Visual Studio/2022/Community' 'the generator instance is read'
    Assert-Equal (Get-SakBuildVisualStudioInstance -CachePath $ninjaCache) `
        'C:/Program Files/Microsoft Visual Studio/2022/Community' 'a Ninja tree is read from its linker'
    Assert-Equal (Get-SakBuildVisualStudioInstance -CachePath $compilerCache) `
        'C:/Program Files (x86)/Microsoft Visual Studio/2019/BuildTools' 'or from its compiler'
    Assert-Equal (Get-SakBuildVisualStudioInstance -CachePath $clangAsanCache) '' `
        'a tree built with a compiler from outside Visual Studio names none'

    # -- The pure selection --------------------------------------------------------------------
    $pick = {
        param([string]$BuildInstance = '', [bool]$WantAsan = $false, [object[]]$From = $instances)
        Select-SakVisualStudioInstance -Instances $From -BuildInstance $BuildInstance `
            -BuildCache 'build\CMakeCache.txt' -WantAsan $WantAsan
    }
    $byCache = & $pick 'C:/Program Files/Microsoft Visual Studio/2022/Community'
    Assert-Equal $byCache.Root $community2022 "the build's own instance wins over a newer one"
    Assert-Equal $byCache.Reason 'the build in build\CMakeCache.txt was configured with it' 'and says so'
    Assert-Equal (& $pick 'c:\program files\microsoft visual studio\2022\community\').Root $community2022 `
        'whatever its case, slashes or trailing separator'
    Assert-Equal (& $pick $buildTools2019 $true).Root $buildTools2019 `
        "the build's instance wins over a newer one with AddressSanitizer too"
    $byAsan = & $pick '' $true
    Assert-Equal $byAsan.Root $community2022 'with no build to match, a build that wants AddressSanitizer gets the newest that has it'
    Assert-Equal $byAsan.Reason 'the newest with the x64 C++ toolset and AddressSanitizer, which the build wants' 'and says so'
    $byNewest = & $pick
    Assert-Equal $byNewest.Root $buildTools2026 'otherwise the newest with the C++ toolset, as before'
    Assert-Equal $byNewest.Reason 'the newest with the x64 C++ toolset' 'and says so'
    # Newest by number: as text, 18.2 sorts above 18.12 and 9.0 above 17.14.
    $numbered = @(
        [pscustomobject]@{ Path = 'C:\vs\a'; Version = '18.2.1.0'; HasAsan = $true }
        [pscustomobject]@{ Path = 'C:\vs\b'; Version = '18.12.0.0'; HasAsan = $true }
        [pscustomobject]@{ Path = 'C:\vs\c'; Version = '9.0.0.0'; HasAsan = $true }
    )
    Assert-Equal (& $pick '' $false $numbered).Root 'C:\vs\b' 'versions compare as numbers'
    Assert-Equal (& $pick '' $true $numbered).Root 'C:\vs\b' 'with AddressSanitizer too'

    Assert-Refused { & $pick 'C:/Program Files/Microsoft Visual Studio/2022/Enterprise' } `
        'is not an installed Visual Studio with the x64 C++ toolset' 'a cache naming an instance that is gone'
    Assert-Refused { & $pick '' $true @($instances[1]) } `
        'no installed Visual Studio has both the x64 C++ toolset and the C++ AddressSanitizer component' `
        'AddressSanitizer wanted and nowhere installed'
    Assert-Refused { & $pick '' $false @() } 'No installed Visual Studio has the x64 C++ toolset' 'no instance at all'

    # -- Through a stand-in vswhere, as the workstation's answers ------------------------------------
    $all = '[{"installationPath":"C:\\Program Files (x86)\\Microsoft Visual Studio\\18\\BuildTools","installationVersion":"18.12.12412.261"},' +
        '{"installationPath":"C:\\Program Files\\Microsoft Visual Studio\\2022\\Community","installationVersion":"17.14.36915.13"},' +
        '{"installationPath":"C:\\Program Files (x86)\\Microsoft Visual Studio\\2019\\BuildTools","installationVersion":"16.11.36631.11"}]'
    $asan = '[{"installationPath":"C:\\Program Files\\Microsoft Visual Studio\\2022\\Community","installationVersion":"17.14.36915.13"},' +
        '{"installationPath":"C:\\Program Files (x86)\\Microsoft Visual Studio\\2019\\BuildTools","installationVersion":"16.11.36631.11"}]'
    [IO.File]::WriteAllText((Join-Path $base 'all.json'), $all)
    [IO.File]::WriteAllText((Join-Path $base 'asan.json'), $asan)
    $standIn = Join-Path $base 'vswhere.cmd'
    [IO.File]::WriteAllText($standIn, "@echo off`r`necho %* | findstr /C:`"VC.ASAN`" >nul`r`n" +
        "if errorlevel 1 (type `"%~dp0all.json`") else (type `"%~dp0asan.json`")`r`nexit /b 0`r`n")

    $listed = @(Get-SakVisualStudioInstances -VsWherePath $standIn)
    Assert-Equal "$($listed.Count)" '3' 'every instance with the C++ toolset is listed'
    Assert-Equal ((@($listed | Where-Object { $_.HasAsan } | ForEach-Object { $_.Path }) | Sort-Object) -join '|') `
        "$buildTools2019|$community2022" 'and which of them have AddressSanitizer'
    $resolve = { param([string]$Cache = '', [bool]$WantAsan = $false)
        Resolve-SakVisualStudioRoot -CachePath $Cache -WantAsan $WantAsan -VsWherePath $standIn 6>$null }
    Assert-Equal (& $resolve $vsCache) $community2022 'the Visual Studio build names its instance'
    Assert-Equal (& $resolve $ninjaCache) $community2022 'the analysis tree names the same one through its linker'
    Assert-Equal (& $resolve $compilerCache) $buildTools2019 'a tree named only by its compiler'
    Assert-Equal (& $resolve $clangAsanCache) $community2022 `
        'a cache naming no instance, with ENABLE_ASAN on: the newest with AddressSanitizer'
    Assert-Equal (& $resolve $clangPlainCache $true) $buildTools2026 `
        "a cache's ENABLE_ASAN off wins over what the caller expects: the newest"
    Assert-Equal (& $resolve (Join-Path $base 'no-such-cache.txt') $true) $community2022 `
        'no cache yet, the caller wants AddressSanitizer'
    Assert-Equal (& $resolve) $buildTools2026 'no cache, nothing wanted: the newest, as before'
    Assert-Refused { & $resolve $goneCache } 'is not an installed Visual Studio with the x64 C++ toolset' `
        'a build configured with an instance since removed'
    Assert-Refused { Get-SakVisualStudioInstances -VsWherePath (Join-Path $base 'absent.exe') } `
        'vswhere.exe not found' 'no vswhere'
    $said = @(Resolve-SakVisualStudioRoot -CachePath $vsCache -VsWherePath $standIn 6>&1 |
        Where-Object { $_ -isnot [string] } | ForEach-Object { "$_" })
    Assert-Equal ($said -join '|') `
        "Visual Studio: $community2022 (17.14.36915.13): the build in $vsCache was configured with it" `
        'the choice and its reason are printed'

    # -- One place asks vswhere --------------------------------------------------------------------
    # A script that asks for itself takes whatever its own query returns, as three did.
    $askers = @(Get-ChildItem -LiteralPath $PSScriptRoot -Filter *.ps1 -File |
        Where-Object { $_.Name -notin 'developer_environment.ps1', 'test_developer_environment.ps1' } |
        Where-Object { (Get-Content -LiteralPath $_.FullName -Raw) -match '(?i)vswhere[.]exe' } |
        ForEach-Object { $_.Name })
    Assert-Equal ($askers -join ', ') '' 'no other script under scripts/ runs vswhere.exe'
    foreach ($caller in 'generate_compile_commands.ps1', 'run_clang_tidy.ps1') {
        $text = Get-Content -LiteralPath (Join-Path $PSScriptRoot $caller) -Raw
        Assert-Equal "$($text -match 'Resolve-SakVisualStudioRoot -CachePath \$\w+')" 'True' `
            "$caller takes the instance its build's cache names"
    }
} catch {
    $failure = $_.Exception.Message
} finally {
    Remove-Item -LiteralPath $base -Recurse -Force
}

# One plain line names the check that failed, whichever host formats the error.
if ($null -ne $failure) {
    Write-Host $failure
    exit 1
}
Write-Host "Visual Studio selection: $Script:Checks checks held."
