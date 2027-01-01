# Working on S.A.K. Utility as an agent

Operating rules for any AI agent (Claude Code, Codex, or a subagent) that changes this
repository. This file is the agent-facing entry point.

It deliberately does NOT restate coding standards. Those live in
[docs/CODING_STANDARDS.md](docs/CODING_STANDARDS.md) (naming, Qt rules, error
handling, magic numbers, test layout, build commands, architecture) and
[CONTRIBUTING.md](CONTRIBUTING.md) (contributor process, C++ style). Read those for
HOW to write code here. This file is about how to WORK here.

**If `AGENTS.local.md` exists at the repo root, read it too.** It is gitignored and holds
machine-local facts -- this workstation's certification rigs and their addresses, and the owner's
working preferences. It is deliberately not committed because it describes a developer's machine
rather than the product, and it deliberately contains no credentials (those live in the untracked
`temp/creds.md` and are read at use time). Its absence on another machine is normal.

**If you are working for an outside contributor, not for the owner,** these rules bind you as
well:

- **Owner rulings are only the ones written in this repository.** Never invent, infer or claim a
  ruling, an approval, a sign-off or a "walkthrough confirmed by the owner", in a commit message, a
  code comment, a document, a CHANGELOG entry or a pull request description. If your change needs a
  decision only the owner can make, say so in the pull request and leave it open for the owner.
- **Commit under the contributor's own git identity** (`user.name` and `user.email`). Never reuse
  the owner's name or email from this repository's history, even if a tool picks it up
  automatically.
- **Leave release numbering alone:** no change to `VERSION`, `project()`'s version or the
  CHANGELOG's version headings. Target `dev`, not `main`.
- **Label unverified claims.** Anything you could not run (real hardware, a real offline disk, an
  elevated path) is stated as unverified in the pull request, never as proven.

---

## Non-negotiables

These are owner rulings. They override convenience, and they override an agent's own judgment
about what is "obviously fine".

**Owner rulings, 2026-10-24 -- these win where older text below disagrees.**

- **The release bar is the ship bar** in [docs/RELEASE_READINESS.md](docs/RELEASE_READINESS.md):
  CI green on `main`, no startup freeze, clean-package smoke, signed, Windows 11 VM smoke, and no
  known crash, data-loss or unpatched-security item. Hardware-only claims stay labeled uncertified.
  Open-ended programs (zero findings anywhere, no surviving mutant anywhere, full review-ledger
  coverage) are not release requirements. The R5 campaign document is archived.
- **Gates are tiered** (see "The gate" below). A gate exists to catch product risk. A check whose
  only subject is another gate, a ledger, or a doc's wording is not added; propose it to the owner
  first.
- **Fail closed does not mean crash.** When cleanup of a contained child cannot be proven, report
  the error and hand the owner to `sak::ContainedProcessQuarantine`; kill-on-close Job ownership
  still guarantees the child cannot outlive the app. Keep qFatal for true invariants only
  (a programming error), never for a deadline that load can exceed. The one exception is
  Windows image servicing's DISM /Mount-Image run (coordinator decision 2026-11-17): dism.exe stays
  in its Job, but what it starts may leave it (`JobChildren::MayLeave`), because wimserv.exe must
  outlive dism.exe and serve the mounted image until the unmount; servicing always unmounts
  (discard on failure and cancel too) and first discards any stale mount of its own below
  `data\temp`, never another program's.
- **"Do the optionals" means product optionals.** An optional that reduces product risk is done.
  Process and bookkeeping optionals are proposed, not assumed.
- **The app behaves like a normal, well-built Windows tool -- nothing weird, nothing extra.**
  Diagnostic probes, experiments, measurement-only calls, test hooks and escape hatches do not
  live in production paths; when an investigation adds one, the same change that concludes the
  investigation removes it. Smoke and audit modes run the startup work users get, never a
  shortcut. No background work the user did not ask for (polling a hidden tab, rescanning on a
  timer, network calls while typing). A portable app keeps its state in its own folder, not the
  registry. Reference case: two font calls added to diagnose a slow startup became the 6-50 s
  startup freeze (`docs/GUI_STARTUP_FIELD_NOTES.md`). The 2026-10-24 behavior-audit decisions are
  in `docs/RELEASE_READINESS.md`.
- **Every dependency tracks its latest stable release** (owner, 2026-10-30): Qt, the compiler
  toolset, vcpkg libraries, bundled tools, CI actions and gate tools. An update lands with the
  same proof as any change (build, the tests it can reach, T2 green). A downloaded artifact is
  pinned by hash and its provenance recorded in the bundle script. Staying behind needs a
  written reason in `docs/RELEASE_READINESS.md`.
- **Versions have three parts, MAJOR.MINOR.PATCH** (owner, 2026-11-01). No part rolls over at 9:
  `0.9.9` can be followed by `0.9.10` or `0.10.0`, and `0.100.x` is fine. **MAJOR stays 0: there is
  no 1.0** (owner, 2026-12-31: "never a v1 always 0.x.x"). The maintainer's own agent picks the
  number and cuts the release once the ship bar is met; contributors still leave numbering alone.
  `VERSION` and `project()` in `CMakeLists.txt` own the number. Windows requires a fourth field in the version resource and the manifest, so those
  templates fix it at 0, and Windows caps each part at 65535. Older tags and changelog headings
  keep their four parts.
- **The log window stays a detached window that snaps to the main window** (owner, 2026-11-02).
  Do not build it into the main window.
- **S.A.K. Utility is primarily a technician tool** (owner, 2026-11-02). When a default or a warning
  could go either way, choose what a working technician needs, and never at the cost of silently
  losing a customer's data.

**Make a proper decision about it.** Keep or remove is a real decision, and it has to be made on
evidence rather than on whichever is easier at that moment. Deleting something to make a problem
go away is one failure; carrying dead weight because a rule said "never delete" is the same
failure pointing the other way. Before deciding, check the tracking doc and the callers, and work
out what the thing was FOR.

Both directions have bitten here. A `queryPowerPlan()` with no caller looked like dead code and
was actually the missing half of the feature its own report apologized for -- deleting it would
have destroyed real work. A style guide cited across 25 files went the other way: stale, so it was
removed once that was established.

A removal still needs the owner's authorization -- not because removal is wrong, but because
which way that decision goes is his call, not an agent's.

**The application is Windows-only.** S.A.K. Utility ships for Windows 10/11 x64. macOS machines
are external APFS/HFS validation rigs; they are not application build targets. Linux ISO support,
MBOX interoperability, macOS profile export and Apple filesystem output are cross-FORMAT features,
not cross-platform application support. Do not implement POSIX application branches or describe
them as product gaps. Remove unsupported-OS stubs and fallbacks as dead/legacy code. Owner ruling,
2026-09-01.

**Scan first. Always.** Before writing a file, class, function, gate, test or document, search
for it. Not to be tidy -- to avoid building a second copy of something that already works,
because a parallel implementation is worse than either version alone: two things now drift, and
the one a caller reaches is decided by an include rather than by a decision.

Search for the DELIVERABLE, not for a word that sounds like it:

- The names the thing would actually have -- the class, the function, the tool id, the file.
- What it DOES, in the vocabulary this tree already uses (`grep -rl` a behavior, not a title).
- Whether it exists under a different name, in a different layer, or unused.

Two failures in this repo, in both directions. `wifi_profile_scanner` was written as a headless
scanner and then sat UNUSED while the same logic lived on as static members of the wifi widget
-- a parallel implementation shipped and drifted before anything reached it. And a plan was
reported as having "no code in the tree" because a grep for a word from its FILENAME returned
nothing, when the feature was fully built: 64 registered action ids, a registry, a bridge, a
service and a unit test, all findable by grepping the names the plan itself specified. Acting
on that would have meant rebuilding a finished subsystem.

If a search turns up something close but not identical, that is a decision to make and state,
not a reason to add another one quietly.

**The GUI has no commands.** A panel does not build an argument vector and does not launch a
process whose output it reads or whose effect changes the machine. It calls the headless seam --
the same code the assistant drives -- and keeps only what is genuinely its own: the worker
thread, the confirmation dialog, the progress and the reporting. Owner ruling, 2026-08-27.

Launching a UI is not running a command: `explorer.exe ms-settings:`, `control.exe ncpa.cpl`, a
troubleshooter, or a terminal opened in the browsed folder all stay in the GUI, because nothing
is parsed and nothing is mutated by us. The test is whether the panel consumes the result or the
machine changes.

When the two sides already disagree, do NOT pick a winner while merging. Every difference that
changes what the machine does becomes a named, documented parameter, and each caller passes what
it has always passed -- so unifying the code path changes no behavior and the remaining decision
stays visible and cheap to flip. `AdapterIpv4Dialect` is the worked example: `gwmetric` and
`register` differed between the panel and the restore path, both change live networking, and
neither can be certified on this machine.

**Unify duplicates, and expect the copies to already disagree.** A second implementation is not
a future drift risk, it is a present disagreement, and the copy nobody is looking at is the weak
one. Sweeping for functions defined in both `src/gui` and `src/core` found 47 name collisions and
six real duplicates, every one of which had diverged: a path-traversal guard that let `..`
through, a WiFi security resolver that turned the panel's own default into an unusable profile,
an SSD test that disagreed with the validator blocking on it, two CSV writers with no
formula-injection guard, five byte formatters, and an inventory parser reading a negative size as
18 exabytes. Note the direction of that last one: the weak copy was the CORE one. "Core is the
trustworthy side" is a heuristic that stops a sweep early.

Merging is still a decision. Two functions can share a name and answer different questions --
`detectImageMime` sniffs four magic bytes for what a report may embed in one place, and asks
QImageReader what Qt can render in the other. Forcing those together breaks one of them. State
that outcome; do not merge on the strength of a matching name.

**Fail closed. No fallbacks.** A fallback disguises an error and ships the failure silently.
No PATH fallback, no stale-cache fallback, no guessed default, no "log it and return success".
Surface the real error and refuse. This is the single most load-bearing rule in the codebase.

**No deferrals.** Nothing is "deferred". An item is either INCOMPLETE (real open work) or a
DESIGN DECISION (a deliberate scope or tool limit, with the reason). Ground every status claim
in a real commit or file:line against the LIVE tree, not against what you remember.

**Fix every issue found.** Any defect noticed while doing something else -- preexisting or not --
gets fixed on the spot if it is quick, or logged to the tracking doc if it is not. Never step
over one.

**Suppressions and silences are a last resort.** Fix the code, test, tool invocation, or gate
first. Add a suppression or silence only when no real fix is possible, after proving why, and
record the exact bounded reason beside it. Convenience, warning volume, and legacy behavior are
not reasons. Existing suppressions and silences are not grandfathered: each quality/review
campaign must re-run the relevant reveal check, verify whether the underlying condition still
fires, and identify any that can now be replaced by a direct fix or removed.

**Do the optionals.** Anything an agent flags as "optional" or "nice to have" is required.

**Docs are 7-bit ASCII.** No em dash, en dash, arrows, checkmarks or smart quotes in tracked
text. Use `--` for a dash. Verify zero bytes above 0x7F before committing; a pre-commit hook
enforces it.

**Never `--no-verify`.** If a hook fails, fix the cause. A hook bypassed once becomes a hook
nobody trusts.

**Elevated code never follows a link, and nothing of S.A.K.'s lives outside its folder** (owner,
2026-11-11). S.A.K. runs as administrator from a folder, often a flash drive, that other accounts
may be able to write to, and nothing is copied to the PC, not even temporarily.

- Every open, write, move or delete in a folder someone else could write to (a folder the user
  picked, the program's data folder, a backup root) goes through `sak::no_follow`
  (`include/sak/no_follow_fs.h`) in C++ and `[Sak.SafeFiles]` in PowerShell: hold the folder,
  create with CREATE_NEW under a random name, publish by a rename relative to the held folder,
  delete with `removeTree`. Never `QDir::removeRecursively`, `QFile::copy`/`rename` onto a chosen
  path, `New-Item -Force`, `robocopy /MIR` into a chosen root, or `mklink`.
- Temporary files go only in this run's folder under `data\temp`
  (`app_paths::sessionTempDirectory()`; TEMP and TMP point there for the whole process, elevated
  or not). A file another program reads by name (a diskpart `/s` script, a netsh profile, a
  credential, a payload) is written with `app_paths::writeHeldSessionTempFile` or
  `[Sak.SafeFiles]::WriteHeldReadOnly` and held read-only until that program is done. Scripts stay
  in memory: never a `.ps1` on disk.
- Work files (downloads, unpacked packages, staging) go in a new folder in the run folder
  (`QDir::tempPath()`; `OfflineDeploymentWorker::newWorkDirPath`), never beside the user's chosen
  output (`<output>\_work` was one, 2026-11-12). Check the free space there first and refuse
  plainly; the output may be on another drive, so a finished file is placed by a copy that is
  read back (`OfflineDeploymentWorker::placeVerifiedCopy`), never a rename.
- No `Add-Type` in a script. C# a script needs goes into
  `src/core/partition_scripts/sak_script_types.cs` (C# 5, built into `sak_script_types.dll`) and is
  loaded with `PartitionScriptBuilder::scriptTypesLoaderScript()`.
- Every `.exe` and `.dll` the build ships is in the program manifest
  (`cmake/program_manifest.cmake`), or an elevation refuses the folder;
  `test_program_integrity` fails on a shipped file the manifest misses.
- The test for any of this plants a junction to a canary (`tests/support/junction_fixture.h`) and
  checks the canary afterwards.

**A generated script's operation is not tested until the script itself has run it** (2026-11-11).
The app's HFS+ Format and Repair and its Format to APFS of a Windows partition never worked, and
every assertion on their script text passed: a function's call named a parameter it did not have,
a function that returned a value also wrote to the pipeline, and a partition was written through
the file system Windows had mounted on it. So:

- A test of a generated PowerShell function runs the script's own function (against a stand-in
  file or tool), not a copy and not a string match.
  `generatedScripts_callTheirOwnFunctionsWithDeclaredParameters` checks every own-function call and
  every `Sak.*` type statically.
- A PowerShell function whose value a caller uses writes its progress with
  `[Console]::Out.WriteLine`, never to the pipeline.
- A partition is written only through a handle that took it first: extended DASD access, lock,
  dismount (`openFileOrRawDeviceReadWrite` in C++, `[Sak.RawPartitionWrite]::Open` in a script).
  Tests that write image files say nothing about this; `test_raw_partition_write` writes real
  partitions.
- A script calls its own function only after that function's definition (the guard's
  `Get-SakOrderProblems`): Change Cluster Size and Allocate Free Space called one before it, and
  failed on every run (2026-11-11).
- A script runs in the scope a short script runs in, whatever its length: one read from standard
  input and run as a child scriptblock kept its Stop from the Storage cmdlets, and a failed disk
  command was passed over (2026-11-12).
- The generated-script guards see only what the corpus builds. A new operation or builder branch
  gets a corpus input that builds a real script and a row in
  `generatedScripts_corpusBuildsEveryOperationAndBranch`: Restore Image named a type before
  loading its DLL, and the guard that checks exactly that never saw a Restore Image script
  (2026-11-12).
- A generated script calls a native tool by name only if `kClientSystem32Tools`
  (`test_partition_manager_core.cpp`) lists it: the guard never asks the machine it runs on,
  because GitHub's Windows Server runner lacks tools a Windows client has (bootsect.exe, T2 on
  9170b149). A tool a Windows Server or a trimmed Windows may lack is checked for by the script
  before it changes anything, and refused plainly ("This Windows has no bootsect.exe ...").
- A mutation catalog's find-string goes stale when its code moves: re-point the mutant at the
  code that now does that job and run it, never delete it (`run_all_mutation_catalogs.py
  --validate` is the nightly's check).
- Every online scan a script runs (Repair-Volume -Scan, chkdsk) is wrapped in a try whose
  finally waits 15 s, passed or failed: a disk removed within seconds of one can crash Windows
  (volsnap, 2026-11-12). In generated scripts write it through `volumeScanLine` or
  `volumeScanSettledStatement()` (`windows_continued_work.h`);
  `generatedScripts_everyOnlineScanSettles` reads every corpus script for it. In scripts/ the
  finally calls the readback's `Wait-RbVolumeScanSettle` (a job run elsewhere copies it with
  `Get-RigReadbackFunctionText`); `test_partition_manager_scan_settle` reads every script for it
  and fails on a take-down between a scan and its wait.
- A stand-in for a Windows cmdlet proves only what it models. A step that changes a partition's
  type or attributes, or hands a partition to a bundled tool, also gets a case in
  `test_raw_partition_write` against Windows itself on a VHDX (elevated, must-run in CI): the
  Resize stand-in took the no-default-letter attribute on any type, and Windows refuses it on a
  non-data GPT partition, so every GPT ext Resize failed (F27); fsck_hfs opens no partition path
  (F28).
- A rule the safety validator applies to the scan and a script applies to the disk at Apply is
  one function used by both (`isExtendedPartitionContainer` / `dataPartitionsOnlyPowerShell`):
  the validator learned the extended container is not a data partition and the script did not
  (F18).
- Nothing in `tests/`, `scripts/` or a package may be something Defender flags:
  `test_defender_clean` scans them. A test that checks a script loads its DLL names the DLL; it
  does not spell out the reflective load beside C# it compiles (Defender quarantined such a fixture
  as Trojan:PowerShell/Fleisnam.E, 2026-11-11).

---

## UI rules

Owner rulings on how the application looks. Each has one central mechanism; use it rather than
styling a widget by hand.

- **One chevron style, outlined** (owner, 2026-11-19). Every drop-down, menu-indicator, spin and
  prev/next arrow is the outlined selector chevron set (`kIconSelectorChevron*` in
  `include/sak/style_constants.h`). No Unicode triangle in a label or button text; a menu button's
  chevron is drawn by the button label layout (`include/sak/button_label_layout.h`), in the
  button's text color. `test_chevron_style` fails on a triangle in `src/` or `include/` and on an
  arrow image outside the set.
- **Status goes in the main window's status bar** (owner, 2026-11-19). A panel's persistent
  status, counts and color legend are its `sak::PanelChrome` (`include/sak/panel_chrome.h`):
  `PanelChrome::of(this)->setPrimary/setSecondary/setLegend`, shown in place of "Ready" while the
  panel or sub-tab is on screen (the deepest one shown wins). When the bar is narrow the legend
  drops first, then the secondaries, and the primary shortens last, its whole text in the
  tooltip. No panel draws a status row, a "Ready" label or a count label of its own; a count that
  is part of a control ("1 of 5") carries `sak::kCountInControlProperty`. A warning or an error
  passes its `sak::StatusTone`, so it keeps its color in the bar. `test_panel_chrome`
  holds the budget; `test_app_theme` (`panelStatusFitsTheStatusBarAtTheMinimumWidth`,
  `noPanelShowsAnIdleStatusLabel`, `noPanelShowsACountLabel`) holds the rest.
- **One Log footer row per page** (owner, 2026-11-19). `sak::addLogFooter` makes it: the Log
  switch at the left, then the actions of the deepest panel or sub-tab shown under the page,
  right-aligned in role order [options and actions] [Back] [Next] [primary] [Cancel]. A panel
  adds them with `PanelChrome::addFooterWidget(widget, FooterRole)`, never to the row itself, so
  a wrapper tab shows its active sub-tab's actions. `test_panel_chrome` and
  `test_app_theme` (`everyFooterRowFollowsRoleOrder`) fail on a widget out of role order or put
  in the row by hand.
- **A row is one band** (owner, 2026-11-20). Hover, selection and alternate-row striping in every
  table, tree (QTreeWidget too) and row list (list mode, top to bottom) fill the whole row, viewport
  edge to edge: a tree's indentation and branch area and the empty area past the last column too.
  One painter draws them, under the cells before the view paints (`include/sak/item_view_rows.h`,
  installed by `initializeAppTheme`); the theme gives cells no alternate fill and a selected cell
  the band's own opaque color. A check-box view (pick-a-set: `NoSelection`, or
  `kCheckBoxSelectionProperty`) lights on hover only. A check-box view whose code also uses the
  row selection (a details pane follows it) is detected from its model, as it is set, reset or
  filled (`hasSubtleSelection`: the first non-header row has a check box drawn in column 0) and
  selects in `rowSubtleSelectionColor()` (hover one step stronger), not the accent, with its
  normal text color, so selected is never read as ticked (owner, 2026-11-20); the painter sets
  `kSubtleSelectionProperty` for the theme's cell rules, and a view whose check boxes mirror the
  selection (File Explorer) opts out with `kCheckBoxesFollowSelectionProperty`. A header row
  (no flags, or enabled only) does not light at all, and one with no flags takes no stripe either, so a
  sectioned list's separator line is never painted over; a row view that draws its own cards sets
  `kNoRowBandProperty`. No panel styles a row's `::item:hover` or `alternate-background-color`;
  icon grids, which have no rows, keep their own hover. `test_item_view_rows` holds it.
- **Sections are divided by one helper** (owner, 2026-11-20). A sidebar or list's section header and
  the 1 px `kColorBorderDefault` line between sections come from `include/sak/section_separator.h`:
  `ui::useSectionedRows` and `ui::addSectionHeader` for a `QListWidget` (headers smaller, semibold,
  muted, non-selectable; one height per row kind; a muted badge for an exception such as
  "Read-only"), `ui::makeSeparatorLine` / `ui::addSeparatorLine` in a layout. An empty section is
  left out. No panel draws a separator or styles a header of its own. `test_file_management_explorer_panel`
  (`sidebarSeparatorLines*`, `sidebarSectionHeaders*`, `separatorLineFillsItsLayoutInTheBorderColour`)
  holds it.
- **One location row** (owner, 2026-11-20). Where a file tool works (File Organizer, Duplicate
  Finder, Advanced Search) is one `sak::LocationPicker` (`include/sak/location_picker.h`): an
  editable box listing the targets and Browse beside it, at field height. Its list starts with
  the actions "+ Add raw disk or image..." and "Scan disks...", a separator under them, put there
  by `sak::ui::ComboAddEntry` (one mechanism for a drop-down's actions); an action runs and is
  never left as the chosen value. No Refresh button: the quick targets (Home, mounted
  volumes) are read again off the UI thread each time the list opens; anything slow stays behind
  "Scan disks...". A typed path names the target it is on, or is a plain local folder. No panel
  builds a target combo with Refresh / Scan Disks / Add Raw/Image buttons of its own.
  `test_location_picker` holds it.
- **Multi-select menus stay open** (owner, 2026-11-20). A menu whose checkable entries choose
  several things at once (Regex Patterns, the File Explorer column chooser, its sidebar sections
  and tags) is made with `sak::MultiSelectMenu::attach(menu)` (`include/sak/multi_select_menu.h`):
  each entry is a check box (the theme draws it, empty when off), a toggle leaves the menu open,
  and Esc, a click outside or its button closes it. A button that opens one binds it with
  `bindButton(button, label)` and reads "Label (N)" while N are checked. An exclusive choice (a
  radio group, a sort order) is not one. `test_multi_select_menu` and
  `test_advanced_search_panel` hold it.
- **A drop-down's Add action is its top entry** (owner, 2026-11-19). "+ Add <thing>..." sits at the
  top of the drop-down with a separator under it, and further one-off actions ("Scan Disks...") go
  above the separator: `sak::ui::ComboAddEntry::install` and `addAction`
  (`include/sak/combo_add_entry.h`).
  No "Add" or "New" button beside or under a drop-down. Choosing the entry runs the add and keeps
  the choice; the entry is never the current item. Values start at `firstValueIndex()`: refill with
  `clear()` and `addItem(s)`, and select `firstValueIndex()`, not 0. `test_combo_add_entry` holds the
  mechanism.
- **A button's glyph is in its text color** (owner, 2026-11-20). The button label layout draws every
  neutral one-color icon on a push or tool button (`sak::ui::isMonochromeGlyph`: one color among
  the pixels at least half opaque, and that color a gray, black or white, the slate text tones
  included) in the button's text color for its state, white on a toned button and the theme's text
  on a plain one, disabled included. An icon of one saturated color keeps it, because the color
  means something (Partition Manager's cyan undo and redo, a red or green status mark), and so does
  a drawing of two colors or more (an app or brand icon, an icons8 color illustration). Give a
  button a neutral one-color glyph and let the layout color it; do not tint it by hand.
  `test_button_label_layout` (`monochromeGlyphIsOneColour`, `glyphIconTakesTheLabelColour`,
  `multiColourIconKeepsItsColours`, `semanticColourIconKeepsItsColour`) holds it. A Q_OBJECT button
  subclass (`InfoButton`, the status-center button) is outside the layout and colors its own icon.

---

## The gate

Gates are tiered (owner ruling 2026-10-24). Each tier states its scope; never cite a narrower
tier as proof of a wider one.

| Tier | Runs | Budget | Holds |
|---|---|---|---|
| T1 | pre-commit, changed files only | under 60 s | hygiene, format, lizard, cppcheck, staged secret scan, ASCII, blocking patterns, test registration, claim/manifest checks when their inputs change |
| T1p | pre-push | ~1 min | full-history secret scan |
| T2 | CI on every push to `dev` and every PR | ~25 min | build, CTest in parallel over the `product`, `release-tooling`, `tooling` and `cert` labels, whole-tree style gates, licenses, startup budget, accessibility, skip audit, runtime DLLs, the clang-tidy ratchet over the translation units the push changes |
| T3 | CI on a version tag only | -- | package, smoke, end-to-end, readiness, sign, verify, publish, certification evidence checks (including the generated certification-state block) |
| T4 | nightly and manual | -- | ASan, the coverage ledger (line and branch per subsystem), whole-tree cppcheck and dead code, clang-tidy (the ratchet over every translation unit, naming included), mutation (catalog integrity nightly; the generated sweep on manual dispatch), and the `tooling-extended`, `mutation`, `coverage`, `tidy`, `cert-tooling` and `fuzz-extended` CTest labels |

CTest labels are set in one block at the end of `tests/CMakeLists.txt`; `tests/README.md` lists
what each holds. Configure fails for a script test with no label.

Every CTest test has a time limit. A test that sets no `TIMEOUT` gets `SAK_TEST_DEFAULT_TIMEOUT`
(300 s, scaled 5 times in the ASan job), and configure fails for a test registered without one:
with none, two writer-CLI tests that could not start waited out the nightly's 330-minute job
(2026-11-12). A test that needs longer sets its own `TIMEOUT` where it is added.

A missing DLL must fail at once, never wait on a Windows error box. Every ctest call in a workflow
or under `scripts/` passes `--interactive-debug-mode 0` (`scripts/check_ctest_error_mode.ps1`, a
T2 static gate). The one exemption is the nightly's Debug + ASan test step: that error mode
(0x0003) also stops Windows Error Reporting writing the crash dumps the job collects (measured on
testpc1, 2026-11-13), so the step carries `ctest-error-mode-exempt:` with its reasons. Every job
that runs tests first runs `scripts/check_program_imports.ps1` on its output folder, which names
each executable whose imports do not resolve beside it or in System32.

A Debug build's tests sit in `build/Debug` beside its programs, as Release's sit in
`build/Release`: the product looks for the helper and `sak_script_types.dll` beside the running
program. The four programs linked with `/DEPENDENTLOADFLAG:0x1000` resolve imports only from their
folder and System32, never PATH, so each configuration stages its own DLLs beside them (Debug:
vcpkg's `zd.dll` and `bz2d.dll`), and the program manifest pins what each configuration puts there.

A merge that adds `-text` lines to `.gitattributes` does not rewrite the files they cover in a
clone checked out before it: git writes a file again only when its blob changes, so a clone with
`core.autocrlf` (the test PCs have it) keeps its CRLF copies, and the SHA-pinned web bundles are
refused. After such a merge, delete the working copies under the new paths (0.10.0:
`tests/fixtures/web_host` and `resources/web`) and check them out again; `git hash-object
--no-filters <file>` equal to the blob in `git ls-files -s` proves each one.

Before a local commit that touches code: T1 hooks, a build, and the tests your change can reach
(`ctest -L <label>` or `-R`). A fix that changes a message another subsystem asserts on is not
proved by its own file's tests -- search for the message and run those too. The full suite runs
in T2 on every push; a red T2 is fixed before anything else lands on `dev`. Nothing merges to
`main` without a green T2.

**The quality ratchets move one way.** Three committed baselines hold debt that is being burned
down rather than allowed to grow, and each tool's check also compares its baseline with the one
it replaced (`scripts/ratchet_history.py`), so a hand edit that raises one fails:

- `scripts/clang_tidy_baseline.txt` -- every clang-tidy finding of the root `.clang-tidy`, by file,
  check and identity (the message plus the flagged line's text). A new finding fails even when a
  fixed one keeps the total equal; a fixed one fails until the same change lowers the baseline
  with `python scripts/clang_tidy_ratchet.py --mode changed --files <files> --update-baseline`
  (on a PC that builds). A finding is fixed, never baselined. T2 checks the translation units a
  push changes, T4 all of them, both in a build with the web host ON (`SAK_WEB_HOST=ON`), so the
  web host's sources and every web-host-only block are analyzed. A local run on a workstation
  build without the web host is a pre-check only: it does not analyze them. Its `# total:`
  header is the sum of its rows: a merge or rebase that changes rows recomputes it from them
  (16612 after f6f25681), never adjusts the number by hand.
- `scripts/coverage_baseline.json` -- line and branch coverage per subsystem
  (`scripts/coverage_ledger.py`, T4). No subsystem falls by more than its measured run-to-run
  tolerance; a new file meets its subsystem's floor. The one way down is `lower`, on an owner's
  ruling, where an environment cannot reach a rate; it records the step and the reason, and the
  history check accepts that step once. The check cannot tell that record from a hand-written
  one, so a `lowered` record needs an owner's ruling and is reviewed like any baseline change.
- `scripts/mutation_sweep_baseline.json` -- the score and the surviving mutants of each high-risk
  subsystem (`scripts/mutation_sweep.py`, T4 manual). No new survivor, no lower score.

Before every push to `dev`: read the latest T2 conclusion
(`gh run list --branch dev --workflow "CI (T2)" --limit 1`) -- if it is red, your push fixes it
or waits -- and run the whole-tree style scripts from ci.yml's static-gates job locally (a few
minutes, no build). They are pre-commit `manual` stage, so no local commit runs them: a raw
`setContentsMargins(0, 0, 0, 0)` sat red on `dev` across three pushes on 2026-10-25. A change that
adds or moves a `QSKIP` also runs `scripts/check_test_skips.ps1 -StaticOnly` (T2's skip audit):
five uninventoried elevation skips turned T2 red on 2026-11-01.

A test may not reach the real drives of the PC it runs on. `tests/support/test_hardware_guard.h`
is linked into every native test binary: on a machine without `SAK_TEST_ALLOW_REAL_HARDWARE=1`,
which only the CI workflows set, opening a real drive or volume fails, asking for elevation fails,
and starting a process that would query a drive, scan or repair Windows, change the network or run
the application fails, and each attempt prints a `SAK TEST HARDWARE GUARD` line. Give a new test a fake (for a process,
`ScopedProcessFaultInjector`), or start it with `SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED()` if only
the real thing proves it. A PowerShell test that runs the application exits 77, which CTest reports
as skipped, and one that aims a writer or certifier at a real drive, to prove it refuses, leaves that
check out. The guard is not in those programs, so a script test that names a real drive needs the
same test of the variable. Do not set that variable on a person's PC.

A test that only an elevated run proves (test_fat_volumes, test_raw_partition_write, the real
helper, test_process_runner's long-script case) is skipped by ctest under CI's standard-user token
and run by an elevated step in ci.yml, and the T2 result job's "must-run-elevated" list requires
its PASS lines: a new one goes on both. Run such a suite against a package only with that same
build's test programs: `sak_script_types.dll` is not byte-for-byte repeatable and each build pins
its own, so newer test programs refuse an older package's DLL ("it isn't part of S.A.K.").

On a PC someone is working at, run suites through `scripts/run_ctest_no_dialogs.ps1`, which takes
ctest's own arguments. A plain `ctest` resets the error mode its children inherit, whatever its parent
set, so a test binary missing a DLL puts a "System Error" box on the person's screen and waits for them
to close it. The script uses ctest's non-interactive mode and the offscreen platform for every test,
including the real-desktop and clipboard suites, which otherwise open windows and write to the person's
clipboard. CI does not use it.

Capture the build exit code in its own statement and read it before believing any test result:

```powershell
cmake --build build --config Release; "BUILD EXIT: $LASTEXITCODE"
ctest --test-dir build -C Release; "CTEST EXIT: $LASTEXITCODE"
```

Run the cheap hooks BEFORE the gate, not after -- clang-format, lizard, the magic-number check
and the secret scan take seconds, and each has rejected a commit that had already spent 15
minutes passing the full suite.

When lizard rejects a function, fix it STRUCTURALLY -- extract a seam. Never by deleting the
comments that explain why the code is shaped the way it is. A function over the length limit at
CCN 2 is a comment-density signal, not a complexity problem.

---

## Prove the test fails without the fix

A regression test that has never been RUN against the broken code is not evidence. For every
fix: break the production code on purpose, confirm the test goes RED, restore it. Assertions
that look strong pass for unrelated reasons more often than anyone expects.

Real examples from this repo: a URL-redaction test passed with the fix reverted because an
unrelated six-word title cap dropped the tokens anyway; two tests asserted that a leaked
credential appeared in output, so the suite was pinning the bug; a clamp test pinned a hard-coded
ceiling that was four times what the enforcer accepted.

That holds for a test-only fix too, and for one made for another lane during an integration
rehearsal: it lands with its drill or not at all. f583e3f8 emptied a gate's pending rows for the
Email lane, unbuilt and undrilled, saying that lane had moved a status label; nothing had moved it,
and the integration T2 went red on it (95da6b9c, 2026-11-24).

Drill each guard SEPARATELY. A combined drill cannot tell you which guard the red belongs to.
Mutants may share one build only when they are in different files, each is caught by a different
named test that goes red by name, and no two are on the same code path: a mutant that widens a
check can mask another drill's mutant in the same function, so that drill's test goes red for the
other mutant's reason, the drill passes, and it proves nothing. Drill those alone.

A drill's red must be a real catch (2026-11-20, found by the Workflows lane). A test that refuses to
run reports failure too -- "TESTS NOT RUN" under an administrator token, a missing executable, a
crash, a timeout, the hardware guard -- and so does a build that failed. A mutant counts as RED
only when the named test ran and printed an assertion failure: Qt Test's `FAIL!  :` line for that
test (a script test: its own assertion's failure line). A test that also fails now and then without
the mutant proves nothing either. Anything else is not red and the drill is void. A memory-safety
mutant whose only symptom is a crash is drilled under the Debug + ASan build, and its red is ASan
naming the error class with a stack through the mutated function; a bare crash never counts. Run
drill tests as a standard-user (Interactive) task, never S4U, which has no standard-user token.

A drill harness restores the original bytes in a `finally`. **Killing the process defeats that
`finally` and leaves production source mutated.** It happened here: a drill was stopped
mid-run and left a planted `// cppcheck-suppress` in `eml_writer.cpp`, in a file that also
carried a real change, so `git checkout` was not the way back. Let a drill finish, or expect to
un-plant by hand -- and check `git diff` afterwards either way, because the drill's own report
cannot tell you about a restore it never reached.

---

## Ways a green run means nothing

Every one of these has happened here.

| Trap | What you see | Defense |
|---|---|---|
| Stale binary | Build FAILED, ctest runs the previous .exe and prints "Passed". A build that succeeded can leave one too: a drill rebuilt only `test_ui_uniformity` with `--target`, MSBuild re-archived `sak_ai_core.lib` on the way, and `sak_utility.exe` was not relinked, so the next T2's suites ran against a program older than its library until `test_windows_runtime_dependencies` failed "Built target is stale" (integration, 2026-11-24) | Capture and read BUILD EXIT separately. After any `--target` build (drills, touched targets), run the full incremental build before T2 or any result that involves the program. A "Built target is stale" failure is fixed with a relink, never by rerunning the test |
| A toolchain bump proved by a local run that skips the CI steps that consume it | CMake 3.31 -> 4.4.5 passed a local build and a direct `ctest` run, but T2 went red: `scripts/plan_ci_build_shards.ps1` parses `CTestTestfile.cmake`, whose format changed (2026-10-31) | A CI toolchain change is proved by the CI scripts that read its output -- run the shard planner (and any other parser of generated files) against the new tree before pushing |
| Drill restore keeps the old timestamp | A drill restores the original bytes by copying them back with their original mtime; the object built from the mutated source is now NEWER than the source, so MSBuild skips the rebuild and the next "green" run still executes the mutated binary (seen 2026-10-25: the first full suite after a restore failed exactly on the drilled targets) | After restoring, touch every restored file (or rebuild that target clean) before believing any later result |
| A Python drill runs the previous mutant | Python trusts a cached `.pyc` while the source keeps its size and its whole-second mtime. A same-length mutant planted in the same second the previous drill's file was restored ran the PREVIOUS mutant, and the drill reported another test failing (2026-11-30, test_repository_cleanup) | A Python test that loads the module it tests sets `sys.dont_write_bytecode = True` first; a drill harness touches each restored file and waits a second or more before the next plant |
| Wrong exit code | `ctest ... \| Select-String` leaves `$LASTEXITCODE` from the cmdlet, printing 0 for a failed run | Capture the code straight after the native command |
| Mutation that will not compile | `if (false && ...)` trips C4127 under warnings-as-errors; the build dies and the old binary runs green | Write mutations that still compile and still use their operands (`if (indent < 0 && ...)`, or compare a value with itself) |
| PowerShell `-File` array binding | `powershell -File x.ps1 -Files a.cpp b.cpp c.cpp` binds ONLY `a.cpp` to a plain `[string[]]` parameter and drops the rest **silently**. Dropping the `-Files` name does not help; bare positional values behave the same. This is how pre-commit invokes every PowerShell hook, so **four gates -- cppcheck, clang-format, powershell-syntax, ascii-only -- were each checking one file per invocation while printing PASSED**. Proven end to end: a file containing `function Broken( {` in SECOND position exited 0 with "PowerShell syntax check passed" | In-process (`& ./x.ps1 -Files $files`) binds correctly and is what CI uses -- but a pre-commit hook CANNOT call in-process, which is why documenting only that defense did not prevent this. The fix a hook needs is in the SCRIPT: `[CmdletBinding(PositionalBinding = $false)]` plus `[Parameter(ValueFromRemainingArguments = $true)] [string[]]$Files`, and the hook `entry` must NOT name `-Files`. Verified against both call styles. `PositionalBinding` alone is not enough -- it turns the silent drop into a hard error on the hook's normal case |
| Array splatting does not create named arguments | `@("-DestinationPath", $path)` splatted into a child script binds positionally; stage_portable_release passed the package path as `-Triplet` and CI packaging died | Use a hashtable (`@{ DestinationPath = $path }`) for named splatting. Regression-stage a real package and assert required artifacts |
| A trap you already wrote down | The `-File` binding trap above was in this table while four gates shipped with it, because the recorded defense ("call it in-process") did not apply to the caller that actually had the bug | When recording a trap, record the defense for EVERY caller shape, not just the one you hit. A defense that the failing caller cannot use reads as covered and is not |
| A path only `-PlanOnly` ever ran | T2 and the 340-test local set were green on 74220bf9, and the final certification run failed at its first real step: the script kept the chains script's path in `$Chains`, then wrote its plan to `$chains` -- PowerShell variable names ignore case, so that is one variable -- and pwsh was handed a dictionary as the script to run. Its tests ran it only with `-PlanOnly` and checked the launch line as text (2026-11-09) | Run the real path against stand-ins: `test_partition_manager_certification_chains` copies the final script beside stand-in siblings and launches it without `-PlanOnly`. `scripts/check_powershell_syntax.ps1` (T1 on changed scripts, T2 on the whole tree) fails when one scope writes a variable under two casings, including writes shared through dot-sourcing |
| Persistent working directory | A stale `cd build` from an earlier tool call runs the wrong binary | `Set-Location` explicitly each call; prefer absolute paths |
| Empty dependency root becomes a plausible absolute path | Fresh-clone rehearsal used `$env:VCPKG_ROOT/scripts/...`; empty env produced `/scripts/buildsystems/vcpkg.cmake`, then build ran after failed configure and added noise | Resolve explicit/env/existing roots first, verify toolchain file, and never run build after configure failure. Registered path test proves auto-resolve and invalid-explicit refusal |
| Search tool skips gitignored paths | `Grep` (and other repo-aware search) honors .gitignore, and `artifacts/` IS gitignored -- so a hunt for a certification value reports "appears in no artifact" having never opened the evidence directory. The same shape hid a live guard: grepping one function name and not finding it read as "no such guard exists" when the guard was three functions away under another name | For anything under `artifacts/`, `build*/`, `temp/` or any other ignored path, use a plain `grep`/`rg` that does not respect gitignore. And before concluding something is ABSENT, prove the search would have found it -- search for a string you know is there |
| .NET ignores the shell cwd | `[System.IO.File]::ReadAllBytes("docs/x.md")` resolves against the PROCESS cwd and can throw while a relative `Get-Content` succeeds -- a null result then reads as "0 problems found" | Absolute paths with .NET APIs, and assert the byte count actually read |
| Gate wired where it never runs | A step sits in `.github/workflows/`, reads as enforcement in every review, and has never executed -- this workflow has not run for 776+ commits (an owner cost decision), so its whole-tree cppcheck step was enforcing nothing while 84 findings accumulated | Before citing a gate as enforcement, establish that it has RUN. A CI-only gate on a repo whose CI is off is a comment. CI triggers on every push to `dev` since 2026-10-24; check the run, not the workflow file |
| Changed-files scope read as whole-tree | The cppcheck pre-commit hook checks the files YOUR commit touched -- correct for a commit hook, and no evidence at all for "clean project-wide". The findings that accumulate are invisible until someone edits that file, then block THEIR commit | State a gate's SCOPE next to its claim. `scripts/cppcheck_whole_project_gate.ps1` is the whole-tree twin |
| Analyzer degrades silently | cppcheck drops to "Active checkers: 4/186" on an unparseable macro, finds nothing, and exits 0 -- 65 of 238 test files were once unanalyzed while the gate printed PASSED | Assert the tool's own self-report, not just its finding count. The gate fails under 180/189 (cppcheck 2.22) |
| Dead-code checker is disabled | `--enable=all` sounds complete, but global `unusedFunction` suppression plus cppcheck `-j` without a build directory disables the check while the run still passes | Use `scripts/check_dead_code.ps1`: single-process unusedFunction, planted dead probe, and exact-reference intersection. Raw Qt/header findings are not deletion evidence |
| Baseline shrink checked only whole-tree | The JS lizard ratchet promised a fixed function's row must be deleted, but pre-commit passes filenames and stale-row checks ran only with no filenames -- so the normal hook could leave stale debt forever. A `./path` spelling also missed the baseline key | Canonicalize every path relative to the repo and check stale rows for every baseline file present in the explicit scan. Registered Python tests pin scoped pruning and missing-path refusal |
| Hook filters out the language it claims to gate | `run_lizard.py` and CI analyzed JavaScript, but the pre-commit hook declared only C/C++ types and extensions, so a changed `background.js` printed `Skipped` and ran nothing | Include every claimed language in both `types_or` and `files`; structurally test the hook section, then invoke the hook on a real file and require `Passed`, not `Skipped` |
| Gate parity exists only in prose | R5 said every pre-commit gate had a CI twin, while test registration and the real tool preflight were absent and eight generic hooks had no CI route | The tier table under "The gate" is the contract. A changed-files T1 check names its whole-tree T2 or T4 twin in the same table; a separate parity checker was retired 2026-10-24 as a gate that only checked gates |
| Build tree mistaken for package tree | Portable smoke correctly rejected `build/Release` because it contains mutable `data/temp`; manual hook pointed at build output instead of clean extracted archive | Stage/archive first, then run package gates against `build/Release/clean-smoke-extract`; parity proves route exists, rehearsal proves route executes |
| Redirected Start-Process loses the exit code | Windows PowerShell 5.1 can leave `.ExitCode` null after `Start-Process -PassThru` with redirected output, even after both WaitForExit forms and Refresh; a successful accessibility audit then false-reds as "code unknown" | Use `scripts/process_capture.ps1`: ProcessStartInfo plus asynchronous stdout/stderr drain, bounded wait, and captured integer exit code. Its registered test runs the exit/pipe/timeout contract |
| Concurrent analyzer redirects share one file | `pre-commit run --all-files` may split one hook into parallel processes. `run_cppcheck.ps1` once redirected every process to `build/cppcheck_errors.txt`, so they truncated each other's diagnostics, emitted NUL-corrupted output, and hid the real findings behind unexplained exit 1 failures. The dead-code wrapper had the same defect in its generated suppression/findings files and failed with `Stream was not readable` | Both cppcheck hooks are `require_serial: true`, and every default/generated capture is PID-local in the system temp directory. Explicit `-ErrorsFile` paths remain available for callers that deliberately retain separate passes |
| Suppression that suppresses nothing | A `// cppcheck-suppress` whose check no longer fires looks like documented risk and is dead code -- it will silence the check again the day an edit makes it fire | The gate's reveal pass re-enables `unmatchedSuppression`. It found two dead ones on its first run |
| A truncated pipeline after `git commit` | In PowerShell, `git commit ... 2>&1 \| Select-Object -First N` stops the pipeline once it has N lines, which ends the hook process early; a commit whose hooks had failed landed anyway (G83), and the lines shown were the passing ones. The same pipeline also leaves `$LASTEXITCODE` unset under pwsh 7 (the smartctl bundle check, 2026-11-10) | Never cut a commit's (or any gate's) output short in the pipeline. Send it whole to a file or a variable (`git commit -F msg.txt *> commit.log`), read `$LASTEXITCODE` in the next statement, then read the log; check `git log -1` names the commit you meant before trusting it. A script that runs gates and commits in a loop stops at the first red gate, so nothing is committed past a failure |
| Commit during a build | pre-commit stashes unstaged changes while its hooks run, so for that minute the working tree holds the committed version of every file not staged; a build running then compiles the mix, and a reconfigure re-stamps source fingerprints from it (2026-11-08: test_partition_manager_live_certifier "Raw source sidecar hash mismatch" in the next suite) | Commit only while no build or test run uses the tree; after a commit made during one, rebuild before believing any result |
| Static-analysis fix that compiles | Making a member const or static is a LOCAL edit with a NON-LOCAL consequence: it can remove the last instance-bound call from its own CALLER, which the analyzer then reports as newly const-able. The build stays green, and the file you just "cleaned" is a fresh landmine. Four of these were introduced in one batch | Re-run the analyzer, not the compiler, and diff against the pre-fix baseline. "I followed the cascade" is a reading; a cascade check is a re-run |
| An exclude pattern that never matches the path the tool builds | The chat lane excluded its vendored bundle from lizard with `"*/resources/web/*"`. lizard matches each `-x` pattern (fnmatch) against the path its own walk builds from the directory it was given, and JS_DIRS holds `resources/web`, so the bundle is the RELATIVE path `resources/web\chat\main.js`, which no `*/...` pattern matches. The hook filters explicit files through `is_vendored` and passed, so the lane saw green; the whole-tree scan read every minified function as a new violation (integration, 2026-11-24). The mirror of the `./path` baseline key above | Write the pattern for the path the tool builds (`resources/web/chat/*`) and pin it with a test that builds the path as the walk does and requires it excluded, with a first-party neighbor that is not (`test_run_lizard_js_baseline::test_exclude_patterns_drop_the_chat_bundle_as_the_walk_names_it`). An exclusion is done when the whole-tree mode passes, not only the hook |
| A whole-tree gate reads an analysis tree inside the clone | The clang-tidy ratchet's `generate_compile_commands.ps1` makes `build-tidy/` inside the repository, and the next whole-tree qrc gate failed on its `.qt\rcc\*.qrc` copies (integration, 2026-11-24). A gate started while a job is generating such a tree can read it half-written | Keep analysis and build trees out of the tree the static gates scan, or remove them before the gates run, and never run whole-tree gates while a job generates into the clone. On a failure, read the path first: an untracked generated folder is the clone's state, not the product's |
| Chained `QString::arg` over a template with a gap | Each `.arg` fills the lowest-numbered placeholder left, so a template with a gap (`%1 %2 %4`) shifts every later value, and nothing fails to build: a header arrow's width took an image path and a branch image took its padding, which surfaced only as another suite's 1024 px status fit (c778b5fd, 2026-11-24) | Number placeholders with no gap and fill them in one multi-arg `.arg(a, b, c)`. A test of a generated style sheet reads the sheet itself: no `%N` left, every `url()` a resource that exists, every size a number with a unit (`test_chevron_style::arrowAndBranchRulesAreWhole`) |
| A pending row that passes or fails by timing | A gate's pending (allowlist) row covered the Email File Scanner's status label, which shows only once the dialog's first scan ends, so the row passed on one run and failed on the next (l14-postmerge, 1x on one batch and 1.5x on the next). The gate was non-deterministic, whatever the row said | Make the gate wait deterministically: a bounded wait for the dialog's first work, with a named failure, opted into per dialog (`firstWorkShows` in `test_ui_uniformity`, f583e3f8). Then drop the row, and only once the finding is fixed |

---

## Where truth lives

Status belongs in exactly one place, and that place is versioned.

- Item status and remediation history: the tracking doc under `docs/`.
- What landed: `git log`.
- Registered tests: the CTest registration itself (`ctest -N`). The test-registration hook
  refuses a test source with no registered test -- a README once hid nine dead test files by
  asserting coverage that did not exist. Docs describe tests; they do not carry counts.
- Certification claims for the partition tools: the JSON under `certification/` and the claim
  level computed from it are the only truth. Doc status blocks are generated from that JSON,
  never hand-written. This tool writes to raw disks; an uncertified operation appearing as
  certified is a data-destruction risk, not a documentation problem.
- Any version number: the file that owns it (e.g. `browser/shared-extension.lock.json` for the
  vendored browser extension).

**`docs/` has three buckets, and which one a file sits in IS its status.** A plan in the wrong
bucket is a false claim, because the location is what a reader trusts before reading a word.

- `docs/` itself -- work with real open items that someone is expected to finish.
- `docs/archive/` -- realized or closed. The feature shipped, or the campaign hit zero. Kept
  for the reasoning, not as a to-do list.
- `docs/future/` -- "might implement one day". Unchecked boxes here are a parked design, NOT
  open work, and nothing should chase them.

**Moving the file is part of finishing the work, not tidying to do later** (owner, 2026-08-27).
The moment a document is fully realized AND its work is certified -- gate green, not merely
"all boxes ticked" -- move it to `docs/archive/` in the SAME commit that closes it. A finished
campaign left sitting in `docs/` is a false claim of open work, and it is the expensive
direction of the error: the next agent re-reads it, re-triages items that are already done,
and reports them as findings. Do not wait for a separate cleanup pass; there is never one.

**Production code must not depend on anything under `docs/`.** Code and tests stand on their
own; if the code genuinely needs data, that data is a JSON somewhere sensible, not prose. A
comment may CITE a document for provenance -- that is a reference, not a dependency, and the
distinction is worth keeping straight: an earlier version of this file called seven such
comments a dependency and used it to justify leaving files where they were.

**Check a plan against the deliverables it NAMES, never against a keyword from its title.**
A plan called ASSISTANT_HEADLESS_DOMINION was reported as having "no code in the tree" because
a grep for "headless" returned nothing. It was fully built: the plan names AppActionRegistry
and the sak_app_actions tool, and 64 registered action ids were sitting right there.

**Never keep a second copy of a status in an agent's private notes.** Counts, tallies,
percentages and COMPLETE labels rot on the next commit, and nothing updates the copy. An audit of
one assistant's notes against this tree found the large majority of its factual claims stale or
false -- every one of them a number that had been true when written. Cite the source and read it.

---

## Secrets

A push uploads HISTORY, not the working tree, so redacting a file does not unpublish what an
earlier commit already contains. The commit-time scan (T1) is the `gitleaks-staged` hook
(`gitleaks protect --staged`, the full rule set against the staged diff, so a secret is
rejected before it can enter history at all); the FULL-HISTORY scan runs at push time (T1p);
and `scan_secrets.ps1 -SkipExternalTools` (regex and developer-path rules over the current
tree) runs in T2 CI, with the manual `secret-path-scan` hook as its local twin.

Install it -- `pre-commit install` alone does not:

```bash
pre-commit install --hook-type pre-push
```

If it fails, resolve the finding. Do not add it to `.gitleaksignore`: that entry would be the
only thing between a live credential and the remote. Note also that the scanner's `--redact`
masks the matched token but still prints the surrounding line, so scan OUTPUT is itself
sensitive and must not be pasted into logs or CI artifacts.
