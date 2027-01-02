#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""The clang-tidy burn-down plan: the ratchet's findings grouped by check, by file and by lane.

Reads the finding inventory that scripts/clang_tidy_ratchet.py --inventory writes (every finding
with its file, line, check and message) and prints a Markdown plan:

  * every check with its finding and file counts -- the groups a burn-down works through;
  * every file with its count, its three largest checks and the lane that owns it;
  * each lane's share, so work on a file waits until the lane that is editing it has merged.

The lane map is a JSON file of the form
    {"lanes": [{"lane": "L4 AI providers", "files": ["src/ai/x.cpp", ...]}, ...],
     "default": "L6 quality"}
built from what each lane's branch changes; a file no lane touches belongs to the default lane
and can be worked at once. A file two lanes touch names both.

Usage:
    python scripts/clang_tidy_burndown.py --inventory build-tidy-ratchet/inventory.json
        --lanes lanes.json [--out plan.md]
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path


def primary(check: str) -> str:
    return check.split(",")[0]


def load(path: Path) -> dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SystemExit(f"cannot read {path}: {error}") from error


def owners(lanes: dict) -> tuple[dict[str, list[str]], str]:
    table: dict[str, list[str]] = defaultdict(list)
    for entry in lanes.get("lanes", []):
        for file in entry["files"]:
            table[file.replace("\\", "/")].append(entry["lane"])
    return table, lanes.get("default", "L6")


def render(inventory: dict, lanes: dict, top_files: int) -> list[str]:
    findings = inventory["findings"]
    table, default = owners(lanes)
    by_check = Counter(primary(f["check"]) for f in findings)
    files_by_check: dict[str, set[str]] = defaultdict(set)
    by_file: dict[str, Counter] = defaultdict(Counter)
    for finding in findings:
        files_by_check[primary(finding["check"])].add(finding["file"])
        by_file[finding["file"]][primary(finding["check"])] += 1

    def lane_of(file: str) -> str:
        return " + ".join(sorted(set(table.get(file, [])))) or default

    out = [f"Findings: {len(findings)} in {len(by_file)} files, over "
           f"{inventory.get('translation_units', '?')} translation units.", "",
           "### By check", "", "| Check | Findings | Files |", "|---|---:|---:|"]
    for check, count in sorted(by_check.items(), key=lambda item: (-item[1], item[0])):
        out.append(f"| `{check}` | {count} | {len(files_by_check[check])} |")

    by_lane: dict[str, Counter] = defaultdict(Counter)
    lane_files: dict[str, int] = Counter()
    for file, checks in by_file.items():
        lane = lane_of(file)
        by_lane[lane].update(checks)
        lane_files[lane] += 1
    out += ["", "### By owner lane", "",
            "A file a lane is editing for this release waits for that lane's merge; the rest "
            f"belong to {default} and can be burned down at once.", "",
            "| Owner | Files | Findings | Largest checks |", "|---|---:|---:|---|"]
    for lane, checks in sorted(by_lane.items(), key=lambda item: -sum(item[1].values())):
        largest = ", ".join(f"`{c}` {n}" for c, n in checks.most_common(3))
        out.append(f"| {lane} | {lane_files[lane]} | {sum(checks.values())} | {largest} |")

    out += ["", f"### By file (the {top_files} largest; the inventory lists every one)", "",
            "| File | Findings | Largest checks | Owner |", "|---|---:|---|---|"]
    ranked = sorted(by_file.items(), key=lambda item: (-sum(item[1].values()), item[0]))
    for file, checks in ranked[:top_files]:
        largest = ", ".join(f"`{c}` {n}" for c, n in checks.most_common(3))
        out.append(f"| `{file}` | {sum(checks.values())} | {largest} | {lane_of(file)} |")
    return out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--inventory", required=True)
    parser.add_argument("--lanes", default="")
    parser.add_argument("--top-files", type=int, default=60)
    parser.add_argument("--out", default="")
    args = parser.parse_args(sys.argv[1:] if argv is None else argv)
    inventory = load(Path(args.inventory))
    if inventory.get("schema") != "sak-clang-tidy-inventory 1":
        raise SystemExit(f"{args.inventory} is not a clang-tidy ratchet inventory")
    lanes = load(Path(args.lanes)) if args.lanes else {"lanes": [], "default": "L6"}
    text = "\n".join(render(inventory, lanes, args.top_files)) + "\n"
    if args.out:
        Path(args.out).write_text(text, encoding="ascii", newline="\n")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
