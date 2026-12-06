#!/usr/bin/env python3
"""Lane proof kit, plan job: checks the inputs, reads the spec in any lane's drill format, checks
every drill anchor against the tree (an exact find, exactly once), checks that the kit can
reproduce the tree's workflow steps, and writes the job outputs the other jobs are built from.

Runs twice: --check-inputs before the snapshot is checked out, and plain afterwards (cwd = tree).
"""

from __future__ import annotations

import json
import math
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import (DRILL_ID_RE, HEX40, KIT_VERSION, LANE_RE, PRODUCT_SOURCE_RE, RULE_SUITES,  # noqa: E402
                    RULE_SUITES_REGEX, TEST_NAME_RE,
                    SpecError, count_find, fit_line_endings, parse_expect, part_dir, write_json)

MAX_SPEC_CHARS = 30000   # the spec travels as one environment variable (Windows: 32767 characters)
MAX_DRILLS = 120
FULL_SHARDS = 8      # a lane's full run; INT's merge-tree runs ask for 12 ("shards": 12)
DRILL_BATCH = 6      # drills per drill job, one after another; "drill_batch": 1 is one job per drill
# ^(a|b)$, and ^name$ as the same as the bare name (kit v4.4).
CTEST_GROUP_RE = re.compile(r"^\^(?:\(([A-Za-z0-9_.+-]+(?:\|[A-Za-z0-9_.+-]+)*)\)|([A-Za-z0-9_.+-]+))\$$")


def fail(message: str) -> None:
    print(f"::error::LANE PROOF PLAN: {message}")
    sys.exit(1)


def check_inputs() -> None:
    snapshot = os.environ.get("CIPROOF_SNAPSHOT", "")
    tree = os.environ.get("CIPROOF_TREE", "")
    lane = os.environ.get("CIPROOF_LANE", "")
    if not HEX40.match(snapshot):
        fail("input 'snapshot' must be a full 40-character commit hash")
    if not HEX40.match(tree):
        fail("input 'tree' must be a full 40-character tree hash")
    if not LANE_RE.match(lane):
        fail("input 'lane' must be lower-case letters, digits and dashes")
    print(f"lane {lane}, snapshot {snapshot}, expected tree {tree}")


def as_list(value) -> list:
    if value is None:
        return []
    return list(value) if isinstance(value, list) else [value]


def test_names(value, where: str) -> list[str]:
    """Test names from a bare name, ^name$ or ^(a|b)$ (or a list of them). where names the spec
    field for the error, e.g. "repeat[0].tests"."""
    names: list[str] = []
    for item in as_list(value):
        text = str(item).strip()
        group = CTEST_GROUP_RE.match(text)
        if group:
            names += (group.group(1) or group.group(2)).split("|")
        elif TEST_NAME_RE.match(text):
            names.append(text)
        else:
            raise SpecError(f"{where}: use a bare ctest test name, ^name$ or ^(a|b)$, got {text!r}")
    return list(dict.fromkeys(names))


def normalize_drills(raw) -> list[dict]:
    """Takes H4's flat list ({id, file, find, replace, target, test, expect}), H6's report format
    ({id, edits[], targets[], ctest, red_contains[]}) and FLOWS' list of groups
    ({id, file, find, replace, target, exe, fn[, regen]}), or a mix."""
    flat: list[dict] = []

    def walk(item) -> None:
        if isinstance(item, list):
            for inner in item:
                walk(inner)
        elif isinstance(item, dict):
            flat.append(item)
        else:
            raise SpecError("drills must be objects, or lists of objects")

    walk(raw)
    drills = []
    seen = set()
    for position, raw_drill in enumerate(flat):
        drill_id = str(raw_drill.get("id", ""))
        if not DRILL_ID_RE.match(drill_id):
            raise SpecError(f"drills[{position}].id {drill_id!r}: letters, digits, dot, dash and underscore only")
        if drill_id in seen:
            raise SpecError(f"drills[{position}].id {drill_id}: used twice")
        seen.add(drill_id)
        edits = raw_drill.get("edits")
        if edits is None:
            edits = [{key: raw_drill.get(key) for key in ("file", "find", "replace")}]
        clean_edits = []
        for edit in as_list(edits):
            if not all(isinstance(edit.get(key), str) and edit.get(key) != "" for key in ("file", "find")) \
                    or not isinstance(edit.get("replace"), str):
                raise SpecError(f"drills[{position}] ({drill_id}): every edit needs file, find and replace strings")
            path = edit["file"].replace("\\", "/")
            if path.startswith("/") or ".." in path.split("/") or ":" in path:
                raise SpecError(f"drills[{position}] ({drill_id}): {edit['file']} is not a path inside the tree")
            clean_edits.append({"file": path, "find": edit["find"], "replace": edit["replace"]})
        tests = test_names(raw_drill.get("tests") or raw_drill.get("test") or raw_drill.get("ctest")
                           or raw_drill.get("exe"), f"drills[{position}] ({drill_id}).test")
        if not tests:
            raise SpecError(f"drills[{position}] ({drill_id}): no test named (test, tests, ctest or exe)")
        targets = [str(t) for t in as_list(raw_drill.get("targets") or raw_drill.get("target"))]
        for target in targets:
            if not TEST_NAME_RE.match(target):
                raise SpecError(f"drills[{position}] ({drill_id}): target {target!r} is not a build target name")
        expect = [str(e) for e in as_list(raw_drill.get("expect") or raw_drill.get("fn")
                                          or raw_drill.get("red_contains"))]
        if not expect or any(not e.strip() for e in expect):
            raise SpecError(f"drills[{position}] ({drill_id}): no expected function (expect, fn or red_contains)")
        drill = {"id": drill_id, "edits": clean_edits, "tests": tests, "targets": targets, "expect": expect,
                 "web": bool(raw_drill.get("web", False))}
        # For proving the kit itself, never for a lane's drill: after its restore this drill leaves
        # an untracked file in the tree, so the "tree is clean" check must stop the batch.
        if raw_drill.get("kitcheck") == "leave-dirty":
            drill["kitcheck"] = "leave-dirty"
        regen = raw_drill.get("regen")
        if regen:
            if not isinstance(regen, dict) or not isinstance(regen.get("bundle"), str):
                raise SpecError(f"drills[{position}] ({drill_id}): regen needs a bundle folder")
            drill["regen"] = {"bundle": regen["bundle"].replace("\\", "/"),
                              "prefix": str(regen.get("prefix", ""))}
        drills.append(drill)
    return drills


def normalize_repeat(raw) -> list[dict]:
    """repeat: run named tests N times and stop at the first failure (ctest --repeat until-fail:N).
    One entry or a list: {"tests": name | ^(a|b)$ | [names], "count": N, "jobs": J, "web": bool}."""
    entries = []
    for number, item in enumerate(as_list(raw)):
        if not isinstance(item, dict):
            raise SpecError(f"repeat[{number}]: an entry is an object: {{tests, count}}")
        tests = test_names(item.get("tests") or item.get("test") or item.get("ctest"), f"repeat[{number}].tests")
        if not tests:
            raise SpecError(f"repeat[{number}].tests: names no test")
        count = item.get("count", item.get("n", 5))
        jobs = item.get("jobs", 1)
        if not isinstance(count, int) or isinstance(count, bool) or not 2 <= count <= 500:
            raise SpecError(f"repeat[{number}].count: a whole number from 2 to 500, got {count!r}")
        if not isinstance(jobs, int) or isinstance(jobs, bool) or not 1 <= jobs <= 8:
            raise SpecError(f"repeat[{number}].jobs: a whole number from 1 to 8, got {jobs!r}")
        entries.append({"id": f"repeat-{number}", "tests": tests, "count": count, "jobs": jobs,
                        "web": bool(item.get("web", False))})
    if len(entries) > 12:
        raise SpecError("at most 12 repeat entries per run")
    return entries


def normalize(raw) -> dict:
    if isinstance(raw, list):
        raw = {"drills": raw}
    if not isinstance(raw, dict):
        raise SpecError("the spec is an object, or a bare list of drills")
    known = {"tests", "exclude", "labels", "shards", "drills", "tidy", "static", "base_run", "note",
             "web", "repeat", "drill_batch", "parallel", "hooks", "fail_fast"}
    extra = sorted(set(raw) - known)
    if extra:
        raise SpecError(f"unknown spec field(s): {', '.join(extra)}")
    drills = normalize_drills(raw.get("drills") or [])
    if len(drills) > MAX_DRILLS:
        raise SpecError(f"{len(drills)} drills; at most {MAX_DRILLS} per run")
    repeat = normalize_repeat(raw.get("repeat"))
    # A drill of a page suite (web: true) is built, run and controlled in the web-host build.
    drill_tests = sorted({name for drill in drills if not drill["web"] for name in drill["tests"]})
    web_drill_tests = sorted({name for drill in drills if drill["web"] for name in drill["tests"]})
    drill_regex = "^(" + "|".join(drill_tests) + ")$" if drill_tests else ""

    web = None
    web_raw = raw.get("web")
    if web_raw or web_drill_tests or any(entry["web"] for entry in repeat):
        web_tests = "full"
        if isinstance(web_raw, dict):
            web_tests = str(web_raw.get("tests", "full")).strip() or "full"
        elif isinstance(web_raw, str):
            web_tests = web_raw.strip() or "full"
        if "(?" in web_tests or len(web_tests.splitlines()) != 1:
            raise SpecError("web.tests is 'full' or one ctest -R regex")
        if web_tests == "full":
            web_regex = ""
        else:
            web_regex = f"({web_tests})|(^({'|'.join(web_drill_tests)})$)" if web_drill_tests else web_tests
        web = {"regex": web_regex}

    tests_raw = str(raw.get("tests", "full")).strip() or "full"
    if tests_raw == "none" and drill_tests:
        tests_raw = "drills"
    if tests_raw == "drills" and not drill_tests and (web_drill_tests or repeat or web):
        tests_raw = "none"
    if tests_raw == "full":
        mode, regex, default_shards = "full", "", FULL_SHARDS
    elif tests_raw == "none":
        mode, regex, default_shards = "none", "", 0
    elif tests_raw == "drills":
        if not drill_tests:
            raise SpecError("tests 'drills' needs at least one drill")
        mode, regex, default_shards = "regex", f"({drill_regex})|({RULE_SUITES_REGEX})", min(4, len(drill_tests))
    else:
        if "(?" in tests_raw or len(tests_raw.splitlines()) != 1:
            raise SpecError("tests is one ctest -R regex: CMake's dialect has no (?: ) groups")
        regex = f"({tests_raw})|({drill_regex})" if drill_regex else tests_raw
        # Kit v4.10, rule 38: the source-scanning rule suites join every regex run. ctest selects a
        # test once however many alternatives match it, so a regex that names them too runs each once.
        regex = f"({regex})|({RULE_SUITES_REGEX})"
        mode, default_shards = "regex", 4
    shards = raw.get("shards", default_shards)
    if not isinstance(shards, int) or isinstance(shards, bool) or not 0 <= shards <= 20 or \
            (mode != "none" and shards < 1):
        raise SpecError("shards is a whole number from 1 to 20")
    if mode == "full" and shards < 2:
        raise SpecError("a full run needs at least 2 shards (the tree's T2 audit reads one folder per shard)")
    exclude = str(raw.get("exclude", "")).strip()
    if "(?" in exclude or len(exclude.splitlines()) > 1 or len(exclude) > 2000:
        raise SpecError("exclude is one ctest -E regex: CMake's dialect has no (?: ) groups")
    if exclude and mode == "none":
        raise SpecError("exclude has nothing to leave out of tests 'none'")
    labels = str(raw.get("labels", "")).strip()
    if "\n" in labels or len(labels) > 300:
        raise SpecError("labels is one ctest -L regex")

    tidy = None
    tidy_raw = raw.get("tidy")
    if tidy_raw:
        if isinstance(tidy_raw, list):
            tidy_raw = {"files": tidy_raw}
        files = [str(f).strip().replace("\\", "/") for f in as_list(tidy_raw.get("files")) if str(f).strip()]
        files = list(dict.fromkeys(files))
        if not files:
            raise SpecError("tidy needs a list of files")
        for name in files:
            if name.startswith(("/", "-")) or ".." in name.split("/") or ":" in name:
                raise SpecError(f"tidy file {name!r} is not a path inside the tree")
        update = bool(tidy_raw.get("update_baseline", False))
        product = [f for f in files if PRODUCT_SOURCE_RE.match(f)]
        parts = tidy_raw.get("shards")
        if parts is None:
            parts = 1 if update else max(1, min(8, math.ceil(len(product) / 60)))
        if not isinstance(parts, int) or isinstance(parts, bool) or not 1 <= parts <= 8:
            raise SpecError("tidy.shards is a whole number from 1 to 8")
        if update and parts != 1:
            raise SpecError("tidy.update_baseline needs tidy.shards 1: one run lowers the baseline")
        tidy = {"files": files, "update_baseline": update, "shards": parts}

    # Drill jobs: the drills of one build kind, in spec order, drill_batch to a job.
    size = raw.get("drill_batch", DRILL_BATCH)
    if not isinstance(size, int) or isinstance(size, bool) or not 1 <= size <= 12:
        raise SpecError("drill_batch is a whole number from 1 to 12")
    batches = []
    for kind in (False, True):
        indices = [i for i, drill in enumerate(drills) if drill["web"] == kind]
        batches += [{"web": kind, "drills": indices[start:start + size]} for start in range(0, len(indices), size)]
    parallel = raw.get("parallel", 0)
    if not isinstance(parallel, int) or isinstance(parallel, bool) or not 0 <= parallel <= 40:
        raise SpecError("parallel is a whole number from 1 to 40 (jobs of one kind at a time)")

    # Fail-fast (kit v4.6): a failed static, hooks or tidy job cancels the rest of the run.
    fail_fast = raw.get("fail_fast", True)
    if not isinstance(fail_fast, bool):
        raise SpecError("fail_fast is true or false")

    # The tree's commit-stage hooks over the commit's changed files (kit v4.5).
    hooks = None
    hooks_raw = raw.get("hooks")
    if hooks_raw:
        if isinstance(hooks_raw, list):
            hooks_raw = {"files": hooks_raw}
        if not isinstance(hooks_raw, dict):
            raise SpecError("hooks: a list of files, or {files: [...]}")
        names = [str(f).strip().replace("\\", "/") for f in as_list(hooks_raw.get("files")) if str(f).strip()]
        names = list(dict.fromkeys(names))
        if not names:
            raise SpecError("hooks.files: names no file")
        for name in names:
            if name.startswith(("/", "-")) or ".." in name.split("/") or ":" in name:
                raise SpecError(f"hooks.files: {name!r} is not a path inside the tree")
        hooks = {"files": names}
        edit = hooks_raw.get("kitcheck_edit")
        if edit:   # kit self-test only
            if not all(isinstance(edit.get(k), str) for k in ("file", "find", "replace")):
                raise SpecError("hooks.kitcheck_edit: needs file, find and replace")
            hooks["kitcheck_edit"] = {"file": edit["file"], "find": edit["find"], "replace": edit["replace"]}

    base_run = raw.get("base_run")
    if base_run in (None, "", 0):
        base_run = ""
    elif not re.match(r"^\d{5,20}$", str(base_run)):
        raise SpecError("base_run is the number of an earlier lane proof run of this tree")
    return {"kit": KIT_VERSION, "note": str(raw.get("note", ""))[:200],
            "tests": {"mode": mode, "regex": regex, "exclude": exclude, "labels": labels, "shards": shards,
                      "rule_suites": list(RULE_SUITES) if mode == "regex" else []},
            "drills": drills, "tidy": tidy, "static": bool(raw.get("static", True)),
            "base_run": str(base_run), "web": web, "repeat": repeat,
            "batches": batches, "parallel": parallel, "hooks": hooks, "fail_fast": fail_fast}


def check_anchors(spec: dict, root: Path) -> list[str]:
    problems = []
    for drill in spec["drills"]:
        # The edits of one drill are checked in order on a copy, as the drill job plants them: a
        # later edit's find may be text an earlier edit wrote (kit v4.1).
        texts: dict[str, str] = {}
        for edit in drill["edits"]:
            path = root / edit["file"]
            if edit["file"] not in texts:
                if not path.is_file():
                    problems.append(f"drill {drill['id']}: {edit['file']} is not a file in the tree")
                    break
                try:
                    texts[edit["file"]] = path.read_bytes().decode("utf-8")
                except UnicodeDecodeError:
                    problems.append(f"drill {drill['id']}: {edit['file']} is not UTF-8")
                    break
            text = texts[edit["file"]]
            find = fit_line_endings(edit["find"], text)
            replace = fit_line_endings(edit["replace"], text)
            count = text.count(find)
            if count != 1:
                problems.append(f"drill {drill['id']}: the find string occurs {count} times in "
                                f"{edit['file']} (need exactly 1, after the drill's earlier edits)")
                break
            if find == replace:
                problems.append(f"drill {drill['id']}: find and replace are the same text")
                break
            texts[edit["file"]] = text.replace(find, replace)
        if "regen" in drill and not (root / drill["regen"]["bundle"]).is_dir():
            problems.append(f"drill {drill['id']}: regen bundle {drill['regen']['bundle']} is not a folder")
        for text in drill["expect"]:
            parse_expect(text)
    if spec["tidy"]:
        missing = [name for name in spec["tidy"]["files"] if not (root / name).is_file()]
        for name in missing:
            print(f"note: tidy file {name} is not in the tree (the ratchet reports it as deleted)")
    return problems


def check_tree_workflow(spec: dict, root: Path) -> list[str]:
    """Dry runs of every selection the later jobs make from the tree's own ci.yml."""
    steps = Path(__file__).resolve().parent / "tree_steps.py"
    runs = [("env", ["--export-env"])]
    if spec["static"]:
        runs.append(("static gates", ["--job", "static-gates"]))
    builds = spec["tests"]["mode"] != "none" or spec["drills"] or spec["repeat"] or spec["web"]
    if builds:
        runs += [
            ("configure", ["--job", "build-base", "--job", "build-test", "--only-name", "Configure",
                           "--ignore-if"]),
            ("shard", ["--job", "build-test", "--from-id", "build", "--set", "matrix.shard=0",
                       "--set", "strategy.job-total=1", "--set", "strategy.job-index=0"]),
            ("standard-user environment", ["--job", "build-test", "--only-id", "grant", "--ignore-if"]),
        ]
    if spec["tests"]["mode"] == "full" and not spec["tests"]["exclude"] and not spec["tests"]["labels"]:
        runs.append(("T2 audit", ["--job", "t2-result", "--skip-name", "Every T2 job passed",
                                  "--set", "needs.build-test.result=success"]))
    if spec["tidy"]:
        runs.append(("tidy configure", ["--job", "tidy-changed", "--job", "build-base", "--job", "build-test",
                                        "--only-name", "Configure", "--ignore-if"]))
    problems = []
    environment = dict(os.environ)
    environment.pop("GITHUB_ENV", None)   # a dry run exports nothing
    for label, arguments in runs:
        extra = [] if label == "env" else ["--dry-run"]
        result = subprocess.run([sys.executable, str(steps), *arguments, *extra], cwd=root, check=False,
                                capture_output=True, text=True, env=environment)
        print(f"--- the tree's workflow, {label}: exit {result.returncode}")
        print(result.stdout.rstrip())
        if result.returncode != 0:
            problems.append(f"the kit cannot reproduce the tree's {label} steps "
                            f"(exit {result.returncode}): {result.stdout.strip().splitlines()[-1:]}"
                            f" {result.stderr.strip()[-300:]}")
    for script in ("scripts/invoke_unelevated.ps1", "scripts/clang_tidy_ratchet.py"):
        if not (root / script).is_file():
            problems.append(f"the tree has no {script}")
    return problems


def reusable_builds(run_id: str) -> set[str]:
    """Which base builds an earlier run still holds (artifact names). A run that had no web part
    has no web-host build to reuse: this run then builds that one itself."""
    import urllib.request
    token = os.environ.get("GH_TOKEN", "")
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    request = urllib.request.Request(
        f"https://api.github.com/repos/{repo}/actions/runs/{run_id}/artifacts?per_page=100",
        headers={"Authorization": f"Bearer {token}", "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(request, timeout=30) as response:
        artifacts = json.load(response).get("artifacts", [])
    return {a["name"] for a in artifacts if not a.get("expired") and a["name"] in ("base-build-tar", "web-build-tar")}


def main() -> None:
    if "--check-inputs" in sys.argv:
        check_inputs()
        return
    check_inputs()
    root = Path.cwd()
    raw_text = os.environ.get("CIPROOF_SPEC_RAW", "").strip() or "{}"
    try:
        spec = normalize(json.loads(raw_text))
    except (ValueError, SpecError, AttributeError, TypeError) as error:
        fail(f"the spec is not usable: {error}")
    compact = json.dumps(spec, separators=(",", ":"), ensure_ascii=True)
    if len(compact) > MAX_SPEC_CHARS:
        fail(f"the spec is {len(compact)} characters; the limit is {MAX_SPEC_CHARS}. "
             f"Split the drills over two runs (the second can reuse the first's base build).")
    problems = check_anchors(spec, root) + check_tree_workflow(spec, root)
    if problems:
        for problem in problems:
            print(f"::error::{problem}")
        fail(f"{len(problems)} problem(s) with the spec or the tree; nothing was built")

    mode = spec["tests"]["mode"]
    run_tests = mode != "none"
    # The ordinary base build: for the test shards, and for every drill and repeat that is not a
    # page suite's. The web-host base build: for the page suites and theirs.
    need_build = run_tests or any(not d["web"] for d in spec["drills"]) or \
        any(not r["web"] for r in spec["repeat"])
    need_web = spec["web"] is not None
    base_run = web_run = ""
    if spec["base_run"]:
        try:
            held = reusable_builds(spec["base_run"])
        except Exception as error:
            fail(f"could not read the artifacts of run {spec['base_run']} (base_run): {error}")
        if not held:
            fail(f"run {spec['base_run']} holds no base build to reuse (they are kept 2 days)")
        base_run = spec["base_run"] if "base-build-tar" in held else ""
        web_run = spec["base_run"] if "web-build-tar" in held else ""
        print(f"run {spec['base_run']} holds: {', '.join(sorted(held))}; "
              f"T2 base {'reused' if base_run else 'built here' if need_build else 'not needed'}, "
              f"web-host base {'reused' if web_run else 'built here' if need_web else 'not needed'}")
    outputs = {
        "spec": compact,
        "need_build": "true" if need_build else "false",
        "run_tests": "true" if run_tests else "false",
        "has_web": "true" if need_web else "false",
        "has_repeat": "true" if spec["repeat"] else "false",
        "repeats": json.dumps([{"index": i, "id": "+".join(r["tests"])[:60] + f" x{r['count']}", "web": r["web"]}
                               for i, r in enumerate(spec["repeat"])] or [{"index": 0, "id": "none", "web": False}]),
        "full": "true" if mode == "full" and not spec["tests"]["exclude"] and not spec["tests"]["labels"] else "false",
        "static": "true" if spec["static"] else "false",
        "shards": json.dumps(list(range(spec["tests"]["shards"])) if run_tests else [0]),
        "has_drills": "true" if spec["drills"] else "false",
        "drill_batches": json.dumps(
            [{"index": b, "web": batch["web"],
              "id": (f"{b + 1} of {len(spec['batches'])}: " + spec["drills"][batch["drills"][0]]["id"]
                     + (f" and {len(batch['drills']) - 1} more" if len(batch["drills"]) > 1 else ""))[:100]}
             for b, batch in enumerate(spec["batches"])] or [{"index": 0, "web": False, "id": "none"}]),
        "parallel": str(spec["parallel"] or 256),
        "has_tidy": "true" if spec["tidy"] else "false",
        "has_hooks": "true" if spec["hooks"] else "false",
        "fail_fast": "true" if spec["fail_fast"] else "false",
        "tidy_parts": json.dumps(list(range(spec["tidy"]["shards"])) if spec["tidy"] else [0]),
        "base_run": base_run,
        "web_run": web_run,
    }
    target = os.environ.get("GITHUB_OUTPUT")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            for key, value in outputs.items():
                handle.write(f"{key}={value}\n")
    print(json.dumps({k: v for k, v in outputs.items() if k != "spec"}, indent=1))
    print(f"spec: tests {mode}"
          + (f" regex {spec['tests']['regex']}" if spec['tests']['regex'] else "")
          + (f" without {spec['tests']['exclude']}" if spec['tests']['exclude'] else "")
          + (f" labels {spec['tests']['labels']}" if spec['tests']['labels'] else "")
          + f", {len(spec['drills'])} drill(s) in {len(spec['batches'])} job(s), tidy "
          + (f"{len(spec['tidy']['files'])} file(s) in {spec['tidy']['shards']} part(s)"
             + (", lowering the baseline" if spec['tidy']['update_baseline'] else "")
             if spec["tidy"] else "not requested")
          + (f", {len(spec['repeat'])} repeat(s)" if spec["repeat"] else "")
          + (f", T1 hooks over {len(spec['hooks']['files'])} file(s)" if spec["hooks"] else "")
          + ("" if spec["fail_fast"] else ", no fail-fast")
          + (", web host build and page suites" + (f" ({spec['web']['regex']})" if spec["web"]["regex"] else "")
             if spec["web"] else "")
          + (f", base build reused from run {spec['base_run']}" if spec["base_run"] else ""))
    write_json(part_dir() / "plan.json", {"spec": spec})


if __name__ == "__main__":
    main()
