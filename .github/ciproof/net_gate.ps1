# Lane proof kit v4.8: the network gate. A unit or page test must not reach a host other than this
# machine (H6's batch 32: four Resume tests sent real requests to the model provider with a test key).
#
#   net_gate.ps1 -Mode arm   after the build, before the tests: one Windows Firewall OUTBOUND BLOCK
#                            rule per *.exe in the folders holding this job's test programs, and for
#                            QtWebEngineProcess.exe; loopback is never filtered by the firewall, so
#                            local servers keep working. Turns on auditing of blocked connections. Fails
#                            the job ("network gate not armed: <reason>") if anything is missing.
#   net_gate.ps1 -Mode check after the tests: reads the Security log's event 5157 ("The Windows Filtering
#                            Platform has blocked a connection") from the test window only, keeps the
#                            ones from those programs to a non-loopback address, writes netgate.json to
#                            the job record and names each: "test X tried <ip>:<port> (blocked)".
#
# Scope: programs in the build's test output folders and QtWebEngineProcess only; script tests
# (a python or pwsh command) are not covered and are named in netgate.json. The runner agent, git, gh,
# python, pwsh and the kit's own fetch are never blocked. Exemptions: tests/network_allowed.txt in the
# TREE (one test name per line, # comments); absent or empty today. live-ai tests are not in T2.
param(
    [ValidateSet('arm', 'check')][string]$Mode,
    [string]$Job = 'test'
)
$ErrorActionPreference = 'Stop'
# report: blocked attempts are named, the job does not fail on them (kit v4.8 until the coordinator
# switches it). fail: a blocked attempt fails the job. Either way a gate that cannot arm fails the job.
$gateMode = if ($env:CIPROOF_NETGATE_MODE -eq 'fail') { 'fail' } else { 'report' }
$state = Join-Path $env:RUNNER_TEMP 'ciproof-netgate.json'
$record = Join-Path $env:CIPROOF_PART_DIR 'netgate.json'
$group = 'ciproof-netgate'
$auditGuid = '{0CCE9226-69AE-11D9-BED3-505054503030}'   # Filtering Platform Connection

function Write-Record($object) {
    $object | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8 $record
}

if ($Mode -eq 'arm') {
    try {
        $workspace = (Get-Location).ProviderPath
        $exempt = @()
        if (Test-Path tests/network_allowed.txt) {
            $exempt = @(Get-Content tests/network_allowed.txt | ForEach-Object { ($_ -replace '#.*$', '').Trim() } | Where-Object { $_ })
        }
        # Arming source (kit v4.8): what the build produced, not ctest's registry, which gives a test no
        # command until its program exists (run 46881356428: "test_ai_chat_session_host: (no command)").
        # Runs AFTER the tree's Build step: every *.exe in the folders that hold this job's test
        # programs is blocked (that also covers helper programs the tests start), plus QtWebEngineProcess.
        # Cross-check: every native test this job runs must have its program among the blocked paths.
        if (-not (Test-Path build/ci-plan.json)) { throw "no build/ci-plan.json: this job's tests are unknown" }
        $plan = Get-Content -Raw build/ci-plan.json | ConvertFrom-Json
        $tests = @($plan.tests)
        if (-not $tests) { throw "build/ci-plan.json names no test for this job" }
        $index = @{}
        foreach ($exe in Get-ChildItem -Path build -Recurse -Filter *.exe -File -ErrorAction SilentlyContinue) {
            if ($exe.FullName -match '\\CMakeFiles\\') { continue }
            $key = $exe.BaseName.ToLowerInvariant()
            if (-not $index.ContainsKey($key)) { $index[$key] = @() }
            $index[$key] += $exe.FullName
        }
        $native = @{}
        $scriptTests = @()
        $missing = @()
        foreach ($test in $tests) {
            if ($exempt -contains $test) { continue }
            $targets = @()
            if ($plan.test_targets.PSObject.Properties[$test]) { $targets = @($plan.test_targets.$test) }
            $own = @($targets | Where-Object { $_ -eq $test })
            if (-not $own) { $own = @($targets | Select-Object -First 1) }
            if (-not $own -or -not $own[0]) { $scriptTests += $test; continue }
            $found = @($index[$own[0].ToLowerInvariant()])
            if (-not $found -or -not $found[0]) { $missing += "$test ($($own[0]).exe)"; continue }
            $native[$test] = $found
        }
        if ($missing) { throw "no built program for $($missing.Count) test(s) of this job: $(($missing | Select-Object -First 5) -join ', ')" }
        # Kit v4.10: every test of the job a script test (a missing program threw above). There is no
        # program to block: the job passes, and netgate.json names each script test as not covered.
        if (-not $native.Count -and $scriptTests.Count) {
            Write-Record @{ job = $Job; armed = $false; nothing_to_arm = $true; mode = $gateMode
                            reason = 'nothing to arm: script tests only'; script_tests = @($scriptTests)
                            exempt = @($exempt) }
            "network gate: nothing to arm: script tests only ($($scriptTests.Count), not covered): " +
                ($scriptTests -join ', ')
            exit 0
        }
        if (-not $native.Count) { throw "no native test program among this job's $($tests.Count) test(s)" }
        $folders = @($native.Values | ForEach-Object { $_ } | ForEach-Object { Split-Path -Parent $_ } | Select-Object -Unique)
        $programs = @{}
        foreach ($folder in $folders) {
            foreach ($exe in Get-ChildItem -Path $folder -Recurse -Filter *.exe -File -ErrorAction SilentlyContinue) {
                $programs[$exe.FullName] = @()
            }
        }
        foreach ($test in $native.Keys) { foreach ($path in $native[$test]) { $programs[$path] += $test } }
        $web = @()
        if ($env:QT_ROOT_DIR) { $web += Join-Path $env:QT_ROOT_DIR 'bin\QtWebEngineProcess.exe' }
        foreach ($path in $web | Where-Object { Test-Path $_ } | Select-Object -Unique) {
            if (-not $programs.ContainsKey($path)) { $programs[$path] = @('(QtWebEngineProcess)') }
        }
        # FAIL CLOSED: the cross-check, then every other way the gate could quietly not work.
        $unblocked = @($native.Keys | Where-Object { -not ($native[$_] | Where-Object { $programs.ContainsKey($_) }) })
        if ($unblocked) { throw "test program(s) not among the blocked paths: $($unblocked -join ', ')" }
        $testPrograms = @($programs.Keys | Where-Object { $_ -notmatch 'QtWebEngineProcess\.exe$' })
        $profiles = @(Get-NetFirewallProfile)
        "firewall profiles: " + (($profiles | ForEach-Object { "$($_.Name) enabled=$($_.Enabled)" }) -join '; ')
        $off = @($profiles | Where-Object { [string]$_.Enabled -ne 'True' } | ForEach-Object Name)
        if ($off) { throw "the firewall is off in profile(s) $($off -join ', '), so no block rule would apply" }
        $started = [DateTime]::UtcNow
        $sw = [Diagnostics.Stopwatch]::StartNew()
        foreach ($path in $programs.Keys) {
            New-NetFirewallRule -DisplayName "$group $(Split-Path -Leaf $path)" -Group $group -Direction Outbound `
                -Action Block -Program $path -Profile Any -ErrorAction Stop | Out-Null
        }
        $rules = @(Get-NetFirewallRule -Group $group -ErrorAction SilentlyContinue)
        if ($rules.Count -ne $programs.Count) {
            throw "$($rules.Count) block rule(s) present for $($programs.Count) program(s)"
        }
        & auditpol.exe /set /subcategory:"$auditGuid" /failure:enable | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "auditpol exited $LASTEXITCODE turning on the blocked-connection audit" }
        # Kit v4.8.1: read the setting as CSV (/r), by the subcategory's GUID and the "Inclusion Setting"
        # column, not by display text, blank lines or row order (run 46882940791 read a blank line).
        $csv = @(& auditpol.exe /get /subcategory:"$auditGuid" /r | Where-Object { $_ -and $_.Trim() })
        $row = @($csv | ConvertFrom-Csv | Where-Object { $_.'Subcategory GUID' -eq $auditGuid }) | Select-Object -First 1
        if (-not $row) { throw "the audit policy has no row for $auditGuid ($($csv -join ' | '))" }
        $setting = [string]$row.'Inclusion Setting'
        if ($setting -notmatch 'Failure') { throw "the blocked-connection audit is not on (Inclusion Setting: '$setting')" }
        "blocked-connection audit ($auditGuid): Inclusion Setting '$setting'"
        @{ started = $started.ToString('o'); programs = $programs; exempt = $exempt; script_tests = $scriptTests } |
            ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8 $state
        $own = @($native.Values | ForEach-Object { $_ } | Select-Object -Unique)
        $sample = @(@($own) + @($testPrograms | Where-Object { $own -notcontains $_ }) | Select-Object -First 3 | ForEach-Object {
            $_.Substring($workspace.Length).TrimStart('\', '/') })
        "network gate armed: $($rules.Count) block rule(s) ($($testPrograms.Count) test program(s) and " +
            "$($programs.Count - $testPrograms.Count) QtWebEngineProcess) for $($native.Count) native test(s); " +
            "$($scriptTests.Count) script test(s) not covered; $($exempt.Count) exempt test(s); in " +
            "$([int]$sw.Elapsed.TotalSeconds) s; for example: $($sample -join ', ')"
    } catch {
        Write-Record @{ job = $Job; armed = $false; reason = "$($_.Exception.Message)" }
        Write-Host "::error::network gate not armed: $($_.Exception.Message)"
        exit 1
    }
    exit 0
}

# check
if (-not (Test-Path $state)) { Write-Host 'network gate was not armed; nothing to check'; exit 0 }
$armed = Get-Content -Raw $state | ConvertFrom-Json
$started = [DateTime]::Parse($armed.started).ToUniversalTime()
$byTail = @{}
foreach ($property in $armed.programs.PSObject.Properties) {
    $tail = ($property.Name -replace '^[A-Za-z]:', '').ToLowerInvariant()      # \a\...\x.exe
    $byTail[$tail] = @($property.Value)
}
$findings = @()
$events = @(Get-WinEvent -FilterHashtable @{ LogName = 'Security'; Id = 5157; StartTime = $started.ToLocalTime() } -ErrorAction SilentlyContinue)
foreach ($event in $events) {
    $data = @{}
    foreach ($node in ([xml]$event.ToXml()).Event.EventData.Data) { $data[$node.Name] = $node.'#text' }
    $app = ([string]$data['Application']).ToLowerInvariant()
    $match = $byTail.Keys | Where-Object { $app.EndsWith($_) } | Select-Object -First 1
    if (-not $match) { continue }
    $address = [string]$data['DestAddress']
    if ($address -match '^(127\.|::1$|0:0:0:0:0:0:0:1$)') { continue }
    foreach ($test in $byTail[$match]) {
        $findings += [ordered]@{ test = $test; program = (Split-Path -Leaf $match); address = $address
                                port = [string]$data['DestPort']; time = $event.TimeCreated.ToUniversalTime().ToString('o') }
    }
}
$unique = @($findings | Sort-Object { "$($_.test) $($_.address):$($_.port)" } -Unique)
$allBlocked = @(Get-WinEvent -FilterHashtable @{ LogName = 'Security'; Id = 5157; StartTime = $started.ToLocalTime() } -ErrorAction SilentlyContinue).Count
Write-Record @{ job = $Job; armed = $true; programs = @($armed.programs.PSObject.Properties).Count
                program_paths = @($armed.programs.PSObject.Properties | ForEach-Object Name)
                exempt = @($armed.exempt); script_tests = @($armed.script_tests)
                events_read = $events.Count; blocked_any_program = $allBlocked
                mode = $gateMode; findings = $unique }
$level = if ($gateMode -eq 'fail') { 'error' } else { 'warning' }
foreach ($f in $unique) { Write-Host "::${level}::network gate: test $($f.test) tried $($f.address):$($f.port) (blocked)" }
"network gate: $($unique.Count) blocked attempt(s) to a non-loopback host from this job's tests ($($events.Count) blocked-connection event(s) in the window)"
Get-NetFirewallRule -Group $group -ErrorAction SilentlyContinue | Remove-NetFirewallRule -ErrorAction SilentlyContinue
if ($unique.Count -and $gateMode -eq 'fail') { exit 1 }   # fail mode: the shard fails; proof.json names each attempt
exit 0
