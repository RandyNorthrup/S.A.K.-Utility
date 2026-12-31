# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Hermetic fail-closed tests for the branch-coverage runner (scripts/run_branch_coverage.ps1).
#>

[CmdletBinding()]
param(
    [string]$BranchCoverageScript = '',
    [string]$Case = 'all'
)

$ErrorActionPreference = 'Stop'
$ScriptRoot = Split-Path -Parent $PSCommandPath
if ([string]::IsNullOrWhiteSpace($BranchCoverageScript)) {
    $BranchCoverageScript = Join-Path $ScriptRoot 'run_branch_coverage.ps1'
}
$ProjectRoot = Split-Path -Parent $ScriptRoot
. (Join-Path $ScriptRoot 'process_capture.ps1')

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) {
        throw $Message
    }
}

function Should-Run([string]$Name) {
    return $Case -eq 'all' -or $Case -eq $Name
}

function Set-FakeMode {
    param(
        [int]$CtestExit = 0,
        [int]$ProfdataExit = 0,
        [int]$CovReportExit = 0,
        [int]$CovShowExit = 0,
        [int]$CovExportExit = 0,
        [bool]$WriteProfile = $false,
        [bool]$WriteSummary = $true,
        [bool]$WriteShow = $true,
        [string]$Merged = '',
        [string]$CovLog = '',
        [string]$ProfilePath = '',
        [int]$ProfileCount = 0,
        [string]$ProfdataLog = '',
        [string]$CmdlineLog = ''
    )
    $env:SAK_FAKE_CTEST_EXIT = [string]$CtestExit
    $env:SAK_FAKE_PROFDATA_EXIT = [string]$ProfdataExit
    $env:SAK_FAKE_COV_REPORT_EXIT = [string]$CovReportExit
    $env:SAK_FAKE_COV_SHOW_EXIT = [string]$CovShowExit
    $env:SAK_FAKE_COV_EXPORT_EXIT = [string]$CovExportExit
    $env:SAK_FAKE_WRITE_PROFILE = if ($WriteProfile) { '1' } else { '0' }
    $env:SAK_FAKE_WRITE_SUMMARY = if ($WriteSummary) { '1' } else { '0' }
    $env:SAK_FAKE_WRITE_SHOW = if ($WriteShow) { '1' } else { '0' }
    $env:SAK_FAKE_MERGED = $Merged
    $env:SAK_FAKE_COV_LOG = $CovLog
    $env:SAK_FAKE_PROFILE_PATH = $ProfilePath
    $env:SAK_FAKE_PROFILE_COUNT = [string]$ProfileCount
    $env:SAK_FAKE_PROFDATA_LOG = $ProfdataLog
    $env:SAK_FAKE_CMDLINE_LOG = $CmdlineLog
}

# Ordinal, element by element: a list with one entry missing, doubled, moved or split fails, and
# the message names the first place the two part.
function Assert-SameList([string[]]$Actual, [string[]]$Expected, [string]$Message) {
    $first = -1
    for ($i = 0; $i -lt [Math]::Max($Actual.Count, $Expected.Count); $i++) {
        if ($i -ge $Actual.Count -or $i -ge $Expected.Count -or
            -not [string]::Equals($Actual[$i], $Expected[$i], [StringComparison]::Ordinal)) {
            $first = $i
            break
        }
    }
    if ($first -ge 0) {
        $got = if ($first -lt $Actual.Count) { $Actual[$first] } else { '(none)' }
        $want = if ($first -lt $Expected.Count) { $Expected[$first] } else { '(none)' }
        throw ("$Message (first difference at $first of $($Actual.Count) actual and " +
            "$($Expected.Count) expected: '$got', expected '$want')")
    }
}

function Invoke-Runner([string]$Script, [string[]]$Arguments) {
    $hostPath = (Get-Process -Id $PID).Path
    $prefix = @(
        '-NoProfile', '-NonInteractive', '-File', $Script
    )
    return Invoke-CapturedProcess -FilePath $hostPath -Arguments ($prefix + $Arguments)
}

function Assert-Failed([object]$Result, [string]$Pattern, [string]$Message) {
    Assert-True ($Result.exit_code -ne 0) "$Message (exit was zero)"
    $diagnostic = $Result.stdout + [Environment]::NewLine + $Result.stderr
    Assert-True ($diagnostic -match $Pattern) "$Message (diagnostic: $diagnostic)"
}

function Initialize-BranchBuild([string]$Root, [string]$FakeExe) {
    $build = Join-Path $Root 'branch-build'
    $tests = Join-Path $build 'tests'
    New-Item -ItemType Directory -Force -Path $tests | Out-Null
    Set-Content -LiteralPath (Join-Path $build 'CMakeCache.txt') -Encoding ascii -Value (
        'ENABLE_COVERAGE:BOOL=ON'
    )
    Copy-Item -LiteralPath $FakeExe -Destination (Join-Path $tests 'test_fake.exe') -Force
    return $build
}

function Invoke-BranchCase {
    param(
        [string]$Build,
        [string]$Out,
        [string]$Ctest,
        [string]$Profdata,
        [string]$Cov,
        [string]$FakeTools,
        [string]$SummaryJson = ''
    )
    $arguments = @(
        '-TestRegex', '^test_fake$', '-BuildDir', $Build, '-OutDir', $Out,
        '-QtBin', $FakeTools, '-LlvmProfdataPath', $Profdata, '-LlvmCovPath', $Cov
    )
    # An empty -Ctest leaves ctest to the runner's PATH lookup.
    if ($Ctest) { $arguments += @('-CtestPath', $Ctest) }
    if ($SummaryJson) { $arguments += @('-SummaryJson', $SummaryJson) }
    return Invoke-Runner -Script $BranchCoverageScript -Arguments $arguments
}

function New-DirectoryJunction([string]$Path, [string]$Target) {
    $output = & "$env:SystemRoot\System32\cmd.exe" /d /c mklink /J $Path $Target 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "Could not create coverage-output junction: $($output -join ' ')"
    }
}

$testRoot = Join-Path $ProjectRoot "build\coverage-runner-tests-$PID"
$outsideRoot = Join-Path ([System.IO.Path]::GetTempPath()) "sak-coverage-outside-$PID"
$junctions = [System.Collections.Generic.List[string]]::new()
$fakeVariables = @(
    'SAK_FAKE_CTEST_EXIT', 'SAK_FAKE_PROFDATA_EXIT',
    'SAK_FAKE_COV_REPORT_EXIT', 'SAK_FAKE_COV_SHOW_EXIT',
    'SAK_FAKE_WRITE_PROFILE', 'SAK_FAKE_WRITE_SUMMARY', 'SAK_FAKE_WRITE_SHOW',
    'SAK_FAKE_MERGED', 'SAK_FAKE_COV_LOG',
    'SAK_FAKE_PROFILE_PATH', 'SAK_FAKE_CTEST_PATH',
    'SAK_FAKE_PROFILE_COUNT', 'SAK_FAKE_PROFDATA_LOG', 'SAK_FAKE_CMDLINE_LOG'
)

try {
    foreach ($path in @($testRoot, $outsideRoot)) {
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Recurse -Force -ErrorAction Stop
        }
        New-Item -ItemType Directory -Path $path -Force | Out-Null
    }
    $fakeTools = Join-Path $testRoot 'fake-tools'
    New-Item -ItemType Directory -Path $fakeTools -Force | Out-Null

    $fakeSource = @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;

public static class FakeCoverageTool {
    [DllImport("shell32.dll", SetLastError = true)]
    static extern IntPtr CommandLineToArgvW([MarshalAs(UnmanagedType.LPWStr)] string commandLine,
        out int count);
    [DllImport("kernel32.dll")]
    static extern IntPtr LocalFree(IntPtr memory);

    static int IntValue(string name) {
        int value;
        return Int32.TryParse(Environment.GetEnvironmentVariable(name), out value) ? value : 0;
    }
    // Splits text as Windows splits a command line (CommandLineToArgvW, the MSVCRT rules). Its
    // first token is read as a program name, by other rules, so a placeholder goes first.
    static string[] SplitWindows(string text) {
        int count;
        IntPtr argv = CommandLineToArgvW("fake " + text, out count);
        if (argv == IntPtr.Zero) throw new InvalidOperationException("CommandLineToArgvW failed");
        try {
            List<string> result = new List<string>();
            for (int i = 1; i < count; i++) {
                result.Add(Marshal.PtrToStringUni(Marshal.ReadIntPtr(argv, i * IntPtr.Size)));
            }
            return result.ToArray();
        } finally {
            LocalFree(argv);
        }
    }
    // An "@file" argument is a response file, expanded as LLVM's tools expand one on Windows
    // (cl::ParseCommandLineOptions): its line breaks are spaces, then Windows splitting, so an
    // argument the runner failed to quote comes back as two. The runner writes UTF-8 without a
    // byte-order mark, and a mark fails the tool.
    static string[] Expand(string[] args) {
        List<string> result = new List<string>();
        foreach (string arg in args) {
            if (!arg.StartsWith("@")) {
                result.Add(arg);
                continue;
            }
            byte[] bytes = File.ReadAllBytes(arg.Substring(1));
            if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
                throw new InvalidDataException("response file starts with a byte-order mark: " + arg);
            }
            string text = new UTF8Encoding(false, true).GetString(bytes);
            result.AddRange(SplitWindows(text.Replace("\r\n", " ").Replace('\n', ' ')));
        }
        return result.ToArray();
    }
    static int RunCtest() {
        string covLog = Environment.GetEnvironmentVariable("SAK_FAKE_COV_LOG");
        if (!String.IsNullOrEmpty(covLog)) {
            File.AppendAllText(covLog, "LLVM_PROFILE_FILE=" +
                Environment.GetEnvironmentVariable("LLVM_PROFILE_FILE") + Environment.NewLine);
            File.AppendAllText(covLog, "CTEST|" + String.Join("|", Environment.GetCommandLineArgs()) +
                Environment.NewLine);
        }
        if (Environment.GetEnvironmentVariable("SAK_FAKE_WRITE_PROFILE") == "1") {
            string profile = Environment.GetEnvironmentVariable("SAK_FAKE_PROFILE_PATH");
            int count = IntValue("SAK_FAKE_PROFILE_COUNT");
            if (count <= 0) {
                File.WriteAllText(profile, "raw");
            }
            // As many profiles as the case asks for, <stem>-0001.profraw and on.
            string stem = Path.Combine(Path.GetDirectoryName(profile),
                Path.GetFileNameWithoutExtension(profile));
            for (int i = 1; i <= count; i++) {
                File.WriteAllText(stem + "-" + i.ToString("D4") + ".profraw", "raw");
            }
        }
        Console.WriteLine("fake ctest");
        return IntValue("SAK_FAKE_CTEST_EXIT");
    }
    static int RunProfdata(string[] args) {
        string log = Environment.GetEnvironmentVariable("SAK_FAKE_PROFDATA_LOG");
        if (!String.IsNullOrEmpty(log)) {
            File.AppendAllText(log, String.Join("|", args) + Environment.NewLine);
        }
        int result = IntValue("SAK_FAKE_PROFDATA_EXIT");
        File.WriteAllText(Environment.GetEnvironmentVariable("SAK_FAKE_MERGED"), "merged");
        return result;
    }
    static int RunCov(string[] args) {
        string log = Environment.GetEnvironmentVariable("SAK_FAKE_COV_LOG");
        File.AppendAllText(log, String.Join("|", args) + Environment.NewLine);
        bool report = args.Length > 0 && args[0] == "report";
        bool export = args.Length > 0 && args[0] == "export";
        int result = IntValue(report ? "SAK_FAKE_COV_REPORT_EXIT" :
            (export ? "SAK_FAKE_COV_EXPORT_EXIT" : "SAK_FAKE_COV_SHOW_EXIT"));
        if (result != 0) return result;
        if (export) {
            Console.WriteLine("{\"data\":[{\"files\":[]}]}");
            return 0;
        }
        if (report && Environment.GetEnvironmentVariable("SAK_FAKE_WRITE_SUMMARY") == "1") {
            Console.WriteLine("Filename Regions Missed Regions Cover");
        }
        if (!report && Environment.GetEnvironmentVariable("SAK_FAKE_WRITE_SHOW") == "1") {
            int dirAt = Array.IndexOf(args, "-output-dir");
            if (dirAt < 0 || dirAt + 1 >= args.Length) return 96;
            string dir = Path.Combine(args[dirAt + 1], "coverage", "C", "repo", "src", "core");
            Directory.CreateDirectory(dir);
            File.WriteAllText(Path.Combine(args[dirAt + 1], "index.txt"), "Filename Regions");
            File.WriteAllText(Path.Combine(dir, "fake.cpp.txt"),
                "C:\\repo\\src\\core\\fake.cpp:\r\n" +
                "   10|      1|if (value) {\r\n" +
                "     |       |  Branch (10:5): [True: 0, False: 1]\r\n");
        }
        return 0;
    }
    public static int Main(string[] rawArgs) {
        string name = Path.GetFileNameWithoutExtension(Assembly.GetExecutingAssembly().Location);
        name = name.ToLowerInvariant();
        if (name == "ctest") return RunCtest();
        // The length of the command line the tool was started with, as CreateProcess passed it.
        string lengths = Environment.GetEnvironmentVariable("SAK_FAKE_CMDLINE_LOG");
        if (!String.IsNullOrEmpty(lengths)) {
            File.AppendAllText(lengths, name + "|" + Environment.CommandLine.Length + Environment.NewLine);
        }
        string[] args;
        try {
            args = Expand(rawArgs);
        } catch (Exception error) {
            Console.Error.WriteLine("fake " + name + ": " + error.Message);
            return 94;
        }
        if (name == "llvm-profdata") return RunProfdata(args);
        if (name == "llvm-cov") return RunCov(args);
        return 97;
    }
}
'@
    $baseExe = Join-Path $fakeTools 'fake-coverage-tool.exe'
    $sourcePath = Join-Path $fakeTools 'fake-coverage-tool.cs'
    Set-Content -LiteralPath $sourcePath -Value $fakeSource -Encoding ascii
    $csc = Join-Path $env:SystemRoot 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
    if (-not (Test-Path -LiteralPath $csc -PathType Leaf)) {
        throw "C# compiler not found: $csc"
    }
    $compile = Invoke-CapturedProcess -FilePath $csc -Arguments @(
        '/nologo', '/target:exe', "/out:$baseExe", $sourcePath
    )
    if ($compile.exit_code -ne 0 -or -not (Test-Path -LiteralPath $baseExe -PathType Leaf)) {
        throw "Could not compile fake coverage tool: $($compile.stderr)"
    }
    foreach ($name in @('ctest.exe', 'llvm-profdata.exe', 'llvm-cov.exe')) {
        Copy-Item -LiteralPath $baseExe -Destination (Join-Path $fakeTools $name) -Force
    }
    $ctest = Join-Path $fakeTools 'ctest.exe'
    $profdata = Join-Path $fakeTools 'llvm-profdata.exe'
    $cov = Join-Path $fakeTools 'llvm-cov.exe'
    $env:SAK_FAKE_CTEST_PATH = $ctest

    $branchBuild = Initialize-BranchBuild -Root $testRoot -FakeExe $env:ComSpec
    function Set-BranchMode {
        param(
            [string]$Out,
            [int]$CtestExit = 0,
            [int]$ProfdataExit = 0,
            [int]$ReportExit = 0,
            [int]$ShowExit = 0,
            [int]$ExportExit = 0,
            [bool]$Profile = $true,
            [bool]$Summary = $true,
            [bool]$Show = $true,
            [int]$ProfileCount = 0
        )
        $mode = @{
            CtestExit = $CtestExit
            ProfdataExit = $ProfdataExit
            CovReportExit = $ReportExit
            CovShowExit = $ShowExit
            CovExportExit = $ExportExit
            WriteProfile = $Profile
            WriteSummary = $Summary
            WriteShow = $Show
            Merged = Join-Path $Out 'merged.profdata'
            CovLog = Join-Path $Out 'cov-args.log'
            ProfilePath = Join-Path $Out 'sak-1234.profraw'
            ProfileCount = $ProfileCount
            ProfdataLog = Join-Path $Out 'profdata-args.log'
            CmdlineLog = Join-Path $Out 'command-lines.log'
        }
        Set-FakeMode @mode
    }
    if (Should-Run 'branch_stale') {
        $out = Join-Path $branchBuild 'branch-stale'
        New-Item -ItemType Directory -Force -Path $out | Out-Null
        Set-Content (Join-Path $out 'BRANCH-SUMMARY.txt') 'stale'
        Set-Content (Join-Path $out 'MISSED-BRANCH-REPORT.txt') 'stale'
        Set-BranchMode $out -Profile $false
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'No .profraw' 'Stale branch reports were accepted'
        Assert-True (-not (Test-Path (Join-Path $out 'BRANCH-SUMMARY.txt'))) (
            'Stale branch summary survived'
        )
    }
    if (Should-Run 'branch_ctest_failure') {
        $out = Join-Path $branchBuild 'branch-ctest-failure'
        Set-BranchMode $out -CtestExit 17
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'CTest run failed with exit code 17' 'Failed CTest produced reports'
        Assert-True (-not (Test-Path (Join-Path $out 'BRANCH-SUMMARY.txt'))) (
            'Failed CTest kept branch summary'
        )
    }
    if (Should-Run 'branch_profdata_failure') {
        $out = Join-Path $branchBuild 'branch-profdata-failure'
        Set-BranchMode $out -ProfdataExit 18
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'profdata merge failed.*18' 'Failed profdata produced reports'
    }
    if (Should-Run 'branch_report_failure') {
        $out = Join-Path $branchBuild 'branch-report-failure'
        Set-BranchMode $out -ReportExit 19
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'cov report failed.*19' 'Failed llvm-cov report was accepted'
    }
    if (Should-Run 'branch_show_failure') {
        $out = Join-Path $branchBuild 'branch-show-failure'
        Set-BranchMode $out -ShowExit 20
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'cov show failed.*20' 'Failed llvm-cov show was accepted'
        Assert-True (-not (Test-Path (Join-Path $out 'BRANCH-SUMMARY.txt'))) (
            'Partial branch summary was published'
        )
    }
    if (Should-Run 'branch_empty_summary') {
        $out = Join-Path $branchBuild 'branch-empty-summary'
        Set-BranchMode $out -Summary $false
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'no summary output' 'Empty llvm-cov summary was accepted'
    }
    if (Should-Run 'branch_empty_show') {
        $out = Join-Path $branchBuild 'branch-empty-show'
        Set-BranchMode $out -Show $false
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'no annotated source output' 'Empty llvm-cov show was accepted'
    }
    if (Should-Run 'branch_positive') {
        $out = Join-Path $branchBuild 'branch-positive'
        Set-BranchMode $out
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools
        Assert-True ($result.exit_code -eq 0) "Valid branch coverage failed: $($result.stderr)"
        $summary = Join-Path $out 'BRANCH-SUMMARY.txt'
        $report = Join-Path $out 'MISSED-BRANCH-REPORT.txt'
        Assert-True (Test-Path $summary) 'Fresh branch summary missing'
        Assert-True ((Get-Content -Raw $report) -match 'TOTAL MISSED BRANCHES: 1') (
            'Fresh missed-branch report is wrong'
        )
        $covArgs = Get-Content -Raw (Join-Path $out 'cov-args.log')
        $expectedFilter = '(Qt[\\/]|vcpkg[\\/]|tests[\\/]|third_party[\\/])'
        $filterCount = ([regex]::Matches($covArgs, [regex]::Escape($expectedFilter))).Count
        Assert-True ($filterCount -eq 2) (
            "First-party coverage filter was not preserved for report and show: " +
            "count=$filterCount expected=$expectedFilter actual=$covArgs"
        )
        Assert-True ($covArgs -match 'LLVM_PROFILE_FILE=.*sak-%p-%m\.profraw') (
            "Test processes do not get a profile per process ID and binary: $covArgs"
        )
        Assert-True ($covArgs -match 'show\|.*-output-dir\|') (
            "llvm-cov show did not write per-file output: $covArgs"
        )
        Assert-True (@(Get-ChildItem -LiteralPath $out -Directory -Filter 'annotated-*').Count -eq 0) (
            'The annotated-source scratch directory was left behind'
        )
    }

    # A RelWithDebInfo test now sits beside the program (the build folder under Ninja); a copy left
    # under tests/ by an older layout loses to it, so llvm-cov reads the binary that ran.
    if (Should-Run 'branch_exe_beside_program') {
        $besideBuild = Initialize-BranchBuild -Root (Join-Path $testRoot 'beside') -FakeExe $env:ComSpec
        $besideExe = Join-Path $besideBuild 'test_fake.exe'
        Copy-Item -LiteralPath $env:ComSpec -Destination $besideExe -Force
        $out = Join-Path $besideBuild 'branch-beside'
        Set-BranchMode $out
        $result = Invoke-BranchCase $besideBuild $out $ctest $profdata $cov $fakeTools
        Assert-True ($result.exit_code -eq 0) "Coverage with a test beside the program failed: $($result.stderr)"
        $reportLine = @(Get-Content (Join-Path $out 'cov-args.log') | Where-Object { $_ -like 'report|*' })[0]
        Assert-True ($reportLine.StartsWith("report|$besideExe|") -and $reportLine -notmatch '-object') (
            "llvm-cov did not read the executable beside the program alone: $reportLine"
        )
    }

    # ctest found on PATH twice (a developer environment adds Visual Studio's CMake): the runner
    # takes the first, as PATH order says, instead of stopping on an array of both.
    if (Should-Run 'branch_ctest_on_path_twice') {
        $out = Join-Path $branchBuild 'branch-ctest-on-path-twice'
        Set-BranchMode $out
        $first = Join-Path $testRoot 'ctest-first'
        $second = Join-Path $testRoot 'ctest-second'
        foreach ($dir in @($first, $second)) {
            New-Item -ItemType Directory -Force -Path $dir | Out-Null
            Copy-Item -LiteralPath $ctest -Destination (Join-Path $dir 'ctest.exe') -Force
        }
        $savedPath = $env:PATH
        try {
            $env:PATH = "$first;$second;$savedPath"
            $result = Invoke-BranchCase $branchBuild $out '' $profdata $cov $fakeTools
        } finally {
            $env:PATH = $savedPath
        }
        Assert-True ($result.exit_code -eq 0) (
            "Two ctest.exe on PATH stopped the run: $($result.stdout) $($result.stderr)"
        )
    }

    # -SummaryJson: the per-file export the coverage ledger reads is written beside the reports,
    # through the same first-party filter, and a failed export leaves no report at all.
    if (Should-Run 'branch_summary_json') {
        $out = Join-Path $branchBuild 'branch-summary-json'
        Set-BranchMode $out
        $json = Join-Path $out 'coverage-summary.json'
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools -SummaryJson $json
        Assert-True ($result.exit_code -eq 0) "Branch coverage with a summary failed: $($result.stderr)"
        Assert-True (Test-Path $json) 'The per-file summary JSON was not written'
        $parsed = Get-Content -Raw $json | ConvertFrom-Json
        Assert-True ($null -ne $parsed.data) 'The per-file summary is not the export JSON'
        $covArgs = Get-Content -Raw (Join-Path $out 'cov-args.log')
        $expectedFilter = '(Qt[\\/]|vcpkg[\\/]|tests[\\/]|third_party[\\/])'
        $filterCount = ([regex]::Matches($covArgs, [regex]::Escape($expectedFilter))).Count
        Assert-True ($filterCount -eq 3) "The export did not use the first-party filter: $covArgs"
        Assert-True ($covArgs -match 'export\|.*-summary-only') 'The export was not summary-only'
        $junit = Join-Path $out 'ctest-junit.xml'
        Assert-True ($covArgs -match ('CTEST\|.*\|--output-junit\|' + [regex]::Escape($junit))) (
            "CTest was not asked for its JUnit report beside the summary: $covArgs"
        )
    }
    if (Should-Run 'branch_export_failure') {
        $out = Join-Path $branchBuild 'branch-export-failure'
        Set-BranchMode $out -ExportExit 21
        $json = Join-Path $out 'coverage-summary.json'
        $result = Invoke-BranchCase $branchBuild $out $ctest $profdata $cov $fakeTools -SummaryJson $json
        Assert-Failed $result 'export failed.*21' 'A failed llvm-cov export was accepted'
        Assert-True (-not (Test-Path $json)) 'A failed export left a summary JSON'
        Assert-True (-not (Test-Path (Join-Path $out 'BRANCH-SUMMARY.txt'))) (
            'A failed export left the branch summary')
    }

    # The full suite's lists do not fit one command line (CreateProcess: under 32767 characters).
    # On a test PC (2026-12-08) 638 profiles stopped the merge with "The filename or extension is
    # too long", and 450 test executables' -object list was 27,806 characters, more on a CI
    # runner's longer checkout path. Both lists go to llvm-profdata and llvm-cov in response
    # files; the fakes expand them with Windows splitting, and the build folder's name has a
    # space, so a path the runner failed to quote comes back as two and the lists differ.
    $longCount = 400
    $longExes = [System.Collections.Generic.List[string]]::new()
    if ((Should-Run 'branch_long_argument_lists') -or (Should-Run 'branch_long_argument_lists_failure')) {
        $longBuild = Initialize-BranchBuild -Root (Join-Path $testRoot 'long lists') -FakeExe $env:ComSpec
        $longExes.Add((Join-Path $longBuild 'tests\test_fake.exe'))
        # Beside the program, as a RelWithDebInfo tree lays them out. llvm-cov never runs them, so
        # a byte each is enough.
        for ($i = 1; $i -le $longCount; $i++) {
            $exe = Join-Path $longBuild ('test_long_argument_list_executable_{0:D4}.exe' -f $i)
            [System.IO.File]::WriteAllBytes($exe, [byte[]]@(0))
            $longExes.Add($exe)
        }
    }
    if (Should-Run 'branch_long_argument_lists') {
        $out = Join-Path $longBuild 'long list coverage'
        Set-BranchMode $out -ProfileCount $longCount
        $json = Join-Path $out 'coverage-summary.json'
        $result = Invoke-BranchCase $longBuild $out $ctest $profdata $cov $fakeTools -SummaryJson $json
        # Windows' refusal named plainly: color codes and PowerShell 7's "     | " line wrap are
        # taken out first, so the message reads whole whichever host ran the runner.
        $flat = (($result.stdout + ' ' + $result.stderr) -replace '\x1b\[[0-9;]*m', '') -replace '\s*\|\s*', ' '
        $flat = $flat -replace '\s+', ' '
        Assert-True ($flat -notmatch 'filename or extension is too long') (
            "Command line too long: the runner passed the full suite's lists inline, past the 32767 " +
            "characters CreateProcess takes. $flat")
        Assert-True ($result.exit_code -eq 0) (
            "Coverage over the full suite's argument lists failed: $($result.stdout) $($result.stderr)")
        # Every profile once, in the order the runner lists them, between -sparse and -o.
        $profiles = @(1..$longCount | ForEach-Object { Join-Path $out ('sak-1234-{0:D4}.profraw' -f $_) })
        $expectedMerge = @('merge', '-sparse') + $profiles + @('-o', (Join-Path $out 'merged.profdata'))
        Assert-True ((Join-ProcessArguments $expectedMerge).Length -ge 32767) (
            'The profiles fit one command line, so this case no longer proves the response file')
        $merges = @(Get-Content -LiteralPath (Join-Path $out 'profdata-args.log'))
        Assert-True ($merges.Count -eq 1) "llvm-profdata ran $($merges.Count) times, not once"
        Assert-SameList @($merges[0] -split '\|') $expectedMerge (
            'llvm-profdata did not get every profile exactly once, in order')
        # report, show and export: the first executable as the binary, every other one after its
        # own -object, then the options. Each matches the one expected list, so all three read the
        # same executables.
        $expectedBinaries = @($longExes[0]) + @($longExes | Select-Object -Skip 1 | ForEach-Object { '-object'; $_ })
        Assert-True ((Join-ProcessArguments (@('report') + $expectedBinaries)).Length -ge 32767) (
            'The test executables fit one command line, so this case no longer proves the response file')
        $covRuns = @(Get-Content -LiteralPath (Join-Path $out 'cov-args.log') |
            Where-Object { $_ -match '^(report|show|export)\|' })
        Assert-SameList @($covRuns | ForEach-Object { ($_ -split '\|')[0] }) @('report', 'show', 'export') (
            'llvm-cov did not run report, show and export once each')
        foreach ($run in $covRuns) {
            $parts = @($run -split '\|')
            Assert-SameList @($parts | Select-Object -Skip 1 -First $expectedBinaries.Count) $expectedBinaries (
                "llvm-cov $($parts[0]) did not get every test executable exactly once, in order")
            Assert-True ($parts[1 + $expectedBinaries.Count] -eq '--instr-profile') (
                "llvm-cov $($parts[0]) got more than the test executables before its options")
        }
        # What CreateProcess was asked to start: every command line fits.
        $starts = @(Get-Content -LiteralPath (Join-Path $out 'command-lines.log'))
        Assert-True ($starts.Count -eq 4) "Expected llvm-profdata and three llvm-cov runs, got: $($starts -join '; ')"
        foreach ($start in $starts) {
            $tool, $length = $start -split '\|'
            Assert-True ([int]$length -lt 32767) "$tool was started with a $length-character command line"
        }
        Assert-True (@(Get-ChildItem -LiteralPath $out -Filter '*.rsp' -File).Count -eq 0) (
            'A response file was left behind after a passed run')
    }
    # A failure after both response files are written (llvm-cov show) leaves neither behind.
    if (Should-Run 'branch_long_argument_lists_failure') {
        $out = Join-Path $longBuild 'long list failure'
        Set-BranchMode $out -ProfileCount $longCount -ShowExit 20
        $result = Invoke-BranchCase $longBuild $out $ctest $profdata $cov $fakeTools
        Assert-Failed $result 'cov show failed.*20' 'A failed llvm-cov show over the full lists was accepted'
        Assert-True (@(Get-Content -LiteralPath (Join-Path $out 'cov-args.log') |
            Where-Object { $_ -like 'show|*' }).Count -eq 1) (
            'llvm-cov show never ran, so the failure came before the response files were written')
        Assert-True (@(Get-ChildItem -LiteralPath $out -Filter '*.rsp' -File).Count -eq 0) (
            'A response file was left behind after a failed run')
    }

    foreach ($runner in @('branch')) {
        $build = $branchBuild
        if (Should-Run ($runner + '_outside')) {
            $outside = Join-Path $outsideRoot ($runner + '-outside')
            New-Item -ItemType Directory -Force -Path $outside | Out-Null
            $sentinel = Join-Path $outside 'sentinel.txt'
            Set-Content -LiteralPath $sentinel -Value 'keep' -Encoding ascii
            Set-BranchMode $outside
            $result = Invoke-BranchCase $build $outside $ctest $profdata $cov $fakeTools
            Assert-Failed $result 'strict descendant' "Outside $runner output was accepted"
            Assert-True ((Get-Content -Raw $sentinel).Trim() -eq 'keep') (
                "Outside $runner output was modified"
            )
        }
        if (Should-Run ($runner + '_root')) {
            Set-BranchMode $build
            $result = Invoke-BranchCase $build $build $ctest $profdata $cov $fakeTools
            Assert-Failed $result 'strict descendant' "Build-root $runner output was accepted"
        }
        if (Should-Run ($runner + '_file_parent')) {
            $fileParent = Join-Path $build ($runner + '-file-parent')
            Set-Content -LiteralPath $fileParent -Value 'not a directory' -Encoding ascii
            $fileOutput = Join-Path $fileParent 'coverage'
            Set-BranchMode $fileOutput
            $result = Invoke-BranchCase $build $fileOutput $ctest $profdata $cov $fakeTools
            Assert-Failed $result 'component is not a directory' (
                "File-parent $runner output was accepted"
            )
        }
        if (Should-Run ($runner + '_build_reparse')) {
            $outsideBuildParent = Join-Path $outsideRoot ($runner + '-build-parent')
            New-Item -ItemType Directory -Force -Path $outsideBuildParent | Out-Null
            $outsideBuild = Initialize-BranchBuild -Root $outsideBuildParent -FakeExe $env:ComSpec
            $buildJunction = Join-Path $testRoot ($runner + '-build-reparse')
            New-DirectoryJunction $buildJunction $outsideBuild
            $junctions.Add($buildJunction)
            $reparseOutput = Join-Path $buildJunction 'coverage'
            Set-BranchMode $reparseOutput
            $result = Invoke-BranchCase $buildJunction $reparseOutput $ctest $profdata $cov $fakeTools
            Assert-Failed $result 'build directory is not a direct, non-reparse directory' (
                "Reparse BuildDir for $runner was accepted"
            )
        }
        if (Should-Run ($runner + '_reparse')) {
            $target = Join-Path $outsideRoot ($runner + '-reparse-target')
            New-Item -ItemType Directory -Force -Path $target | Out-Null
            $sentinel = Join-Path $target 'sentinel.txt'
            Set-Content -LiteralPath $sentinel -Value 'keep' -Encoding ascii
            $junction = Join-Path $build ($runner + '-reparse-output')
            New-DirectoryJunction $junction $target
            $junctions.Add($junction)
            Set-BranchMode $junction
            $result = Invoke-BranchCase $build $junction $ctest $profdata $cov $fakeTools
            Assert-Failed $result 'crosses a reparse point' "Reparse $runner output was accepted"
            Assert-True ((Get-Content -Raw $sentinel).Trim() -eq 'keep') (
                "Reparse $runner output touched outside target"
            )
        }
    }

    Write-Host "Coverage runner tests passed under $($PSVersionTable.PSVersion)."
}
finally {
    foreach ($junction in $junctions) {
        if (Test-Path -LiteralPath $junction) {
            & "$env:SystemRoot\System32\cmd.exe" /d /c rmdir $junction | Out-Null
            if ($LASTEXITCODE -ne 0) {
                throw "Could not remove test junction: $junction"
            }
        }
    }
    foreach ($name in $fakeVariables) {
        if (Test-Path -LiteralPath "Env:\$name") {
            Remove-Item "Env:\$name" -ErrorAction Stop
        }
    }
    foreach ($path in @($testRoot, $outsideRoot)) {
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Recurse -Force -ErrorAction Stop
        }
    }
}
