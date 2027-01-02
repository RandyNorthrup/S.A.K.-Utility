# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Verifies the Partition Manager certification matrix against what can actually run it.

.DESCRIPTION
    Static release gate. It changes no disk. The matrix is generated, so it must be what its
    generator writes; each row must have a body that can run it, each step an operation the step
    client can build, and each check a test the verifier knows. A row nothing can run, or a check
    nothing can evaluate, would otherwise sit in the matrix reading as a promise.
#>

[CmdletBinding()]
param(
    [string]$ProjectRoot = ""
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($ProjectRoot)) {
    $ProjectRoot = Split-Path -Parent $PSScriptRoot
}

function Assert-Condition {
    param([Parameter(Mandatory = $true)] [bool]$Condition, [Parameter(Mandatory = $true)] [string]$Message)
    if (-not $Condition) { throw $Message }
}

$knownTests = @('equals', 'equals_path', 'differs_from_path', 'spins_by_rotation_path', 'at_least', 'is_true', 'is_false', 'contains')
$knownClasses = @('virtual_disk', 'virtual_machine', 'physical', 'emulated_sata')
# What a supplementary row may narrow (v0.9.4): the guest's Windows build, and the emulated device's fields.
$knownDeviceFields = @('bus_type', 'model', 'media_type')
$knownExpectations = @('success', 'refused', 'failed')

$matrix = Get-Content -LiteralPath (Join-Path $ProjectRoot 'certification\PARTITION_MANAGER_CERTIFICATION_MATRIX.json') -Raw | ConvertFrom-Json
Assert-Condition ($matrix.schema_version -eq 2) "Unsupported Partition Manager certification matrix schema_version: $($matrix.schema_version)"

& python (Join-Path $ProjectRoot 'scripts\generate_partition_manager_matrix.py') --root $ProjectRoot --check | Out-Null
Assert-Condition ($LASTEXITCODE -eq 0) 'The certification matrix is not what scripts/generate_partition_manager_matrix.py writes. It is never edited by hand.'

$bodies = Get-Content -LiteralPath (Join-Path $ProjectRoot 'scripts\partition_manager_certification_row_bodies.ps1') -Raw
$stepClient = Get-Content -LiteralPath (Join-Path $ProjectRoot 'tests\certification\partition_manager_scenario_step.cpp') -Raw
$vhdRows = @($matrix.vhd_scenarios)
$externalRows = @($matrix.external_gates)
$supplementaryRows = @($matrix.supplementary_gates)
Assert-Condition ($vhdRows.Count -gt 0) 'Certification matrix has no VHD scenarios'
Assert-Condition ($externalRows.Count -gt 0) 'Certification matrix has no external gates'

$seen = @{}
$levelIds = @(@($vhdRows + $externalRows) | ForEach-Object { "$($_.id)" })
foreach ($row in @($vhdRows + $externalRows + $supplementaryRows)) {
    $id = "$($row.id)"
    Assert-Condition (-not [string]::IsNullOrWhiteSpace($id)) 'A row has no id'
    Assert-Condition (-not $seen.ContainsKey($id)) "The matrix names $id twice"
    $seen[$id] = $true
    Assert-Condition (-not [string]::IsNullOrWhiteSpace("$($row.name)")) "$id has no name"
    Assert-Condition (-not [string]::IsNullOrWhiteSpace("$($row.not_proved)")) "$id does not say what it leaves unproved"
    $supplementary = $supplementaryRows -contains $row
    $bodyId = $id
    if ($supplementary -and $id -cmatch '^sanitize\.') {
        # An operation's own supplementary row (v0.9.4, NVMe Sanitize): no copy, a body of its own, and
        # it may rest on a real device. It still never feeds the level.
        Assert-Condition ($null -eq $row.PSObject.Properties['base']) "$id is an operation's own row and copies another"
        Assert-Condition (@($row.ran_on.accepted) -cnotcontains 'emulated_sata') "$id accepts an emulated device"
    } elseif ($supplementary) {
        # A supplementary row copies a level-bearing row, and runs that row's body.
        $bodyId = "$($row.base)"
        Assert-Condition ($levelIds -ccontains $bodyId) "$id copies $bodyId, which is not a vhd_scenarios or external_gates row"
        Assert-Condition ($id -cmatch '^(win10|sata)\.') "$id is a supplementary row without the win10. or sata. prefix"
        Assert-Condition ($id.Split('.', 2)[1] -ceq $bodyId.Split('.', 2)[1]) "$id does not carry the name of $bodyId"
        Assert-Condition (-not $row.ran_on.physical_claim) "$id is supplementary, and so cannot be the claim a real device rests on"
        Assert-Condition (@($row.ran_on.accepted) -cnotcontains 'physical') "$id is supplementary and accepts a real device"
        $builds = $row.ran_on.PSObject.Properties['guest_os_build']
        $device = $row.ran_on.PSObject.Properties['device_requirement']
        Assert-Condition ($null -ne $builds -or $null -ne $device) "$id narrows nothing, so it adds nothing to its base row"
        if ($null -ne $builds) { Assert-Condition (@($builds.Value | Where-Object { "$_" -cnotmatch '^\d+$' }).Count -eq 0) "$id names a guest build that is not a number" }
        if ($null -ne $device) {
            foreach ($field in $device.Value.PSObject.Properties) { Assert-Condition ($knownDeviceFields -ccontains $field.Name) "$id narrows an unknown device field: $($field.Name)" }
        }
    } else {
        Assert-Condition ($null -eq $row.PSObject.Properties['base']) "$id is level-bearing and copies another row"
        Assert-Condition (@($row.ran_on.accepted) -cnotcontains 'emulated_sata') "$id is level-bearing and accepts an emulated device"
    }
    Assert-Condition ($bodies.Contains("CertRowBodies['$bodyId']")) "$id has no row body in partition_manager_certification_row_bodies.ps1"
    Assert-Condition (@('unelevated', 'elevated') -ccontains "$($row.client)") "$id names an unknown client: $($row.client)"
    $accepted = @($row.ran_on.accepted)
    Assert-Condition ($accepted.Count -gt 0) "$id accepts no media"
    foreach ($class in $accepted) { Assert-Condition ($knownClasses -ccontains "$class") "$id accepts an unknown media class: $class" }
    Assert-Condition ($row.ran_on.physical_claim -is [bool]) "$id does not say whether its claim needs a real device"
    if ($row.ran_on.physical_claim) { Assert-Condition ($accepted -ccontains 'physical') "$id claims a device and does not accept one" }
    $steps = @($row.steps)
    Assert-Condition ($steps.Count -gt 0) "$id runs nothing"
    $stepIds = @{}
    foreach ($step in $steps) {
        Assert-Condition (-not $stepIds.ContainsKey("$($step.id)")) "$id names step $($step.id) twice"
        $stepIds["$($step.id)"] = $true
        Assert-Condition ($knownExpectations -ccontains "$($step.expect)") "$id step $($step.id) expects $($step.expect)"
        Assert-Condition ($stepClient.Contains("QStringLiteral(`"$($step.operation)`")")) "$id step $($step.id) asks for $($step.operation), which the step client cannot build"
    }
    $checks = @($row.checks)
    Assert-Condition ($checks.Count -gt 0) "$id checks nothing, so nothing could fail it"
    $contracts = @{}
    foreach ($check in $checks) {
        Assert-Condition (-not [string]::IsNullOrWhiteSpace("$($check.contract)")) "$id has a check with no name"
        Assert-Condition (-not $contracts.ContainsKey("$($check.contract)")) "$id names the check $($check.contract) twice"
        $contracts["$($check.contract)"] = $true
        $tests = @($check.PSObject.Properties | Where-Object { $knownTests -ccontains $_.Name })
        Assert-Condition ($tests.Count -eq 1) "$id check $($check.contract) must hold exactly one test"
    }
}

Write-Host "Partition Manager certification matrix integrity passed: $($vhdRows.Count) VHD rows, $($externalRows.Count) other rows, $($supplementaryRows.Count) supplementary rows."
