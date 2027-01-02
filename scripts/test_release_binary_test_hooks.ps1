# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Fails when the product libraries or the application carry partition/filesystem, AI or core
    test hooks, or the SAK_DEV_SOURCE_TREE / SAK_AI_POLICY_DISK_OVERRIDE escape hatches.

.DESCRIPTION
    Owner ruling 2026-10-24: test hooks and escape hatches do not live in production paths. The
    partition/filesystem engine's test-only seams (the *ForTesting entry points, the generated-
    image readers, the raw-target predicate, the executor's broker observer, the removed APFS
    evidence validator) are compiled only under SAK_PARTITION_FS_TEST_HOOKS, and the manifest
    resolver no longer reads SAK_DEV_SOURCE_TREE.

    The AI layer's seams (the conversation/skill/workflow store file hooks, the credential-store
    wipe observers, the MCP/model-client thread starters, the *ForTesting entry points of the MCP,
    Responses and provider-registry code, and the assistant panel's workflow wipe observer,
    approval-prompt hook and delegate_subagent model-factory hook) are compiled only under
    SAK_AI_TEST_HOOKS, so sak_ai_core and sak_gui carry none of them; the retired
    SAK_AI_POLICY_DISK_OVERRIDE (an on-disk AI policy override) must not be read by anything that
    ships.

    sak_core's own seams (ConfigManager's clear and reset, which only the config suites use, and
    the quick-action controller's broker factory) are compiled only under SAK_CORE_TEST_HOOKS.

    So are the Email Inspector Images fetch's seams in sak_gui (setRemoteImageFetchHooksForTesting
    and RemoteImageFetchHooks: a test resolver and address rule, and the switches that take away
    one of the two cookie or login layers). They can only weaken the fetch, so neither the
    application nor the elevated helper may carry them, by symbol or by name.

    A Release executable has no symbol table, so the function names are checked where they would
    be: the static product libraries every shipped binary links. A static library's linker member
    and each object's COFF string table name every external symbol it defines, so a hook compiled
    into the library is visible as its decorated name. The environment-variable name would be a
    string literal, so it is checked in the libraries and in the executable itself.

    Each file is also required to contain a symbol or literal that MUST be there, so a scan of
    the wrong file, an empty file or an unreadable file cannot pass by finding nothing.

    Parameters are separate and named on purpose: an array parameter passed through
    `pwsh -File` binds only its first element (AGENTS.md, "Ways a green run means nothing").
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory = $true)][string]$PartitionFsLibrary,
    [Parameter(Mandatory = $true)][string]$CoreLibrary,
    [Parameter(Mandatory = $true)][string]$AiCoreLibrary,
    [Parameter(Mandatory = $true)][string]$GuiLibrary,
    [Parameter(Mandatory = $true)][string]$ApplicationExe,
    [Parameter(Mandatory = $true)][string]$ElevatedHelperExe
)

$ErrorActionPreference = "Stop"

$chunkBytes = 64MB

# Which of $Tokens occur anywhere in the file. The libraries run to gigabytes (LTCG objects), so
# the file is read in chunks; each chunk keeps the previous chunk's tail so a token that straddles
# a boundary is still found. Latin-1 maps each byte to one char, so an ordinal search over a chunk
# finds an ASCII name exactly.
function Find-Tokens {
    param([string]$Path, [string[]]$Tokens)
    $full = [System.IO.Path]::GetFullPath($Path)
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
        throw "Binary not found: $full"
    }
    $found = @{}
    $overlap = ($Tokens | Measure-Object -Property Length -Maximum).Maximum
    $latin1 = [System.Text.Encoding]::GetEncoding(28591)
    $buffer = New-Object byte[] ($chunkBytes + $overlap)
    $stream = [System.IO.File]::OpenRead($full)
    try {
        if ($stream.Length -eq 0) {
            throw "Binary is empty: $full"
        }
        $carry = 0
        while ($true) {
            $read = $stream.Read($buffer, $carry, $chunkBytes)
            if ($read -le 0) {
                break
            }
            $valid = $carry + $read
            $text = $latin1.GetString($buffer, 0, $valid)
            foreach ($token in $Tokens) {
                if (-not $found.ContainsKey($token) -and
                    $text.IndexOf($token, [System.StringComparison]::Ordinal) -ge 0) {
                    $found[$token] = $true
                }
            }
            $carry = [Math]::Min($overlap, $valid)
            [Array]::Copy($buffer, $valid - $carry, $buffer, 0, $carry)
        }
    } finally {
        $stream.Dispose()
    }
    return $found
}

function Assert-Scan {
    param(
        [string]$Path,
        [string[]]$MustContain,
        [string[]]$MustNotContain
    )
    $found = Find-Tokens -Path $Path -Tokens ($MustContain + $MustNotContain)
    $failures = @()
    foreach ($token in $MustContain) {
        if (-not $found.ContainsKey($token)) {
            $failures += "positive control missing (wrong or unreadable file?): $token"
        }
    }
    foreach ($token in $MustNotContain) {
        if ($found.ContainsKey($token)) {
            $failures += "test hook or escape hatch present: $token"
        }
    }
    if ($failures.Count -gt 0) {
        return @($failures | ForEach-Object { "{0}: {1}" -f (Split-Path -Leaf $Path), $_ })
    }
    Write-Host ("OK {0} ({1} forbidden tokens absent, {2} controls present)" -f `
            (Split-Path -Leaf $Path), $MustNotContain.Count, $MustContain.Count)
    return @()
}

$escapeHatch = "SAK_DEV_SOURCE_TREE"
$aiEscapeHatch = "SAK_AI_POLICY_DISK_OVERRIDE"

# Decorated-name fragments. "<name>@<Class>@sak@@" is how MSVC spells a member of sak::<Class>.
$partitionFsHooks = @(
    "ForTesting@PartitionApfsWriter@sak@@",
    "ForTesting@PartitionApfsFileSystemReader@sak@@",
    "ForTesting@PartitionApfsImporter@sak@@",
    "ForTesting@PartitionExtFileSystemReader@sak@@",
    "ForTesting@PartitionHfsFileSystemReader@sak@@",
    "?readGeneratedLiveCibAddr@PartitionApfsWriter@sak@@",
    "?readGeneratedChunkBitmapAddr@PartitionApfsWriter@sak@@",
    "?readGeneratedChunkFreeCount@PartitionApfsWriter@sak@@",
    "?readGeneratedVolumeOmapTreeLevel@PartitionApfsWriter@sak@@",
    "?readGeneratedExtentRefTreeLevel@PartitionApfsWriter@sak@@",
    "?readGeneratedSpacemanCibArrayEntry@PartitionApfsWriter@sak@@",
    "?readGeneratedIpFreeQueueGhosts@PartitionApfsWriter@sak@@",
    "?nextCrashSafeIpSlot@PartitionApfsWriter@sak@@",
    "?buildFsTreeNodeBlocks@PartitionApfsWriter@sak@@",
    "?buildObjectMapTreeBlocks@PartitionApfsWriter@sak@@",
    "?buildMainFreeQueueTreeBlocks@PartitionApfsWriter@sak@@",
    "?readMainFreeQueueTreeBlocks@PartitionApfsWriter@sak@@",
    "?validateImageOnlyExecutionEvidence@PartitionApfsWriter@sak@@",
    "?enterpriseCertificationRequirements@PartitionApfsWriter@sak@@",
    $escapeHatch
)
$coreHooks = @(
    "ForTesting@PartitionExecutor@sak@@",
    "ForTesting@ConfigManager@sak@@",
    "ForTesting@QuickActionController@sak@@",
    "ForTesting@StressTestWorker@sak@@",
    $escapeHatch
)

# The Images fetch's test seams (sak_gui): decorated names in the library, plain names in the
# programs.
$fetchHookSymbols = @(
    "?setRemoteImageFetchHooksForTesting@email_remote@sak@@",
    "?clearRemoteImageFetchHooksForTesting@email_remote@sak@@",
    "URemoteImageFetchHooks@email_remote@sak@@"
)
$fetchHookNames = @(
    "RemoteImageFetchHooks",
    "setRemoteImageFetchHooksForTesting",
    "make_cookie_jar",
    "manual_cookies",
    "answer_login",
    "manual_credentials"
)

# Every file is scanned before failing, so one report names every hook that came back.
$allFailures = @()
$allFailures += Assert-Scan -Path $PartitionFsLibrary `
    -MustContain @(
        "?acceptsRawDeviceTargetPath@PartitionApfsWriter@sak@@",
        "?preflightExistingContainer@PartitionApfsWriter@sak@@",
        "?listDirectoryFromImage@PartitionApfsFileSystemReader@sak@@") `
    -MustNotContain $partitionFsHooks

$allFailures += Assert-Scan -Path $CoreLibrary `
    -MustContain @(
        "?execute@PartitionExecutor@sak@@",
        "?resolveRuntimeManifestPath@PartitionFileSystemToolManifest@sak@@",
        "?sync@ConfigManager@sak@@",
        "?registerAction@QuickActionController@sak@@",
        "?execute@StressTestWorker@sak@@") `
    -MustNotContain $coreHooks

$allFailures += Assert-Scan -Path $AiCoreLibrary `
    -MustContain @("@ConversationStore@ai@sak@@", "@AiProviderRegistry@ai@sak@@") `
    -MustNotContain @("ForTesting@", $aiEscapeHatch)

$allFailures += Assert-Scan -Path $GuiLibrary `
    -MustContain @("@AiAssistantPanel@sak@@", "@RemoteImageFetcher@email_remote@sak@@") `
    -MustNotContain (@(
        "ForTesting@",
        "?aiApprovalPromptTestHook@sak@@",
        "?aiDelegateSubagentModelFactoryTestHook@sak@@") + $fetchHookSymbols)

$allFailures += Assert-Scan -Path $ApplicationExe `
    -MustContain @("tools/filesystem/manifest.json") `
    -MustNotContain (@($escapeHatch, $aiEscapeHatch) + $fetchHookNames)

$allFailures += Assert-Scan -Path $ElevatedHelperExe `
    -MustContain @("Missing or invalid path in payload") `
    -MustNotContain (@($escapeHatch, $aiEscapeHatch) + $fetchHookNames)

if ($allFailures.Count -gt 0) {
    throw ("Release binaries carry test hooks or escape hatches:`n  " + ($allFailures -join "`n  "))
}
Write-Host "Release binaries carry no partition/filesystem, AI or core test hooks and no escape hatches"
