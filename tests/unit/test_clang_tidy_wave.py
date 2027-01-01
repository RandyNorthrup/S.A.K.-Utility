"""Contracts of the burn-down wave tool (scripts/clang_tidy_wave.py): a wave's fixes are applied
only where they may be, and nothing is merged from an incomplete run."""

import contextlib
import io
import json
import shutil
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path
from unittest import mock

PROJECT_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT_ROOT / "scripts"))

import clang_tidy_ratchet as RATCHET  # noqa: E402
import clang_tidy_wave as WAVE  # noqa: E402

COMMA = "readability-trailing-comma"
NAMING = "readability-identifier-naming"
RUNNER_ROOT = "D:\\a\\repo\\repo"


class TreeTestCase(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for module in (WAVE, RATCHET):
            patcher = mock.patch.object(module, "REPO_ROOT", self.root)
            patcher.start()
            self.addCleanup(patcher.stop)

    def write(self, relative: str, text: str) -> str:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode("utf-8"))
        return text

    def read(self, relative: str) -> str:
        return (self.root / relative).read_bytes().decode("utf-8")

    def call(self, *arguments: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = WAVE.main(list(arguments))
        return code, out.getvalue()


class FormattedTests(unittest.TestCase):
    def passes(self, *texts: bytes):
        """A formatter that gives these results one after another."""
        results = [mock.Mock(returncode=0, stdout=text) for text in texts]
        return mock.patch.object(WAVE.subprocess, "run", side_effect=results)

    def test_the_result_is_one_the_formatter_leaves_alone(self) -> None:
        with self.passes(b"once", b"twice", b"twice"):
            self.assertEqual(WAVE.formatted(b"start", "src/a.cpp"), b"twice")

    def test_a_file_the_formatter_never_settles_is_an_error(self) -> None:
        with self.passes(*[b"%d" % n for n in range(WAVE.FORMAT_PASSES)]):
            with self.assertRaises(WAVE.WaveError):
                WAVE.formatted(b"start", "src/a.cpp")


class ApplyTests(TreeTestCase):
    def setUp(self) -> None:
        super().setUp()
        # The formatter is not under test, except where a test replaces it with one that reflows.
        self.format = lambda data, _file: data
        patcher = mock.patch.object(WAVE, "formatted", side_effect=lambda d, f: self.format(d, f))
        patcher.start()
        self.addCleanup(patcher.stop)

    def fix(self, relative: str, before: str, text: str, check: str = COMMA, length: int = 0,
            others: tuple = ()) -> dict:
        offset = self.read(relative).encode("utf-8").index(before.encode("utf-8")) + len(before)
        return {"check": check, "file": relative, "offset": offset, "message": "m",
                "edits": [[relative, offset, length, text], *others]}

    def finding(self, relative: str, line: int, check: str) -> dict:
        return {"file": relative, "line": line, "column": 1, "check": check, "message": "m"}

    def apply(self, fixes: list[dict], findings: list[dict], *extra: str,
              checks: str = COMMA) -> str:
        (self.root / "fixes.json").write_text(json.dumps({"fixes": fixes}), encoding="utf-8")
        (self.root / "inv.json").write_text(json.dumps({"findings": findings}), encoding="utf-8")
        code, out = self.call("apply", "--fixes", str(self.root / "fixes.json"), "--inventory",
                              str(self.root / "inv.json"), "--checks", checks, *extra)
        self.assertEqual(code, 0, out)
        return out

    def test_a_fix_is_applied_to_the_bytes_of_a_crlf_file(self) -> None:
        self.write("src/core/a.cpp", "int a[] = {\r\n    1,\r\n    2\r\n};\r\n")
        out = self.apply([self.fix("src/core/a.cpp", "2", ",")],
                         [self.finding("src/core/a.cpp", 3, COMMA)])
        self.assertEqual(self.read("src/core/a.cpp"), "int a[] = {\r\n    1,\r\n    2,\r\n};\r\n")
        self.assertIn("applied 1 fixes in 1 files", out)

    def test_a_replacement_of_several_lines_gets_the_files_line_ends(self) -> None:
        self.write("src/core/a.cpp", "a(1);\r\n")
        self.apply([self.fix("src/core/a.cpp", "1", "\n,2")], [])
        self.assertEqual(self.read("src/core/a.cpp"), "a(1\r\n,2);\r\n")

    def test_a_line_with_a_finding_the_wave_keeps_is_left_alone(self) -> None:
        text = self.write("src/core/a.cpp", "T BadName{1,\n    2};\nT good{1,\n    3};\n")
        fixes = [self.fix("src/core/a.cpp", "2", ","), self.fix("src/core/a.cpp", "3", ",")]
        out = self.apply(fixes, [self.finding("src/core/a.cpp", 2, COMMA),
                                 self.finding("src/core/a.cpp", 2, NAMING),
                                 self.finding("src/core/a.cpp", 4, COMMA)])
        self.assertEqual(self.read("src/core/a.cpp"), text.replace("3}", "3,}"))
        self.assertIn("dropped     1  " + COMMA + ": changes a line with a finding", out)

    def test_a_reflow_that_moves_such_a_line_takes_its_fix_out(self) -> None:
        text = self.write("src/core/a.cpp", "T BadName{1,\n    2};\n")
        self.format = lambda data, _file: data.replace(b"BadName{1,", b"BadName{\n    1,") \
            if b"2,}" in data else data
        self.apply([self.fix("src/core/a.cpp", "2", ",")],
                   [self.finding("src/core/a.cpp", 2, COMMA),
                    self.finding("src/core/a.cpp", 1, NAMING)])
        self.assertEqual(self.read("src/core/a.cpp"), text)

    def test_closed_third_party_disk_and_qt_files_are_refused(self) -> None:
        for name in ("src/gui/p.cpp", "src/third_party/t.cpp", "src/core/partition_x.cpp"):
            self.write(name, "int a{1};\n")
        self.write("include/sak/w.h", "class W { Q_OBJECT\nprivate:\nprivate Q_SLOTS:\n};\n")
        meaning = "performance-use-std-move"
        out = self.apply([
            self.fix("src/gui/p.cpp", "1", ","), self.fix("src/third_party/t.cpp", "1", ","),
            self.fix("src/core/partition_x.cpp", "1", ",", meaning),
            self.fix("include/sak/w.h", "Q_OBJECT\n", "", WAVE.ACCESS_SPECIFIERS, 8),
        ], [], "--closed", "^src/gui/", checks=",".join((COMMA, meaning, WAVE.ACCESS_SPECIFIERS)))
        self.assertIn("applied 0 fixes", out)
        for why in ("a closed file", "outside first-party", "Partition Manager disk code",
                    "a file with a Qt class"):
            self.assertIn(why, out)

    def test_a_comma_that_separates_is_never_deleted(self) -> None:
        # clang-tidy 23 takes the comma after an empty list for the list's own trailing comma.
        self.write("src/core/a.cpp", 'f(T{}, "a");\ng(T{1, });\n')
        out = self.apply([self.fix("src/core/a.cpp", "T{}", "", COMMA, 1),
                          self.fix("src/core/a.cpp", "T{1", "", COMMA, 1)], [])
        self.assertEqual(self.read("src/core/a.cpp"), 'f(T{}, "a");\ng(T{1 });\n')
        self.assertIn("deletes a comma that separates", out)

    def test_lines_left_for_a_hand_fix_keep_their_lists(self) -> None:
        self.write("src/core/a.cpp", "a{1};\nb{2};\nint c;\n")
        # Only the checks that break a list onto more lines: the type's fix is applied there too.
        fixes = [self.fix("src/core/a.cpp", "1", ","), self.fix("src/core/a.cpp", "2", ","),
                 self.fix("src/core/a.cpp", "b{2};\n", "auto", "modernize-use-auto", 3)]
        out = self.apply(fixes, [], "--leave", "src/core/a.cpp:2:3",
                         checks=COMMA + ",modernize-use-auto")
        self.assertEqual(self.read("src/core/a.cpp"), "a{1,};\nb{2};\nauto c;\n")
        self.assertIn("left for a hand fix", out)

    def test_a_check_whose_own_fix_is_wrong_is_left_to_hand(self) -> None:
        text = self.write("src/core/a.cpp", "void f() {}\n")
        for check in WAVE.BY_HAND:
            out = self.apply([self.fix("src/core/a.cpp", "", "static ", check)], [], checks=check)
            self.assertEqual(self.read("src/core/a.cpp"), text)
            self.assertIn(check + ": by hand", out)

    def test_fixes_that_together_write_broken_code_stop_the_wave(self) -> None:
        text = self.write("src/core/a.cpp", "S() : a(0), b(0) {} // , ,\nauto x = y;\nf(1, 2);\n")
        move, copy = "performance-use-std-move", "performance-unnecessary-copy-initialization"
        for fixes in ([self.fix("src/core/a.cpp", ": ", "", move, 4)],
                      [self.fix("src/core/a.cpp", "f(1, ", "", move, 0),
                       self.fix("src/core/a.cpp", "f(1,", ",", copy)],
                      [self.fix("src/core/a.cpp", "{} // , ,\n", "const auto& const", move, 4)]):
            (self.root / "fixes.json").write_text(json.dumps({"fixes": fixes}), encoding="utf-8")
            (self.root / "inv.json").write_text('{"findings": []}', encoding="utf-8")
            code, out = self.call("apply", "--fixes", str(self.root / "fixes.json"), "--inventory",
                                  str(self.root / "inv.json"), "--checks", f"{move},{copy}")
            self.assertEqual(code, 2, out)
            self.assertIn("the fixes together write", out)
            self.assertEqual(self.read("src/core/a.cpp"), text)

    def test_what_only_looks_broken_does_not_stop_the_wave(self) -> None:
        # An empty macro argument was there before the edit; a comment and a literal are not code.
        self.write("src/core/a.cpp", "M(, 1);\nint a[]{1};\n")
        self.apply([self.fix("src/core/a.cpp", "{1", ', /* (, , */ sizeof "{, "')], [])
        self.assertIn('{1, /* (, , */ sizeof "{, "}', self.read("src/core/a.cpp"))

    def test_a_syntax_fix_is_allowed_in_disk_code(self) -> None:
        self.write("src/core/partition_x.cpp", "int a{1};\n")
        self.apply([self.fix("src/core/partition_x.cpp", "1", ",")], [])
        self.assertEqual(self.read("src/core/partition_x.cpp"), "int a{1,};\n")

    def test_overlapping_and_disputed_fixes_stay_out_and_equal_ones_are_one(self) -> None:
        text = self.write("include/sak/h.h", "f(T{}, next);\ng(1);\nh(2);\n")
        inner = self.fix("include/sak/h.h", "f(", "", "modernize-use-auto", 5)
        outer = self.fix("include/sak/h.h", "f(T", "x", "modernize-raw-string-literal", 4)
        disputed = [self.fix("include/sak/h.h", "g(1", t) for t in (",", ";")]
        once = self.fix("include/sak/h.h", "h(2", ",")
        out = self.apply([inner, outer, *disputed, once, dict(once)], [],
                         checks=COMMA + ",modernize-use-auto,modernize-raw-string-literal")
        self.assertIn("translation units disagree", out)
        self.assertIn("overlaps another fix", out)
        self.assertNotIn(",;", self.read("include/sak/h.h"))
        self.assertIn("g(1);", self.read("include/sak/h.h"))
        self.assertNotEqual(self.read("include/sak/h.h"), text)

    def test_a_fix_over_two_files_is_applied_in_both_or_neither(self) -> None:
        one = self.write("src/core/a.cpp", "int f(int);\n")
        self.write("include/sak/a.h", "int f(int); int Bad;\n")
        fix = self.fix("src/core/a.cpp", "f(int", " x", "readability-named-parameter", 0,
                       (["include/sak/a.h", 9, 0, " x"],))
        self.apply([fix], [self.finding("include/sak/a.h", 1, NAMING)],
                   checks="readability-named-parameter")
        self.assertEqual(self.read("src/core/a.cpp"), one)


class MergeTests(TreeTestCase):
    def shard(self, index: int, units: list[str], lines: list[str], fixes: str = "") -> None:
        folder = self.root / "shards" / f"s{index}"
        (folder / "fixes").mkdir(parents=True)
        every = ["src/core/a.cpp", "src/core/b.cpp"]
        (folder / "shard.json").write_text(json.dumps({
            "shard": index, "shards": 2, "root": RUNNER_ROOT, "units": units, "all_units": every,
            "llvm": "23.1.3", "config_sha256": RATCHET.config_sha256()}), encoding="utf-8")
        count = len(units)
        log = [f"Running clang-tidy in 4 threads for {count} files out of {count} in compilation "
               f"database ...", *(f"[{i + 1}/{count}][1.0s] tidy" for i in range(count)), *lines]
        (folder / "clang-tidy.log").write_text("\n".join(log) + "\n", encoding="utf-8")
        (folder / "fixes" / "x.yaml").write_text(fixes, encoding="utf-8")

    def setUp(self) -> None:
        super().setUp()
        config = self.root / ".clang-tidy"
        config.write_text("Checks: '-*'\n", encoding="ascii")
        patcher = mock.patch.object(RATCHET, "config_sha256", return_value="c")
        patcher.start()
        self.addCleanup(patcher.stop)
        self.write("include/sak/h.h", "int a;\nint b;\n")
        self.out = self.root / "merged"
        self.line = (f"{RUNNER_ROOT}\\include\\sak/h.h:2:5: error: bad "
                     f"[{COMMA},-warnings-as-errors]")
        self.yaml = (
            "MainSourceFile: ''\nDiagnostics:\n  - DiagnosticName: " + COMMA + "\n"
            "    DiagnosticMessage:\n      Message: bad\n"
            f"      FilePath: '{RUNNER_ROOT}\\include\\sak/h.h'\n      FileOffset: 12\n"
            "      Replacements:\n"
            f"        - FilePath: '{RUNNER_ROOT}\\include\\sak/h.h'\n"
            "          Offset: 12\n          Length: 0\n          ReplacementText: ','\n")

    def merge(self) -> tuple[int, str]:
        return self.call("merge", "--shards-dir", str(self.root / "shards"), "--out", str(self.out))

    def test_a_header_finding_two_shards_saw_is_one_finding_and_one_fix(self) -> None:
        self.shard(0, ["src/core/a.cpp"], [self.line], self.yaml)
        self.shard(1, ["src/core/b.cpp"], [self.line], self.yaml)
        code, out = self.merge()
        self.assertEqual(code, 0, out)
        merged = RATCHET.parse_log(RATCHET.read_log(self.out / "full.log"), self.root,
                                   expected_units=2, log_root=Path(RUNNER_ROOT))
        self.assertEqual(merged.problems, [])
        self.assertEqual([(f.file, f.line) for f in merged.findings], [("include/sak/h.h", 2)])
        fixes = json.loads((self.out / "fixes.json").read_text(encoding="utf-8"))["fixes"]
        self.assertEqual([f["edits"] for f in fixes], [[["include/sak/h.h", 12, 0, ","]]])

    def test_a_missing_shard_or_an_unhealthy_one_merges_nothing(self) -> None:
        self.shard(0, ["src/core/a.cpp"], [])
        code, out = self.merge()
        self.assertEqual(code, 2)
        self.assertIn("1 of 2 shards", out)
        self.shard(1, ["src/core/a.cpp"], [])
        code, out = self.merge()
        self.assertEqual(code, 2)
        self.assertIn("cover 1 of 2 units", out)
        shutil.rmtree(self.root / "shards" / "s1")
        self.shard(1, ["src/core/b.cpp"], ["Error while processing x.cpp."])
        code, out = self.merge()
        self.assertEqual(code, 2)
        self.assertIn("shard 1 is not healthy", out)
        self.assertFalse((self.out / "full.log").exists())


class ShardAndReviewTests(TreeTestCase):
    def test_a_line_of_the_edited_file_is_found_in_the_analyzed_one(self) -> None:
        before = ["a", "b", "c", "d", "e"]
        after = ["a", "b1", "b2", "b3", "c", "d", "new", "e"]
        ranges = WAVE.changed_ranges(before, after)
        found = {after[n - 1]: before[WAVE.line_before(n, ranges) - 1] for n in (1, 2, 4, 5, 6, 8)}
        self.assertEqual(found, {"a": "a", "b1": "b", "b3": "b", "c": "c", "d": "d", "e": "e"})

    def test_the_shards_hold_every_unit_once(self) -> None:
        units = [f"src/core/u{i}.cpp" for i in range(11)]
        for i, unit in enumerate(units):
            self.write(unit, "x" * (i * 50_000))
        shards = [WAVE.shard_units(units, i, 4, self.root) for i in range(4)]
        self.assertEqual(Counter(u for s in shards for u in s), Counter(units))
        with self.assertRaises(WAVE.WaveError):
            WAVE.shard_units(units, 4, 4, self.root)

    def test_removed_tokens_are_listed_and_insertions_are_not(self) -> None:
        self.assertEqual(WAVE.removed_tokens("f(T{}, next);", "f(T{} next);"),
                         [(",", "", "f ( T { }")])
        self.assertEqual(WAVE.removed_tokens("T{1, 2};", "T{.a = 1, .b = 2,};"), [])
        self.assertEqual(WAVE.removed_tokens("a; // note, here", "// note, here\na;"), [])


if __name__ == "__main__":
    unittest.main()
