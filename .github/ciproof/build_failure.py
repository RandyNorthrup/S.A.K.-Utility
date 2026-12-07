"""Lane proof kit v4.6.2, test job: after a failed shard, tell a failed BUILD from a failed test.

Reads this shard's tree-steps.json. If the tree's Build step (id "build") failed, writes
<out>/stop.json with the shard and the compiler's first error line (from that step's log) and sets
the step output build_failed=true; the workflow then uploads it as proof-stop-build-<shard>, which
the stop-build job watches for. A failed test, post-build gate or elevated step writes nothing:
those run to the end, so one run shows every failing test.

    python build_failure.py --results <tree-steps.json> --log-dir <dir> --shard N --out <dir>
"""
import argparse
import json
import os
import re
import sys
from pathlib import Path

ERROR_LINE = re.compile(r"(?:fatal error|error) (?:C|LNK|RC|MSB)\d+|: (?:fatal )?error\b|\berror:", re.IGNORECASE)
WORKSPACE = re.compile(r"^.*?[\\/]S\.A\.K\.-Utility[\\/]S\.A\.K\.-Utility[\\/]", re.IGNORECASE)


def first_error(log: Path) -> str:
    if not log.is_file():
        return "(the Build step's log is missing)"
    for raw in log.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if ERROR_LINE.search(line):
            line = WORKSPACE.sub("", line)          # repository-relative path
            line = re.sub(r"\s*\[[^\]]*\.vcxproj\]\s*$", "", line)  # MSBuild's project suffix
            return line[:400]
    return "(no compiler error line found in the Build step's log)"


def main() -> int:
    try:
        sys.stdout.reconfigure(errors="replace")
    except (AttributeError, ValueError):
        pass
    parser = argparse.ArgumentParser()
    parser.add_argument("--results", required=True)
    parser.add_argument("--log-dir", required=True)
    parser.add_argument("--shard", required=True)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()
    path = Path(args.results)
    groups = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else []
    build = [s for g in groups for s in g.get("steps", []) if s.get("id") == "build"]
    failed = [s for s in build if s.get("outcome") == "failure"]
    output = os.environ.get("GITHUB_OUTPUT")
    if not failed:
        print("the Build step did not fail here: a test, gate or elevated step did (no stop)")
        if output:
            with open(output, "a", encoding="utf-8") as handle:
                handle.write("build_failed=false\n")
        return 0
    step = failed[0]
    line = first_error(Path(args.log_dir) / step.get("log", ""))
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    record = {"shard": int(args.shard), "step": step.get("name", "Build"), "exit_code": step.get("exit_code"),
              "first_error": line}
    (out / "stop.json").write_text(json.dumps(record, indent=1) + "\n", encoding="utf-8")
    print(f"build failed in shard {args.shard}: {line}")
    if output:
        with open(output, "a", encoding="utf-8") as handle:
            handle.write("build_failed=true\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
