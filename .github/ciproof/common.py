"""Shared pieces of the lane proof kit (lane CIPROOF): the spec, mutant edits, and reading Qt Test
and ctest output. No third-party imports."""

from __future__ import annotations

import json
import os
import re
from pathlib import Path

KIT_VERSION = 7

HEX40 = re.compile(r"^[0-9a-f]{40}$")
LANE_RE = re.compile(r"^[a-z0-9][a-z0-9-]{0,30}$")
DRILL_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,99}$")
TEST_NAME_RE = re.compile(r"^[A-Za-z0-9_.+-]+$")
SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".hxx")
PRODUCT_SOURCE_RE = re.compile(r"^(src|include)/.*\.(c|cc|cpp|cxx|h|hpp|hxx)$")

# A FAIL! line with one of these messages is the test dying, not an assertion failing.
FATAL_FAIL_RE = re.compile(
    r"Received a fatal error|Received signal|Test function timed out|Unhandled exception|"
    r"Caught unhandled exception|A crash occurred", re.IGNORECASE)
GUARD_MARK = "SAK TEST HARDWARE GUARD"
QT_LINE_RE = re.compile(r"^(?P<kind>PASS|FAIL!|XFAIL|XPASS|SKIP|BFAIL|BPASS|BXFAIL|BXPASS)\s*:\s+"
                        r"(?P<rest>.*)$")
QT_CASE_RE = re.compile(r"^(?P<cls>[A-Za-z_][\w:]*)::(?P<fn>\w+)\((?P<tag>.*?)\)(?:\s(?P<msg>.*))?$")
TOTALS_RE = re.compile(r"^Totals: (\d+) passed, (\d+) failed, (\d+) skipped, (\d+) blacklisted")
CTEST_LINE_RE = re.compile(
    # "N/M" is missing on the lines of a test ctest is repeating (--repeat): optional (kit v4.3).
    r"^\s*(?:\d+/\d+\s+)?Test\s+#\d+:\s+(?P<name>\S+)\s+\.*\s*"
    r"(?P<status>Passed|\*\*\*Failed|\*\*\*Timeout|\*\*\*Exception:?[^\d]*|\*\*\*Not Run|"
    r"\*\*\*Skipped|Subprocess aborted\*\*\*Exception:?[^\d]*|"
    # Kit v4.10: ctest 4.x names a crash by its exit code, "Exit code 0xc0000409***Exception:"
    # (H6 (k0) rv4 47562997179, drill-021). It used to match nothing and read as "not run".
    r"Exit code (?P<code>0x[0-9A-Fa-f]+)(?:\*\*\*Exception:?[^\d]*)?)", re.MULTILINE)
EXPECT_RE = re.compile(r"^(?:(?P<cls>[A-Za-z_][\w:]*)::)?(?P<fn>\w+)(?:\((?P<tag>.*)\))?$")


class SpecError(Exception):
    pass


def part_dir() -> Path:
    path = Path(os.environ.get("CIPROOF_PART_DIR") or
                Path(os.environ.get("RUNNER_TEMP", ".")) / "ciproof-part")
    path.mkdir(parents=True, exist_ok=True)
    return path


def load_spec() -> dict:
    return json.loads(os.environ["CIPROOF_SPEC"])


def write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=1) + "\n", encoding="utf-8")


def read_text(path: Path) -> str:
    data = path.read_bytes()
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        return data.decode("utf-16", errors="replace")
    return data.decode("utf-8-sig", errors="replace")


# --------------------------------------------------------------------------------------------
# Mutant edits: an exact find, required exactly once, in the file's own line endings.
# --------------------------------------------------------------------------------------------

def fit_line_endings(text: str, file_text: str) -> str:
    """A find or replace string written with either line ending, in the file's own."""
    unix = text.replace("\r\n", "\n")
    return unix.replace("\n", "\r\n") if "\r\n" in file_text else unix


def count_find(file_text: str, find: str) -> int:
    return file_text.count(fit_line_endings(find, file_text))


def apply_edit(root: Path, edit: dict) -> tuple[Path, bytes, str]:
    """Plants one edit. Returns (path, original bytes, problem); problem is '' when planted."""
    path = root / edit["file"]
    if not path.is_file():
        return path, b"", f"{edit['file']} is not a file in the tree"
    original = path.read_bytes()
    try:
        text = original.decode("utf-8")
    except UnicodeDecodeError:
        return path, original, f"{edit['file']} is not UTF-8"
    find = fit_line_endings(edit["find"], text)
    replace = fit_line_endings(edit["replace"], text)
    count = text.count(find)
    if count != 1:
        return path, original, f"the find string occurs {count} times in {edit['file']} (need exactly 1)"
    if find == replace:
        return path, original, f"find and replace are the same text in {edit['file']}"
    with open(path, "wb") as handle:
        handle.write(text.replace(find, replace).encode("utf-8"))
    return path, original, ""


# --------------------------------------------------------------------------------------------
# Qt Test result files and ctest output
# --------------------------------------------------------------------------------------------

def parse_qt(text: str) -> dict:
    """PASS and FAIL! cases, the totals line and the hardware-guard marker of one result file."""
    cases = []
    totals = None
    lines = text.replace("\r\n", "\n").split("\n")
    for number, line in enumerate(lines):
        match = QT_LINE_RE.match(line)
        if match:
            case = QT_CASE_RE.match(match.group("rest").strip())
            entry = {"kind": match.group("kind"), "line": line.rstrip(), "cls": "", "fn": "", "tag": "",
                     "msg": match.group("rest").strip(), "loc": ""}
            if case:
                entry.update({"cls": case.group("cls"), "fn": case.group("fn"),
                              "tag": case.group("tag") or "", "msg": case.group("msg") or ""})
            if entry["kind"] == "FAIL!":
                # MSVC builds print "<file>(<line>) : failure location"; others "   Loc: [file(line)]".
                for follow in lines[number + 1:number + 12]:
                    if follow.strip().startswith("Loc:") or follow.rstrip().endswith(": failure location"):
                        entry["loc"] = follow.strip()
                        break
                    if QT_LINE_RE.match(follow) or TOTALS_RE.match(follow):
                        break
            cases.append(entry)
            continue
        total = TOTALS_RE.match(line)
        if total:
            totals = {"passed": int(total.group(1)), "failed": int(total.group(2)),
                      "skipped": int(total.group(3)), "blacklisted": int(total.group(4)),
                      "line": line.strip()}
    return {"cases": cases, "totals": totals, "guard": GUARD_MARK in text}


def parse_expect(text: str) -> dict:
    """An expectation: 'fn', 'fn(tag)', 'Class::fn', 'Class::fn(tag)', the same after 'FAIL!  : ',
    or any other text, which must then appear literally in the test's output."""
    stripped = re.sub(r"^FAIL!\s*:\s*", "", text.strip())
    match = EXPECT_RE.match(stripped)
    if match:
        return {"mode": "case", "cls": match.group("cls") or "", "fn": match.group("fn"),
                "tag": match.group("tag"), "text": text}
    return {"mode": "contains", "text": text}


def case_matches(expect: dict, case: dict) -> bool:
    if case["fn"] != expect["fn"]:
        return False
    if expect["cls"] and case["cls"] != expect["cls"]:
        return False
    if expect["tag"] is not None and case["tag"] != expect["tag"]:
        return False
    return True


def ctest_statuses(log: str) -> dict[str, str]:
    """Test name -> ctest's status. A crash ctest names by its exit code reads "crashed (exit code
    0x...)": never "Passed" or "***Failed", so it fails every check a missing test fails."""
    statuses = {}
    for match in CTEST_LINE_RE.finditer(log):
        code = match.groupdict().get("code")
        if code:
            statuses[match.group("name")] = f"crashed (exit code {code.lower()})"
        else:
            statuses[match.group("name")] = match.group("status").strip()
    return statuses


def drill_verdict(drill: dict, ctest_log: str, results: dict[str, str | None]) -> dict:
    """RED only when ctest ran the drill's test to an ordinary failure and the test's own result
    file (written during this run) has a FAIL! line for every expected function. A crash, timeout,
    hardware-guard hit, test that never ran, or a FAIL! somewhere else is NOT RED.

    results: test name -> text of build/test_results/<test>.txt from this run, or None."""
    statuses = ctest_statuses(ctest_log)
    expects = [parse_expect(text) for text in drill["expect"]]
    out = {"verdict": "NOT RED", "reason": "", "fail_lines": [], "failed_functions": [],
           "ctest": {name: statuses.get(name, "not run") for name in drill["tests"]}, "totals": {}}
    if GUARD_MARK in ctest_log or any(text and GUARD_MARK in text for text in results.values()):
        out["reason"] = "the hardware guard stopped the test"
        return out
    failed_tests = [name for name in drill["tests"] if statuses.get(name) == "***Failed"]
    odd = {name: status for name, status in out["ctest"].items() if status not in ("Passed", "***Failed")}
    if odd:
        out["reason"] = "the test did not reach a result: " + \
                        ", ".join(f"{name} {status}" for name, status in odd.items())
        return out
    if not failed_tests:
        out["reason"] = "the mutant did not break the test: it stayed green"
        return out
    genuine: list[dict] = []
    haystack = ctest_log
    for name in failed_tests:
        text = results.get(name)
        if text is None:
            continue
        parsed = parse_qt(text)
        haystack += "\n" + text
        if parsed["totals"]:
            out["totals"][name] = parsed["totals"]["line"]
        fails = [case for case in parsed["cases"] if case["kind"] == "FAIL!"]
        out["failed_functions"] += sorted({f"{case['cls']}::{case['fn']}" for case in fails if case["fn"]})
        fatal = [case for case in fails if FATAL_FAIL_RE.search(case["msg"])]
        if fatal:
            out["reason"] = "the test died instead of failing an assertion: " + fatal[0]["line"]
            return out
        if parsed["totals"] is None:
            out["reason"] = f"{name}'s result file has no Totals line: the suite did not finish"
            return out
        genuine += fails
    for expect in expects:
        if expect["mode"] == "contains":
            if expect["text"] not in haystack:
                out["reason"] = f"expected text not in the test's output: {expect['text']!r}"
                return out
            out["fail_lines"].append(expect["text"])
            continue
        hits = [case for case in genuine if case_matches(expect, case)]
        if not hits:
            if any(results.get(name) is None for name in failed_tests):
                out["reason"] = "the failed test wrote no result file during this run"
            elif genuine:
                out["reason"] = (f"no FAIL! line for the expected function {expect['text']}; "
                                 f"FAIL! is in: {', '.join(out['failed_functions'])}")
            else:
                out["reason"] = f"the test failed without a FAIL! line (expected {expect['text']})"
            return out
        out["fail_lines"].append(hits[0]["line"] + (f"  {hits[0]['loc']}" if hits[0]["loc"] else ""))
    out["verdict"] = "RED"
    out["reason"] = "the expected function failed an assertion"
    return out


def control_check(drill: dict, results: dict[str, str | None], ctest_passed: set[str] | None = None) -> dict:
    """The unmutated run of the drill's tests: no failure, and every expected function passed.
    A script test writes no Qt result file; its control is ctest's own Passed, and only for a
    drill whose expectation is literal text."""
    out = {"ok": False, "reason": "", "pass_lines": [], "totals": {}}
    literal_only = all(parse_expect(text)["mode"] == "contains" for text in drill["expect"])
    results = dict(results)
    for name in drill["tests"]:
        text = results.get(name)
        if text is None:
            if literal_only and ctest_passed is not None and name in ctest_passed:
                out["pass_lines"].append(f"ctest: {name} Passed")
                results.pop(name, None)
                continue
            out["reason"] = f"the unmutated run has no result file for {name}"
            return out
        parsed = parse_qt(text)
        if parsed["totals"] is None:
            out["reason"] = f"{name}: no Totals line in the unmutated run"
            return out
        out["totals"][name] = parsed["totals"]["line"]
        if parsed["totals"]["failed"] != 0 or any(case["kind"] == "FAIL!" for case in parsed["cases"]):
            out["reason"] = f"{name} failed in the unmutated run"
            return out
    passes = []
    for name in drill["tests"]:
        if results.get(name) is not None:
            passes += [case for case in parse_qt(results[name])["cases"] if case["kind"] == "PASS"]
    for text in drill["expect"]:
        expect = parse_expect(text)
        if expect["mode"] != "case":
            continue
        hits = [case for case in passes if case_matches(expect, case)]
        if not hits:
            out["reason"] = f"the unmutated run has no PASS line for {text} (skipped, or no such function)"
            return out
        out["pass_lines"].append(hits[0]["line"])
    out["ok"] = True
    return out


def run_logged(command: list[str], log: Path, env: dict | None = None) -> int:
    """Runs a command, copying its output to the job log and to a file."""
    import subprocess
    import sys
    with open(log, "w", encoding="utf-8", errors="replace") as handle:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        assert process.stdout is not None
        for raw in process.stdout:
            line = raw.decode("utf-8", errors="replace")
            sys.stdout.write(line)
            handle.write(line)
        return process.wait()

# Kit v4.9 (interim until the tree labels them web-host-unit): suites that exist only in a web-host
# build (A), carry cases or branches compiled only there (B), or exercise product code that differs
# there (C). The web job builds and runs them in its ON build, as a standard user. Measured on
# 0304cad46 (CIPROOF, cross-checked by CHAT-MOUNT and NETFIX, 2026-12-03; NETFIX dropped
# test_ai_tool_families_ported and test_ai_app_action_family_ported_1..5, which link no GUI
# library and have no ON-only path).
# Kit v4.9.2 (coordinator, 2026-12-05): test_ai_chat_session_host is off the list (8 suites). Its
# only ON-only case, panelMount, moved to test_ai_panel_web_mount (a web-runtime suite) in (pm)
# edb017e28, and the tree drops the suite's web-host-unit label with it; a kept entry would read as
# "missed" in label mode and fail the run.
# Kit v4.10: rule 38 (coordinator, 2026-12-05). Suites that read files across the whole source
# tree, not one area: an area regex never selects them, and only INT's full T2 used to meet a
# break (INT batch 40, run 47558921809). Every regex run adds them (plan.py); a full run has them
# already. Changing this list is a kit change.
RULE_SUITES = [
    "test_plural_placeholders", "test_one_byte_format", "test_user_text_spelling",
    "test_dialog_buttons_deferred", "test_check_label_colons", "test_check_child_working_directory",
    "test_check_no_raw_hardware_identifiers", "test_check_ctest_error_mode", "test_portable_data_lock",
    "test_program_integrity", "test_chevron_style", "test_config_manager", "test_web_host_policy",
]
RULE_SUITES_REGEX = "^(" + "|".join(RULE_SUITES) + ")$"

WEB_HOST_UNIT_TESTS = [
    "test_web_host_loading", "test_web_host_loading_library",                       # A
    "test_web_host_dll_layout", "test_program_integrity",                            # B
    "test_ai_assistant_panel_tool_dispatch", "test_main_window_help",                # C: the panel
    "test_email_inspector_panel",                                                    # C: email preview
    "test_flows_panel",                                                              # C: flow canvas
]
