#!/usr/bin/env python3
"""Lane proof kit, one drill job: plant ONE mutant in the unpacked base build's tree, rebuild only
what the named test runs, run that test as T2 runs it (standard-user token), and give a verdict.

RED only when the build succeeded, the test executable is newer than the plant, ctest ran the test
to an ordinary failure, and the test's own result file (written during this run) has a FAIL! line
for the expected function. A find that is not there exactly once, a build failure, a stale
executable, a crash, a timeout, a hardware-guard hit or a FAIL! somewhere else is a FAILED drill,
never RED. The unmutated control is the test shard of the same run, from the same base build.

Exit 0 only for RED. cwd = the tree. Usage: drill.py <index into the spec's drills>
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import (SOURCE_SUFFIXES, apply_edit, drill_verdict, load_spec, part_dir, read_text,  # noqa: E402
                    write_json)

KIT = Path(__file__).resolve().parent


def run_logged(command: list[str], log: Path, env: dict | None = None) -> int:
    """Runs a command, copying its output to the job log and to a file."""
    with open(log, "w", encoding="utf-8", errors="replace") as handle:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        assert process.stdout is not None
        for raw in process.stdout:
            line = raw.decode("utf-8", errors="replace")
            sys.stdout.write(line)
            handle.write(line)
        return process.wait()


def main() -> int:
    try:
        sys.stdout.reconfigure(line_buffering=True)
    except (AttributeError, ValueError):
        pass
    index = int(sys.argv[1])
    spec = load_spec()
    drill = spec["drills"][index]
    root = Path.cwd()
    out = part_dir()
    record = {"index": index, "id": drill["id"], "tests": drill["tests"], "expect": drill["expect"],
              "edits": [{"file": e["file"]} for e in drill["edits"]], "verdict": "NOT RED", "reason": "",
              "fail_lines": [], "failed_functions": [], "build_exit": None, "ctest_exit": None,
              "targets": [], "fresh": {}, "restored_clean": None, "seconds": {}}

    def finish(reason: str = "") -> int:
        if reason:
            record["reason"] = reason
        write_json(out / "drill.json", record)
        mark = "RED" if record["verdict"] == "RED" else "NOT RED"
        print(f"\nDRILL {drill['id']}: {mark} -- {record['reason']}")
        for line in record["fail_lines"]:
            print(f"  {line}")
        summary = os.environ.get("GITHUB_STEP_SUMMARY")
        if summary:
            with open(summary, "a", encoding="utf-8") as handle:
                handle.write(f"**Drill {drill['id']}: {mark}** -- {record['reason']}\n\n")
                for line in record["fail_lines"]:
                    handle.write(f"    {line}\n")
        return 0 if record["verdict"] == "RED" else 1

    # What the test runs, from the kit's planner over the configured tree.
    plan_path = root / "build" / "ciproof-drill-plan.json"
    regex = "^(" + "|".join(drill["tests"]) + ")$"
    code = subprocess.run(
        ["pwsh", "-NoProfile", "-NonInteractive", "-File", str(KIT / "plan_ci_build_shards.ps1"),
         "-BuildDir", "build", "-ShardCount", "1", "-ShardIndex", "0", "-LabelRegex", ".",
         "-TestRegex", regex, "-SelectedTestsOnly", "-OutFile", str(plan_path)], check=False).returncode
    if code != 0 or not plan_path.is_file():
        return finish(f"NOT RUN: the planner found no registered test for {regex} (exit {code})")
    plan = json.loads(read_text(plan_path))
    missing = [name for name in drill["tests"] if name not in plan["selected_tests"]]
    if missing:
        return finish(f"NOT RUN: not a registered ctest test: {', '.join(missing)}")
    known = set(plan["known_targets"])
    unknown = [target for target in drill["targets"] if target not in known]
    if unknown:
        return finish(f"NOT RUN: not a build target of this tree: {', '.join(unknown)}")
    # Every test ctest will run for this regex, not only the named ones: a page suite REQUIRES a
    # fixture test (test_web_engine_loadable), and ctest reports the suite as Not Run when the
    # fixture's executable was never built (run 46311259824).
    targets = sorted({t for name in plan["selected_tests"] for t in plan["test_targets"][name]}
                     | set(drill["targets"]))
    if not targets:
        return finish("NOT RUN: the test names no build target")
    record["targets"] = targets

    originals: list[tuple[Path, bytes]] = []
    planted_at = time.time()
    try:
        for edit in drill["edits"]:
            path, original, problem = apply_edit(root, edit)
            if problem:
                return finish(f"NOT RUN: {problem}")
            originals.append((path, original))
            print(f"mutant planted in {edit['file']}")
        time.sleep(2)   # so "newer than the plant" is unambiguous on a coarse clock
        planted_at = time.time() - 2
        if "regen" in drill:
            regen = [sys.executable, "scripts/web_bundle_manifest.py", drill["regen"]["bundle"]]
            if drill["regen"]["prefix"]:
                regen += ["--prefix", drill["regen"]["prefix"]]
            code = subprocess.run(regen, check=False).returncode
            if code != 0:
                return finish(f"NOT RUN: writing the bundle pins again exited {code}")
        subprocess.run(["git", "--no-pager", "diff", "--stat"], check=False)

        started = time.time()
        build_log = out / "drill-build.log"
        record["build_exit"] = run_logged(
            ["msbuild", "build/SAK_Utility.sln", "/m", "/nologo", "/verbosity:minimal",
             "/p:Configuration=Release", "/p:Platform=x64", "/t:" + ";".join(targets)], build_log)
        record["seconds"]["build"] = round(time.time() - started)
        print(f"BUILD EXIT: {record['build_exit']}")
        if record["build_exit"] != 0:
            errors = [line.strip() for line in read_text(build_log).splitlines() if ": error " in line][:5]
            record["build_errors"] = errors
            return finish(f"BUILD FAILED with the mutant planted (exit {record['build_exit']}): a mutant "
                          f"that does not compile proves nothing")
        compiled = any(e["file"].endswith(SOURCE_SUFFIXES) for e in drill["edits"])
        if compiled:
            named = [t for t in list(drill["tests"]) + list(drill["targets"])
                     if (root / "build" / "Release" / f"{t}.exe").is_file()]
            candidates = named or [t for t in targets if (root / "build" / "Release" / f"{t}.exe").is_file()]
            for target in candidates:
                exe = root / "build" / "Release" / f"{target}.exe"
                record["fresh"][target] = exe.stat().st_mtime > planted_at
            stale = [t for t, fresh in record["fresh"].items() if not fresh]
            if not candidates or (named and stale) or (not named and len(stale) == len(candidates)):
                return finish(f"STALE EXECUTABLE: not rebuilt after the plant: {', '.join(stale) or 'none found'}")

        results_dir = root / "build" / "test_results"
        for name in drill["tests"]:
            stale_result = results_dir / f"{name}.txt"
            if stale_result.is_file():
                stale_result.unlink()
        started = time.time()
        ctest_log = out / "drill-ctest.log"
        command = ("& scripts/invoke_unelevated.ps1 -FilePath ctest -- --interactive-debug-mode 0 "
                   "--test-dir build -C Release --output-on-failure --no-tests=error "
                   f"-R '{regex}'; exit $LASTEXITCODE")
        record["ctest_exit"] = run_logged(["pwsh", "-NoProfile", "-NonInteractive", "-Command", command],
                                          ctest_log)
        record["seconds"]["test"] = round(time.time() - started)
        print(f"CTEST EXIT: {record['ctest_exit']}")
        results: dict[str, str | None] = {}
        for name in drill["tests"]:
            path = results_dir / f"{name}.txt"
            if path.is_file() and path.stat().st_mtime >= started - 2:
                results[name] = read_text(path)
                (out / f"drill-results-{name}.txt").write_text(results[name], encoding="utf-8")
            else:
                results[name] = None
        verdict = drill_verdict(drill, read_text(ctest_log), results)
        record.update({key: verdict[key] for key in ("verdict", "reason", "fail_lines",
                                                     "failed_functions", "ctest", "totals")})
        if record["ctest_exit"] == 0 and record["verdict"] == "RED":
            record["verdict"] = "NOT RED"
            record["reason"] = "ctest exited 0"
        return finish()
    finally:
        for path, original in originals:
            with open(path, "wb") as handle:
                handle.write(original)
            os.utime(path, None)
        if "regen" in drill:
            subprocess.run(["git", "checkout", "--", drill["regen"]["bundle"]], check=False)
        status = subprocess.run(["git", "status", "--porcelain"], check=False, capture_output=True,
                                text=True).stdout.strip()
        record["restored_clean"] = status == ""
        if status:
            print(f"::warning::the tree is not clean after the restore: {status}")
        write_json(out / "drill.json", record)


if __name__ == "__main__":
    sys.exit(main())
