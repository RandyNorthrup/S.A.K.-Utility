# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Tests scripts/check_child_working_directory.ps1: which launches it finds (openUrl on a file or a
    web address, and labels that open their own links, among them), which it lets through,
    that it asserts (no baseline excuses a launch, and a retired baseline that comes back fails), and
    that the repository passes it.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$Script:Gate = Join-Path $PSScriptRoot 'check_child_working_directory.ps1'
$Script:Failures = New-Object System.Collections.Generic.List[string]
$Script:Passes = 0

function Assert-That {
    param([bool]$Condition, [string]$Name, [string]$Detail = '')
    if ($Condition) { $Script:Passes++ } else { $Script:Failures.Add("$Name $Detail") }
}

function Invoke-Gate {
    # The gate on a tree of one source file with these lines, as pre-commit runs it on that file (or
    # on the whole tree with -Tree). -Baseline plants the retired baseline file with these lines.
    param([string]$Name, [string[]]$Lines, [string[]]$Baseline = $null, [switch]$Tree,
        [string]$RelativePath = 'src/core/sample.cpp')
    $root = Join-Path ([IO.Path]::GetTempPath()) "sak-child-wd-gate-$PID-$Name"
    $file = Join-Path $root $RelativePath
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $file) | Out-Null
    [IO.File]::WriteAllLines($file, $Lines)
    if ($null -ne $Baseline) {
        $baselineFile = Join-Path $root 'scripts/child_working_directory_baseline.txt'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $baselineFile) | Out-Null
        [IO.File]::WriteAllLines($baselineFile, [string[]]$Baseline)
    }
    try {
        # 'Continue' in this scope only: Windows PowerShell 5.1 turns a redirected stderr line into a
        # terminating error under 'Stop' before $LASTEXITCODE can be read.
        $ErrorActionPreference = 'Continue'
        $arguments = @('-NoProfile', '-NonInteractive', '-File', $Script:Gate, '-Root', $root)
        if (-not $Tree) { $arguments += $file }
        $output = & (Get-Process -Id $PID).Path @arguments 2>&1
        return [pscustomobject]@{ code = $LASTEXITCODE; text = (@($output | ForEach-Object { "$_" }) -join "`n") }
    } finally { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
}

# What is found: every way a child is started without a working directory.
foreach ($case in @(
        @{ name = 'detached'; lines = @('bool f() {', '    return QProcess::startDetached(program, args);', '}') },
        @{ name = 'member'; lines = @('void f() {', '    QProcess proc;', '    proc.start(program, args);', '}') },
        @{ name = 'pointer'; lines = @('void f() {', '    auto* proc = new QProcess(this);', '    proc->start(program, args);', '}') },
        @{ name = 'create-process'; lines = @('void f() {', '    CreateProcessW(app, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);', '}') },
        @{ name = 'shell-execute'; lines = @('void f() {', '    ShellExecuteW(nullptr, L"open", file, nullptr, nullptr, SW_SHOW);', '}') },
        @{ name = 'shell-execute-ex'; lines = @('void f() {', '    SHELLEXECUTEINFOW sei{};', '    ShellExecuteExW(&sei);', '}') },
        @{ name = 'open-url'; lines = @('void f() {', '    QDesktopServices::openUrl(QUrl::fromLocalFile(path));', '}') },
        @{ name = 'open-url-variable'; lines = @('void f() {', '    const QUrl location =', '        QUrl::fromLocalFile(QStringLiteral("%1:/").arg(letter));', '    if (!QDesktopServices::openUrl(location)) {', '    }', '}') },
        @{ name = 'open-web'; lines = @('void f() {', '    QDesktopServices::openUrl(QUrl(QStringLiteral("https://example.org")));', '}') },
        @{ name = 'open-web-variable'; lines = @('void f() {', '    const QUrl page(QStringLiteral("https://example.org"));', '    QDesktopServices::openUrl(page);', '}') },
        @{ name = 'open-web-checked'; lines = @('void f() {', '    if (!QDesktopServices::openUrl(m_page)) {', '        warn();', '    }', '}') },
        @{ name = 'external-links'; lines = @('void f() {', '    m_label->setOpenExternalLinks(true);', '}') },
        @{ name = 'external-links-browser'; lines = @('void f(QTextBrowser* browser) {', '    browser->setOpenExternalLinks(open_links);', '}') })) {
    $run = Invoke-Gate -Name $case.name -Lines $case.lines
    Assert-That ($run.code -ne 0 -and $run.text -match 'LAUNCH WITHOUT A WORKING DIRECTORY src/core/sample\.cpp:\d+:') "A launch with no working directory fails the gate [$($case.name)]" $run.text
    $run = Invoke-Gate -Name "$($case.name)-tree" -Lines $case.lines -Tree
    Assert-That ($run.code -ne 0 -and $run.text -match 'LAUNCH WITHOUT A WORKING DIRECTORY src/core/sample\.cpp:\d+:') "A launch with no working directory fails the whole-tree run [$($case.name)]" $run.text
}

# What passes: a working directory named, a helper, links handed to the web helper, or a comment.
foreach ($case in @(
        @{ name = 'detached-wd'; lines = @('bool f() {', '    return QProcess::startDetached(program, args, sak::app_paths::childWorkingDirectory());', '}') },
        @{ name = 'member-wd'; lines = @('void f() {', '    QProcess proc;', '    proc.setWorkingDirectory(sak::app_paths::childWorkingDirectory());', '    proc.start(program, args);', '}') },
        @{ name = 'create-process-wd'; lines = @('void f() {', '    CreateProcessW(app, cmd, nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi);', '}') },
        @{ name = 'shell-execute-wd'; lines = @('void f() {', '    ShellExecuteW(nullptr, L"open", file, nullptr, dir.c_str(), SW_SHOW);', '}') },
        @{ name = 'shell-execute-ex-wd'; lines = @('void f() {', '    SHELLEXECUTEINFOW sei{};', '    sei.lpDirectory = dir.c_str();', '    ShellExecuteExW(&sei);', '}') },
        @{ name = 'web-helper'; lines = @('void f() {', '    sak::openWebUrlInShell(QUrl(QStringLiteral("https://example.org")));', '}') },
        @{ name = 'external-links-off'; lines = @('void f() {', '    m_label->setOpenExternalLinks(false);', '    connect(m_label, &QLabel::linkActivated, this, [](const QString& link) { sak::openWebUrlInShell(QUrl(link)); });', '}') },
        @{ name = 'external-links-comment'; lines = @('void f() {', '    // setOpenExternalLinks(true) used QDesktopServices::openUrl(url)', '}') },
        @{ name = 'helper-wd'; lines = @('void f(QProcess& process, const QString& dir) {', '    process.setWorkingDirectory(dir);', '    process.start(program, args);', '}') },
        @{ name = 'shell-helper'; lines = @('void f() {', '    sak::openLocalPathInShell(path);', '}') },
        @{ name = 'not-a-process'; lines = @('void f() {', '    m_timer.start(100);', '}') },
        @{ name = 'comment'; lines = @('void f() {', '    // QProcess::startDetached(program, args) used to be here', '}') })) {
    $run = Invoke-Gate -Name $case.name -Lines $case.lines
    Assert-That ($run.code -eq 0) "A launch that names its working directory passes [$($case.name)]" $run.text
}

# The message names the helper that replaces each openUrl: a file and a web address differ.
$run = Invoke-Gate -Name 'names-local-helper' -Lines @('void f() {', '    QDesktopServices::openUrl(QUrl::fromLocalFile(path));', '}')
Assert-That ($run.text -match 'use sak::openLocalPathInShell' -and $run.text -notmatch 'openWebUrlInShell') 'A local openUrl names openLocalPathInShell' $run.text
$run = Invoke-Gate -Name 'names-web-helper' -Lines @('void f() {', '    QDesktopServices::openUrl(QUrl(QStringLiteral("https://example.org")));', '}')
Assert-That ($run.text -match 'use sak::openWebUrlInShell' -and $run.text -notmatch 'openLocalPathInShell') 'A web openUrl names openWebUrlInShell' $run.text
$run = Invoke-Gate -Name 'names-links' -Lines @('void f() {', '    m_label->setOpenExternalLinks(true);', '}')
Assert-That ($run.text -match 'setOpenExternalLinks opens links with QDesktopServices::openUrl') 'A self-opening label says why it fails' $run.text

# It asserts (post-merge sweep, 2026-11-22): the retired baseline excuses nothing, and its return fails.
$detached = @('bool f() {', '    return QProcess::startDetached(program, args);', '}')
$entry = "src/core/sample.cpp`treturn QProcess::startDetached(program, args);"
$run = Invoke-Gate -Name 'baselined' -Lines $detached -Baseline @('# header', $entry)
Assert-That ($run.code -ne 0 -and $run.text -match 'LAUNCH WITHOUT A WORKING DIRECTORY') 'A launch the old baseline listed fails' $run.text
$run = Invoke-Gate -Name 'retired' -Lines @('void f() {}') -Baseline @('# header') -Tree
Assert-That ($run.code -ne 0 -and $run.text -match 'RETIRED BASELINE IS BACK') 'The retired baseline file coming back fails' $run.text
$run = Invoke-Gate -Name 'clean-tree' -Lines @('void f() {}') -Tree
Assert-That ($run.code -eq 0 -and $run.text -match 'passed') 'A tree with no launch passes' $run.text
$run = Invoke-Gate -Name 'out-of-scope' -Lines $detached -RelativePath 'tests/unit/sample.cpp'
Assert-That ($run.code -eq 0) 'Tests are out of scope' $run.text

# The repository as it is: every launch names its child's working directory.
$output = & (Get-Process -Id $PID).Path -NoProfile -NonInteractive -File $Script:Gate 2>&1
Assert-That ($LASTEXITCODE -eq 0) 'The repository passes the gate' (@($output | ForEach-Object { "$_" }) -join "`n")

if ($Script:Failures.Count -gt 0) {
    $Script:Failures | ForEach-Object { Write-Host "FAIL $_" }
    throw "$($Script:Failures.Count) child working-directory gate check(s) failed, $($Script:Passes) held"
}
Write-Host "Child working-directory gate: $($Script:Passes) checks held."
