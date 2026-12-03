# Lane proof kit: the page suites' build targets and tests, in the web-host build
# (SAK_WEB_HOST=ON). Writes build/ci-plan.json, which the tree's own Build step reads.
$ErrorActionPreference = 'Stop'
$spec = $env:CIPROOF_SPEC | ConvertFrom-Json
$arguments = @{
  BuildDir = 'build'; ShardCount = 1; ShardIndex = 0; LabelRegex = '^web-runtime$'
  OutFile = 'build/ci-plan.json'; SelectedTestsOnly = $true
}
if ($spec.web.regex) { $arguments['TestRegex'] = [string]$spec.web.regex }
& (Join-Path $env:CIPROOF_KIT 'plan_ci_build_shards.ps1') @arguments
$plan = Get-Content -Raw build/ci-plan.json | ConvertFrom-Json
# Kit v4.9: the same build also carries the web-host unit suites (common.py WEB_HOST_UNIT_TESTS), product
# label, so the shipping (ON) configuration's unit and panel suites run somewhere. Planned together.
$unit = @(& python -I -c "import sys; sys.path.insert(0, r'$env:CIPROOF_KIT'); from common import WEB_HOST_UNIT_TESTS; print(' '.join(WEB_HOST_UNIT_TESTS))").Trim().Split(' ')
$names = @($plan.tests) + $unit
$arguments['LabelRegex'] = '^(web-runtime|product)$'
$arguments['TestRegex'] = '^(' + (($names | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
& (Join-Path $env:CIPROOF_KIT 'plan_ci_build_shards.ps1') @arguments
$plan = Get-Content -Raw build/ci-plan.json | ConvertFrom-Json
Write-Host "Targets: $($plan.build_targets -join ' ')"
Write-Host "Tests:   $($plan.tests -join ' ')"
