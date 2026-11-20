# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Runs S.A.K.'s live browser-control suites against a build, on a disposable test PC ONLY.
#
# The suites start a dedicated Chrome for Testing and rewrite the current user's Chrome
# native-messaging registration for S.A.K.'s host, and the extension's browser policy that lets it
# reach that host, while they run (they put both back afterwards; the policy needs an elevated run).
# That is never done on a technician's or developer's own PC, so this script refuses to run
# anywhere but the lab's test PCs (testpc1 is PATIO01, testpc2 is TESTPC2). It is not a CTest
# test: CI and the developer workstation never run it.
#
# Usage (on the test PC):
#   pwsh -NoProfile -File tests\e2e\run_live_e2e.ps1 -Chrome <chrome.exe> -Sak <sak_utility.exe>
#        [-Suite user_interference|policy_gate] [-Out <report.json>]

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Chrome,
    [Parameter(Mandatory = $true)][string]$Sak,
    [ValidateSet('user_interference', 'policy_gate')][string]$Suite = 'user_interference',
    [string]$Out = ''
)

$ErrorActionPreference = 'Stop'
$allowed = @('TESTPC2', 'PATIO01')
if ($allowed -notcontains $env:COMPUTERNAME) {
    throw "The live browser suites run only on the lab's disposable test PCs ($($allowed -join ', ')); this is $env:COMPUTERNAME."
}
foreach ($required in @($Chrome, $Sak)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Not found: $required"
    }
}
$node = (Get-Command node -ErrorAction Stop).Source
$script = Join-Path $PSScriptRoot "$($Suite)_e2e.mjs"
$output = & $node $script "--chrome=$Chrome" "--sak=$Sak"
$code = $LASTEXITCODE
if ($Out) {
    $output | Set-Content -LiteralPath $Out -Encoding UTF8
}
$output
"LIVE E2E EXIT ($Suite): $code"
exit $code
