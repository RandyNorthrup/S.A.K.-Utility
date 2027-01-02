# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Runs groups of Partition Manager certification rows on the rig, in the order they need.

.DESCRIPTION
    A group is what can run together. Most are a list of rows in the guest. The boot groups are a
    chain, because a row's disk is the one the row before it left: migrate a Windows, start it alone
    to prove it boots, break it, prove that stopped it starting, repair it through the app, and start
    it again. What only the host can see joins the row's readback before the report is final.

    Trial evidence belongs in scratch. The final run writes to a folder that
    select_partition_manager_evidence.ps1 then selects as current. It changes no disk of the machine
    it runs on, and it stops at the first group that fails.

.PARAMETER Group
    vhd      The VHD rows, and the wipe on a throwaway VDI, because every VHDX reports thin.
    data     Data-volume rows, on VHDs in the guest. The dynamic disk row runs on a throwaway VDI,
             because Windows will not make a virtual disk file dynamic.
    boot-uefi  OS migration, then UEFI boot repair on what it wrote.
    boot-bios  A BIOS install built for the purpose, BIOS boot repair, then system MBR-to-GPT.
    ssd-virtual  The SSD rows on a VDI the guest is told does not rotate and can discard.
    usb-virtual  The USB row on a VDI behind a virtual USB controller, with no host device involved.
    sata-virtual Supplementary (v0.9.4): device rows on VDIs behind VirtualBox's Intel AHCI controller,
             which Windows reports as SATA. Emulated SATA, never a real drive: the SSD rows on a VDI
             told it does not rotate and can discard, the data rows on a plain one.
    ssd-device, hdd-device    The device rows on the pinned device.
    sanitize-device  Supplementary (v0.9.4): NVMe Sanitize on the pinned NVMe drive, right after
             ssd-device left it blank. First the refusal while a volume is mounted (it makes one, and
             removes it again), then the drive's own Block Erase. The live row re-reads the claim files
             first, and removes no volume: one still mounted stops it.
    data-device  Data-volume rows, on small partitions of the pinned hard drive. No whole-disk pass.
    ops-vm   Operation proof only (scripts/run_partition_manager_operation_proof.ps1), never
             certification evidence: the ops.* rows whose target is the running Windows, a VDI or
             a boot. Its rows run with -OperationProof.

.PARAMETER ReuseBiosDisk
    For a trial: boot-bios starts from the BIOS install an earlier trial left, which takes over an hour
    to build. Its first proof still shows that it starts. The final run builds it again.

    With -PcFile the device groups run on the physical PC that file names, on drives pinned there. The
    other groups need things only the VM rig has: throwaway disks it can attach, and a VM of its own to
    start a disk in. They stop rather than run somewhere else.
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('vhd', 'data', 'boot-uefi', 'boot-bios', 'ssd-virtual', 'usb-virtual', 'sata-virtual', 'ssd-device', 'sanitize-device', 'hdd-device', 'data-device', 'ops-vm')]
    [string]$Group,
    [Parameter(Mandatory = $true)] [string]$EvidenceDir,
    [string[]]$Rows = @(),
    [string]$CredFile = 'temp\vm-auth\sak-capture-technician.json',
    [string]$StageDir = '',
    [string]$PinFile = '',
    [string]$PcFile = '',
    [switch]$ReuseBiosDisk,
    [string]$Vm = 'Windows 11',
    # Overrides the job limit for this group (a trial). Without it the limit is the group's own:
    # Get-PmGroupJobMinutes, with ssd-device sized from its pinned drive.
    [int]$RowMinutes = 0,
    # A Hyper-V rig (v0.9.4), named by its rig file; the rig script reads it. Without it, VirtualBox on the macOS rig.
    [string]$RigFile = '',
    # Supplementary rows (v0.9.4): run the group's rows as their win10. copies, whose reports must say the guest
    # was Windows 10. The rows and their bodies are the same; only the ids, and so the evidence, differ.
    [ValidateSet('', 'win10')] [string]$RowPrefix = '',
    # ops-vm: the Image-route migration target, smaller than the guest's Windows partition and
    # larger than what it holds.
    [long]$MigrateTargetMiB = 61440
)

$ErrorActionPreference = 'Stop'
# Under pwsh -File a list arrives as one comma-joined string.
$Rows = @($Rows | ForEach-Object { "$_" -split ',' } | Where-Object { $_ })
$Rig = Join-Path $PSScriptRoot 'run_partition_manager_certification_rig.ps1'
. (Join-Path $PSScriptRoot 'partition_manager_row_evidence.ps1')
$Script:MiB = [uint64]1048576

function Get-GroupSsdBytes {
    if ($Group -cne 'ssd-device' -or -not $PinFile -or -not (Test-Path -LiteralPath $PinFile)) { return [uint64]0 }
    $ssd = (Get-Content -LiteralPath $PinFile -Raw | ConvertFrom-Json).PSObject.Properties['ssd']
    if ($null -eq $ssd) { return [uint64]0 }
    return [uint64]"$($ssd.Value.size_bytes)"
}

function Invoke-Rig {
    param([Parameter(Mandatory = $true)] [string]$Action, [hashtable]$More = @{})
    $arguments = @{ Action = $Action; CredFile = $CredFile; Vm = $Vm; EvidenceDir = $EvidenceDir; JobMinutes = $Script:JobMinutes }
    # On the Hyper-V rig, its file names the VM; only a step on a throwaway VM names one.
    if ($RigFile) { $arguments.Remove('Vm') }
    # A step may say more, or say otherwise.
    foreach ($key in $More.Keys) { $arguments[$key] = $More[$key] }
    if ($PcFile) { $arguments.PcFile = $PcFile }
    if ($RigFile) { $arguments.RigFile = $RigFile }
    & pwsh -NoProfile -File $Rig @(ConvertTo-RigArguments -Arguments $arguments)
    if ($LASTEXITCODE -ne 0) { throw "The rig stopped on $Action with exit code $LASTEXITCODE" }
}

function ConvertTo-RigArguments {
    param([hashtable]$Arguments)
    $list = @()
    foreach ($key in $Arguments.Keys) {
        $value = $Arguments[$key]
        if ($value -is [switch] -or $value -is [bool]) {
            if ($value) { $list += "-$key" }
        } elseif ($value -is [array]) {
            $list += "-$key"
            $list += ($value -join ',')
        } else {
            $list += "-$key"
            $list += "$value"
        }
    }
    return $list
}

function Say {
    param([string]$Text)
    "=== [$(Get-Date -Format HH:mm:ss)] $Text"
}

function Get-RowId {
    # A row's id in this run: itself, or its win10. copy. Idempotent.
    param([Parameter(Mandatory = $true)] [string]$Id)
    if (-not $RowPrefix -or $Id.StartsWith("$RowPrefix.")) { return $Id }
    return "$RowPrefix.$($Id.Split('.', 2)[1])"
}

function Assert-RowPassed {
    param([string]$Id)
    $Id = Get-RowId -Id $Id
    $path = Join-Path (Join-Path $EvidenceDir $Id) 'report.json'
    if (-not (Test-Path -LiteralPath $path)) { throw "$Id wrote no report" }
    $report = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    if ("$($report.status)" -cne 'Passed') { throw "$Id failed: $($report.failure)" }
}

function Assert-RowsPassed {
    # In the order they ran: the first that failed is the one named, and the run stops there.
    param([string[]]$Ids)
    foreach ($id in $Ids) { Assert-RowPassed -Id $id }
}

function Get-Proof {
    # A disk started alone, in a VM of its own, seen from inside.
    param([string]$Disk, [string]$Name, [string]$Firmware, [string]$RowDir, [string]$MarkerPath = '', [switch]$ExpectNoBoot)
    $output = Join-Path $RowDir "$Name.json"
    $more = @{ Disk = $Disk; ProofName = "sakcert-$Name"; Firmware = $Firmware; ProofOutput = $output; MarkerPath = $MarkerPath }
    if ($ExpectNoBoot) { $more.ExpectNoBoot = $true }
    # The rig's own output is for reading. Left in this function's output, it would become the result.
    Invoke-Rig -Action 'BootProof' -More $more | ForEach-Object { Write-Host "$_" }
    return (Get-Content -LiteralPath $output -Raw | ConvertFrom-Json)
}

function Invoke-GuestRows {
    param([string[]]$Ids, [hashtable]$More = @{})
    $Ids = @($Ids | ForEach-Object { Get-RowId -Id $_ })
    # The operation-proof group's rows are ops.* rows, which the runner loads only in that mode.
    if ($Group -ceq 'ops-vm') { $More = $More + @{ OperationProof = $true } }
    Invoke-Rig -Action 'Rows' -More (@{ Rows = $Ids } + $More)
}

$Script:OpsBiosDisk = 'cert-bios'
$Script:OpsBiosMiB = 102400
$Script:OpsBiosBuilt = $false
$Script:OpsBiosReady = $false

function Invoke-OpsBiosDisk {
    # The BIOS install the boot-bios group builds (or, with -ReuseBiosDisk, the one an earlier run
    # left), made once for every ops-vm row that needs it. One this group built, it deletes.
    if ($Script:OpsBiosReady) { return }
    if (-not $ReuseBiosDisk) {
        Invoke-Rig -Action 'Off'
        try {
            Invoke-BuildBiosDisk -Disk $Script:OpsBiosDisk -SizeMiB $Script:OpsBiosMiB -ScratchMiB 40960
        } catch {
            # The capture stopped once with DISM exit 225 (Defender), and the records went with the
            # snapshot: read them now, before anything else, while the guest still holds them.
            $why = $_
            try {
                Invoke-Rig -Action 'On'
                Invoke-Rig -Action 'GuestJob' -More @{ JobFile = (Join-Path $PSScriptRoot 'partition_manager_operation_proof_defender_records.ps1'); JobMinutes = 15 }
            } catch { Write-Host "the guest's Defender and DISM records could not be read: $($_.Exception.Message)" } finally { Invoke-Rig -Action 'Off' }
            throw $why
        }
        $Script:OpsBiosBuilt = $true
    }
    $Script:OpsBiosReady = $true
}

function Invoke-OpsInBiosVm {
    <#
    .SYNOPSIS
        Runs an ops row inside a BIOS VM of its own started from the BIOS install: the running BIOS
        Windows' boot repair, which must then start and sign in again; or Migrate OS onto a disk
        attached to it, which must then start alone with BIOS firmware.
    #>
    param([string]$Id)
    Invoke-OpsBiosDisk
    $name = 'sakcert-opsbios'
    $target = 'ops-bios-target'
    # Larger than the source, so the target is the only disk of its size the row can be given.
    $targetMiB = 112640
    Invoke-Rig -Action 'Off'
    Invoke-Rig -Action 'VmCreate' -More @{ Disk = $Script:OpsBiosDisk; ProofName = $name; Firmware = 'bios' }
    try {
        Invoke-Rig -Action 'Deploy' -More @{ Vm = $name; StageDir = $StageDir }
        if ($Id -ceq 'ops.repair-boot-running-bios') {
            Invoke-GuestRows -Ids @($Id) -More @{ Vm = $name }
            Assert-RowPassed -Id $Id
            Invoke-Rig -Action 'Off' -More @{ Vm = $name }
            $signedIn = $true
            $why = ''
            try { Invoke-Rig -Action 'On' -More @{ Vm = $name } } catch { $signedIn = $false; $why = $_.Exception.Message }
            Write-OpsHostCheck -Id $Id -Name 'host: the BIOS VM restarted after the repair and signed in' -Passed $signedIn -Detail $why
            return
        }
        Invoke-Rig -Action 'NewDisk' -More @{ Disk = $target; SizeMiB = $targetMiB }
        try {
            Invoke-Rig -Action 'Off' -More @{ Vm = $name }
            Invoke-Rig -Action 'AttachDisk' -More @{ Vm = $name; Disk = $target; Port = 1 }
            Invoke-Rig -Action 'On' -More @{ Vm = $name }
            Invoke-GuestRows -Ids @($Id) -More @{ Vm = $name; DataDiskBytes = [uint64]$targetMiB * $Script:MiB }
            Assert-RowPassed -Id $Id
            Invoke-Rig -Action 'Off' -More @{ Vm = $name }
            Invoke-Rig -Action 'DetachDisk' -More @{ Vm = $name; Port = 1 }
            $row = Join-Path $EvidenceDir $Id
            $proof = Get-Proof -Disk $target -Name 'migrated-bios' -Firmware 'bios' -RowDir $row -MarkerPath 'C:\SAKCert\source-marker.txt'
            $independent = Get-Content -LiteralPath (Join-Path $row 'independent.json') -Raw | ConvertFrom-Json
            Write-OpsHostCheck -Id $Id -Name 'host: the migrated disk started alone with BIOS firmware and signed in' -Passed ([bool]$proof.reached_sign_in -and "$($proof.firmware)" -eq 'Legacy') -Detail $proof
            Write-OpsHostCheck -Id $Id -Name "host: it is the source's Windows (its marker is there)" -Passed ("$($proof.source_marker)" -ceq "$($independent.source_marker)") -Detail "$($proof.source_marker)"
        } finally {
            Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $target }
        }
    } finally {
        Invoke-Rig -Action 'VmRemove' -More @{ ProofName = $name }
        Invoke-Rig -Action 'On'
    }
}

function Write-OpsHostCheck {
    # What only the host saw, as a check the operation proof's results table reads.
    param([string]$Id, [string]$Name, [bool]$Passed, [object]$Detail)
    $path = Join-Path (Join-Path $EvidenceDir $Id) 'host-checks.json'
    $checks = @(if (Test-Path -LiteralPath $path) { Get-Content -LiteralPath $path -Raw | ConvertFrom-Json })
    $checks += [ordered]@{ name = $Name; passed = $Passed; detail = $Detail }
    [IO.File]::WriteAllText($path, (ConvertTo-Json -InputObject @($checks) -Depth 8))
}

function Invoke-RowsOnThrowawayDisk {
    # A VDI made for these rows, attached the way they need with the VM off, and gone afterwards.
    param([string[]]$Ids, [string]$Disk, [long]$SizeMiB, [string]$DiskBus)
    Invoke-Rig -Action 'NewDisk' -More @{ Disk = $Disk; SizeMiB = $SizeMiB }
    Invoke-Rig -Action 'Off'
    Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $Disk; Port = 2; DiskBus = $DiskBus }
    Invoke-Rig -Action 'On'
    try {
        Invoke-GuestRows -Ids $Ids -More @{ DataDiskBytes = [uint64]$SizeMiB * $Script:MiB }
    } finally {
        Invoke-Rig -Action 'Off'
        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2; DiskBus = $DiskBus }
        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $Disk }
        Invoke-Rig -Action 'On'
    }
    Assert-RowsPassed -Ids $Ids
}

function Invoke-Migration {
    param([string]$Disk, [long]$SizeMiB)
    $bytes = [uint64]$SizeMiB * $Script:MiB
    Invoke-Rig -Action 'NewDisk' -More @{ Disk = $Disk; SizeMiB = $SizeMiB }
    Invoke-Rig -Action 'Off'
    Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $Disk; Port = 2 }
    Invoke-Rig -Action 'On'
    Invoke-GuestRows -Ids @('external.os-migration-reboot') -More @{ DataDiskBytes = $bytes }
    Assert-RowPassed -Id 'external.os-migration-reboot'
    Invoke-Rig -Action 'Off'
    Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
    $row = Join-Path $EvidenceDir (Get-RowId -Id 'external.os-migration-reboot')
    $proof = Get-Proof -Disk $Disk -Name 'migrated' -Firmware 'efi' -RowDir $row -MarkerPath 'C:\SAKCert\source-marker.txt'
    $independent = Get-Content -LiteralPath (Join-Path $row 'independent.json') -Raw | ConvertFrom-Json
    $proof | Add-Member -NotePropertyName source_marker_present -NotePropertyValue ("$($proof.source_marker)" -ceq "$($independent.source_marker)") -Force
    Add-PmRowHostEvidence -RowDir $row -Values @{ boot = $proof } -ExtraFiles @('migrated.json')
}

function Invoke-BootRepairRow {
    <#
    .SYNOPSIS
        Proves a Windows disk starts, breaks it, proves it no longer starts, repairs it through the
        app from another Windows, and proves it starts again.
    #>
    param([string]$Id, [string]$Disk, [uint64]$Bytes, [string]$Firmware)
    $Id = Get-RowId -Id $Id
    $row = Join-Path $EvidenceDir $Id
    New-Item -ItemType Directory -Force -Path $row | Out-Null
    $hold = Join-Path ([IO.Path]::GetTempPath()) "sakcert-proofs-$PID"
    New-Item -ItemType Directory -Force -Path $hold | Out-Null
    Say "$Id : it starts as it is"
    $before = Get-Proof -Disk $Disk -Name "$Firmware-before" -Firmware $Firmware -RowDir $hold
    Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $Disk; Port = 2 }
    Invoke-Rig -Action 'On'
    Say "$Id : break it"
    Invoke-GuestRows -Ids @($Id) -More @{ Phase = 'break'; DataDiskBytes = $Bytes }
    Invoke-Rig -Action 'Off'
    Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
    Say "$Id : it must not start"
    $broken = Get-Proof -Disk $Disk -Name "$Firmware-broken" -Firmware $Firmware -RowDir $hold -ExpectNoBoot
    Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $Disk; Port = 2 }
    Invoke-Rig -Action 'On'
    Say "$Id : repair it through the app"
    Invoke-GuestRows -Ids @($Id) -More @{ Phase = 'repair'; DataDiskBytes = $Bytes }
    Assert-RowPassed -Id $Id
    Invoke-Rig -Action 'Off'
    Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
    Say "$Id : it starts again"
    $after = Get-Proof -Disk $Disk -Name "$Firmware-after" -Firmware $Firmware -RowDir $hold
    Copy-Item -LiteralPath (Join-Path $hold "$Firmware-before.json"), (Join-Path $hold "$Firmware-broken.json"), (Join-Path $hold "$Firmware-after.json") -Destination $row
    Add-PmRowHostEvidence -RowDir $row -Values @{ boot_before = $before; boot_broken = $broken; boot_after = $after } `
        -ExtraFiles @("$Firmware-before.json", "$Firmware-broken.json", "$Firmware-after.json")
    Remove-Item -LiteralPath $hold -Recurse -Force
}

function Invoke-SystemMbr2Gpt {
    # The row runs inside the VM that boots from the disk it converts. Only the host can then turn
    # on EFI, which is the moment that says whether the conversion left a Windows that starts.
    param([string]$Disk)
    $id = Get-RowId -Id 'external.system-mbr2gpt'
    $name = 'sakcert-mbr2gpt'
    Invoke-Rig -Action 'VmCreate' -More @{ Disk = $Disk; ProofName = $name; Firmware = 'bios' }
    try {
        Invoke-Rig -Action 'Deploy' -More @{ Vm = $name; StageDir = $StageDir }
        Invoke-Rig -Action 'Rows' -More @{ Vm = $name; Rows = @($id) }
        Assert-RowPassed -Id $id
        Invoke-Rig -Action 'Off' -More @{ Vm = $name }
        Invoke-Rig -Action 'VmFirmware' -More @{ ProofName = $name; Firmware = 'efi' }
        $row = Join-Path $EvidenceDir $id
        $output = Join-Path $row 'boot-after-conversion.json'
        Invoke-Rig -Action 'VmFacts' -More @{ ProofName = $name; ProofOutput = $output }
        $facts = Get-Content -LiteralPath $output -Raw | ConvertFrom-Json
        Add-PmRowHostEvidence -RowDir $row -Values @{ boot = $facts } -ExtraFiles @('boot-after-conversion.json')
    } finally {
        Invoke-Rig -Action 'VmRemove' -More @{ ProofName = $name }
    }
}

function Invoke-BuildBiosDisk {
    # The source is a clone of the VM's own system disk, made with the VM off: an offline copy that
    # nothing in the guest can delete mid-capture, as System Restore deleted the shadow copy it was.
    param([string]$Disk, [long]$SizeMiB, [long]$ScratchMiB)
    $job = Join-Path ([IO.Path]::GetTempPath()) "sakcert-bios-$PID.ps1"
    [IO.File]::WriteAllText($job, "& 'C:\SAKCert\scripts\partition_manager_certification_bios_fixture.ps1' -TargetBytes $([uint64]$SizeMiB * $Script:MiB) -ScratchBytes $([uint64]$ScratchMiB * $Script:MiB)`n")
    $failure = $null
    try {
        Invoke-Rig -Action 'NewDisk' -More @{ Disk = $Disk; SizeMiB = $SizeMiB }
        Invoke-Rig -Action 'NewDisk' -More @{ Disk = "$Disk-scratch"; SizeMiB = $ScratchMiB }
        Invoke-Rig -Action 'Off'
        Invoke-Rig -Action 'CloneSystemDisk' -More @{ Disk = "$Disk-source" }
        Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $Disk; Port = 2 }
        Invoke-Rig -Action 'AttachDisk' -More @{ Disk = "$Disk-scratch"; Port = 3 }
        Invoke-Rig -Action 'AttachDisk' -More @{ Disk = "$Disk-source"; Port = 4 }
        Invoke-Rig -Action 'On'
        Invoke-Rig -Action 'GuestJob' -More @{ JobFile = $job; JobMinutes = 180 }
    } catch {
        $failure = $_
    } finally {
        Remove-Item -LiteralPath $job -ErrorAction Ignore
        Invoke-Rig -Action 'Off'
        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 3 }
        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 4 }
        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = "$Disk-scratch" }
        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = "$Disk-source" }
    }
    # A BIOS install that was not built is no disk to start: it goes, and the group stops here.
    if ($null -ne $failure) {
        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $Disk }
        throw "The BIOS install was not built: $($failure.Exception.Message)"
    }
}

$VhdRows = @('vhd.create-format-resize-delete', 'vhd.fat32-to-ntfs', 'vhd.quick-partition', 'vhd.quick-partition-custom',
    'vhd.quick-partition-mbr', 'vhd.adjacent-extend', 'vhd.recovered-partition-restore', 'vhd.empty-style-conversion',
    'vhd.image-clone', 'vhd.image-restore', 'vhd.partition-clone-region')
$DataRows = @('external.file-level-data-recovery', 'external.bitlocker', 'external.bitlocker-mutation', 'external.allocate-free-space',
    'external.partition-move', 'external.cluster-size-change', 'external.primary-logical-conversion',
    'external.volume-serial-number')

if ($PcFile -and @('ssd-device', 'sanitize-device', 'hdd-device', 'data-device') -cnotcontains $Group) { throw "The group $Group runs on the VM rig. Only the device groups run on a physical PC" }
if ($Group -clike '*-device' -and -not $PinFile) { throw "The group $Group needs -PinFile" }
# After the checks above, so a device group with no pins is told that first.
$Script:JobMinutes = if ($RowMinutes -gt 0) { $RowMinutes } else { Get-PmGroupJobMinutes -Group $Group -SsdBytes (Get-GroupSsdBytes) }
New-Item -ItemType Directory -Force -Path $EvidenceDir | Out-Null
switch ($Group) {
    'vhd' {
        # The Windows 10 rig has no clear-disk-wipe copy: Hyper-V shows every rig disk as thin, and the app
        # rightly refuses Wipe Disk's full format there.
        $wanted = if ($Rows.Count) { $Rows } elseif ($RowPrefix) { $VhdRows } else { $VhdRows + 'vhd.clear-disk-wipe' }
        $onVhd = @($wanted | Where-Object { $_ -cne 'vhd.clear-disk-wipe' })
        if ($onVhd.Count) {
            Invoke-GuestRows -Ids $onVhd
            Assert-RowsPassed -Ids $onVhd
        }
        if ($wanted -ccontains 'vhd.clear-disk-wipe') {
            Invoke-RowsOnThrowawayDisk -Ids @('vhd.clear-disk-wipe') -Disk 'cert-wipe' -SizeMiB 1024 -DiskBus 'Sata'
        }
    }
    'data' {
        $wanted = if ($Rows.Count) { $Rows } else { $DataRows + 'external.dynamic-to-basic' }
        $onVhd = @($wanted | Where-Object { $_ -cne 'external.dynamic-to-basic' })
        if ($onVhd.Count) {
            Invoke-GuestRows -Ids $onVhd
            Assert-RowsPassed -Ids $onVhd
        }
        if ($wanted -ccontains 'external.dynamic-to-basic') {
            Invoke-RowsOnThrowawayDisk -Ids @('external.dynamic-to-basic') -Disk 'cert-dynamic' -SizeMiB 1024 -DiskBus 'Sata'
        }
    }
    'boot-uefi' {
        $disk = 'cert-uefi'
        Say 'OS migration, through the app'
        Invoke-Migration -Disk $disk -SizeMiB 327680
        Say 'UEFI boot repair of what it wrote'
        Invoke-BootRepairRow -Id 'external.boot-repair-uefi' -Disk $disk -Bytes ([uint64]327680 * $Script:MiB) -Firmware 'efi'
        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $disk }
    }
    'boot-bios' {
        $disk = 'cert-bios'
        if ($ReuseBiosDisk) {
            Say 'The BIOS install an earlier trial built'
        } else {
            Say 'A BIOS install to start from'
            Invoke-BuildBiosDisk -Disk $disk -SizeMiB 102400 -ScratchMiB 40960
        }
        Say 'BIOS boot repair'
        Invoke-BootRepairRow -Id 'external.boot-repair-bios' -Disk $disk -Bytes ([uint64]102400 * $Script:MiB) -Firmware 'bios'
        Say 'System MBR to GPT, on the Windows that disk runs'
        Invoke-SystemMbr2Gpt -Disk $disk
        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $disk }
    }
    'ssd-virtual' {
        Invoke-RowsOnThrowawayDisk -Ids $(if ($Rows.Count) { $Rows } else { @('external.ssd-retrim', 'external.ssd-secure-erase', 'external.hardware-wipe') }) `
            -Disk 'cert-ssd' -SizeMiB 8192 -DiskBus 'SataSolidState'
    }
    'sata-virtual' {
        $all = if ($Rows.Count) { $Rows } else {
            @('sata.ssd-retrim', 'sata.ssd-secure-erase', 'sata.hardware-wipe', 'sata.allocate-free-space',
                'sata.partition-move', 'sata.cluster-size-change', 'sata.volume-serial-number')
        }
        $solid = @($all | Where-Object { $_ -cin 'sata.ssd-retrim', 'sata.ssd-secure-erase', 'sata.hardware-wipe' })
        $plain = @($all | Where-Object { $solid -cnotcontains $_ })
        if ($solid.Count) { Invoke-RowsOnThrowawayDisk -Ids $solid -Disk 'cert-sata-ssd' -SizeMiB 8192 -DiskBus 'SataSolidState' }
        if ($plain.Count) { Invoke-RowsOnThrowawayDisk -Ids $plain -Disk 'cert-sata' -SizeMiB 8192 -DiskBus 'Sata' }
    }
    'usb-virtual' {
        Invoke-RowsOnThrowawayDisk -Ids $(if ($Rows.Count) { $Rows } else { @('external.usb-removable') }) -Disk 'cert-usb' -SizeMiB 8192 -DiskBus 'Usb'
    }
    'ssd-device' {
        $ids = if ($Rows.Count) { $Rows } else { @('external.ssd-retrim', 'external.ssd-secure-erase', 'external.hardware-wipe') }
        Invoke-GuestRows -Ids $ids -More @{ PinFile = $PinFile }
        Assert-RowsPassed -Ids $ids
    }
    'sanitize-device' {
        # The refusal first: if the live row failed, the drive must already have shown it refuses.
        $ids = if ($Rows.Count) { $Rows } else { @('sanitize.refused-mounted', 'sanitize.block-erase') }
        Invoke-GuestRows -Ids $ids -More @{ PinFile = $PinFile }
        Assert-RowsPassed -Ids $ids
    }
    'hdd-device' {
        $ids = if ($Rows.Count) { $Rows } else { @('external.usb-removable', 'external.hdd-defrag-execution') }
        Invoke-GuestRows -Ids $ids -More @{ PinFile = $PinFile }
        Assert-RowsPassed -Ids $ids
    }
    'ops-vm' {
        $wanted = if ($Rows.Count) { $Rows } else { @('ops.dynamic-to-basic', 'ops.restore-point', 'ops.repair-boot-running-uefi', 'ops.migrate-image-route') }
        # Each row is its own finding: one that fails does not stop the others.
        $failed = @()
        foreach ($id in $wanted) {
            Say "operation proof: $id"
            try {
            switch ($id) {
                'ops.dynamic-to-basic' { Invoke-RowsOnThrowawayDisk -Ids @($id) -Disk 'ops-dynamic' -SizeMiB 1024 -DiskBus 'Sata' }
                'ops.restore-point' { Invoke-GuestRows -Ids @($id); Assert-RowPassed -Id $id }
                'ops.repair-boot-running-uefi' {
                    Invoke-GuestRows -Ids @($id)
                    Assert-RowPassed -Id $id
                    # The repaired Windows is the one this VM runs: it must start and sign in again.
                    Invoke-Rig -Action 'Off'
                    $signedIn = $true
                    $why = ''
                    try { Invoke-Rig -Action 'On' } catch { $signedIn = $false; $why = $_.Exception.Message }
                    Write-OpsHostCheck -Id $id -Name 'host: the VM restarted after the repair and signed in' -Passed $signedIn -Detail $why
                }
                'ops.migrate-image-route' {
                    $disk = 'ops-image-route'
                    Invoke-Rig -Action 'NewDisk' -More @{ Disk = $disk; SizeMiB = $MigrateTargetMiB }
                    Invoke-Rig -Action 'Off'
                    Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $disk; Port = 2 }
                    Invoke-Rig -Action 'On'
                    try {
                        Invoke-GuestRows -Ids @($id) -More @{ DataDiskBytes = [uint64]$MigrateTargetMiB * $Script:MiB }
                        Assert-RowPassed -Id $id
                        Invoke-Rig -Action 'Off'
                        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
                        $row = Join-Path $EvidenceDir $id
                        $proof = Get-Proof -Disk $disk -Name 'migrated' -Firmware 'efi' -RowDir $row -MarkerPath 'C:\SAKCert\source-marker.txt'
                        $independent = Get-Content -LiteralPath (Join-Path $row 'independent.json') -Raw | ConvertFrom-Json
                        Write-OpsHostCheck -Id $id -Name 'host: the migrated disk started alone and signed in' -Passed ([bool]$proof.reached_sign_in) -Detail $proof
                        Write-OpsHostCheck -Id $id -Name "host: it is the source's Windows (its marker is there)" -Passed ("$($proof.source_marker)" -ceq "$($independent.source_marker)") -Detail "$($proof.source_marker)"
                    } finally {
                        Invoke-Rig -Action 'Off'
                        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
                        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $disk }
                        Invoke-Rig -Action 'On'
                    }
                }
                'ops.migrate-image-shadow-full' {
                    # F23: the Image route's capture loses its snapshot (the row fills C:'s shadow
                    # storage) and must stop with S.A.K.'s account. The target is not started: it is
                    # not meant to hold a Windows.
                    $disk = 'ops-image-shadow'
                    Invoke-Rig -Action 'NewDisk' -More @{ Disk = $disk; SizeMiB = $MigrateTargetMiB }
                    Invoke-Rig -Action 'Off'
                    Invoke-Rig -Action 'AttachDisk' -More @{ Disk = $disk; Port = 2 }
                    Invoke-Rig -Action 'On'
                    try {
                        Invoke-GuestRows -Ids @($id) -More @{ DataDiskBytes = [uint64]$MigrateTargetMiB * $Script:MiB }
                        Assert-RowPassed -Id $id
                    } finally {
                        Invoke-Rig -Action 'Off'
                        Invoke-Rig -Action 'DetachDisk' -More @{ Port = 2 }
                        Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $disk }
                        Invoke-Rig -Action 'On'
                    }
                }
                'ops.repair-boot-attached-bios-no-active' {
                    Invoke-OpsBiosDisk
                    Invoke-Rig -Action 'Off'
                    try {
                        Invoke-BootRepairRow -Id $id -Disk $Script:OpsBiosDisk -Bytes ([uint64]$Script:OpsBiosMiB * $Script:MiB) -Firmware 'bios'
                        $independent = Get-Content -LiteralPath (Join-Path (Join-Path $EvidenceDir $id) 'independent.json') -Raw | ConvertFrom-Json
                        Write-OpsHostCheck -Id $id -Name 'host: the disk started before the break' -Passed ([bool]$independent.boot_before.reached_sign_in) -Detail $independent.boot_before
                        Write-OpsHostCheck -Id $id -Name 'host: after the break it did not start' -Passed (-not [bool]$independent.boot_broken.reached_sign_in) -Detail $independent.boot_broken
                        Write-OpsHostCheck -Id $id -Name 'host: after the repair it started and signed in' -Passed ([bool]$independent.boot_after.reached_sign_in) -Detail $independent.boot_after
                    } finally { Invoke-Rig -Action 'On' }
                }
                'ops.repair-boot-running-bios' { Invoke-OpsInBiosVm -Id $id }
                'ops.migrate-mbr-bios' { Invoke-OpsInBiosVm -Id $id }
                default { throw "$id is not an ops-vm row" }
            }
            } catch { $failed += $id; Say "FAILED $id : $($_.Exception.Message)" }
        }
        if ($Script:OpsBiosBuilt) { Invoke-Rig -Action 'DeleteDisk' -More @{ Disk = $Script:OpsBiosDisk } }
        if ($failed.Count) { throw "Operation-proof rows failed: $($failed -join ', ')" }
    }
    'data-device' {
        $ids = if ($Rows.Count) { $Rows } else { @('external.allocate-free-space', 'external.partition-move', 'external.cluster-size-change', 'external.volume-serial-number') }
        Invoke-GuestRows -Ids $ids -More @{ PinFile = $PinFile; DataRowsOnDevice = $true }
        Assert-RowsPassed -Ids $ids
    }
}
Say "$Group done"
