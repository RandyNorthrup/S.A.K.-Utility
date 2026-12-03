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
# Kit v4.9: the same build also carries the web-host unit suites, so the shipping (ON) configuration's
# unit and panel suites run somewhere. Planned together with the page suites.
# Kit v4.9.1: a tree that labels them (web-host-unit) is run BY THE LABEL; a tree without the label by
# the kit's list (common.py WEB_HOST_UNIT_TESTS). In label mode, a listed suite this build defines but
# the label leaves out is "missed" (a failing requirement), so a dropped label cannot shrink coverage.
$kitList = @(& python -I -c "import sys; sys.path.insert(0, r'$env:CIPROOF_KIT'); from common import WEB_HOST_UNIT_TESTS; print(' '.join(WEB_HOST_UNIT_TESTS))").Trim().Split(' ')
function Get-TestNames([string[]]$ShowArguments) {
  $text = (& ctest --interactive-debug-mode 0 --test-dir build -C Release --show-only=json-v1 @ShowArguments) -join "`n"
  if ($LASTEXITCODE -ne 0) { throw "ctest --show-only $($ShowArguments -join ' ') failed with exit code $LASTEXITCODE" }
  return @(($text | ConvertFrom-Json).tests | ForEach-Object { [string]$_.name } | Sort-Object -Unique)
}
$labeled = @(Get-TestNames @('-L', '^web-host-unit$'))
$listRegex = '^(' + (($kitList | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
$defined = @(Get-TestNames @('-R', $listRegex))
if ($labeled.Count -gt 0) {
  $selectedBy = 'label'
  $unit = $labeled
  $unitLabel = '^web-host-unit$'
  $missed = @($defined | Where-Object { $labeled -notcontains $_ })
} else {
  $selectedBy = 'kit list'
  $unit = $defined
  $unitLabel = '^product$'
  $missed = @()
}
$selection = [ordered]@{
  selected_by = $selectedBy; unit_label = $unitLabel; unit = @($unit); kit_list = @($kitList)
  labeled = @($labeled); missed = @($missed)
  extra = @($labeled | Where-Object { $kitList -notcontains $_ })
  absent = @($kitList | Where-Object { $defined -notcontains $_ })
}
$selection | ConvertTo-Json -Depth 3 | Set-Content -Encoding ascii build/ci-web-unit.json
Write-Host "Web-host unit suites selected by $selectedBy ($($unit.Count)): $($unit -join ' ')"
if ($missed.Count) { Write-Host "MISSED (on the kit list, defined here, not labeled web-host-unit): $($missed -join ' ')" }
$names = @($plan.tests) + @($unit)
$arguments['LabelRegex'] = if ($selectedBy -eq 'label') { '^(web-runtime|web-host-unit)$' } else { '^(web-runtime|product)$' }
$arguments['TestRegex'] = '^(' + (($names | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
& (Join-Path $env:CIPROOF_KIT 'plan_ci_build_shards.ps1') @arguments
$plan = Get-Content -Raw build/ci-plan.json | ConvertFrom-Json
Write-Host "Targets: $($plan.build_targets -join ' ')"
Write-Host "Tests:   $($plan.tests -join ' ')"
