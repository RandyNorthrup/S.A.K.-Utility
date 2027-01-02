# Runner only: the old and the new sak_script_types.dll against a virtual disk of their own.
param([string]$OldDir, [string]$NewDir, [string]$Work)
$ErrorActionPreference = 'Stop'
if (-not $env:GITHUB_ACTIONS) { throw 'GitHub runner only' }
New-Item -ItemType Directory -Force $Work | Out-Null
$vhd = Join-Path $Work 'proof.vhdx'
function Invoke-DiskPart([string[]]$Lines) {
    $file = Join-Path $Work 'dp.txt'; Set-Content -LiteralPath $file -Value $Lines -Encoding ascii
    $out = diskpart.exe /s $file; if ($LASTEXITCODE -ne 0) { throw ($out -join "`n") }
}
Invoke-DiskPart "create vdisk file=""$vhd"" maximum=300 type=expandable", 'attach vdisk', 'convert gpt', 'create partition primary size=100', 'format fs=ntfs quick label=PROOF', 'assign letter=S'
$disk = Get-Partition -DriveLetter S | Get-Disk
if ($disk.BusType -ne 'File Backed Virtual' -or $disk.Size -ne 300MB) { throw "Not the virtual disk: $($disk.BusType) $($disk.Size)" }
$part = Get-Partition -DriveLetter S
$path = "\\?\GLOBALROOT\Device\Harddisk$($disk.Number)\Partition$($part.PartitionNumber)"
"disk $($disk.Number), $path, $($part.Size) bytes"
$probe = @'
param([string]$Dll, [int]$Disk, [string]$Path, [long]$Size, [string]$Mode)
$ErrorActionPreference = 'Stop'
[void][Reflection.Assembly]::Load([IO.File]::ReadAllBytes($Dll))
if ($Mode -eq 'hold') { $s = [Sak.RawPartitionWrite]::Open($Path); Start-Sleep 4; $s.Dispose(); exit 0 }
function Say($name, [scriptblock]$b, [switch]$Timed) {
    $w = [Diagnostics.Stopwatch]::StartNew()
    try { $r = & $b; $t = "ok $r" } catch {
        $e = $_.Exception; while ($e -is [Management.Automation.MethodInvocationException] -and $e.InnerException) { $e = $e.InnerException }
        $t = "$($e.GetType().Name) $(if ($e -is [ComponentModel.Win32Exception]) { $e.NativeErrorCode }) $($e.Message)"
    }
    "$name -> $t$(if ($Timed) { " [waited: $(if ($w.Elapsed.TotalSeconds -ge 9) { 'the full ten seconds' } elseif ($w.Elapsed.TotalSeconds -ge 1.5) { 'a while' } else { 'no' })]" })"
}
Say 'release a free partition' { [Sak.RawPartitionWrite]::Release($Path) } -Timed
$f = [IO.File]::Open('S:\held.txt', 'OpenOrCreate', 'ReadWrite', 'None')
Say 'release with a file open on it' { [Sak.RawPartitionWrite]::Release($Path) } -Timed
$f.Dispose()
Say 'release after the file closed' { [Sak.RawPartitionWrite]::Release($Path) }
$s = [Sak.RawPartitionWrite]::Open($Path)
Say 'a second taker while it is taken' { [Sak.RawPartitionWrite]::Release($Path) } -Timed
$s.Dispose()
$p = Start-Process powershell.exe -PassThru -WindowStyle Hidden -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath, '-Dll', $Dll, '-Disk', $Disk, '-Path', $Path, '-Size', $Size, '-Mode', 'hold'
Start-Sleep -Milliseconds 1800
Say 'a taker that comes while another holds it, and gets it' { [Sak.RawPartitionWrite]::Release($Path) } -Timed
$p.WaitForExit()
Say 'verify read of the disk' {
    $m = New-Object Sak.MediaReadStream "\\.\PhysicalDrive$Disk", $true; $b = New-Object byte[] 1048576
    $n = 0; while ($n -lt $b.Length) { $k = $m.Read($b, $n, $b.Length - $n); if ($k -le 0) { break }; $n += $k }
    $h = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b)); $l = $m.Length; $m.Dispose(); "$l $n $($h.Length)" }
Say 'lock the source' { $h = [Sak.CopyVolumeLock]::Acquire('\\.\S:'); try { [Sak.CopyVolumeLock]::AllowExtendedRead($h); [Sak.CopyVolumeLock]::Verify($h, $Disk, 999, $true) } finally { $h.Dispose() } }
Say 'source is the wrong disk' { $h = [Sak.CopyVolumeLock]::Acquire('\\.\S:'); try { [Sak.CopyVolumeLock]::Verify($h, 999, 1, $false) } finally { $h.Dispose() } }
Say 'disk attributes' { $h = [Sak.CopyVolumeLock]::OpenDiskControl("\\.\PhysicalDrive$Disk", $Disk); try { [Sak.CopyVolumeLock]::ReadDiskAttributes($h) } finally { $h.Dispose() } }
Say 'sanitize on a disk that has none' {
    $r = [Sak.NvmeSanitize]::Start($Disk, 1, 30); $w = [Diagnostics.Stopwatch]::StartNew()
    while (-not $r.Done -and $w.Elapsed.TotalSeconds -lt 40) { Start-Sleep -Milliseconds 50 }
    "done=$($r.Done) error=$($r.Error)" }
Say 'the disk is free when it is done' { [Sak.RawPartitionWrite]::Release($Path) } -Timed
Say 'clear the edges' { [Sak.RawPartitionWrite]::ClearFileSystem($Path, $Size)
    $s = [Sak.RawPartitionWrite]::Open($Path); $b = New-Object byte[] 4096; [void]$s.Read($b, 0, 4096); $s.Dispose(); "first 4 KiB sum $(($b | Measure-Object -Sum).Sum)" }
'@
$script = Join-Path $Work 'probe.ps1'; Set-Content -LiteralPath $script -Value $probe -Encoding ascii
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$answers = @{}
foreach ($kind in 'old', 'new') {
    $dir = if ($kind -eq 'old') { $OldDir } else { $NewDir }
    $dll = Join-Path $Work "$kind.dll"
    & $csc /nologo /noconfig /target:library /optimize+ /warnaserror+ /reference:System.dll "/out:$dll" (Join-Path $dir sak_script_types.cs) (Join-Path $dir os_migration_native.cs) (Join-Path $dir dynamic_disk_probe.cs)
    if ($LASTEXITCODE -ne 0) { throw "csc $kind" }
    Format-Volume -DriveLetter S -FileSystem NTFS -Force | Out-Null
    $answers[$kind] = @(powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script -Dll $dll -Disk $disk.Number -Path $path -Size $part.Size)
    "=== $kind"; $answers[$kind]
}
Invoke-DiskPart "select vdisk file=""$vhd""", 'detach vdisk'
'detached'
$diff = Compare-Object $answers.old $answers.new
if ($diff) { $diff | Format-Table -AutoSize -Wrap | Out-String -Width 300; exit 1 }
if ($answers.new.Count -lt 14) { throw "only $($answers.new.Count) answers" }
"SAME: $($answers.new.Count) answers"
exit 0
