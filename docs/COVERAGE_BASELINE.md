# Coverage: the ledger (G14) and the first baselines (R5-G14-16)

## The coverage ledger (G14, 2026-11-16)

Line AND branch coverage of every native product suite, per subsystem, with a ratchet. It replaces
the curated-set line measurement below as the nightly's coverage job.

- **What is measured.** `scripts/build_coverage_tree.ps1` configures a clang-cl tree (Ninja,
  RelWithDebInfo, `-DENABLE_COVERAGE=ON`) and builds every executable test CTest runs under the
  `product` label. `scripts/run_branch_coverage.ps1 -SummaryJson ...` runs those tests (a standard
  user, offscreen) and writes llvm-cov's per-file summary (`export -summary-only`) next to the
  missed-branch report. MSVC emits no coverage mapping, which is why the tree is clang-cl.
- **Subsystems.** `scripts/coverage_subsystems.json` maps each first-party file to one subsystem by
  path; a header under `include/sak` counts with the `src/` source of the same name. Each
  subsystem carries a floor for lines and for branches.
- **The ratchet.** `scripts/coverage_ledger.py check` folds the summary into subsystems and compares
  it with `scripts/coverage_baseline.json`: no subsystem's line or branch rate may fall below the
  ledger by more than the recorded tolerance; a file the ledger does not list is new code and must
  meet its subsystem's floors; a subsystem that measured nothing fails. `update` raises the ledger
  from a run that passed and never lowers it; the check also compares the ledger with the one it
  replaced (`scripts/ratchet_history.py`), so a hand edit that lowers it fails. The one way down
  is `lower`, on an owner's ruling, for a subsystem an environment cannot reach: it takes the
  named subsystem to a run's rates, records under `lowered` the pairs it replaced and the reason,
  and the history check accepts that one step and no later one. The check cannot tell that record
  from a hand-written one, so a `lowered` record needs an owner's ruling and is reviewed like any
  baseline change.
- **Tiers.** T4: the nightly's `coverage` job, and the `coverage-ledger` manual hook after a local
  coverage build. The ledger's own logic is `tests/unit/test_coverage_ledger.py` (label
  `coverage`).
- **Targets the coverage tree cannot compile** are listed with their reason under
  `excluded_targets` in `scripts/coverage_subsystems.json`: test-source defects clang reports and
  MSVC accepts. The coverage tree keeps the project's `-Werror` diagnostics
  (`check_build_system_lint.ps1` refuses a coverage warning silence), so each is fixed in its test
  (phase B of `docs/QUALITY_BURNDOWN.md`) and then leaves the list, which only adds measurement.

### First measurement (testpc2, 2026-11-17, main f2c45ff9)

clang-cl 23.1.3 coverage tree, all 257 measured test executables linked between 07:13 and 07:37
by builds that each exited 0 (the binaries are newer than the build start; earlier binaries
whose build log had been overwritten were not used). 261 product tests, `ctest -j2` with test
limits scaled x5 (testpc2 was shared with other lanes), all passing, about twelve minutes of
tests. Total: **45.0% of lines (103,075 / 228,931), 35.9% of branches (26,215 / 72,973)**, 564
files.

| Subsystem | Lines | Line rate | Branches | Branch rate | Floor line / branch |
|---|---:|---:|---:|---:|---:|
| actions | 2,349 / 4,146 | 56.66% | 661 / 1,304 | 50.69% | 50 / 35 |
| ai | 12,106 / 16,229 | 74.59% | 3,907 / 6,162 | 63.40% | 70 / 55 |
| apple-filesystems | 5,851 / 31,879 | 18.35% | 1,458 / 10,872 | 13.41% | 70 / 55 |
| browser-and-desktop-mcp | 4,428 / 6,474 | 68.40% | 1,048 / 1,981 | 52.90% | 60 / 45 |
| cleanup-and-uninstall | 6,176 / 10,758 | 57.41% | 2,070 / 3,966 | 52.19% | 65 / 50 |
| core-other | 19,443 / 36,213 | 53.69% | 5,618 / 11,900 | 47.21% | 60 / 45 |
| downloads-and-media | 4,146 / 9,164 | 45.24% | 1,163 / 3,021 | 38.50% | 65 / 50 |
| elevation-and-process-containment | 2,044 / 3,907 | 52.32% | 663 / 1,545 | 42.91% | 60 / 45 |
| email | 8,054 / 12,031 | 66.94% | 2,775 / 4,796 | 57.86% | 70 / 55 |
| gui | 28,776 / 69,421 | 41.45% | 4,199 / 18,072 | 23.23% | 40 / 25 |
| network | 5,294 / 8,514 | 62.18% | 1,528 / 2,744 | 55.69% | 55 / 40 |
| partition-safety | 3,100 / 18,056 | 17.17% | 775 / 5,996 | 12.93% | 70 / 55 |
| threading | 1,308 / 2,139 | 61.15% | 350 / 614 | 57.00% | 55 / 40 |

- **What the denominator is.** llvm-cov counts only code linked into an instrumented test
  executable. `src/tools/` and `src/main.cpp` are linked into none, so they are not in the table
  at all (each has a floor, met the day a test links it), and a source no test links is invisible
  rather than 0%. The 20 targets under `excluded_targets` and the 11 tests under `excluded_tests`
  (layout-, time- or session-bound under a coverage build on a loaded PC; each with its reason)
  are outside the run. partition-safety and apple-filesystems are low because their heavy tests
  are the certification and live-disk suites, which never run here.
- **Floors** are the bar a new file (or a newly measured subsystem) must meet, not today's rate:
  several subsystems sit under their own floor today, and the ledger holds them at their measured
  rate until phase B raises them.
- **Tolerance.** Two pairs of identical runs of one tree (266 profiles each run) differed by at
  most 0.33 points in every subsystem except elevation-and-process-containment, which differed by
  up to 1.23 points (process start, timeout and job-object paths that depend on timing under
  load). The ledger's tolerance is 0.5 points, with 2.0 for that subsystem alone
  (`--subsystem-tolerance`); the history check refuses either rising.
- **Three runner defects found on the way**, all fixed in `scripts/run_branch_coverage.ps1`:
  - each test process wrote `sak-%p.profraw`, and Windows reuses a process ID within one run, so
    a later process silently replaced an earlier one's profile. Two identical runs differed by up
    to 7.3 points in one subsystem (one file 1,129 lines apart) and left 256 and 259 profiles. Now
    `sak-%p-%m.profraw` (the binary's signature as well): 266 profiles in every run since.
  - `llvm-cov show` over every first-party file passed 16M characters, the capture limit of
    `process_capture.ps1`, so the missed-branch step failed after a green test run. It now writes
    one file per source (`-output-dir`) and the runner reads them.
  - with the developer environment imported (as the nightly does), Visual Studio's CMake puts a
    second `ctest.exe` on PATH and the runner stopped on an array of both; it now takes the first
    in PATH order, as it does for the LLVM tools.
- **Drill.** The same tree measured without `test_ai_orchestrator` (the one suite that covers
  `ai_orchestrator.cpp`) fails the ledger: "ai: lines fell from 74.59% to 71.77%" and "ai:
  branches fell from 63.40% to 60.01%", exit 1; the second identical run passes. Nothing in the
  tree was changed for it.
- **What the ratchet does not see.** It is per subsystem, so a test that leaves the run while
  other suites still cover its code passes: without `test_ai_command_guard`, ai lost 21 lines
  (0.13 points, inside 0.5).

### Re-initialized for the workflows subsystem (testpc2, 2026-12-08, tree f026f496)

The workflow engine (`src/flow/`, from f12abe16, 2026-11-20) matched no pattern in
`scripts/coverage_subsystems.json`. It met the ledger's line at the merge b41c4479 (2026-11-23),
after the ledger's last raise (fb130e91), and from then on the check could give no verdict: "files
no subsystem pattern matches (extend coverage_subsystems.json)", exit 2, for its 46 files. The map
now has a `workflows` subsystem, `^(src/flow|include/sak/flow)/` (the shape of `ai`'s pattern),
with the floors of `ai` (70 lines / 55 branches). A new map is measured into a new ledger, so
`scripts/coverage_baseline.json` was deleted and written again with `init` from the run below, in
the commit that changes the map.

Owner ruling, 2026-12-08: the ledger is re-recorded for 0.10.0 now; the under-floor files below are
accepted at their measured rates and are raised after 0.10.0. They are 30 files with 41 rates under
a floor: ai 21 files (30 rates), core-other 2 (3), gui 2 (3) and workflows 5 (5).

- **The run.** Tree f026f496 (commit a8b6c19b); the re-init commit changes only the map, the
  ledger and this file, none of which changes what the coverage tree builds or runs. clang-cl
  23.1.3 coverage tree on testpc2 with Qt 6.11.3. `scripts/run_branch_coverage.ps1 -SummaryJson`
  ran the instrumented tests unelevated in the console session: "100% tests passed out of 464"
  (462 `product` tests and the two `tooling` temp-leak checks, 496.6 seconds of tests), "Merging
  646 profile(s)", COVERAGE EXIT 0.
  - `coverage-summary.json` sha256
    `ef7c02672c3e15cc7bb45d0f012213e266953065975fa0360b089cda8832313b`
  - `ctest-junit.xml` sha256
    `f1d61d34a1bddf9ff447bb3dccb668cdb3631bd05198e53232ad8b117da12ed2`

  This is local evidence from the test PC; the nightly's coverage job is the CI measurement.
  Total: **72.50% of lines (219,109 / 302,239), 62.55% of branches (62,311 / 99,618)**, 904
  files. At the last raise (fb130e91) it was 67.79% and 57.33%.
- **The new subsystem.** workflows holds 48 files: 33 under `src/flow/` and 15 headers under
  `include/sak/flow/`. It measures 9,196 / 10,515 lines (87.46%) and 3,186 / 4,122 branches
  (77.29%), above both floors.
  - 13 of the headers count with the `src/flow/` source of the same name.
  - The other two have no source of their own name: `flow_chat_runs.h` and `flow_run_host.h`.
    The pattern names `include/sak/flow/` so that they count here too. Under the old map they
    counted in core-other (`^(src/core|include/sak)/`). They have 4 and 2 lines, all covered, and
    no branches.
  - Every one of the 904 first-party files was classified under the old map and the new. The 46
    the old map left unclassified all land in workflows. The only other files that move are those
    two headers, from core-other to workflows. No file under a floor comes from the move: neither
    header was in the old ledger, and both meet both floors.
- **Against the old ledger, under the new map** (before the re-init):
  - No subsystem fell by more than its tolerance. The only rate below its ledger value is
    cleanup-and-uninstall's branches: 57.63% against 57.69%. `init` records the measured value,
    so this ledger value goes from 57.69% to 57.63% (-0.06 points). That lowering is accepted: it
    happens once, at a reviewed map change, and it is inside both the 0.5-point tolerance and the
    0.33 points measured between identical runs.
  - The check found 43 problems: 41 under-floor rates in 30 files the old ledger did not list
    (the table below), and 2 suites that did not run (under Suites).
  - `init` lists every measured file. So these 30 files stop being new code, and from now on
    only their subsystem's rate holds them, which waives the new-code gate for them. The owner's
    ruling above accepts that for 0.10.0.

| Subsystem | Lines | Line rate | Branches | Branch rate | Previous ledger (fb130e91) | Floor line / branch |
|---|---:|---:|---:|---:|---:|---:|
| actions | 2,762 / 4,201 | 65.75% | 788 / 1,302 | 60.52% | 65.20% / 59.82% | 50 / 35 |
| ai | 38,661 / 44,947 | 86.01% | 12,774 / 16,956 | 75.34% | 80.91% / 69.26% | 70 / 55 |
| apple-filesystems | 25,948 / 33,555 | 77.33% | 7,505 / 11,412 | 65.76% | 76.60% / 64.68% | 70 / 55 |
| browser-and-desktop-mcp | 10,085 / 12,392 | 81.38% | 2,699 / 3,912 | 68.99% | 81.36% / 68.99% | 60 / 45 |
| cleanup-and-uninstall | 8,288 / 12,971 | 63.90% | 2,773 / 4,812 | 57.63% | 63.84% / 57.69% | 65 / 50 |
| core-other | 33,922 / 46,520 | 72.92% | 10,407 / 16,143 | 64.47% | 72.04% / 63.24% | 60 / 45 |
| downloads-and-media | 4,215 / 8,546 | 49.32% | 1,286 / 2,821 | 45.59% | 49.21% / 45.35% | 65 / 50 |
| elevation-and-process-containment | 3,323 / 5,504 | 60.37% | 1,127 / 2,187 | 51.53% | 60.03% / 50.09% | 60 / 45 |
| email | 10,233 / 12,451 | 82.19% | 3,604 / 4,866 | 74.06% | 81.59% / 73.60% | 70 / 55 |
| gui | 49,020 / 80,775 | 60.69% | 9,720 / 21,450 | 45.31% | 52.25% / 34.39% | 40 / 25 |
| network | 6,501 / 8,999 | 72.24% | 1,779 / 2,853 | 62.36% | 72.01% / 61.97% | 55 / 40 |
| partition-safety | 15,375 / 18,555 | 82.86% | 4,246 / 6,106 | 69.54% | 82.81% / 69.47% | 70 / 55 |
| threading | 1,580 / 2,308 | 68.46% | 417 / 676 | 61.69% | 68.28% / 61.08% | 55 / 40 |
| workflows | 9,196 / 10,515 | 87.46% | 3,186 / 4,122 | 77.29% | new | 70 / 55 |

The rates above are what this run measured on testpc2. The ledger no longer records network's:
since 2026-12-09 it records the hosted runner's 6,225 / 8,999 (69.17%) and 1,684 / 2,853
(59.03%) (see "Network held at the hosted runner's measurement" below).

- **Files.** The ledger lists 904 files (it listed 611).
  - 298 are new to it: 268 meet both floors, and the 30 that do not are in the table below.
  - 5 have left it, because they no longer exist. `include/sak/ai/ai_model_catalog.h` went in
    9db90f91. `include/sak/ai/ai_openai_model_client.h`, `include/sak/ai/openai_responses_client.h`,
    `src/ai/ai_openai_model_client.cpp` and `src/ai/openai_responses_client.cpp` went in 962b77d5.
- **Suites.** The ledger lists 464 suites (it listed 301): every suite that passed in the run.
  - 165 are new to it. `test_quick_action_panels` is among them: it left `excluded_tests` in
    dca9701e.
  - `temp_leak_reset` and `temp_leak_check` come in as CTest fixtures. They are the temp_leak
    fixture's setup and cleanup (`cmake/SakTestTempFolders.cmake`), which CTest adds to any run of
    a test that requires the fixture. `coverage_ledger.py tests --label product` names only the
    test executables. The nightly's coverage job uses that same route, so CI runs them and
    records them too.
  - Two have left it, because their tests were deleted with the code they tested. Both were
    deleted on 2026-11-18, on a line that met the ledger only at b41c4479.
    - `test_ai_model_catalog`: deleted by 9db90f91 ("D1 model list: the vendor's live list,
      filtered to models that call tools").
    - `test_ai_openai_model_client`: deleted by 962b77d5 ("ModelClient and
      MultiVendorModelClient swapped in; requests carry a route, never a key").

    Neither is an `excluded_tests` entry, because that list is for suites that still exist but
    leave the run for a stated reason.
- **Tolerances are unchanged.** The ledger keeps 0.5 points, with the previous ledger's
  `tolerance_reason`, byte for byte. It keeps 2.0 for elevation-and-process-containment
  (`--subsystem-tolerance`). The history check compares a ledger only with one written from the
  same map (`weakened()` returns nothing across a map change). So these values were carried over
  and compared by hand.
- **Checked.** From a scratch clone at a8b6c19b with the new map and the new ledger, run on the
  same summary:
  - `coverage_ledger.py check`: "COVERAGE LEDGER PASSED: 14 subsystems, 904 files, 464 suites",
    exit 0. The result was the same with the ledger as an uncommitted edit and with
    `--base-ref HEAD`.
  - The new map with the old ledger is refused ("coverage_subsystems.json changed since the
    ledger was written"), exit 2.
  - The map's fingerprint (`subsystems_sha256`) is
    `c4ba94e1deb5f8f2f1474249b76491fca28fd2244519176a0553755123be383f`.

**The 30 under-floor files the re-init absorbs (41 rates under a floor).**

| File | Subsystem | Floor line / branch | Lines | Line rate | Branches | Branch rate | Under |
|---|---|---:|---:|---:|---:|---:|---|
| `include/sak/ai/agent/ai_approval_gate_recorder.h` | ai | 70 / 55 | 0 / 1 | 0.00% | 0 / 0 | n/a | line |
| `include/sak/ai/agent/ai_compaction.h` | ai | 70 / 55 | 1 / 2 | 50.00% | 0 / 0 | n/a | line |
| `include/sak/ai/agent/ai_compaction_policy.h` | ai | 70 / 55 | 2 / 3 | 66.67% | 0 / 0 | n/a | line |
| `include/sak/ai/agent/ai_tool_scheduler.h` | ai | 70 / 55 | 0 / 1 | 0.00% | 0 / 0 | n/a | line |
| `include/sak/ai/agent/ai_turn_loop.h` | ai | 70 / 55 | 2 / 3 | 66.67% | 0 / 0 | n/a | line |
| `include/sak/ai/ai_chatgpt_sign_in.h` | ai | 70 / 55 | 1 / 3 | 33.33% | 0 / 0 | n/a | line |
| `include/sak/ai/ai_model_wire_chat.h` | ai | 70 / 55 | 0 / 1 | 0.00% | 0 / 0 | n/a | line |
| `include/sak/ai/ai_model_wire_responses.h` | ai | 70 / 55 | 0 / 3 | 0.00% | 0 / 0 | n/a | line |
| `include/sak/ai/tools/ai_product_tool_runner.h` | ai | 70 / 55 | 0 / 3 | 0.00% | 0 / 0 | n/a | line |
| `include/sak/ai/tools/ai_subagent_child_calls.h` | ai | 70 / 55 | 1 / 2 | 50.00% | 0 / 0 | n/a | line |
| `include/sak/ai/tools/ai_tool_json.h` | ai | 70 / 55 | 0 / 27 | 0.00% | 0 / 12 | 0.00% | line and branch |
| `src/ai/agent/ai_chat_session_factory.cpp` | ai | 70 / 55 | 267 / 331 | 80.66% | 46 / 86 | 53.49% | branch |
| `src/ai/agent/ai_model_requester.cpp` | ai | 70 / 55 | 30 / 55 | 54.55% | 5 / 14 | 35.71% | line and branch |
| `src/ai/ai_aws_sso_sign_in.cpp` | ai | 70 / 55 | 320 / 477 | 67.09% | 96 / 196 | 48.98% | line and branch |
| `src/ai/ai_azure_entra_sign_in.cpp` | ai | 70 / 55 | 174 / 239 | 72.80% | 43 / 88 | 48.86% | branch |
| `src/ai/ai_conversation_context_records.cpp` | ai | 70 / 55 | 14 / 22 | 63.64% | 2 / 6 | 33.33% | line and branch |
| `src/ai/ai_report_render.cpp` | ai | 70 / 55 | 612 / 888 | 68.92% | 167 / 342 | 48.83% | line and branch |
| `src/ai/tools/ai_command_tool_handler.cpp` | ai | 70 / 55 | 192 / 321 | 59.81% | 39 / 82 | 47.56% | line and branch |
| `src/ai/tools/ai_offline_tool_handler.cpp` | ai | 70 / 55 | 270 / 636 | 42.45% | 90 / 222 | 40.54% | line and branch |
| `src/ai/tools/ai_package_tool_handler.cpp` | ai | 70 / 55 | 57 / 265 | 21.51% | 21 / 96 | 21.88% | line and branch |
| `src/ai/tools/ai_tool_artifacts.cpp` | ai | 70 / 55 | 73 / 116 | 62.93% | 28 / 70 | 40.00% | line and branch |
| `include/sak/public_address.h` | core-other | 60 / 45 | 0 / 1 | 0.00% | 0 / 0 | n/a | line |
| `src/core/desktop_shell.cpp` | core-other | 60 / 45 | 0 / 122 | 0.00% | 0 / 40 | 0.00% | line and branch |
| `include/sak/section_separator.h` | gui | 40 / 25 | 0 / 1 | 0.00% | 0 / 0 | n/a | line |
| `src/gui/ai_screen_grab.cpp` | gui | 40 / 25 | 0 / 22 | 0.00% | 0 / 8 | 0.00% | line and branch |
| `include/sak/flow/flow_qc.h` | workflows | 70 / 55 | 1 / 2 | 50.00% | 0 / 0 | n/a | line |
| `src/flow/flow_file_io.cpp` | workflows | 70 / 55 | 206 / 308 | 66.88% | 71 / 123 | 57.72% | line |
| `src/flow/flow_harness_disks.cpp` | workflows | 70 / 55 | 113 / 173 | 65.32% | 38 / 62 | 61.29% | line |
| `src/flow/flow_placeholders.cpp` | workflows | 70 / 55 | 173 / 260 | 66.54% | 72 / 128 | 56.25% | line |
| `src/flow/flow_run_store.cpp` | workflows | 70 / 55 | 48 / 66 | 72.73% | 12 / 22 | 54.55% | branch |

### Network held at the hosted runner's measurement (nightly #2, 2026-12-09, tree c71e14d7)

The ledger above was recorded on testpc2, and its 0.5-point tolerance was measured there. The
first nightly to run it on a hosted runner (run 48224211947, tree c71e14d7) passed every
subsystem but network, whose lines fell from 72.24% to 69.17% and branches from 62.36% to 59.03%,
"LEDGER EXIT: 1". In the hosted runner's coverage run the WlanOpenHandle error branch
(src/core/wifi_analyzer.cpp:580, src/core/wifi_profile_scanner.cpp:243) was taken at every
evaluation, and in testpc2's at none (MISSED-BRANCH-REPORT.txt 3db3ca82 / e8f1e572), so the
Wi-Fi code's live paths did not run there. The denominators are the same (8,999 lines, 2,853
branches); the covered counts are not:

| File | testpc2 lines | Runner lines | testpc2 branches | Runner branches |
|---|---:|---:|---:|---:|
| `src/core/wifi_analyzer.cpp` | 468 / 580 | 269 / 580 | 153 / 240 | 84 / 240 |
| `src/core/wifi_profile_scanner.cpp` | 139 / 162 | 75 / 162 | 39 / 58 | 18 / 58 |
| `src/core/network_adapter_inspector.cpp` | 285 / 309 | 274 / 309 | 95 / 122 | 90 / 122 |

The third file's 11 lines and 5 branches were not traced. The rest of network differs by a few
lines either way.

Owner ruling, 2026-12-09: lower a ledger value only where an environment cannot reach it, and
keep the tolerance at 0.5. So network alone was lowered, with `lower`, to the runner's
measurement, and the reason is recorded in the ledger's `lowered` entry:

    python scripts/coverage_ledger.py lower --summary <the runner's coverage-summary.json>
        --root <checkout> --subsystem network --reason "<the reason in the ledger>"

- **The runs.** testpc2: `coverage-summary.json` sha256
  `ef7c02672c3e15cc7bb45d0f012213e266953065975fa0360b089cda8832313b` (the run above). The hosted
  runner: the `coverage-ledger` artifact of run 48224211947, `coverage-summary.json` sha256
  `5adddd481fd2e64060e25c3e42c496f420398f0939c0d5c50230fef0edc938d3`, "100% tests passed out of
  464". Each summary names the files under its build machine's checkout, so the commands ran on
  a copy with that prefix swapped for the local checkout and nothing else changed; that copy's
  table matches the nightly's line for line.
- **The branch evidence.** Each run's `MISSED-BRANCH-REPORT.txt` sits beside its summary. The
  runner's (sha256 `3db3ca82f8e703a48ca7ad370dd0ff41e3515ad6faf3f3f820c271489bd960bd`) reads
  `src\core\wifi_analyzer.cpp:580:9  never FALSE  if (result != ERROR_SUCCESS) {`, and
  `src\core\wifi_profile_scanner.cpp:243:9` the same. testpc2's (sha256
  `e8f1e57268efbefd07f4df237d269b0af67f65ecfb47471552bbad4479d46886`) reads "never TRUE" at both.
  The call itself is `src/core/wifi_analyzer.cpp:578`.
- **What changed.** network's covered counts only: lines 6,501 -> 6,225 of 8,999 (72.24% ->
  69.17%), branches 1,779 -> 1,684 of 2,853 (62.36% -> 59.03%). The other 13 subsystems, the
  tolerances, the files and the suites are as they were.
- **Every other subsystem passes on both.** No other subsystem is lowered. The runner measured
  five a little under the ledger, each inside the 0.5-point tolerance: core-other 72.74% /
  64.26% against 72.92% / 64.47% (the closest, 0.32 and 0.29 points left), gui's branches 45.28%
  against 45.31%, browser-and-desktop-mcp's lines 81.35% against 81.38%, and cleanup-and-uninstall
  63.89% / 57.61% against 63.90% / 57.63%. downloads-and-media measured higher on the runner
  (53.14% / 48.17% against 49.32% / 45.59%), so testpc2's rate stays the ledger's.
- **Checked** at the commit's tree, against both summaries:
  - `coverage_ledger.py check`, testpc2's summary: "COVERAGE LEDGER PASSED: 14 subsystems, 904
    files, 464 suites", exit 0.
  - `coverage_ledger.py check`, the runner's summary: "COVERAGE LEDGER PASSED: 14 subsystems, 905
    files, 464 suites", exit 0. The runner uploads no CTest report, so this local check read
    testpc2's for the suites; the nightly's own check read the runner's and found no suite
    problem.
  - Both with the ledger as an uncommitted edit and with `--base-ref 061b8405`, the history the
    next nightly sees. Without the `lowered` entry, or with it naming another pair, the check
    fails: "network: lines lowered from 72.24% to 69.17%".
- **It goes back up** when the Wi-Fi tests no longer depend on real Wi-Fi (a fake WLAN API under
  `src/core/wifi_analyzer.cpp` and `src/core/wifi_profile_scanner.cpp`): then the runner can
  reach testpc2's rate, and `update` from a runner's passing run raises network again. Until
  then, an `update` from a testpc2 run raises network to a rate the runner cannot reach, so the
  ledger is raised only from a hosted runner's run, or from a testpc2 run whose result is also
  checked against a runner's summary.

## The R5 line-coverage baseline (R5-G14-16, historical)

Kept for its reasoning and its exclusion inventory, which still applies. The nightly job it
describes was replaced by the ledger above on 2026-11-16, and `scripts/run_coverage.ps1`
(OpenCppCoverage, MSVC, line only) and its `coverage-measurement` manual hook were retired on
2026-11-17 (approved); the commands below name that retired script.

CODEX_REVIEW_5 MEASURED GAP 3 was that the suite had no coverage measurement of any
kind, so "N tests pass" carried an unknown denominator. This is the first real
measurement, produced with OpenCppCoverage 0.9.9.0 over a RelWithDebInfo build.

Reproduce it with:

```
cmake --build build --config RelWithDebInfo --target <core test targets>
scripts/run_coverage.ps1 -TestRegex '<regex>' -OutDir build/coverage
```

The script needs OpenCppCoverage (choco install opencppcoverage) and a RelWithDebInfo
build, because the default Release build strips the PDBs coverage maps against. It is
NOT a pre-commit hook: an instrumented run is far too slow for every commit. The CI
workflow carries an opt-in "coverage" job (workflow_dispatch) that installs the tool,
builds the core tests, runs this script, and uploads the HTML report.

Both coverage runners fail closed on stale or partial evidence. They remove their known outputs
before each run, require successful CTest and coverage-tool exits, reject empty reports, and delete
all final report paths again on failure. `OutDir` must be a strict, non-reparse descendant of the
selected `BuildDir`; repository roots, build roots, outside paths, files, and redirected parents are
refused before cleanup. `scripts/test_coverage_runners.ps1` proves these contracts with fake native
tools under PowerShell 7 and Windows PowerShell 5.1, including propagation of a real fake-child
CTest exit through the fake OpenCppCoverage parent.

## Scope of this baseline

Measured over a CURATED CORE SET of tests, not the full 235-test suite: the parsers and
the security boundary (PST, MBOX, ISO, the AI tool policy, the MIME/HTML/framing seams,
encryption, input validation, path utilities, crash reporter). The per-subsystem
aggregate below is therefore pessimistic for src/core: these exes statically link many
core files (via logger, error_codes, email_types) that this set does not exercise, and
every such line counts against the total. The per-file table is the sharper signal.

Measured 2026-08-30 with the CI-matched curated core regex. Exclusion inventory
(R5-G14-16c) added 2026-08-17.

## Per subsystem (curated core set)

| Subsystem      | Covered / Total | Line rate |
|----------------|-----------------|-----------|
| src\ai         | 624 / 702       | 88.89%    |
| include\sak    | 448 / 515       | 86.99%    |
| src\win32mcp   | 34 / 34         | 100.00%   |
| src\core       | 4073 / 6494     | 62.72%    |
| TOTAL measured | 5179 / 7745     | 66.87%    |

## Per file (the directly-tested files)

| File                      | Covered / Total | Rate   |
|---------------------------|-----------------|--------|
| email_html_sanitizer.h    | 19 / 19         | 100.0% |
| mbox_header_parser.h      | 32 / 32         | 100.0% |
| mbox_transfer_decoder.h   | 34 / 34         | 100.0% |
| native_messaging.cpp      | 34 / 34         | 100.0% |
| mbox_parser.cpp           | 387 / 431       | 89.8%  |
| ai_mcp_jsonrpc.h          | 25 / 28         | 89.3%  |
| ai_tool_policy.cpp        | 312 / 351       | 88.9%  |
| iso_analyzer.cpp          | 209 / 257       | 81.3%  |
| input_validator.cpp       | 262 / 337       | 77.7%  |
| encryption.cpp            | 288 / 385       | 74.8%  |
| path_utils.cpp            | 107 / 157       | 68.2%  |
| pst_parser.cpp            | 1178 / 1513     | 77.9%  |
| crash_reporter.cpp        | 15 / 60         | 25.0%  |

## What the low numbers tell us (and the follow-ups they name)

- **pst_parser.cpp improved from 30.6% to 77.9%.** Page-trailer-valid store seeds now reach
  the deep BTree, LTP, and messaging layers instead of stopping at header/CRC refusal. The
  remaining uncovered lines are the narrower malformed/degraded tails, not an unopened parser.
- **crash_reporter.cpp 25.0%.** Only the pure helpers are unit-tested; the actual
  SetUnhandledExceptionFilter / MiniDumpWriteDump path needs a real fault to exercise and
  is certified manually (see R5-G23-2). Coverage cannot reach it from a normal test.
- **The newly-fuzzed seams (sanitizer, mbox header, mbox transfer decoder, native
  messaging) are at 100%.** Extracting a parser into a pure seam and fuzzing it drives its
  lines fully, which is the coverage case for continuing the seam program.

## Coverage exclusion inventory (R5-G14-16c)

The headless unit suite runs with QT_QPA_PLATFORM=offscreen, no admin token, no real
hardware, and no network peer. A large, security-critical slice of the tree therefore
CANNOT execute under coverage by construction -- it is instead certified by live rigs,
external elevated gates, real-kernel round-trips, or manual QA. Below is that exclusion
set: the file, the specific area, why headless cannot reach it, and what certifies it
instead. In every case the PURE logic beside the excluded code (validators, parsers,
decision functions, script/string builders) IS unit-tested; only the hardware/OS/GUI
boundary is excluded. This inventory is what makes "coverage over testable code" honest:
these lines are out of the testable-headless universe on purpose, not skipped.

### 1. Raw storage device I/O (real \\.\PhysicalDriveN handles)

- `src/threading/flash_worker.cpp` **openDevice/queryDeviceSectorSize/queryDeviceCapacity** -- CreateFileW on \\.\PhysicalDriveN + IOCTL identity/geometry/length; unit tests hit PhysicalDrive99/999 which never open. Cert: flash_live_certifier, artifacts/flash-live-certification/disk3-flashworker-b4/report.txt, R1 cert b29506f.
- `src/threading/flash_worker.cpp` **writeImage/writeChunk/finalizeWrite** -- sector-aligned NO_BUFFERING WriteFile to a real device (destructive). Cert: flash_live_certifier full-verify (64 MiB, source SHA-512 == device SHA-512).
- `src/threading/flash_worker.cpp` **verifyFull/verifySample/compareDeviceBlock** -- NO_BUFFERING read-back + hash of on-disk bytes. Cert: flash_live_certifier B4-01/06/07.
- `src/threading/flash_worker.cpp` **refuseIfTargetIsOsDisk/physicalDriveBacksWindows** -- OS-disk self-guard via IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS. Cert: flash_live_certifier system-disk refusal; manual.
- `src/core/flash_coordinator.cpp` **physicalDriveOsDiskCheck / unmountVolumes offline path** -- authoritative boot-disk guard + persistent-OFFLINE dismount (needs admin + real disk). Cert: b29506f + partition-manager-certification VM-lab admin report.
- `src/core/drive_unmounter.cpp` **preventAutoMount/ejectDrive/lockAndDismountVolume** -- IOCTL_DISK_SET_DISK_ATTRIBUTES OFFLINE + eject/lock/dismount on a real removable disk. Cert: flash-live-certification unmount stage; manual.
- `src/core/partition_raw_device_io.cpp` **WindowsRawDevice (aligned read/write/seek/sync)** -- instantiates only for a real raw-device path; headless drives the QFile image branch. Cert: partition-manager strict VHD run + APFS physical-USB (apfs-a8-status). (The pure classifiers isWindowsRawDevicePath/canonicalRawDevicePath ARE unit-tested.)
- `src/core/drive_scanner.cpp` **queryDriveInfo/physicalDriveBootProbe/enumeratePhysicalDriveNumbers** -- enumerates real \\.\PhysicalDriveN + per-disk IOCTLs; hardware-specific. Cert: manual (real-drive enumeration on Randy's PC).
- `src/core/stress_test_worker.cpp` **runDiskStress/writeDiskStressFile** and `src/core/disk_benchmark_worker.cpp` **runSequential/RandomQd32 + createTestFile** -- NO_BUFFERING direct I/O throughput against real media (hardware-bound). Cert: manual live rig (validators validateDiskTarget/duration/block-size ARE unit-tested).
- `src/core/partition_executor.cpp` **executeElevatedScript/executeScript** -- diskpart apply against a real disk through the elevated broker. Cert: partition-manager strict disposable-VHD (12/12 gates) + VM-lab admin report.

### 2. Foreign-filesystem writes certified only by a real OS kernel round-trip

- `src/core/partition_apfs_writer.cpp` **commitRaw* family + formatExistingContainerTarget (raw-device branch)** -- in-place COW commit / format to a real \\.\PhysicalDrive; mountability provable only by the macOS kernel. Cert: APFS A2/A7 in-place + physical-USB (apfs-a2-inplace-commit-status, apfs-a8-status); MacBook kernel rig 10.10.11.38. (setRawDeviceTargetPredicateForTesting drives the ORCHESTRATION headless; the device open/aligned-write/flush is excluded.)
- `src/core/partition_apfs_writer.cpp` **FileVault ONEKEY + per-file-encrypted format** -- AES-XTS-encrypted keybag/fs-tree; correctness = kernel UNLOCKS+mounts (apfsck cannot read VEK-encrypted metadata). Cert: APFS A6 Apple-cert (apfs-a6-encryption-status).
- `src/core/partition_apfs_writer.cpp` **commitRawSnapshotRevert (deferred revert_to_xid/sblock tag)** -- kernel performs the actual post-snapshot-divergence discard on next mount. Cert: APFS A3 REVERT Apple-cert.
- `src/core/partition_apfs_writer.cpp` **commitRawResize (in-chunk grow)** -- consistency of the grown container proven only by kernel remount + fsck_apfs on media spanning new_size. Cert: APFS A7 + physical-USB raw grow bed2d29.
- `src/core/partition_apfs_writer.cpp` **transparent-compression inserts (decmpfs zlib/lzfse/lzvn/lzbitmap, resource-fork algos 4/8/12/14)** -- fidelity = Apple's kernel decompressor returns the original (kernel md5). Cert: APFS A5 + resource-fork (apfs-a5-compression-status, apfs-resource-fork-status).
- `src/core/partition_apfs_writer.cpp` **multi-chunk/CAB-tier + multi-volume format emission** -- validity proven by kernel auto-synth+mount + fsck_apfs on the shared-spaceman container. Cert: APFS A1/A4 + apple-tool-evidence/report.json (qemu macOS apfs.kext). (computeContainerGeometry IS unit-tested.)
- `include/sak/partition_apfs_writer.h` **crash_replay/rollback_boundary/hardware_raw_media evidence fields** -- attest a real power-loss round-trip (write, hard-kill mid-commit, reboot, kernel recovery, fsck). Cert: APFS A8 crash-rollback pngs (the validator only checks the bit is present).
- `src/core/partition_hfs_file_system_writer.cpp` **replayJournal / createHardlink/Symlink / replaceFileWithAllocationGrowth+decmpfs** -- BE journal replay, indirect-node hardlinks, extent-growth/compression proven by fsck_hfs + HFS+ kernel mount readback. Cert: HFS+ H1-H8 phys-USB Apple-cert (h2-hfs-btree-scope).

### 3. Admin / OS-mutating ops (elevation; would damage the host)

- `src/core/cleanup_worker.cpp` **removeService/removeScheduledTask/removeFirewallRule** (sc/schtasks/netsh delete) and **deleteRegistryKey/Value** (RegDeleteTreeW) -- irreversibly remove real host state; CATASTROPHIC-gated. Cert: parse/decision helpers unit-tested (test_leftover_scanner); execution manual/live (R3 WAVE F).
- `src/core/ethernet_config_manager.cpp` **runNetsh/restoreSettings/restoreDhcpMode/restoreStaticIp/restoreDnsServers/setDnsServers** and `src/core/app_mutating_actions.cpp` **setAdapterDhcp/StaticIp/Dns** -- elevated netsh rewrites live adapter IPv4/DNS. Cert: `ipv4FieldsWellFormed` + snapshot round-trip unit-tested (`tests/unit/test_ethernet_config_manager.cpp`); live apply is [[no-vm-networking-cert]], certed once on Randy's PC (R3 WAVE F). (Corrected 2026-08-30: this line named `setSourceDhcp`, `applyStaticIp` and `isIpv4Literal`. The first and third exist nowhere in the repo, and `applyStaticIp` lives in `src/gui/network_diagnostic_panel.cpp`, not this file -- so a reader checking the coverage claim would have found nothing to check.)
- `src/core/wifi_setup_script.cpp` **connectWifiWindows** and `src/actions/reset_network_action.cpp` **executeResetWinsock/IpStack/Firewall** -- netsh wlan connect / full stack teardown (needs a real AP / would sever connectivity). Cert: profile-XML builder + validators unit-tested; connect manual + [[no-vm-networking-cert]].
- `src/core/restore_point_manager.cpp` **createRestorePoint** (elevated Checkpoint-Computer) and `src/actions/backup_bitlocker_keys_action.cpp` **executeExtractKeys** (Win32_EncryptableVolume WMI) -- need admin + live System Restore / a real BitLocker volume. Cert: parse helpers unit-tested; BitLocker external gate launch_partition_manager_bitlocker_mutation_external_gate_elevated.cmd.
- `src/core/partition_executor.cpp` / `src/core/partition_script_builder.cpp` **executeElevatedScript / mbr2gpt convert emission** and `src/core/windows_usb_creator.cpp` **runDiskpartScript/cleanAndPartitionDisk** -- diskpart/mbr2gpt/bcdboot against a real boot/removable disk. Cert: script BUILDERS + safety validators unit-tested; external VM/USB gates (run_partition_manager_destructive_certification, mbr2gpt external gate).
- `src/core/elevation_manager.cpp` **executeElevated/restartElevated** + `src/core/elevation_broker.cpp` **launchHelper/connectPipe/verifyServerImage** + `src/core/elevated_pipe_server.cpp` **createPipe/ConnectNamedPipe** -- ShellExecuteExW runas UAC + elevated-helper named-pipe handshake (needs interactive consent + a live elevated peer). Cert: isElevated/serializeArgs/error-message helpers unit-tested; round-trip via elevated external gates; manual.

### 4. Crash / fault / exception handlers (need a real fault to fire)

- `src/core/crash_reporter.cpp` **sakUnhandledExceptionFilter + MiniDumpWriteDump + re-entrancy guard + install (SetUnhandledExceptionFilter)** -- run only on a genuine unhandled SEH fault with live EXCEPTION_POINTERS; faulting in-process would abort the test runner. Cert: R5-G23-2; helpers crashFileStem/exceptionCodeName/formatSummary unit-tested (test_crash_reporter); filter body manual/soak.
- `src/main.cpp` **fatal boundary + font-warmup teardown join** -- the extracted production fatal-boundary functions now run in the compiled nonmodal probe in `scripts/test_startup_budget.ps1` (23 assertions, registered CTest). This is automated behavior proof, not branch measurement in the curated core instrumented binary. Native interactive fatal reporting, the complete entrypoint teardown and real GUI/font-database races still require separate runtime proof; the entire fatal boundary is no longer manual-only.
- `src/threading/worker_base.cpp` **stopAndJoin forced terminate()+std::abort watchdog** -- runs only if a thread survives terminate()+5s join (cannot manufacture headless). Cert: cooperative stop certified by test_worker_base destructorStopsThread; abort is never-reached last resort.
- `src/gui/main_window.cpp` **~MainWindow m_shutting_down teardown guard** -- suppresses a currentChanged-during-destruction use-after-free needing a real window-teardown race. Cert: commit 806d5c5 + 20-run Release shutdown soak 0/20 (manual).

### 5. Live external clients and network peers

- `src/core/connectivity_tester.cpp` **sendIcmpEcho/traceroute/probeHop**, `src/core/dns_diagnostic_tool.cpp` **performQuery**, `src/core/port_scanner.cpp` **scanPort/runTcpProbe**, `src/core/bandwidth_tester.cpp` **runIperfTest**, `src/core/network_share_browser.cpp` **enumerateShares/testReadWriteAccess** -- real ICMP/DNS/TCP/iperf3/SMB against a live peer; headless has none. Cert: manual (live on Randy's PC); the parse/mapping helpers (sanitizeConfig, answersEquivalent, getServiceName, iperf3 output parse) are unit-tested.
- `src/core/linux_iso_downloader.cpp` / `src/core/uup_dump_api.cpp` / `src/core/uup_iso_builder.cpp` **startDownload / fetch* / aria2+UUPMediaConverter pipeline** -- real multi-GB HTTPS downloads + external process ISO assembly. Cert: manual; URL/redirect-safety + isSafeAria2FileEntry guards fuzzed (test_fuzz_uup_manifest_guard, test_linux_iso_downloader).
- `src/core/wifi_analyzer.cpp` **WLAN scan (WlanScan/WlanGetAvailableNetworkList)** -- real radio scan of nearby APs (never on the VM per no-VM-networking). Cert: manual; frequencyToChannel/deriveBssSecurity/lookupVendor unit-tested.
- `src/win32mcp/browser_control.cpp` / `win32_mcp_input.cpp` / `win32_mcp_desktop.cpp` / `native_messaging.cpp` **CDP pipe exchange / SendInput / UIA walk + capture / native-messaging relay** -- drive a real Chrome + real desktop session. Cert: Track B browser/desktop live-cert rig (VM 10.10.11.183, ext 0.3.11); framing/contract fuzzed (test_fuzz_mcp_framing, test_browser_contract).
- `src/core/email_export_worker.cpp` **exported PST/EML/MBOX open-in-client fidelity** -- opening in real Outlook/Thunderbird is a human-observed live cert. Cert: R5-G23-11 (BLOCKED-ON-USER); writer byte-output unit-tested (test_email_export_worker, test_html_email_writer).

### 6. GUI paths a headless offscreen session cannot drive

- `src/gui/ai_assistant_panel.cpp` **runScreenshotTool (grabWindow(0))** and `src/gui/splash_screen.cpp` **showCentered/paintEvent** -- capture/composite the real desktop framebuffer; offscreen never exposes/composites. Cert: docs/AI_ASSISTANT_MANUAL_QA_RUNBOOK.md + ai-assistant-vm-smoke.
- `src/gui/main_window.cpp` **Run-as-Admin -> restartElevated** -- ShellExecuteExW runas raises a secure-desktop UAC prompt. Cert: manual (R3 WAVE F elevation live-cert).
- `src/gui/file_management_explorer_panel.cpp` **QDrag::exec startDrag + cross-process drop eventFilter** -- native blocking DnD modal / OS shell CF_HDROP delivery. Cert: manual; the mime-decision helpers (dropActionFor, mimeHasPasteableItems) ARE unit-tested.
- `src/gui/image_flasher_panel.cpp` **QFileDialog::getOpenFileName** -- native OS file picker (no DontUseNativeDialog set). Cert: manual QA runbook.
- clipboard interop (`network_diagnostic_panel.cpp`, `partition_manager_panel.cpp`, `advanced_uninstall_panel.cpp`, `ai_transcript_view.cpp` **clipboard()->setText**) -- real cross-app OS clipboard/CF_UNICODETEXT delivery. Cert: manual.
- `src/gui/detachable_log_window.cpp` **moveEvent snap (frameGeometry)**, `src/gui/info_button.cpp` **availableGeometry clamp**, `src/gui/file_explorer_status_center_widget.cpp` **devicePixelRatioF HiDPI branch** -- depend on a real WM frame / real monitor bounds / DPR != 1. Cert: manual.

## Branch coverage (R5-G14-16b) -- DONE 2026-08-25

Branch coverage is now measurable: `scripts/run_branch_coverage.ps1` over a clang-cl tree
configured with `-DENABLE_COVERAGE=ON` (the CMake option refuses to configure under MSVC
rather than emit uninstrumented binaries whose empty report would read as full coverage).
The runner publishes `BRANCH-SUMMARY.txt` and `MISSED-BRANCH-REPORT.txt` only after CTest,
llvm-profdata, `llvm-cov report`, and `llvm-cov show` all succeed; a failure removes profiles,
merged data, temporary output, and both final reports.

As of 2026-09-02, this tree keeps clang-cl's missing-designated-field diagnostic fatal.
Optional aggregate members declare their value-initialized defaults directly, while MSVC-only
driver options are emitted only for the Microsoft compiler. `check_build_system_lint.ps1`
rejects either removed coverage warning silence if it returns.

WHY IT WAS NEEDED, measured rather than argued. A line is "covered" the moment any part of
it executes, so an untaken arm sharing a line with a taken one is invisible.
`include/sak/mbox_transfer_decoder.h` sits at 100.0% in the per-file table above. Measured
with branch coverage against the pre-b99 test corpus it was **87.50%, four branches never
taken**:

| branch | source |
|--------|--------|
| `hex1 == '\n'`  | the bare-LF soft break every Unix mailer writes |
| `hex2 == '\n'`  | the CRLF arm of the soft-break ternary |
| `ok_second`     | short-circuited away by every malformed-hex fixture |
| whitespace arm  | the base64 unwrap every wrapped MIME body takes |

All four were real holes, found by hand in sweep b99 and pinned there; the same file now
reports 32/32 branches. Line coverage read 100% throughout.

### First whole-suite measurement (2026-08-25, at commit 58fcb1a2)

Scope: **228 of the 246 built test executables**. Eighteen do not compile under clang-cl and
are listed below -- they fail on conformance differences MSVC permits (a default member
initializer used inside its own enclosing class, protected-member access, a using-declaration
naming its own class), NOT on anything wrong with the tests. Excluded targets:

    test_active_connections_monitor    test_migration_report
    test_ai_app_action_planner         test_msg_writer
    test_ai_assistant_panel_tool_dispatch  test_network_diagnostic_controller
    test_ai_command_tool_planner       test_package_matcher
    test_app_installation_worker       test_pst_splitter
    test_browser_bridge_pipe           test_pst_writer
    test_browser_bridge_relay          test_quick_action
    test_dbx_writer                    test_user_data_manager
    test_imap_uploader                 test_win32_mcp_server

Raw result: **19,788 branches never taken in one direction**, across 272 files. That raw
number is NOT a work list, and quoting it as one would misrepresent it: it counts every
region the exclusion inventory below already documents as unreachable from a unit test. The
five largest contributors are all in those categories --

| file | missed | exclusion |
|------|--------|-----------|
| include/sak/partition_hfs_internal.h | 3339 | #2 foreign-FS writes, macOS-kernel certified |
| src/core/partition_apfs_writer.cpp | 1662 | #2 same |
| src/gui/partition_manager_panel.cpp | 1258 | #6 GUI |
| src/gui/file_management_explorer_panel.cpp | 1143 | #6 GUI |
| src/gui/wifi_manager_panel.cpp | 245 | #6 GUI |

Subtracting the GUI and foreign-filesystem-writer trees leaves **10,964 actionable missed
branches**, written to `build-cov/coverage/ACTIONABLE.txt` by the script. Those are branches
in code the suite does drive, and they are the same class the G18-4 weak-assertion sweep has
been finding by inspection -- a guard whose refusal arm no fixture reaches, because every
fixture supplies the benign shape the guard exists to reject. Sample, from a file sweep b97
had already been through:

    uup_iso_builder.cpp:67  never TRUE  if (unit == QLatin1String("KiB"))
    uup_iso_builder.cpp:70  never TRUE  if (unit == QLatin1String("GiB"))
    uup_iso_builder.cpp:81  never TRUE  info.exists() && (info.isSymLink() || info.isJunction())
    uup_iso_builder.cpp:88  never TRUE  !value.contains('\n') && !value.contains('\r')

The junction arm is the same shape that turned up a real subtree-escape defect in G10-9.

Caveats that bound the number honestly: coverage over a SUBSET of tests overstates misses,
because a test binary statically links code it never drives (the same distortion noted for
the per-subsystem table above) -- so the eighteen excluded targets inflate the count for the
PST/MSG/DBX writer and user-data files in particular. llvm-cov also reported 1259 functions
with mismatched data across the merged profile, whose counts are correspondingly unreliable.

## Not yet done (tracked, not claimed)

The measured line baseline above is over the
CURATED CORE SET, not the full suite; raising specific reachable numbers is tracked as its
own increments (e.g. R5-G14-5 adds page-trailer-valid PST store seeds so pst_parser.cpp
executes its deep BTree/LTP layers). The dispositions of R5-G14-16a (enforce 100% line) and
R5-G14-16d (wire a blocking gate) are recorded against those items in
docs/archive/CODEX_REVIEW_5_REMEDIATION.md.
