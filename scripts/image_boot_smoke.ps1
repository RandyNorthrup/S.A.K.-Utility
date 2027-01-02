# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Boots one downloaded image in a throwaway Hyper-V virtual machine and saves what its screen shows.

.DESCRIPTION
    Test-lab tooling for the download library's boot smoke (S.A.K. v0.9.4 lane L11). Run elevated on a
    test PC with Hyper-V, never on a workstation. The image is attached to a new virtual machine:

      - an ISO as a DVD; a raw disk image (.img, .bin) as a disk, converted to VHDX first (a fixed VHD
        is the raw bytes plus a 512-byte footer, then Convert-VHD makes it VHDX);
      - generation 1 (BIOS) for an image that boots only on BIOS, generation 2 (UEFI) otherwise, with
        Secure Boot on (Microsoft UEFI CA template) when the image supports it and off when not.

    It starts the machine, waits, and saves the screen as a PNG through Hyper-V's own thumbnail
    (Msvm_VirtualSystemManagementService.GetVirtualSystemThumbnailImage), at two moments, so a boot
    menu and what follows it are both on record. Then it turns the machine off and removes it and
    every file it made. Whether the screens show a boot menu or desktop is judged by looking at them;
    this script records, it does not judge.

.PARAMETER ImagePath
    The image (.iso, .img, .bin), or a .vhdx copy of a whole USB stick. Compressed and zipped images
    are unpacked by the caller first.

.PARAMETER Name
    A short name for the machine and the screenshots (the catalog id).

.PARAMETER Firmware
    bios, uefi or uefi+bios, as the catalog's boot.firmware says.

.PARAMETER SecureBoot
    The catalog's boot.secure_boot.

.PARAMETER OutDir
    Where the screenshots and the record go.

.PARAMETER WorkDir
    A folder on a drive with room for a VHDX copy of a raw image.

.PARAMETER PhysicalDiskNumber
    Boot a real USB drive instead of an image file (a stick S.A.K. made a Ventoy drive): the disk is
    taken offline on the host, passed through to the machine, and brought back online afterwards.
    Pin it by model and size before calling. ImagePath is then only the name on the record. Hyper-V
    passes through only disks it lists as such: a removable USB stick is refused, and is booted from
    a .vhdx copy instead (ImagePath).

.PARAMETER EnterAtSeconds
    Moments, in seconds after start, to press Enter in the machine (Ventoy's menu waits for one).

.PARAMETER ShotSeconds
    Moments, in seconds after start, to save the screen. Defaults to FirstShotSeconds and
    SecondShotSeconds.
#>
param(
    [Parameter(Mandatory = $true)] [string]$ImagePath,
    [Parameter(Mandatory = $true)] [ValidatePattern('^[a-z0-9-]+$')] [string]$Name,
    [Parameter(Mandatory = $true)] [ValidateSet('bios', 'uefi', 'uefi+bios')] [string]$Firmware,
    [Parameter(Mandatory = $true)] [bool]$SecureBoot,
    [Parameter(Mandatory = $true)] [string]$OutDir,
    [Parameter(Mandatory = $true)] [string]$WorkDir,
    [int]$FirstShotSeconds = 25,
    [int]$SecondShotSeconds = 75,
    [int]$MemoryMB = 2048,
    [int]$PhysicalDiskNumber = -1,
    [int[]]$EnterAtSeconds = @(),
    [int[]]$ShotSeconds = @()
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3

$vmName = "sak-l11-boot-$Name"
$shotWidth = 1024
$shotHeight = 768
$vhdFooterBytes = 512
$mebibyte = 1MB

function New-FixedVhdFooter {
    # The VHD footer (Microsoft "Virtual Hard Disk Image Format Specification"): a fixed disk is the
    # raw bytes followed by this record, so the copy needs no conversion of the data itself.
    param([long]$Size)
    $footer = New-Object byte[] $vhdFooterBytes
    $ascii = [Text.Encoding]::ASCII
    $put = {
        param([int]$Offset, [byte[]]$Bytes)
        [Array]::Copy($Bytes, 0, $footer, $Offset, $Bytes.Length)
    }
    $be32 = { param([uint32]$v) $b = [BitConverter]::GetBytes($v); [Array]::Reverse($b); , $b }
    $be64 = { param([uint64]$v) $b = [BitConverter]::GetBytes($v); [Array]::Reverse($b); , $b }
    & $put 0 $ascii.GetBytes('conectix')
    & $put 8 (& $be32 2)                       # features: reserved
    & $put 12 (& $be32 0x00010000)             # format version 1.0
    & $put 16 (& $be64 ([uint64]::MaxValue))   # data offset: none for a fixed disk
    & $put 24 (& $be32 0)                      # time stamp
    & $put 28 $ascii.GetBytes('sak ')          # creator application
    & $put 32 (& $be32 0x00010000)             # creator version
    & $put 36 $ascii.GetBytes('Wi2k')          # creator host OS
    & $put 40 (& $be64 ([uint64]$Size))        # original size
    & $put 48 (& $be64 ([uint64]$Size))        # current size
    $sectors = [Math]::Min([long]($Size / 512), 65535L * 16 * 255)
    $heads = 16; $perTrack = 63
    $cylinders = [Math]::Floor($sectors / ($heads * $perTrack))
    & $put 56 ([byte[]]@([byte](($cylinders -shr 8) -band 0xFF), [byte]($cylinders -band 0xFF), [byte]$heads, [byte]$perTrack))
    & $put 60 (& $be32 2)                      # disk type: fixed
    & $put 68 ([Guid]::NewGuid().ToByteArray())
    $sum = 0
    foreach ($byte in $footer) { $sum += $byte }
    & $put 64 (& $be32 ([uint32](-bnot $sum -band 0xFFFFFFFF)))
    return , $footer
}

function Convert-RawImageToVhdx {
    param([string]$Raw, [string]$Directory)
    $vhd = Join-Path $Directory "$vmName.vhd"
    $vhdx = Join-Path $Directory "$vmName.vhdx"
    Copy-Item -LiteralPath $Raw -Destination $vhd
    $size = (Get-Item -LiteralPath $vhd).Length
    $padded = [long]([Math]::Ceiling($size / $mebibyte) * $mebibyte)
    $stream = [IO.File]::Open($vhd, 'Open', 'ReadWrite')
    try {
        $stream.SetLength($padded)
        $stream.Seek(0, 'End') | Out-Null
        $footer = New-FixedVhdFooter -Size $padded
        $stream.Write($footer, 0, $footer.Length)
    } finally {
        $stream.Dispose()
    }
    Convert-VHD -Path $vhd -DestinationPath $vhdx -VHDType Dynamic
    Remove-Item -LiteralPath $vhd
    return $vhdx
}

function Save-VmScreen {
    param([string]$Path)
    $vm = Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_ComputerSystem -Filter "ElementName='$vmName'"
    $setting = Get-CimAssociatedInstance -InputObject $vm -ResultClassName Msvm_VirtualSystemSettingData |
        Where-Object { $_.VirtualSystemType -eq 'Microsoft:Hyper-V:System:Realized' }
    $service = Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_VirtualSystemManagementService
    $answer = Invoke-CimMethod -InputObject $service -MethodName GetVirtualSystemThumbnailImage -Arguments @{
        TargetSystem = $setting; WidthPixels = [uint16]$shotWidth; HeightPixels = [uint16]$shotHeight }
    if ($answer.ReturnValue -ne 0 -or -not $answer.ImageData) { throw "no screen from $vmName (code $($answer.ReturnValue))" }
    Add-Type -AssemblyName System.Drawing
    $bitmap = New-Object Drawing.Bitmap $shotWidth, $shotHeight, ([Drawing.Imaging.PixelFormat]::Format16bppRgb565)
    $rect = New-Object Drawing.Rectangle 0, 0, $shotWidth, $shotHeight
    $data = $bitmap.LockBits($rect, [Drawing.Imaging.ImageLockMode]::WriteOnly, $bitmap.PixelFormat)
    [Runtime.InteropServices.Marshal]::Copy([byte[]]$answer.ImageData, 0, $data.Scan0, $shotWidth * $shotHeight * 2)
    $bitmap.UnlockBits($data)
    $bitmap.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}

function Send-VmEnter {
    $vm = Get-CimInstance -Namespace root\virtualization\v2 -ClassName Msvm_ComputerSystem -Filter "ElementName='$vmName'"
    $keyboard = Get-CimAssociatedInstance -InputObject $vm -ResultClassName Msvm_Keyboard
    Invoke-CimMethod -InputObject $keyboard -MethodName TypeKey -Arguments @{ keyCode = [uint32]13 } | Out-Null
}

if (Get-VM -Name $vmName -ErrorAction SilentlyContinue) { throw "$vmName already exists" }
if ($ShotSeconds.Count -eq 0) { $ShotSeconds = @($FirstShotSeconds, $SecondShotSeconds) }
New-Item -ItemType Directory -Force -Path $OutDir, $WorkDir | Out-Null
$extension = [IO.Path]::GetExtension($ImagePath).ToLowerInvariant()
$generation = if ($Firmware -eq 'bios') { 1 } else { 2 }
$disk = $null
$record = [ordered]@{ name = $Name; image = (Split-Path $ImagePath -Leaf); generation = $generation; secure_boot = $SecureBoot; started = (Get-Date).ToString('s') }
try {
    New-VM -Name $vmName -Generation $generation -MemoryStartupBytes ($MemoryMB * $mebibyte) -NoVHD -Path $WorkDir | Out-Null
    Set-VM -Name $vmName -StaticMemory -ProcessorCount 2 -AutomaticCheckpointsEnabled $false
    if ($PhysicalDiskNumber -ge 0) {
        Set-Disk -Number $PhysicalDiskNumber -IsOffline $true
        Add-VMHardDiskDrive -VMName $vmName -DiskNumber $PhysicalDiskNumber
        $boot = Get-VMHardDiskDrive -VMName $vmName
    } elseif ($extension -eq '.vhdx') {
        # A copy of a USB stick: Hyper-V cannot pass a removable USB stick through to a machine
        # ("Unable to find a physical hard drive matching the given criteria"), so the stick is
        # copied whole into a VHDX first and that boots, byte for byte the same disk.
        Add-VMHardDiskDrive -VMName $vmName -Path $ImagePath
        $boot = Get-VMHardDiskDrive -VMName $vmName
    } elseif ($extension -eq '.iso') {
        if ($generation -eq 1) { Set-VMDvdDrive -VMName $vmName -Path $ImagePath } else { Add-VMDvdDrive -VMName $vmName -Path $ImagePath }
        $boot = Get-VMDvdDrive -VMName $vmName
    } else {
        $disk = Convert-RawImageToVhdx -Raw $ImagePath -Directory $WorkDir
        Add-VMHardDiskDrive -VMName $vmName -Path $disk
        $boot = Get-VMHardDiskDrive -VMName $vmName
    }
    if ($generation -eq 2) {
        if ($SecureBoot) {
            Set-VMFirmware -VMName $vmName -EnableSecureBoot On -SecureBootTemplate MicrosoftUEFICertificateAuthority -FirstBootDevice $boot
        } else {
            Set-VMFirmware -VMName $vmName -EnableSecureBoot Off -FirstBootDevice $boot
        }
    } else {
        Set-VMBios -VMName $vmName -StartupOrder @(if ($extension -eq '.iso') { 'CD', 'IDE', 'LegacyNetworkAdapter', 'Floppy' } else { 'IDE', 'CD', 'LegacyNetworkAdapter', 'Floppy' })
    }
    Start-VM -Name $vmName
    $started = Get-Date
    $events = @($ShotSeconds | ForEach-Object { [pscustomobject]@{ at = $_; kind = 'shot' } }) +
        @($EnterAtSeconds | ForEach-Object { [pscustomobject]@{ at = $_; kind = 'enter' } }) | Sort-Object at
    $shots = @()
    foreach ($event in $events) {
        $wait = $event.at - ((Get-Date) - $started).TotalSeconds
        if ($wait -gt 0) { Start-Sleep -Seconds ([int][Math]::Ceiling($wait)) }
        if ($event.kind -eq 'enter') {
            Send-VmEnter
        } else {
            $shot = "$Name-$($shots.Count + 1).png"
            Save-VmScreen -Path (Join-Path $OutDir $shot)
            $shots += $shot
        }
    }
    $record.state = (Get-VM -Name $vmName).State.ToString()
    $record.shots = $shots
} catch {
    $record.error = $_.Exception.Message
} finally {
    if (Get-VM -Name $vmName -ErrorAction SilentlyContinue) {
        Stop-VM -Name $vmName -TurnOff -Force -ErrorAction SilentlyContinue
        Remove-VM -Name $vmName -Force
    }
    if ($disk -and (Test-Path -LiteralPath $disk)) { Remove-Item -LiteralPath $disk -Force }
    if ($PhysicalDiskNumber -ge 0) { Set-Disk -Number $PhysicalDiskNumber -IsOffline $false }
    # The machine's own folder by its exact path (New-VM -Path made it), never a name pattern.
    $vmFolder = Join-Path $WorkDir $vmName
    if (Test-Path -LiteralPath $vmFolder) { Remove-Item -LiteralPath $vmFolder -Recurse -Force }
    $record.finished = (Get-Date).ToString('s')
    $record | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $OutDir "$Name.json") -Encoding UTF8
}
$record | ConvertTo-Json
