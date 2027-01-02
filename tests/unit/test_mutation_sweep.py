# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Contracts of the generated mutation sweep (scripts/mutation_sweep.py)."""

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
MODULE_PATH = PROJECT_ROOT / "scripts" / "mutation_sweep.py"
sys.path.insert(0, str(PROJECT_ROOT / "scripts"))
SPEC = importlib.util.spec_from_file_location("sak_mutation_sweep", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"Could not load {MODULE_PATH}")
SWEEP = importlib.util.module_from_spec(SPEC)
# dataclasses resolve string annotations through sys.modules.
sys.modules[SPEC.name] = SWEEP
SPEC.loader.exec_module(SWEEP)

SOURCE = """\
// a < b in a comment is never mutated
bool guard(int size, int limit, bool allowed) {
    if (size > limit && allowed) {
        return false;
    }
    const char* text = "a == b";
    Q_ASSERT(size >= 0);
    record(size);
    return !allowed || size == limit;
}
int total(int a, int b) { return a + b; }
"""


def mutations(line: str) -> list[tuple[str, str]]:
    masked, _ = SWEEP.mask_code(line, False)
    return SWEEP.line_mutations(line, masked)


class OperatorTests(unittest.TestCase):
    def test_relational_and_logical_operators(self) -> None:
        found = mutations("    if (size > limit && allowed) {")
        self.assertIn(("ROR", "    if (size >= limit && allowed) {"), found)
        self.assertIn(("LCR", "    if (size > limit || allowed) {"), found)
        self.assertIn(("COND", "    if (!(size > limit && allowed)) {"), found)

    def test_negation_removal_and_boolean_literals(self) -> None:
        self.assertIn(("UOI", "    return allowed || size == limit;"),
                      mutations("    return !allowed || size == limit;"))
        self.assertEqual(mutations("        return false;"), [("BOOL", "        return true;")])

    def test_strings_comments_asserts_and_preprocessor_are_not_mutated(self) -> None:
        self.assertEqual(mutations('    const char* text = "a == b";'), [])
        self.assertEqual(mutations("// a < b in a comment"), [])
        self.assertEqual(mutations("    Q_ASSERT(size >= 0);"), [])
        self.assertEqual(mutations("#if A == B"), [])

    def test_templates_shifts_and_arrows_are_not_relational(self) -> None:
        self.assertEqual([m for m in mutations("    std::vector<int> v = f<x>(a->b);")
                          if m[0] == "ROR"], [])
        self.assertEqual([m for m in mutations("    stream << value >> other;")
                          if m[0] == "ROR"], [])

    def test_call_statement_deletion_but_not_declarations(self) -> None:
        self.assertIn(("SDL", "    {}"), mutations("    record(size);"))
        self.assertIn(("SDL", "    {}"), mutations("    m_items.clear();"))
        self.assertNotIn(("SDL", "    {}"), mutations("    QString name(value);"))
        self.assertNotIn(("SDL", "    {}"), mutations("    return record(size);"))

    def test_arithmetic_skips_text_building(self) -> None:
        self.assertIn(("AOR", "int total(int a, int b) { return a - b; }"),
                      mutations("int total(int a, int b) { return a + b; }"))
        self.assertEqual([m for m in mutations('    QString s = a + QStringLiteral("x");')
                          if m[0] == "AOR"], [])

    def test_if_constexpr_and_init_statements_keep_their_condition(self) -> None:
        self.assertEqual([m for m in mutations("    if constexpr (kFlag) {") if m[0] == "COND"], [])
        self.assertEqual([m for m in mutations("    if (auto x = f(); x) {") if m[0] == "COND"], [])


class GenerationTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root / "src").mkdir()
        (self.root / "src" / "guard.cpp").write_bytes(SOURCE.replace("\n", "\r\n").encode())

    def test_identities_are_stable_when_lines_move(self) -> None:
        first = {m.identity for m in SWEEP.generate_file("src/guard.cpp", self.root)}
        moved = "// header\r\n" + SOURCE.replace("\n", "\r\n")
        (self.root / "src" / "guard.cpp").write_bytes(moved.encode())
        second = {m.identity for m in SWEEP.generate_file("src/guard.cpp", self.root)}
        self.assertEqual(first, second)

    def test_every_mutant_has_a_unique_find(self) -> None:
        text = SOURCE
        lines = text.split("\n")
        for mutant in SWEEP.generate_file("src/guard.cpp", self.root):
            find, replace = SWEEP.unique_find(lines, mutant.line - 1, mutant.mutated, text)
            self.assertEqual(text.count(find), 1)
            self.assertNotEqual(find, replace)

    def test_repeated_line_is_widened_until_unique(self) -> None:
        text = "a();\nx = y == z;\nb();\nx = y == z;\n"
        lines = text.split("\n")
        find, replace = SWEEP.unique_find(lines, 3, "x = y != z;", text)
        self.assertEqual(find, "b();\nx = y == z;")
        self.assertEqual(replace, "b();\nx = y != z;")

    def test_sample_is_the_lowest_identities_and_stable(self) -> None:
        mutants = SWEEP.generate_file("src/guard.cpp", self.root)
        chosen = SWEEP.selected({"sample": 3}, mutants)
        self.assertEqual([m.identity for m in chosen],
                         sorted(m.identity for m in mutants)[:3])
        self.assertEqual(len(SWEEP.selected({}, mutants)), len(mutants))


SUBSYSTEM = {"name": "guard", "files": ["src/guard.cpp"], "target": "test_guard",
             "ctest_regex": "^test_guard$"}


class RatchetTests(unittest.TestCase):
    def report(self, verdicts: dict[str, str], complete: bool = True) -> dict:
        return {"schema": "sak-mutation-sweep-report 1", "complete": complete,
                "results": [{"id": k, "verdict": v} for k, v in verdicts.items()]}

    def baseline(self, score: float, survivors: list[str], subsystem: dict = SUBSYSTEM) -> dict:
        return {"subsystems": {"guard": {"fingerprint": SWEEP.fingerprint(subsystem),
                                         "score": score, "survivors": survivors}}}

    def test_stillborn_mutants_leave_the_score(self) -> None:
        score = SWEEP.score_of(self.report({"a": "KILLED", "b": "SURVIVED", "c": "STILLBORN"}), 9)
        self.assertEqual((score.killed, score.survived, score.stillborn), (1, 1, 1))
        self.assertAlmostEqual(score.score, 50.0)

    def test_new_survivor_fails_and_known_one_passes(self) -> None:
        baseline = self.baseline(50.0, ["b"])
        known = SWEEP.score_of(self.report({"a": "KILLED", "b": "SURVIVED"}), 2)
        self.assertEqual(SWEEP.compare("guard", known, baseline, SUBSYSTEM), [])
        new = SWEEP.score_of(self.report({"a": "SURVIVED", "b": "KILLED"}), 2)
        self.assertTrue(any("new surviving mutant a" in p
                            for p in SWEEP.compare("guard", new, baseline, SUBSYSTEM)))

    def test_score_drop_fails(self) -> None:
        lower = SWEEP.score_of(self.report({"a": "KILLED", "b": "SURVIVED"}), 2)
        self.assertTrue(any("score fell" in p for p in
                            SWEEP.compare("guard", lower, self.baseline(75.0, ["b"]), SUBSYSTEM)))

    def test_unrecorded_subsystem_fails(self) -> None:
        score = SWEEP.score_of(self.report({"a": "KILLED"}), 1)
        self.assertTrue(SWEEP.compare("guard", score, {"subsystems": {}}, SUBSYSTEM))

    def test_changed_entry_or_rules_need_a_new_record(self) -> None:
        score = SWEEP.score_of(self.report({"a": "KILLED"}), 1)
        sampled = dict(SUBSYSTEM, sample=10)
        problems = SWEEP.compare("guard", score, self.baseline(100.0, []), sampled)
        self.assertTrue(any("changed since the baseline" in p for p in problems))

    def test_resume_keeps_the_verdicts_of_a_run_that_was_stopped(self) -> None:
        # A stopped run's verdicts live only in its part report; --resume counts them with the
        # report's, and runs nothing when every selected mutant is decided.
        mutants = [SWEEP.Mutant("src/guard.cpp", n, "ROR", "a < b", "a <= b", f"{n:012x}")
                   for n in (1, 2, 3)]
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            report = self.report({mutants[0].id: "KILLED"}, complete=False)
            part = self.report({mutants[1].id: "SURVIVED", mutants[2].id: "STILLBORN"},
                               complete=False)
            (out / "guard.report.json").write_text(json.dumps(report), encoding="utf-8")
            (out / "guard.part.json").write_text(json.dumps(part), encoding="utf-8")
            with mock.patch.object(SWEEP, "candidates", return_value=mutants), \
                    mock.patch.object(SWEEP, "output_dir", return_value=out), \
                    mock.patch.object(SWEEP.subprocess, "run") as harness:
                score, _ = SWEEP.run_subsystem({}, SUBSYSTEM, resume=True)
            harness.assert_not_called()
            self.assertEqual((score.killed, score.survived, score.stillborn), (1, 1, 1))
            self.assertTrue(json.loads((out / "guard.report.json").read_text())["complete"])
            self.assertFalse((out / "guard.part.json").exists())

    def test_a_verdict_removed_from_the_report_runs_again(self) -> None:
        # After a run, the report alone holds the verdicts: removing one from it (the test that
        # decided it changed) makes --resume run that mutant again, not take it back from the
        # part report the harness wrote.
        mutants = [SWEEP.Mutant("src/guard.cpp", n, "ROR", "a < b", "a <= b", f"{n:012x}")
                   for n in (1, 2)]
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            ran: list[list[str]] = []

            def harness(command: list[str], **_: object) -> mock.Mock:
                ids = [m.id for m in mutants if m.id not in {r["id"] for r in json.loads(
                    (out / "guard.report.json").read_text())["results"]}]
                ran.append(ids)
                Path(command[-1]).write_text(json.dumps(self.report(
                    {i: "KILLED" for i in ids})), encoding="utf-8")
                return mock.Mock(returncode=0)

            with mock.patch.object(SWEEP, "candidates", return_value=mutants), \
                    mock.patch.object(SWEEP, "output_dir", return_value=out), \
                    mock.patch.object(SWEEP, "write_catalog", return_value=out / "c.json"), \
                    mock.patch.object(SWEEP.subprocess, "run", side_effect=harness):
                SWEEP.run_subsystem({}, SUBSYSTEM, resume=True)
                report = json.loads((out / "guard.report.json").read_text())
                report["results"] = [r for r in report["results"] if r["id"] != mutants[0].id]
                report["complete"] = False
                (out / "guard.report.json").write_text(json.dumps(report), encoding="utf-8")
                score, _ = SWEEP.run_subsystem({}, SUBSYSTEM, resume=True)
            self.assertEqual(ran, [[mutants[0].id, mutants[1].id], [mutants[0].id]])
            self.assertEqual(score.killed, 2)

    def test_a_batch_runs_at_most_its_count_and_resume_finishes(self) -> None:
        # --max-mutants bounds one run (a test PC's build slot is held at most two hours);
        # the run says the batch is done, not that it failed, and --resume decides the rest.
        mutants = [SWEEP.Mutant("src/guard.cpp", n, "ROR", "a < b", "a <= b", f"{n:012x}")
                   for n in (1, 2, 3)]
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            ran: list[list[str]] = []

            def catalog(_config: dict, _subsystem: dict, batch: list) -> Path:
                ran.append([m.id for m in batch])
                return out / "c.json"

            def harness(command: list[str], **_: object) -> mock.Mock:
                Path(command[-1]).write_text(json.dumps(self.report(
                    {i: "KILLED" for i in ran[-1]})), encoding="utf-8")
                return mock.Mock(returncode=0)

            with mock.patch.object(SWEEP, "candidates", return_value=mutants), \
                    mock.patch.object(SWEEP, "output_dir", return_value=out), \
                    mock.patch.object(SWEEP, "write_catalog", side_effect=catalog), \
                    mock.patch.object(SWEEP.subprocess, "run", side_effect=harness):
                with self.assertRaises(SWEEP.BatchDone):
                    SWEEP.run_subsystem({}, SUBSYSTEM, resume=True, max_mutants=2)
                score, _ = SWEEP.run_subsystem({}, SUBSYSTEM, resume=True, max_mutants=2)
            self.assertEqual(ran, [[mutants[0].id, mutants[1].id], [mutants[2].id]])
            self.assertTrue(score.complete)
            self.assertEqual(score.killed, 3)

    def test_a_batch_needs_resume(self) -> None:
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            SWEEP.main(["run", "--subsystem", "guard", "--max-mutants", "2"])

    def test_hand_edited_baseline_is_weaker_than_the_one_it_replaced(self) -> None:
        before = self.baseline(80.0, ["b"])
        self.assertEqual(SWEEP.weakened(before, before), [])
        more = self.baseline(80.0, ["b", "c"])
        self.assertTrue(any("accepts survivor c" in p for p in SWEEP.weakened(before, more)))
        lower = self.baseline(70.0, ["b"])
        self.assertTrue(any("score lowered" in p for p in SWEEP.weakened(before, lower)))
        remeasured = self.baseline(10.0, ["x"], dict(SUBSYSTEM, sample=5))
        self.assertEqual(SWEEP.weakened(before, remeasured), [],
                         "a new fingerprint is a new measurement, not a weakening")


if __name__ == "__main__":
    unittest.main()
