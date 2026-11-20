# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Dot-sourced by scripts that run the MSVC toolchain outside a Visual Studio build
# (scripts/build_coverage_tree.ps1, scripts/generate_compile_commands.ps1,
# scripts/run_clang_tidy.ps1).
#
# WHICH VISUAL STUDIO. A PC can hold several (the workstation got Build Tools 2026 beside
# Visual Studio 2022 on 2026-11-28). Each of these scripts used to take "vswhere -latest", so the
# clang-tidy ratchet configured its tree with a toolset the build does not use, one with no
# AddressSanitizer runtime, and stopped: "ENABLE_ASAN is ON but the ASan runtime was not found".
# Resolve-SakVisualStudioRoot is the one place that chooses now, in this order:
#   1. The instance a configured build names in its CMakeCache.txt (CMAKE_GENERATOR_INSTANCE, or
#      the folder above VC\Tools\MSVC in CMAKE_LINKER or the compiler's path), so the analysis
#      toolset is the build's. A cache that names an instance no longer installed is an error,
#      never a reason to pick another.
#   2. With no such cache, and a build that wants AddressSanitizer (ENABLE_ASAN): the newest
#      instance with both the x64 C++ toolset and the AddressSanitizer component.
#   3. Otherwise the newest instance with the x64 C++ toolset, as before.
# It says which instance it took and why, and fails when none qualifies.
#
# Import-SakDeveloperEnvironment brings vcvars64's environment into the calling process, so every
# later command finds cl/clang-cl, the Windows SDK and the STL, and returns the Visual Studio root.
# LIB entries that name a missing folder are dropped: a Build Tools install without the ATL
# component lists one, and the .NET Framework csc that builds sak_script_types.dll refuses it under
# /warnaserror+ (CS1668). The folders that remain are exactly the ones that exist, so nothing a
# linker could use is removed. Ninja from the same Visual Studio is put on PATH when it is there.

$Script:SakVcToolsComponent = 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64'
$Script:SakVcAsanComponent = 'Microsoft.VisualStudio.Component.VC.ASAN'

function ConvertTo-SakComparablePath([string]$Path) {
    return ($Path -replace '/', '\').TrimEnd('\').ToLowerInvariant()
}

function Get-SakCMakeCacheValue {
    # The value of one CMakeCache.txt entry, or '' when the cache has no such entry.
    param([Parameter(Mandatory = $true)][string]$CachePath, [Parameter(Mandatory = $true)][string]$Key)
    $line = Select-String -LiteralPath $CachePath -Pattern "^$([regex]::Escape($Key)):[^=]*=(.*)$" |
        Select-Object -First 1
    if ($null -eq $line) { return '' }
    return $line.Matches[0].Groups[1].Value.Trim()
}

function Get-SakBuildVisualStudioInstance {
    # The Visual Studio a configured build tree was configured with, or '' when its cache names
    # none (a tree configured with a compiler from outside Visual Studio).
    param([Parameter(Mandatory = $true)][string]$CachePath)
    $instance = Get-SakCMakeCacheValue -CachePath $CachePath -Key 'CMAKE_GENERATOR_INSTANCE'
    if ($instance) { return $instance }
    foreach ($key in 'CMAKE_LINKER', 'CMAKE_CXX_COMPILER', 'CMAKE_C_COMPILER') {
        $tool = Get-SakCMakeCacheValue -CachePath $CachePath -Key $key
        if ($tool -match '^(.+?)[\\/]VC[\\/]Tools[\\/]MSVC[\\/]') { return $Matches[1] }
    }
    return ''
}

function Get-SakVisualStudioInstances {
    # Every installed Visual Studio with the x64 C++ toolset, as vswhere lists them: its folder,
    # its version, and whether it also has the AddressSanitizer component.
    param([string]$VsWherePath = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe")
    if (-not (Test-Path -LiteralPath $VsWherePath)) {
        throw "vswhere.exe not found at $VsWherePath; install the Visual Studio Installer."
    }
    $query = {
        param([string[]]$Components)
        $text = (& $VsWherePath -products * -requires $Components -format json -utf8) -join "`n"
        if ($LASTEXITCODE -ne 0) { throw "vswhere exited $LASTEXITCODE" }
        if ([string]::IsNullOrWhiteSpace($text)) { return @() }
        # Windows PowerShell hands a JSON array on as one object unless it is unrolled here.
        return @(ConvertFrom-Json -InputObject $text | ForEach-Object { $_ })
    }
    $withAsan = @(& $query @($Script:SakVcToolsComponent, $Script:SakVcAsanComponent) |
        ForEach-Object { ConvertTo-SakComparablePath $_.installationPath })
    return @(& $query @($Script:SakVcToolsComponent) | ForEach-Object {
            [pscustomobject]@{
                Path = [string]$_.installationPath
                Version = [string]$_.installationVersion
                HasAsan = $withAsan -contains (ConvertTo-SakComparablePath $_.installationPath)
            }
        })
}

function Select-SakVisualStudioInstance {
    # Pure: which of @p Instances (Get-SakVisualStudioInstances) to use, and why, by the order in
    # this file's header. Throws when none qualifies.
    param(
        [AllowEmptyCollection()][object[]]$Instances = @(),
        [string]$BuildInstance = '',
        [string]$BuildCache = '',
        [bool]$WantAsan = $false
    )
    $installed = (@($Instances | ForEach-Object { "$($_.Path) ($($_.Version))" }) -join '; ')
    if (@($Instances).Count -eq 0) {
        throw "No installed Visual Studio has the x64 C++ toolset ($Script:SakVcToolsComponent)."
    }
    $newestFirst = @($Instances | Sort-Object -Descending -Property @{ Expression = {
                $parsed = $null
                if ([version]::TryParse($_.Version, [ref]$parsed)) { $parsed } else { [version]'0.0' }
            } })
    if ($BuildInstance) {
        $wanted = ConvertTo-SakComparablePath $BuildInstance
        $match = @($Instances | Where-Object { (ConvertTo-SakComparablePath $_.Path) -eq $wanted })
        if ($match.Count -eq 0) {
            throw ("The build in $BuildCache was configured with the Visual Studio at '$BuildInstance', " +
                "which is not an installed Visual Studio with the x64 C++ toolset. Installed: $installed. " +
                'Configure that build again.')
        }
        return [pscustomobject]@{
            Root = $match[0].Path; Version = $match[0].Version
            Reason = "the build in $BuildCache was configured with it"
        }
    }
    if ($WantAsan) {
        $withAsan = @($newestFirst | Where-Object { $_.HasAsan })
        if ($withAsan.Count -eq 0) {
            throw ('The build wants AddressSanitizer (ENABLE_ASAN is ON) and no installed Visual Studio has ' +
                "both the x64 C++ toolset and the C++ AddressSanitizer component ($Script:SakVcAsanComponent). " +
                "Installed: $installed. Install that component, or configure with -DENABLE_ASAN=OFF.")
        }
        return [pscustomobject]@{
            Root = $withAsan[0].Path; Version = $withAsan[0].Version
            Reason = 'the newest with the x64 C++ toolset and AddressSanitizer, which the build wants'
        }
    }
    return [pscustomobject]@{
        Root = $newestFirst[0].Path; Version = $newestFirst[0].Version
        Reason = 'the newest with the x64 C++ toolset'
    }
}

function Resolve-SakVisualStudioRoot {
    # The Visual Studio root to take vcvars64 from. -CachePath is the CMakeCache.txt of the build
    # the toolset must match, when there is one; -WantAsan says a build with no cache yet will be
    # configured with ENABLE_ASAN on (a cache's own ENABLE_ASAN wins).
    param(
        [string]$CachePath = '',
        [bool]$WantAsan = $false,
        [string]$VsWherePath = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    )
    $buildInstance = ''
    if ($CachePath -and (Test-Path -LiteralPath $CachePath -PathType Leaf)) {
        $buildInstance = Get-SakBuildVisualStudioInstance -CachePath $CachePath
        $cached = Get-SakCMakeCacheValue -CachePath $CachePath -Key 'ENABLE_ASAN'
        if ($cached) { $WantAsan = $cached -match '^(?i:ON|TRUE|YES|Y|1)$' }
    }
    $instances = @(Get-SakVisualStudioInstances -VsWherePath $VsWherePath)
    $chosen = Select-SakVisualStudioInstance -Instances $instances -BuildInstance $buildInstance `
        -BuildCache $CachePath -WantAsan $WantAsan
    Write-Host "Visual Studio: $($chosen.Root) ($($chosen.Version)): $($chosen.Reason)"
    return $chosen.Root
}

function Import-SakDeveloperEnvironment {
    # -CachePath and -WantAsan as Resolve-SakVisualStudioRoot takes them.
    param([string]$CachePath = '', [bool]$WantAsan = $false)
    $vsRoot = Resolve-SakVisualStudioRoot -CachePath $CachePath -WantAsan $WantAsan
    $vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars)) { throw "vcvars64.bat not found under $vsRoot" }
    $lines = & cmd.exe /c "`"$vcvars`" >nul 2>&1 && set"
    if ($LASTEXITCODE -ne 0) { throw "vcvars64.bat failed ($LASTEXITCODE)" }
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2])
        }
    }
    $env:LIB = @(($env:LIB -split ';') | Where-Object { $_ -and (Test-Path -LiteralPath $_) }) -join ';'
    $ninjaDir = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
    if (Test-Path -LiteralPath (Join-Path $ninjaDir 'ninja.exe')) {
        $env:PATH = "$ninjaDir;$env:PATH"
    }
    return $vsRoot
}
