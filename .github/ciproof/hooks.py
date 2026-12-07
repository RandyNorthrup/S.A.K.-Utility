#!/usr/bin/env python3
"""Lane proof kit v4.5, hooks job: the TREE's own commit-stage pre-commit hooks (T1) over the files
the lane's commit changes, as `git commit` would run them, so a PASS also means the commit goes
through (H4's T5, run 46354441351: green kit run, then cppcheck refused the commit).

Each commit-stage hook of the tree's .pre-commit-config.yaml runs on its own
(`pre-commit run <id> --hook-stage pre-commit --files <the spec's files>`), so one failing hook
does not hide the others (the config's fail_fast would). A hook that rewrites a file (a fixer) is
a failure, as at commit time; the files are put back before the next hook.

Not run, and named in proof.json: gitleaks-staged (it scans the STAGED diff, of which there is none
here; the push's full-history scan and the static job's regex scan cover secrets).

cwd = the tree. Exit 0 only when every hook passed or had no file to check.
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import apply_edit, load_spec, part_dir, write_json  # noqa: E402
from tree_steps import load_yaml  # noqa: E402

ROOT = Path.cwd()
NOT_RUN = {"gitleaks-staged": "scans the staged diff; a snapshot has none (secrets: the push's full-history "
                              "scan and the static job's regex scan)"}
RESULT_RE = re.compile(r"^(?P<name>.+?)\.{3,}(?:\([^)]*\))?(?P<result>Passed|Failed|Skipped)\s*$")


def commit_stage_hooks(config: dict) -> list[tuple[str, str]]:
    default = config.get("default_stages")
    hooks = []
    for repo in config.get("repos") or []:
        for hook in repo.get("hooks") or []:
            stages = hook.get("stages") or default
            if stages is None or any(s in ("pre-commit", "commit") for s in stages):
                hooks.append((str(hook["id"]), str(hook.get("name") or hook["id"])))
    return hooks


def main() -> int:
    try:
        sys.stdout.reconfigure(line_buffering=True, errors="replace")
    except (AttributeError, ValueError):
        pass
    spec = load_spec()["hooks"]
    out = part_dir()
    record = {"files": spec["files"], "checked_files": [], "missing_files": [], "hooks": [],
              "not_run": NOT_RUN, "kitcheck": None, "failed": []}
    files = [f for f in spec["files"] if (ROOT / f).is_file()]
    record["missing_files"] = [f for f in spec["files"] if f not in files]
    record["checked_files"] = files
    if record["missing_files"]:
        print(f"not in the tree (deleted by the commit?), not checked: {', '.join(record['missing_files'])}")

    edit = spec.get("kitcheck_edit")
    if edit:   # kit self-test only: plant a finding the hooks must report
        _, _, problem = apply_edit(ROOT, edit)
        record["kitcheck"] = f"planted in {edit['file']}" if not problem else f"NOT planted: {problem}"
        print(f"kit check: {record['kitcheck']}")
        if problem:
            write_json(out / "hooks.json", record)
            return 2

    snapshot = {f: (ROOT / f).read_bytes() for f in files}
    config = load_yaml(ROOT / ".pre-commit-config.yaml")
    hooks = commit_stage_hooks(config)
    print(f"{len(hooks)} commit-stage hook(s) of the tree's .pre-commit-config.yaml over {len(files)} file(s)")
    env = dict(os.environ, SKIP=",".join(NOT_RUN), PRE_COMMIT_COLOR="never")
    logs = out / "hooks"
    logs.mkdir(parents=True, exist_ok=True)
    for hook_id, name in hooks:
        if hook_id in NOT_RUN:
            record["hooks"].append({"id": hook_id, "outcome": "not run", "why": NOT_RUN[hook_id]})
            continue
        started = time.time()
        result = subprocess.run([sys.executable, "-m", "pre_commit", "run", hook_id, "--hook-stage", "pre-commit",
                                 "--color", "never", "--files", *files], cwd=ROOT, env=env, capture_output=True,
                                text=True, encoding="utf-8", errors="replace")
        text = result.stdout + result.stderr
        (logs / f"{hook_id}.log").write_text(text, encoding="utf-8")
        outcome = "passed" if result.returncode == 0 else "FAILED"
        for line in text.splitlines():
            match = RESULT_RE.match(line.strip())
            if match and match.group("result") == "Skipped" and result.returncode == 0:
                outcome = "skipped (no file to check)"
        modified = sorted(f for f in files if (ROOT / f).read_bytes() != snapshot[f])
        for f in modified:
            (ROOT / f).write_bytes(snapshot[f])
        entry = {"id": hook_id, "outcome": outcome, "seconds": round(time.time() - started, 1)}
        if modified:
            entry["modified"] = modified
        record["hooks"].append(entry)
        mark = "ok  " if outcome != "FAILED" else "FAIL"
        print(f"  {mark} {hook_id}: {outcome}" + (f" (rewrote {', '.join(modified)})" if modified else ""))
        if outcome == "FAILED":
            record["failed"].append(hook_id)
            tail = [line for line in text.splitlines() if line.strip()][-25:]
            print("\n".join("       " + line for line in tail))
    write_json(out / "hooks.json", record)
    print(f"\nT1 HOOKS: {len(record['failed'])} failed of {len(hooks) - len(NOT_RUN)} run"
          + (f": {', '.join(record['failed'])}" if record["failed"] else ""))
    return 1 if record["failed"] else 0


if __name__ == "__main__":
    sys.exit(main())
