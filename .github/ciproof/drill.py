#!/usr/bin/env python3
"""Lane proof kit, one drill job: a BATCH of drills on one unpacked base build, one after another.

For each drill: plant ONE mutant (never two at once), rebuild only what its test runs, run that
test as T2 runs it (standard-user token), give a verdict, restore the file byte for byte (checked
by SHA-256), touch it, and check the tree is clean. Then the next.

RED only when the build succeeded, the test executable is newer than the plant, ctest ran the test
to an ordinary failure, and the test's own result file (written during that drill's run) has a
FAIL! line for the expected function. A find that is not there exactly once, a build failure, a
stale executable, a crash, a timeout, a hardware-guard hit or a FAIL! somewhere else is a FAILED
drill, never RED.

Guards around the batch, in this job, with nothing planted:
  before the first drill   every test the batch names is built and passes;
  after the last drill     they are rebuilt and pass again, and the tree is clean.
If the opening guard fails no drill runs. If a restore or a clean-tree check fails the batch stops
and the remaining drills are NOT RUN. If the closing guard fails, no verdict of the batch stands:
every drill of it reads NOT RED. The unmutated control per test is ALSO the run's test job.

Exit 0 only when every drill of the batch is RED and both guards passed. cwd = the tree.
Usage: drill.py batch <index into the spec's batches>
"""

from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import (SOURCE_SUFFIXES, apply_edit, ctest_statuses, drill_verdict, load_spec, part_dir,  # noqa: E402
                    read_text, run_logged, write_json)

KIT = Path(__file__).resolve().parent
ROOT = Path.cwd()
RESULTS = ROOT / "build" / "test_results"


def regex_of(names: list[str]) -> str:
    return "^(" + "|".join(names) + ")$"


def plan_tests(names: list[str], tag: str) -> dict | None:
    """What ctest will run for these names (required fixtures included) and what must be built."""
    plan_path = ROOT / "build" / f"ciproof-drill-plan-{tag}.json"
    if plan_path.is_file():
        plan_path.unlink()
    code = subprocess.run(
        ["pwsh", "-NoProfile", "-NonInteractive", "-File", str(KIT / "plan_ci_build_shards.ps1"),
         "-BuildDir", "build", "-ShardCount", "1", "-ShardIndex", "0", "-LabelRegex", ".",
         "-TestRegex", regex_of(names), "-SelectedTestsOnly", "-OutFile", str(plan_path)], check=False).returncode
    if code != 0 or not plan_path.is_file():
        return None
    return json.loads(read_text(plan_path))


def build(targets: list[str], log: Path) -> int:
    return run_logged(["msbuild", "build/SAK_Utility.sln", "/m", "/nologo", "/verbosity:minimal",
                       "/p:Configuration=Release", "/p:Platform=x64", "/t:" + ";".join(targets)], log)


def run_tests(names: list[str], log: Path) -> int:
    command = ("& scripts/invoke_unelevated.ps1 -FilePath ctest -- --interactive-debug-mode 0 "
               "--test-dir build -C Release --output-on-failure --no-tests=error "
               f"-R '{regex_of(names)}'; exit $LASTEXITCODE")
    return run_logged(["pwsh", "-NoProfile", "-NonInteractive", "-Command", command], log)


def tree_status() -> str:
    return subprocess.run(["git", "status", "--porcelain"], check=False, capture_output=True,
                          text=True).stdout.strip()


def guard(label: str, names: list[str], out: Path) -> dict:
    """The batch's tests, built and run with nothing planted. They must all pass."""
    record = {"label": label, "tests": names, "ok": False, "reason": "", "build_exit": None,
              "ctest_exit": None, "statuses": {}}
    status = tree_status()
    if status:
        record["reason"] = f"the tree is not clean: {status[:300]}"
        return record
    plan = plan_tests(names, label)
    if plan is None:
        record["reason"] = "the planner found no registered test for " + regex_of(names)
        return record
    missing = [name for name in names if name not in plan["selected_tests"]]
    if missing:
        record["reason"] = "not a registered ctest test: " + ", ".join(missing)
        return record
    targets = sorted({t for name in plan["selected_tests"] for t in plan["test_targets"][name]})
    if targets:
        record["build_exit"] = build(targets, out / f"guard-{label}-build.log")
        if record["build_exit"] != 0:
            record["reason"] = f"the unmutated build failed (exit {record['build_exit']})"
            return record
    log = out / f"guard-{label}-ctest.log"
    record["ctest_exit"] = run_tests(names, log)
    statuses = ctest_statuses(read_text(log))
    record["statuses"] = {name: statuses.get(name, "not run") for name in names}
    bad = {name: status for name, status in record["statuses"].items() if status != "Passed"}
    if record["ctest_exit"] != 0 or bad:
        record["reason"] = "unmutated, these do not pass in this job: " + \
            (", ".join(f"{name} {status}" for name, status in bad.items()) or f"ctest exit {record['ctest_exit']}")
        return record
    record["ok"] = True
    record["reason"] = f"{len(names)} test(s) pass unmutated"
    print(f"\nGUARD {label}: {record['reason']}")
    return record


COMPILED_SUFFIXES = (".c", ".cc", ".cpp", ".cxx")


def compiling_projects(relative: str) -> list[tuple[str, str]]:
    """The build tree's projects that compile this source: (name, Release configuration type)."""
    needle = str((ROOT / relative).resolve()).lower()
    found = []
    for project in (ROOT / "build").rglob("*.vcxproj"):
        text = project.read_text(encoding="utf-8", errors="replace")
        if needle not in text.lower() or "<ClCompile Include=" not in text:
            continue
        hit = False
        for line in text.splitlines():
            if "<ClCompile Include=" in line and needle in line.lower():
                hit = True
                break
        if not hit:
            continue
        kind = "Application"
        for line in text.splitlines():
            if "<ConfigurationType>" in line:
                kind = line.split("<ConfigurationType>")[1].split("<")[0]
                break
        found.append((project.stem, kind))
    return found


def freshness(drill: dict, targets: list[str], planted_at: float, build_log: Path, record: dict) -> str:
    """Kit v4. The binaries the drill's test runs must carry the mutant. For each mutated source:
    the drill's own build log shows it compiled, and the binary of a project that compiles it was
    written after the plant: its .exe or .dll; for a static library, the test executable or a DLL
    beside it (they relink). Nothing else in the tree changes between the batch's opening guard and
    this build, so only binaries the mutant changed can be newer than the plant. A header, which no
    project compiles itself: the test executable or a DLL beside it written after the plant.
    Returns "" when fresh, else the reason (the drill then reads NOT RED)."""
    sources = [e["file"] for e in drill["edits"] if e["file"].endswith(SOURCE_SUFFIXES)]
    if not sources:
        return ""
    release = ROOT / "build" / "Release"

    def newer(path: Path) -> bool:
        return path.is_file() and path.stat().st_mtime > planted_at

    exes = [t for t in list(drill["tests"]) + list(drill["targets"]) if (release / f"{t}.exe").is_file()] or         [t for t in targets if (release / f"{t}.exe").is_file()]
    fresh_exes = [t for t in exes if newer(release / f"{t}.exe")]
    fresh_dlls = sorted(p.name for p in release.glob("*.dll") if newer(p))
    record["fresh"] = {"executables": fresh_exes, "dlls": fresh_dlls, "sources": {}}
    log_lines = {line.strip().lower() for line in read_text(build_log).splitlines()}
    for relative in sources:
        if not relative.endswith(COMPILED_SUFFIXES):
            if not (fresh_exes or fresh_dlls):
                return f"STALE BINARIES: no test executable or DLL was rebuilt after the plant ({relative})"
            record["fresh"]["sources"][relative] = "header: " + ", ".join(fresh_exes + fresh_dlls)
            continue
        if Path(relative).name.lower() not in log_lines:
            return f"STALE BUILD: the drill's build did not compile {relative}"
        carried = []
        for name, kind in compiling_projects(relative):
            if kind == "Application" and newer(release / f"{name}.exe"):
                carried.append(f"{name}.exe")
            elif kind == "DynamicLibrary" and newer(release / f"{name}.dll"):
                carried.append(f"{name}.dll")
            elif kind == "StaticLibrary" and (fresh_exes or fresh_dlls):
                carried.append(f"{name}.lib -> " + ", ".join(fresh_exes + fresh_dlls))
        if not carried:
            return (f"STALE BINARIES: {relative} compiled, but no binary of a project that compiles it was "
                    f"rebuilt after the plant")
        record["fresh"]["sources"][relative] = ", ".join(carried)
    return ""


def one_drill(index: int, drill: dict, out: Path) -> tuple[dict, bool]:
    """Runs one drill. Returns its record and whether the batch may go on (restore and clean
    check both held)."""
    tag = f"{index:03d}"
    record = {"index": index, "id": drill["id"], "tests": drill["tests"], "expect": drill["expect"],
              "edits": [{"file": e["file"]} for e in drill["edits"]], "verdict": "NOT RED", "reason": "",
              "fail_lines": [], "failed_functions": [], "build_exit": None, "ctest_exit": None,
              "targets": [], "build_skipped": None, "fresh": {}, "restored": None, "restored_clean": None,
              "seconds": {}}
    print(f"\n===== drill {drill['id']}", flush=True)
    # Each file as it was BEFORE the drill: a drill with two edits in one file plants them one
    # after the other, and only the first read of that file is its original (kit v4.1; v3 and v4
    # restored the in-between version and stopped the batch, run 46331677233).
    originals: dict[Path, bytes] = {}
    try:
        plan = plan_tests(drill["tests"], tag)
        if plan is None:
            record["reason"] = "NOT RUN: the planner found no registered test for " + regex_of(drill["tests"])
            return record, True
        missing = [name for name in drill["tests"] if name not in plan["selected_tests"]]
        if missing:
            record["reason"] = f"NOT RUN: not a registered ctest test: {', '.join(missing)}"
            return record, True
        unknown = [target for target in drill["targets"] if target not in set(plan["known_targets"])]
        if unknown:
            record["reason"] = f"NOT RUN: not a build target of this tree: {', '.join(unknown)}"
            return record, True
        # Every test ctest will run for this regex, not only the named ones: a page suite REQUIRES
        # a fixture test, and ctest reports the suite as Not Run when the fixture was never built.
        targets = sorted({t for name in plan["selected_tests"] for t in plan["test_targets"][name]}
                         | set(drill["targets"]))
        if not targets:
            # Kit v4.10: no build target means a script test (python or pwsh). It reads the tree at
            # run time, so the planted file, a .cpp a source scan reads included, is what it sees.
            record["build_skipped"] = ("script test: no build target; ctest runs it on the planted "
                                       "source tree")
        record["targets"] = targets

        for edit in drill["edits"]:
            path, original, problem = apply_edit(ROOT, edit)
            if problem:
                record["reason"] = f"NOT RUN: {problem}"
                return record, True
            originals.setdefault(path, original)
            print(f"mutant planted in {edit['file']}")
        planted_at = time.time()
        time.sleep(2)   # so "newer than the plant" is unambiguous on a coarse clock
        if "regen" in drill:
            regen = [sys.executable, "scripts/web_bundle_manifest.py", drill["regen"]["bundle"]]
            if drill["regen"]["prefix"]:
                regen += ["--prefix", drill["regen"]["prefix"]]
            code = subprocess.run(regen, check=False).returncode
            if code != 0:
                record["reason"] = f"NOT RUN: writing the bundle pins again exited {code}"
                return record, True
        subprocess.run(["git", "--no-pager", "diff", "--stat"], check=False)

        if record["build_skipped"]:
            print(f"BUILD SKIPPED: {record['build_skipped']}")
        else:
            started = time.time()
            build_log = out / f"drill-{tag}-build.log"
            record["build_exit"] = build(targets, build_log)
            record["seconds"]["build"] = round(time.time() - started)
            print(f"BUILD EXIT: {record['build_exit']}")
            if record["build_exit"] != 0:
                record["build_errors"] = [line.strip() for line in read_text(build_log).splitlines()
                                          if ": error " in line][:5]
                record["reason"] = (f"BUILD FAILED with the mutant planted (exit {record['build_exit']}): "
                                    f"a mutant that does not compile proves nothing")
                return record, True
            stale_reason = freshness(drill, targets, planted_at, build_log, record)
            if stale_reason:
                record["reason"] = stale_reason
                return record, True

        for name in drill["tests"]:
            stale_result = RESULTS / f"{name}.txt"
            if stale_result.is_file():
                stale_result.unlink()
        started = time.time()
        ctest_log = out / f"drill-{tag}-ctest.log"
        record["ctest_exit"] = run_tests(drill["tests"], ctest_log)
        record["seconds"]["test"] = round(time.time() - started)
        print(f"CTEST EXIT: {record['ctest_exit']}")
        results: dict[str, str | None] = {}
        for name in drill["tests"]:
            path = RESULTS / f"{name}.txt"
            if path.is_file() and path.stat().st_mtime >= started - 2:
                results[name] = read_text(path)
                (out / f"drill-{tag}-results-{name}.txt").write_text(results[name], encoding="utf-8")
            else:
                results[name] = None
        verdict = drill_verdict(drill, read_text(ctest_log), results)
        record.update({key: verdict[key] for key in ("verdict", "reason", "fail_lines",
                                                     "failed_functions", "ctest", "totals")})
        if record["ctest_exit"] == 0 and record["verdict"] == "RED":
            record["verdict"] = "NOT RED"
            record["reason"] = "ctest exited 0"
        return record, True
    finally:
        # Byte for byte, checked by hash, touched (the object built from the mutant is otherwise
        # NEWER than the restored source and MSBuild would keep the mutated binary).
        restored = True
        for path, original in originals.items():
            with open(path, "wb") as handle:
                handle.write(original)
            os.utime(path, None)
            if hashlib.sha256(path.read_bytes()).hexdigest() != hashlib.sha256(original).hexdigest():
                restored = False
        if "regen" in drill:
            subprocess.run(["git", "checkout", "--", drill["regen"]["bundle"]], check=False)
        if drill.get("kitcheck") == "leave-dirty":   # kit self-test only (plan.py)
            (ROOT / "ciproof-kitcheck-left-behind.txt").write_text("kit check", encoding="ascii")
        status = tree_status()
        record["restored"] = restored
        record["restored_clean"] = status == ""
        if not restored or status:
            print(f"::error::drill {drill['id']}: the restore did not leave the tree as it was: {status[:300]}")
        write_json(out / f"drill-{tag}.json", record)
        mark = record["verdict"]
        print(f"DRILL {drill['id']}: {mark} -- {record['reason']}")
        for line in record["fail_lines"]:
            print(f"  {line}")


def main() -> int:
    try:
        sys.stdout.reconfigure(line_buffering=True, errors="replace")
    except (AttributeError, ValueError):
        pass
    if len(sys.argv) != 3 or sys.argv[1] != "batch":
        print("usage: drill.py batch <index>")
        return 2
    batch_index = int(sys.argv[2])
    spec = load_spec()
    batch = spec["batches"][batch_index]
    drills = [(index, spec["drills"][index]) for index in batch["drills"]]
    names = sorted({name for _, drill in drills for name in drill["tests"]})
    out = part_dir()
    summary = {"batch": batch_index, "web": batch["web"], "drills": batch["drills"], "tests": names,
               "opening_guard": None, "closing_guard": None, "stopped_at": None}

    def not_run(index: int, drill: dict, reason: str) -> None:
        write_json(out / f"drill-{index:03d}.json", {
            "index": index, "id": drill["id"], "tests": drill["tests"], "expect": drill["expect"],
            "edits": [{"file": e["file"]} for e in drill["edits"]], "verdict": "NOT RUN", "reason": reason,
            "fail_lines": [], "failed_functions": [], "build_exit": None, "ctest_exit": None})

    opening = guard("opening", names, out)
    summary["opening_guard"] = opening
    if not opening["ok"]:
        for index, drill in drills:
            not_run(index, drill, "NOT RUN: the batch's opening guard failed: " + opening["reason"])
        write_json(out / "batch.json", summary)
        print(f"::error::opening guard failed: {opening['reason']}")
        return 1

    records = []
    for position, (index, drill) in enumerate(drills):
        record, go_on = one_drill(index, drill, out)
        records.append(record)
        if not (record["restored"] is not False and record["restored_clean"] is not False) or not go_on:
            summary["stopped_at"] = drill["id"]
            for later_index, later in drills[position + 1:]:
                not_run(later_index, later, f"NOT RUN: the batch stopped after {drill['id']}: its restore "
                                            f"did not leave the tree as it was")
            break

    closing = guard("closing", names, out)
    summary["closing_guard"] = closing
    if not closing["ok"]:
        # A test that does not pass with nothing planted means some binary in this job is not what
        # the sources say: no verdict of this batch can be trusted.
        print(f"::error::closing guard failed: {closing['reason']}")
        for record in records:
            if record["verdict"] == "RED":
                record["verdict"] = "NOT RED"
                record["reason"] = ("the batch's closing guard failed (" + closing["reason"] +
                                    "); the FAIL! line was: " + "; ".join(record["fail_lines"])[:300])
                record["fail_lines"] = []
            write_json(out / f"drill-{record['index']:03d}.json", record)
    write_json(out / "batch.json", summary)

    red = sum(1 for record in records if record["verdict"] == "RED")
    print(f"\nBATCH {batch_index}: {red} of {len(drills)} drill(s) RED; opening guard ok; "
          f"closing guard {'ok' if closing['ok'] else 'FAILED'}"
          + (f"; stopped at {summary['stopped_at']}" if summary["stopped_at"] else ""))
    step_summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if step_summary:
        with open(step_summary, "a", encoding="utf-8") as handle:
            for record in records:
                handle.write(f"**{record['id']}: {record['verdict']}** -- {record['reason']}\n\n")
    all_red = red == len(drills) and len(records) == len(drills)
    return 0 if all_red and closing["ok"] and summary["stopped_at"] is None else 1


if __name__ == "__main__":
    sys.exit(main())
