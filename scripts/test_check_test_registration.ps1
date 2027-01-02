# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Self-test of scripts/check_test_registration.ps1's direction 5 against a planted tree.

.DESCRIPTION
    A test that builds sak::MainWindow and calls sak_add_product_resources passes; one that builds
    AiAssistantPanel without it fails, and the gate names its file. A comment that names the main
    window and a QMainWindow build nothing of the program, so they need no program resources. The
    gate reads only the planted files (-RepoRoot), so the tree needs no git repository.
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$gate = Join-Path $PSScriptRoot 'check_test_registration.ps1'
$shell = (Get-Process -Id $PID).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ("sak-test-registration-" + [Guid]::NewGuid().ToString('N'))
$failures = New-Object System.Collections.Generic.List[string]

# Plants a tree: each source in tests/unit, built and registered, and the listed ones covered.
function Write-Tree([hashtable]$Sources, [string[]]$Covered) {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    foreach ($dir in 'tests/unit', 'scripts') {
        New-Item -ItemType Directory -Force -Path (Join-Path $root $dir) | Out-Null
    }
    [IO.File]::WriteAllText((Join-Path $root 'CMakeLists.txt'), "project(planted)`r`n")
    $cmake = New-Object System.Text.StringBuilder
    foreach ($stem in $Sources.Keys) {
        [IO.File]::WriteAllText((Join-Path $root "tests/unit/$stem.cpp"), $Sources[$stem])
        [void]$cmake.Append("add_executable($stem unit/$stem.cpp)`r`n")
        if ($Covered -contains $stem) { [void]$cmake.Append("sak_add_product_resources($stem)`r`n") }
        [void]$cmake.Append("add_test(NAME $stem COMMAND $stem)`r`n")
    }
    [IO.File]::WriteAllText((Join-Path $root 'tests/CMakeLists.txt'), $cmake.ToString())
}

function Expect([string]$Label, [int]$Code, [string]$Named) {
    # Windows PowerShell 5.1 turns a native command's stderr under 2>&1 into a terminating error
    # while $ErrorActionPreference is Stop, and the refused case writes its reason there.
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = & $shell -NoProfile -NonInteractive -File $gate -RepoRoot $root 2>&1 | Out-String
        $exit = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previous
    }
    if ($exit -ne $Code) { $failures.Add("$Label exited $exit, expected $Code`n$output"); return }
    if ($Named -and -not $output.Contains($Named)) {
        $failures.Add("$Label did not name $Named`n$output")
        return
    }
    Write-Host "ok: $Label (exit $Code)"
}

try {
    $window = "#include `"sak/main_window.h`"`r`nvoid f() { sak::MainWindow window; }`r`n"
    $panel = "#include `"sak/ai_assistant_panel.h`"`r`nvoid g() { AiAssistantPanel panel; }`r`n"
    $comment = "// sak::MainWindow window; is built by main(), never here.`r`nint x = 0;`r`n"
    $qt = "#include <QMainWindow>`r`nvoid h() { QMainWindow window; }`r`n"

    Write-Tree @{ test_window_covered = $window } @('test_window_covered')
    Expect 'a main window with the program resources' 0 ''
    Write-Tree @{ test_window_covered = $window; test_panel_bare = $panel } @('test_window_covered')
    Expect 'an AI panel without the program resources' 1 'test_panel_bare.cpp'
    Write-Tree @{ test_comment_only = $comment; test_qt_window = $qt } @()
    Expect 'a comment and a QMainWindow need no program resources' 0 ''
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL: $_" }
    exit 1
}
Write-Host 'check_test_registration direction 5 self-test passed.'
exit 0
