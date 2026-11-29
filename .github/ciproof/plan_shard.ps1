# Lane proof kit: this shard's build targets and tests, from the kit's copy of the planner (a lane
# tree older than the build-once commit has a planner without the base set). Writes
# build/ci-plan.json, the file the tree's own Build, Test and elevated steps read.
$ErrorActionPreference = 'Stop'
$spec = $env:CIPROOF_SPEC | ConvertFrom-Json
$arguments = @{
  BuildDir = 'build'; ShardCount = [int]$env:SHARD_COUNT; ShardIndex = [int]$env:SHARD_INDEX
  LabelRegex = $env:T2_LABELS; OutFile = 'build/ci-plan.json'
}
if ($spec.tests.exclude) { $arguments['ExcludeRegex'] = [string]$spec.tests.exclude }
if ($spec.tests.mode -ne 'full') {
  $arguments['TestRegex'] = [string]$spec.tests.regex
  $arguments['SelectedTestsOnly'] = $true
}
& (Join-Path $env:CIPROOF_KIT 'plan_ci_build_shards.ps1') @arguments
$plan = Get-Content -Raw build/ci-plan.json | ConvertFrom-Json
$tests = @($plan.tests)
Write-Host "Targets: $($plan.build_targets -join ' ')"
Write-Host "Tests:   $($tests -join ' ')"
$empty = $tests.Count -eq 0
if ($empty) { Write-Host 'This shard has no test in a narrowed selection: nothing to build or run here.' }
"empty=$(if ($empty) { 'true' } else { 'false' })" | Out-File -Append -Encoding utf8 $env:GITHUB_OUTPUT
$summary = [ordered]@{ shard = [int]$env:SHARD_INDEX; shard_count = [int]$env:SHARD_COUNT
                       tests = $tests; digest = $plan.digest; empty = $empty }
[IO.File]::WriteAllText((Join-Path $env:CIPROOF_PART_DIR 'shard-plan.json'), ($summary | ConvertTo-Json -Depth 4))
