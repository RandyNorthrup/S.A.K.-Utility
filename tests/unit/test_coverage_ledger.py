# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Contracts of the per-subsystem coverage ledger (scripts/coverage_ledger.py)."""

import contextlib
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

PROJECT_ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = PROJECT_ROOT / "scripts" / "coverage_ledger.py"
sys.path.insert(0, str(PROJECT_ROOT / "scripts"))
SPEC = importlib.util.spec_from_file_location("sak_coverage_ledger", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"Could not load {MODULE_PATH}")
LEDGER = importlib.util.module_from_spec(SPEC)
# dataclasses resolve string annotations through sys.modules.
sys.modules[SPEC.name] = LEDGER
SPEC.loader.exec_module(LEDGER)

SUBSYSTEMS = {
    "schema": "sak-coverage-subsystems 1",
    "subsystems": [
        {"name": "parsers", "pattern": "^src/core/parse_", "floor_line": 70, "floor_branch": 50},
        {"name": "gui", "pattern": "^src/gui/", "floor_line": 30, "floor_branch": 20},
        {"name": "core-other", "pattern": "^(src/core|include/sak)/", "floor_line": 60,
         "floor_branch": 40},
    ],
}


class LedgerTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "repo"
        for relative in ("src/core/parse_mail.cpp", "src/core/other.cpp", "src/gui/panel.cpp",
                         "include/sak/parse_mail.h", "include/sak/panel.h"):
            path = self.root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("//\n", encoding="ascii")
        self.subsystems_path = Path(self.temp.name) / "subsystems.json"
        self.subsystems_path.write_text(json.dumps(SUBSYSTEMS), encoding="ascii")
        self.ledger_path = Path(self.temp.name) / "ledger.json"
        self.summary_path = Path(self.temp.name) / "summary.json"

    def entry(self, relative: str, lines: tuple[int, int], branches: tuple[int, int]) -> dict:
        return {"filename": str(self.root / relative.replace("/", "\\")),
                "summary": {"lines": {"covered": lines[0], "count": lines[1]},
                            "branches": {"covered": branches[0], "count": branches[1]}}}

    suites: dict[str, str] = {"test_parse": "passed", "test_panel": "passed"}

    def write_summary(self, *entries: dict) -> None:
        self.summary_path.write_text(json.dumps({"data": [{"files": list(entries)}]}),
                                     encoding="ascii")
        self.write_junit(self.suites)

    def write_junit(self, suites: dict[str, str]) -> None:
        """CTest's --output-junit shape, beside the summary as run_branch_coverage.ps1 writes it."""
        cases = []
        for name, verdict in suites.items():
            if verdict == "passed":
                cases.append(f'<testcase name="{name}" classname="{name}" status="run"/>')
            elif verdict == "failed":
                cases.append(f'<testcase name="{name}" classname="{name}" status="fail">'
                             f'<failure message="Failed"/></testcase>')
            else:
                cases.append(f'<testcase name="{name}" classname="{name}" status="notrun">'
                             f'<skipped message="Disabled"/></testcase>')
        (self.summary_path.parent / "ctest-junit.xml").write_text(
            f'<?xml version="1.0"?><testsuite tests="{len(cases)}">{"".join(cases)}</testsuite>',
            encoding="ascii")

    previous: str | None = None

    def run_command(self, command: str, *extra: str) -> tuple[int, str]:
        out = io.StringIO()
        with mock.patch.object(LEDGER, "SUBSYSTEMS_PATH", self.subsystems_path), \
                mock.patch.object(LEDGER.ratchet_history, "previous_text",
                                  side_effect=lambda *_args: self.previous), \
                contextlib.redirect_stdout(out):
            code = LEDGER.main([command, "--summary", str(self.summary_path), "--root",
                                str(self.root), "--ledger", str(self.ledger_path), *extra])
        return code, out.getvalue()

    def baseline_run(self) -> None:
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("init", "--tolerance", "0.5", "--tolerance-reason",
                                      "two runs differed by 0.2 points")
        self.assertEqual(code, 0, text)


class ClassificationTests(LedgerTestCase):
    def test_header_counts_with_the_source_of_the_same_name(self) -> None:
        subsystems = LEDGER.load_subsystems(self.subsystems_path)
        sources = LEDGER.source_index(self.root)
        self.assertEqual(LEDGER.classify("include/sak/panel.h", subsystems, sources), "gui")
        self.assertEqual(LEDGER.classify("include/sak/parse_mail.h", subsystems, sources),
                         "parsers")

    def test_unclassified_file_refuses(self) -> None:
        subsystems = [s for s in LEDGER.load_subsystems(self.subsystems_path) if s.name == "gui"]
        files = [self.entry("src/core/other.cpp", (1, 2), (0, 0))]
        with self.assertRaises(LEDGER.LedgerInputError):
            LEDGER.measure(files, self.root, subsystems)

    def test_foreign_and_test_files_are_not_measured(self) -> None:
        subsystems = LEDGER.load_subsystems(self.subsystems_path)
        files = [self.entry("src/core/other.cpp", (1, 2), (0, 0)),
                 {"filename": "C:\\Qt\\include\\qstring.h", "summary": {}},
                 self.entry("tests/unit/test_x.cpp", (1, 1), (0, 0))]
        measured = LEDGER.measure(files, self.root, subsystems)
        self.assertEqual(list(measured.files), ["src/core/other.cpp"])

    def test_impossible_counts_refuse(self) -> None:
        subsystems = LEDGER.load_subsystems(self.subsystems_path)
        with self.assertRaises(LEDGER.LedgerInputError):
            LEDGER.measure([self.entry("src/core/other.cpp", (5, 2), (0, 0))], self.root,
                           subsystems)

    def test_empty_summary_refuses(self) -> None:
        self.write_summary()
        self.assertEqual(self.run_command("report")[0], 2)


class RatchetTests(LedgerTestCase):
    def test_same_run_passes(self) -> None:
        self.baseline_run()
        self.assertEqual(self.run_command("check")[0], 0)

    def test_drop_beyond_tolerance_fails_and_within_passes(self) -> None:
        self.baseline_run()
        self.write_summary(self.entry("src/core/parse_mail.cpp", (79, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("parsers: lines fell from 80.00% to 79.00%", text)
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (199, 400), (20, 40)))
        self.assertEqual(self.run_command("check")[0], 0, "0.25 points is inside 0.5")

    def test_a_subsystem_tolerance_applies_to_that_subsystem_only(self) -> None:
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("init", "--tolerance", "0.5", "--subsystem-tolerance",
                                      "gui=2", "--tolerance-reason", "gui timing differs by 1.5")
        self.assertEqual(code, 0, text)
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (9, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        self.assertEqual(self.run_command("check")[0], 0, "one point is inside gui's two")
        self.write_summary(self.entry("src/core/parse_mail.cpp", (79, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("check")
        self.assertEqual(code, 1, "parsers keeps the ledger's 0.5")
        self.assertIn("parsers: lines fell", text)
        self.write_summary(self.entry("src/core/parse_mail.cpp", (90, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        self.assertEqual(self.run_command("update")[0], 0)
        ledger = json.loads(self.ledger_path.read_text(encoding="ascii"))
        self.assertEqual(ledger["subsystem_tolerance_pp"], {"gui": 2.0}, "update keeps it")

    def test_subsystem_tolerance_must_name_a_subsystem(self) -> None:
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)))
        for value in ("nosuch=1", "gui", "gui=-1"):
            self.assertEqual(self.run_command("init", "--tolerance", "0.5", "--subsystem-tolerance",
                                              value, "--tolerance-reason", "x")[0], 2, value)
        self.assertFalse(self.ledger_path.exists())

    def test_a_suite_that_leaves_the_run_fails_whatever_the_rates(self) -> None:
        # The rates of this run are the ledger's own; only a suite is missing.
        self.baseline_run()
        self.suites = {"test_parse": "passed"}
        self.baseline_run_summary()
        code, text = self.run_command("check")
        self.assertEqual(code, 1, text)
        self.assertIn("test_panel: in the ledger but did not run", text)

    def test_a_failed_or_skipped_suite_fails(self) -> None:
        self.baseline_run()
        for verdict in ("failed", "skipped"):
            self.suites = {"test_parse": "passed", "test_panel": verdict}
            self.baseline_run_summary()
            code, text = self.run_command("check")
            self.assertEqual(code, 1, verdict)
            self.assertIn(f"test_panel: in the ledger but {verdict} in this run", text)

    def test_a_suite_excluded_with_its_reason_may_leave(self) -> None:
        self.baseline_run()
        self.suites = {"test_parse": "passed"}
        self.baseline_run_summary()
        excluded = dict(SUBSYSTEMS, excluded_tests={"test_panel": "needs a staged folder"})
        self.subsystems_path.write_text(json.dumps(excluded), encoding="ascii")
        self.assertEqual(self.run_command("check")[0], 0)

    def test_update_records_the_suites_that_ran(self) -> None:
        self.baseline_run()
        self.suites = {"test_parse": "passed", "test_panel": "passed", "test_new": "passed"}
        self.baseline_run_summary()
        self.assertEqual(self.run_command("update")[0], 0)
        ledger = json.loads(self.ledger_path.read_text(encoding="ascii"))
        self.assertEqual(ledger["suites"], ["test_new", "test_panel", "test_parse"])

    def test_a_run_without_its_ctest_report_is_unusable(self) -> None:
        self.baseline_run()
        (self.summary_path.parent / "ctest-junit.xml").unlink()
        code, text = self.run_command("check")
        self.assertEqual(code, 2)
        self.assertIn("CTest report", text)

    def baseline_run_summary(self) -> None:
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))

    def test_branch_drop_fails_on_its_own(self) -> None:
        self.baseline_run()
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (50, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("parsers: branches fell", text)

    def test_new_file_must_meet_its_subsystem_floor(self) -> None:
        self.baseline_run()
        (self.root / "src/core/parse_new.cpp").write_text("//\n", encoding="ascii")
        base = [self.entry("src/core/parse_mail.cpp", (8000, 10000), (6000, 10000)),
                self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                self.entry("src/core/other.cpp", (50, 100), (20, 40))]
        self.write_summary(*base, self.entry("src/core/parse_new.cpp", (69, 100), (50, 100)))
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("src/core/parse_new.cpp: new file in parsers, lines 69.00%", text)
        self.write_summary(*base, self.entry("src/core/parse_new.cpp", (70, 100), (50, 100)))
        self.assertEqual(self.run_command("check")[0], 0)

    def test_subsystem_that_measured_nothing_fails(self) -> None:
        self.baseline_run()
        self.write_summary(self.entry("src/core/parse_mail.cpp", (80, 100), (60, 100)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("gui: in the ledger but measured nothing", text)

    def test_update_only_raises(self) -> None:
        self.baseline_run()
        self.write_summary(self.entry("src/core/parse_mail.cpp", (90, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (398, 4000), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        self.assertEqual(self.run_command("update")[0], 0)
        ledger = json.loads(self.ledger_path.read_text(encoding="ascii"))
        self.assertEqual(ledger["subsystems"]["parsers"]["lines"], [90, 100])
        self.assertEqual(ledger["subsystems"]["gui"]["lines"], [10, 100],
                         "a rate inside the tolerance but lower keeps the ledger's value")

    def test_update_refuses_a_failing_run(self) -> None:
        self.baseline_run()
        before = self.ledger_path.read_bytes()
        self.write_summary(self.entry("src/core/parse_mail.cpp", (10, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        self.assertEqual(self.run_command("update")[0], 1)
        self.assertEqual(self.ledger_path.read_bytes(), before)

    def test_hand_lowered_ledger_fails_against_the_one_it_replaced(self) -> None:
        self.baseline_run()
        self.previous = self.ledger_path.read_text(encoding="ascii")
        ledger = json.loads(self.previous)
        ledger["subsystems"]["parsers"]["lines"] = [70, 100]
        self.ledger_path.write_text(json.dumps(ledger), encoding="ascii")
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("parsers: lines lowered from 80.00% to 70.00%", text)
        ledger = json.loads(self.previous)
        ledger["tolerance_pp"] = 5.0
        self.ledger_path.write_text(json.dumps(ledger), encoding="ascii")
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("tolerance rose", text)
        ledger = json.loads(self.previous)
        ledger["suites"] = ["test_parse"]
        self.ledger_path.write_text(json.dumps(ledger), encoding="ascii")
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("test_panel: dropped from the ledger's suites", text)
        ledger = json.loads(self.previous)
        ledger["subsystem_tolerance_pp"] = {"gui": 3.0}
        self.ledger_path.write_text(json.dumps(ledger), encoding="ascii")
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("gui: tolerance rose from 0.5 to 3.0 points", text)

    def test_unknown_history_is_an_error_not_a_pass(self) -> None:
        self.baseline_run()
        with mock.patch.object(LEDGER, "SUBSYSTEMS_PATH", self.subsystems_path), \
                mock.patch.object(LEDGER.ratchet_history, "previous_text",
                                  side_effect=LEDGER.ratchet_history.HistoryError("shallow")), \
                contextlib.redirect_stdout(io.StringIO()):
            code = LEDGER.main(["check", "--summary", str(self.summary_path), "--root",
                                str(self.root), "--ledger", str(self.ledger_path)])
        self.assertEqual(code, 2)

    def test_changed_subsystem_map_needs_a_new_ledger(self) -> None:
        self.baseline_run()
        changed = dict(SUBSYSTEMS)
        changed["subsystems"] = SUBSYSTEMS["subsystems"][1:] + SUBSYSTEMS["subsystems"][:1]
        self.subsystems_path.write_text(json.dumps(changed), encoding="ascii")
        code, text = self.run_command("check")
        self.assertEqual(code, 2)
        self.assertIn("coverage_subsystems.json changed", text)

    def test_init_refuses_an_existing_ledger_and_needs_a_reason(self) -> None:
        self.baseline_run()
        self.assertEqual(self.run_command("init", "--tolerance", "0.5", "--tolerance-reason",
                                          "x")[0], 2)
        self.ledger_path.unlink()
        self.assertEqual(self.run_command("init", "--tolerance", "0.5")[0], 2)


class LowerTests(LedgerTestCase):
    """'lower': one reviewed step down for an environment that cannot reach a rate."""

    REASON = "the scan's error branch was taken at every evaluation here and at none before"

    def lower_run(self) -> None:
        """parsers' lines 80 -> 70; its branches and everything else as recorded."""
        self.write_summary(self.entry("src/core/parse_mail.cpp", (70, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))

    def test_lower_takes_the_named_subsystem_down_and_records_the_step(self) -> None:
        self.baseline_run()
        before = json.loads(self.ledger_path.read_text(encoding="ascii"))
        self.lower_run()
        code, text = self.run_command("lower", "--subsystem", "parsers", "--reason", self.REASON)
        self.assertEqual(code, 0, text)
        ledger = json.loads(self.ledger_path.read_text(encoding="ascii"))
        self.assertEqual(ledger["subsystems"]["parsers"],
                         {"lines": [70, 100], "branches": [60, 100]})
        self.assertEqual(ledger["lowered"]["parsers"],
                         {"from": before["subsystems"]["parsers"],
                          "to": {"lines": [70, 100], "branches": [60, 100]},
                          "reason": self.REASON})
        for key in ("tolerance_pp", "tolerance_reason", "files", "suites"):
            self.assertEqual(ledger[key], before[key], key)
        for name in ("gui", "core-other"):
            self.assertEqual(ledger["subsystems"][name], before["subsystems"][name], name)

    def test_the_record_covers_that_one_step_and_no_later_one(self) -> None:
        self.baseline_run()
        self.previous = self.ledger_path.read_text(encoding="ascii")
        self.lower_run()
        self.assertEqual(self.run_command("lower", "--subsystem", "parsers", "--reason",
                                          self.REASON)[0], 0)
        code, text = self.run_command("check")
        self.assertEqual(code, 0, text)
        # The next change is judged against the lowered ledger; the old record names a pair that
        # is no longer the one replaced.
        self.previous = self.ledger_path.read_text(encoding="ascii")
        ledger = json.loads(self.previous)
        ledger["subsystems"]["parsers"]["lines"] = [65, 100]
        ledger["lowered"]["parsers"]["to"]["lines"] = [65, 100]
        self.ledger_path.write_text(json.dumps(ledger), encoding="ascii")
        code, text = self.run_command("check")
        self.assertEqual(code, 1)
        self.assertIn("parsers: lines lowered from 70.00% to 65.00%", text)

    def test_a_record_that_does_not_match_the_step_covers_nothing(self) -> None:
        self.baseline_run()
        self.previous = self.ledger_path.read_text(encoding="ascii")
        self.lower_run()
        self.assertEqual(self.run_command("lower", "--subsystem", "parsers", "--reason",
                                          self.REASON)[0], 0)
        lowered = self.ledger_path.read_text(encoding="ascii")
        edits = {
            "no record": lambda doc: doc.pop("lowered"),
            "no reason": lambda doc: doc["lowered"]["parsers"].update(reason=" "),
            "another replaced pair": lambda doc: doc["lowered"]["parsers"]["from"].update(
                lines=[75, 100]),
            "lower than recorded": lambda doc: doc["subsystems"]["parsers"].update(lines=[60, 100]),
            "another subsystem": lambda doc: doc["subsystems"]["gui"].update(lines=[9, 100]),
        }
        for label, edit in edits.items():
            ledger = json.loads(lowered)
            edit(ledger)
            self.ledger_path.write_text(json.dumps(ledger), encoding="ascii")
            code, text = self.run_command("check")
            self.assertEqual(code, 1, label)
            self.assertIn("lowered from", text, label)

    def test_lower_needs_a_reason_a_subsystem_and_a_lower_rate(self) -> None:
        self.baseline_run()
        before = self.ledger_path.read_bytes()
        self.lower_run()
        self.assertEqual(self.run_command("lower", "--subsystem", "parsers")[0], 2)
        self.assertEqual(self.run_command("lower", "--reason", self.REASON)[0], 2)
        code, text = self.run_command("lower", "--subsystem", "gui", "--reason", self.REASON)
        self.assertEqual(code, 2)
        self.assertIn("nothing to lower", text)
        self.assertEqual(self.ledger_path.read_bytes(), before)

    def test_lower_refuses_a_run_that_would_still_fail(self) -> None:
        self.baseline_run()
        before = self.ledger_path.read_bytes()
        self.write_summary(self.entry("src/core/parse_mail.cpp", (70, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (5, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        code, text = self.run_command("lower", "--subsystem", "parsers", "--reason", self.REASON)
        self.assertEqual(code, 1)
        self.assertIn("gui: lines fell", text)
        self.assertEqual(self.ledger_path.read_bytes(), before)

    def test_update_keeps_the_record(self) -> None:
        self.baseline_run()
        self.lower_run()
        self.assertEqual(self.run_command("lower", "--subsystem", "parsers", "--reason",
                                          self.REASON)[0], 0)
        record = json.loads(self.ledger_path.read_text(encoding="ascii"))["lowered"]
        self.write_summary(self.entry("src/core/parse_mail.cpp", (75, 100), (60, 100)),
                           self.entry("src/gui/panel.cpp", (10, 100), (5, 50)),
                           self.entry("src/core/other.cpp", (50, 100), (20, 40)))
        self.assertEqual(self.run_command("update")[0], 0)
        ledger = json.loads(self.ledger_path.read_text(encoding="ascii"))
        self.assertEqual(ledger["lowered"], record)
        self.assertEqual(ledger["subsystems"]["parsers"]["lines"], [75, 100])


if __name__ == "__main__":
    unittest.main()
