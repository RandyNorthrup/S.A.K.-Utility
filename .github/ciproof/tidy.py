#!/usr/bin/env python3
"""Lane proof kit, tidy job: the tree's own clang-tidy ratchet in changed mode over the spec's file
list, on a compile database generated fresh in this job. With tidy.update_baseline the ratchet
lowers scripts/clang_tidy_baseline.txt and the lowered file is handed back as an artifact with its
SHA-256 and git blob id.

The baseline-history check compares with the snapshot's parent (origin/main), which is all a
snapshot has; the lane's own parent commit is checked by the lane's commit hook.

cwd = the tree, configured in build/. Usage: tidy.py <part index>
"""

from __future__ import annotations

import hashlib
import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import load_spec, part_dir, write_json  # noqa: E402

BASELINE = "scripts/clang_tidy_baseline.txt"


def main() -> int:
    try:
        sys.stdout.reconfigure(line_buffering=True, errors="replace")
    except (AttributeError, ValueError):
        pass
    part = int(sys.argv[1])
    tidy = load_spec()["tidy"]
    files = tidy["files"][part::tidy["shards"]]
    out = part_dir()
    record = {"part": part, "parts": tidy["shards"], "files": files, "update_baseline": tidy["update_baseline"],
              "exit": None, "verdict": "", "summary": [], "new": None, "stale": None, "findings": None,
              "translation_units": None, "baseline_total": None, "lowered": None, "baseline": None}
    if (Path("build-tidy") / "compile_commands.json").exists():
        print("::error::build-tidy/compile_commands.json exists before the ratchet ran")
        record["verdict"] = "stale compile database"
        write_json(out / "tidy.json", record)
        return 2
    command = [sys.executable, "scripts/clang_tidy_ratchet.py", "--mode", "changed", "--base-ref", "HEAD^",
               "--vs-build-dir", "build", "--jobs", str(os.cpu_count() or 2)]
    if tidy["update_baseline"]:
        command.append("--update-baseline")
    command += ["--files", *files]
    print(f"tidy part {part + 1} of {tidy['shards']}: {len(files)} file(s)")
    started = time.time()
    lines = []
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               env=dict(os.environ, PYTHONUNBUFFERED="1"))
    assert process.stdout is not None
    for raw in process.stdout:
        line = raw.decode("utf-8", errors="replace")
        sys.stdout.write(line)
        lines.append(line.rstrip("\r\n"))
    record["exit"] = process.wait()
    record["seconds"] = round(time.time() - started)
    print(f"RATCHET EXIT: {record['exit']}")
    text = "\n".join(lines)
    (out / "tidy-ratchet.log").write_text(text + "\n", encoding="utf-8")

    def first(pattern: str):
        match = re.search(pattern, text, re.MULTILINE)
        return match

    passed = first(r"CLANG-TIDY RATCHET PASSED: (\d+) finding\(s\) over (\d+) translation unit\(s\), all "
                   r"baselined; baseline total (\d+)")
    if passed:
        record["findings"], record["translation_units"], record["baseline_total"] = map(int, passed.groups())
    new = first(r"^NEW clang-tidy findings \((\d+)\)")
    stale = first(r"^FIXED but still baselined \((\d+)\)")
    record["new"] = int(new.group(1)) if new else 0
    record["stale"] = int(stale.group(1)) if stale else 0
    lowered = first(r"Baseline lowered: (\d+) -> (\d+)")
    if lowered:
        record["lowered"] = {"from": int(lowered.group(1)), "to": int(lowered.group(2))}
        record["baseline_total"] = int(lowered.group(2))
    analyzing = first(r"^Analyzing (\d+) translation unit\(s\)")
    if analyzing and record["translation_units"] is None:
        record["translation_units"] = int(analyzing.group(1))
    count = first(r"^(\d+) finding\(s\) in \d+ file\(s\)")
    if count and record["findings"] is None:
        record["findings"] = int(count.group(1))
    if "No first-party" in text and record["translation_units"] is None:
        record["translation_units"] = 0
    record["summary"] = [line for line in lines if re.search(
        r"CLANG-TIDY RATCHET|Baseline lowered|^NEW clang-tidy|^FIXED but still|^Analyzing \d+|^note: |"
        r"^No first-party|finding\(s\) in", line)][:60]
    record["verdict"] = {0: "passed", 1: "failed", 2: "unusable (the analysis could not run)"}.get(
        record["exit"], f"exit {record['exit']}")

    if tidy["update_baseline"] and record["exit"] == 0:
        # The file as the repository stores it (clean filter applied), so its hash is the same on
        # any checkout whatever its line-ending setting.
        blob = subprocess.run(["git", "hash-object", "-w", BASELINE], check=True, capture_output=True,
                              text=True).stdout.strip()
        data = subprocess.run(["git", "cat-file", "blob", blob], check=True, capture_output=True).stdout
        changed = subprocess.run(["git", "diff", "--quiet", "--", BASELINE], check=False).returncode != 0
        (out / "clang_tidy_baseline.txt").write_bytes(data)
        digest = hashlib.sha256(data).hexdigest()
        (out / "clang_tidy_baseline.txt.sha256").write_text(f"{digest}  clang_tidy_baseline.txt\n",
                                                           encoding="ascii")
        record["baseline"] = {"sha256": digest, "git_blob": blob, "bytes": len(data), "changed": changed}
        print(f"baseline handed back: sha256 {digest}, git blob {blob}, "
              f"{'LOWERED' if changed else 'unchanged'}")
    write_json(out / "tidy.json", record)
    return record["exit"]


if __name__ == "__main__":
    sys.exit(main())
