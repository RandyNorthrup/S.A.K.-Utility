# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Tests scripts/check_label_colons.ps1: a new label colon fails, other colons pass, the
    baseline's two directions, the changed-files and whole-tree scopes, and that the repository
    passes it.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$Script:Gate = Join-Path $PSScriptRoot 'check_label_colons.ps1'
$Script:Failures = New-Object System.Collections.Generic.List[string]
$Script:Passes = 0

function Assert-That {
    param([bool]$Condition, [string]$Name, [string]$Detail = '')
    if ($Condition) { $Script:Passes++ } else { $Script:Failures.Add("$Name $Detail") }
}

function Invoke-Gate {
    # The gate on a tree of source files and this baseline, as pre-commit runs it on the first file
    # (or on the whole tree with -Tree, or with the given -Changed paths).
    param([string]$Name, [hashtable]$Sources, [string[]]$Baseline = @(), [switch]$Tree,
        [string[]]$Changed = @())
    $root = Join-Path ([IO.Path]::GetTempPath()) "sak-label-colon-gate-$PID-$Name"
    $baselineFile = Join-Path $root 'scripts/label_colon_baseline.txt'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $baselineFile), (Join-Path $root 'src') | Out-Null
    foreach ($relative in $Sources.Keys) {
        $file = Join-Path $root $relative
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $file) | Out-Null
        [IO.File]::WriteAllLines($file, [string[]]$Sources[$relative])
    }
    [IO.File]::WriteAllLines($baselineFile, [string[]]$Baseline)
    try {
        # 'Continue' in this scope only: Windows PowerShell 5.1 turns a redirected stderr line into a
        # terminating error under 'Stop' before $LASTEXITCODE can be read.
        $ErrorActionPreference = 'Continue'
        $arguments = @('-NoProfile', '-NonInteractive', '-File', $Script:Gate, '-Root', $root)
        if (-not $Tree) {
            if ($Changed.Count -gt 0) { $arguments += $Changed } else { $arguments += @($Sources.Keys)[0] }
        }
        $output = & (Get-Process -Id $PID).Path @arguments 2>&1
        return [pscustomobject]@{ code = $LASTEXITCODE; text = (@($output | ForEach-Object { "$_" }) -join "`n") }
    } finally { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
}

$label = @('void f() {', '    form->addRow(tr("Name:"), edit);', '}')
$entry = "src/gui/sample.cpp`tName:"

# What fails: a form label with a trailing colon, in C++ and in a .ui file.
$run = Invoke-Gate -Name 'new' -Sources @{ 'src/gui/sample.cpp' = $label }
Assert-That ($run.code -ne 0 -and $run.text -match 'NEW LABEL WITH A TRAILING COLON src/gui/sample\.cpp: Name:') 'A new label colon fails the gate' $run.text
$run = Invoke-Gate -Name 'new-qlabel' -Sources @{ 'src/gui/sample.cpp' = @('void f() {', '    auto* l = new QLabel(tr("Status:"), this);', '}') }
Assert-That ($run.code -ne 0 -and $run.text -match 'NEW LABEL WITH A TRAILING COLON') 'A new QLabel colon fails the gate' $run.text
$ui = @('<ui version="4.0">', ' <widget class="QLabel" name="l">', '  <property name="text"><string>Path:</string></property>', ' </widget>', '</ui>')
$run = Invoke-Gate -Name 'new-ui' -Sources @{ 'src/gui/dialog.ui' = $ui }
Assert-That ($run.code -ne 0 -and $run.text -match 'NEW LABEL WITH A TRAILING COLON src/gui/dialog\.ui: Path:') 'A new .ui label colon fails the gate' $run.text

# What passes: a label without a colon, and colons that are not labels.
foreach ($case in @(
        @{ name = 'no-colon'; lines = @('void f() {', '    form->addRow(tr("Name"), edit);', '}') },
        @{ name = 'log'; lines = @('void f() {', '    sak::logInfo("Path:");', '}') },
        @{ name = 'tooltip'; lines = @('void f() {', '    button->setToolTip(tr("Path:"));', '}') },
        @{ name = 'format'; lines = @('void f() {', '    auto* l = new QLabel(tr("Size %1:").arg(size), this);', '}') },
        @{ name = 'drive'; lines = @('void f() {', '    auto* l = new QLabel(QStringLiteral("C:"), this);', '}') },
        @{ name = 'time'; lines = @('void f() {', '    auto* l = new QLabel(tr("At 12:30:"), this);', '}') },
        @{ name = 'comment'; lines = @('void f() {', '    // form->addRow(tr("Name:"), edit);', '}') })) {
    $run = Invoke-Gate -Name $case.name -Sources @{ 'src/gui/sample.cpp' = $case.lines }
    Assert-That ($run.code -eq 0) "A string that is not a label colon passes [$($case.name)]" $run.text
}

# The baseline: a listed label passes, a second one like it fails, and an entry whose colon is gone fails.
$run = Invoke-Gate -Name 'baselined' -Sources @{ 'src/gui/sample.cpp' = $label } -Baseline @('# header', $entry)
Assert-That ($run.code -eq 0) 'A baselined label passes (report-only)' $run.text
$run = Invoke-Gate -Name 'baselined-tree' -Sources @{ 'src/gui/sample.cpp' = $label } -Baseline @($entry) -Tree
Assert-That ($run.code -eq 0 -and $run.text -match '1 baselined label colon') 'A baselined label passes the whole-tree run' $run.text
$run = Invoke-Gate -Name 'one-more' -Sources @{ 'src/gui/sample.cpp' = ($label + @('void g() {', '    form->addRow(tr("Name:"), other);', '}')) } -Baseline @($entry)
Assert-That ($run.code -ne 0 -and $run.text -match 'NEW LABEL') 'A second label like a baselined one fails' $run.text
$run = Invoke-Gate -Name 'stale' -Sources @{ 'src/gui/sample.cpp' = @('void f() {', '    form->addRow(tr("Name"), edit);', '}') } -Baseline @($entry)
Assert-That ($run.code -ne 0 -and $run.text -match 'STALE BASELINE ENTRY') 'A baseline entry whose colon is gone fails' $run.text
$other = "src/gui/other.cpp`tName:"
$run = Invoke-Gate -Name 'other-file' -Sources @{ 'src/gui/sample.cpp' = @('void f() {}') } -Baseline @($other)
Assert-That ($run.code -eq 0) "Another file's baseline entry is not judged on a changed-files run" $run.text
$run = Invoke-Gate -Name 'baseline-changed' -Sources @{ 'src/gui/sample.cpp' = @('void f() {}') } -Baseline @($other) -Changed @('scripts/label_colon_baseline.txt')
Assert-That ($run.code -ne 0 -and $run.text -match 'STALE BASELINE ENTRY src/gui/other\.cpp') 'A changed baseline is judged against the whole tree' $run.text
$run = Invoke-Gate -Name 'out-of-scope' -Sources @{ 'src/gui/sample.cpp' = @('void f() {}'); 'tests/unit/sample.cpp' = $label } -Changed @('tests/unit/sample.cpp')
Assert-That ($run.code -eq 0) 'Tests are out of scope' $run.text
$run = Invoke-Gate -Name 'empty-tree' -Sources @{ 'src/gui/readme.txt' = @('nothing') } -Tree
Assert-That ($run.code -ne 0 -and $run.text -match 'refusing an empty scan') 'A tree with no sources is refused, not passed' $run.text

# The repository as it is: every label colon is in the baseline.
$output = & (Get-Process -Id $PID).Path -NoProfile -NonInteractive -File $Script:Gate 2>&1
Assert-That ($LASTEXITCODE -eq 0) 'The repository passes the gate' (@($output | ForEach-Object { "$_" }) -join "`n")

if ($Script:Failures.Count -gt 0) {
    $Script:Failures | ForEach-Object { Write-Host "FAIL $_" }
    throw "$($Script:Failures.Count) label-colon gate check(s) failed, $($Script:Passes) held"
}
Write-Host "Label-colon gate: $($Script:Passes) checks held."
