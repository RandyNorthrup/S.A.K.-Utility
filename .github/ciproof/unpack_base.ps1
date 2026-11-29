# Lane proof kit: unpacks the base job's configured, built tree into this checkout.
# -m gives every file the extraction time: the objects, stamps and logs are then newer than this
# checkout's sources, so MSBuild finds the base set up to date and CMake does not configure again.
# Stored times would be OLDER than the sources of this fresh checkout and every job would rebuild
# the base set (the tar-mtime trap, 2026-11-25). The marker inside the tar names the tree it was
# built from; a base build of any other tree is refused.
$ErrorActionPreference = 'Stop'
$tar = Join-Path $env:RUNNER_TEMP 't2-base-build.tar'
if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { throw "no base build at $tar" }
$sw = [Diagnostics.Stopwatch]::StartNew()
& "$env:SystemRoot\System32\tar.exe" -xmf $tar
if ($LASTEXITCODE -ne 0) { throw "tar exited $LASTEXITCODE" }
Remove-Item -LiteralPath $tar
if (-not (Test-Path build/CMakeCache.txt)) { throw 'The base build has no CMakeCache.txt' }
if (-not (Test-Path build/ciproof-base.json)) { throw 'The base build has no kit marker' }
$marker = Get-Content -Raw build/ciproof-base.json | ConvertFrom-Json
if ($marker.tree -ne $env:CIPROOF_TREE) {
  throw "The base build is of tree $($marker.tree), not $env:CIPROOF_TREE"
}
"Unpacked in $([int]$sw.Elapsed.TotalSeconds) s; base build of tree $($marker.tree) from run $($marker.run_id)"
Copy-Item build/ciproof-base.json (Join-Path $env:CIPROOF_PART_DIR 'base-used.json')
