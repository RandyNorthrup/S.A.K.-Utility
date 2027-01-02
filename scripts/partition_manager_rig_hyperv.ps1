# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    The certification rig's Hyper-V backend (v0.9.4): a rig VM on a Windows host reached over ssh.

.DESCRIPTION
    run_partition_manager_certification_rig.ps1 drives VirtualBox on the macOS rig. With -RigFile naming a
    Hyper-V rig, the same actions go to a Windows host instead: Hyper-V's own cmdlets there for the VM, its
    checkpoints and its disks, and PowerShell Direct (Invoke-Command -VMName) for the guest. The guest side,
    the rows and their evidence are the same scripts either way.

    The rig file (JSON) names the host (an ssh alias), the VM, the folder on the host that holds the rig's
    disks, and the host-side file with the guest account. That file is the host's alone: its password never
    crosses this PC's command lines or logs.

        { "hypervisor": "hyperv", "host": "testpc1", "vm": "sak-l8-win10", "root": "C:\\SakL8",
          "cred_file": "C:\\SakL8\\rig-cred.json", "host_guard": "PATIO01" }

    Every host script starts by checking the host's computer name against host_guard, so a wrong ssh alias
    stops before anything changes.
    No Set-StrictMode here: the rig script dot-sources this file, and strict mode would follow into it
    (its PC-file checks read fields that may be missing, to name them).
#>

# Rig disks up to this size are fixed VHDX; see NewDisk.
$Script:HvFixedDiskMaxMiB = 16384
# The least free space a step may leave on the host's rig drive (owner, 2026-11-16): testpc1's C: is
# also the owner's own Windows, so a step that would go under it is refused before it writes anything.
$Script:HvFloorGiB = 10
# The rig checkpoint a system-disk clone hangs from: frozen while the clone exists, removed after it.
$Script:HvFrozenCheckpoint = 'sakcert-frozen'

function Get-HvRoomCheck {
    <#
    .SYNOPSIS
        Host-side PowerShell that defines Assert-HvRoom <step> <bytes>. It refuses the step when the
        rig drive's free space, less what the step needs and less what the rig's dynamic disks may still
        grow by, would go under the floor. A dynamic disk may grow to the size of the rig's own Windows
        (a copy of it is the most any boot-group disk holds), a clone by 1 GiB.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig)
    $vm = ConvertTo-HvQuoted "$($Rig.vm)"
    $disks = ConvertTo-HvQuoted "$($Rig.root)\disks"
    $drive = ConvertTo-HvQuoted ("$($Rig.root)".Substring(0, 1))
    return @"
function Get-HvChainBytes {
    `$drive = Get-VMHardDiskDrive -VMName $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 0
    `$sum = [long]0
    `$path = `$drive.Path
    while (`$path) { `$vhd = Get-VHD -Path `$path; `$sum += [long]`$vhd.FileSize; `$path = `$vhd.ParentPath }
    return `$sum
}
function Assert-HvRoom {
    param([string]`$Step, [long]`$Need)
    `$expect = Get-HvChainBytes
    `$promised = [long]0
    if (Test-Path -LiteralPath $disks) {
        foreach (`$file in @(Get-ChildItem -LiteralPath $disks -Filter '*.vhdx' -File)) {
            `$vhd = Get-VHD -Path `$file.FullName
            if ("`$(`$vhd.VhdType)" -eq 'Dynamic') { `$promised += [Math]::Max([long]0, [Math]::Min([long]`$vhd.Size, `$expect) - [long]`$vhd.FileSize) }
            elseif ("`$(`$vhd.VhdType)" -eq 'Differencing') { `$promised += [Math]::Max([long]0, [long]1GB - [long]`$vhd.FileSize) }
        }
    }
    `$free = [long](Get-PSDrive -Name $drive).Free
    `$left = `$free - `$Need - `$promised
    if (`$left -lt [long]$($Script:HvFloorGiB) * 1GB) {
        throw ('Refused: ' + `$Step + ' would leave ' + [Math]::Round(`$left / 1GB, 1) + ' GB free on the host (' + [Math]::Round(`$free / 1GB, 1) + ' GB free now, ' +
            [Math]::Round(`$Need / 1GB, 1) + ' GB for this step, ' + [Math]::Round(`$promised / 1GB, 1) + ' GB the rig disks may still grow by); the floor is $($Script:HvFloorGiB) GB. Nothing was written.')
    }
    'room: ' + `$Step + ' leaves ' + [Math]::Round(`$left / 1GB, 1) + ' GB free'
}
"@
}

function Get-HvFrozenCleanup {
    <#
    .SYNOPSIS
        Host-side PowerShell that defines Remove-HvFrozenCheckpoint -Parent <file>: once no rig disk
        hangs from that file any more, the frozen checkpoint is removed (room-checked: Hyper-V merges the
        rig's own changes since the freeze into its chain) and the merge is waited for.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig)
    $vm = ConvertTo-HvQuoted "$($Rig.vm)"
    $disks = ConvertTo-HvQuoted "$($Rig.root)\disks"
    $frozen = ConvertTo-HvQuoted $Script:HvFrozenCheckpoint
    return @"
function Test-HvMerging { return ("`$((Get-VM -Name $vm).Status)" -match 'Merg') }
function Remove-HvFrozenCheckpoint {
    param([string]`$Parent, [int]`$WaitMinutes = 30)
    `$checkpoint = Get-VMCheckpoint -VMName $vm -Name $frozen -ErrorAction SilentlyContinue
    if (-not `$checkpoint) { return }
    foreach (`$file in @(Get-ChildItem -LiteralPath $disks -Filter '*.vhdx' -File -ErrorAction SilentlyContinue)) {
        if ("`$((Get-VHD -Path `$file.FullName).ParentPath)" -ieq `$Parent) { 'the frozen checkpoint stays: ' + `$file.Name + ' still hangs from it'; return }
    }
    Assert-HvRoom -Step 'removing the frozen rig checkpoint (a merge of the rig''s own changes)' -Need ([long](Get-VHD -Path `$Parent).FileSize)
    Remove-VMCheckpoint -VMCheckpoint `$checkpoint -Confirm:`$false
    # Hyper-V keeps one of the two files it merges, under either name: the merge is over when the VM
    # no longer says it is merging and the checkpoint is gone.
    `$deadline = (Get-Date).AddMinutes(`$WaitMinutes)
    while (((Test-HvMerging) -or (Get-VMCheckpoint -VMName $vm -Name $frozen -ErrorAction SilentlyContinue)) -and (Get-Date) -lt `$deadline) { Start-Sleep -Seconds 5 }
    if ((Test-HvMerging) -or (Get-VMCheckpoint -VMName $vm -Name $frozen -ErrorAction SilentlyContinue)) { throw ('The frozen checkpoint was asked to go, and it or its merge was still there after ' + `$WaitMinutes + ' minutes') }
    'frozen checkpoint removed'
}
"@
}

function Assert-HvHostRoom {
    # The room check alone, before a step whose writes land in disks already counted (a capture, a migration).
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Step, [long]$NeedBytes = 0)
    return Invoke-HvHost -Rig $Rig -Script ((Get-HvRoomCheck -Rig $Rig) + "`nAssert-HvRoom -Step $(ConvertTo-HvQuoted $Step) -Need $NeedBytes")
}

function Read-HvRig {
    param([Parameter(Mandatory = $true)] [string]$Path)
    $rig = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
    if ("$($rig.hypervisor)" -cne 'hyperv') { throw "$Path is not a Hyper-V rig file" }
    foreach ($field in 'host', 'vm', 'root', 'cred_file', 'host_guard') {
        if ([string]::IsNullOrWhiteSpace("$($rig.$field)")) { throw "The rig file names no $field" }
    }
    if ("$($rig.host)" -notmatch '^[A-Za-z0-9._-]+$') { throw 'The rig host is not a plain ssh alias' }
    if ("$($rig.vm)" -notmatch '^[A-Za-z0-9._-]+$') { throw 'The rig VM name is not a plain name' }
    # As for a PC file: the names evidence must never carry, the host's own among them (and the guest's,
    # which a signed-in account shows before the user name). Selection denies them.
    $deny = $rig.PSObject.Properties['deny_names']
    $names = if ($null -ne $deny) { @($deny.Value | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) } else { @() }
    if (@($names | Where-Object { $_ -ieq "$($rig.host_guard)" }).Count -eq 0) {
        throw "The rig file's deny_names does not list $($rig.host_guard), the host's own computer name: its evidence could carry it. Add it to deny_names"
    }
    return $rig
}

function ConvertTo-HvQuoted {
    # A PowerShell single-quoted string literal.
    param([AllowEmptyString()] [string]$Text)
    return "'" + $Text.Replace("'", "''") + "'"
}

# Above this many characters of -EncodedCommand, a host script goes on stdin instead (cmd.exe's 8191 limit).
$Script:HvCommandLineMax = 7000
# Reads a base64 UTF-8 script from stdin and runs it. Fixed, so the command line stays short.
$Script:HvStdinDecoder = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes(
        '$s = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String([Console]::In.ReadToEnd().Trim())); Invoke-Expression $s'))

function Invoke-HvHost {
    <#
    .SYNOPSIS
        Runs PowerShell on the Hyper-V host. Fails on any error there, with what it printed.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Script)
    $prelude = "`$ProgressPreference='SilentlyContinue';`$ErrorActionPreference='Stop';" +
        "if (`$env:COMPUTERNAME -cne $(ConvertTo-HvQuoted "$($Rig.host_guard)")) { throw ('This is ' + `$env:COMPUTERNAME + ', not the rig host') };"
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($prelude + $Script))
    $ssh = @('-o', 'ConnectTimeout=15', '-o', 'BatchMode=yes', '-o', 'ServerAliveInterval=30', "$($Rig.host)")
    if ($encoded.Length -le $Script:HvCommandLineMax) {
        $output = & ssh -n @ssh "powershell -NoProfile -NonInteractive -EncodedCommand $encoded" 2>&1
    } else {
        # Windows' OpenSSH runs the command through cmd.exe, whose line stops at 8191 characters: a cut
        # script fails to parse. A long one goes on stdin, read by a short fixed decoder.
        $output = ([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($prelude + $Script))) | & ssh @ssh "powershell -NoProfile -NonInteractive -EncodedCommand $Script:HvStdinDecoder" 2>&1
    }
    $code = $LASTEXITCODE
    # OpenSSH's notice about key exchange is not output of the script.
    $text = @($output | ForEach-Object { "$_" } | Where-Object { $_ -notmatch 'post-quantum|store now, decrypt later|server may need to be upgraded' })
    if ($code -ne 0) { throw "The command on $($Rig.host) failed with exit code ${code}: $($text -join ' | ')" }
    return $text
}

function Get-HvCredentialLine {
    param([Parameter(Mandatory = $true)] [object]$Rig)
    return "`$hvc = Get-Content -LiteralPath $(ConvertTo-HvQuoted "$($Rig.cred_file)") -Raw | ConvertFrom-Json;" +
        "`$cred = [pscredential]::new(`$hvc.user, (ConvertTo-SecureString `$hvc.pass -AsPlainText -Force));"
}

function Invoke-HvGuestPS {
    <#
    .SYNOPSIS
        Runs PowerShell in a VM on the host through PowerShell Direct, as the rig's account. Its output, as text.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Code, [string]$VmName = '', [int]$TimeoutMs = 600000)
    $name = if ($VmName) { $VmName } else { "$($Rig.vm)" }
    $guest = "`$ProgressPreference='SilentlyContinue';`$ErrorActionPreference='Stop';" + $Code
    $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($guest))
    $seconds = [Math]::Max(30, [int]($TimeoutMs / 1000))
    return Invoke-HvHost -Rig $Rig -Script ((Get-HvCredentialLine -Rig $Rig) +
        "`$code = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('$b64'));" +
        "`$job = Invoke-Command -VMName $(ConvertTo-HvQuoted $name) -Credential `$cred -ScriptBlock ([scriptblock]::Create(`$code)) -AsJob;" +
        "if (-not (Wait-Job -Job `$job -Timeout $seconds)) { Stop-Job -Job `$job; throw 'The guest command ran past $seconds s' };" +
        "Receive-Job -Job `$job -ErrorAction Stop | ForEach-Object { `"`$_`" }")
}

function Send-HvToGuest {
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string[]]$LocalPaths, [Parameter(Mandatory = $true)] [string]$GuestFolder, [string]$VmName = '')
    $name = if ($VmName) { $VmName } else { "$($Rig.vm)" }
    $push = "$($Rig.root)\push"
    Invoke-HvHost -Rig $Rig -Script "New-Item -ItemType Directory -Force -Path $(ConvertTo-HvQuoted $push) | Out-Null; Get-ChildItem -LiteralPath $(ConvertTo-HvQuoted $push) -File | Remove-Item -Force" | Out-Null
    $target = "$($Rig.host):" + ($push -replace '\\', '/') + '/'
    & scp -q -o ConnectTimeout=15 -o BatchMode=yes @LocalPaths $target 2>&1 | Where-Object { "$_" -notmatch 'post-quantum|store now, decrypt later|server may need to be upgraded' }
    if ($LASTEXITCODE -ne 0) { throw "scp to $($Rig.host) failed with exit code $LASTEXITCODE" }
    $leaves = ($LocalPaths | ForEach-Object { ConvertTo-HvQuoted (Split-Path -Leaf $_) }) -join ','
    Invoke-HvHost -Rig $Rig -Script ((Get-HvCredentialLine -Rig $Rig) +
        "`$s = New-PSSession -VMName $(ConvertTo-HvQuoted $name) -Credential `$cred;" +
        "try { Invoke-Command -Session `$s -ScriptBlock { param(`$f) New-Item -ItemType Directory -Force -Path `$f | Out-Null } -ArgumentList $(ConvertTo-HvQuoted $GuestFolder);" +
        "foreach (`$leaf in @($leaves)) { Copy-Item -LiteralPath (Join-Path $(ConvertTo-HvQuoted $push) `$leaf) -Destination $(ConvertTo-HvQuoted ($GuestFolder.TrimEnd('\') + '\')) -ToSession `$s -Force } }" +
        "finally { Remove-PSSession `$s; Get-ChildItem -LiteralPath $(ConvertTo-HvQuoted $push) -File | Remove-Item -Force }") | Out-Null
}

function Get-HvFromGuest {
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$GuestPath, [Parameter(Mandatory = $true)] [string]$LocalFolder, [string]$VmName = '')
    $name = if ($VmName) { $VmName } else { "$($Rig.vm)" }
    $pull = "$($Rig.root)\pull"
    $leaf = Split-Path -Leaf $GuestPath
    Invoke-HvHost -Rig $Rig -Script ((Get-HvCredentialLine -Rig $Rig) +
        "New-Item -ItemType Directory -Force -Path $(ConvertTo-HvQuoted $pull) | Out-Null; Get-ChildItem -LiteralPath $(ConvertTo-HvQuoted $pull) -File | Remove-Item -Force;" +
        "`$s = New-PSSession -VMName $(ConvertTo-HvQuoted $name) -Credential `$cred;" +
        "try { Copy-Item -LiteralPath $(ConvertTo-HvQuoted $GuestPath) -Destination $(ConvertTo-HvQuoted ($pull + '\')) -FromSession `$s -Force } finally { Remove-PSSession `$s }") | Out-Null
    & scp -q -o ConnectTimeout=15 -o BatchMode=yes ("$($Rig.host):" + ($pull -replace '\\', '/') + "/$leaf") $LocalFolder 2>&1 | Where-Object { "$_" -notmatch 'post-quantum|store now, decrypt later|server may need to be upgraded' }
    if ($LASTEXITCODE -ne 0) { throw "scp back of $leaf failed with exit code $LASTEXITCODE" }
    Invoke-HvHost -Rig $Rig -Script "Remove-Item -LiteralPath $(ConvertTo-HvQuoted "$pull\$leaf") -Force" | Out-Null
}

function Get-HvVmState {
    # In VirtualBox's words, which the rest of the rig compares against: poweroff, running, saved, paused.
    param([Parameter(Mandatory = $true)] [object]$Rig, [string]$VmName = '')
    $name = if ($VmName) { $VmName } else { "$($Rig.vm)" }
    $state = (Invoke-HvHost -Rig $Rig -Script "(Get-VM -Name $(ConvertTo-HvQuoted $name)).State.ToString()") -join ''
    switch -CaseSensitive ($state.Trim()) {
        'Off' { return 'poweroff' }
        'Running' { return 'running' }
        'Saved' { return 'saved' }
        'Paused' { return 'paused' }
        default { return $state.Trim().ToLowerInvariant() }
    }
}

function Start-HvVm {
    # Starts the VM and waits until its account has signed itself in (the rig VMs sign in on their own).
    param([Parameter(Mandatory = $true)] [object]$Rig, [string]$VmName = '', [int]$Minutes = 10)
    $name = if ($VmName) { $VmName } else { "$($Rig.vm)" }
    Invoke-HvHost -Rig $Rig -Script "if ((Get-VM -Name $(ConvertTo-HvQuoted $name)).State -ne 'Running') { Start-VM -Name $(ConvertTo-HvQuoted $name) }; 'VM `"$name`" started'"
    $deadline = (Get-Date).AddMinutes($Minutes)
    $user = ''
    while ((Get-Date) -lt $deadline -and -not $user) {
        Start-Sleep -Seconds 15
        try { $user = (Invoke-HvGuestPS -Rig $Rig -VmName $name -TimeoutMs 60000 -Code "`$u = `"`$((Get-CimInstance Win32_ComputerSystem).UserName)`"; if (`$u -and (Get-Process explorer -ErrorAction SilentlyContinue)) { `$u }") -join '' } catch { $user = '' }
    }
    if (-not $user) { throw "$name did not sign in within $Minutes minutes" }
    "signed in: $user"
}

function Stop-HvVm {
    param([Parameter(Mandatory = $true)] [object]$Rig, [string]$VmName = '')
    $name = if ($VmName) { $VmName } else { "$($Rig.vm)" }
    Invoke-HvHost -Rig $Rig -Script (
        "`$vm = Get-VM -Name $(ConvertTo-HvQuoted $name);" +
        "if (`$vm.State -eq 'Running') { try { Stop-VM -VM `$vm -Force -ErrorAction Stop } catch { 'shut-down request: ' + `$_.Exception.Message; Stop-VM -VM `$vm -TurnOff -Force } };" +
        "'state: ' + (Get-VM -Name $(ConvertTo-HvQuoted $name)).State")
}

function Invoke-HvDiskAction {
    <#
    .SYNOPSIS
        The rig's disk actions on Hyper-V: VHDX files under <root>\disks, on the VM's SCSI controller.
        A "port" is the SCSI location; the system disk is location 0 and is never touched here.
    #>
    param(
        [Parameter(Mandatory = $true)] [object]$Rig,
        [Parameter(Mandatory = $true)] [ValidateSet('NewDisk', 'AttachDisk', 'DetachDisk', 'DeleteDisk')] [string]$Action,
        [string]$Disk = '', [long]$SizeMiB = 0, [int]$Port = 2, [string]$DiskBus = 'Sata', [string]$VmName = ''
    )
    if ($Action -cne 'DetachDisk' -and $Disk -notmatch '^[a-z0-9-]+$') { throw 'A disk name is lowercase letters, digits and dashes' }
    if ($Port -lt 1 -or $Port -gt 63) { throw 'A rig disk goes on SCSI locations 1 to 63; 0 is the system disk' }
    if ($DiskBus -ceq 'Usb') { throw 'Hyper-V has no virtual USB storage: the USB row runs on the VirtualBox rig' }
    $path = "$($Rig.root)\disks\$Disk.vhdx"
    if ($VmName -and $VmName -cne "$($Rig.vm)") { Assert-HvThrowawayName -Name $VmName }
    $vm = ConvertTo-HvQuoted $(if ($VmName) { $VmName } else { "$($Rig.vm)" })
    switch ($Action) {
        'NewDisk' {
            # The rows' disks are fixed, not dynamic: a dynamic VHDX can report thin, and Windows refuses a
            # full format on a thin disk. Larger disks (an OS migration's target, a BIOS install and its
            # scratch) are dynamic: no row formats them in full, and fixed they would not fit the host.
            $type = if ($SizeMiB -le $Script:HvFixedDiskMaxMiB) { ' -Fixed' } else { ' -Dynamic' }
            # A fixed disk takes its size now; a dynamic one is counted at what it may grow to.
            $need = if ($type -ceq ' -Fixed') { "$([long]$SizeMiB * 1MB)" } else { "([Math]::Min([long]$([long]$SizeMiB * 1MB), (Get-HvChainBytes)))" }
            Invoke-HvHost -Rig $Rig -Script ((Get-HvRoomCheck -Rig $Rig) + "`n" +
                "if (Test-Path -LiteralPath $(ConvertTo-HvQuoted $path)) { throw 'That disk already exists' };" +
                "Assert-HvRoom -Step 'a new disk ($Disk)' -Need $need;" +
                "New-Item -ItemType Directory -Force -Path $(ConvertTo-HvQuoted "$($Rig.root)\disks") | Out-Null;" +
                "New-VHD -Path $(ConvertTo-HvQuoted $path) -SizeBytes $([long]$SizeMiB * 1MB)$type | Out-Null; 'Disk created: $Disk.vhdx$type'")
        }
        'AttachDisk' {
            Invoke-HvHost -Rig $Rig -Script ("if ((Get-VM -Name $vm).State -ne 'Off') { throw 'Attach a disk only with the VM off' };" +
                "Add-VMHardDiskDrive -VMName $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation $Port -Path $(ConvertTo-HvQuoted $path);" +
                "(Get-VMHardDiskDrive -VMName $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation $Port).Path")
        }
        'DetachDisk' {
            Invoke-HvHost -Rig $Rig -Script ("if ((Get-VM -Name $vm).State -ne 'Off') { throw 'Detach a disk only with the VM off' };" +
                "Get-VMHardDiskDrive -VMName $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation $Port | Remove-VMHardDiskDrive;" +
                "'SCSI $Port now: ' + @(Get-VMHardDiskDrive -VMName $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation $Port).Count")
        }
        'DeleteDisk' {
            # A system-disk clone hangs from the frozen rig checkpoint. When the last clone goes, so does
            # that checkpoint: removing it folds the rig's own changes back into its chain (a merge of the
            # rig's own data; nothing of the clone's), so it is room-checked first.
            Invoke-HvHost -Rig $Rig -Script ((Get-HvRoomCheck -Rig $Rig) + "`n" + (Get-HvFrozenCleanup -Rig $Rig) + "`n" +
                "if (@(Get-VM | Get-VMHardDiskDrive | Where-Object { `$_.Path -ieq $(ConvertTo-HvQuoted $path) }).Count) { throw 'That disk is still attached' };" +
                "`$parent = ''; if (Test-Path -LiteralPath $(ConvertTo-HvQuoted $path)) { `$parent = `"`$((Get-VHD -Path $(ConvertTo-HvQuoted $path)).ParentPath)`"; Remove-Item -LiteralPath $(ConvertTo-HvQuoted $path) -Force };" +
                "if (`$parent) { Remove-HvFrozenCheckpoint -Parent `$parent };" +
                "'free after: ' + [Math]::Round((Get-PSDrive -Name $(ConvertTo-HvQuoted ("$($Rig.root)".Substring(0, 1)))).Free / 1GB, 1) + ' GB'")
        }
    }
}

function Assert-HvThrowawayName {
    param([string]$Name)
    if ($Name -notmatch '^sakcert-[a-z0-9-]+$') { throw 'Throwaway VMs are named sakcert-*' }
}

function New-HvThrowawayVm {
    <#
    .SYNOPSIS
        A VM of its own for one rig disk: Generation 1 for BIOS, Generation 2 (Secure Boot, the
        Microsoft Windows template) for UEFI. No network, no automatic checkpoints. Not started.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Name,
        [Parameter(Mandatory = $true)] [string]$Disk, [Parameter(Mandatory = $true)] [ValidateSet('efi', 'bios')] [string]$Firmware)
    Assert-HvThrowawayName -Name $Name
    if ($Disk -notmatch '^[a-z0-9-]+$') { throw 'A disk name is lowercase letters, digits and dashes' }
    $generation = if ($Firmware -ceq 'bios') { 1 } else { 2 }
    $n = ConvertTo-HvQuoted $Name
    $path = ConvertTo-HvQuoted "$($Rig.root)\disks\$Disk.vhdx"
    return Invoke-HvHost -Rig $Rig -Script (
        "if (Get-VM -Name $n -ErrorAction SilentlyContinue) { throw 'VM already exists' };" +
        "if (-not (Test-Path -LiteralPath $path)) { throw 'No such rig disk: $Disk.vhdx' };" +
        "`$vm = New-VM -Name $n -Generation $generation -MemoryStartupBytes 4GB -VHDPath $path -Path $(ConvertTo-HvQuoted "$($Rig.root)\vms");" +
        "Set-VM -VM `$vm -AutomaticCheckpointsEnabled `$false -CheckpointType Disabled -StaticMemory;" +
        "Set-VMProcessor -VM `$vm -Count 4;" +
        "Get-VMNetworkAdapter -VM `$vm | Remove-VMNetworkAdapter;" +
        "if ($generation -eq 2) { Set-VMFirmware -VM `$vm -EnableSecureBoot On -SecureBootTemplate MicrosoftWindows };" +
        "if (-not (Get-VMScsiController -VM `$vm)) { Add-VMScsiController -VM `$vm };" +
        "'VM $Name created, generation $generation'")
}

function Wait-HvGuestSignIn {
    <#
    .SYNOPSIS
        Whether a VM's Windows started and its account signed itself in (the rig's installs sign in on
        their own). With -NoBootAfterMinutes, gives up early once that long passes with no heartbeat:
        a disk that does not start never sends one.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$VmName, [int]$Minutes = 20, [int]$NoBootAfterMinutes = 0)
    $start = Get-Date
    $deadline = $start.AddMinutes($Minutes)
    $n = ConvertTo-HvQuoted $VmName
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Seconds 20
        $beat = (Invoke-HvHost -Rig $Rig -Script "(Get-VMIntegrationService -VMName $n -Name Heartbeat).PrimaryStatusDescription") -join ''
        if ($beat.Trim() -cne 'OK') {
            if ($NoBootAfterMinutes -gt 0 -and (Get-Date) -gt $start.AddMinutes($NoBootAfterMinutes)) { return $false }
            continue
        }
        $user = ''
        try { $user = (Invoke-HvGuestPS -Rig $Rig -VmName $VmName -TimeoutMs 60000 -Code "`$u = `"`$((Get-CimInstance Win32_ComputerSystem).UserName)`"; if (`$u -and (Get-Process explorer -ErrorAction SilentlyContinue)) { `$u }") -join '' } catch { $user = '' }
        if ($user) { return $true }
    }
    return $false
}

function Remove-HvThrowawayVm {
    <#
    .SYNOPSIS
        Shuts a throwaway VM's Windows down from inside (a pulled plug leaves BIOS Windows asking
        about it on the next start), then removes the VM. Remove-VM never deletes its disks.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Name)
    Assert-HvThrowawayName -Name $Name
    $n = ConvertTo-HvQuoted $Name
    $how = 'not running'
    if ((Get-HvVmState -Rig $Rig -VmName $Name) -eq 'running') {
        $how = 'no Windows to ask, so turned off'
        $asked = $true
        try { Invoke-HvGuestPS -Rig $Rig -VmName $Name -TimeoutMs 60000 -Code "shutdown.exe /s /t 2 /f; 'asked'" | Out-Null } catch { $asked = $false }
        if ($asked) {
            $how = 'did not shut down within 5 minutes, so turned off'
            $deadline = (Get-Date).AddMinutes(5)
            while ((Get-Date) -lt $deadline) {
                Start-Sleep -Seconds 6
                if ((Get-HvVmState -Rig $Rig -VmName $Name) -eq 'poweroff') { $how = 'shut down from inside'; break }
            }
        }
    }
    "shutdown: $how"
    Invoke-HvHost -Rig $Rig -Script (
        "`$vm = Get-VM -Name $n -ErrorAction SilentlyContinue; if (-not `$vm) { 'no such VM'; return };" +
        "if (`$vm.State -ne 'Off') { Stop-VM -VM `$vm -TurnOff -Force };" +
        "`$folder = Join-Path $(ConvertTo-HvQuoted "$($Rig.root)\vms") $n;" +
        "Remove-VM -VM `$vm -Force; if (Test-Path -LiteralPath `$folder) { Remove-Item -LiteralPath `$folder -Recurse -Force };" +
        "'VM $Name removed; its disk kept'")
}

function Set-HvThrowawayFirmware {
    <#
    .SYNOPSIS
        Hyper-V cannot change a VM's generation, so "change the firmware" is: remove the VM and make
        it again, with the same disk, as the other generation. Off only.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Name, [Parameter(Mandatory = $true)] [ValidateSet('efi', 'bios')] [string]$Firmware)
    Assert-HvThrowawayName -Name $Name
    $n = ConvertTo-HvQuoted $Name
    $disk = (Invoke-HvHost -Rig $Rig -Script (
            "`$vm = Get-VM -Name $n; if (`$vm.State -ne 'Off') { throw 'Firmware changes only with the VM off' };" +
            "@(Get-VMHardDiskDrive -VM `$vm)[0].Path")) -join ''
    $leaf = [IO.Path]::GetFileNameWithoutExtension($disk.Trim())
    if ($disk.Trim() -notlike "$($Rig.root)\disks\*.vhdx") { throw "$Name does not start from a rig disk" }
    Remove-HvThrowawayVm -Rig $Rig -Name $Name | Out-Null
    New-HvThrowawayVm -Rig $Rig -Name $Name -Disk $leaf -Firmware $Firmware
}

function Copy-HvSystemDisk {
    <#
    .SYNOPSIS
        An offline copy of the rig VM's system disk as it is now, VM off: the rig is checkpointed
        (sakcert-frozen), which freezes the disk it was writing, and the copy is a differencing disk on
        that frozen file. It costs no copy of Windows; nothing in the guest can change it. Deleting the
        copy (DeleteDisk) removes the checkpoint again. Nothing of the copy goes back into the rig.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$Disk)
    if ($Disk -notmatch '^[a-z0-9-]+$') { throw 'A disk name is lowercase letters, digits and dashes' }
    $vm = ConvertTo-HvQuoted "$($Rig.vm)"
    $target = ConvertTo-HvQuoted "$($Rig.root)\disks\$Disk.vhdx"
    $frozen = ConvertTo-HvQuoted $Script:HvFrozenCheckpoint
    return Invoke-HvHost -Rig $Rig -Script ((Get-HvRoomCheck -Rig $Rig) + "`n" +
        "if ((Get-VM -Name $vm).State -ne 'Off') { throw 'Clone the system disk only with the VM off: a running Windows changes it while it is copied' };" +
        "if (Get-VMCheckpoint -VMName $vm -Name $frozen -ErrorAction SilentlyContinue) { throw 'A frozen rig checkpoint from an earlier clone is still there: delete that clone first' };" +
        "if (Test-Path -LiteralPath $target) { throw 'That disk already exists' };" +
        "Assert-HvRoom -Step 'a system-disk clone ($Disk)' -Need 1GB;" +
        "Checkpoint-VM -Name $vm -SnapshotName $frozen;" +
        "`$system = Get-VMHardDiskDrive -VMName $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 0;" +
        "`$parent = `"`$((Get-VHD -Path `$system.Path).ParentPath)`";" +
        "if (-not `$parent) { Remove-VMCheckpoint -VMName $vm -Name $frozen -Confirm:`$false; throw 'The checkpoint froze no disk to clone from' };" +
        "New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null;" +
        "New-VHD -Path $target -ParentPath `$parent -Differencing | Out-Null;" +
        "'cloned: $Disk.vhdx, a differencing disk on the frozen rig disk'")
}

function Get-HvShot {
    <#
    .SYNOPSIS
        A picture of a VM's screen, taken by the host (Hyper-V's thumbnail of the console, RGB565),
        saved as PNG and brought back. The proof of a disk that did not start is what its screen said.
    #>
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [string]$VmName, [Parameter(Mandatory = $true)] [string]$Name, [Parameter(Mandatory = $true)] [string]$Folder)
    if ($Name -notmatch '^[A-Za-z0-9._-]+$') { throw 'A shot name is letters, digits, dot, dash and underscore' }
    New-Item -ItemType Directory -Force -Path $Folder | Out-Null
    $shots = "$($Rig.root)\shots"
    Invoke-HvHost -Rig $Rig -Script (
        "Add-Type -AssemblyName System.Drawing;" +
        "`$cs = Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_ComputerSystem -Filter (`"ElementName='`" + $(ConvertTo-HvQuoted $VmName) + `"'`");" +
        # The screen's own size: a Generation 1 VM still at its BIOS text screen refused 1024x768 (32775).
        "`$head = @(Get-CimAssociatedInstance -InputObject `$cs -ResultClassName Msvm_VideoHead)[0];" +
        "`$w = 1024; `$h = 768; if (`$head -and [int]`$head.CurrentHorizontalResolution -gt 0) { `$w = [int]`$head.CurrentHorizontalResolution; `$h = [int]`$head.CurrentVerticalResolution };" +
        "`$sd = Get-CimAssociatedInstance -InputObject `$cs -ResultClassName Msvm_VirtualSystemSettingData | Where-Object { `$_.VirtualSystemType -eq 'Microsoft:Hyper-V:System:Realized' };" +
        "`$ms = Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_VirtualSystemManagementService;" +
        "`$r = Invoke-CimMethod -InputObject `$ms -MethodName GetVirtualSystemThumbnailImage -Arguments @{ TargetSystem = `$sd; WidthPixels = [uint16]`$w; HeightPixels = [uint16]`$h };" +
        "if (`$r.ReturnValue -ne 0 -or -not `$r.ImageData) { throw ('No screen image: ' + `$r.ReturnValue) };" +
        "`$bmp = New-Object System.Drawing.Bitmap(`$w, `$h, [System.Drawing.Imaging.PixelFormat]::Format16bppRgb565);" +
        "`$lock = `$bmp.LockBits((New-Object System.Drawing.Rectangle(0, 0, `$w, `$h)), [System.Drawing.Imaging.ImageLockMode]::WriteOnly, `$bmp.PixelFormat);" +
        "[Runtime.InteropServices.Marshal]::Copy([byte[]]`$r.ImageData, 0, `$lock.Scan0, [Math]::Min(`$r.ImageData.Length, `$lock.Stride * `$h)); `$bmp.UnlockBits(`$lock);" +
        "New-Item -ItemType Directory -Force -Path $(ConvertTo-HvQuoted $shots) | Out-Null;" +
        "`$bmp.Save($(ConvertTo-HvQuoted "$shots\$Name.png"), [System.Drawing.Imaging.ImageFormat]::Png); `$bmp.Dispose(); 'shot taken'") | Out-Null
    $local = Join-Path $Folder "$Name.png"
    & scp -q -o ConnectTimeout=15 -o BatchMode=yes ("$($Rig.host):" + ($shots -replace '\\', '/') + "/$Name.png") $local 2>&1 | Where-Object { "$_" -notmatch 'post-quantum|store now, decrypt later|server may need to be upgraded' }
    if ($LASTEXITCODE -ne 0) { throw 'The screenshot did not come back' }
    Invoke-HvHost -Rig $Rig -Script "Remove-Item -LiteralPath $(ConvertTo-HvQuoted "$shots\$Name.png") -Force" | Out-Null
    return $local
}

function Invoke-HvCheckpoint {
    param([Parameter(Mandatory = $true)] [object]$Rig, [Parameter(Mandatory = $true)] [ValidateSet('Snapshot', 'Restore')] [string]$Action, [Parameter(Mandatory = $true)] [string]$Name)
    if ($Name -notmatch '^[A-Za-z0-9._-]+$') { throw 'A checkpoint name is letters, digits, dot, dash and underscore' }
    $vm = ConvertTo-HvQuoted "$($Rig.vm)"
    if ($Action -ceq 'Snapshot') {
        return Invoke-HvHost -Rig $Rig -Script ("Checkpoint-VM -Name $vm -SnapshotName $(ConvertTo-HvQuoted $Name);" +
            "'checkpoints: ' + ((Get-VMCheckpoint -VMName $vm | ForEach-Object Name) -join ', ')")
    }
    return Invoke-HvHost -Rig $Rig -Script ("`$vm = Get-VM -Name $vm; if (`$vm.State -ne 'Off') { Stop-VM -VM `$vm -TurnOff -Force };" +
        "Restore-VMCheckpoint -VMName `$vm.Name -Name $(ConvertTo-HvQuoted $Name) -Confirm:`$false;" +
        "'VMState=' + (Get-VM -Name `$vm.Name).State")
}
