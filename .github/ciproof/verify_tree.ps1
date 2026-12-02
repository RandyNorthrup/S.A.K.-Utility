# Lane proof kit: the checked-out snapshot must be the commit asked for, its tree must be the tree
# the lane named, and the checkout must be clean. Runs before anything else touches the tree.
param([Parameter(Mandatory = $true)][string]$Job)
$ErrorActionPreference = 'Stop'
$head = (git rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'git rev-parse HEAD failed' }
$tree = (git rev-parse 'HEAD^{tree}').Trim()
if ($LASTEXITCODE -ne 0) { throw 'git rev-parse HEAD^{tree} failed' }
$dirty = @(git status --porcelain)
if ($LASTEXITCODE -ne 0) { throw 'git status failed' }
"snapshot commit: $head"
"tree:            $tree"
"expected tree:   $env:CIPROOF_TREE"
if ($head -ne $env:CIPROOF_SNAPSHOT) { throw "HEAD is $head, not the snapshot $env:CIPROOF_SNAPSHOT" }
if ($tree -ne $env:CIPROOF_TREE) { throw "TREE MISMATCH: the snapshot's tree is $tree, the lane named $env:CIPROOF_TREE" }
if ($dirty.Count -ne 0) { throw "the checkout is not clean: $($dirty -join '; ')" }
"TREE VERIFIED: $tree (job $Job)"
$part = Join-Path $env:RUNNER_TEMP 'ciproof-part'
New-Item -ItemType Directory -Force -Path $part | Out-Null
"CIPROOF_PART_DIR=$part" | Out-File -Append -Encoding utf8 $env:GITHUB_ENV
$record = [ordered]@{ job = $Job; snapshot = $head; tree = $tree; verified = $true
                      runner_sha = $env:GITHUB_SHA; at = [DateTime]::UtcNow.ToString('s') + 'Z' }
[IO.File]::WriteAllText((Join-Path $part 'tree.json'), ($record | ConvertTo-Json))
