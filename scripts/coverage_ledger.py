#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Coverage ledger (R5-G14): per-subsystem line and branch coverage with a ratchet.

The nightly's coverage job builds the test suite with clang-cl source-based coverage, runs it, and
exports a per-file summary (scripts/run_branch_coverage.ps1 -SummaryJson). This script folds that
summary into subsystems (scripts/coverage_subsystems.json) and compares it with the committed
ledger (scripts/coverage_baseline.json):

  * no subsystem's line rate or branch rate may fall below its ledger value by more than the
    ledger's tolerance (the measured run-to-run jitter of timing-dependent code, recorded with its
    measurement in the ledger; a subsystem whose jitter is larger carries its own, and the history
    check refuses any tolerance that rises);
  * a file the ledger does not list is new code, and must meet its subsystem's floor for lines and
    branches (floor_line / floor_branch in coverage_subsystems.json);
  * a subsystem the ledger does not list must meet its floor as a whole;
  * every test suite the ledger lists must have run and passed in the measured run (CTest's JUnit
    report, written beside the summary): a suite that leaves the run fails whatever the rates
    show, because a subsystem's rate alone cannot see a suite whose code other suites also cover.
    The one way out is an excluded_tests entry in coverage_subsystems.json, with its reason.

The ledger only moves up: --update rewrites it from a run that passed, so every rate it records is
one the suite reached, and refuses a run that failed. Writing a ledger from scratch (--init) is
refused while one exists.

One step down is possible, and only on an owner's ruling: 'lower' takes the named subsystems to
the rates a run measured where an environment cannot reach the ledger's (for example, in one
environment's coverage run an error branch was taken at every evaluation, and in the ledger's run
at none, so the code's live paths did not run there). It changes nothing else, refuses a run that
would still fail, and records under "lowered" the pairs it replaced and the reason. The history
check accepts a lowered rate only when that record names the exact pair it replaced, so the
record covers that one step and no later one. It cannot tell a record 'lower' wrote from a
hand-written one: a "lowered" record needs an owner's ruling and is reviewed like any other
ledger change.

Usage:
    python scripts/coverage_ledger.py check  --summary build-cov/coverage/coverage-summary.json --root <source root>
    python scripts/coverage_ledger.py update --summary ... --root ...
    python scripts/coverage_ledger.py init   --summary ... --root ... --tolerance 0.5 --tolerance-reason "..."
        [--subsystem-tolerance NAME=POINTS ...]
    python scripts/coverage_ledger.py lower  --summary ... --root ... --subsystem NAME
        [--subsystem NAME ...] --reason "..."
    python scripts/coverage_ledger.py report --summary ... --root ...   (markdown table)

Exit codes: 0 pass; 1 the ratchet failed; 2 unusable inputs (fail closed).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

import ratchet_history

REPO_ROOT = Path(__file__).resolve().parent.parent
SUBSYSTEMS_PATH = REPO_ROOT / "scripts" / "coverage_subsystems.json"
BASELINE_PATH = REPO_ROOT / "scripts" / "coverage_baseline.json"
LEDGER_SCHEMA = "sak-coverage-ledger 1"
FIRST_PARTY_RE = re.compile(r"^(src|include)/")
NOT_FIRST_PARTY_RE = re.compile(r"(^|/)(third_party|3rdparty|external|_archived)/")
METRICS = ("lines", "branches")


class LedgerInputError(Exception):
    """The inputs cannot support a verdict (exit 2)."""


@dataclass
class Tally:
    covered: int = 0
    total: int = 0

    def add(self, covered: int, total: int) -> None:
        self.covered += covered
        self.total += total

    def rate(self) -> float | None:
        return None if self.total == 0 else 100.0 * self.covered / self.total

    def as_list(self) -> list[int]:
        return [self.covered, self.total]


@dataclass
class Subsystem:
    name: str
    pattern: re.Pattern
    floor_line: float
    floor_branch: float


@dataclass
class Measurement:
    files: dict[str, dict[str, Tally]] = field(default_factory=dict)
    subsystems: dict[str, dict[str, Tally]] = field(default_factory=dict)
    owner: dict[str, str] = field(default_factory=dict)


def load_subsystems(path: Path = SUBSYSTEMS_PATH) -> list[Subsystem]:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
        entries = document["subsystems"]
        return [Subsystem(e["name"], re.compile(e["pattern"]), float(e["floor_line"]),
                          float(e["floor_branch"])) for e in entries]
    except (OSError, ValueError, KeyError, TypeError, re.error) as error:
        raise LedgerInputError(f"cannot read {path.name}: {error}") from error


def relative_path(filename: str, root: Path) -> str | None:
    try:
        path = os.path.normpath(filename)
        base = os.path.normpath(str(root))
    except (TypeError, ValueError):
        return None
    if not os.path.normcase(path).startswith(os.path.normcase(base) + os.sep):
        return None
    return path[len(base) + 1:].replace("\\", "/")


def source_index(root: Path) -> dict[str, str]:
    """Stem -> src/ path, so include/sak/x.h is classified with src/*/x.cpp."""
    index: dict[str, str] = {}
    source_root = root / "src"
    if source_root.is_dir():
        for path in source_root.rglob("*"):
            if path.suffix in (".cpp", ".c"):
                relative = path.relative_to(root).as_posix()
                index.setdefault(path.stem.lower(), relative)
    return index


def classify(relative: str, subsystems: list[Subsystem], sources: dict[str, str]) -> str | None:
    path = relative
    if relative.startswith("include/"):
        stem = Path(relative).stem.lower()
        path = sources.get(stem, relative)
    for subsystem in subsystems:
        if subsystem.pattern.search(path):
            return subsystem.name
    return None


def read_summary(path: Path) -> list[dict]:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
        files = document["data"][0]["files"]
    except (OSError, ValueError, KeyError, IndexError, TypeError) as error:
        raise LedgerInputError(f"cannot read the llvm-cov summary {path}: {error}") from error
    if not files:
        raise LedgerInputError(f"{path} lists no files; the binaries carried no coverage mapping")
    return files


def measure(files: list[dict], root: Path, subsystems: list[Subsystem],
            sources: dict[str, str] | None = None) -> Measurement:
    sources = source_index(root) if sources is None else sources
    result = Measurement()
    unclassified: list[str] = []
    for entry in files:
        relative = relative_path(entry.get("filename", ""), root)
        if relative is None or not FIRST_PARTY_RE.match(relative) or \
                NOT_FIRST_PARTY_RE.search(relative):
            continue
        summary = entry.get("summary", {})
        name = classify(relative, subsystems, sources)
        if name is None:
            unclassified.append(relative)
            continue
        tallies = result.files.setdefault(relative, {m: Tally() for m in METRICS})
        for metric in METRICS:
            values = summary.get(metric, {})
            covered, total = int(values.get("covered", 0)), int(values.get("count", 0))
            if covered < 0 or total < 0 or covered > total:
                raise LedgerInputError(f"{relative}: impossible {metric} {covered}/{total}")
            tallies[metric].add(covered, total)
        result.owner[relative] = name
    if unclassified:
        raise LedgerInputError("files no subsystem pattern matches (extend "
                               f"coverage_subsystems.json): {', '.join(sorted(unclassified)[:20])}")
    if not result.files:
        raise LedgerInputError("the summary holds no first-party file under this root; is --root "
                               "the source tree the coverage build compiled?")
    for relative, tallies in result.files.items():
        group = result.subsystems.setdefault(result.owner[relative], {m: Tally() for m in METRICS})
        for metric in METRICS:
            group[metric].add(tallies[metric].covered, tallies[metric].total)
    return result


def read_ledger(path: Path = BASELINE_PATH) -> dict:
    try:
        ledger = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise LedgerInputError(f"cannot read {path.name}: {error}") from error
    if ledger.get("schema") != LEDGER_SCHEMA:
        raise LedgerInputError(f"{path.name} is not a '{LEDGER_SCHEMA}' ledger")
    for key in ("subsystems_sha256", "tolerance_pp", "tolerance_reason", "subsystems", "files"):
        if key not in ledger:
            raise LedgerInputError(f"{path.name} lacks '{key}'")
    return ledger


def parse_ledger_text(text: str, name: str) -> dict:
    try:
        ledger = json.loads(text)
    except ValueError as error:
        raise LedgerInputError(f"cannot read {name}: {error}") from error
    if not isinstance(ledger, dict) or ledger.get("schema") != LEDGER_SCHEMA:
        raise LedgerInputError(f"{name} is not a '{LEDGER_SCHEMA}' ledger")
    return ledger


def read_suites(path: Path) -> dict[str, str]:
    """CTest's JUnit report: each test's verdict, 'passed', 'failed' or 'skipped'."""
    try:
        root = ET.parse(path).getroot()
    except (OSError, ET.ParseError) as error:
        raise LedgerInputError(f"cannot read the run's CTest report {path}: {error}; "
                               f"run_branch_coverage.ps1 -SummaryJson writes it beside the summary"
                               ) from error
    verdicts: dict[str, str] = {}
    for case in root.iter("testcase"):
        name = case.get("name", "")
        if not name:
            raise LedgerInputError(f"{path.name}: a testcase without a name")
        if case.find("failure") is not None or case.find("error") is not None or \
                case.get("status") == "fail":
            verdicts[name] = "failed"
        elif case.find("skipped") is not None or case.get("status") in ("notrun", "disabled"):
            verdicts[name] = "skipped"
        else:
            verdicts[name] = "passed"
    if not verdicts:
        raise LedgerInputError(f"{path.name} names no test")
    return verdicts


def excluded_tests(path: Path) -> set[str]:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise LedgerInputError(f"cannot read {path.name}: {error}") from error
    return {name for name in document.get("excluded_tests", {}) if name != "comment"}


def compare_suites(suites: dict[str, str], ledger: dict, excluded: set[str]) -> list[str]:
    problems = []
    for name in ledger.get("suites", []):
        if name in excluded:
            continue
        verdict = suites.get(name)
        if verdict is None:
            problems.append(f"{name}: in the ledger but did not run; a suite that leaves the run "
                            f"is named in excluded_tests with its reason, or it comes back")
        elif verdict != "passed":
            problems.append(f"{name}: in the ledger but {verdict} in this run")
    return problems


def rate(pair: list[int]) -> float | None:
    covered, total = pair
    return None if total == 0 else 100.0 * covered / total


def fmt(value: float | None) -> str:
    return "n/a" if value is None else f"{value:.2f}%"


def tolerance_of(ledger: dict, name: str) -> float:
    """A subsystem's tolerance: its own when the ledger records one, otherwise the ledger's."""
    return float(ledger.get("subsystem_tolerance_pp", {}).get(name, ledger["tolerance_pp"]))


def compare(measurement: Measurement, ledger: dict,
            subsystems: list[Subsystem]) -> list[str]:
    problems: list[str] = []
    floors = {s.name: {"lines": s.floor_line, "branches": s.floor_branch} for s in subsystems}
    for name, tallies in sorted(measurement.subsystems.items()):
        recorded = ledger["subsystems"].get(name)
        for metric in METRICS:
            now = tallies[metric].rate()
            if recorded is None:
                if now is not None and now < floors[name][metric]:
                    problems.append(f"{name}: new subsystem, {metric} {fmt(now)} is under its "
                                    f"floor {floors[name][metric]:.0f}%")
                continue
            was = rate(recorded[metric])
            if was is None or now is None:
                continue
            tolerance = tolerance_of(ledger, name)
            if now < was - tolerance:
                problems.append(f"{name}: {metric} fell from {fmt(was)} to {fmt(now)} "
                                f"(tolerance {tolerance:.2f} points)")
    for name in sorted(set(ledger["subsystems"]) - set(measurement.subsystems)):
        problems.append(f"{name}: in the ledger but measured nothing; a test or a source left the "
                        f"coverage run")
    known = set(ledger["files"])
    for relative, tallies in sorted(measurement.files.items()):
        if relative in known:
            continue
        owner = measurement.owner[relative]
        for metric in METRICS:
            now = tallies[metric].rate()
            if now is not None and now < floors[owner][metric]:
                problems.append(f"{relative}: new file in {owner}, {metric} {fmt(now)} "
                                f"({tallies[metric].covered}/{tallies[metric].total}) is under "
                                f"the floor {floors[owner][metric]:.0f}%")
    return problems


def subsystems_sha256(path: Path) -> str:
    """The subsystem map's fingerprint: its patterns and floors, not its comments or the excluded
    targets (a target that starts compiling only adds measurement; one that leaves the run lowers
    a subsystem, which the ratchet itself catches)."""
    try:
        subsystems = json.loads(path.read_text(encoding="utf-8"))["subsystems"]
    except (OSError, ValueError, KeyError) as error:
        raise LedgerInputError(f"cannot read {path.name}: {error}") from error
    return hashlib.sha256(json.dumps(subsystems, sort_keys=True).encode("utf-8")).hexdigest()


def weakened(previous: dict, current: dict, excluded: set[str] | None = None) -> list[str]:
    """Where the current ledger asks less than the one it replaced (same subsystem map only)."""
    if previous.get("subsystems_sha256") != current.get("subsystems_sha256"):
        return []
    problems = []
    dropped = set(previous.get("suites", [])) - set(current.get("suites", [])) - (excluded or set())
    for name in sorted(dropped):
        problems.append(f"{name}: dropped from the ledger's suites without an excluded_tests entry")
    if float(current["tolerance_pp"]) > float(previous["tolerance_pp"]):
        problems.append(f"tolerance rose from {previous['tolerance_pp']} to "
                        f"{current['tolerance_pp']} points")
    for name in sorted(set(current["subsystems"]) | set(current.get("subsystem_tolerance_pp", {}))):
        was, now = tolerance_of(previous, name), tolerance_of(current, name)
        if now > was:
            problems.append(f"{name}: tolerance rose from {was} to {now} points")
    for name, metrics in sorted(current["subsystems"].items()):
        before = previous["subsystems"].get(name)
        if before is None:
            continue
        for metric in METRICS:
            was, now = rate(before[metric]), rate(metrics[metric])
            if was is not None and (now is None or now < was) and \
                    not (now is not None and lowered_by_record(before, current, name, metric)):
                problems.append(f"{name}: {metric} lowered from {fmt(was)} to {fmt(now)}")
    return problems


def lowered_by_record(before: dict, current: dict, name: str, metric: str) -> bool:
    """Whether 'lower' recorded this step: the reason, the exact pair it replaced and the pair it
    wrote. A later lowering replaces another pair, so the record cannot cover it."""
    record = current.get("lowered", {}).get(name, {})
    return bool(str(record.get("reason", "")).strip()) and \
        record.get("from", {}).get(metric) == before[metric] and \
        record.get("to", {}).get(metric) == current["subsystems"][name][metric]


def lowered_ledger(measurement: Measurement, ledger: dict, names: list[str],
                   reason: str) -> dict:
    """The ledger with each named subsystem at the lower of its recorded and measured rate per
    metric, and the step recorded; everything else as it was."""
    if not reason.strip():
        raise LedgerInputError("lower needs --reason: the owner's ruling and the run's evidence")
    if not names or len(set(names)) != len(names):
        raise LedgerInputError("lower needs --subsystem, each subsystem named once")
    lowered = dict(ledger.get("lowered", {}))
    subsystems = {name: dict(metrics) for name, metrics in ledger["subsystems"].items()}
    for name in names:
        recorded = ledger["subsystems"].get(name)
        tallies = measurement.subsystems.get(name)
        if recorded is None or tallies is None:
            raise LedgerInputError(f"{name}: not both in the ledger and measured by this run")
        measured = {m: tallies[m].as_list() for m in METRICS}
        lower = {m: measured[m] if rate(measured[m]) is not None and rate(recorded[m]) is not None
                 and rate(measured[m]) < rate(recorded[m]) else recorded[m] for m in METRICS}
        if lower == recorded:
            raise LedgerInputError(f"{name}: this run did not measure it lower; nothing to lower")
        subsystems[name] = lower
        lowered[name] = {"from": dict(recorded), "to": lower, "reason": reason.strip()}
    result = {key: value for key, value in ledger.items()
              if key not in ("lowered", "subsystems", "files", "suites")}
    result["lowered"] = dict(sorted(lowered.items()))
    result["subsystems"] = subsystems
    for key in ("files", "suites"):
        if key in ledger:
            result[key] = ledger[key]
    return result


def ledger_from(measurement: Measurement, tolerance: float, reason: str, map_sha: str,
                overrides: dict[str, float] | None = None,
                suites: dict[str, str] | None = None, lowered: dict | None = None) -> dict:
    ledger = {
        "schema": LEDGER_SCHEMA,
        "subsystems_sha256": map_sha,
        "tolerance_pp": tolerance,
        "tolerance_reason": reason,
    }
    if overrides:
        ledger["subsystem_tolerance_pp"] = dict(sorted(overrides.items()))
    if lowered:
        ledger["lowered"] = lowered
    ledger["subsystems"] = {name: {m: t[m].as_list() for m in METRICS}
                            for name, t in sorted(measurement.subsystems.items())}
    ledger["files"] = sorted(measurement.files)
    if suites is not None:
        ledger["suites"] = sorted(name for name, verdict in suites.items() if verdict == "passed")
    return ledger


def parse_overrides(values: list[str], subsystems: list[Subsystem]) -> dict[str, float]:
    known = {s.name for s in subsystems}
    overrides: dict[str, float] = {}
    for value in values:
        name, _, points = value.partition("=")
        try:
            tolerance = float(points)
        except ValueError:
            tolerance = -1.0
        if name not in known or tolerance < 0 or name in overrides:
            raise LedgerInputError(f"--subsystem-tolerance {value!r}: expected NAME=POINTS for "
                                   f"a subsystem named once")
        overrides[name] = tolerance
    return overrides


def write_ledger(ledger: dict, path: Path = BASELINE_PATH) -> None:
    path.write_text(json.dumps(ledger, indent=2) + "\n", encoding="ascii", newline="\n")


def table(measurement: Measurement, ledger: dict | None) -> list[str]:
    out = ["| Subsystem | Lines | Line rate | Branches | Branch rate | Ledger line / branch |",
           "|---|---:|---:|---:|---:|---:|"]
    total = {m: Tally() for m in METRICS}
    for name, tallies in sorted(measurement.subsystems.items()):
        recorded = (ledger or {}).get("subsystems", {}).get(name)
        ledger_text = "new" if recorded is None else \
            f"{fmt(rate(recorded['lines']))} / {fmt(rate(recorded['branches']))}"
        out.append(f"| {name} | {tallies['lines'].covered} / {tallies['lines'].total} | "
                   f"{fmt(tallies['lines'].rate())} | {tallies['branches'].covered} / "
                   f"{tallies['branches'].total} | {fmt(tallies['branches'].rate())} | "
                   f"{ledger_text} |")
        for metric in METRICS:
            total[metric].add(tallies[metric].covered, tallies[metric].total)
    out.append(f"| TOTAL | {total['lines'].covered} / {total['lines'].total} | "
               f"{fmt(total['lines'].rate())} | {total['branches'].covered} / "
               f"{total['branches'].total} | {fmt(total['branches'].rate())} | |")
    return out


def coverage_selection(build_dir: Path, label: str,
                       subsystems_path: Path = SUBSYSTEMS_PATH) -> tuple[list[str], list[str]]:
    """(targets, test names): the native tests CTest runs under a label, minus the targets that
    coverage_subsystems.json excludes with a reason. Script tests are left out: they drive the
    Release tree's programs, which a coverage tree does not build."""
    try:
        document = json.loads(subsystems_path.read_text(encoding="utf-8"))
        excluded = document.get("excluded_targets", {})
        excluded_tests = document.get("excluded_tests", {})
    except (OSError, ValueError) as error:
        raise LedgerInputError(f"cannot read {subsystems_path.name}: {error}") from error
    result = subprocess.run(["ctest", "--interactive-debug-mode", "0", "--test-dir",
                             str(build_dir), "-N", "-L", label,
                             "--show-only=json-v1"], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise LedgerInputError(f"ctest -N failed: {result.stderr.strip()}")
    selected = {test["name"] for test in json.loads(result.stdout).get("tests", [])}
    # ctest -N omits the command of a test whose executable is not built yet, so the command is
    # read from the CTestTestfile.cmake files configure wrote (both of CMake's add_test spellings).
    add_test = re.compile(r'^\s*add_test\((?:\[=\[(?P<name>[^\]]+)\]=\]|"(?P<qname>[^"]+)")\s+'
                          r'"(?P<command>[^"]+)"')
    targets: set[str] = set()
    tests: set[str] = set()
    root = build_dir.resolve()
    for testfile in build_dir.rglob("CTestTestfile.cmake"):
        for line in testfile.read_text(encoding="utf-8", errors="replace").splitlines():
            match = add_test.match(line)
            if not match:
                continue
            name = match.group("name") or match.group("qname")
            executable = Path(match.group("command"))
            native = executable.suffix.lower() == ".exe" and \
                executable.stem.startswith("test_") and root in executable.resolve().parents
            if name not in selected or not native or executable.stem in excluded or \
                    name in excluded_tests:
                continue
            targets.add(executable.stem)
            tests.add(name)
    if not targets:
        raise LedgerInputError(f"no native test is labeled {label} in {build_dir}")
    return sorted(targets), sorted(tests)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("command",
                        choices=("check", "update", "init", "lower", "report", "targets", "tests"))
    parser.add_argument("--summary", default="", help="llvm-cov export -summary-only JSON")
    parser.add_argument("--build-dir", default="build-cov", help="targets/tests: the coverage tree")
    parser.add_argument("--label", default="product", help="targets/tests: the CTest label")
    parser.add_argument("--root", default=str(REPO_ROOT),
                        help="the source tree the coverage build compiled (default: this repo)")
    parser.add_argument("--ledger", default=str(BASELINE_PATH))
    parser.add_argument("--tolerance", type=float, default=None, help="init: tolerance in points")
    parser.add_argument("--tolerance-reason", default="", help="init: how the tolerance was measured")
    parser.add_argument("--subsystem-tolerance", action="append", default=[], metavar="NAME=POINTS",
                        help="init: a subsystem's own tolerance, where its run-to-run jitter is "
                             "larger than the rest (say why in --tolerance-reason)")
    parser.add_argument("--junit", default="",
                        help="check/update/init: the run's CTest JUnit report (default: "
                             "ctest-junit.xml beside --summary)")
    parser.add_argument("--base-ref", default="",
                        help="check: compare the ledger with the one at this ref, not with the "
                             "version before its last change")
    parser.add_argument("--subsystem", action="append", default=[], metavar="NAME",
                        help="lower: a subsystem to take down to this run's rates")
    parser.add_argument("--reason", default="",
                        help="lower: the owner's ruling, the run, and its evidence that code "
                             "the ledger's run reached did not run there")
    args = parser.parse_args(sys.argv[1:] if argv is None else argv)
    ledger_path = Path(args.ledger)
    if args.command in ("targets", "tests"):
        try:
            targets, tests = coverage_selection(Path(args.build_dir), args.label,
                                                SUBSYSTEMS_PATH)
            if args.command == "targets":
                print(";".join(targets))
            else:
                print("^(" + "|".join(re.escape(name) for name in tests) + ")$")
        except LedgerInputError as error:
            print(f"COVERAGE LEDGER ERROR: {error}", file=sys.stderr)
            return 2
        return 0
    if not args.summary:
        parser.error(f"{args.command} needs --summary")
    try:
        subsystems = load_subsystems(SUBSYSTEMS_PATH)
        map_sha = subsystems_sha256(SUBSYSTEMS_PATH)
        measurement = measure(read_summary(Path(args.summary)), Path(args.root), subsystems)
        excluded = excluded_tests(SUBSYSTEMS_PATH)
        suites: dict[str, str] = {}
        # lower changes rates only and keeps the ledger's suites; a hosted run uploads no CTest
        # report, and its own ledger check already judged its suites.
        if args.command not in ("report", "lower"):
            suites = read_suites(Path(args.junit) if args.junit else
                                 Path(args.summary).parent / "ctest-junit.xml")
        if args.command == "init":
            if ledger_path.exists():
                raise LedgerInputError(f"{ledger_path.name} exists; it only moves up with 'update'")
            if args.tolerance is None or args.tolerance < 0 or not args.tolerance_reason.strip():
                raise LedgerInputError("init needs --tolerance and --tolerance-reason")
            overrides = parse_overrides(args.subsystem_tolerance, subsystems)
            write_ledger(ledger_from(measurement, args.tolerance, args.tolerance_reason, map_sha,
                                     overrides, suites), ledger_path)
            print("\n".join(table(measurement, None)))
            print(f"\nLedger written: {ledger_path.name}")
            return 0
        ledger = read_ledger(ledger_path) if ledger_path.exists() or args.command != "report" \
            else None
        if ledger is not None and args.command != "report":
            if ledger["subsystems_sha256"] != map_sha:
                raise LedgerInputError(
                    "coverage_subsystems.json changed since the ledger was written; a new "
                    "subsystem map is measured into a new ledger (delete it, then init) in its "
                    "own reviewed commit")
            previous = ratchet_history.previous_text(ledger_path, REPO_ROOT, args.base_ref)
            lowered = [] if previous is None else weakened(
                parse_ledger_text(previous, f"previous {ledger_path.name}"), ledger, excluded)
            if lowered:
                print(f"COVERAGE LEDGER FAILED: {ledger_path.name} asks less than the ledger it "
                      f"replaced; it moves up through 'update', and down only by a step 'lower' "
                      f"recorded:")
                for line in lowered:
                    print(f"  {line}")
                return 1
        if args.command == "lower":
            candidate = lowered_ledger(measurement, ledger, args.subsystem, args.reason)
    except (LedgerInputError, ratchet_history.HistoryError) as error:
        print(f"COVERAGE LEDGER ERROR: {error}")
        return 2
    if args.command == "lower":
        print("\n".join(table(measurement, candidate)))
        problems = compare(measurement, candidate, subsystems)
        if problems:
            print("\nCOVERAGE LEDGER FAILED:")
            for problem in problems:
                print(f"  {problem}")
            print("lower refused: this run would still fail against the lowered ledger")
            return 1
        write_ledger(candidate, ledger_path)
        for name in args.subsystem:
            step = candidate["lowered"][name]
            print(f"\nLowered {name}: lines {fmt(rate(step['from']['lines']))} -> "
                  f"{fmt(rate(step['to']['lines']))}, branches "
                  f"{fmt(rate(step['from']['branches']))} -> {fmt(rate(step['to']['branches']))}")
        return 0
    print("\n".join(table(measurement, ledger)))
    if args.command == "report":
        return 0
    problems = compare(measurement, ledger, subsystems) + compare_suites(suites, ledger, excluded)
    if problems:
        print("\nCOVERAGE LEDGER FAILED:")
        for problem in problems:
            print(f"  {problem}")
        if args.command == "update":
            print("update refused: the ledger only takes a run that passed")
        return 1
    if args.command == "update":
        raised = ledger_from(measurement, float(ledger["tolerance_pp"]),
                             ledger["tolerance_reason"], map_sha,
                             ledger.get("subsystem_tolerance_pp"), suites,
                             ledger.get("lowered"))
        # A rate inside the tolerance but under the ledger keeps the ledger's value, so repeated
        # updates cannot walk a subsystem down by the tolerance each time.
        for name, metrics in raised["subsystems"].items():
            recorded = ledger["subsystems"].get(name)
            if recorded is None:
                continue
            for metric in METRICS:
                was, now = rate(recorded[metric]), rate(metrics[metric])
                if was is not None and (now is None or now < was):
                    metrics[metric] = recorded[metric]
        write_ledger(raised, ledger_path)
        print(f"\nLedger raised to this run: {ledger_path.name}")
        return 0
    print(f"\nCOVERAGE LEDGER PASSED: {len(measurement.subsystems)} subsystems, "
          f"{len(measurement.files)} files, {len(ledger.get('suites', []))} suites")
    return 0


if __name__ == "__main__":
    sys.exit(main())
