# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

# Sanitize Disk: an NVMe drive's own erase of all of its user data, Block Erase or Crypto Erase, sent
# through Windows' IOCTL_STORAGE_REINITIALIZE_MEDIA. Sak.NvmeSanitize (sak_script_types.dll, loaded
# ahead of this script) talks to the drive; the four Read/Start functions just below are the only
# places it is called, so a test stands in for the drive there, and every decision is in the
# functions after them. Once the drive has the command, nothing stops it, not even a power cycle:
# its Begin marker says so to the application, which then offers no Cancel.

$script:sakSanitizePollSeconds = 5
# How long the drive may take before the script stops following it (the drive goes on).
$script:sakSanitizeLimitSeconds = 21600
# How often the Log says how far the drive is.
$script:sakSanitizeLogEverySeconds = 30
# The time left is worked out only after this long, so one reading's step is not all of it.
$script:sakSanitizeMeasureSeconds = 15

function Read-SakNvmeIdentify {
  param([int]$DiskNumber)
  , [Sak.NvmeSanitize]::ReadIdentifyController($DiskNumber)
}

function Read-SakNvmeSanitizeLog {
  param([int]$DiskNumber)
  , [Sak.NvmeSanitize]::ReadSanitizeStatusLog($DiskNumber)
}

function Start-SakNvmeSanitizeCommand {
  param([int]$DiskNumber, [int]$MethodCode)
  [Sak.NvmeSanitize]::Start($DiskNumber, $MethodCode, $script:sakSanitizeLimitSeconds)
}

function Read-SakDiskSample {
  param([int]$DiskNumber, [uint64]$Size)
  [Sak.NvmeSanitize]::ReadSample($DiskNumber, [int64]$Size)
}

# What Windows says of the disk: its bus, whether the running Windows is on it, and every volume on
# it mounted where a person reaches it (a drive letter or a folder).
function Get-SakSanitizeDiskFacts {
  param([int]$DiskNumber)
  $disk = Get-Disk -Number $DiskNumber -ErrorAction Stop
  $paths = @()
  if ("$($disk.PartitionStyle)" -ne 'RAW') {
    $partitions = @()
    try {
      $partitions = @(Get-Partition -DiskNumber $DiskNumber -ErrorAction Stop)
    } catch {
      # A disk with a table and no partition in it: Windows says it has none, and that is all.
      if ("$($_.CategoryInfo.Category)" -ne 'ObjectNotFound') { throw }
    }
    $paths = @($partitions | ForEach-Object { @($_.AccessPaths) } |
        Where-Object { $_ -and "$_" -notlike '\\?\Volume*' })
  }
  [pscustomobject]@{
    BusType = "$($disk.BusType)"
    IsBoot = [bool]$disk.IsBoot
    IsSystem = [bool]$disk.IsSystem
    MountPaths = @($paths)
    Size = [uint64]$disk.Size
  }
}

function Get-SakSanitizeMethodText {
  param([string]$Method)
  switch ($Method) {
    'block-erase' { 'Block Erase' }
    'crypto-erase' { 'Crypto Erase' }
    'overwrite' { 'Overwrite' }
    default { $Method }
  }
}

# Windows' request names Block Erase 1 and Crypto Erase 2; it has no Overwrite.
function Get-SakSanitizeMethodCode {
  param([string]$Method)
  switch ($Method) {
    'block-erase' { return 1 }
    'crypto-erase' { return 2 }
  }
  throw "Sanitize method '$Method' is not one Windows can send (Block Erase or Crypto Erase). Nothing was changed."
}

# Every reason the drive may not be sanitized now, as the drive and Windows answer: each one stops
# the script before anything is sent.
function Assert-SakSanitizeAllowed {
  param([int]$DiskNumber, [string]$Method, $Facts, [string]$Offered, $Status)
  if ($Facts.BusType -ne 'NVMe') {
    throw "Disk $DiskNumber is not an NVMe drive (Windows says '$($Facts.BusType)'): Sanitize is an NVMe command. Nothing was changed."
  }
  if ($Facts.IsBoot -or $Facts.IsSystem) {
    throw "Disk $DiskNumber holds the running Windows or what it starts from, so it is not sanitized. Nothing was changed."
  }
  if (@($Facts.MountPaths).Count -gt 0) {
    throw "Disk $DiskNumber has mounted volumes ($(@($Facts.MountPaths) -join ', ')): remove their drive letters and folder paths first. Nothing was changed."
  }
  $methods = @("$Offered".Split(',') | Where-Object { $_ })
  if ($methods -notcontains $Method) {
    $offeredText = if ($methods.Count -gt 0) { (@($methods | ForEach-Object { Get-SakSanitizeMethodText $_ }) -join ', ') } else { 'none' }
    throw "Disk $DiskNumber does not offer $(Get-SakSanitizeMethodText $Method) (it offers: $offeredText). Nothing was changed."
  }
  if ($Status.InProgress) {
    throw "Disk $DiskNumber is already sanitizing ($($Status.Percent)% done). Nothing was sent: wait for it to finish, then look at the disk again."
  }
}

# "about 4 minutes", "about 1 hour 5 minutes", "less than a minute".
function Get-SakSanitizeDurationText {
  param([double]$Seconds)
  if ($Seconds -lt 60) { return 'less than a minute' }
  $minutes = [int][math]::Ceiling($Seconds / 60)
  if ($minutes -lt 60) { return "about $minutes minute$(if ($minutes -ne 1) { 's' })" }
  $hours = [int][math]::Floor($minutes / 60)
  $rest = $minutes % 60
  $hourText = "$hours hour$(if ($hours -ne 1) { 's' })"
  if ($rest -eq 0) { return "about $hourText" }
  return "about $hourText $rest minute$(if ($rest -ne 1) { 's' })"
}

# The seconds left, or -1 when they cannot be said yet: the drive's own estimate for the method less
# the time gone, while the drive gives one and it has not run past it; else the rate measured so far.
function Get-SakSanitizeSecondsLeft {
  param([int]$Percent, [double]$ElapsedSeconds, [long]$DriveEstimateSeconds)
  if ($DriveEstimateSeconds -gt 0 -and $ElapsedSeconds -lt $DriveEstimateSeconds) {
    return [double]($DriveEstimateSeconds - $ElapsedSeconds)
  }
  if ($Percent -le 0 -or $ElapsedSeconds -lt $script:sakSanitizeMeasureSeconds) { return -1 }
  return [double]($ElapsedSeconds * (100 - $Percent) / $Percent)
}

function Get-SakSanitizeProgressText {
  param([int]$DiskNumber, [int]$Percent, [double]$ElapsedSeconds, [long]$DriveEstimateSeconds)
  $left = Get-SakSanitizeSecondsLeft -Percent $Percent -ElapsedSeconds $ElapsedSeconds -DriveEstimateSeconds $DriveEstimateSeconds
  if ($left -lt 0) { return "Sanitizing Disk ${DiskNumber}: $Percent% done; the time left is being worked out." }
  return "Sanitizing Disk ${DiskNumber}: $Percent% done, $(Get-SakSanitizeDurationText $left) left."
}

function Get-SakSanitizeDriveEstimate {
  param([string]$Method, $Status)
  if ($Method -eq 'crypto-erase') { return [long]$Status.EstimateCryptoErase }
  return [long]$Status.EstimateBlockErase
}

# Follows the drive through its Sanitize Status log page until Windows' request has returned and the
# drive no longer says it is sanitizing. Each reading goes to the application as a Progress marker,
# and every so often to the Log as a sentence. Returns the last reading.
function Wait-SakNvmeSanitize {
  param([int]$DiskNumber, [string]$Method, $Run)
  $clock = [System.Diagnostics.Stopwatch]::StartNew()
  $saidAt = -$script:sakSanitizeLogEverySeconds
  while ($true) {
    $status = [Sak.NvmeSanitize]::ReadStatus((Read-SakNvmeSanitizeLog -DiskNumber $DiskNumber))
    $elapsed = $clock.Elapsed.TotalSeconds
    if ($status.InProgress) {
      [Console]::Out.WriteLine(('SAK-WINDOWS-CONTINUES|PROGRESS|sanitize|{0}' -f $status.Percent))
      [Console]::Out.Flush()
      if ($elapsed - $saidAt -ge $script:sakSanitizeLogEverySeconds) {
        # Straight to stdout: this function's value is its caller's, so nothing else goes on the
        # pipeline.
        [Console]::Out.WriteLine((Get-SakSanitizeProgressText -DiskNumber $DiskNumber -Percent $status.Percent -ElapsedSeconds $elapsed -DriveEstimateSeconds (Get-SakSanitizeDriveEstimate -Method $Method -Status $status)))
        [Console]::Out.Flush()
        $saidAt = $elapsed
      }
    } elseif ($Run.Done) {
      return $status
    }
    if ($elapsed -ge $script:sakSanitizeLimitSeconds) {
      throw "Disk $DiskNumber was still sanitizing after $(Get-SakSanitizeDurationText $elapsed). The drive goes on with it; look at the disk again later."
    }
    Start-Sleep -Seconds $script:sakSanitizePollSeconds
  }
}

# Whether a sample is one byte over and over (a blank drive): a sanitize can leave that unchanged.
function Test-SakSampleUniform {
  param([string]$Sample)
  $hex = "$Sample".Replace(',', '')
  if ($hex.Length -lt 2) { return $true }
  $first = $hex.Substring(0, 2)
  return ($hex -replace [regex]::Escape($first), '').Length -eq 0
}

# What the drive says it did, and what reading it back shows. Block Erase leaves a pattern the
# vendor chose, not zeros, so the data read back is compared with what was there before, never
# with zeros.
function Complete-SakNvmeSanitize {
  param([int]$DiskNumber, [string]$Method, $Run, $Status, [string]$SampleBefore, [string]$SampleAfter)
  $methodText = Get-SakSanitizeMethodText $Method
  if ($Run.Error) {
    throw "Windows did not sanitize Disk ${DiskNumber}: $($Run.Error)"
  }
  if ($Status.Failed) {
    throw "Disk $DiskNumber reports that the sanitize failed (its Sanitize Status log page). Its data may be partly erased: run Sanitize Disk again."
  }
  if (-not $Status.Completed) {
    throw "Disk $DiskNumber does not report the sanitize as completed (Sanitize Status $($Status.State)). Treat the drive as not erased."
  }
  if ($SampleAfter -ceq $SampleBefore -and -not (Test-SakSampleUniform $SampleBefore)) {
    throw "Disk $DiskNumber reports the sanitize completed, but what reads back at its start, middle and end is what was there before. Treat the drive as not erased."
  }
  $erased = if ($Status.GlobalDataErased) { ' and that no user data has been written since' } else { '' }
  $readBack = if ($SampleAfter -ceq $SampleBefore) { 'reads back as it did before (one value throughout)' } else { 'reads back differently from before' }
  Write-Output "Disk $DiskNumber sanitized by the drive ($methodText): the drive reports the sanitize completed$erased. What was at its start, middle and end $readBack."
}

function Invoke-SakNvmeSanitize {
  param([int]$DiskNumber, [string]$Method)
  $code = Get-SakSanitizeMethodCode $Method
  $facts = Get-SakSanitizeDiskFacts -DiskNumber $DiskNumber
  $offered = [Sak.NvmeSanitize]::MethodsText((Read-SakNvmeIdentify -DiskNumber $DiskNumber))
  $before = [Sak.NvmeSanitize]::ReadStatus((Read-SakNvmeSanitizeLog -DiskNumber $DiskNumber))
  Assert-SakSanitizeAllowed -DiskNumber $DiskNumber -Method $Method -Facts $facts -Offered $offered -Status $before
  $sampleBefore = Read-SakDiskSample -DiskNumber $DiskNumber -Size $facts.Size
  Write-Output "Disk ${DiskNumber}: sending $(Get-SakSanitizeMethodText $Method) to the drive. It cannot be stopped once it starts."
  [Console]::Out.WriteLine(('SAK-WINDOWS-CONTINUES|BEGIN|sanitize|{0}' -f [uint64]$facts.Size))
  [Console]::Out.Flush()
  try {
    $run = Start-SakNvmeSanitizeCommand -DiskNumber $DiskNumber -MethodCode $code
    $final = Wait-SakNvmeSanitize -DiskNumber $DiskNumber -Method $Method -Run $run
  } finally {
    [Console]::Out.WriteLine('SAK-WINDOWS-CONTINUES|END|sanitize')
    [Console]::Out.Flush()
  }
  $sampleAfter = Read-SakDiskSample -DiskNumber $DiskNumber -Size $facts.Size
  Complete-SakNvmeSanitize -DiskNumber $DiskNumber -Method $Method -Run $run -Status $final -SampleBefore $sampleBefore -SampleAfter $sampleAfter
}
