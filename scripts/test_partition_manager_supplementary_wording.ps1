# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Proves what accepted supplementary rows (v0.9.4) add to the site's words, and what they never do.

.DESCRIPTION
    Supplementary rows widen the rig and bus the evidence covers -- a Windows 10 guest, an emulated
    SATA disk behind VirtualBox's AHCI controller -- and are no part of the claim level. Over every
    combination of them, at every level that has words, this holds that:
      - each sentence appears only when a row of its kind was accepted;
      - "Internal SATA drives were not tested" is said whenever an emulated SATA row is, and wherever the
        level's own words already say it;
      - the words never say "certified";
      - a rejected or wrongly classed row adds nothing.
    Pure: it calls the wording functions over synthetic rows and touches no disk.
#>

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'partition_manager_claim_wording.ps1')

$Script:Failures = New-Object System.Collections.Generic.List[string]
$Script:Passes = 0

function Assert-That {
    param([bool]$Condition, [string]$Name, [string]$Detail = '')
    if ($Condition) { $Script:Passes++ } else { $Script:Failures.Add("$Name $Detail") }
}

function New-Row {
    param([string]$Id, [bool]$Accepted, [hashtable]$RanOn, [string]$Base = '')
    return [pscustomobject]@{ id = $Id; base = $Base; accepted = $Accepted; ran_on = [pscustomobject]$RanOn }
}

$virtualDisk = @{ class = 'virtual_disk'; model = 'Msft Virtual Disk'; bus_type = 'File Backed Virtual'; media_type = 'Unspecified'; size_bytes = '1073741824'; guest_os_build = '19045' }
$emulatedSata = @{ class = 'emulated_sata'; model = 'VBOX HARDDISK'; bus_type = 'SATA'; media_type = 'SSD'; size_bytes = '8589934592'; guest_os_build = '26200' }
$seagate = @{ class = 'physical'; model = 'Seagate Expansion Desk'; bus_type = 'USB'; media_type = 'HDD'; size_bytes = '8001563221504' }
$internalSsd = @{ class = 'physical'; model = 'Fast Drive'; bus_type = 'NVMe'; media_type = 'SSD'; size_bytes = '512110190592' }
$internalSata = @{ class = 'physical'; model = 'Slow Drive'; bus_type = 'SATA'; media_type = 'HDD'; size_bytes = '1000204886016' }

$devices = @{
    'none' = @()
    'usb' = @((New-Row -Id 'external.hdd' -Accepted $true -RanOn $seagate))
    'nvme' = @((New-Row -Id 'external.ssd-secure-erase' -Accepted $true -RanOn $internalSsd))
}
$windows10Sentence = 'of these scenarios also ran in a Windows 10 virtual machine.'
$sataSentence = 'Some device operations also ran on an emulated SATA disk (VirtualBox AHCI) in a virtual machine, which is not a real SATA drive.'
$notTested = 'Internal (\w+ and )?SATA( and \w+)? drives were not tested'
$levels = @('VhdDataDiskCertified', 'VirtualMachinesValidated', 'NamedDevicesValidated')

foreach ($level in $levels) {
    foreach ($deviceKey in $devices.Keys) {
        foreach ($win10 in 0, 1, 2) {
            foreach ($sata in 0, 1, 2) {
                # 0: no row; 1: an accepted row; 2: a row that was not accepted.
                $supplementary = @()
                if ($win10 -gt 0) {
                    $supplementary += New-Row -Id 'win10.create-format-resize-delete' -Base 'vhd.create-format-resize-delete' -Accepted ($win10 -eq 1) -RanOn $virtualDisk
                    $supplementary += New-Row -Id 'win10.quick-partition' -Base 'vhd.quick-partition' -Accepted ($win10 -eq 1) -RanOn $virtualDisk
                }
                if ($sata -gt 0) { $supplementary += New-Row -Id 'sata.ssd-retrim' -Accepted ($sata -eq 1) -RanOn $emulatedSata }
                $case = "[$level, devices $deviceKey, win10 $win10, sata $sata]"
                $words = Get-PmSiteWording -ClaimLevel $level -Version '9.9.9' -Rows $devices[$deviceKey] -SupplementaryRows $supplementary
                $withoutSupplementary = Get-PmSiteWording -ClaimLevel $level -Version '9.9.9' -Rows $devices[$deviceKey]

                Assert-That ($words -notmatch '(?i)certif') "Never says certified $case" $words
                Assert-That ($words.Contains($windows10Sentence) -eq ($win10 -eq 1)) "The Windows 10 sentence only for accepted rows $case" $words
                if ($win10 -eq 1) { Assert-That ($words -cmatch "Two $([regex]::Escape($windows10Sentence))") "It counts the Windows 10 rows $case" $words }
                Assert-That ($words.Contains($sataSentence) -eq ($sata -eq 1)) "The emulated SATA sentence only for accepted rows $case" $words
                if ($sata -eq 1) { Assert-That ($words -cmatch $notTested) "Emulated SATA always says internal SATA was not tested $case" $words }
                if ($withoutSupplementary -cmatch $notTested) { Assert-That ($words -cmatch $notTested) "Supplementary rows never remove what was not tested $case" $words }
                Assert-That (([regex]::Matches($words, $notTested)).Count -le 1) "It says internal SATA was not tested once at most $case" $words
                if ($win10 -ne 1 -and $sata -ne 1) { Assert-That ($words -ceq $withoutSupplementary) "Rows not accepted change nothing $case" $words }
                Assert-That ($words.EndsWith('Back up before changing a disk.')) "The back-up sentence stays last $case" $words
            }
        }
    }
}

# "These scenarios" counts only copies of the disk scenarios; copies of other rows are operations, apart.
$mixed = @((New-Row -Id 'win10.quick-partition' -Base 'vhd.quick-partition' -Accepted $true -RanOn $virtualDisk),
    (New-Row -Id 'win10.bitlocker' -Base 'external.bitlocker' -Accepted $true -RanOn $virtualDisk),
    (New-Row -Id 'win10.boot-repair-uefi' -Base 'external.boot-repair-uefi' -Accepted $true -RanOn $virtualDisk))
$words = Get-PmSiteWording -ClaimLevel 'VirtualMachinesValidated' -Version '9.9.9' -SupplementaryRows $mixed
Assert-That ($words -cmatch "One $([regex]::Escape($windows10Sentence))") 'Only copies of disk scenarios are counted as these scenarios' $words
Assert-That ($words.Contains('Two other Partition Manager operations also ran in that Windows 10 virtual machine.')) 'The other copies are counted as operations' $words
$operationOnly = @((New-Row -Id 'win10.bitlocker' -Base 'external.bitlocker' -Accepted $true -RanOn $virtualDisk))
$words = Get-PmSiteWording -ClaimLevel 'VirtualMachinesValidated' -Version '9.9.9' -SupplementaryRows $operationOnly
Assert-That (-not $words.Contains($windows10Sentence) -and $words.Contains('One Partition Manager operation also ran in a Windows 10 virtual machine.')) 'With no disk scenario copied, no scenario count, and one operation said as one' $words

# NVMe Sanitize: only the accepted live row says the app sanitized a drive; the refusal row says only that.
$samsung = @{ class = 'physical'; model = 'Test NVMe 512'; bus_type = 'NVMe'; media_type = 'SSD'; size_bytes = '512110190592' }
$sanitizeSentence = "On a Test NVMe 512 NVMe drive, the app's Sanitize Disk ran the drive's own Block Erase, and the drive reported it complete."
$refusalSentence = 'Sanitize Disk refused to start on an NVMe drive that still had a mounted volume.'
foreach ($case in @(
        @{ name = 'both accepted'; live = $true; refused = $true },
        @{ name = 'only the refusal'; live = $false; refused = $true },
        @{ name = 'only the live row'; live = $true; refused = $false },
        @{ name = 'neither'; live = $false; refused = $false })) {
    $rows = @((New-Row -Id 'sanitize.block-erase' -Accepted $case.live -RanOn $samsung), (New-Row -Id 'sanitize.refused-mounted' -Accepted $case.refused -RanOn $samsung))
    $words = Get-PmSiteWording -ClaimLevel 'NamedDevicesValidated' -Version '9.9.9' -Rows $devices['nvme'] -SupplementaryRows $rows
    Assert-That ($words.Contains($sanitizeSentence) -eq $case.live) "The words say the app sanitized a drive only when the live row was accepted [$($case.name)]" $words
    Assert-That ($words.Contains($refusalSentence) -eq $case.refused) "The refusal is said only when its row was accepted [$($case.name)]" $words
    Assert-That ($words -notmatch '(?i)certif') "Sanitize words never say certified [$($case.name)]" $words
}
$virtualSanitize = @((New-Row -Id 'sanitize.block-erase' -Accepted $true -RanOn $virtualDisk))
$words = Get-PmSiteWording -ClaimLevel 'VirtualMachinesValidated' -Version '9.9.9' -SupplementaryRows $virtualSanitize
Assert-That (-not $words.Contains('Sanitize Disk ran')) 'A sanitize row on anything but a real drive says nothing' $words

# An emulated SATA row is said to be emulated, never counted as a real SATA drive.
$sataOnly = @((New-Row -Id 'sata.ssd-retrim' -Accepted $true -RanOn $emulatedSata))
$words = Get-PmSiteWording -ClaimLevel 'NamedDevicesValidated' -Version '9.9.9' -Rows $devices['usb'] -SupplementaryRows $sataOnly
Assert-That ($words -cnotmatch 'VBOX') 'The emulated disk is not named as a device' $words
Assert-That ($words -cmatch 'Internal SATA and NVMe drives were not tested') 'With only a USB drive, it still says SATA and NVMe were not tested' $words

# A sata. row that did not run on the emulated SATA class adds nothing.
$wrongClass = @((New-Row -Id 'sata.ssd-retrim' -Accepted $true -RanOn $virtualDisk))
$words = Get-PmSiteWording -ClaimLevel 'NamedDevicesValidated' -Version '9.9.9' -Rows $devices['nvme'] -SupplementaryRows $wrongClass
Assert-That (-not $words.Contains($sataSentence)) 'A sata. row on another class adds no SATA sentence' $words

# With a real internal SATA drive tested, the emulated sentence does not add a contradiction.
$realSata = @((New-Row -Id 'external.hdd' -Accepted $true -RanOn $internalSata))
$words = Get-PmSiteWording -ClaimLevel 'NamedDevicesValidated' -Version '9.9.9' -Rows $realSata -SupplementaryRows $sataOnly
Assert-That ($words -cnotmatch 'Internal SATA drives were not tested') 'A real SATA drive tested is not contradicted' $words

# Levels with no claim say nothing about supplementary rows.
$all = @((New-Row -Id 'win10.quick-partition' -Base 'vhd.quick-partition' -Accepted $true -RanOn $virtualDisk), (New-Row -Id 'sata.ssd-retrim' -Accepted $true -RanOn $emulatedSata))
foreach ($level in 'FailedEvidence', 'CodeCompleteOnly') {
    $words = Get-PmSiteWording -ClaimLevel $level -Version '9.9.9' -SupplementaryRows $all
    Assert-That (-not $words.Contains($windows10Sentence) -and -not $words.Contains($sataSentence)) "A level with no claim adds no supplementary sentence [$level]" $words
}

if ($Script:Failures.Count -gt 0) {
    $Script:Failures | ForEach-Object { Write-Host "FAIL $_" }
    throw "$($Script:Failures.Count) supplementary wording check(s) failed, $($Script:Passes) held"
}
Write-Host "Partition Manager supplementary wording: $($Script:Passes) checks held."
