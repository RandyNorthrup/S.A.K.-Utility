#!/usr/bin/env python3
"""Lane proof kit, result job: one proof.json for the whole run, and the run's verdict.

Reads the job results (NEEDS = toJSON(needs)), every job's part artifact (tree check, the tree
steps it ran, drill and tidy records) under --parts, and the shard logs under --shards. The run
passes only when everything the spec asked for passed; whatever the spec left out is listed under
"not_covered", so a partial run cannot be read as a full proof.

Usage: result.py --parts <dir> --shards <dir> --out <dir>
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import KIT_VERSION, control_check, ctest_statuses, parse_qt, read_text, write_json  # noqa: E402


def load(path: Path, default=None):
    try:
        return json.loads(read_text(path))
    except (OSError, ValueError):
        return default


def job_timings() -> list[dict]:
    token = os.environ.get("GH_TOKEN", "")
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    run = os.environ.get("GITHUB_RUN_ID", "")
    if not (token and repo and run):
        return []
    jobs: list[dict] = []
    try:
        for page in range(1, 6):
            request = urllib.request.Request(
                f"https://api.github.com/repos/{repo}/actions/runs/{run}/jobs?per_page=100&page={page}",
                headers={"Authorization": f"Bearer {token}", "Accept": "application/vnd.github+json"})
            with urllib.request.urlopen(request, timeout=30) as response:
                batch = json.load(response).get("jobs", [])
            jobs += [{"name": j["name"], "conclusion": j.get("conclusion"), "started_at": j.get("started_at"),
                      "completed_at": j.get("completed_at"), "url": j.get("html_url")} for j in batch]
            if len(batch) < 100:
                break
    except Exception as error:  # timings are a convenience; the verdict never depends on them
        print(f"note: job timings not read: {error}")
    return jobs


def unflatten(root: Path, marker: str, name_of) -> None:
    """actions/download-artifact puts each artifact in a folder of its own name, EXCEPT when the
    pattern matched exactly one artifact: then its files land directly in the target folder. Move
    such a lone artifact into the folder it would have had, so one shard or one record reads like
    several."""
    if not root.is_dir() or not (root / marker).is_file():
        return
    name = name_of(load(root / marker, {}) or {})
    target = root / name
    entries = [entry for entry in root.iterdir() if entry.name != name]
    target.mkdir(exist_ok=True)
    for entry in entries:
        entry.rename(target / entry.name)
    print(f"lone artifact in {root.name}: moved into {name}")


def part_name(record: dict) -> str:
    job = str(record.get("job", "plan"))
    if job.startswith("drillbatch-"):
        return f"proof-drillbatch-{int(job.split('-', 1)[1]):03d}"
    return f"proof-part-{job}"


def shard_statuses(part_folder: Path) -> dict[str, str]:
    """Test name -> ctest's status, read from the output of the tree's own steps in one shard.
    (ctest's LastTest.log is no record: the tree's registration step overwrites it.)"""
    statuses: dict[str, str] = {}
    steps = part_folder / "steps"
    for path in sorted(steps.glob("*.log")) if steps.is_dir() else []:
        for name, status in ctest_statuses(read_text(path)).items():
            if statuses.get(name, "Passed") == "Passed":
                statuses[name] = status
    return statuses


def main() -> int:
    try:
        sys.stdout.reconfigure(errors="replace")
    except (AttributeError, ValueError):
        pass
    parser = argparse.ArgumentParser()
    parser.add_argument("--parts", required=True)
    parser.add_argument("--shards", required=True)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()
    parts_root, shards_root, out = Path(args.parts), Path(args.shards), Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    unflatten(parts_root, "tree.json", part_name)
    unflatten(shards_root, "ci-plan.json", lambda plan: f"t2-shard-{int(plan.get('shard_index', 0))}")
    needs = json.loads(os.environ.get("NEEDS") or "{}")
    results = {name: (needs.get(name) or {}).get("result", "missing")
               for name in ("plan", "static", "base", "test", "drill", "tidy", "web-base", "web-test", "repeat",
                            "hooks")}
    # Fail-fast (kit v4.6): a stop job runs only when its gate job failed with fail_fast on; it then
    # cancels the run. Its result is "success" or "cancelled" (the cancel can reach it first).
    # Only a stop job whose gate job FAILED names that gate: once the run is canceled, the other
    # stop jobs read "cancelled" too, and their gates were canceled, not failed (run 46799146598).
    stop_jobs = {"stop-static": ("static", "static gates"), "stop-hooks": ("hooks", "T1 commit hooks"),
                 "stop-tidy": ("tidy", "clang-tidy ratchet")}
    stopped_by = [label for name, (gate, label) in stop_jobs.items()
                  if (needs.get(name) or {}).get("result", "skipped") not in ("skipped", "missing")
                  and (needs.get(gate) or {}).get("result") == "failure"]
    # A shard whose BUILD failed (kit v4.6.2): its marker proof-stop-build-<n>/stop.json, named
    # only when the stop-build job ran (fail-fast on).
    build_stops = []
    if (needs.get("stop-build") or {}).get("result", "skipped") not in ("skipped", "missing"):
        for marker in sorted(Path(args.parts).glob("proof-stop-build-*/stop.json")):
            try:
                build_stops.append(json.loads(marker.read_text(encoding="utf-8")))
            except ValueError:
                continue
    stopped_by += [f"build failed in shard {b.get('shard')}: {b.get('first_error', '')}" for b in build_stops]
    plan_outputs = (needs.get("plan") or {}).get("outputs") or {}
    spec = json.loads(plan_outputs["spec"]) if plan_outputs.get("spec") else None
    expected_tree = os.environ.get("CIPROOF_TREE", "")
    server = os.environ.get("GITHUB_SERVER_URL", "https://github.com")
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    run_id = os.environ.get("GITHUB_RUN_ID", "")
    proof: dict = {
        "schema": "sak-lane-proof 1",
        "kit": {"version": KIT_VERSION, "runner_ref": os.environ.get("GITHUB_REF_NAME", ""),
                "runner_sha": os.environ.get("GITHUB_SHA", "")},
        "lane": os.environ.get("CIPROOF_LANE", ""),
        "tree": expected_tree,
        "snapshot": os.environ.get("CIPROOF_SNAPSHOT", ""),
        "run_id": run_id,
        "run_attempt": os.environ.get("GITHUB_RUN_ATTEMPT", ""),
        "run_url": f"{server}/{repo}/actions/runs/{run_id}",
        "jobs": results,
        "spec": spec,
        "drills": [],
        "tidy": {"requested": False},
        "web": {"requested": False},
        "repeat": [],
    }
    required: list[dict] = []
    not_covered: list[str] = ["live AI keys and anything certification needs: test PC"]

    def require(name: str, ok: bool, detail: str = "") -> None:
        required.append({"name": name, "ok": bool(ok), "detail": detail})

    require("plan: inputs, spec, drill anchors, the tree's workflow", results["plan"] == "success",
            f"job result {results['plan']}")

    # Every job that touched the tree recorded the tree it verified.
    checks = []
    for folder in sorted(parts_root.glob("*")) if parts_root.is_dir() else []:
        record = load(folder / "tree.json")
        if record:
            checks.append({"job": record.get("job"), "tree": record.get("tree"),
                           "snapshot": record.get("snapshot"), "artifact": folder.name})
    own = load(Path(os.environ.get("CIPROOF_PART_DIR", ".")) / "tree.json")
    if own:
        checks.append({"job": own.get("job"), "tree": own.get("tree"), "snapshot": own.get("snapshot"),
                       "artifact": "proof"})
    proof["tree_checks"] = checks
    tree_ok = bool(checks) and all(c["tree"] == expected_tree for c in checks)
    proof["tree_verified"] = tree_ok
    require("tree verified by the workflow in every job", tree_ok,
            f"{len(checks)} job(s) checked out the snapshot and found tree {expected_tree}" if tree_ok
            else f"{len(checks)} tree record(s); expected {expected_tree}")

    if spec is None:
        proof.update({"required": required, "not_covered": not_covered, "verdict": "FAIL"})
        write_json(out / "proof.json", proof)
        print("VERDICT: FAIL (the plan job gave no spec)")
        return 1

    mode = spec["tests"]["mode"]
    # One plain label for the Proof section: what the suites part of this run is.
    if mode == "full" and not spec["tests"].get("exclude") and not spec["tests"].get("labels"):
        proof["coverage"] = "full T2"
    elif mode == "full" and spec["tests"].get("labels"):
        proof["coverage"] = "the suites of labels " + spec["tests"]["labels"] + ", not T2"
    elif mode == "full":
        proof["coverage"] = "T2 without the excluded suites, not T2"
    elif mode == "regex":
        proof["coverage"] = "area suites, not T2"
    else:
        proof["coverage"] = "no suites"

    def tree_steps(folder: str) -> list[dict]:
        steps = []
        for group in load(parts_root / folder / "tree-steps.json", []) or []:
            for step in group["steps"]:
                if not step["note"].startswith("handled by the kit"):
                    steps.append({"name": step["name"], "outcome": step["outcome"],
                                  "seconds": step["seconds"], "label": group["label"]})
        return steps

    # Static gates
    if spec["static"]:
        gates = tree_steps("proof-part-static")
        proof["static_gates"] = gates
        failed = [g["name"] for g in gates if g["outcome"] != "success"]
        require("static gates (the tree's own whole-tree list)",
                results["static"] == "success" and bool(gates) and not failed,
                f"{len(gates)} gate(s), failed: {', '.join(failed) or 'none'}; job {results['static']}")
    else:
        not_covered.append("whole-tree static gates (spec static: false)")

    # The tree's commit-stage hooks over the commit's changed files (kit v4.5)
    if spec.get("hooks"):
        record = load(parts_root / "proof-part-hooks" / "hooks.json") or {}
        hook_rows = record.get("hooks") or []
        failed = record.get("failed") or [h["id"] for h in hook_rows if h.get("outcome") == "FAILED"]
        proof["hooks"] = {"requested": True, "files": len(spec["hooks"]["files"]),
                          "missing_files": record.get("missing_files") or [], "hooks": hook_rows,
                          "failed": failed, "not_run": record.get("not_run") or {},
                          "kitcheck": record.get("kitcheck")}
        ran = [h for h in hook_rows if h.get("outcome") != "not run"]
        require("T1 commit hooks (the tree's .pre-commit-config.yaml) over the commit's changed files",
                results["hooks"] == "success" and bool(ran) and not failed,
                f"{len(ran)} hook(s) over {len(spec['hooks']['files'])} file(s); failed: "
                f"{', '.join(failed) or 'none'}; not run: {', '.join(record.get('not_run') or {}) or 'none'}; "
                f"job {results['hooks']}")
    else:
        proof["hooks"] = {"requested": False}
        not_covered.append("T1 commit hooks over the commit's changed files (no hooks part in the spec; "
                           "run them before committing)")

    # Build and tests
    shard_dirs = sorted(shards_root.glob("t2-shard-*"), key=lambda p: int(p.name.rsplit("-", 1)[1]))         if shards_root.is_dir() else []
    result_files: dict[str, str] = {}
    statuses: dict[str, str] = {}
    if mode == "none":
        not_covered.append("build and suites (spec tests: none)")
    else:
        base_used = [load(folder / "base-used.json") for folder in sorted(parts_root.glob("proof-*"))]
        base_used = [b for b in base_used if b]
        reused = spec["base_run"] != "" and results["base"] == "skipped"
        base_ok = (results["base"] == "success" or reused) and \
            all(b.get("tree") == expected_tree for b in base_used)
        proof["build"] = {"base": results["base"], "reused_from_run": spec["base_run"] or None,
                          "base_run_ids": sorted({str(b.get("run_id")) for b in base_used}),
                          "base_part": load(parts_root / "proof-part-base" / "base.json")}
        require("base set built once from this tree", base_ok,
                ("reused from run " + spec["base_run"]) if reused else f"job {results['base']}")

        planned: list[str] = []
        totals = {"passed": 0, "failed": 0, "skipped": 0, "blacklisted": 0, "files": 0}
        shard_rows = []
        for folder in shard_dirs:
            plan = load(folder / "ci-plan.json", {}) or {}
            names = list(plan.get("tests") or [])
            planned += names
            shard_status = shard_statuses(parts_root / folder.name.replace("t2-shard-", "proof-part-test-"))
            statuses.update(shard_status)
            for path in sorted((folder / "test_results").glob("*.txt")) \
                    if (folder / "test_results").is_dir() else []:
                text = read_text(path)
                result_files[path.stem] = text
                parsed = parse_qt(text)
                if parsed["totals"]:
                    totals["files"] += 1
                    for key in ("passed", "failed", "skipped", "blacklisted"):
                        totals[key] += parsed["totals"][key]
            shard_rows.append({"shard": folder.name, "planned": len(names),
                               "passed": sum(1 for n in names if shard_status.get(n) == "Passed")})
        steps_by_shard = {}
        for folder in sorted(parts_root.glob("proof-part-test-*")):
            steps = tree_steps(folder.name)
            steps_by_shard[folder.name] = [s for s in steps if s["outcome"] == "failure"]
        failed_steps = {k: [s["name"] for s in v] for k, v in steps_by_shard.items() if v}
        not_passed = sorted(n for n in planned if statuses.get(n) != "Passed")
        proof["tests"] = {
            "mode": mode, "regex": spec["tests"]["regex"], "labels": spec["tests"]["labels"] or "the tree's T2 labels",
            "shards": len(shard_dirs), "planned": len(planned),
            "passed": sum(1 for n in planned if statuses.get(n) == "Passed"),
            "not_passed": {n: statuses.get(n, "not run") for n in not_passed},
            "qt_totals": totals, "per_shard": shard_rows, "failed_tree_steps": failed_steps,
        }
        # Kit v4.8.1: a shard job failed only by the network gate (fail mode) is the gate's finding, named
        # in the network requirement; the suites themselves passed.
        gate_failed = any(json.loads(p.read_text(encoding="utf-8-sig")).get("mode") == "fail"
                          and json.loads(p.read_text(encoding="utf-8-sig")).get("findings")
                          for p in Path(args.parts).glob("proof-part-test-*/netgate.json"))
        job_ok = results["test"] == "success" or (gate_failed and not not_passed and not failed_steps)
        require("suites: every planned test passed in every shard",
                job_ok and bool(planned) and not not_passed and not failed_steps,
                f"{proof['tests']['passed']} of {len(planned)} ctest tests passed over {len(shard_dirs)} shard(s); "
                + (f"job {results['test']}" if not (gate_failed and results["test"] != "success")
                   else "job failed by the network gate (see the network requirement)")
                + (f"; not passed: {', '.join(not_passed[:20])}" if not_passed else "")
                + (f"; failed steps: {failed_steps}" if failed_steps else ""))
        # Kit v4.10, rule 38: each source-scanning rule suite a regex run added, and its status.
        rule_suites = list(spec["tests"].get("rule_suites") or [])
        if rule_suites:
            proof["tests"]["rule_suites"] = {n: (statuses.get(n, "not run") if n in planned
                                                else "not selected") for n in rule_suites}
            unselected = [n for n in rule_suites if n not in planned]
            if unselected:
                not_covered.append("rule 38 suites this tree's T2 did not select (not in the tree, or "
                                   "outside its labels or -E): " + ", ".join(unselected))
        excluded = spec["tests"].get("exclude", "")
        proof["tests"]["exclude"] = excluded
        if excluded:
            not_covered.append(f"tests the spec excluded (ctest -E {excluded}); with an exclusion the "
                               f"run is not T2 and the T2 audit is not run")
        labels = spec["tests"].get("labels", "")
        if labels:
            not_covered.append(f"tests outside the spec's labels (ctest -L {labels}); with a label filter "
                               f"the run is not T2 and the T2 audit is not run")
        if mode == "full" and not excluded and not labels:
            audit = load(Path(os.environ.get("CIPROOF_PART_DIR", ".")) / "tree-steps.json", []) or []
            audit_steps = [s for group in audit for s in group["steps"]
                           if not s["note"].startswith("handled by the kit")]
            proof["t2_audit"] = [{"name": s["name"], "outcome": s["outcome"]} for s in audit_steps]
            bad = [s["name"] for s in audit_steps if s["outcome"] != "success"]
            require("T2 audit (one plan over all shards, must-run-elevated proofs, skip audit)",
                    bool(audit_steps) and not bad,
                    f"{len(audit_steps)} step(s), failed or skipped: {', '.join(bad) or 'none'}")
        elif mode != "full":
            not_covered.append("full T2: only the tests the regex selects ran, and only their "
                               "executables were built (no T2 skip audit)")

    # Page suites, in the web-host build
    web = spec.get("web")
    if web:
        record = load(parts_root / "proof-part-web-test" / "web.json") or {}
        planned_web = list(record.get("planned") or [])
        web_statuses = record.get("statuses") or {}
        results_dir = parts_root / "proof-part-web-test" / "results"
        for path in sorted(results_dir.glob("*.txt")) if results_dir.is_dir() else []:
            result_files[path.stem] = read_text(path)
        statuses.update(web_statuses)
        bad = {name: status for name, status in web_statuses.items() if status != "Passed"}
        proof["web"] = {"requested": True, "regex": web["regex"] or "the whole web-runtime label",
                        "base": results["web-base"], "planned": len(planned_web),
                        "passed": sum(1 for name in planned_web if web_statuses.get(name) == "Passed"),
                        "not_passed": bad, "elevated_rerun": record.get("elevated_rerun"),
                        "results": record.get("results") or {},
                        "base_part": load(parts_root / "proof-part-web-base" / "base.json")}
        reused = spec["base_run"] != "" and results["web-base"] == "skipped"
        require("web-host base set built once from this tree (SAK_WEB_HOST=ON)",
                results["web-base"] == "success" or reused,
                ("reused from run " + spec["base_run"]) if reused else f"job {results['web-base']}")
        unit_record = record.get("web_host_unit") or {}
        unit_planned = list(unit_record.get("planned") or [])
        unit_statuses = unit_record.get("statuses") or {}
        unit_missed = list(unit_record.get("missed") or [])
        unit_failed = any(unit_statuses.get(name) != "Passed" for name in unit_planned) or bool(unit_missed)
        job_ok = results["web-test"] == "success" or (results["web-test"] == "failure" and unit_failed)
        require("page suites (label web-runtime), standard-user token",
                bool(planned_web) and not bad and job_ok,
                f"{proof['web']['passed']} of {len(planned_web)} passed; job {results['web-test']}"
                + (f"; not passed: {bad}" if bad else ""))
        # Kit v4.9: each web-host unit suite (ON build) is its own requirement.
        proof["web"]["web_host_unit"] = {"planned": len(unit_planned), "statuses": unit_statuses,
                                         "results": unit_record.get("results") or {},
                                         "absent": unit_record.get("absent") or [],
                                         "selected_by": unit_record.get("selected_by") or "kit list",
                                         "missed": unit_missed, "extra": unit_record.get("extra") or []}
        for name in unit_planned:
            status = unit_statuses.get(name, "not run")
            fails = ((unit_record.get("results") or {}).get(name) or {}).get("fail_lines") or []
            require(f"web-host unit suites (ON build): {name}", status == "Passed",
                    status + (f"; {fails[0]}" if fails else ""))
        # Kit v4.9.1: in label mode, every kit-list suite this build defines must carry the label.
        if unit_record.get("selected_by") == "label":
            require("web-host unit suites (ON build): the web-host-unit label covers the kit's list",
                    not unit_missed,
                    ("missed: " + ", ".join(unit_missed)) if unit_missed
                    else f"selected by label: {len(unit_planned)} suite(s)"
                    + (f"; beyond the kit's list: {', '.join(unit_record.get('extra') or [])}"
                       if unit_record.get("extra") else ""))
        if not unit_planned:
            not_covered.append("web-host unit suites (ON build): none planned (kit before v4.9, or none in this tree)")
        elif unit_record.get("absent"):
            not_covered.append("web-host unit suites (ON build) on the kit list but not in this tree: "
                               + ", ".join(unit_record["absent"]))
    else:
        proof["web"] = {"requested": False}
        not_covered.insert(0, "page and web-runtime suites (no web part in the spec; the T2 build has "
                              "the web host off)")

    # Repeats
    repeats_out = []
    for index, entry in enumerate(spec.get("repeat") or []):
        record = load(parts_root / f"proof-part-repeat-{index}" / "repeat.json")
        item = {"tests": entry["tests"], "count": entry["count"], "jobs": entry["jobs"], "web": entry["web"],
                "verdict": record["verdict"] if record else "NOT RUN",
                "reason": record["reason"] if record else "the repeat job left no record",
                "summary": record.get("summary", "") if record else "",
                "results": record.get("results", {}) if record else {}}
        repeats_out.append(item)
        require(f"repeat {', '.join(entry['tests'])} x{entry['count']}", item["verdict"] == "PASSED",
                f"{item['verdict']}: {item['reason']}")
    proof["repeat"] = repeats_out

    # Drills
    drills_out = []
    for index, drill in enumerate(spec["drills"]):
        found = sorted(parts_root.glob(f"proof-drillbatch-*/drill-{index:03d}.json"))
        record = load(found[0]) if found else None
        batch = (load(found[0].parent / "batch.json") or {}) if found else {}
        control = control_check(drill, {name: result_files.get(name) for name in drill["tests"]},
                                {name for name, status in statuses.items() if status == "Passed"})
        entry = {"id": drill["id"], "tests": drill["tests"], "expect": drill["expect"],
                 "files": [e["file"] for e in drill["edits"]],
                 "verdict": record["verdict"] if record else "NOT RUN",
                 "reason": record["reason"] if record else "the drill job left no record",
                 "fail_lines": record["fail_lines"] if record else [],
                 "failed_functions": record["failed_functions"] if record else [],
                 "build_exit": record.get("build_exit") if record else None,
                 "build_skipped": record.get("build_skipped") if record else None,
                 "ctest_exit": record.get("ctest_exit") if record else None,
                 "restored": record.get("restored") if record else None,
                 "tree_clean_after": record.get("restored_clean") if record else None,
                 "batch": batch.get("batch"),
                 "batch_guards": {"opening": (batch.get("opening_guard") or {}).get("ok"),
                                  "closing": (batch.get("closing_guard") or {}).get("ok")},
                 "control": control}
        drills_out.append(entry)
        require(f"drill {drill['id']}: RED on the mutant, green unmutated",
                entry["verdict"] == "RED" and control["ok"],
                (entry["fail_lines"][0] if entry["verdict"] == "RED" and entry["fail_lines"]
                 else f"{entry['verdict']}: {entry['reason']}")
                + ("" if control["ok"] else f"; control: {control['reason']}"))
    proof["drills"] = drills_out
    if spec["drills"]:
        require("drill jobs", results["drill"] == "success", f"job {results['drill']}")
    else:
        not_covered.append("break-every-fix drills (none in the spec)")

    # Tidy
    if spec["tidy"]:
        parts = [load(folder / "tidy.json") for folder in sorted(parts_root.glob("proof-part-tidy-*"))]
        parts = [p for p in parts if p]

        def total(key: str):
            values = [p[key] for p in parts if p.get(key) is not None]
            return sum(values) if values else None

        baseline = next((p["baseline"] for p in parts if p.get("baseline")), None)
        proof["tidy"] = {
            "requested": True, "files": len(spec["tidy"]["files"]), "parts": spec["tidy"]["shards"],
            "exits": [p["exit"] for p in parts], "new": total("new"), "stale": total("stale"),
            "findings": total("findings"), "translation_units": total("translation_units"),
            "baseline_total": next((p["baseline_total"] for p in parts if p.get("baseline_total") is not None), None),
            "update_baseline": spec["tidy"]["update_baseline"],
            "lowered": next((p["lowered"] for p in parts if p.get("lowered")), None),
            "baseline": baseline, "summary": [line for p in parts for line in p["summary"]][:80],
        }
        tidy_ok = results["tidy"] == "success" and len(parts) == spec["tidy"]["shards"] and \
            all(p["exit"] == 0 for p in parts)
        require("clang-tidy ratchet, changed mode over the spec's files: zero new findings", tidy_ok,
                f"{proof['tidy']['new']} new, {proof['tidy']['stale']} fixed-but-baselined, "
                f"{proof['tidy']['findings']} finding(s) over {proof['tidy']['translation_units']} unit(s), "
                f"baseline total {proof['tidy']['baseline_total']}; job {results['tidy']}")
    else:
        proof["tidy"] = {"requested": False}
        not_covered.append("clang-tidy ratchet (no tidy files in the spec)")

    # Every job the run canceled, by its own name (kit v4.6.3): the job API gives each matrix job
    # (shard 0, drill 2 of 4, ...) its own conclusion, where needs gives one result per job type,
    # so a canceled shard beside a failed one was not named. Stop jobs are left out: once the
    # run is canceled they read "cancelled" too. Falls back to needs when the API is not read.
    timings = job_timings()
    if timings:
        cancelled = [j["name"] for j in timings
                     if j.get("conclusion") == "cancelled" and not j["name"].startswith("stop early")]
    else:
        cancelled = sorted(name for name, result in results.items() if result == "cancelled")
    proof["cancelled_jobs"] = cancelled
    if stopped_by:
        gates = [s for s in stopped_by if not s.startswith("build failed")]
        builds = [s for s in stopped_by if s.startswith("build failed")]
        proof["stopped_early"] = "stopped early: " + "; ".join(
            ([" and ".join(gates) + " failed"] if gates else []) + builds)
        if build_stops:
            proof["build_failures"] = build_stops
        not_covered.append(proof["stopped_early"] + "; " + (
            "the run canceled: " + ", ".join(cancelled) if cancelled
            else "no other job was still running to cancel") + "; rerun after the fix")
    # Network gate (kit v4.8): no unit or page test may reach a non-loopback host.
    netgates = []
    for record_path in sorted(Path(args.parts).glob("proof-part-*/netgate.json")):
        try:
            netgates.append(json.loads(record_path.read_text(encoding="utf-8-sig")))
        except ValueError:
            continue
    # Network gate (kit v4.8): no unit or page test may reach a non-loopback host. Report-only mode:
    # attempts are named (requirement marked report-only, and not_covered) but do not fail the run. A
    # gate that did not arm fails the run in either mode: that is a kit fault, not a tree finding.
    if netgates:
        armed = [g for g in netgates if g.get("armed")]
        # Kit v4.10: a job of script tests only has no program to block. Passes, named below.
        script_only = [g for g in netgates if not g.get("armed") and g.get("nothing_to_arm")
                       and g.get("script_tests")]
        unarmed = [g for g in netgates if not g.get("armed") and g not in script_only]
        found = [f for g in armed for f in g.get("findings", [])]
        mode = "fail" if any(g.get("mode") == "fail" for g in armed) else "report"
        proof["network_gate"] = {"mode": mode, "jobs": len(netgates), "armed": len(armed),
                                 "programs": sum(int(g.get("programs", 0)) for g in armed),
                                 "exempt": sorted({t for g in armed for t in g.get("exempt", [])}),
                                 "script_tests_not_covered": sorted({t for g in armed + script_only
                                                                      for t in g.get("script_tests", [])}),
                                 "nothing_to_arm": {g.get("job", "?"): list(g.get("script_tests", []))
                                                    for g in script_only},
                                 "findings": found,
                                 "not_armed": {g.get("job", "?"): g.get("reason", "") for g in unarmed}}
        lines = [f"test {f['test']} tried {f['address']}:{f['port']} (blocked)" for f in found]
        summary = f"{len(armed)} job(s) armed, {proof['network_gate']['programs']} program(s) blocked outbound"
        if script_only:
            summary += f", {len(script_only)} job(s) of script tests only with nothing to arm"
        for g in script_only:
            not_covered.append(f"network gate: nothing to arm in {g.get('job', '?')}: script tests only, "
                               f"not covered: {', '.join(g['script_tests'])}")
        if mode == "report":
            require("network (report-only): no unit or page test reached a non-loopback host", True,
                    (f"REPORT-ONLY, {len(found)} blocked attempt(s): " + "; ".join(lines[:20])) if found
                    else f"{summary}, no attempt")
            by_test = {}
            for f in found:
                by_test.setdefault(f["test"], []).append(f"{f['address']}:{f['port']}")
            for test, where in sorted(by_test.items()):
                not_covered.append(f"network gate (report-only): test {test} tried {len(where)} non-loopback "
                                   f"address(es), blocked: {', '.join(where[:10])}"
                                   + (f" and {len(where) - 10} more" if len(where) > 10 else ""))
        else:
            require("network: no unit or page test reached a non-loopback host", not found,
                    "; ".join(lines[:20]) or f"{summary}, no attempt")
        for g in unarmed:   # fail closed in both modes
            require(f"network gate armed in {g.get('job', '?')}", False,
                    f"network gate not armed: {g.get('reason', '')}")
    elif spec["tests"]["mode"] != "none":
        not_covered.append("network gate (no job record; kit before v4.8)")
    proof["required"] = required
    proof["not_covered"] = not_covered
    proof["verdict"] = "PASS" if all(item["ok"] for item in required) else "FAIL"
    proof["job_timings"] = timings
    write_json(out / "proof.json", proof)

    lines = [f"LANE PROOF {proof['verdict']}: lane {proof['lane']}, tree {proof['tree']}",
             f"suites: {proof.get('coverage', 'no suites')}",
             f"run: {proof['run_url']}", ""]
    if proof.get("stopped_early"):
        lines[-1:-1] = [proof["stopped_early"]]
    for item in required:
        lines.append(f"  [{'ok' if item['ok'] else 'FAILED'}] {item['name']}: {item['detail']}")
    lines.append("")
    lines.append("not covered by this run:")
    lines += [f"  - {item}" for item in not_covered]
    print("\n".join(lines))
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as handle:
            handle.write("```\n" + "\n".join(lines) + "\n```\n")
    return 0 if proof["verdict"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
