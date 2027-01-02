#!/usr/bin/env python3
"""A clang-tidy burn-down wave: run over every translation unit in shards, then apply the fixes here.

docs/QUALITY_BURNDOWN.md ("How a wave is applied") is the procedure; this is its tooling. The heavy
part runs on hosted runners (.github/workflows/lint-wave.yml), one shard of the translation units
per job; everything else runs on any PC, without a build tree.

  run     one shard, on a machine with a configured tree: the ratchet's own analysis (root
          .clang-tidy, every check) over a share of the first-party units, with clang-tidy's fixes
          exported and never applied.
  merge   the downloaded shards into one: every shard's log must pass the ratchet's health check and
          the shards must cover the database's units exactly once, or nothing is written. Writes
          full.log, which scripts/clang_tidy_ratchet.py reads with --mode full --from-log (so the
          ratchet itself compares and lowers the baseline), and fixes.json.
  apply   the fixes of the chosen checks that may be applied, into the working tree, followed by
          clang-format. A fix is applied whole or not at all, and is dropped when it is in a file
          the --closed pattern or the third-party rule names, when its check changes meaning and a
          file is Partition Manager disk code, when two translation units disagree about it, when it
          overlaps another, when the check is readability-redundant-access-specifiers and a file
          holds a Qt class, when the check's own fix is known to be wrong (BY_HAND), and when it (or
          clang-format's reflow of it) changes a line that carries a finding the wave does not
          remove: the ratchet's identity hashes that line, so the survivor would read as new.
  overlong  the functions of the edited tree that lizard now rejects, as the line ranges apply's
          --leave takes: clang-format puts a list with a trailing comma on a line an element. Reset
          the tree and apply again without them; each is a hand fix (a smaller function).
  review  every token the working tree removed since a revision and did not put back, per file, to be
          read before anything is built.

The tree apply and review run in must be the commit the shards analyzed: fixes are byte offsets.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path, PureWindowsPath

import clang_tidy_ratchet as ratchet

REPO_ROOT = ratchet.REPO_ROOT
ACCESS_SPECIFIERS = "readability-redundant-access-specifiers"
TRAILING_COMMA = "readability-trailing-comma"
QT_CLASS_RE = re.compile(r"\bQ_(?:OBJECT|GADGET|NAMESPACE)\b|\bQ_SLOTS\b|\bQ_SIGNALS\b")
# Partition, flash, file-system (APFS, HFS+, ext), raw-device, disk and volume code: the files
# docs/QUALITY_BURNDOWN.md keeps meaning-changing fixes out of until they are recertified.
DISK_CODE_RE = re.compile(
    r"(^|/)(partition_|apfs_|hfs_|ext_|raw_|flash|aligned_buffer|elevated_helper_main|disk_|drive_|"
    r"volume_|ventoy_drive_writer|target_disk_guard|windows_usb_creator|image_flash|"
    r"run_virtual_disks|windows_continued_work|sak_apfs|sak_hfs|check_disk)")
# Checks whose fix only respells the same program. Any other check's fix stays out of disk code.
SYNTAX_ONLY = frozenset({
    TRAILING_COMMA,
    "readability-redundant-lambda-parameter-list",
    "readability-math-missing-parentheses",
    "readability-named-parameter",
    "readability-redundant-member-init",
    "modernize-use-designated-initializers",
    "modernize-return-braced-init-list",
    "modernize-use-auto",
    "modernize-raw-string-literal",
    "modernize-use-nodiscard",
})
# Checks whose fix makes clang-format break a list onto more lines.
LENGTHENS = frozenset({TRAILING_COMMA, "modernize-use-designated-initializers"})
# Checks whose exported fix (LLVM 23.1.3) does not hold up: the finding is fixed by hand.
BY_HAND = {
    "modernize-use-ranges": "leaves the commas of the arguments it removes",
    "cppcoreguidelines-use-default-member-init": "leaves the commas of the constructor's list",
    "misc-use-internal-linkage": "adds static, which misc-use-anonymous-namespace then reports, "
                                 "and does not see that another file declares the function",
}
# What two fixes that are right one by one have written together, or one wrong one alone.
BROKEN_TEXT_RE = re.compile(r",\s*,|\(\s*,|[:{]\s*,|\bconst (?:auto|[\w:]+) ?& ?const\b")
FORMAT_PASSES = 4
TOKEN_RE = re.compile(r'R"(\w*)\((?:.|\n)*?\)\1"|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'|'
                      r"//[^\n]*|/\*(?:.|\n)*?\*/|\w+|::|->|\S")


class WaveError(Exception):
    """The inputs cannot support the step (fail closed)."""


# ------------------------------------------------------------------------------------------------
# run: one shard
# ------------------------------------------------------------------------------------------------

def shard_units(units: list[str], index: int, count: int, root: Path = REPO_ROOT) -> list[str]:
    """Shard @p index of @p count: units largest first, each to the lightest shard so far."""
    if count < 1 or not 0 <= index < count:
        raise WaveError(f"shard {index} of {count} does not exist")
    # A unit costs its headers before its own text; the constant stands for them.
    header_cost = 60_000
    weight = {unit: (root / unit).stat().st_size + header_cost for unit in units}
    loads = [0] * count
    shards: list[list[str]] = [[] for _ in range(count)]
    for unit in sorted(units, key=lambda u: (-weight[u], u)):
        lightest = loads.index(min(loads))
        loads[lightest] += weight[unit]
        shards[lightest].append(unit)
    return sorted(shards[index])


def run_shard(args: argparse.Namespace) -> int:
    out = (REPO_ROOT / args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    units = ratchet.database_units(ratchet.ensure_database(args.vs_build_dir))
    mine = shard_units(units, args.shard, args.shards)
    print(f"shard {args.shard} of {args.shards}: {len(mine)} of {len(units)} translation units")
    log = out / "clang-tidy.log"
    command = [ratchet.powershell(), "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
               "-File", str(ratchet.RUN_CLANG_TIDY), "-ConfigFile", str(ratchet.CONFIG_PATH),
               "-FirstPartyDir", "build-tidy-wave", "-LogPath", str(log), "-Jobs", str(args.jobs),
               "-AllowAnalyzerFindings", "-GeneratedInputsOnly",
               "-IncludeFilter", ratchet.include_filter(mine), "-ExportFixes", str(out / "fixes")]
    code = subprocess.run(command, cwd=REPO_ROOT, check=False).returncode
    if code != 0 or not log.is_file():
        raise WaveError(f"run_clang_tidy.ps1 exited {code}; see {log}")
    analysis = ratchet.parse_log(ratchet.read_log(log), expected_units=len(mine))
    (out / "shard.json").write_text(json.dumps({
        "shard": args.shard, "shards": args.shards, "root": str(REPO_ROOT), "units": mine,
        "all_units": units, "llvm": ratchet.llvm_version(),
        "config_sha256": ratchet.config_sha256(),
    }, indent=1) + "\n", encoding="utf-8")
    for problem in analysis.problems[:60]:
        print(f"  {problem}")
    print(f"{len(analysis.findings)} finding(s), {len(analysis.problems)} problem(s)")
    return 2 if analysis.problems else 0


# ------------------------------------------------------------------------------------------------
# merge: the shards into one run
# ------------------------------------------------------------------------------------------------

def relative_to(path_text: str, root: str) -> str | None:
    """Repository-relative spelling of a runner's path. Windows rules on any machine."""
    try:
        path = PureWindowsPath(os.path.normpath(path_text))
        return path.relative_to(PureWindowsPath(root)).as_posix()
    except ValueError:
        return None


def exported_fixes(folder: Path, root: str) -> dict[str, dict]:
    """Every distinct diagnostic with a fix in a run-clang-tidy -export-fixes folder."""
    import yaml  # Pinned in requirements-gates.txt; only this step needs it.

    loader = getattr(yaml, "CSafeLoader", yaml.SafeLoader)
    found: dict[str, dict] = {}
    for path in sorted(folder.glob("*.yaml")):
        document = yaml.load(path.read_text(encoding="utf-8"), Loader=loader) or {}
        for diagnostic in document.get("Diagnostics") or []:
            message = diagnostic.get("DiagnosticMessage") or {}
            edits = [[relative_to(r["FilePath"], root), r["Offset"], r["Length"],
                      r.get("ReplacementText") or ""] for r in message.get("Replacements") or []]
            if not edits:
                continue
            fix = {"check": diagnostic.get("DiagnosticName", "?"),
                   "file": relative_to(message.get("FilePath", ""), root),
                   "offset": message.get("FileOffset", 0),
                   "message": message.get("Message", ""),
                   "edits": sorted(edits, key=lambda e: (str(e[0]), e[1], e[2], e[3]))}
            found[json.dumps(fix, sort_keys=True)] = fix
    return found


def merge_shards(args: argparse.Namespace) -> int:
    folders = sorted(p.parent for p in Path(args.shards_dir).rglob("shard.json"))
    if not folders:
        raise WaveError(f"no shard.json under {args.shards_dir}")
    described = [json.loads((f / "shard.json").read_text(encoding="utf-8")) for f in folders]
    first = described[0]
    for key in ("shards", "root", "all_units", "llvm", "config_sha256"):
        if any(d[key] != first[key] for d in described):
            raise WaveError(f"the shards disagree about {key}")
    covered = Counter(unit for d in described for unit in d["units"])
    if len(described) != first["shards"] or covered != Counter(first["all_units"]):
        raise WaveError(f"{len(described)} of {first['shards']} shards cover {len(covered)} of "
                        f"{len(first['all_units'])} units")
    if first["config_sha256"] != ratchet.config_sha256():
        raise WaveError("the shards used another .clang-tidy than this tree's")

    total = len(first["all_units"])
    lines = [f"Running clang-tidy in {first['shards']} shards for {total} files out of {total} in "
             f"compilation database ..."]
    done = 0
    fixes: dict[str, dict] = {}
    for folder, shard in zip(folders, described):
        text = ratchet.read_log(folder / "clang-tidy.log")
        analysis = ratchet.parse_log(text, REPO_ROOT, expected_units=len(shard["units"]),
                                     log_root=Path(first["root"]))
        if analysis.problems:
            raise WaveError(f"shard {shard['shard']} is not healthy: {analysis.problems[0]}")
        for line in text.splitlines():
            if ratchet.SUMMARY_RE.search(line):
                continue
            progress = ratchet.PROGRESS_RE.match(line)
            if progress:
                done += 1
                line = f"[{done}/{total}]" + line[progress.end():]
            lines.append(line)
        fixes.update(exported_fixes(folder / "fixes", first["root"]))
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "full.log").write_text("\n".join(lines) + "\n", encoding="utf-8")
    (out / "fixes.json").write_text(
        json.dumps({"root": first["root"], "llvm": first["llvm"], "fixes": list(fixes.values())}),
        encoding="utf-8")
    print(f"{len(folders)} shards, {total} units, {len(fixes)} distinct fixes\n"
          f"ratchet: python scripts/clang_tidy_ratchet.py --mode full --from-log {out / 'full.log'} "
          f"--log-root {first['root']} --llvm-version {first['llvm']} --inventory "
          f"{out / 'inventory.json'}")
    return 0


# ------------------------------------------------------------------------------------------------
# apply: the fixes that may be applied
# ------------------------------------------------------------------------------------------------

@dataclass
class Fix:
    check: str
    file: str
    offset: int
    edits: list[tuple[str, int, int, str]]

    def files(self) -> set[str]:
        return {edit[0] for edit in self.edits}


def ends_list(data: bytes, offset: int) -> bool:
    """Whether only space stands between @p offset and the brace that closes the list."""
    return data[offset:].lstrip()[:1] == b"}"


def may_apply(fix: dict, closed: re.Pattern | None, texts: dict[str, str]) -> str | None:
    """Why a fix stays out on sight, or None."""
    files = {edit[0] for edit in fix["edits"]} | {fix["file"]}
    if None in files or not all(ratchet.is_first_party(f) for f in files):
        return "a file outside first-party code"
    if closed is not None and any(closed.search(f) for f in files):
        return "a closed file"
    if fix["check"] in BY_HAND:
        return f"by hand: its fix {BY_HAND[fix['check']]}"
    if fix["check"] not in SYNTAX_ONLY and any(DISK_CODE_RE.search(f) for f in files):
        return "changes meaning, in Partition Manager disk code"
    if fix["check"] == ACCESS_SPECIFIERS and any(QT_CLASS_RE.search(texts[f]) for f in files):
        return "a file with a Qt class (moc reads the specifiers)"
    if fix["check"] == TRAILING_COMMA and any(
            length and not ends_list((REPO_ROOT / file).read_bytes(), offset + length)
            for file, offset, length, _ in fix["edits"]):
        return "deletes a comma that separates (the check misreads an empty list)"
    return None


def line_number(file: str, offset: int) -> int:
    """The 1-based line of a byte offset in the analyzed tree's file."""
    return (REPO_ROOT / file).read_bytes().count(b"\n", 0, offset) + 1


def without_conflicts(fixes: list[Fix], drops: Counter) -> list[Fix]:
    """One fix per diagnostic, none overlapping another. Equal edits of two fixes are one edit."""
    variants: dict[tuple, list[Fix]] = defaultdict(list)
    for fix in fixes:
        variants[(fix.check, fix.file, fix.offset)].append(fix)
    kept: list[Fix] = []
    taken: dict[str, list[tuple[int, int, str]]] = defaultdict(list)
    for key in sorted(variants):
        group = variants[key]
        if len(group) > 1:
            drops[(key[0], "translation units disagree about the fix")] += 1
            continue
        fix = group[0]
        clash = False
        for file, start, length, text in fix.edits:
            for other_start, other_length, other_text in taken[file]:
                if (start, length, text) == (other_start, other_length, other_text):
                    continue
                if start < other_start + other_length and other_start < start + length or \
                        start == other_start:
                    clash = True
        if clash:
            drops[(fix.check, "overlaps another fix")] += 1
            continue
        for file, start, length, text in fix.edits:
            taken[file].append((start, length, text))
        kept.append(fix)
    return kept


def broken_text(before: bytes, after: bytes) -> list[str]:
    """What the edits wrote that no compiler accepts, outside comments and literals."""
    def found(data: bytes) -> Counter:
        code = (" " if match[0].startswith(("//", "/*")) else '""' if match[0][-1:] in "\"'"
                else match[0] for match in TOKEN_RE.finditer(data.decode("utf-8", "replace")))
        return Counter(match[0] for match in BROKEN_TEXT_RE.finditer(" ".join(code)))
    return sorted((found(after) - found(before)).elements())


def edited(data: bytes, edits: set[tuple[int, int, str]]) -> bytes:
    newline = b"\r\n" if b"\r\n" in data else b"\n"
    for start, length, text in sorted(edits, reverse=True):
        if start + length > len(data):
            raise WaveError("an edit points past the end of the file; this is not the tree analyzed")
        body = text.encode("utf-8").replace(b"\r\n", b"\n").replace(b"\n", newline)
        data = data[:start] + body + data[start + length:]
    return data


def formatted(data: bytes, file: str) -> bytes:
    local = REPO_ROOT / ".venv" / "Scripts" / "clang-format.exe"
    tool = os.environ.get("SAK_CLANG_FORMAT") or (str(local) if local.is_file() else "clang-format")
    # A list that grows by a line moves the comment after it, and only a second pass aligns that.
    for _ in range(FORMAT_PASSES):
        result = subprocess.run([tool, f"--assume-filename={REPO_ROOT / file}", "--style=file"],
                                input=data, capture_output=True, check=False)
        if result.returncode != 0:
            raise WaveError(f"clang-format {file}: {result.stderr.decode(errors='replace')}")
        if result.stdout == data:
            return data
        data = result.stdout
    raise WaveError(f"clang-format {file}: no stable form in {FORMAT_PASSES} passes")


def normalized_lines(data: bytes) -> list[str]:
    return [ratchet.normalized_text(line)
            for line in data.decode("utf-8", errors="replace").splitlines()]


HUNK_RE = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


def changed_ranges(before: list[str], after: list[str],
                   algorithm: str = "--histogram") -> list[tuple[int, int, int, int]]:
    """(start, end) in @p before and (start, end) in @p after of each difference, 0-based, ends
    excluded. git compares: difflib takes minutes on a file of 28,000 lines."""
    with tempfile.TemporaryDirectory() as folder:
        paths = []
        for name, lines in (("before", before), ("after", after)):
            path = Path(folder) / name
            path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
            paths.append(str(path))
        result = subprocess.run(
            ["git", "diff", "--no-index", "--no-ext-diff", "--no-color", "-U0", algorithm, *paths],
            capture_output=True, check=False)
    if result.returncode not in (0, 1):
        raise WaveError(f"git diff: {result.stderr.decode(errors='replace')}")
    ranges = []
    for line in result.stdout.decode("utf-8", errors="replace").splitlines():
        match = HUNK_RE.match(line)
        if match:
            old, old_count, new, new_count = (1 if g is None else int(g) for g in match.groups())
            # An empty side names the line before it, so its 0-based start is that number.
            old_start = old - 1 if old_count else old
            new_start = new - 1 if new_count else new
            ranges.append((old_start, old_start + old_count, new_start, new_start + new_count))
    return ranges


def apply_to_file(file: str, fixes: list[Fix], findings: list[dict]) -> tuple[bytes, list[Fix]]:
    """The file with its fixes applied and formatted, and the fixes that had to stay out."""
    data = (REPO_ROOT / file).read_bytes()
    before = normalized_lines(data)
    starts = [0] + [i + 1 for i, byte in enumerate(data) if byte == 0x0A]

    def line_of(offset: int) -> int:
        low, high = 0, len(starts) - 1
        while low < high:
            middle = (low + high + 1) // 2
            low, high = (middle, high) if starts[middle] <= offset else (low, middle - 1)
        return low

    left_out: list[Fix] = []
    while True:
        edits = {(s, n, t) for fix in fixes for f, s, n, t in fix.edits if f == file}
        if not edits:
            return data, left_out
        fixed = Counter((fix.check, line_of(fix.offset)) for fix in fixes if fix.file == file)
        survivors = set()
        for finding in findings:
            key = next(((c, finding["line"] - 1) for c in finding["check"].split(",")
                        if fixed[(c, finding["line"] - 1)] > 0), None)
            if key is None:
                survivors.add(finding["line"] - 1)
            else:
                fixed[key] -= 1
        # An edit on a survivor's own line is out before the formatter, which is slow, is asked.
        direct = [fix for fix in fixes if any(
            f == file and (line_of(s) in survivors or line_of(s + n) in survivors)
            for f, s, n, _ in fix.edits)]
        if direct:
            left_out += direct
            fixes = [fix for fix in fixes if fix not in direct]
            continue
        text = edited(data, edits)
        broken = broken_text(data, text)
        if broken:
            raise WaveError(f"{file}: the fixes together write {broken[0]!r}; leave a check out")
        result = formatted(text, file)
        ranges = [(a, b) for a, b, _, _ in changed_ranges(before, normalized_lines(result))
                  if any(a <= line < b for line in survivors)]
        if not ranges:
            return result, left_out
        # The fixes at fault are those with an edit in a range; the formatter may have moved a line
        # no edit touches, so the nearest fix above it goes when none is inside.
        guilty = [fix for fix in fixes if any(
            f == file and a <= line_of(s) < b or f == file and a <= line_of(s + n) < b
            for f, s, n, _ in fix.edits for a, b in ranges)]
        if not guilty:
            a = ranges[0][0]
            guilty = [min(fixes, key=lambda fix: min(
                abs(line_of(s) - a) for f, s, _, _ in fix.edits if f == file))]
        left_out += guilty
        fixes = [fix for fix in fixes if fix not in guilty]


def apply_wave(args: argparse.Namespace) -> int:
    checks = set(args.checks.split(","))
    exported = json.loads(Path(args.fixes).read_text(encoding="utf-8"))["fixes"]
    inventory = json.loads(Path(args.inventory).read_text(encoding="utf-8"))["findings"]
    closed = re.compile(args.closed) if args.closed else None
    only = re.compile(args.only) if args.only else None
    texts: dict[str, str] = {}
    drops: Counter = Counter()
    candidates: list[Fix] = []
    leave = [(file, int(first), int(last)) for file, first, last in
             (span.rsplit(":", 2) for span in args.leave)]
    for fix in exported:
        if fix["check"] not in checks:
            continue
        names = {edit[0] for edit in fix["edits"]} | {fix["file"]}
        if only is not None and not all(n and only.search(n) for n in names):
            continue
        for name in names:
            if name and name not in texts and (REPO_ROOT / name).is_file():
                texts[name] = (REPO_ROOT / name).read_text(encoding="utf-8", errors="replace")
        why = may_apply(fix, closed, texts)
        if why is None and fix["check"] in LENGTHENS and any(
                name == file and first <= line_number(name, offset) <= last
                for name, offset, _, _ in fix["edits"] for file, first, last in leave):
            why = "left for a hand fix (--leave)"
        if why is not None:
            drops[(fix["check"], why)] += 1
            continue
        candidates.append(Fix(fix["check"], fix["file"], fix["offset"],
                              [tuple(edit) for edit in fix["edits"]]))
    fixes = without_conflicts(candidates, drops)
    findings: dict[str, list[dict]] = defaultdict(list)
    for finding in inventory:
        findings[finding["file"]].append(finding)

    # A fix over two files is applied in both or in neither, so a file's verdict can change another.
    rejected: set[int] = set()
    while True:
        by_file: dict[str, list[Fix]] = defaultdict(list)
        for fix in fixes:
            if id(fix) not in rejected:
                for file in fix.files():
                    by_file[file].append(fix)
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            results = dict(zip(by_file, pool.map(
                lambda f: apply_to_file(f, by_file[f], findings[f]), by_file)))
        left = {id(fix): fix for _, out in results.values() for fix in out}
        rejected |= set(left)
        for fix in left.values():
            drops[(fix.check, "changes a line with a finding the wave keeps")] += 1
        if all(len(fix.files()) == 1 for fix in left.values()):
            break
    kept = [fix for fix in fixes if id(fix) not in rejected]
    for file, (data, _) in results.items():
        if not args.dry_run:
            (REPO_ROOT / file).write_bytes(data)
    print(f"{'would apply' if args.dry_run else 'applied'} {len(kept)} fixes in "
          f"{len({f for fix in kept for f in fix.files()})} files")
    for check, count in Counter(fix.check for fix in kept).most_common():
        print(f"  {count:5d}  {check}")
    for (check, why), count in sorted(drops.items(), key=lambda item: (item[0][1], -item[1])):
        print(f"  dropped {count:5d}  {check}: {why}")
    return 0


# ------------------------------------------------------------------------------------------------
# overlong: the functions the reflow made too long
# ------------------------------------------------------------------------------------------------

def committed(base: str, file: str) -> str:
    return subprocess.run(["git", "show", f"{base}:{file}"], cwd=REPO_ROOT, capture_output=True,
                          check=True).stdout.decode("utf-8", "replace")


def changed_files(base: str) -> list[str]:
    return subprocess.run(["git", "diff", "--name-only", base, "--", "src", "include"],
                          cwd=REPO_ROOT, capture_output=True, text=True, check=True).stdout.split()


def line_before(number: int, ranges: list[tuple[int, int, int, int]]) -> int:
    """The analyzed tree's line for a line of the edited file (1-based)."""
    shift = 0
    for a, b, c, d in ranges:
        if number - 1 >= d:
            shift = b - d
        elif number - 1 >= c:
            return min(max(a, a + number - 1 - c), max(a, b - 1)) + 1
    return number + shift


def overlong(args: argparse.Namespace) -> int:
    """Print, as apply's --leave takes them, the functions lizard rejects in the changed files."""
    for file in changed_files(args.base):
        found = subprocess.run([sys.executable, "scripts/run_lizard.py", file], cwd=REPO_ROOT,
                               capture_output=True, text=True, check=False).stdout
        spans = re.findall(r":(\d+): warning: \S+ has .* (\d+) length", found)
        if spans:
            ranges = changed_ranges(committed(args.base, file).splitlines(),
                                    (REPO_ROOT / file).read_text(encoding="utf-8").splitlines())
            for first, length in ((int(a), int(b)) for a, b in spans):
                print(f"{file}:{line_before(first, ranges)}:{line_before(first + length - 1, ranges)}")
    return 0


# ------------------------------------------------------------------------------------------------
# review: what the edits removed
# ------------------------------------------------------------------------------------------------

def tokens(text: str) -> list[str]:
    """C++ tokens without comments (a comment an edit moves is not a removed token)."""
    return [m.group(0) for m in TOKEN_RE.finditer(text) if not m.group(0).startswith(("//", "/*"))]


def removed_tokens(before: str, after: str) -> list[tuple[str, str, str]]:
    """(removed tokens, tokens put in their place, the tokens just before) for each place the edit
    took something away. A pure insertion is never listed: the comparison is a minimal one."""
    old, new = tokens(before), tokens(after)
    # One token a line for git; a raw string's own line ends are spelled out.
    lines = [[json.dumps(token) for token in stream] for stream in (old, new)]
    return [(" ".join(old[a:b]), " ".join(new[c:d]), " ".join(old[max(0, a - 6):a]))
            for a, b, c, d in changed_ranges(*lines, algorithm="--minimal") if b > a]


def review(args: argparse.Namespace) -> int:
    totals: Counter = Counter()
    for file in changed_files(args.base):
        after = (REPO_ROOT / file).read_text(encoding="utf-8", errors="replace")
        for gone, instead, context in removed_tokens(committed(args.base, file), after):
            totals[(gone, instead)] += 1
            if args.verbose:
                print(f"{file}: ... {context} [-{gone}-] {{+{instead}+}}")
    for (gone, instead), count in totals.most_common():
        print(f"{count:5d}  [-{gone}-] {{+{instead}+}}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    steps = parser.add_subparsers(dest="step", required=True)
    run = steps.add_parser("run")
    run.add_argument("--shard", type=int, required=True)
    run.add_argument("--shards", type=int, required=True)
    run.add_argument("--vs-build-dir", default="build")
    run.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    run.add_argument("--out", required=True)
    merge = steps.add_parser("merge")
    merge.add_argument("--shards-dir", required=True)
    merge.add_argument("--out", required=True)
    apply = steps.add_parser("apply")
    apply.add_argument("--fixes", required=True, help="fixes.json from merge")
    apply.add_argument("--inventory", required=True, help="the ratchet's --inventory of that run")
    apply.add_argument("--checks", required=True, help="comma-separated checks of this wave")
    apply.add_argument("--closed", default="", help="regex of repository paths no fix may touch")
    apply.add_argument("--only", default="", help="regex every touched path must match")
    apply.add_argument("--leave", nargs="*", default=[], metavar="FILE:FIRST:LAST",
                       help="lines of the analyzed tree no fix may edit: a function the reflow would "
                            "push past lizard's length limit")
    apply.add_argument("--jobs", type=int, default=4)
    apply.add_argument("--dry-run", action="store_true")
    long = steps.add_parser("overlong")
    long.add_argument("--base", default="HEAD")
    look = steps.add_parser("review")
    look.add_argument("--base", default="HEAD")
    look.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)
    step = {"run": run_shard, "merge": merge_shards, "apply": apply_wave, "overlong": overlong,
            "review": review}[args.step]
    try:
        return step(args)
    except (WaveError, ratchet.RatchetInputError) as error:
        print(f"CLANG-TIDY WAVE ERROR: {error}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
