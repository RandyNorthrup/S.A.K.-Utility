#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""clang-tidy finding ratchet: every current finding is baselined by identity, none may be added.

WHY THIS EXISTS
The project's full clang-tidy configuration (.clang-tidy at the root) has thousands of findings in
the first-party tree, so a zero-tolerance gate cannot be switched on, and a gate on the total count
lets a new finding through whenever an old one is fixed in the same change. This ratchet keys each
finding by WHERE it is and WHAT it says, and compares the live set with a committed baseline:

  * a finding not in the baseline fails, even when the total did not rise;
  * a baselined finding that no longer fires fails too, until the baseline is lowered with
    --update-baseline. The baseline is only ever lowered by that explicit update, which refuses
    to run while any new finding exists, so it can never take a finding in.

The pattern is adapted from earlier tooling by the same owner (identity-keyed sites, exact counts,
a fall needs a lowered baseline).

IDENTITY
A finding is (file, check, identity). The identity hashes the check, the diagnostic message and the
whitespace-collapsed text of the source line it points at. Line and column are left out, so a
finding keeps its identity when code above it moves; editing the flagged line changes it, so a
change that touches a line carrying a finding fixes the finding or fails. Equal identities in one
file are counted (a multiset).

The message is made checkout-neutral first (identity version 2): clang names some types by where
they are, "(lambda at W:\\l6\\repo\\src\\core\\x.cpp:652:17)", so a raw message changed with the
checkout's path (a baseline made on a test PC failed in CI's checkout) and with every line moved
above the lambda. A path inside the checkout becomes its repository-relative spelling, a path
outside it (Qt, vcpkg, the SDK) its file name, and the line and column after either are dropped.
The baseline records its identity version; a different one is a re-baseline, like a new LLVM.

SCOPES
  --mode full      every first-party translation unit (the nightly). Stale rows are checked for
                   every baselined file, headers included.
  --mode changed   the translation units for the given files (--files, or the files changed since
                   --base-ref). A changed .cpp is analyzed itself; a changed header is analyzed
                   through one translation unit that includes it (its own .cpp when it has one).
                   A changed .cpp the configured build does not compile (its CMake option is off:
                   CI's tidy configures SAK_WEB_HOST=ON, a local pre-check may build without it)
                   is named and not analyzed; one the configured build compiles but the database
                   lacks, or one no CMake file names, is an error.
                   New findings fail anywhere they appear. Stale rows are checked only for the
                   analyzed .cpp files: a header's findings depend on which translation units
                   include it, so only the full run can say one is gone.

Analysis runs scripts/run_clang_tidy.ps1 with -ConfigFile <root>/.clang-tidy for every TU (core
too: its src/core/.clang-tidy override only switches naming off, and the ratchet holds naming like
every other check). The run must be healthy: no compiler errors, no "Error while processing", and
every selected TU completed, or nothing is compared.

Exit codes: 0 pass; 1 the ratchet failed (new or stale findings); 2 the analysis or the inputs were
unusable (fail closed).
"""

from __future__ import annotations

import argparse
import hashlib
import html
import json
import os
import re
import subprocess
import sys
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

import ratchet_history

REPO_ROOT = Path(__file__).resolve().parent.parent
BASELINE_PATH = REPO_ROOT / "scripts" / "clang_tidy_baseline.txt"
CONFIG_PATH = REPO_ROOT / ".clang-tidy"
RUN_CLANG_TIDY = REPO_ROOT / "scripts" / "run_clang_tidy.ps1"
GENERATE_DB = REPO_ROOT / "scripts" / "generate_compile_commands.ps1"
TIDY_BUILD_DIR = "build-tidy"
DEFAULT_ANALYSIS_DIR = "build-tidy-ratchet"
BASELINE_SCHEMA = "sak-clang-tidy-baseline 1"
IDENTITY_HEX_CHARS = 16
IDENTITY_VERSION = 2
WARNINGS_AS_ERRORS = "-warnings-as-errors"
COMPILER_ERROR_CHECK = "clang-diagnostic-error"

DIAGNOSTIC_RE = re.compile(
    r"^(?P<file>(?:[A-Za-z]:)?[^:\r\n]+):(?P<line>\d+):(?P<col>\d+): "
    r"(?P<severity>warning|error): (?P<message>.*) \[(?P<checks>[A-Za-z0-9_.,+\-]+)\]\s*$")
# An error clang or clang-tidy reports outside any check: a located compiler error with no check
# name, or the tool's own "error:" / "Error:" line. Matched at the start of a line only, so source
# text clang echoes under a diagnostic ("read error: %1") is never taken for one.
ERROR_LINE_RE = re.compile(
    r"^(?:(?:[A-Za-z]:)?[^:\r\n]+:\d+:\d+: )?(?:fatal )?error: |^Error: ")
PROCESSING_ERROR_RE = re.compile(r"Error while processing")
SUMMARY_RE = re.compile(
    r"Running clang-tidy.*?for\s+(\d+)\s+files\s+out\s+of\s+(\d+)\s+in compilation database")
PROGRESS_RE = re.compile(r"(?m)^\[\s*(\d+)\s*/\s*(\d+)\s*\]")
FIRST_PARTY_RE = re.compile(r"^(src|include)/")
NOT_FIRST_PARTY_RE = re.compile(r"(^|/)(third_party|3rdparty|external|_archived)/")
SOURCE_SUFFIXES = (".cpp", ".c", ".cc", ".cxx")
HEADER_SUFFIXES = (".h", ".hpp", ".hxx")


class RatchetInputError(Exception):
    """The inputs cannot support a verdict (exit 2)."""


@dataclass(frozen=True)
class Finding:
    file: str
    line: int
    column: int
    check: str
    message: str
    identity: str

    def key(self) -> tuple[str, str, str]:
        return (self.file, self.check, self.identity)


@dataclass
class Baseline:
    llvm: str
    config_sha256: str
    rows: Counter = field(default_factory=Counter)
    identity: int = IDENTITY_VERSION


def repo_relative(path_text: str, root: Path = REPO_ROOT) -> str | None:
    """The repository-relative, forward-slashed spelling of a path, or None outside the repo."""
    path = Path(path_text)
    if not path.is_absolute():
        path = root / path
    try:
        resolved = os.path.normcase(os.path.normpath(str(path)))
        base = os.path.normcase(os.path.normpath(str(root)))
    except (OSError, ValueError):
        return None
    if not resolved.startswith(base + os.sep):
        return None
    relative = os.path.normpath(str(path))[len(os.path.normpath(str(root))) + 1:]
    return relative.replace("\\", "/")


def is_first_party(relative: str) -> bool:
    return bool(FIRST_PARTY_RE.match(relative)) and not NOT_FIRST_PARTY_RE.search(relative)


def normalized_text(text: str) -> str:
    return " ".join(text.split())


def check_key(raw_checks: str) -> str:
    names = [name for name in raw_checks.split(",") if name and name != WARNINGS_AS_ERRORS]
    if not names:
        raise RatchetInputError(f"diagnostic names no check: [{raw_checks}]")
    return ",".join(names)


# An absolute Windows path in a message, with the line and column clang appends to a location.
MESSAGE_PATH_RE = re.compile(r"(?<![\w])(?P<path>[A-Za-z]:[\\/][^\s'\"()<>|*?:]*)(?P<position>(?::\d+)+)?")


def checkout_neutral(message: str, roots: list[Path]) -> str:
    """The message with every absolute path made independent of where the tree is checked out."""
    def neutral(match: re.Match) -> str:
        path = match.group("path")
        for root in roots:
            relative = repo_relative(path, root)
            if relative is not None:
                return relative
        return path.replace("\\", "/").rsplit("/", 1)[-1]
    return MESSAGE_PATH_RE.sub(neutral, message)


def identity_of(check: str, message: str, line_text: str) -> str:
    material = "\x1f".join((check, normalized_text(message), normalized_text(line_text)))
    return hashlib.sha256(material.encode("utf-8")).hexdigest()[:IDENTITY_HEX_CHARS]


class SourceLines:
    """Reads each source once; identities depend on the text of the flagged line."""

    def __init__(self, root: Path) -> None:
        self.root = root
        self.cache: dict[str, list[str]] = {}

    def line(self, relative: str, number: int) -> str:
        if relative not in self.cache:
            path = self.root / relative
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except OSError as error:
                raise RatchetInputError(f"cannot read flagged source {relative}: {error}") from error
            self.cache[relative] = text.splitlines()
        lines = self.cache[relative]
        if number < 1 or number > len(lines):
            raise RatchetInputError(
                f"{relative}:{number}: finding points past the end of the file ({len(lines)} "
                f"lines); the log is not from this tree")
        return lines[number - 1]


@dataclass
class Analysis:
    findings: list[Finding]
    translation_units: int
    problems: list[str]


def parse_log(text: str, root: Path = REPO_ROOT, expected_units: int | None = None,
              log_root: Path | None = None) -> Analysis:
    """Parse a run-clang-tidy log into unique first-party findings and a health verdict.

    log_root is the checkout the log was produced in when that is not root (a log copied from a
    test PC); its sources must be the same commit, since identities read the flagged lines here."""
    problems: list[str] = []
    lines = text.splitlines()
    for line in lines:
        if PROCESSING_ERROR_RE.search(line):
            problems.append(f"clang-tidy could not process a translation unit: {line.strip()}")
        elif ERROR_LINE_RE.search(line) and not DIAGNOSTIC_RE.match(line):
            problems.append(f"error outside any check: {line.strip()}")
    summaries = SUMMARY_RE.findall(text)
    units = 0
    if len(summaries) != 1:
        problems.append(f"expected one run-clang-tidy summary line, found {len(summaries)}")
    else:
        selected, database = (int(value) for value in summaries[0])
        units = selected
        if selected != database:
            problems.append(f"run-clang-tidy selected {selected} of {database} translation units")
        if expected_units is not None and selected != expected_units:
            problems.append(f"expected {expected_units} translation units, the run had {selected}")
        completed = {int(match.group(1)) for match in PROGRESS_RE.finditer(text)
                     if int(match.group(2)) == selected}
        if len(completed) != selected or any(index < 1 or index > selected for index in completed):
            problems.append(f"completed {len(completed)} of {selected} translation units")

    sources = SourceLines(root)
    unique: dict[tuple, Finding] = {}
    for line in lines:
        match = DIAGNOSTIC_RE.match(line)
        if not match:
            continue
        check = check_key(match.group("checks"))
        if COMPILER_ERROR_CHECK in check.split(","):
            problems.append(f"compiler error: {line.strip()}")
            continue
        relative = repo_relative(match.group("file"), log_root or root)
        if relative is None or not is_first_party(relative):
            continue
        number = int(match.group("line"))
        message = match.group("message").strip()
        location = (relative, number, int(match.group("col")), check, message)
        if location in unique:
            continue
        roots = [root] if log_root is None else [log_root, root]
        identity = identity_of(check, checkout_neutral(message, roots), sources.line(relative, number))
        unique[location] = Finding(relative, number, int(match.group("col")), check, message,
                                   identity)
    findings = sorted(unique.values(), key=lambda f: (f.file, f.line, f.column, f.check))
    return Analysis(findings, units, problems)


def config_sha256(path: Path = CONFIG_PATH) -> str:
    data = path.read_bytes().replace(b"\r\n", b"\n")
    return hashlib.sha256(data).hexdigest()


def read_baseline(path: Path = BASELINE_PATH) -> Baseline:
    if not path.is_file():
        raise RatchetInputError(f"no baseline at {path}; create it with --init-baseline")
    return parse_baseline(path.read_text(encoding="ascii"), path.name)


def weakened(previous: Baseline, current: Baseline) -> list[str]:
    """Rows the current baseline accepts more of than the one it replaced.

    A changed LLVM version, .clang-tidy or identity version is a re-baseline (--init-baseline from a
    full run), so then the two are not comparable and nothing is reported."""
    if previous.llvm != current.llvm or previous.config_sha256 != current.config_sha256 or \
            previous.identity != current.identity:
        return []
    raised = []
    for key, count in sorted(current.rows.items()):
        if count > previous.rows.get(key, 0):
            raised.append(f"{key[0]}: [{key[1]}] {key[2]} accepted {count} time(s), was "
                          f"{previous.rows.get(key, 0)}")
    return raised


def parse_baseline(text: str, name: str) -> Baseline:
    lines = text.splitlines()
    if not lines or lines[0].strip() != f"# {BASELINE_SCHEMA}":
        raise RatchetInputError(f"{name}: not a '{BASELINE_SCHEMA}' baseline")
    header: dict[str, str] = {}
    rows: Counter = Counter()
    for number, line in enumerate(lines[1:], start=2):
        if line.startswith("#"):
            name, _, value = line[1:].partition(":")
            header[name.strip()] = value.strip()
            continue
        if not line.strip():
            continue
        parts = line.split("\t")
        if len(parts) != 4 or not parts[3].isdigit() or int(parts[3]) < 1:
            raise RatchetInputError(f"{name}:{number}: malformed row: {line!r}")
        file, check, identity, count = parts
        key = (file, check, identity)
        if key in rows:
            raise RatchetInputError(f"{name}:{number}: duplicate row for {file} {check}")
        rows[key] = int(count)
    for required in ("llvm", "config-sha256"):
        if required not in header:
            raise RatchetInputError(f"{name}: header lacks '{required}'")
    identity = header.get("identity", "1")
    if not identity.isdigit():
        raise RatchetInputError(f"{name}: identity version {identity!r} is not a number")
    return Baseline(header["llvm"], header["config-sha256"], rows, int(identity))


def write_baseline(baseline: Baseline, path: Path = BASELINE_PATH) -> None:
    total = sum(baseline.rows.values())
    out = [
        f"# {BASELINE_SCHEMA}",
        "# Accepted clang-tidy findings. Written only by scripts/clang_tidy_ratchet.py: lowered with",
        "# --update-baseline after a fix, never raised. Columns: file, check, identity, count.",
        f"# llvm: {baseline.llvm}",
        f"# config-sha256: {baseline.config_sha256}",
        f"# identity: {baseline.identity}",
        f"# total: {total}",
    ]
    for (file, check, identity), count in sorted(baseline.rows.items()):
        out.append(f"{file}\t{check}\t{identity}\t{count}")
    path.write_text("\n".join(out) + "\n", encoding="ascii", newline="\n")


@dataclass
class Comparison:
    new: list[Finding]
    stale: list[tuple[tuple[str, str, str], int]]


def compare(findings: list[Finding], baseline: Counter, exact_files: set[str] | None) -> Comparison:
    """New findings anywhere; stale rows only for files in exact_files (None = every file)."""
    remaining = Counter(baseline)
    new: list[Finding] = []
    for finding in findings:
        key = finding.key()
        if remaining[key] > 0:
            remaining[key] -= 1
        else:
            new.append(finding)
    stale = []
    for key, count in sorted(remaining.items()):
        if count <= 0:
            continue
        if exact_files is None or key[0] in exact_files:
            stale.append((key, count))
    return Comparison(new, stale)


def lowered(baseline: Counter, stale: list[tuple[tuple[str, str, str], int]]) -> Counter:
    rows = Counter(baseline)
    for key, count in stale:
        rows[key] -= count
        if rows[key] <= 0:
            del rows[key]
    return rows


# ------------------------------------------------------------------------------------------------
# Selecting translation units
# ------------------------------------------------------------------------------------------------

def database_units(database: Path, root: Path = REPO_ROOT) -> list[str]:
    """First-party TU paths (repo-relative) in a compile_commands.json, de-duplicated."""
    try:
        entries = json.loads(database.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise RatchetInputError(f"cannot read {database}: {error}") from error
    units: list[str] = []
    seen: set[str] = set()
    for entry in entries:
        file = entry.get("file", "")
        if not os.path.isabs(file):
            file = os.path.join(entry.get("directory", ""), file)
        relative = repo_relative(file, root)
        if relative is None or not is_first_party(relative):
            continue
        # run_clang_tidy.ps1 prunes entries whose source is gone; count the same set.
        if not relative.endswith(SOURCE_SUFFIXES) or relative.lower() in seen or \
                not (root / relative).is_file():
            continue
        seen.add(relative.lower())
        units.append(relative)
    return sorted(units)


def include_spellings(header: str) -> list[str]:
    """How a first-party header is spelled in an #include ("sak/x.h" for include/sak/x.h)."""
    if header.startswith("include/"):
        return [header[len("include/"):]]
    return [header]


def includers(header: str, units: list[str], root: Path = REPO_ROOT) -> list[str]:
    spellings = include_spellings(header)
    pattern = re.compile(r'^\s*#\s*include\s*[<"](' + "|".join(re.escape(s) for s in spellings)
                         + r')[>"]', re.MULTILINE)
    found = []
    for unit in units:
        try:
            text = (root / unit).read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        if pattern.search(text):
            found.append(unit)
    return found


def representative_unit(header: str, units: list[str], root: Path = REPO_ROOT) -> str | None:
    """The TU that analyzes a changed header: its own .cpp, else the first that includes it."""
    stem = Path(header).stem.lower()
    candidates = includers(header, units, root)
    for unit in candidates:
        if Path(unit).stem.lower() == stem:
            return unit
    return candidates[0] if candidates else None


# Folders of a configured Visual Studio tree that hold no project of the tree's own.
BUILD_TREE_SKIP_DIRS = {"cmakefiles", "vcpkg_installed", "release", "debug", "x64", "testing"}
CLCOMPILE_RE = re.compile(r'<ClCompile\s+Include="([^"]+)"')
# Folders of the checkout that hold no CMake file of the project's own.
CMAKE_SKIP_DIR_RE = re.compile(r"^(\.|build|vcpkg|node_modules|third_party|_archived)",
                               re.IGNORECASE)


def built_sources(vs_build_dir: str, root: Path = REPO_ROOT) -> set[str] | None:
    """The sources the configured Visual Studio tree compiles (every project's ClCompile items),
    repo-relative and lower-cased, or None when there is no configured tree to ask."""
    build = Path(vs_build_dir)
    if not build.is_absolute():
        build = root / build
    if not (build / "CMakeCache.txt").is_file():
        return None
    sources: set[str] = set()
    projects = 0
    for folder, subfolders, names in os.walk(build):
        subfolders[:] = [d for d in subfolders if d.lower() not in BUILD_TREE_SKIP_DIRS]
        for name in names:
            if not name.endswith(".vcxproj"):
                continue
            projects += 1
            try:
                text = (Path(folder) / name).read_text(encoding="utf-8", errors="replace")
            except OSError as error:
                raise RatchetInputError(f"cannot read {Path(folder) / name}: {error}") from error
            for match in CLCOMPILE_RE.finditer(text):
                relative = repo_relative(html.unescape(match.group(1)), root)
                if relative is not None:
                    sources.add(relative.lower())
    return sources if projects > 0 else None


def named_in_cmake(relative: str, root: Path = REPO_ROOT) -> bool:
    """Whether a CMake file of the project names @p relative, as written from its own folder."""
    for folder, subfolders, names in os.walk(root):
        subfolders[:] = [d for d in subfolders if not CMAKE_SKIP_DIR_RE.match(d)]
        for name in names:
            if name != "CMakeLists.txt" and not name.endswith(".cmake"):
                continue
            here = Path(folder)
            spelling = os.path.relpath(root / relative, here).replace("\\", "/")
            try:
                text = (here / name).read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            if spelling in text or relative in text:
                return True
    return False


def unbuilt_source_note(relative: str, built: set[str] | None, root: Path = REPO_ROOT) -> str:
    """Why a changed source missing from the compilation database is not analyzed. Raises when it
    should have been there: the configured tree compiles it, or nothing could tell."""
    if built is None:
        raise RatchetInputError(
            f"{relative} is not in the compilation database, and there is no configured Visual "
            f"Studio tree to say whether this configuration builds it; regenerate the database "
            f"(scripts/generate_compile_commands.ps1) or add the source to the build")
    if relative.lower() in built:
        raise RatchetInputError(
            f"{relative} is built by the configured tree but is not in the compilation database; "
            f"regenerate it (scripts/generate_compile_commands.ps1)")
    if not named_in_cmake(relative, root):
        raise RatchetInputError(
            f"{relative} is not in the compilation database and no CMake file names it; add the "
            f"source to the build")
    return (f"{relative}: this configuration does not build it (a CMake option is off), so it is "
            f"not analyzed here; a configuration that builds it analyzes it")


@dataclass
class Selection:
    units: list[str]
    exact_files: set[str]
    notes: list[str]


def select_changed(files: list[str], units: list[str], root: Path = REPO_ROOT,
                   built: set[str] | None = None) -> Selection:
    chosen: list[str] = []
    exact: set[str] = set()
    notes: list[str] = []
    known = {unit.lower(): unit for unit in units}
    for raw in files:
        relative = repo_relative(raw, root)
        if relative is None:
            raise RatchetInputError(f"not a path in this repository: {raw}")
        if not is_first_party(relative):
            continue
        if not (root / relative).is_file():
            notes.append(f"{relative}: deleted, nothing to analyze")
            continue
        if relative.endswith(SOURCE_SUFFIXES):
            unit = known.get(relative.lower())
            if unit is None:
                notes.append(unbuilt_source_note(relative, built, root))
                continue
            chosen.append(unit)
            exact.add(unit)
        elif relative.endswith(HEADER_SUFFIXES):
            unit = representative_unit(relative, units, root)
            if unit is None:
                notes.append(f"{relative}: no translation unit includes it, so clang-tidy cannot "
                             f"analyze it (neither can the full run)")
                continue
            chosen.append(unit)
            notes.append(f"{relative}: analyzed through {unit}")
    unique = sorted(set(chosen), key=str.lower)
    return Selection(unique, exact, notes)


def changed_since(base_ref: str, root: Path = REPO_ROOT) -> list[str]:
    result = subprocess.run(
        ["git", "diff", "--name-only", "--diff-filter=ACMR", f"{base_ref}...HEAD"],
        cwd=root, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RatchetInputError(f"git diff against {base_ref} failed: {result.stderr.strip()}")
    return [line for line in result.stdout.splitlines() if line.strip()]


# ------------------------------------------------------------------------------------------------
# Running clang-tidy
# ------------------------------------------------------------------------------------------------

def read_log(path: Path) -> str:
    """A run_clang_tidy.ps1 log. Windows PowerShell's *> writes UTF-16 with a byte-order mark;
    PowerShell 7 writes UTF-8."""
    data = path.read_bytes()
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        return data.decode("utf-16", errors="replace")
    return data.decode("utf-8-sig", errors="replace")


def powershell() -> str:
    return "powershell.exe"


def ensure_database(vs_build_dir: str, root: Path = REPO_ROOT) -> Path:
    database = root / TIDY_BUILD_DIR / "compile_commands.json"
    if database.is_file():
        return database
    print(f"{TIDY_BUILD_DIR}/compile_commands.json missing; generating it from {vs_build_dir}/")
    code = subprocess.run(
        [powershell(), "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
         str(GENERATE_DB), "-VsBuildDir", vs_build_dir], cwd=root, check=False).returncode
    if code != 0 or not database.is_file():
        raise RatchetInputError(f"generate_compile_commands.ps1 failed ({code})")
    return database


def include_filter(units: list[str]) -> str:
    return "(?i)/(" + "|".join(re.escape(unit) for unit in units) + ")$"


def run_analysis(units: list[str] | None, jobs: int, analysis_dir: str, log_path: Path,
                 root: Path = REPO_ROOT) -> str:
    """Run clang-tidy (all units when None) and return the log text."""
    if log_path.exists():
        log_path.unlink()
    command = [powershell(), "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
               "-File", str(RUN_CLANG_TIDY), "-ConfigFile", str(root / ".clang-tidy"),
               "-FirstPartyDir", analysis_dir, "-LogPath", str(log_path), "-Jobs", str(jobs),
               "-AllowAnalyzerFindings", "-GeneratedInputsOnly"]
    if units is not None:
        command += ["-IncludeFilter", include_filter(units)]
    code = subprocess.run(command, cwd=root, check=False).returncode
    if code != 0:
        raise RatchetInputError(f"run_clang_tidy.ps1 exited {code}; see {log_path}")
    if not log_path.is_file():
        raise RatchetInputError(f"clang-tidy wrote no log at {log_path}")
    return read_log(log_path)


def llvm_version() -> str:
    tidy = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "LLVM" / "bin" / "clang-tidy.exe"
    try:
        output = subprocess.run([str(tidy), "--version"], capture_output=True, text=True,
                                check=False).stdout
    except OSError as error:
        raise RatchetInputError(f"cannot run {tidy}: {error}") from error
    match = re.search(r"version\s+(\d+\.\d+\.\d+)", output)
    if not match:
        raise RatchetInputError(f"cannot read the clang-tidy version from: {output.strip()!r}")
    return match.group(1)


# ------------------------------------------------------------------------------------------------
# Reports
# ------------------------------------------------------------------------------------------------

def primary_check(check: str) -> str:
    return check.split(",")[0]


def summarize(findings: list[Finding]) -> list[str]:
    by_check = Counter(primary_check(f.check) for f in findings)
    files = {f.file for f in findings}
    out = [f"{len(findings)} finding(s) in {len(files)} file(s)"]
    for check, count in sorted(by_check.items(), key=lambda item: (-item[1], item[0])):
        out.append(f"  {count:6d}  {check}")
    return out


def write_inventory(path: Path, findings: list[Finding], units: int) -> None:
    payload = {
        "schema": "sak-clang-tidy-inventory 1",
        "translation_units": units,
        "total": len(findings),
        "findings": [
            {"file": f.file, "line": f.line, "column": f.column, "check": f.check,
             "message": f.message, "identity": f.identity} for f in findings],
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=1) + "\n", encoding="utf-8")


def report_comparison(result: Comparison, limit: int = 200) -> None:
    if result.new:
        print(f"\nNEW clang-tidy findings ({len(result.new)}): fix them; the baseline never "
              f"takes a finding in")
        for finding in result.new[:limit]:
            print(f"  {finding.file}:{finding.line}:{finding.column}: [{finding.check}] "
                  f"{finding.message}")
        if len(result.new) > limit:
            print(f"  ... and {len(result.new) - limit} more")
    if result.stale:
        count = sum(n for _, n in result.stale)
        print(f"\nFIXED but still baselined ({count}): lower the baseline with "
              f"'python scripts/clang_tidy_ratchet.py --mode changed --files <files> "
              f"--update-baseline' (a header: a full run, --mode full --update-baseline)")
        for (file, check, identity), n in result.stale[:limit]:
            print(f"  {file}: [{check}] {identity} x{n}")


# ------------------------------------------------------------------------------------------------
# Entry point
# ------------------------------------------------------------------------------------------------

def parse_arguments(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--mode", choices=("full", "changed"), required=True)
    parser.add_argument("--files", nargs="*", default=None,
                        help="changed mode: the changed files (pre-commit passes them)")
    parser.add_argument("--base-ref", default="",
                        help="changed mode: analyze the files changed since this ref")
    parser.add_argument("--vs-build-dir", default="build",
                        help="configured Visual Studio tree the compile database mirrors")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    parser.add_argument("--analysis-dir", default=DEFAULT_ANALYSIS_DIR)
    parser.add_argument("--from-log", default="",
                        help="parse this existing run-clang-tidy log instead of running clang-tidy "
                             "(full mode; the log must come from this tree)")
    parser.add_argument("--log-root", default="",
                        help="with --from-log: the checkout the log was produced in, when it was "
                             "another copy of this commit")
    parser.add_argument("--inventory", default="",
                        help="write every finding with its location to this JSON file")
    parser.add_argument("--update-baseline", action="store_true",
                        help="lower the baseline to what still fires (refused while any finding "
                             "is new)")
    parser.add_argument("--init-baseline", action="store_true",
                        help="write the baseline from scratch: only when none exists or the "
                             "recorded LLVM version or .clang-tidy differs")
    parser.add_argument("--llvm-version", default="",
                        help="the clang-tidy version that produced --from-log")
    args = parser.parse_args(argv)
    if args.update_baseline and args.init_baseline:
        parser.error("--update-baseline and --init-baseline are exclusive")
    if args.mode == "changed" and args.files is None and not args.base_ref:
        parser.error("changed mode needs --files or --base-ref")
    if args.from_log and args.mode != "full":
        parser.error("--from-log is a full-mode input")
    if args.init_baseline and args.mode != "full":
        parser.error("--init-baseline needs a full run")
    return args


def analyze(args: argparse.Namespace) -> tuple[Analysis, set[str] | None, str]:
    log_dir = REPO_ROOT / args.analysis_dir
    if args.from_log:
        version = args.llvm_version or llvm_version()
        text = read_log(Path(args.from_log))
        log_root = Path(args.log_root) if args.log_root else None
        return parse_log(text, REPO_ROOT, log_root=log_root), None, version
    version = llvm_version()
    files: list[str] = []
    if args.mode == "changed":
        files = args.files if args.files is not None else changed_since(args.base_ref, REPO_ROOT)
        relevant = [f for f in files if (r := repo_relative(f, REPO_ROOT)) is not None and
                    is_first_party(r) and r.endswith(SOURCE_SUFFIXES + HEADER_SUFFIXES)]
        if not relevant:
            # Nothing to compile; the baseline and its history are still checked by main().
            print("No first-party C or C++ file changed; no translation unit to analyze.")
            return Analysis([], 0, []), set(), version
    database = ensure_database(args.vs_build_dir, REPO_ROOT)
    units = database_units(database, REPO_ROOT)
    if args.mode == "full":
        log_dir.mkdir(parents=True, exist_ok=True)
        text = run_analysis(None, args.jobs, args.analysis_dir, log_dir / "clang-tidy-full.log",
                            REPO_ROOT)
        return parse_log(text, REPO_ROOT, expected_units=len(units)), None, version
    built = built_sources(args.vs_build_dir, REPO_ROOT)
    selection = select_changed(files, units, REPO_ROOT, built)
    for note in selection.notes:
        print(f"note: {note}")
    if not selection.units:
        print("No first-party translation unit to analyze for these files.")
        return Analysis([], 0, []), set(), version
    print(f"Analyzing {len(selection.units)} translation unit(s): "
          + ", ".join(selection.units[:20]) + (" ..." if len(selection.units) > 20 else ""))
    log_dir.mkdir(parents=True, exist_ok=True)
    text = run_analysis(selection.units, args.jobs, args.analysis_dir,
                        log_dir / "clang-tidy-changed.log", REPO_ROOT)
    return (parse_log(text, REPO_ROOT, expected_units=len(selection.units)),
            selection.exact_files, version)


def main(argv: list[str] | None = None) -> int:
    args = parse_arguments(sys.argv[1:] if argv is None else argv)
    try:
        analysis, exact_files, version = analyze(args)
    except RatchetInputError as error:
        print(f"CLANG-TIDY RATCHET ERROR: {error}")
        return 2
    if analysis.problems:
        print("CLANG-TIDY RATCHET ERROR: the analysis is not healthy, so nothing was compared:")
        for problem in analysis.problems[:60]:
            print(f"  {problem}")
        return 2
    for line in summarize(analysis.findings):
        print(line)
    if args.inventory:
        write_inventory(Path(args.inventory), analysis.findings, analysis.translation_units)
    current_config = config_sha256(CONFIG_PATH)

    if args.init_baseline:
        if BASELINE_PATH.is_file():
            try:
                existing = read_baseline(BASELINE_PATH)
            except RatchetInputError as error:
                print(f"CLANG-TIDY RATCHET ERROR: {error}")
                return 2
            if existing.llvm == version and existing.config_sha256 == current_config and \
                    existing.identity == IDENTITY_VERSION:
                print("CLANG-TIDY RATCHET ERROR: a baseline for this LLVM version, this "
                      ".clang-tidy and this identity version exists; it is lowered with "
                      "--update-baseline, never rewritten")
                return 2
        rows = Counter(finding.key() for finding in analysis.findings)
        write_baseline(Baseline(version, current_config, rows), BASELINE_PATH)
        print(f"Baseline written: {sum(rows.values())} finding(s), {BASELINE_PATH.name}")
        return 0

    try:
        baseline = read_baseline(BASELINE_PATH)
    except RatchetInputError as error:
        print(f"CLANG-TIDY RATCHET ERROR: {error}")
        return 2
    if baseline.llvm != version or baseline.config_sha256 != current_config or \
            baseline.identity != IDENTITY_VERSION:
        print(f"CLANG-TIDY RATCHET ERROR: the baseline is for LLVM {baseline.llvm}, .clang-tidy "
              f"{baseline.config_sha256[:12]} and identity version {baseline.identity}; this run is "
              f"LLVM {version}, {current_config[:12]} and identity version {IDENTITY_VERSION}. A tool, "
              f"config or identity change is re-baselined with a full run and --init-baseline, as "
              f"its own reviewed commit.")
        return 2
    try:
        previous_text = ratchet_history.previous_text(BASELINE_PATH, REPO_ROOT, args.base_ref)
        raised = [] if previous_text is None else weakened(
            parse_baseline(previous_text, f"previous {BASELINE_PATH.name}"), baseline)
    except (ratchet_history.HistoryError, RatchetInputError) as error:
        print(f"CLANG-TIDY RATCHET ERROR: cannot compare with the previous baseline: {error}")
        return 2
    if raised:
        print(f"\nCLANG-TIDY RATCHET FAILED: {BASELINE_PATH.name} accepts findings the baseline "
              f"it replaced did not; it is only ever lowered (--update-baseline):")
        for line in raised[:200]:
            print(f"  {line}")
        return 1
    result = compare(analysis.findings, baseline.rows, exact_files)
    report_comparison(result)
    if args.update_baseline:
        if result.new:
            print("\nCLANG-TIDY RATCHET FAILED: --update-baseline refused; fix the new findings "
                  "first (the baseline only goes down)")
            return 1
        rows = lowered(baseline.rows, result.stale)
        write_baseline(Baseline(baseline.llvm, baseline.config_sha256, rows), BASELINE_PATH)
        print(f"\nBaseline lowered: {sum(baseline.rows.values())} -> {sum(rows.values())}")
        return 0
    if result.new or result.stale:
        print("\nCLANG-TIDY RATCHET FAILED")
        return 1
    scope = "every translation unit" if exact_files is None else \
        f"{analysis.translation_units} translation unit(s)"
    print(f"\nCLANG-TIDY RATCHET PASSED: {len(analysis.findings)} finding(s) over {scope}, all "
          f"baselined; baseline total {sum(baseline.rows.values())}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
