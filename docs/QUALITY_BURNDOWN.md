# Quality burn-down for v0.9.4 (lane L6, phase B)

The owner wants the whole quality backlog closed for v0.9.4: every clang-tidy finding of the root
`.clang-tidy`, the naming debt (PANEL-6 and the rest), and the surviving mutants of the high-risk
subsystems, down to zero or to a written, owner-approved suppression for a real tool limit. Phase A
(2026-11-16) built the ratchets that hold the line while that happens and measured where it starts.
Phase B is the burn-down itself, and starts when the coordinator says the other v0.9.4 lanes have
merged. This document is its plan; the numbers in it are the phase A measurement, and the
baselines named below are the only live count.

| Debt | Live count | Ratchet | Tier |
|---|---|---|---|
| clang-tidy findings, naming included | `scripts/clang_tidy_baseline.txt` (`# total:` line) | `scripts/clang_tidy_ratchet.py` | T2 (changed translation units), T4 (all) |
| Coverage per subsystem | `scripts/coverage_baseline.json` | `scripts/coverage_ledger.py` | T4 |
| Surviving mutants, high-risk subsystems | `scripts/mutation_sweep_baseline.json` | `scripts/mutation_sweep.py` | T4 (manual dispatch) |

## How phase B works a file

1. Take the file's group from the tables below; skip it while its owner lane has not merged.
2. Fix the findings in the source (a suppression only for a proven tool limit, with the reason
   beside it and the owner's approval recorded here).
3. Build, run the tests the change reaches, and drill any behavior change, as for any fix.
4. Run the ratchet over the file on a PC that builds and lower the baseline in the same commit:
   `python scripts/clang_tidy_ratchet.py --mode changed --files <file> --update-baseline`.
   A header is lowered by the nightly's full run (or a full run on a test PC), because its
   findings depend on which translation units include it.
5. AGENTS.md's trap "Static-analysis fix that compiles" applies: re-run the analyzer, not only the
   compiler, after making anything const or static; the ratchet's changed-mode run is that re-run.

Checks with a reliable clang-tidy fix-it (`modernize-*`, `readability-braces-around-statements`,
`readability-implicit-bool-conversion`, `readability-qualified-auto` and the like) can be applied
per file with `scripts/run_clang_tidy.ps1 -Checks <check> -FileFilter <file> -Fix`; every such
run is followed by a build and the tests, never trusted on the fix-it alone. While other lanes are
open, `-Fix` is not used over many files: it also edits every header the translation unit
includes, other lanes' headers among them. The waves below export the fixes instead and apply only
the ones that pass the filter.

## Phase B so far, and the decisions that shape it (2026-11-17)

Phase B started on 2026-11-17 on L6-only files, before the other lanes merge (coordinator):

- **L6-only files.** A file is L6's when no other lane worktree has changed it since f2c45ff9
  (`git diff --name-only f2c45ff9` plus untracked files, in every worktree `git worktree list`
  shows), re-mapped before each step because lanes grow. On 2026-11-17 20:15: 463 L6-only files
  with findings, 8,137 findings. Lane files wait for their lane's merge.
- **Done on L6-only files:** batch 1, eleven files with one finding each (a19b94c3, 20,660 to
  20,649); batch 2, fifteen files with two each (9740a549, to 20,619). Each was built on testpc2
  (RelWithDebInfo, every build exit 0, test executables proven newer than the build) and its tests
  run in the scheduled-task context; the commit messages list them.
- **Owner decision, 2026-11-17: after v0.9.4.** `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access`,
  `performance-enum-size` and `bugprone-throwing-static-initialization` are not fixed and not
  suppressed for this release: the ratchet holds them, so none can grow.
- **After the lanes merge (coordinator):** `readability-identifier-naming`, on the merged branch,
  in groups, last within each file (a rename reaches every caller, test and mutation anchor), and
  `modernize-use-nodiscard` (a new `[[nodiscard]]` in an L6-only header can break another lane's
  call site under `/WX` at merge). A file whose only fix sits on a line that also carries a naming
  finding waits with the naming (`image_flasher_settings_dialog.cpp`).
- **`portability-avoid-pragma-once` is off** (coordinator decision, 2026-11-17; the reason is in
  `.clang-tidy`). Its 371 rows left the baseline in a full re-baseline that proved nothing else
  moved (efbde365: 20,619 to 20,248, no finding of another check added or lost).
- **`google-runtime-int`:** the sites that are not a Windows API signature are fixed (Qt's
  `std::chrono` `QThread::sleep` and `QDeadlineTimer` instead of `unsigned long` milliseconds,
  `qint64`/`std::uint64_t` instead of `long long`). A site whose type IS a Windows signature is
  spelled with the Windows typedef where `windows.h` is in scope (`DWORD`, `ULONG`, `LONG`,
  `HRESULT`: the same types, so no signature changes for any caller); only where it is not (a
  deliberately windows.h-free header, and a definition that must match one) does it get an inline
  tool-limit suppression in the cppcheck form the coding standards set,
  `// NOLINTNEXTLINE(google-runtime-int) ; <the fact>`.
- **Wave A** (approved): clang-tidy's own fix-its for syntax-only checks over the L6-only
  translation units: `readability-trailing-comma`, `readability-redundant-lambda-parameter-list`,
  `modernize-return-braced-init-list`, `modernize-use-designated-initializers`,
  `modernize-use-auto`, `readability-redundant-access-specifiers`,
  `readability-math-missing-parentheses`, `modernize-raw-string-literal`,
  `readability-named-parameter`. Header edits approved (none changes a signature).
- **`google-runtime-int`, done on L6-only files (2026-11-19): 90 findings in 33 files**, baseline 18,711 to 18,617
  (with 4 trailing commas on the lines the edit touched): 67 fixed (the Windows typedef where `windows.h` is in
  scope, same-type `qint64`/`std::int64_t`/`std::uint64_t`/`std::uint16_t`, `QThread::sleep(std::chrono::...)` for the
  `msleep` casts, `std::uint32_t`/`quint32` for format casts, redundant casts dropped) and 23 suppressed in the
  windows.h-free headers and `win32_mcp_geometry.cpp`, each with its fact (the form is in docs/CODING_STANDARDS.md;
  every suppressed row left the baseline, so clang-tidy reads the trailing `; reason`). Two sites stay for the naming
  pass (`app_scanner.cpp` `byteLength`, `network_share_browser.cpp` `entriesRead`: their lines carry naming
  findings). The rest of the check's rows are in other lanes' files.
- **Never `readability-redundant-access-specifiers` in a Qt class** (coordinator, 2026-11-18, from Wave A's
  review). clang-tidy reads `private Q_SLOTS:` as `private:`, so in a class with `Q_OBJECT` or `Q_GADGET` the check
  removes the slots section's own specifier (moc then registers none of those functions as slots, and the build
  stays green) or the `private:` that ends the section (the members after it move into it; moc refused one with
  "Not a signal or slot declaration"). Every wave, naming included, leaves this check out of any file with such a
  class; the wave filter drops it there.
- **Wave A, done (2026-11-18): 1,223 findings fixed in 166 L6-only files**, baseline 20,248 to 19,025:
  `readability-trailing-comma` 511, `modernize-use-designated-initializers` 338,
  `readability-redundant-lambda-parameter-list` 196, `modernize-use-auto` 69,
  `modernize-return-braced-init-list` 54, `modernize-raw-string-literal` 20,
  `readability-math-missing-parentheses` 19, `readability-named-parameter` 11, `misc-const-correctness` 5
  (lambdas whose finding the wave's line moves re-identified, made const). Left for hand fixes: 8 files whose
  reflow would re-identify a naming finding, 4 whose functions the reflow pushed past lizard's length limit, and
  every `readability-redundant-access-specifiers` fix (all 17 were in Qt classes). The 57 findings the edits
  themselves made (trailing commas on new multi-line lists, `auto*` for a `HANDLE`, the moved lambdas) were fixed
  before the baseline was lowered. testpc2: build exit 0, every test executable proven newer than the build, T2
  334 of 335 (`test_bandwidth_tester`: its port is in testpc2's reserved range, fixed on L4's branch in 7e25a72f).
- **The ratchet's identity is checkout-neutral (identity version 2, 2026-11-18).** clang names a lambda's type
  and an unnamed struct by where it is ("(lambda at W:\l6\repo\src\...cpp:652:17)"), and the identity hashed
  that message: 49 rows of the test PC's baseline would have read as new and stale in CI's checkout, and Wave A
  moved 7 of them by editing lines above. The message now loses its absolute paths and their line:column before it
  is hashed; the re-baseline from a full run changed exactly the 44 such rows left, nothing else.
- **Wave B, done (2026-11-18): 312 findings fixed in 70 L6-only files**, baseline 19,025 to 18,711:
  `misc-const-correctness` 230, `modernize-use-scoped-lock` 37, `modernize-use-integer-sign-comparison` 24,
  `performance-use-std-move` 10, `performance-unnecessary-value-param` 9, `readability-implicit-bool-conversion` 2;
  two more rows left as side effects, not fixes (a `clang-analyzer-core.NullPointerArithm` path in
  advanced_search_worker.cpp that the analyzer no longer walks past an opaque `std::cmp_greater`, and one
  `modernize-pass-by-value`). The review changed the set: `modernize-use-ranges` is out of the wave (all 24 exported
  fixes left `range, , rest`); of 60 sign-comparison rewrites 2 went back (`BatteryLifeTime ==
  static_cast<DWORD>(-1)` is a sentinel `std::cmp_equal` never matches; `bcrypt_length_ok`'s cast makes a negative
  length fail closed); const-correctness missed the write through `InterlockedExchange(&in_handler, 1)`
  (crash_reporter.cpp kept as it was) and cascaded once (a const pointer parameter in elevated_helper_main.cpp made a
  by-value `std::function` "const-only"; those two parameters stay non-const). In Partition Manager disk code only
  const-correctness and scoped-lock edits were kept (coordinator, 2026-11-18); the rest are listed below.
  testpc2: build exit 0, every test executable proven newer than the build, T2 334 of 335 (`test_bandwidth_tester`,
  as for Wave A). The must-run-elevated suites (`test_elevated_helper_connection`, `test_fat_volumes`,
  `test_raw_partition_write`, the long-script case of `test_process_runner`) were also run on testpc2 and passed,
  but those results are VOID: they ran with `SAK_TEST_ALLOW_REAL_HARDWARE=1` set in the job's own process, and the
  TestLab rule is that the variable is never set on testpc2 in any scope (the PC is not disposable; a test bug can
  reach a physical disk wherever TEMP points). No disk was touched (the physical disks were listed before and after,
  identical), the variable was never set machine- or user-wide, and the job script is deleted. Elevated coverage
  for Wave B's raw-disk edits comes from the integration lane's run in the disposable VM sak-l10-win11 after L6
  merges into the integration branch (coordinator, 2026-11-18).
- **Wave B** (approved, after A): the fix-its that touch meaning: `misc-const-correctness`,
  `performance-unnecessary-value-param`, `modernize-use-integer-sign-comparison`,
  `readability-implicit-bool-conversion`, `cppcoreguidelines-use-default-member-init`,
  `modernize-use-scoped-lock`, `modernize-use-ranges`, `performance-use-std-move`. A fix that
  changes a signature in a header any other lane's file includes (transitively) is dropped.
- **How a wave is applied.** run-clang-tidy exports the fixes (`-export-fixes`, never `-fix`);
  only fixes whose every replacement is in an L6-only file are kept, and of those only fixes whose
  edited lines carry no finding the wave does not also remove (the ratchet's identity includes the
  flagged line's text, so an edit re-identifies every finding on its line and the ratchet would
  read the survivor as new). `clang-apply-replacements`, then clang-format on the files changed.
  Then the review, before any build: every token the edit removed and did not put back is listed
  and read (overlapping fixes from different translation units once deleted the comma in
  `T{}, next`, which would silently join two string literals); clang-format's reflow is checked
  against the inventory (a trailing comma that splits a list onto new lines re-identifies a naming
  finding on the old line, so that file's edits are dropped); the commit hooks run on the changed
  files (a function the reflow pushes past lizard's length limit is left for a hand fix). Then one
  full build, the tests, and a full ratchet run that lowers the baseline; a new finding the edit
  made (clang-format splitting a list so it needs a trailing comma) is fixed, never baselined.
- **Full runs on testpc2 go in chunks.** One full clang-tidy run at `-j 2` took about two hours
  there beside the other lanes (2026-11-16), the most a lane may hold a build slot, so a full run
  is split into round-robin shares of the translation units, each the ratchet's own
  `run_clang_tidy.ps1` call in its own slot (the re-baseline's three chunks took 39, 18 and 15
  minutes; the first held `partition_apfs_writer.cpp`). Each
  chunk's log passes the ratchet's own health check, the chunks must cover the compile database
  exactly, and their findings are merged by location as one run merges them; the ratchet's own
  baseline logic then runs on the result.

### Wave B edits left out of Partition Manager disk code (after v0.9.4)

Coordinator, 2026-11-18: behavior-adjacent edits in certified disk code right before the final
re-certification are not worth their gain, so in the partition, flash, file-system (APFS, HFS+, ext),
raw-device, disk and volume files (and `aligned_buffer.h`, `elevated_helper_main.cpp`) Wave B kept only
const-correctness and scoped-lock edits. These findings stay baselined for a pass after v0.9.4, with
the same review (each sign comparison read for a negative operand that a cast made fail closed):

| File | Dropped (hunks) |
|---|---|
| `include/sak/apfs_compression.h` | implicit-bool 1, sign-comparison 2 |
| `include/sak/apfs_lzbitmap.h` | sign-comparison 4 |
| `include/sak/apfs_lzbitmap_codec.h` | sign-comparison 1 |
| `include/sak/apfs_lzbitmap_encode.h` | implicit-bool 14 |
| `include/sak/partition_hfs_core.h` | implicit-bool 8 |
| `include/sak/partition_hfs_internal.h` | implicit-bool 12, sign-comparison 12, use-std-move 1 |
| `src/actions/check_disk_errors_action.cpp` | use-std-move 3 |
| `src/core/apfs_keybag.cpp` | sign-comparison 1 |
| `src/core/disk_benchmark_worker.cpp` | sign-comparison 1 |
| `src/core/partition_ext_file_system_reader.cpp` | sign-comparison 2 |
| `src/core/partition_file_system_detector.cpp` | sign-comparison 4 |
| `src/core/partition_raw_device_io.cpp` | sign-comparison 2 |
| `src/threading/flash_worker.cpp` | sign-comparison 4 |
| `include/sak/aligned_buffer.h` | implicit-bool 2 |
| `src/elevated/elevated_helper_main.cpp` | use-std-move 3, value-param 8 |

## Where it starts: the clang-tidy measurement (2026-11-16)

testpc2, main f2c45ff9 with the separator-agnostic header filter, LLVM 23.1.3, the root `.clang-tidy`
for every translation unit (core and naming included), 330 translation units, no compiler error:
**20,660 unique findings in 675 files** (15,533 in 297 source files, 5,127 in 378 headers), 108
checks.

- **Naming (`readability-identifier-naming`): 8,469.** Core sources 5,292 (the naming gate last
  recorded 5,291 there, 2026-11-12); headers 3,177 in 116 files; non-core sources 0, as the naming
  gate requires. PANEL-6 is `include/sak/ai_assistant_panel.h`: 116, the review triage's count.
- **The 2026-08-30 figure, 5,624 over 301 translation units, is not this one's predecessor.** It
  ran under core's naming override and saw no header (the filter matched none on Windows). On
  those terms today's source-file count is 15,533 - 5,292 = 10,241; most of the growth is
  checks LLVM 23 added or widened (`readability-trailing-comma` 2,797,
  `readability-redundant-lambda-parameter-list` 806, `misc-const-correctness` 755,
  `portability-avoid-pragma-once` 371).
- **Families:** readability 12,632, cppcoreguidelines 2,921, modernize 2,131, misc 1,181,
  bugprone 635, performance 618, portability 371, google 159, clang-analyzer 8, cert 4.

### Bug-shaped findings first

Phase B opens with the checks whose finding can be a defect, each read and either fixed with a
test that fails without the fix or recorded as a proven tool limit:

| Check | Findings | Note from the phase A read |
|---|---:|---|
| `clang-analyzer-cplusplus.PureVirtualCall` | 1 | `streaming_decompressor.cpp:55`: the base destructor's `close()` can reach the pure `cleanupStream()`. Every subclass destructor calls `close()` first today, so the base call finds the stream closed; the fix makes that structural rather than a convention |
| `clang-analyzer-core.StackAddressEscape` | 1 | `file_explorer_properties_dialog.cpp:129`, a `std::function` temporary |
| `clang-analyzer-cplusplus.NewDeleteLeaks` | 2 | `main_window.cpp:1854`, `per_user_customization_dialog.cpp:569` (Qt parent ownership the analyzer may not see) |
| `clang-analyzer-core.NullPointerArithm` | 1 | `advanced_search_worker.cpp:1471` |
| `bugprone-unchecked-optional-access` | 33 | 13 files; `quick_action_controller.cpp` 8, `backup_file_codec.cpp` 6 |
| `bugprone-exception-escape` | 10 | three `main`s, two destructors, five functions that should not throw |
| `bugprone-signed-bitwise` | 328 | 98 in `partition_apfs_writer.cpp`, then the LZBITMAP codec, the keybag and the search worker |
| `bugprone-implicit-widening-of-multiplication-result` | 101 | products widened to `qsizetype`, `qint64` or `uint64_t` after the multiply |
| `bugprone-throwing-static-initialization` | 125 | static-duration constants; 39 in `style_constants.h` |
| the rest of `bugprone-*`, `cert-*`, `clang-analyzer-*` | 45 | |

### Then the mechanical checks, file by file

Checks with a reliable fix-it (`readability-trailing-comma`, `readability-redundant-lambda-parameter-list`,
`modernize-use-designated-initializers`, `modernize-return-braced-init-list`, `modernize-use-auto`,
`readability-redundant-access-specifiers` and the like) go file by file in the owner order below,
each file one commit with its baseline lowered; on L6-only files they go as waves A and B (above).
`modernize-use-nodiscard` waits for the lanes' merge, and `portability-avoid-pragma-once` is off. `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` (2,293) and
`misc-const-correctness` (755) are hand work: the first replaces `operator[]` with checked access
or proves the bound, the second is the cascade AGENTS.md warns about (re-run the analyzer after
each change).

### Naming last within each file

Naming changes ripple into every caller, test and mutation-catalog anchor that spells the name, so a
file's naming goes in its own commit after its other findings, with the callers it reaches. The
ratchet holds naming like every other check (the naming gate and its core clean-file manifest
were retired on 2026-11-17, approved); `src/core/.clang-tidy`'s naming override goes when core's
naming reaches zero.

## The clang-tidy groups

Findings: 20660 in 675 files, over 330 translation units.

### By check (all 108)

| Check | Findings | Files |
|---|---:|---:|
| `readability-identifier-naming` | 8469 | 199 |
| `readability-trailing-comma` | 2797 | 274 |
| `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` | 2293 | 144 |
| `modernize-use-designated-initializers` | 1327 | 50 |
| `readability-redundant-lambda-parameter-list` | 806 | 106 |
| `misc-const-correctness` | 755 | 138 |
| `portability-avoid-pragma-once` | 371 | 371 |
| `bugprone-signed-bitwise` | 328 | 63 |
| `misc-use-anonymous-namespace` | 318 | 31 |
| `cppcoreguidelines-avoid-c-arrays` | 236 | 91 |
| `performance-enum-size` | 222 | 134 |
| `modernize-return-braced-init-list` | 165 | 63 |
| `modernize-use-auto` | 164 | 39 |
| `modernize-use-nodiscard` | 161 | 39 |
| `performance-no-automatic-move` | 147 | 69 |
| `google-runtime-int` | 128 | 51 |
| `bugprone-throwing-static-initialization` | 125 | 26 |
| `modernize-use-integer-sign-comparison` | 124 | 41 |
| `performance-unnecessary-value-param` | 110 | 29 |
| `bugprone-implicit-widening-of-multiplication-result` | 101 | 48 |
| `cppcoreguidelines-avoid-const-or-ref-data-members` | 82 | 22 |
| `readability-use-anyofallof` | 68 | 31 |
| `readability-avoid-nested-conditional-operator` | 64 | 25 |
| `readability-redundant-member-init` | 64 | 12 |
| `readability-implicit-bool-conversion` | 62 | 13 |
| `performance-use-std-move` | 61 | 30 |
| `modernize-use-scoped-lock` | 60 | 13 |
| `readability-redundant-access-specifiers` | 59 | 41 |
| `misc-use-internal-linkage` | 53 | 19 |
| `modernize-use-ranges` | 51 | 15 |
| `cppcoreguidelines-use-default-member-init` | 50 | 9 |
| `modernize-raw-string-literal` | 47 | 16 |
| `readability-math-missing-parentheses` | 47 | 12 |
| `readability-static-accessed-through-instance` | 46 | 18 |
| `readability-named-parameter` | 45 | 18 |
| `cppcoreguidelines-pro-type-const-cast` | 39 | 15 |
| `cppcoreguidelines-special-member-functions` | 37 | 35 |
| `performance-implicit-conversion-in-loop` | 36 | 18 |
| `cppcoreguidelines-use-enum-class` | 35 | 20 |
| `bugprone-unchecked-optional-access` | 33 | 13 |
| `cppcoreguidelines-pro-type-static-cast-downcast` | 30 | 11 |
| `misc-misplaced-const` | 30 | 19 |
| `google-default-arguments` | 26 | 6 |
| `cppcoreguidelines-prefer-member-initializer` | 23 | 13 |
| `cppcoreguidelines-narrowing-conversions` | 22 | 9 |
| `cppcoreguidelines-pro-type-vararg` | 22 | 7 |
| `performance-no-int-to-ptr` | 20 | 11 |
| `cppcoreguidelines-avoid-do-while` | 18 | 16 |
| `misc-override-with-different-visibility` | 18 | 16 |
| `performance-unnecessary-copy-initialization` | 17 | 13 |
| `modernize-pass-by-value` | 16 | 15 |
| `readability-simplify-boolean-expr` | 14 | 12 |
| `readability-redundant-nested-if` | 12 | 8 |
| `bugprone-random-generator-seed` | 11 | 4 |
| `cppcoreguidelines-pro-type-member-init` | 11 | 9 |
| `readability-make-member-function-const` | 11 | 6 |
| `bugprone-branch-clone` | 10 | 10 |
| `bugprone-exception-escape` | 10 | 8 |
| `readability-static-definition-in-anonymous-namespace` | 10 | 5 |
| `cppcoreguidelines-init-variables` | 9 | 6 |
| `readability-isolate-declaration` | 9 | 6 |
| `readability-qualified-auto` | 9 | 8 |
| `modernize-loop-convert` | 8 | 8 |
| `bugprone-invalid-enum-default-initialization` | 7 | 4 |
| `readability-container-contains` | 7 | 1 |
| `readability-inconsistent-declaration-parameter-name` | 7 | 2 |
| `readability-redundant-casting` | 7 | 5 |
| `readability-ambiguous-smartptr-reset-call` | 6 | 2 |
| `google-readability-braces-around-statements` | 5 | 1 |
| `cppcoreguidelines-no-malloc` | 4 | 1 |
| `cppcoreguidelines-rvalue-reference-param-not-moved` | 4 | 1 |
| `misc-unused-using-decls` | 4 | 3 |
| `readability-braces-around-statements` | 4 | 1 |
| `readability-suspicious-call-argument` | 4 | 3 |
| `bugprone-multi-level-implicit-pointer-conversion` | 3 | 2 |
| `bugprone-integer-division` | 2 | 1 |
| `bugprone-unused-return-value` | 2 | 2 |
| `cert-dcl59-cpp` | 2 | 2 |
| `cert-err33-c` | 2 | 2 |
| `clang-analyzer-cplusplus.NewDeleteLeaks` | 2 | 2 |
| `cppcoreguidelines-explicit-virtual-functions` | 2 | 2 |
| `cppcoreguidelines-missing-std-forward` | 2 | 2 |
| `modernize-use-equals-default` | 2 | 2 |
| `modernize-use-equals-delete` | 2 | 1 |
| `modernize-use-transparent-functors` | 2 | 2 |
| `performance-for-range-copy` | 2 | 2 |
| `performance-move-const-arg` | 2 | 2 |
| `readability-redundant-parentheses` | 2 | 2 |
| `bugprone-inc-dec-in-conditions` | 1 | 1 |
| `bugprone-parent-virtual-call` | 1 | 1 |
| `bugprone-return-const-ref-from-parameter` | 1 | 1 |
| `clang-analyzer-core.NullPointerArithm` | 1 | 1 |
| `clang-analyzer-core.StackAddressEscape` | 1 | 1 |
| `clang-analyzer-cplusplus.PureVirtualCall` | 1 | 1 |
| `clang-analyzer-deadcode.DeadStores` | 1 | 1 |
| `clang-analyzer-optin.performance.Padding` | 1 | 1 |
| `clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling` | 1 | 1 |
| `cppcoreguidelines-misleading-capture-default-by-value` | 1 | 1 |
| `cppcoreguidelines-virtual-class-destructor` | 1 | 1 |
| `misc-header-include-cycle` | 1 | 1 |
| `misc-multiple-inheritance` | 1 | 1 |
| `misc-redundant-expression` | 1 | 1 |
| `modernize-min-max-use-initializer-list` | 1 | 1 |
| `modernize-use-std-print` | 1 | 1 |
| `performance-trivially-destructible` | 1 | 1 |
| `readability-function-size` | 1 | 1 |
| `readability-non-const-parameter` | 1 | 1 |
| `readability-use-concise-preprocessor-directives` | 1 | 1 |

The owner map was read from each lane worktree's diff against f2c45ff9 (committed and uncommitted
files under src/ and include/) on 2026-11-16; L5, L8 and L9 had changed no product file. Lanes
keep adding files until they merge, so phase B regenerates it first:
`python scripts/clang_tidy_burndown.py --inventory <inventory.json> --lanes <lanes.json>`, with the
inventory from the nightly's `clang-tidy-inventory` artifact or a full run's `--inventory`.

### By owner lane (each lane's branch as of 2026-11-16 21:00)

A file a lane is editing for this release waits for that lane's merge; the rest belong to L6 quality (no other lane edits it) and can be burned down at once.

| Owner | Files | Findings | Largest checks |
|---|---:|---:|---|
| L6 quality (no other lane edits it) | 579 | 12007 | `readability-identifier-naming` 4420, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 1639, `readability-trailing-comma` 1373 |
| L7 Apple | 5 | 4105 | `readability-identifier-naming` 2887, `readability-trailing-comma` 372, `modernize-use-designated-initializers` 256 |
| L1 polish (lane2 + l1-sanitize) | 18 | 1119 | `readability-trailing-comma` 252, `readability-identifier-naming` 245, `readability-redundant-lambda-parameter-list` 157 |
| L2 threads | 26 | 1063 | `readability-identifier-naming` 611, `readability-redundant-lambda-parameter-list` 92, `readability-trailing-comma` 70 |
| L10 Advanced Uninstall | 11 | 970 | `readability-trailing-comma` 355, `readability-identifier-naming` 273, `modernize-use-designated-initializers` 194 |
| L3 browser | 24 | 661 | `readability-trailing-comma` 311, `modernize-use-designated-initializers` 135, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 43 |
| L2 threads + L4 AI providers | 1 | 596 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 397, `readability-redundant-lambda-parameter-list` 58, `readability-trailing-comma` 41 |
| L4 AI providers | 11 | 139 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 57, `readability-trailing-comma` 23, `misc-const-correctness` 9 |

### By file (the 60 largest; the inventory lists every one)

| File | Findings | Largest checks | Owner |
|---|---:|---|---|
| `src/core/partition_apfs_writer.cpp` | 3776 | `readability-identifier-naming` 2678, `readability-trailing-comma` 307, `modernize-use-designated-initializers` 256 | L7 Apple |
| `include/sak/partition_hfs_internal.h` | 1141 | `readability-identifier-naming` 819, `modernize-use-designated-initializers` 77, `readability-trailing-comma` 71 | L6 quality (no other lane edits it) |
| `src/core/app_readonly_actions.cpp` | 628 | `readability-trailing-comma` 370, `modernize-use-designated-initializers` 185, `readability-redundant-lambda-parameter-list` 25 | L6 quality (no other lane edits it) |
| `src/gui/ai_assistant_panel.cpp` | 596 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 397, `readability-redundant-lambda-parameter-list` 58, `readability-trailing-comma` 41 | L2 threads + L4 AI providers |
| `src/core/app_mutating_actions.cpp` | 572 | `readability-trailing-comma` 334, `modernize-use-designated-initializers` 193, `readability-redundant-lambda-parameter-list` 18 | L10 Advanced Uninstall |
| `src/gui/partition_manager_panel.cpp` | 464 | `readability-trailing-comma` 142, `readability-redundant-lambda-parameter-list` 122, `misc-const-correctness` 42 | L1 polish (lane2 + l1-sanitize) |
| `src/win32mcp/browser_contract.cpp` | 384 | `readability-trailing-comma` 229, `modernize-use-designated-initializers` 132, `modernize-return-braced-init-list` 14 | L3 browser |
| `src/core/partition_script_builder.cpp` | 254 | `readability-identifier-naming` 130, `misc-use-anonymous-namespace` 50, `readability-trailing-comma` 40 | L1 polish (lane2 + l1-sanitize) |
| `src/core/partition_apfs_file_system_reader.cpp` | 240 | `readability-identifier-naming` 207, `readability-trailing-comma` 11, `misc-const-correctness` 5 | L7 Apple |
| `src/core/pst_parser.cpp` | 236 | `readability-trailing-comma` 55, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 42, `misc-use-anonymous-namespace` 39 | L6 quality (no other lane edits it) |
| `src/core/partition_file_system_detector.cpp` | 235 | `readability-identifier-naming` 200, `readability-trailing-comma` 15, `modernize-use-auto` 6 | L6 quality (no other lane edits it) |
| `include/sak/error_codes.h` | 212 | `readability-identifier-naming` 103, `modernize-use-designated-initializers` 101, `readability-trailing-comma` 3 | L6 quality (no other lane edits it) |
| `src/gui/network_diagnostic_panel.cpp` | 188 | `readability-redundant-lambda-parameter-list` 61, `misc-const-correctness` 42, `readability-trailing-comma` 20 | L6 quality (no other lane edits it) |
| `src/gui/file_management_explorer_panel.cpp` | 181 | `readability-redundant-lambda-parameter-list` 85, `readability-trailing-comma` 36, `misc-const-correctness` 16 | L6 quality (no other lane edits it) |
| `src/core/advanced_search_worker.cpp` | 176 | `readability-identifier-naming` 70, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 40, `bugprone-signed-bitwise` 15 | L6 quality (no other lane edits it) |
| `src/core/user_profile_types.cpp` | 172 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 141, `readability-identifier-naming` 16, `readability-trailing-comma` 5 | L6 quality (no other lane edits it) |
| `include/sak/network_diagnostic_types.h` | 150 | `readability-identifier-naming` 129, `performance-enum-size` 10, `readability-trailing-comma` 10 | L6 quality (no other lane edits it) |
| `src/core/network_diagnostic_report_generator.cpp` | 142 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 71, `readability-identifier-naming` 26, `modernize-use-designated-initializers` 20 | L6 quality (no other lane edits it) |
| `src/core/network_diagnostic_controller.cpp` | 138 | `readability-identifier-naming` 64, `readability-redundant-lambda-parameter-list` 32, `performance-unnecessary-value-param` 16 | L2 threads |
| `src/core/flash_coordinator.cpp` | 136 | `readability-identifier-naming` 110, `readability-redundant-lambda-parameter-list` 5, `modernize-return-braced-init-list` 4 | L6 quality (no other lane edits it) |
| `src/core/windows_usb_creator_extract.cpp` | 132 | `readability-identifier-naming` 108, `readability-redundant-lambda-parameter-list` 9, `readability-trailing-comma` 6 | L6 quality (no other lane edits it) |
| `include/sak/ai_assistant_panel.h` | 127 | `readability-identifier-naming` 116, `performance-enum-size` 4, `readability-redundant-lambda-parameter-list` 2 | L2 threads |
| `include/sak/user_profile_backup_wizard.h` | 127 | `readability-identifier-naming` 98, `modernize-use-nodiscard` 15, `readability-redundant-access-specifiers` 9 | L2 threads |
| `include/sak/partition_hfs_core.h` | 125 | `readability-identifier-naming` 83, `readability-math-missing-parentheses` 11, `readability-implicit-bool-conversion` 11 | L6 quality (no other lane edits it) |
| `src/core/uup_iso_builder.cpp` | 124 | `readability-identifier-naming` 97, `misc-use-anonymous-namespace` 5, `readability-trailing-comma` 5 | L6 quality (no other lane edits it) |
| `src/core/user_profile_restore_worker.cpp` | 118 | `readability-identifier-naming` 100, `readability-trailing-comma` 6, `misc-const-correctness` 4 | L6 quality (no other lane edits it) |
| `include/sak/network_diagnostic_panel.h` | 116 | `readability-identifier-naming` 114, `portability-avoid-pragma-once` 1, `readability-redundant-access-specifiers` 1 | L6 quality (no other lane edits it) |
| `src/ai/openai_responses_client.cpp` | 112 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 88, `readability-trailing-comma` 12, `performance-no-automatic-move` 4 | L6 quality (no other lane edits it) |
| `include/sak/style_constants.h` | 111 | `modernize-use-designated-initializers` 47, `bugprone-throwing-static-initialization` 39, `readability-identifier-naming` 13 | L6 quality (no other lane edits it) |
| `src/core/partition_ext_file_system_reader.cpp` | 111 | `readability-identifier-naming` 93, `readability-trailing-comma` 3, `modernize-use-integer-sign-comparison` 2 | L6 quality (no other lane edits it) |
| `src/core/offline_deployment_worker.cpp` | 110 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 52, `readability-redundant-lambda-parameter-list` 27, `misc-use-anonymous-namespace` 7 | L6 quality (no other lane edits it) |
| `include/sak/user_profile_restore_wizard.h` | 102 | `readability-identifier-naming` 67, `modernize-use-nodiscard` 19, `readability-redundant-access-specifiers` 9 | L6 quality (no other lane edits it) |
| `include/sak/windows_usb_creator.h` | 101 | `readability-identifier-naming` 93, `performance-enum-size` 2, `readability-trailing-comma` 2 | L6 quality (no other lane edits it) |
| `src/core/partition_operation_requests.cpp` | 94 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 85, `readability-trailing-comma` 7, `bugprone-throwing-static-initialization` 1 | L6 quality (no other lane edits it) |
| `include/sak/flash_coordinator.h` | 93 | `readability-identifier-naming` 80, `cppcoreguidelines-use-default-member-init` 4, `modernize-use-nodiscard` 3 | L6 quality (no other lane edits it) |
| `src/core/package_matcher.cpp` | 93 | `modernize-use-designated-initializers` 88, `readability-trailing-comma` 2, `cppcoreguidelines-avoid-c-arrays` 1 | L6 quality (no other lane edits it) |
| `src/core/drive_unmounter.cpp` | 92 | `readability-identifier-naming` 74, `readability-redundant-lambda-parameter-list` 6, `cppcoreguidelines-avoid-c-arrays` 4 | L6 quality (no other lane edits it) |
| `src/core/diagnostic_report_generator.cpp` | 91 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 88, `readability-avoid-nested-conditional-operator` 3 | L6 quality (no other lane edits it) |
| `src/core/uup_dump_api.cpp` | 91 | `readability-identifier-naming` 47, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 32, `readability-trailing-comma` 5 | L6 quality (no other lane edits it) |
| `src/core/drive_scanner.cpp` | 89 | `readability-identifier-naming` 63, `cppcoreguidelines-avoid-c-arrays` 6, `modernize-raw-string-literal` 3 | L2 threads |
| `src/core/partition_safety_validator.cpp` | 88 | `readability-identifier-naming` 62, `misc-use-anonymous-namespace` 8, `readability-trailing-comma` 6 | L1 polish (lane2 + l1-sanitize) |
| `src/core/leftover_scanner.cpp` | 87 | `readability-identifier-naming` 54, `modernize-raw-string-literal` 9, `bugprone-throwing-static-initialization` 4 | L10 Advanced Uninstall |
| `src/elevated/elevated_helper_main.cpp` | 87 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 38, `readability-trailing-comma` 16, `performance-unnecessary-value-param` 11 | L6 quality (no other lane edits it) |
| `include/sak/network_diagnostic_controller.h` | 83 | `readability-identifier-naming` 80, `portability-avoid-pragma-once` 1, `performance-enum-size` 1 | L2 threads |
| `src/core/windows_usb_creator.cpp` | 82 | `readability-identifier-naming` 57, `readability-redundant-lambda-parameter-list` 13, `modernize-return-braced-init-list` 4 | L6 quality (no other lane edits it) |
| `src/tools/sak_apfs_writer_cli.cpp` | 82 | `readability-trailing-comma` 54, `modernize-return-braced-init-list` 9, `misc-use-anonymous-namespace` 7 | L7 Apple |
| `include/sak/user_profile_restore_worker.h` | 81 | `readability-identifier-naming` 75, `performance-enum-size` 2, `readability-trailing-comma` 2 | L6 quality (no other lane edits it) |
| `src/core/connectivity_tester.cpp` | 81 | `readability-identifier-naming` 61, `cppcoreguidelines-avoid-c-arrays` 7, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 6 | L6 quality (no other lane edits it) |
| `src/core/storage_inventory_worker.cpp` | 79 | `readability-identifier-naming` 26, `readability-trailing-comma` 10, `misc-const-correctness` 9 | L1 polish (lane2 + l1-sanitize) |
| `src/core/file_management_file_system.cpp` | 77 | `readability-identifier-naming` 39, `readability-trailing-comma` 13, `cppcoreguidelines-avoid-const-or-ref-data-members` 6 | L6 quality (no other lane edits it) |
| `src/core/app_data_sources.cpp` | 75 | `modernize-use-designated-initializers` 62, `readability-trailing-comma` 4, `readability-redundant-member-init` 3 | L6 quality (no other lane edits it) |
| `src/gui/email_calendar_dialog.cpp` | 74 | `modernize-return-braced-init-list` 17, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 13, `misc-const-correctness` 13 | L6 quality (no other lane edits it) |
| `src/ai/ai_orchestrator.cpp` | 72 | `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 54, `performance-no-automatic-move` 6, `readability-redundant-lambda-parameter-list` 6 | L6 quality (no other lane edits it) |
| `src/core/partition_raw_device_io.cpp` | 72 | `readability-identifier-naming` 56, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 4, `modernize-use-nodiscard` 3 | L6 quality (no other lane edits it) |
| `src/core/vulnerability_scanner.cpp` | 71 | `misc-use-anonymous-namespace` 36, `readability-trailing-comma` 12, `cppcoreguidelines-avoid-const-or-ref-data-members` 5 | L6 quality (no other lane edits it) |
| `include/sak/apfs_lzbitmap_encode.h` | 70 | `bugprone-signed-bitwise` 19, `readability-implicit-bool-conversion` 17, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 16 | L6 quality (no other lane edits it) |
| `src/gui/main_window.cpp` | 69 | `readability-trailing-comma` 20, `readability-redundant-lambda-parameter-list` 17, `cppcoreguidelines-avoid-c-arrays` 12 | L1 polish (lane2 + l1-sanitize) |
| `include/sak/image_flasher_panel.h` | 68 | `readability-identifier-naming` 56, `modernize-use-nodiscard` 5, `cppcoreguidelines-use-default-member-init` 3 | L6 quality (no other lane edits it) |
| `src/gui/user_profile_restore_wizard_pages.cpp` | 68 | `misc-const-correctness` 25, `bugprone-signed-bitwise` 13, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` 10 | L6 quality (no other lane edits it) |
| `src/core/linux_iso_downloader.cpp` | 67 | `readability-identifier-naming` 46, `misc-const-correctness` 5, `readability-redundant-lambda-parameter-list` 5 | L2 threads |

## Coverage (G14)

The ledger holds every subsystem at its measured rate (`scripts/coverage_baseline.json`;
docs/COVERAGE_BASELINE.md has the measurement). Phase B raises it in three steps, each followed
by a coverage run on a test PC and `python scripts/coverage_ledger.py update`, which only raises:

1. **Bring the excluded tests back.** Each entry leaves `scripts/coverage_subsystems.json` when
   its test is fixed, which only adds measurement. The test-source defects are what clang-cl
   reports and MSVC accepts; the coverage tree keeps `-Werror`, so each is fixed in the test:

| Test target | clang-cl refuses | Owner lane |
|---|---|---|
| `test_partition_manager_core` | missing designated-field initializers (lock_error, helper_operation) | L6 quality (no other lane edits it) |
| `test_partition_os_migration` | an unused lambda capture ('source') | L6 quality (no other lane edits it) |
| `test_partition_operation_requests` | missing designated-field initializers (file_system) | L6 quality (no other lane edits it) |
| `test_stress_test_worker` | a constant used in a lambda without a capture (kStopAfterMs) | L6 quality (no other lane edits it) |
| `test_theme_widget_states` | an unused function (sheetBlock) | L6 quality (no other lane edits it) |
| `test_hardware_guard` | a range loop that copies (const QByteArray route) | L6 quality (no other lane edits it) |
| `test_ai_assistant_panel_tool_dispatch` | missing designated-field initializers (type) | L6 quality (no other lane edits it) |
| `test_ai_mcp_stdio_session` | a constant used in a lambda without a capture (kCancelAfterMs) | L6 quality (no other lane edits it) |
| `test_ai_mcp_session_pool` | missing designated-field initializers (should_cancel) | L6 quality (no other lane edits it) |
| `test_user_profile_app_restore_flow` | a range loop that copies (const QString mark) | L6 quality (no other lane edits it) |
| `test_no_follow_fs` | missing designated-field initializers (basic_attributes) | L6 quality (no other lane edits it) |
| `test_check_disk_errors_action` | missing designated-field initializers (file_system) | L6 quality (no other lane edits it) |
| `test_uup_dump_api` | missing designated-field initializers (raw_headers) | L6 quality (no other lane edits it) |
| `test_pst_store_structure` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |
| `test_mbox_python_reader` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |
| `test_ost_conversion_scope` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |
| `test_email_tools_mailbox_views` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |
| `test_harbor_lane_sample` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |
| `test_email_search_worker` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |
| `test_email_export_worker` | missing designated-field initializers (value) | L6 quality (no other lane edits it) |

   Tests that build but cannot run under coverage on a loaded test PC (the staged-folder ones
   need the Release layout's staged program folder, the time-bound ones a looser deadline
   under instrumentation):

| Test | Why it is outside the run | Owner lane |
|---|---|---|
| `test_program_integrity` | pins and opens the Qt and program files of the staged Release folder | L6 quality (no other lane edits it) |
| `test_script_types` | loads sak_script_types.dll from beside the program | L6 quality (no other lane edits it) |
| `test_elevation_hardening` | the helper's folder check reads a staged program folder (error 1 where 415 is expected) | L6 quality (no other lane edits it) |
| `test_partition_manager_panel` | the non-native filesystem actions read the bundled tool manifest beside the program | L6 quality (no other lane edits it) |
| `test_app_installation_panel` | Chocolatey is not staged beside the program | L6 quality (no other lane edits it) |
| `test_bandwidth_tester` | runs the staged iperf3 and its firewall rule | L6 quality (no other lane edits it) |
| `test_partition_manager_controller` | the staged HFS+ check script reads the bundled tool manifest beside the program (hfsReadOnlyCheckRunsTheStagedScript, two runs) | L6 quality (no other lane edits it) |
| `test_process_runner` | time-bound: its cancellation and relaunched-child cases missed their waits instrumented on a loaded PC (Release passes) | L6 quality (no other lane edits it) |
| `test_user_profile_round_trip` | time-bound: an encrypted restore missed the test's own deadline in two instrumented runs on a loaded PC (Release passes) | L6 quality (no other lane edits it) |
| `test_quick_action_controller` | time-bound: asserts a one-second fake run prints (1s); instrumented under load it printed (2s) | L6 quality (no other lane edits it) |

2. **Subsystems under their own floor** (the floor a new file must meet) get tests first, worst
   gap first:

| Subsystem | Line % now / floor | Branch % now / floor |
|---|---:|---:|
| partition-safety | 17.17 / 70 | 12.93 / 55 |
| apple-filesystems | 18.35 / 70 | 13.41 / 55 |
| downloads-and-media | 45.24 / 65 | 38.50 / 50 |
| elevation-and-process-containment | 52.32 / 60 | 42.91 / 45 |
| cleanup-and-uninstall | 57.41 / 65 | 52.19 / 50 |
| core-other | 53.69 / 60 | 47.21 / 45 |
| email | 66.94 / 70 | 57.86 / 55 |
| gui | 41.45 / 40 | 23.23 / 25 |

3. **Code no test links** (`src/tools/`, `src/main.cpp`) is not in the denominator at all; a
   test that links it adds the subsystem, which must then meet its floor as a whole.

   The staged-folder exclusions above had one cause: these tests ran only from the program folder
   the Release layout stages (the tools bundle, `sak_script_types.dll`, Chocolatey, iperf3 beside
   the executable). Since b85ecc78 (coordinator-approved, 2026-11-17) RelWithDebInfo tests sit
   beside their program as Release and Debug tests do, and the coverage runner finds them there.
   That made partition-safety's sweep run (below); the staged-folder tests rejoin the coverage
   run at its next measurement, which re-records the baseline.

4. **Network back to testpc2's rate (after 0.10.0).** The ledger holds network at the hosted
   runner's 69.17% / 59.03%: in the hosted runner's coverage run the WlanOpenHandle error branch
   (src/core/wifi_analyzer.cpp:580, src/core/wifi_profile_scanner.cpp:243) was taken at every
   evaluation, and in testpc2's at none (MISSED-BRANCH-REPORT.txt 3db3ca82 / e8f1e572), so the
   Wi-Fi code's live paths did not run there (docs/COVERAGE_BASELINE.md, "Network held at the
   hosted runner's measurement"). The Wi-Fi tests get a fake WLAN API under
   `src/core/wifi_analyzer.cpp` and `src/core/wifi_profile_scanner.cpp`, so they cover the same
   paths independent of real Wi-Fi; then a runner's passing run and `update` raise network back.
   Until then, an `update` from a testpc2 run would raise network to a rate the runner cannot
   reach, so it is checked against a runner's summary first.

## Surviving mutants (G18)

Each survivor is a test gap: a deliberate break no test notices. Phase B writes the test that
kills it (seen red against the mutant with `run_mutation_test.py` or a sweep `--resume` after
forgetting that verdict, then green), and re-records the subsystem with
`python scripts/mutation_sweep.py run --subsystem <name> --resume --update-baseline`, which refuses
a new survivor or a lower score. A survivor that is a provably equivalent program is recorded as
such with its proof, never deleted. All of these files are owned by L6 (no other lane edits them).

| Subsystem | Score | Survivors | Where |
|---|---:|---:|---|
| credential-store | 72.4% | 8 | `src/ai/ai_credential_store.cpp`: size limits `>` to `>=` (119, 415, 449), the DPAPI output check `\|\|` to `&&` (449), `SecureZeroMemory` (222) and `LocalFree` (451) deleted, `pbData != nullptr` inverted (221), a failed `QFile::remove` reported as success (551) |
| command-guard | 79.7% | 12 | `src/ai/ai_command_guard.cpp` 86 to 156: the quote, escape and clause scanner (backtick and caret escapes outside single quotes, the doubled quote at the last character, `current->append` deleted, the `&` call-operator clause, CR as a line break) |
| redaction | 82.4% | 6 | `src/ai/ai_secret_redaction.cpp`: the Slack, Stripe, GitHub fine-grained and Google key patterns (42 to 60, each `result.replace` can be deleted), the quoted-value bound (161) and the start-of-text bound (252) |
| cleanup-guard | 91.7% | 3 | `include/sak/leftover_cleanup_guard.h`: the path-length limit (593) and the scheduled-task-name limit (461) `>` to `>=`, the either-name wildcard check `\|\|` to `&&` (298) |
| partition-safety | 96.3% | 1 | `src/core/partition_safety_validator.cpp`: `ror-056b3a45a43f`, Move's disk bound `start > disk.size_bytes` to `>=` (1631), an equivalent program (see below) |

partition-safety's one survivor changes nothing a caller can see. In `movePartitionExceedsDisk`
the original and the mutant differ only when `start == disk.size_bytes`; there the original falls
through to `size > disk.size_bytes - start`, that is `size > 0`, which is true because `size == 0`
already returned true. Both return true for every input, so no test can kill it; it stays in the
baseline as a proven equivalent, not as a gap.

Not yet in the sweep: `include/sak/leftover_cleanup_item_guard.h` (`cleanupItemRefusal`) has no
direct test; phase B writes one, then adds the header to cleanup-guard (or its own subsystem with
that test as its target). The samples (40 of 69, 40 of 98, 30 of 119, and partition-safety's 30 of
750) can grow once the survivors
are killed; a larger sample is a new fingerprint and a new baseline entry.
