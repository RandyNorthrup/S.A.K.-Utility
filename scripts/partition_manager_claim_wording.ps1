# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    The exact words the site may use for a Partition Manager certification result.

.DESCRIPTION
    A function of the computed status and of nothing else, so the words cannot say more than the
    evidence. A device is named only from what a row that ran on it reported. Public text does not
    say "certified", and of Apple's file systems it says only that, on earlier code, S.A.K.'s write
    engine was validated with Apple's own tools.
#>

Set-StrictMode -Version 2.0

$Script:PmWordingBackUp = 'Back up before changing a disk.'

function Get-PmDeviceDescription {
    # "Seagate Expansion Desk 8 TB USB hard drive", from what Windows reported.
    param([Parameter(Mandatory = $true)] [object]$RanOn)
    $bytes = [decimal]"$($RanOn.size_bytes)"
    $size = if ($bytes -ge 1000000000000) { "$([Math]::Round($bytes / 1000000000000)) TB" } else { "$([Math]::Round($bytes / 1000000000)) GB" }
    $kind = switch -CaseSensitive ("$($RanOn.media_type)") {
        'HDD' { 'hard drive' }
        'SSD' { 'SSD' }
        default { 'disk' }
    }
    return "$($RanOn.model) $size $($RanOn.bus_type) $kind"
}

function Get-PmNamedDevices {
    param([AllowEmptyCollection()] [object[]]$Rows)
    $devices = @()
    foreach ($row in $Rows) {
        if ($row.accepted -and $null -ne $row.ran_on -and "$($row.ran_on.class)" -ceq 'physical') {
            $devices += (Get-PmDeviceDescription -RanOn $row.ran_on)
        }
    }
    return @($devices | Sort-Object -Unique)
}

function Get-PmRowsOnDevices {
    param([AllowEmptyCollection()] [object[]]$Rows)
    return @($Rows | Where-Object { $_.accepted -and $null -ne $_.ran_on -and "$($_.ran_on.class)" -ceq 'physical' })
}

function Format-PmList {
    param([AllowEmptyCollection()] [string[]]$Items)
    if ($Items.Count -le 1) { return ($Items -join '') }
    if ($Items.Count -eq 2) { return "$($Items[0]) and $($Items[1])" }
    return (($Items[0..($Items.Count - 2)] -join ', ') + ", and $($Items[-1])")
}

function Get-PmNumberWord {
    param([int]$Number)
    $words = @('zero', 'one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight', 'nine', 'ten', 'eleven', 'twelve')
    if ($Number -lt $words.Count) { return $words[$Number] }
    return "$Number"
}

function Get-PmCapitalized {
    param([string]$Text)
    if (-not $Text) { return $Text }
    return $Text.Substring(0, 1).ToUpperInvariant() + $Text.Substring(1)
}

function Get-PmDeviceSentences {
    # Says what ran on real devices, and what that leaves out.
    param([AllowEmptyCollection()] [object[]]$Rows)
    $devices = @(Get-PmNamedDevices -Rows $Rows)
    if ($devices.Count -eq 0) { return @() }
    $sentences = @("Some operations were also tested on one $(Format-PmList -Items @($devices | ForEach-Object { $_ }))." -replace ', and ', ', and one ' -replace ' and (?!one )', ' and one ')
    $buses = @(Get-PmRowsOnDevices -Rows $Rows | ForEach-Object { "$($_.ran_on.bus_type)" })
    $notTested = @('SATA', 'NVMe' | Where-Object { $buses -cnotcontains $_ })
    $sentences += if ($notTested.Count -gt 0) { "Internal $($notTested -join ' and ') drives were not tested, and results on other devices may differ." } else { 'Results on other devices may differ.' }
    $erase = @(Get-PmRowsOnDevices -Rows $Rows | Where-Object { $_.id -ceq 'external.ssd-secure-erase' })
    if ($erase.Count -gt 0) {
        $sentences += 'SSD erase is TRIM plus overwrite, not an ATA or NVMe sanitize.'
    }
    return $sentences
}

function Format-PmMonthRange {
    # "June to August 2026", "June 2026", "December 2025 to January 2026", from yyyy-MM-dd dates.
    param([Parameter(Mandatory = $true)] [string[]]$Dates)
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $parsed = @($Dates | ForEach-Object { [datetime]::ParseExact($_, 'yyyy-MM-dd', $culture) } | Sort-Object)
    $first = $parsed[0]
    $last = $parsed[-1]
    if ($first.Year -eq $last.Year -and $first.Month -eq $last.Month) { return $first.ToString('MMMM yyyy', $culture) }
    if ($first.Year -eq $last.Year) { return "$($first.ToString('MMMM', $culture)) to $($last.ToString('MMMM yyyy', $culture))" }
    return "$($first.ToString('MMMM yyyy', $culture)) to $($last.ToString('MMMM yyyy', $culture))"
}

function Get-PmAppleSentence {
    # What the Apple capability matrix supports, and no more (2026-11-11): its evidence was the write
    # engine on earlier code, run by certifiers and the writer tools, not the app's own HFS+ and APFS
    # operations on the code these words are about. The months and the file systems come from the
    # matrix; a certified capability with no date stops the wording rather than guess one.
    param([AllowNull()] [object]$AppleMatrix)
    if ($null -eq $AppleMatrix) { return @() }
    $done = @($AppleMatrix.capabilities | Where-Object { "$($_.status)" -ceq 'certified' })
    if ($done.Count -eq 0) { return @() }
    $dates = @($done | ForEach-Object { $date = $_.PSObject.Properties['certified_on']; if ($date) { "$($date.Value)" } else { '' } })
    if (@($dates | Where-Object { $_ -notmatch '^\d{4}-\d{2}-\d{2}$' }).Count -gt 0) {
        throw 'A certified Apple file system capability has no certified_on date; there are no words for it.'
    }
    $named = @($done | ForEach-Object { $fs = $_.PSObject.Properties['filesystem']; if ($fs) { "$($fs.Value)" } })
    $systems = @('HFS+', 'APFS' | Where-Object { $named -ccontains $_ })
    if ($systems.Count -eq 0) { throw 'The certified Apple file system capabilities name no file system this wording knows.' }
    return @("Separately, on earlier code ($(Format-PmMonthRange -Dates $dates)), S.A.K.'s $($systems -join ' and ') write engine was validated with Apple's own tools.")
}

function Get-PmSupplementarySentences {
    # What accepted supplementary rows add (v0.9.4): breadth of rig and bus, never a level. Each sentence
    # appears only when a row of its kind was accepted. Of SATA it says the bus was emulated, and that no
    # internal SATA drive was tested, whatever else the words say.
    param([AllowEmptyCollection()] [object[]]$Rows, [Parameter(Mandatory = $true)] [string]$TextSoFar,
        [AllowEmptyCollection()] [object[]]$LevelRows = @())
    $accepted = @($Rows | Where-Object { $_.accepted -and $null -ne $_.ran_on })
    $sentences = @()
    $windows10 = @($accepted | Where-Object { "$($_.id)" -cmatch '^win10\.' })
    # "These scenarios" are the disk scenarios the words have just counted: only copies of those count
    # there. Copies of other rows (data, boot) are counted apart, as operations.
    $base = { param($row) $p = $row.PSObject.Properties['base']; if ($null -eq $p -and $row -is [System.Collections.IDictionary]) { "$($row['base'])" } elseif ($null -ne $p) { "$($p.Value)" } else { '' } }
    $scenarios = @($windows10 | Where-Object { (& $base $_) -cmatch '^vhd\.' })
    $operations = @($windows10 | Where-Object { (& $base $_) -cnotmatch '^vhd\.' })
    if ($scenarios.Count -gt 0) {
        $sentences += "$(Get-PmCapitalized (Get-PmNumberWord -Number $scenarios.Count)) of these scenarios also ran in a Windows 10 virtual machine."
    }
    if ($operations.Count -gt 0) {
        $other = if ($scenarios.Count -gt 0) { ' other' } else { '' }
        $there = if ($scenarios.Count -gt 0) { 'that Windows 10 virtual machine' } else { 'a Windows 10 virtual machine' }
        $noun = if ($operations.Count -eq 1) { 'operation' } else { 'operations' }
        $sentences += "$(Get-PmCapitalized (Get-PmNumberWord -Number $operations.Count))$other Partition Manager $noun also ran in $there."
    }
    # NVMe Sanitize (v0.9.4): only the accepted live row lets the words say the app sanitized a drive.
    $sanitized = @($accepted | Where-Object { "$($_.id)" -ceq 'sanitize.block-erase' -and "$($_.ran_on.class)" -ceq 'physical' })
    if ($sanitized.Count -gt 0) {
        $sentences += "On a $($sanitized[0].ran_on.model) NVMe drive, the app's Sanitize Disk ran the drive's own Block Erase, and the drive reported it complete."
    }
    $refusedSanitize = @($accepted | Where-Object { "$($_.id)" -ceq 'sanitize.refused-mounted' -and "$($_.ran_on.class)" -ceq 'physical' })
    if ($refusedSanitize.Count -gt 0) {
        $sentences += 'Sanitize Disk refused to start on an NVMe drive that still had a mounted volume.'
    }
    $sata = @($accepted | Where-Object { "$($_.id)" -cmatch '^sata\.' -and "$($_.ran_on.class)" -ceq 'emulated_sata' })
    if ($sata.Count -gt 0) {
        $sentences += 'Some device operations also ran on an emulated SATA disk (VirtualBox AHCI) in a virtual machine, which is not a real SATA drive.'
        # Said unless the words already say it, or a real drive on the SATA bus was tested.
        $realSata = @(Get-PmRowsOnDevices -Rows $LevelRows | Where-Object { "$($_.ran_on.bus_type)" -ceq 'SATA' })
        if ($realSata.Count -eq 0 -and $TextSoFar -cnotmatch 'Internal (\w+ and )?SATA( and \w+)? drives were not tested') { $sentences += 'Internal SATA drives were not tested.' }
    }
    return $sentences
}

function Get-PmSiteWording {
    <#
    .SYNOPSIS
        The words for a claim level. Throws for a level it has no words for.
    #>
    param(
        [Parameter(Mandatory = $true)] [string]$ClaimLevel,
        [Parameter(Mandatory = $true)] [string]$Version,
        [AllowEmptyCollection()] [object[]]$Rows = @(),
        [int]$VhdRowCount = 12,
        [AllowNull()] [object]$AppleMatrix = $null,
        [AllowEmptyCollection()] [object[]]$SupplementaryRows = @()
    )
    $onDevices = @(Get-PmNamedDevices -Rows $Rows)
    $sentences = switch -CaseSensitive ($ClaimLevel) {
        'FailedEvidence' { @("On the v$Version code, a disk scenario failed its check, so Partition Manager carries no validation claim for this version.") }
        'CodeCompleteOnly' { @("On the v$Version code, Partition Manager has automated tests, and its disk operations have not been validated on disposable disks.") }
        'VhdDataDiskCertified' {
            $text = @("On the v$Version code, $(Get-PmNumberWord -Number $VhdRowCount) disk scenarios ran through the app's own Partition Manager controller on disposable virtual disks in a Windows 11 VM.")
            if ($onDevices.Count -eq 0) { $text += 'Nothing was tested on real hardware.' } else { $text += (Get-PmDeviceSentences -Rows $Rows) }
            $text
        }
        'VirtualMachinesValidated' {
            $text = @("On the v$Version code, Partition Manager operations, including boot repair, MBR-to-GPT conversion and OS migration, ran through the app on disposable virtual machines and virtual disks.")
            if ($onDevices.Count -eq 0) { $text += 'Real SSD, NVMe, USB and hard-disk behavior was not tested.' } else { $text += (Get-PmDeviceSentences -Rows $Rows) }
            $text
        }
        'NamedDevicesValidated' {
            @("On the v$Version code, Partition Manager operations, including boot repair, MBR-to-GPT conversion and OS migration, ran through the app on disposable virtual machines and virtual disks.") + (Get-PmDeviceSentences -Rows $Rows)
        }
        default { throw "There are no words for the claim level $ClaimLevel" }
    }
    $extra = @()
    if (@('VhdDataDiskCertified', 'VirtualMachinesValidated', 'NamedDevicesValidated') -ccontains $ClaimLevel) {
        $extra = @(Get-PmSupplementarySentences -Rows $SupplementaryRows -TextSoFar (@($sentences) -join ' ') -LevelRows $Rows)
    }
    return ((@($sentences) + $extra + (Get-PmAppleSentence -AppleMatrix $AppleMatrix) + @($Script:PmWordingBackUp)) -join ' ')
}
