#!/usr/bin/env python3
"""Lane proof kit: the two ctest runs that are not the tree's own T2 test step.

  ctest_run.py web            the page suites (label web-runtime) of a web-host build, as T2 runs
                              tests: standard-user token, the tree's workflow environment. The
                              plan is build/ci-plan.json (plan_web.ps1); its targets are built.
                              A suite that does not pass is run once more with the runner's
                              elevated token, only to tell "the runtime does not load here" from
                              "it does not load under the standard-user token".
  ctest_run.py repeat <index> one repeat entry of the spec: build the named tests' targets, then
                              ctest --repeat until-fail:N (N clean runs, or the first failure).

Exit 0 only when every planned test passed. cwd = the tree, base build unpacked in build/.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import (WEB_HOST_UNIT_TESTS, ctest_statuses, load_spec, parse_qt, part_dir,  # noqa: E402
                    read_text, run_logged, write_json)

KIT = Path(__file__).resolve().parent
RESULTS = Path("build") / "test_results"


def unelevated_ctest(arguments: list[str], log: Path) -> int:
    quoted = " ".join("'" + argument.replace("'", "''") + "'" for argument in arguments)
    command = ("& scripts/invoke_unelevated.ps1 -FilePath ctest -- --interactive-debug-mode 0 "
               f"--test-dir build -C Release --output-on-failure --no-tests=error {quoted}; exit $LASTEXITCODE")
    return run_logged(["pwsh", "-NoProfile", "-NonInteractive", "-Command", command], log)


def keep_results(names: list[str], started: float, out: Path) -> dict[str, dict]:
    kept = {}
    folder = out / "results"
    folder.mkdir(parents=True, exist_ok=True)
    for name in names:
        path = RESULTS / f"{name}.txt"
        if path.is_file() and path.stat().st_mtime >= started - 2:
            text = read_text(path)
            (folder / f"{name}.txt").write_text(text, encoding="utf-8")
            parsed = parse_qt(text)
            kept[name] = {"totals": parsed["totals"]["line"] if parsed["totals"] else None,
                          "fail_lines": [case["line"] for case in parsed["cases"] if case["kind"] == "FAIL!"][:20]}
    return kept


def run_web(out: Path) -> int:
    plan = json.loads(read_text(Path("build") / "ci-plan.json"))
    # Kit v4.9.1: plan_web.ps1's selection (label or kit list); a kit without the file means the list.
    selection_path = Path("build") / "ci-web-unit.json"
    selection = (json.loads(read_text(selection_path)) if selection_path.is_file()
                 else {"selected_by": "kit list", "unit_label": "^product$", "unit": WEB_HOST_UNIT_TESTS,
                       "missed": [], "extra": [], "absent": []})
    chosen = set(selection.get("unit") or [])
    missed_set = set(selection.get("missed") or [])
    unit = [name for name in plan["tests"] if name in chosen]
    names = [name for name in plan["tests"] if name not in chosen and name not in missed_set]
    plan["tests_regex"] = "^(" + "|".join(re.escape(name) for name in names) + ")$" if names else plan["tests_regex"]
    record = {"planned": names, "statuses": {}, "exit": None, "elevated_rerun": None, "results": {}}
    for name in names:
        stale = RESULTS / f"{name}.txt"
        if stale.is_file():
            stale.unlink()
    started = time.time()
    log = out / "web-ctest.log"
    record["exit"] = unelevated_ctest(["-j", str(os.cpu_count() or 2), "-L", "^web-runtime$",
                                       "-R", plan["tests_regex"]], log)
    record["seconds"] = round(time.time() - started)
    print(f"CTEST EXIT: {record['exit']}")
    statuses = ctest_statuses(read_text(log))
    record["statuses"] = {name: statuses.get(name, "not run") for name in names}
    record["results"] = keep_results(names, started, out)
    not_passed = [name for name in names if record["statuses"][name] != "Passed"]
    if not_passed:
        # Diagnosis only; it never turns a failure into a pass.
        print(f"\n{len(not_passed)} page suite(s) did not pass as a standard user; once more with the "
              f"runner's elevated token, to tell the cause:")
        regex = "^(" + "|".join(not_passed) + ")$"
        elevated_log = out / "web-ctest-elevated.log"
        code = run_logged(["ctest", "--interactive-debug-mode", "0", "--test-dir", "build", "-C", "Release",
                           "--output-on-failure", "-j", "2", "-L", "^web-runtime$", "-R", regex], elevated_log)
        elevated = ctest_statuses(read_text(elevated_log))
        record["elevated_rerun"] = {"exit": code, "statuses": {name: elevated.get(name, "not run")
                                                                for name in not_passed}}
    # Kit v4.9: the web-host unit suites, in this ON build, as a standard user (as T2 runs them OFF).
    unit_record = {"planned": unit, "statuses": {}, "exit": None, "results": {},
                   "selected_by": selection.get("selected_by"), "missed": list(selection.get("missed") or []),
                   "extra": list(selection.get("extra") or [])}
    if unit:
        for name in unit:
            stale = RESULTS / f"{name}.txt"
            if stale.is_file():
                stale.unlink()
        unit_started = time.time()
        unit_log = out / "web-host-unit-ctest.log"
        unit_record["exit"] = unelevated_ctest(
            ["-j", str(os.cpu_count() or 2), "-L", selection.get("unit_label") or "^product$",
             "-R", "^(" + "|".join(re.escape(name) for name in unit) + ")$"], unit_log)
        unit_record["seconds"] = round(time.time() - unit_started)
        unit_statuses = ctest_statuses(read_text(unit_log))
        unit_record["statuses"] = {name: unit_statuses.get(name, "not run") for name in unit}
        unit_record["results"] = keep_results(unit, unit_started, out)
        unit_bad = [name for name in unit if unit_record["statuses"][name] != "Passed"]
        print(f"\nWEB-HOST UNIT SUITES (ON build): {len(unit) - len(unit_bad)} of {len(unit)} passed"
              + (f"; not passed: {', '.join(n + ' ' + unit_record['statuses'][n] for n in unit_bad)}"
                 if unit_bad else ""))
    # A listed suite this tree's ON build doesn't define is named, never silently dropped.
    unit_record["absent"] = list(selection.get("absent") or [])
    if unit_record["missed"]:
        print(f"WEB-HOST UNIT SUITES: MISSED by the label (on the kit list, defined here): "
              f"{', '.join(unit_record['missed'])}")
    record["web_host_unit"] = unit_record
    write_json(out / "web.json", record)
    passed = len(names) - len(not_passed)
    listed = ", ".join(name + " " + record["statuses"][name] for name in not_passed)
    print(f"\nWEB-RUNTIME: {passed} of {len(names)} page suite(s) passed as a standard user"
          + (f"; not passed: {listed}" if not_passed else ""))
    unit_ok = (all(status == "Passed" for status in unit_record["statuses"].values())
               and not unit_record["missed"])
    return 0 if record["exit"] == 0 and not not_passed and names and unit_ok else 1


def run_repeat(index: int, out: Path) -> int:
    entry = load_spec()["repeat"][index]
    names = entry["tests"]
    regex = "^(" + "|".join(names) + ")$"
    record = {"index": index, "tests": names, "count": entry["count"], "jobs": entry["jobs"],
              "web": entry["web"], "verdict": "FAILED", "reason": "", "statuses": {}, "exit": None,
              "build_exit": None, "results": {}}

    def finish(reason: str = "") -> int:
        if reason:
            record["reason"] = reason
        write_json(out / "repeat.json", record)
        print(f"\nREPEAT {', '.join(names)} x{entry['count']}: {record['verdict']} -- {record['reason']}")
        return 0 if record["verdict"] == "PASSED" else 1

    plan_path = Path("build") / "ciproof-repeat-plan.json"
    code = subprocess.run(
        ["pwsh", "-NoProfile", "-NonInteractive", "-File", str(KIT / "plan_ci_build_shards.ps1"),
         "-BuildDir", "build", "-ShardCount", "1", "-ShardIndex", "0", "-LabelRegex", ".",
         "-TestRegex", regex, "-SelectedTestsOnly", "-OutFile", str(plan_path)], check=False).returncode
    if code != 0 or not plan_path.is_file():
        return finish(f"NOT RUN: the planner found no registered test for {regex} (exit {code})")
    plan = json.loads(read_text(plan_path))
    missing = [name for name in names if name not in plan["selected_tests"]]
    if missing:
        return finish(f"NOT RUN: not a registered ctest test: {', '.join(missing)}")
    # Every test ctest will run for this regex: a required fixture's executable too.
    targets = sorted({target for name in plan["selected_tests"] for target in plan["test_targets"][name]})
    if targets:
        record["build_exit"] = run_logged(
            ["msbuild", "build/SAK_Utility.sln", "/m", "/nologo", "/verbosity:minimal",
             "/p:Configuration=Release", "/p:Platform=x64", "/t:" + ";".join(targets)], out / "repeat-build.log")
        print(f"BUILD EXIT: {record['build_exit']}")
        if record["build_exit"] != 0:
            return finish(f"BUILD FAILED (exit {record['build_exit']})")
    started = time.time()
    log = out / "repeat-ctest.log"
    record["exit"] = unelevated_ctest(["-j", str(entry["jobs"]), "-R", regex,
                                       "--repeat", f"until-fail:{entry['count']}"], log)
    record["seconds"] = round(time.time() - started)
    print(f"CTEST EXIT: {record['exit']}")
    text = read_text(log)
    statuses = ctest_statuses(text)
    record["statuses"] = {name: statuses.get(name, "not run") for name in names}
    record["results"] = keep_results(names, started, out)
    summary = re.search(r"^\d+% tests passed, \d+ tests failed out of \d+", text, re.MULTILINE)
    record["summary"] = summary.group(0) if summary else ""
    bad = {name: status for name, status in record["statuses"].items() if status != "Passed"}
    if record["exit"] == 0 and not bad:
        record["verdict"] = "PASSED"
        return finish(f"{entry['count']} run(s) each, no failure ({record['seconds']} s, ctest -j {entry['jobs']})")
    return finish("a run failed before the count was reached: "
                  + (", ".join(f"{name} {status}" for name, status in bad.items()) or f"ctest exit {record['exit']}"))


def main() -> int:
    try:
        sys.stdout.reconfigure(line_buffering=True, errors="replace")
    except (AttributeError, ValueError):
        pass
    out = part_dir()
    if sys.argv[1] == "web":
        return run_web(out)
    if sys.argv[1] == "repeat":
        return run_repeat(int(sys.argv[2]), out)
    print("usage: ctest_run.py web | repeat <index>")
    return 2


if __name__ == "__main__":
    sys.exit(main())
