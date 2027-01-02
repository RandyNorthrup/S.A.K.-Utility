#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Generated mutation testing (R5-G18) over the high-risk subsystems, with a survivor ratchet.

The hand-written catalogs under scripts/mutation_catalogs/ prove that the mutants a person thought
of are killed. They cannot measure a suite: every mutant in them was chosen, most of them after a
test was written to kill it, so their score is 100% by construction. This sweep GENERATES mutants
from operator rules over whole files, runs each through the existing harness
(scripts/run_mutation_test.py --sweep-report: snapshot, arm, build, test, byte-exact restore), and
reports a mutation score per subsystem with every surviving mutant named.

No established C++ mutation tool runs here: Mull and Dextool need a clang-built Linux or macOS
toolchain, and this product builds with MSVC on Windows only. The rules below are the classic
operator set, applied as text so each mutant is one find/replace the harness already knows how to
apply and undo.

OPERATORS (each occurrence on a line is its own mutant)
  ROR   relational:  == <-> !=,  < -> <=,  <= -> <,  > -> >=,  >= -> >   (spaced binary operators)
  LCR   logical:     && <-> ||
  UOI   negation:    !x -> x
  COND  condition:   if (c) -> if (!(c))           (single-line conditions; not if constexpr)
  BOOL  literal:     return true <-> return false,  = true <-> = false
  AOR   arithmetic:  + <-> -,  * <-> /             (not on lines that build text)
  SDL   statement:   a call statement -> {}       (a line that is one call ending in ');')
Comments, string and character literals, preprocessor lines and Q_ASSERT/assert lines are never
mutated.

SAMPLING
A subsystem may set "sample": N. The candidates are ordered by their identity hash and the first
N run, so the sample is spread across the file, the same on every run, and an edit to one function
changes only the mutants on the lines it edited. The report says how many were generated and how
many ran.

RATCHET (scripts/mutation_sweep_baseline.json)
For each subsystem the baseline records the score and the identity of every surviving mutant. A
run fails when a mutant survives that the baseline does not list (a new hole, or a known one that
moved onto a new line), or when the score falls below the baseline's. --update-baseline rewrites a
subsystem's entry from a COMPLETE run that passed; a run that failed is never written.

Usage:
    python scripts/mutation_sweep.py list
    python scripts/mutation_sweep.py generate --subsystem command-guard
    python scripts/mutation_sweep.py run --subsystem command-guard [--resume] [--update-baseline]
    python scripts/mutation_sweep.py run --all
    python scripts/mutation_sweep.py check   (re-score the last reports against the baseline)

Exit codes: 0 pass; 1 the ratchet failed (new survivor or lower score); 2 the run was unusable.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

import ratchet_history

REPO_ROOT = Path(__file__).resolve().parent.parent
CONFIG_PATH = REPO_ROOT / "scripts" / "mutation_sweep.json"
BASELINE_PATH = REPO_ROOT / "scripts" / "mutation_sweep_baseline.json"
HARNESS = REPO_ROOT / "scripts" / "run_mutation_test.py"
BASELINE_SCHEMA = "sak-mutation-sweep-baseline 1"
IDENTITY_HEX_CHARS = 12
# Raise when an operator rule changes: a baseline measured under other rules is not comparable.
GENERATOR_VERSION = 1
MAX_CONTEXT_LINES = 6

SKIP_LINE_RE = re.compile(r"\b(Q_ASSERT|Q_ASSERT_X|assert|static_assert|Q_UNREACHABLE)\b")
TEXT_BUILDING_RE = re.compile(r"QString|QStringLiteral|QLatin1|\.arg\(|tr\(|std::string|\"")
ROR_RE = re.compile(r"(?<=\s)(==|!=|<=|>=|<|>)(?=\s)")
LCR_RE = re.compile(r"(?<=\s)(&&|\|\|)(?=\s)")
UOI_RE = re.compile(r"(?<=[\s(])!(?=[A-Za-z_(:])")
BOOL_RE = re.compile(r"(?<=\breturn )(true|false)(?=;)|(?<== )(true|false)(?=;)")
AOR_RE = re.compile(r"(?<=\s)([+\-*/])(?=\s)")
CALL_STATEMENT_RE = re.compile(r"^(\s*)[A-Za-z_][\w:]*(?:(?:\.|->)[A-Za-z_]\w*)*\s*\(.*\);\s*$")
ROR_SWAP = {"==": "!=", "!=": "==", "<": "<=", "<=": "<", ">": ">=", ">=": ">"}
LCR_SWAP = {"&&": "||", "||": "&&"}
AOR_SWAP = {"+": "-", "-": "+", "*": "/", "/": "*"}
BOOL_SWAP = {"true": "false", "false": "true"}
DECLARATION_START_RE = re.compile(
    r"^\s*(return|if|for|while|switch|case|else|do|try|catch|throw|delete|new|co_return|goto)\b")


class SweepError(Exception):
    """The sweep cannot produce a verdict (exit 2)."""


@dataclass(frozen=True)
class Mutant:
    file: str
    line: int
    operator: str
    original: str
    mutated: str
    identity: str

    @property
    def id(self) -> str:
        return f"{self.operator.lower()}-{self.identity}"


def mask_code(line: str, in_block_comment: bool) -> tuple[str, bool]:
    """The line with comments and string/char literal contents blanked (same length)."""
    out = []
    i = 0
    state = "block" if in_block_comment else "code"
    quote = ""
    while i < len(line):
        char = line[i]
        pair = line[i:i + 2]
        if state == "block":
            if pair == "*/":
                out.append("  ")
                i += 2
                state = "code"
                continue
            out.append(" ")
        elif state == "string":
            if char == "\\":
                out.append("  ")
                i += 2
                continue
            if char == quote:
                state = "code"
                out.append(char)
            else:
                out.append(" ")
        else:
            if pair == "//":
                out.append(" " * (len(line) - i))
                break
            if pair == "/*":
                out.append("  ")
                i += 2
                state = "block"
                continue
            if char in "\"'":
                # A raw string or a digit separator is left to the conservative masks below.
                if char == "'" and i > 0 and line[i - 1].isalnum():
                    out.append(char)
                else:
                    state, quote = "string", char
                    out.append(char)
            else:
                out.append(char)
        i += 1
    masked = "".join(out)[:len(line)]
    return masked.ljust(len(line)), state == "block"


def condition_span(masked: str, start: int) -> tuple[int, int] | None:
    """(open, close) of the parenthesized condition beginning at masked[start] == '('."""
    depth = 0
    for index in range(start, len(masked)):
        if masked[index] == "(":
            depth += 1
        elif masked[index] == ")":
            depth -= 1
            if depth == 0:
                return start, index
    return None


def line_mutations(line: str, masked: str) -> list[tuple[str, str]]:
    """(operator, mutated line) for every applicable rule and occurrence."""
    results: list[tuple[str, str]] = []
    stripped = masked.strip()
    if not stripped or stripped.startswith("#") or SKIP_LINE_RE.search(masked):
        return results

    def swap(regex: re.Pattern, table: dict[str, str], name: str) -> None:
        for match in regex.finditer(masked):
            token = match.group(0)
            if token not in table:
                continue
            results.append((name, line[:match.start()] + table[token] + line[match.end():]))

    swap(ROR_RE, ROR_SWAP, "ROR")
    swap(LCR_RE, LCR_SWAP, "LCR")
    for match in UOI_RE.finditer(masked):
        results.append(("UOI", line[:match.start()] + line[match.end():]))
    for match in re.finditer(r"\bif \(", masked):
        if masked[match.end():].startswith("constexpr"):
            continue
        span = condition_span(masked, match.end() - 1)
        if span is None:
            continue
        open_index, close_index = span
        condition = masked[open_index + 1:close_index]
        if ";" in condition or re.search(r"\b(auto|const)\s", condition):
            continue
        original = line[open_index + 1:close_index]
        results.append(("COND", line[:open_index + 1] + "!(" + original + ")" + line[close_index:]))
    for match in BOOL_RE.finditer(masked):
        token = match.group(0)
        results.append(("BOOL", line[:match.start()] + BOOL_SWAP[token] + line[match.end():]))
    if not TEXT_BUILDING_RE.search(line):
        swap(AOR_RE, AOR_SWAP, "AOR")
    call = CALL_STATEMENT_RE.match(masked)
    if call and not DECLARATION_START_RE.match(masked) and masked.count("(") == masked.count(")"):
        results.append(("SDL", call.group(1) + "{}"))
    return results


def generate_file(relative: str, root: Path = REPO_ROOT) -> list[Mutant]:
    path = root / relative
    try:
        text = path.read_text(encoding="utf-8", newline="")
    except OSError as error:
        raise SweepError(f"cannot read {relative}: {error}") from error
    text = text.replace("\r\n", "\n")
    lines = text.split("\n")
    mutants: list[Mutant] = []
    in_block = False
    seen: set[str] = set()
    for index, line in enumerate(lines):
        masked, in_block = mask_code(line, in_block)
        occurrence: dict[str, int] = {}
        for operator, mutated in line_mutations(line, masked):
            if mutated == line:
                continue
            key = f"{operator}\x1f{' '.join(line.split())}\x1f{' '.join(mutated.split())}"
            occurrence[key] = occurrence.get(key, 0) + 1
            material = f"{relative}\x1f{key}\x1f{occurrence[key]}"
            identity = hashlib.sha256(material.encode("utf-8")).hexdigest()[:IDENTITY_HEX_CHARS]
            if identity in seen:
                continue
            seen.add(identity)
            mutants.append(Mutant(relative, index + 1, operator, line, mutated, identity))
    return mutants


def unique_find(lines: list[str], index: int, mutated_line: str, text: str) -> tuple[str, str]:
    """A find/replace pair whose find occurs exactly once: the line, widened upward as needed."""
    for extra in range(MAX_CONTEXT_LINES):
        first = max(0, index - extra)
        find = "\n".join(lines[first:index + 1])
        if text.count(find) == 1:
            replace = "\n".join(lines[first:index] + [mutated_line])
            return find, replace
        if first == 0:
            break
    for extra in range(1, MAX_CONTEXT_LINES):
        last = min(len(lines) - 1, index + extra)
        find = "\n".join(lines[index:last + 1])
        if text.count(find) == 1:
            replace = "\n".join([mutated_line] + lines[index + 1:last + 1])
            return find, replace
    raise SweepError(f"line {index + 1} cannot be located uniquely")


# ------------------------------------------------------------------------------------------------
# Configuration, catalogs and reports
# ------------------------------------------------------------------------------------------------

def load_config(path: Path = CONFIG_PATH) -> dict:
    try:
        config = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SweepError(f"cannot read {path.name}: {error}") from error
    names = [s["name"] for s in config.get("subsystems", [])]
    if not names or len(names) != len(set(names)):
        raise SweepError(f"{path.name}: subsystems must be a nonempty list with unique names")
    return config


def subsystem_config(config: dict, name: str) -> dict:
    for subsystem in config["subsystems"]:
        if subsystem["name"] == name:
            return subsystem
    raise SweepError(f"no subsystem named {name}; see 'list'")


def candidates(subsystem: dict, root: Path = REPO_ROOT) -> list[Mutant]:
    mutants: list[Mutant] = []
    for relative in subsystem["files"]:
        mutants.extend(generate_file(relative, root))
    return mutants


def selected(subsystem: dict, mutants: list[Mutant]) -> list[Mutant]:
    sample = subsystem.get("sample")
    ordered = sorted(mutants, key=lambda m: m.identity)
    return ordered if sample is None else ordered[:int(sample)]


def output_dir(config: dict, root: Path = REPO_ROOT) -> Path:
    return root / config.get("output_dir", "build/mutation-sweep")


def write_catalog(config: dict, subsystem: dict, mutants: list[Mutant],
                  root: Path = REPO_ROOT) -> Path:
    texts: dict[str, tuple[str, list[str]]] = {}
    entries = []
    for mutant in mutants:
        if mutant.file not in texts:
            text = (root / mutant.file).read_text(encoding="utf-8", newline="").replace("\r\n", "\n")
            texts[mutant.file] = (text, text.split("\n"))
        text, lines = texts[mutant.file]
        find, replace = unique_find(lines, mutant.line - 1, mutant.mutated, text)
        entries.append({"id": mutant.id, "file": mutant.file, "find": find, "replace": replace,
                        "expect": "killed",
                        "why": f"generated {mutant.operator} at line {mutant.line}"})
    catalog = {
        "build_dir": config.get("build_dir", "build"),
        "config": config.get("config", "Release"),
        "target": subsystem["target"],
        "ctest_regex": subsystem["ctest_regex"],
        "mutants": entries,
    }
    if subsystem.get("qt_functions"):
        catalog["qt_functions"] = subsystem["qt_functions"]
    directory = output_dir(config, root)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / f"{subsystem['name']}.catalog.json"
    path.write_text(json.dumps(catalog, indent=1) + "\n", encoding="utf-8")
    return path


def read_report(path: Path) -> dict:
    try:
        report = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SweepError(f"cannot read the sweep report {path}: {error}") from error
    if report.get("schema") != "sak-mutation-sweep-report 1":
        raise SweepError(f"{path} is not a sweep report")
    return report


@dataclass
class Score:
    generated: int
    ran: int
    killed: int
    survived: int
    stillborn: int
    survivors: list[str]
    complete: bool

    @property
    def score(self) -> float | None:
        decided = self.killed + self.survived
        return None if decided == 0 else 100.0 * self.killed / decided


def score_of(report: dict, generated: int) -> Score:
    verdicts = {r["id"]: r["verdict"] for r in report["results"]}
    survivors = sorted(i for i, v in verdicts.items() if v == "SURVIVED")
    return Score(generated, len(verdicts),
                 sum(1 for v in verdicts.values() if v == "KILLED"), len(survivors),
                 sum(1 for v in verdicts.values() if v == "STILLBORN"), survivors,
                 bool(report.get("complete")))


def read_baseline(path: Path = BASELINE_PATH) -> dict:
    if not path.is_file():
        return {"schema": BASELINE_SCHEMA, "subsystems": {}}
    try:
        baseline = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SweepError(f"cannot read {path.name}: {error}") from error
    if baseline.get("schema") != BASELINE_SCHEMA:
        raise SweepError(f"{path.name} is not a '{BASELINE_SCHEMA}' file")
    return baseline


def fingerprint(subsystem: dict) -> str:
    """What a subsystem's score depends on besides the code: its entry and the operator rules."""
    material = json.dumps(subsystem, sort_keys=True) + f"\x1fgenerator {GENERATOR_VERSION}"
    return hashlib.sha256(material.encode("utf-8")).hexdigest()


def weakened(previous: dict, current: dict) -> list[str]:
    """Where the current baseline accepts more than the one it replaced (same fingerprint only)."""
    problems = []
    for name, entry in sorted(current.get("subsystems", {}).items()):
        before = previous.get("subsystems", {}).get(name)
        if before is None or before.get("fingerprint") != entry.get("fingerprint"):
            continue
        for survivor in sorted(set(entry["survivors"]) - set(before["survivors"])):
            problems.append(f"{name}: accepts survivor {survivor}, which the baseline it replaced "
                            f"did not")
        if entry["score"] is not None and before["score"] is not None and \
                entry["score"] + 1e-9 < before["score"]:
            problems.append(f"{name}: score lowered from {before['score']:.2f}% to "
                            f"{entry['score']:.2f}%")
    return problems


def check_history(baseline: dict, base_ref: str = "") -> list[str]:
    try:
        text = ratchet_history.previous_text(BASELINE_PATH, REPO_ROOT, base_ref)
        previous = None if text is None else json.loads(text)
    except (ratchet_history.HistoryError, ValueError) as error:
        raise SweepError(f"cannot compare with the previous baseline: {error}") from error
    return [] if previous is None else weakened(previous, baseline)


def compare(name: str, score: Score, baseline: dict, subsystem: dict) -> list[str]:
    recorded = baseline["subsystems"].get(name)
    if recorded is None:
        return [f"{name}: not in the baseline; record it with --update-baseline after review"]
    if recorded.get("fingerprint") != fingerprint(subsystem):
        return [f"{name}: its entry in mutation_sweep.json or the operator rules changed since "
                f"the baseline; record the new run with --update-baseline after review"]
    problems = []
    known = set(recorded["survivors"])
    for survivor in score.survivors:
        if survivor not in known:
            problems.append(f"{name}: new surviving mutant {survivor}")
    if score.score is not None and recorded["score"] is not None and \
            score.score + 1e-9 < recorded["score"]:
        problems.append(f"{name}: score fell from {recorded['score']:.2f}% to {score.score:.2f}%")
    return problems


def describe(name: str, score: Score, mutants: dict[str, Mutant]) -> list[str]:
    value = "n/a" if score.score is None else f"{score.score:.1f}%"
    out = [f"{name}: score {value} ({score.killed} killed, {score.survived} survived, "
           f"{score.stillborn} stillborn; {score.ran} run of {score.generated} generated)"]
    for survivor in score.survivors:
        mutant = mutants.get(survivor)
        if mutant is None:
            out.append(f"  SURVIVED {survivor}")
        else:
            out.append(f"  SURVIVED {survivor} {mutant.file}:{mutant.line} [{mutant.operator}] "
                       f"{mutant.original.strip()}  ->  {mutant.mutated.strip()}")
    return out


# ------------------------------------------------------------------------------------------------
# Commands
# ------------------------------------------------------------------------------------------------

class BatchDone(Exception):
    """--max-mutants decided its batch; more selected mutants remain for the next --resume."""


def run_subsystem(config: dict, subsystem: dict, resume: bool,
                  max_mutants: int | None = None) -> tuple[Score, dict[str, Mutant]]:
    generated = candidates(subsystem)
    chosen = selected(subsystem, generated)
    by_id = {m.id: m for m in generated}
    directory = output_dir(config)
    report_path = directory / f"{subsystem['name']}.report.json"
    done: list[dict] = []
    part = directory / f"{subsystem['name']}.part.json"
    if resume:
        # A run stopped part-way (a reboot, a killed job) leaves its verdicts only in the part
        # report the harness rewrites after every mutant; both count.
        wanted = {m.id for m in chosen}
        for path in (report_path, part):
            if path.is_file():
                for result in read_report(path)["results"]:
                    if result["id"] in wanted and result["id"] not in {r["id"] for r in done}:
                        done.append(result)
    remaining = [m for m in chosen if m.id not in {r["id"] for r in done}]
    print(f"{subsystem['name']}: {len(generated)} generated, {len(chosen)} selected, "
          f"{len(done)} already decided, {len(remaining)} to run")
    # A batch keeps one run short enough to hold a shared test PC's build slot for a bounded
    # time; the next --resume picks up where it stopped.
    batch = remaining if max_mutants is None else remaining[:max_mutants]
    if remaining:
        catalog = write_catalog(config, subsystem, batch)
        # Keep what is decided in the report before the part report starts over.
        report_path.write_text(json.dumps(
            {"schema": "sak-mutation-sweep-report 1", "catalog": subsystem["name"],
             "complete": False, "results": done}, indent=1) + "\n", encoding="utf-8")
        if part.exists():
            part.unlink()
        code = subprocess.run([sys.executable, str(HARNESS), str(catalog), "--sweep-report",
                               str(part)], cwd=REPO_ROOT, check=False).returncode
        if not part.is_file():
            raise SweepError(f"{subsystem['name']}: the harness exited {code} and wrote no report")
        part_report = read_report(part)
        done.extend(part_report["results"])
        complete = code == 0 and bool(part_report.get("complete"))
    else:
        complete = True
    merged = {"schema": "sak-mutation-sweep-report 1", "catalog": subsystem["name"],
              "complete": complete and len(done) == len(chosen), "results": done}
    report_path.write_text(json.dumps(merged, indent=1) + "\n", encoding="utf-8")
    # The report now holds every verdict the part report did. A part report left behind would
    # be folded into the next --resume and bring back a verdict deliberately removed from the
    # report (a re-test after a test changed): the mutant would never run again.
    if part.exists():
        part.unlink()
    if not merged["complete"] and complete and len(batch) < len(remaining):
        raise BatchDone(f"{subsystem['name']}: batch of {len(batch)} decided, {len(done)} of "
                        f"{len(chosen)} in all; rerun with --resume for the rest")
    if not merged["complete"]:
        raise SweepError(f"{subsystem['name']}: the run stopped before every mutant was decided; "
                         f"rerun with --resume ({len(done)} of {len(chosen)} decided)")
    return score_of(merged, len(generated)), by_id


def command_run(args: argparse.Namespace) -> int:
    config = load_config()
    baseline = read_baseline(BASELINE_PATH)
    problems: list[str] = [] if args.update_baseline else check_history(baseline)
    names = [s["name"] for s in config["subsystems"]] if args.all else [args.subsystem]
    for name in names:
        subsystem = subsystem_config(config, name)
        score, mutants = run_subsystem(config, subsystem, args.resume, args.max_mutants)
        print("\n".join(describe(name, score, mutants)))
        found = compare(name, score, baseline, subsystem)
        if args.update_baseline:
            # A first record, or one whose entry or rules changed, is a new measurement. Within
            # one fingerprint the baseline takes no new survivor and no lower score.
            recorded = baseline["subsystems"].get(name)
            comparable = recorded is not None and \
                recorded.get("fingerprint") == fingerprint(subsystem)
            if comparable and found:
                problems.extend(found)
                print(f"{name}: --update-baseline refused; the baseline never takes a new survivor")
                continue
            baseline["subsystems"][name] = {
                "fingerprint": fingerprint(subsystem),
                "score": score.score, "generated": score.generated, "ran": score.ran,
                "killed": score.killed, "survived": score.survived, "stillborn": score.stillborn,
                "survivors": score.survivors}
            BASELINE_PATH.write_text(json.dumps(baseline, indent=2) + "\n", encoding="ascii",
                                     newline="\n")
            print(f"{name}: baseline written")
        else:
            problems.extend(found)
    if problems:
        print("\nMUTATION SWEEP FAILED:")
        for problem in problems:
            print(f"  {problem}")
        return 1
    print("\nMUTATION SWEEP PASSED")
    return 0


def command_check(_args: argparse.Namespace) -> int:
    config = load_config()
    baseline = read_baseline(BASELINE_PATH)
    problems: list[str] = check_history(baseline)
    for subsystem in config["subsystems"]:
        report_path = output_dir(config) / f"{subsystem['name']}.report.json"
        if not report_path.is_file():
            problems.append(f"{subsystem['name']}: no report at {report_path}")
            continue
        report = read_report(report_path)
        generated = candidates(subsystem)
        score = score_of(report, len(generated))
        if not score.complete:
            problems.append(f"{subsystem['name']}: the last run did not finish")
            continue
        print("\n".join(describe(subsystem["name"], score, {m.id: m for m in generated})))
        problems.extend(compare(subsystem["name"], score, baseline, subsystem))
    if problems:
        print("\nMUTATION SWEEP FAILED:")
        for problem in problems:
            print(f"  {problem}")
        return 1
    print("\nMUTATION SWEEP PASSED")
    return 0


def command_list(_args: argparse.Namespace) -> int:
    config = load_config()
    for subsystem in config["subsystems"]:
        generated = candidates(subsystem)
        chosen = selected(subsystem, generated)
        by_operator: dict[str, int] = {}
        for mutant in generated:
            by_operator[mutant.operator] = by_operator.get(mutant.operator, 0) + 1
        operators = ", ".join(f"{k} {v}" for k, v in sorted(by_operator.items()))
        print(f"{subsystem['name']}: {len(generated)} generated ({operators}); {len(chosen)} run; "
              f"files {', '.join(subsystem['files'])}; target {subsystem['target']}")
    return 0


def command_generate(args: argparse.Namespace) -> int:
    config = load_config()
    subsystem = subsystem_config(config, args.subsystem)
    chosen = selected(subsystem, candidates(subsystem))
    path = write_catalog(config, subsystem, chosen)
    print(f"{len(chosen)} mutants -> {path}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("list")
    generate = sub.add_parser("generate")
    generate.add_argument("--subsystem", required=True)
    run = sub.add_parser("run")
    group = run.add_mutually_exclusive_group(required=True)
    group.add_argument("--subsystem")
    group.add_argument("--all", action="store_true")
    run.add_argument("--resume", action="store_true")
    run.add_argument("--update-baseline", action="store_true")
    run.add_argument("--max-mutants", type=int, default=None,
                     help="with --resume: decide at most this many of the remaining mutants, then "
                          "exit 3 while more remain (a bounded batch)")
    sub.add_parser("check")
    args = parser.parse_args(sys.argv[1:] if argv is None else argv)
    if args.command == "run" and args.max_mutants is not None and \
            (args.max_mutants < 1 or not args.resume or args.all):
        parser.error("--max-mutants needs --resume, one --subsystem and a positive count")
    handlers = {"list": command_list, "generate": command_generate, "run": command_run,
                "check": command_check}
    try:
        return handlers[args.command](args)
    except BatchDone as done:
        print(f"MUTATION SWEEP BATCH DONE: {done}")
        return 3
    except SweepError as error:
        print(f"MUTATION SWEEP ERROR: {error}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
