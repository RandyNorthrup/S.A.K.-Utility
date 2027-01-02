# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Proves the certification rig's Hyper-V backend (v0.9.4) sends what it should, and refuses what it must.

.DESCRIPTION
    ssh and scp are stand-ins here: they record what would run on the Hyper-V host and answer as the host
    would. Nothing reaches a host or a VM. It holds that:
      - every host script starts with the host-name guard, and a wrong host is an error, not output;
      - guest code reaches the guest byte for byte, through PowerShell Direct, with a time limit;
      - the guest password is read on the host from the rig's credential file, never sent from here;
      - Hyper-V's states read as the rig's VirtualBox words;
      - disk actions refuse the system disk's location, USB, and names that are not plain;
      - a rig disk is fixed, so Windows can full-format it;
      - a rig file that is not a plain Hyper-V rig is refused.
#>

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'partition_manager_rig_hyperv.ps1')

$Script:Failures = New-Object System.Collections.Generic.List[string]
$Script:Passes = 0
$Script:Sent = New-Object System.Collections.Generic.List[string]
$Script:Answer = @('ok')
$Script:ExitCode = 0

function Assert-That {
    param([bool]$Condition, [string]$Name, [string]$Detail = '')
    if ($Condition) { $Script:Passes++ } else { $Script:Failures.Add("$Name $Detail") }
}

$Script:LongestLine = 0
$Script:ByStdin = 0
function ssh {
    # The last argument is the command line the host would run: powershell -EncodedCommand <base64>.
    # A long script comes on stdin instead, as base64 UTF-8 for a short fixed decoder on that line.
    $line = "$($args[-1])"
    $Script:LongestLine = [Math]::Max($Script:LongestLine, $line.Length)
    $piped = @($input)
    if ($line -match '-EncodedCommand (\S+)$') {
        $sent = [Text.Encoding]::Unicode.GetString([Convert]::FromBase64String($Matches[1]))
        if ($sent.Contains('[Console]::In.ReadToEnd()') -and $piped.Count) {
            $Script:ByStdin++
            $sent = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String(("$($piped -join '')").Trim()))
        }
        $Script:Sent.Add($sent)
    } else { $Script:Sent.Add("RAW $line") }
    $global:LASTEXITCODE = $Script:ExitCode
    return $Script:Answer
}

function scp { $Script:Sent.Add("SCP $($args -join ' ')"); $global:LASTEXITCODE = 0 }

function Get-Thrown {
    param([scriptblock]$Block)
    try { & $Block | Out-Null; return '' } catch { return "$($_.Exception.Message)" }
}

$root = Join-Path ([IO.Path]::GetTempPath()) "sak-rig-hyperv-test-$PID"
New-Item -ItemType Directory -Force -Path $root | Out-Null
try {
    $rigPath = Join-Path $root 'rig.json'
    $good = [ordered]@{ hypervisor = 'hyperv'; host = 'testpc1'; host_guard = 'PATIO01'; vm = 'sak-l8-win10'; root = 'C:\SakL8'; cred_file = 'C:\SakL8\rig-cred.json'; deny_names = @('PATIO01', 'WIN-GUEST') }
    [IO.File]::WriteAllText($rigPath, ($good | ConvertTo-Json))
    $rig = Read-HvRig -Path $rigPath
    Assert-That ("$($rig.vm)" -ceq 'sak-l8-win10') 'A plain Hyper-V rig file is read'

    foreach ($case in @(
            @{ name = 'no deny names'; field = 'deny_names'; value = @(); want = 'does not list PATIO01' },
            @{ name = 'deny names without the host'; field = 'deny_names'; value = @('WIN-GUEST'); want = 'does not list PATIO01' },
            @{ name = 'another hypervisor'; field = 'hypervisor'; value = 'virtualbox'; want = 'not a Hyper-V rig' },
            @{ name = 'no host guard'; field = 'host_guard'; value = ''; want = 'names no host_guard' },
            @{ name = 'a host that is not an alias'; field = 'host'; value = 'testpc1; rm -rf /'; want = 'not a plain ssh alias' },
            @{ name = 'a VM name with quotes'; field = 'vm'; value = "x' ; Stop-Computer; '"; want = 'not a plain name' })) {
        $bad = [ordered]@{} + $good
        $bad[$case.field] = $case.value
        [IO.File]::WriteAllText($rigPath, ($bad | ConvertTo-Json))
        $why = Get-Thrown { Read-HvRig -Path $rigPath }
        Assert-That ($why.Contains($case.want)) "A rig file with $($case.name) is refused" $why
    }

    # Every host script is guarded by the host's name, and fails with what the host said.
    $Script:Sent.Clear()
    Invoke-HvHost -Rig $rig -Script "'hello'" | Out-Null
    Assert-That ($Script:Sent[0].Contains("if (`$env:COMPUTERNAME -cne 'PATIO01')")) 'The host script starts with the host-name guard' $Script:Sent[0]
    Assert-That ($Script:Sent[0].Contains("`$ErrorActionPreference='Stop'")) 'The host script stops on its first error'
    $Script:ExitCode = 1; $Script:Answer = @('This is OTHERPC, not the rig host')
    $why = Get-Thrown { Invoke-HvHost -Rig $rig -Script "'hello'" }
    Assert-That ($why.Contains('failed with exit code 1') -and $why.Contains('not the rig host')) 'A failed host script is an error that says why' $why
    $Script:ExitCode = 0; $Script:Answer = @('ok')

    # Guest code: through PowerShell Direct, byte for byte, with a limit, and with the password read there.
    $Script:Sent.Clear()
    $code = "'na$([char]0xEF)ve' + `"`$env:COMPUTERNAME`"; Get-Date -Format 's' # quotes ' and `"backticks`""
    Invoke-HvGuestPS -Rig $rig -Code $code -TimeoutMs 90000 | Out-Null
    $hostScript = $Script:Sent[0]
    Assert-That ($hostScript.Contains("Invoke-Command -VMName 'sak-l8-win10' -Credential `$cred")) 'Guest code goes through PowerShell Direct to the rig VM' $hostScript
    Assert-That ($hostScript.Contains("Get-Content -LiteralPath 'C:\SakL8\rig-cred.json'")) 'The guest password is read on the host'
    Assert-That ($hostScript.Contains('Wait-Job -Job $job -Timeout 90')) 'The guest command has its time limit' $hostScript
    $b64 = [regex]::Match($hostScript, "FromBase64String\('([^']+)'\)").Groups[1].Value
    $decoded = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($b64))
    Assert-That ($decoded.EndsWith($code)) 'The guest receives the code byte for byte' $decoded
    Assert-That ($decoded.StartsWith("`$ProgressPreference='SilentlyContinue';`$ErrorActionPreference='Stop';")) 'Guest code stops on its first error too'
    Invoke-HvGuestPS -Rig $rig -Code "'x'" -VmName 'sakcert-before' | Out-Null
    Assert-That ($Script:Sent[1].Contains("-VMName 'sakcert-before'")) 'A throwaway VM is reached by its own name'

    # A script too long for cmd.exe's 8191-character line goes on stdin, whole, and still starts with the guard.
    $Script:Sent.Clear()
    $Script:LongestLine = 0
    $Script:ByStdin = 0
    $long = "'" + ('x' * 9000) + "'"
    Invoke-HvHost -Rig $rig -Script $long | Out-Null
    Assert-That ($Script:ByStdin -eq 1 -and $Script:LongestLine -lt 8191) 'A long host script goes on stdin, the command line short' "line $Script:LongestLine, by stdin $Script:ByStdin"
    Assert-That ($Script:Sent[0].EndsWith($long) -and $Script:Sent[0].Contains("if (`$env:COMPUTERNAME -cne 'PATIO01')")) 'and arrives whole, guard first' ''
    $Script:Sent.Clear()
    Invoke-HvDiskAction -Rig $rig -Action DeleteDisk -Disk 'cert-bios-source' | Out-Null
    Assert-That ($Script:LongestLine -lt 8191) 'No host command line reaches 8191 characters' "$Script:LongestLine"

    # States read in the rig's words.
    foreach ($pair in @(@('Off', 'poweroff'), @('Running', 'running'), @('Saved', 'saved'), @('Paused', 'paused'), @('Starting', 'starting'))) {
        $Script:Answer = @($pair[0])
        Assert-That ((Get-HvVmState -Rig $rig) -ceq $pair[1]) "Hyper-V's $($pair[0]) reads as $($pair[1])"
    }
    $Script:Answer = @('ok')

    # Disk actions.
    $Script:Sent.Clear()
    Invoke-HvDiskAction -Rig $rig -Action NewDisk -Disk 'cert-wipe' -SizeMiB 1024 | Out-Null
    Assert-That ($Script:Sent[0].Contains("New-VHD -Path 'C:\SakL8\disks\cert-wipe.vhdx' -SizeBytes 1073741824 -Fixed")) 'A rig disk is a fixed VHDX of the asked size' $Script:Sent[0]
    Invoke-HvDiskAction -Rig $rig -Action AttachDisk -Disk 'cert-wipe' -Port 2 | Out-Null
    Assert-That ($Script:Sent[1].Contains("-ControllerType SCSI -ControllerNumber 0 -ControllerLocation 2 -Path 'C:\SakL8\disks\cert-wipe.vhdx'")) 'It attaches on the SCSI location asked' $Script:Sent[1]
    Assert-That ($Script:Sent[1].Contains("if ((Get-VM -Name 'sak-l8-win10').State -ne 'Off') { throw 'Attach a disk only with the VM off' }")) 'It attaches only with the VM off'
    Invoke-HvDiskAction -Rig $rig -Action DeleteDisk -Disk 'cert-wipe' | Out-Null
    Assert-That ($Script:Sent[2].Contains("throw 'That disk is still attached'")) 'It deletes no disk that is still attached' $Script:Sent[2]
    $count = $Script:Sent.Count
    Assert-That ((Get-Thrown { Invoke-HvDiskAction -Rig $rig -Action AttachDisk -Disk 'cert-wipe' -Port 0 }).Contains('0 is the system disk')) 'The system disk location is refused'
    Assert-That ((Get-Thrown { Invoke-HvDiskAction -Rig $rig -Action AttachDisk -Disk 'cert-usb' -DiskBus 'Usb' }).Contains('no virtual USB')) 'USB is refused on Hyper-V'
    Assert-That ((Get-Thrown { Invoke-HvDiskAction -Rig $rig -Action NewDisk -Disk "x'; Remove-Item C:\ -Recurse; '" -SizeMiB 1 }).Contains('lowercase letters')) 'A disk name that is not plain is refused'
    Assert-That ($Script:Sent.Count -eq $count) 'A refused disk action sends nothing'
    $Script:Sent.Clear()
    Invoke-HvDiskAction -Rig $rig -Action NewDisk -Disk 'cert-uefi' -SizeMiB 327680 | Out-Null
    Assert-That ($Script:Sent[0].Contains('-SizeBytes 343597383680 -Dynamic')) 'A disk too large to hold fixed (an OS migration target) is dynamic' $Script:Sent[0]
    Invoke-HvDiskAction -Rig $rig -Action AttachDisk -Disk 'ops-bios-target' -Port 1 -VmName 'sakcert-opsbios' | Out-Null
    Assert-That ($Script:Sent[1].Contains("Add-VMHardDiskDrive -VMName 'sakcert-opsbios'")) 'A disk action can name a throwaway VM' $Script:Sent[1]
    $count = $Script:Sent.Count
    Assert-That ((Get-Thrown { Invoke-HvDiskAction -Rig $rig -Action AttachDisk -Disk 'x' -Port 1 -VmName 'owners-vm' }).Contains('sakcert-')) 'A disk action on any other VM is refused'
    Assert-That ($Script:Sent.Count -eq $count) 'and sends nothing'

    # Throwaway VMs for the boot groups.
    $Script:Sent.Clear()
    New-HvThrowawayVm -Rig $rig -Name 'sakcert-bios-before' -Disk 'cert-bios' -Firmware bios | Out-Null
    Assert-That ($Script:Sent[0].Contains("New-VM -Name 'sakcert-bios-before' -Generation 1 -MemoryStartupBytes 4GB -VHDPath 'C:\SakL8\disks\cert-bios.vhdx'")) 'A BIOS proof VM is Generation 1 on its rig disk' $Script:Sent[0]
    Assert-That ($Script:Sent[0].Contains('-AutomaticCheckpointsEnabled $false') -and $Script:Sent[0].Contains('Remove-VMNetworkAdapter')) 'with no automatic checkpoints and no network' $Script:Sent[0]
    New-HvThrowawayVm -Rig $rig -Name 'sakcert-efi-after' -Disk 'cert-uefi' -Firmware efi | Out-Null
    Assert-That ($Script:Sent[1].Contains('-Generation 2') -and $Script:Sent[1].Contains('-EnableSecureBoot On -SecureBootTemplate MicrosoftWindows')) 'A UEFI proof VM is Generation 2 with Secure Boot' $Script:Sent[1]
    $count = $Script:Sent.Count
    Assert-That ((Get-Thrown { New-HvThrowawayVm -Rig $rig -Name 'sak-l8-win10' -Disk 'cert-bios' -Firmware bios }).Contains('sakcert-')) 'A proof VM must be a sakcert-* VM'
    Assert-That ((Get-Thrown { Remove-HvThrowawayVm -Rig $rig -Name 'sak-l8-win10' }).Contains('sakcert-')) 'The rig VM is never removed as a throwaway'
    Assert-That ($Script:Sent.Count -eq $count) 'and neither sends anything'
    $Script:Sent.Clear()
    Copy-HvSystemDisk -Rig $rig -Disk 'cert-bios-source' | Out-Null
    $clone = $Script:Sent[0]
    Assert-That ($clone.Contains("throw 'Clone the system disk only with the VM off")) 'The system disk is cloned only with the VM off' $clone
    Assert-That ($clone.Contains("Checkpoint-VM -Name 'sak-l8-win10' -SnapshotName 'sakcert-frozen'") -and $clone.Contains('New-VHD -Path ''C:\SakL8\disks\cert-bios-source.vhdx'' -ParentPath $parent -Differencing') -and $clone -notmatch 'Convert-VHD') 'The clone is a differencing disk on a frozen rig checkpoint, no copy of Windows' $clone
    Assert-That ($clone.Contains("throw 'A frozen rig checkpoint from an earlier clone is still there")) 'A stale frozen checkpoint stops a new clone' $clone
    $roomAt = $clone.IndexOf("Assert-HvRoom -Step 'a system-disk clone")
    Assert-That ($roomAt -gt 0 -and $roomAt -lt $clone.IndexOf('Checkpoint-VM -Name') -and $roomAt -lt $clone.IndexOf('New-VHD -Path')) 'The clone checks the room before it writes' $clone
    $Script:Sent.Clear()
    Invoke-HvDiskAction -Rig $rig -Action NewDisk -Disk 'cert-bios' -SizeMiB 102400 | Out-Null
    $created = $Script:Sent[0]
    $roomAt = $created.IndexOf("Assert-HvRoom -Step 'a new disk (cert-bios)'")
    Assert-That ($roomAt -gt 0 -and $roomAt -lt $created.IndexOf('New-Item -ItemType Directory') -and $roomAt -lt $created.IndexOf('New-VHD -Path')) 'A new disk checks the room before it writes' $created
    $Script:Sent.Clear()
    Invoke-HvDiskAction -Rig $rig -Action DeleteDisk -Disk 'cert-bios-source' | Out-Null
    Assert-That ($Script:Sent[0].Contains('Remove-HvFrozenCheckpoint -Parent $parent')) 'Deleting a clone removes the frozen checkpoint it hung from' $Script:Sent[0]

    # The room check and the frozen-checkpoint cleanup themselves, run here against stand-ins for Hyper-V.
    $space = Join-Path $root 'space'
    New-Item -ItemType Directory -Force -Path (Join-Path $space 'disks') | Out-Null
    $roomRig = [pscustomobject]@{ host = 'testpc1'; host_guard = 'PATIO01'; vm = 'sak-l8-win10'; root = $space; cred_file = 'C:\SakL8\rig-cred.json'; deny_names = @('PATIO01', 'WIN-GUEST') }
    $Script:FakeFree = 0
    $Script:FakeVhd = @{}
    $Script:Removed = New-Object System.Collections.Generic.List[string]
    function Get-PSDrive { param([string]$Name) [pscustomobject]@{ Free = $Script:FakeFree } }
    function Get-VMHardDiskDrive { [pscustomobject]@{ Path = 'R:\rig\current.avhdx' } }
    function Get-VHD { param([string]$Path) $Script:FakeVhd[(Split-Path -Leaf $Path)] }
    # Hyper-V's merge keeps one of its two files, so the stand-in removes the checkpoint and leaves the file.
    $Script:HasCheckpoint = $true
    function Get-VMCheckpoint { if ($Script:HasCheckpoint) { [pscustomobject]@{ Name = 'sakcert-frozen' } } }
    function Remove-VMCheckpoint { $Script:Removed.Add('checkpoint'); $Script:HasCheckpoint = $false }
    function Get-VM { [pscustomobject]@{ Name = 'sak-l8-win10'; Status = 'Operating normally' } }
    # What a call printed and what it threw, so a broken guard fails its check instead of ending the test.
    function Invoke-Caught {
        param([scriptblock]$Block)
        try { return [pscustomobject]@{ out = "$(& $Block)"; err = '' } } catch { return [pscustomobject]@{ out = ''; err = "$($_.Exception.Message)" } }
    }
    $Script:FakeVhd['current.avhdx'] = [pscustomobject]@{ FileSize = 2GB; ParentPath = 'R:\rig\base.vhdx'; Size = 64GB; VhdType = 'Differencing' }
    $Script:FakeVhd['base.vhdx'] = [pscustomobject]@{ FileSize = 13GB; ParentPath = ''; Size = 64GB; VhdType = 'Dynamic' }
    . ([scriptblock]::Create((Get-HvRoomCheck -Rig $roomRig)))
    . ([scriptblock]::Create((Get-HvFrozenCleanup -Rig $roomRig)))
    # The rig's Windows is 15 GB, so a dynamic rig disk may grow to 15 GB; this one holds 1 GB already.
    [IO.File]::WriteAllText((Join-Path $space 'disks\cert-bios.vhdx'), '')
    $Script:FakeVhd['cert-bios.vhdx'] = [pscustomobject]@{ FileSize = 1GB; ParentPath = ''; Size = 100GB; VhdType = 'Dynamic' }
    $Script:FakeFree = 40GB
    $said = (Invoke-Caught { Assert-HvRoom -Step 'a test step' -Need 1GB }).out
    Assert-That ($said -ceq 'room: a test step leaves 25 GB free') 'The room counts free space, the step and what the rig disks may still grow by' $said
    $Script:FakeFree = 30GB
    $why = Get-Thrown { Assert-HvRoom -Step 'a new disk (cert-uefi)' -Need 15GB }
    Assert-That ($why.Contains('Refused: a new disk (cert-uefi) would leave 1 GB free') -and $why.Contains('the floor is 10 GB. Nothing was written.')) 'A step that would go under 10 GB free is refused under the floor' $why
    $Script:FakeFree = 25GB + 1MB
    Assert-That ((Get-Thrown { Assert-HvRoom -Step 'x' -Need 1GB }) -eq '') 'A step that leaves 10 GB free runs'
    $Script:FakeFree = 25GB - 1MB
    Assert-That ((Get-Thrown { Assert-HvRoom -Step 'x' -Need 1GB }) -ne '') 'and one that leaves less does not'

    # Cleanup: the checkpoint goes only once no disk hangs from it, and only with room for its merge.
    $Script:FrozenFile = Join-Path $space 'frozen.avhdx'
    [IO.File]::WriteAllText($Script:FrozenFile, '')
    $Script:FakeVhd['frozen.avhdx'] = [pscustomobject]@{ FileSize = 3GB; ParentPath = 'R:\rig\base.vhdx'; Size = 64GB; VhdType = 'Differencing' }
    [IO.File]::WriteAllText((Join-Path $space 'disks\cert-other.vhdx'), '')
    $Script:FakeVhd['cert-other.vhdx'] = [pscustomobject]@{ FileSize = 1GB; ParentPath = $Script:FrozenFile; Size = 64GB; VhdType = 'Differencing' }
    $Script:FakeFree = 60GB
    $said = (Invoke-Caught { Remove-HvFrozenCheckpoint -Parent $Script:FrozenFile -WaitMinutes 0 }).out
    Assert-That ($Script:Removed.Count -eq 0 -and $said -match 'cert-other.vhdx still hangs from it') 'The frozen checkpoint stays while a clone still hangs from it' $said
    Remove-Item -LiteralPath (Join-Path $space 'disks\cert-other.vhdx')
    $Script:FakeFree = 20GB
    $why = (Invoke-Caught { Remove-HvFrozenCheckpoint -Parent $Script:FrozenFile -WaitMinutes 0 }).err
    Assert-That ($why.Contains('Refused: removing the frozen rig checkpoint') -and $Script:Removed.Count -eq 0) 'The merge is room-checked before the checkpoint is removed' $why
    $Script:FakeFree = 60GB
    $said = (Invoke-Caught { Remove-HvFrozenCheckpoint -Parent $Script:FrozenFile -WaitMinutes 0 }).out
    Assert-That ($Script:Removed.Count -eq 1 -and $said -match 'frozen checkpoint removed' -and -not $Script:HasCheckpoint) 'With the last clone gone, it removes the frozen checkpoint and waits for its merge' $said

    # Checkpoints.
    $Script:Sent.Clear()
    Invoke-HvCheckpoint -Rig $rig -Action Restore -Name 'pre-round8' | Out-Null
    Assert-That ($Script:Sent[0].Contains("Restore-VMCheckpoint -VMName `$vm.Name -Name 'pre-round8' -Confirm:`$false")) 'A restore names its checkpoint' $Script:Sent[0]
    Assert-That ((Get-Thrown { Invoke-HvCheckpoint -Rig $rig -Action Snapshot -Name "a'b" }).Contains('checkpoint name')) 'A checkpoint name that is not plain is refused'
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($Script:Failures.Count -gt 0) {
    $Script:Failures | ForEach-Object { Write-Host "FAIL $_" }
    throw "$($Script:Failures.Count) Hyper-V rig check(s) failed, $($Script:Passes) held"
}
Write-Host "Partition Manager Hyper-V rig backend: $($Script:Passes) checks held."
