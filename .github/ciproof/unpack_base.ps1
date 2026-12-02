# Lane proof kit: unpacks the base job's configured, built tree into this checkout.
#
# Two timestamp traps, both seen:
# 1. Stored times would be OLDER than the sources of this fresh checkout, and every job would
#    rebuild the base set (the tar-mtime trap, 2026-11-25). So -m: each file gets the time it is
#    extracted at.
# 2. -m alone gives the files DIFFERENT times, in archive order, and files in a folder are archived
#    before the folder's subfolders. build/CMakeFiles/4.4.5/CMakeCCompiler.cmake then comes out
#    newer than build/CMakeFiles/generate.stamp.depend, so every job's first build says "CMake is
#    re-running because generate.stamp is out-of-date", configures again (about 90 s), runs moc
#    again and links sak_utility and the helpers again (run 46301087164, 2026-11-29: 484 s to
#    build ONE test on top of the base; ci.yml's own shards do the same, run 46291614542).
#    So every file under build/ gets ONE time, now: nothing in the tree is newer than anything
#    else in it, and all of it is newer than the sources and the toolchain.
#
# The marker inside the tar names the tree it was built from; a base build of any other tree is
# refused.
param([ValidateSet('base', 'web')][string]$Kind = 'base')
$ErrorActionPreference = 'Stop'
$tar = Join-Path $env:RUNNER_TEMP "t2-$Kind-build.tar"
$sw = [Diagnostics.Stopwatch]::StartNew()
if (Test-Path -LiteralPath "$tar.streamed" -PathType Leaf) {
  # Kit v4.7: fetch_base.py already streamed the tar from the zip into this checkout (CRC-checked).
  Remove-Item -LiteralPath "$tar.streamed"
  "The $Kind build was extracted by the fetch step (streamed from the zip)"
} else {
  if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { throw "no base build at $tar" }
  & "$env:SystemRoot\System32\tar.exe" -xmf $tar
  if ($LASTEXITCODE -ne 0) { throw "tar exited $LASTEXITCODE" }
  Remove-Item -LiteralPath $tar
}
if (-not (Test-Path build/CMakeCache.txt)) { throw 'The base build has no CMakeCache.txt' }
if (-not (Test-Path build/ciproof-base.json)) { throw 'The base build has no kit marker' }
$marker = Get-Content -Raw build/ciproof-base.json | ConvertFrom-Json
if ($marker.tree -ne $env:CIPROOF_TREE) {
  throw "The base build is of tree $($marker.tree), not $env:CIPROOF_TREE"
}
$markerKind = if ($marker.PSObject.Properties['kind']) { [string]$marker.kind } else { 'base' }
if ($markerKind -ne $Kind) { throw "This is a '$markerKind' build; the job needs the '$Kind' one" }
"Unpacked in $([int]$sw.Elapsed.TotalSeconds) s; $Kind build of tree $($marker.tree) from run $($marker.run_id)"
$sw.Restart()
$now = [DateTime]::UtcNow
$files = 0
$failed = 0
foreach ($file in [IO.Directory]::EnumerateFiles((Join-Path (Get-Location).ProviderPath 'build'), '*', [IO.SearchOption]::AllDirectories)) {
  try { [IO.File]::SetLastWriteTimeUtc($file, $now); $files++ } catch { $failed++; if ($failed -le 5) { "could not set the time of ${file}: $($_.Exception.Message)" } }
}
"One time ($($now.ToString('s'))Z) on $files file(s) under build/ in $([int]$sw.Elapsed.TotalSeconds) s; $failed could not be set"
if ($failed -gt 0) { Write-Host "::warning::$failed file(s) under build/ kept their extraction time; the first build may configure again" }
Copy-Item build/ciproof-base.json (Join-Path $env:CIPROOF_PART_DIR 'base-used.json')
