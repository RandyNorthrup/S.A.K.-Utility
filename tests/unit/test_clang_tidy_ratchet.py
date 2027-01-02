# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Contracts of the clang-tidy finding ratchet (scripts/clang_tidy_ratchet.py)."""

import contextlib
import importlib.util
import io
import json
import re
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path
from unittest import mock

PROJECT_ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = PROJECT_ROOT / "scripts" / "clang_tidy_ratchet.py"
sys.path.insert(0, str(PROJECT_ROOT / "scripts"))
SPEC = importlib.util.spec_from_file_location("sak_clang_tidy_ratchet", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"Could not load {MODULE_PATH}")
RATCHET = importlib.util.module_from_spec(SPEC)
# dataclasses resolve string annotations through sys.modules.
sys.modules[SPEC.name] = RATCHET
SPEC.loader.exec_module(RATCHET)


def healthy_log(root: Path, diagnostics: list[str], units: int = 2) -> str:
    lines = [f"Running clang-tidy in 3 threads for {units} files out of {units} in "
             f"compilation database with header-filter ..."]
    for index in range(1, units + 1):
        lines.append(f"[{index}/{units}] clang-tidy.exe ... {root}\\src\\core\\unit{index}.cpp")
    lines.extend(diagnostics)
    return "\n".join(lines) + "\n"


class TreeTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root / "src" / "core").mkdir(parents=True)
        (self.root / "include" / "sak").mkdir(parents=True)
        (self.root / "src" / "third_party").mkdir(parents=True)
        self.write("src/core/alpha.cpp", "#include \"sak/alpha.h\"\nint a = 0;\nint b = 0;\n")
        self.write("src/core/beta.cpp", "#include \"sak/alpha.h\"\nvoid f() {}\n")
        self.write("include/sak/alpha.h", "#pragma once\nint badName();\n")
        self.write("src/third_party/x.cpp", "int y;\n")

    def write(self, relative: str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def diag(self, relative: str, line: int, check: str, message: str = "bad thing",
             severity: str = "error", col: int = 5) -> str:
        native = str(self.root / relative.replace("/", "\\"))
        return f"{native}:{line}:{col}: {severity}: {message} [{check},-warnings-as-errors]"


class ParseLogTests(TreeTestCase):
    def test_healthy_log_dedupes_header_findings_and_drops_third_party(self) -> None:
        header = self.diag("include/sak/alpha.h", 2, "readability-identifier-naming",
                           "invalid case style for function 'badName'")
        log = healthy_log(self.root, [
            self.diag("src/core/alpha.cpp", 2, "misc-use-anonymous-namespace"),
            header, header,
            self.diag("src/third_party/x.cpp", 1, "misc-use-anonymous-namespace"),
        ])
        analysis = RATCHET.parse_log(log, self.root, expected_units=2)
        self.assertEqual(analysis.problems, [])
        self.assertEqual(len(analysis.findings), 2)
        self.assertEqual({f.file for f in analysis.findings},
                         {"src/core/alpha.cpp", "include/sak/alpha.h"})
        self.assertNotIn("-warnings-as-errors", analysis.findings[0].check)

    def test_compiler_error_and_processing_error_make_the_run_unhealthy(self) -> None:
        log = healthy_log(self.root, [
            self.diag("src/core/alpha.cpp", 2, "clang-diagnostic-error", "unknown type"),
            "Error while processing W:\\x\\src\\core\\alpha.cpp.",
        ])
        problems = RATCHET.parse_log(log, self.root, expected_units=2).problems
        self.assertTrue(any("compiler error" in p for p in problems), problems)
        self.assertTrue(any("could not process" in p for p in problems), problems)

    def test_error_line_outside_any_check_is_unhealthy(self) -> None:
        log = healthy_log(self.root, ["error: unable to handle compilation, expected one job"])
        problems = RATCHET.parse_log(log, self.root, expected_units=2).problems
        self.assertTrue(any("outside any check" in p for p in problems), problems)

    def test_echoed_source_text_is_not_an_error(self) -> None:
        log = healthy_log(self.root, [
            self.diag("src/core/alpha.cpp", 2, "misc-x"),
            '    2 |     const auto text = tr("Read error: %1 failed: error: x");',
            "W:\\x\\src\\core\\alpha.cpp:2:5: error: no member named 'x' in 'Y'",
        ])
        problems = RATCHET.parse_log(log, self.root, expected_units=2).problems
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("no member named", problems[0])

    def test_incomplete_run_is_unhealthy(self) -> None:
        log = healthy_log(self.root, [], units=3).replace("[3/3]", "")
        problems = RATCHET.parse_log(log, self.root, expected_units=3).problems
        self.assertTrue(any("completed 2 of 3" in p for p in problems), problems)

    def test_unit_count_must_match_the_selection(self) -> None:
        problems = RATCHET.parse_log(healthy_log(self.root, []), self.root,
                                     expected_units=5).problems
        self.assertTrue(any("expected 5" in p for p in problems), problems)

    def test_missing_summary_is_unhealthy(self) -> None:
        problems = RATCHET.parse_log("nothing ran\n", self.root).problems
        self.assertTrue(any("summary" in p for p in problems), problems)

    def test_finding_past_end_of_file_refuses(self) -> None:
        log = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 99, "misc-x")])
        with self.assertRaises(RATCHET.RatchetInputError):
            RATCHET.parse_log(log, self.root, expected_units=2)

    def test_log_from_another_checkout_maps_through_log_root(self) -> None:
        other = Path("W:/l6/repo")
        line = f"W:\\l6\\repo\\src\\core\\alpha.cpp:2:5: warning: x [misc-y]"
        analysis = RATCHET.parse_log(healthy_log(self.root, [line]), self.root,
                                     expected_units=2, log_root=other)
        self.assertEqual([f.file for f in analysis.findings], ["src/core/alpha.cpp"])


class IdentityTests(TreeTestCase):
    def test_identity_survives_a_line_shift_and_changes_with_the_line(self) -> None:
        log = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        before = RATCHET.parse_log(log, self.root, expected_units=2).findings[0]
        self.write("src/core/alpha.cpp", "// moved\n#include \"sak/alpha.h\"\nint a = 0;\n")
        log = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 3, "misc-x", col=9)])
        moved = RATCHET.parse_log(log, self.root, expected_units=2).findings[0]
        self.assertEqual(before.key(), moved.key())
        self.write("src/core/alpha.cpp", "// moved\n#include \"sak/alpha.h\"\nint a = 1;\n")
        edited = RATCHET.parse_log(log, self.root, expected_units=2).findings[0]
        self.assertNotEqual(before.key(), edited.key())

    def lambda_message(self, root: str, line: int) -> str:
        return (f"variable 'fail' of type '(lambda at {root}\\src\\core\\alpha.cpp:{line}:17)' "
                f"can be declared 'const'")

    def test_a_location_in_the_message_names_neither_the_checkout_nor_the_line(self) -> None:
        # clang names a lambda's type by where it is: a test PC's baseline met CI's checkout path,
        # and every line moved above the lambda changed the message (2026-11-18).
        here = RATCHET.parse_log(healthy_log(self.root, [self.diag(
            "src/core/alpha.cpp", 2, "misc-const-correctness",
            self.lambda_message(str(self.root), 2))]), self.root, expected_units=2).findings[0]
        other = Path("D:/a/S.A.K.-Utility/S.A.K.-Utility")
        other_text = "D:\\a\\S.A.K.-Utility\\S.A.K.-Utility"
        message = self.lambda_message(other_text, 40)
        line = f"{other_text}\\src\\core\\alpha.cpp:2:5: warning: {message} [misc-const-correctness]"
        there = RATCHET.parse_log(healthy_log(self.root, [line]), self.root, expected_units=2,
                                  log_root=other).findings[0]
        self.assertEqual(here.key(), there.key())
        self.assertIn(str(self.root), here.message, "the reported message stays as clang wrote it")

    def test_a_path_outside_the_checkout_keeps_only_its_file_name(self) -> None:
        self.assertEqual(
            RATCHET.checkout_neutral("aka 'C:\\Qt\\6.12.0\\include\\qstring.h:10:2' here", [self.root]),
            "aka 'qstring.h' here")
        self.assertEqual(RATCHET.checkout_neutral("no path: x:y 10:2", [self.root]),
                         "no path: x:y 10:2")


class CompareTests(TreeTestCase):
    def findings(self, *specs):
        log = healthy_log(self.root, [self.diag(*spec) for spec in specs])
        return RATCHET.parse_log(log, self.root, expected_units=2).findings

    def test_new_finding_fails_even_when_a_fixed_one_keeps_the_total(self) -> None:
        old = self.findings(("src/core/alpha.cpp", 2, "misc-x"))
        baseline = Counter(f.key() for f in old)
        now = self.findings(("src/core/alpha.cpp", 3, "misc-x"))
        result = RATCHET.compare(now, baseline, None)
        self.assertEqual(len(result.new), 1)
        self.assertEqual(sum(n for _, n in result.stale), 1)

    def test_partial_scope_reports_stale_rows_only_for_exact_files(self) -> None:
        old = self.findings(("src/core/alpha.cpp", 2, "misc-x"),
                            ("include/sak/alpha.h", 2, "misc-y"))
        baseline = Counter(f.key() for f in old)
        result = RATCHET.compare([], baseline, {"src/core/alpha.cpp"})
        self.assertEqual([key[0] for key, _ in result.stale], ["src/core/alpha.cpp"])
        self.assertEqual(RATCHET.compare([], baseline, set()).stale, [])

    def test_equal_identities_are_counted(self) -> None:
        self.write("src/core/alpha.cpp", "x;\nint a = 0;\nint a = 0;\n")
        old = self.findings(("src/core/alpha.cpp", 2, "misc-x"), ("src/core/alpha.cpp", 3, "misc-x"))
        baseline = Counter(f.key() for f in old)
        self.assertEqual(list(baseline.values()), [2])
        repeated = self.findings(("src/core/alpha.cpp", 2, "misc-x"), ("src/core/alpha.cpp", 3, "misc-x"),
                                 ("src/core/alpha.cpp", 2, "misc-x"))
        self.assertEqual(len(RATCHET.compare(repeated, baseline, None).new), 0,
                         "one location reported by two translation units is one finding")
        self.write("src/core/alpha.cpp", "x;\nint a = 0;\nint a = 0;\nint a = 0;\n")
        more = self.findings(("src/core/alpha.cpp", 2, "misc-x"), ("src/core/alpha.cpp", 3, "misc-x"),
                             ("src/core/alpha.cpp", 4, "misc-x"))
        self.assertEqual(len(RATCHET.compare(more, baseline, None).new), 1)

    def test_lowering_removes_only_what_no_longer_fires(self) -> None:
        old = self.findings(("src/core/alpha.cpp", 2, "misc-x"), ("src/core/alpha.cpp", 3, "misc-y"))
        baseline = Counter(f.key() for f in old)
        result = RATCHET.compare(old[:1], baseline, None)
        self.assertEqual(RATCHET.lowered(baseline, result.stale), Counter([old[0].key()]))


class SelectionTests(TreeTestCase):
    def units(self):
        return ["src/core/alpha.cpp", "src/core/beta.cpp"]

    def test_changed_source_is_analyzed_and_exact(self) -> None:
        selection = RATCHET.select_changed(["src/core/beta.cpp"], self.units(), self.root)
        self.assertEqual(selection.units, ["src/core/beta.cpp"])
        self.assertEqual(selection.exact_files, {"src/core/beta.cpp"})

    def test_changed_header_goes_through_its_own_source(self) -> None:
        selection = RATCHET.select_changed(["include/sak/alpha.h"], self.units(), self.root)
        self.assertEqual(selection.units, ["src/core/alpha.cpp"])
        self.assertEqual(selection.exact_files, set())

    def test_header_nothing_includes_is_named_not_analyzed(self) -> None:
        self.write("include/sak/lonely.h", "#pragma once\n")
        selection = RATCHET.select_changed(["include/sak/lonely.h"], self.units(), self.root)
        self.assertEqual(selection.units, [])
        self.assertTrue(any("no translation unit includes" in n for n in selection.notes))

    def test_source_missing_from_the_database_refuses(self) -> None:
        self.write("src/core/gamma.cpp", "int g;\n")
        with self.assertRaises(RATCHET.RatchetInputError):
            RATCHET.select_changed(["src/core/gamma.cpp"], self.units(), self.root)

    # A configuration without SAK_WEB_HOST does not build the web host's sources: CI's tidy until
    # 0.10.0, a local pre-check still (T2 tidy-changed, 2026-11-28: "ai_chat_web_view_factory.cpp
    # is not in the compilation database", exit 2).
    def test_source_this_configuration_does_not_build_is_named_not_analyzed(self) -> None:
        self.write("src/core/gamma.cpp", "int g;\n")
        self.write("CMakeLists.txt", "if(SAK_OPTION)\n  target_sources(x PRIVATE\n"
                                     "    src/core/gamma.cpp)\nendif()\n")
        built = {"src/core/alpha.cpp", "src/core/beta.cpp"}
        selection = RATCHET.select_changed(["src/core/gamma.cpp", "src/core/beta.cpp"],
                                           self.units(), self.root, built)
        self.assertEqual(selection.units, ["src/core/beta.cpp"])
        self.assertEqual(selection.exact_files, {"src/core/beta.cpp"})
        self.assertTrue(any(n.startswith("src/core/gamma.cpp: this configuration does not build")
                            for n in selection.notes), selection.notes)

    def test_source_a_subfolder_cmake_file_names_is_found_as_written_there(self) -> None:
        self.write("src/core/gamma.cpp", "int g;\n")
        self.write("tests/CMakeLists.txt", "add_executable(t ../src/core/gamma.cpp)\n")
        selection = RATCHET.select_changed(["src/core/gamma.cpp"], self.units(), self.root,
                                           {"src/core/alpha.cpp"})
        self.assertEqual(selection.units, [])
        self.assertTrue(any("does not build it" in n for n in selection.notes), selection.notes)

    def test_source_the_configured_tree_builds_but_the_database_lacks_refuses(self) -> None:
        self.write("src/core/gamma.cpp", "int g;\n")
        self.write("CMakeLists.txt", "add_library(x src/core/gamma.cpp)\n")
        with self.assertRaisesRegex(RATCHET.RatchetInputError, "built by the configured tree"):
            RATCHET.select_changed(["src/core/gamma.cpp"], self.units(), self.root,
                                   {"src/core/alpha.cpp", "src/core/gamma.cpp"})

    def test_source_no_cmake_file_names_refuses(self) -> None:
        self.write("src/core/gamma.cpp", "int g;\n")
        self.write("CMakeLists.txt", "add_library(x src/core/alpha.cpp)\n")
        # A build tree's copy is not the project's.
        self.write("build/CMakeLists.txt", "src/core/gamma.cpp\n")
        with self.assertRaisesRegex(RATCHET.RatchetInputError, "no CMake file names it"):
            RATCHET.select_changed(["src/core/gamma.cpp"], self.units(), self.root,
                                   {"src/core/alpha.cpp"})

    def test_built_sources_reads_every_project_of_the_configured_tree(self) -> None:
        self.assertIsNone(RATCHET.built_sources("build", self.root))
        self.write("build/CMakeCache.txt", "SAK_WEB_HOST:BOOL=OFF\n")
        self.assertIsNone(RATCHET.built_sources("build", self.root))  # configured, no project
        native = str(self.root).replace("/", "\\")
        self.write("build/sak_core.vcxproj",
                   f'<ItemGroup>\n  <ClCompile Include="{native}\\src\\core\\alpha.cpp" />\n'
                   f'  <ClCompile Include="{native}\\src\\core\\B&amp;eta.cpp">\n'
                   f'  </ClCompile>\n  <ClInclude Include="{native}\\include\\sak\\alpha.h" />\n'
                   f'</ItemGroup>\n')
        self.write("build/tests/test_x.vcxproj",
                   f'<ClCompile Include="{native}\\tests\\unit\\test_x.cpp" />\n')
        self.write("build/CMakeFiles/probe/probe.vcxproj",
                   f'<ClCompile Include="{native}\\src\\core\\probe.cpp" />\n')
        self.write("build/other.vcxproj", '<ClCompile Include="C:\\elsewhere\\x.cpp" />\n')
        self.assertEqual(RATCHET.built_sources("build", self.root),
                         {"src/core/alpha.cpp", "src/core/b&eta.cpp", "tests/unit/test_x.cpp"})

    def test_deleted_and_non_first_party_files_are_skipped(self) -> None:
        selection = RATCHET.select_changed(
            ["src/core/deleted.cpp", "docs/x.md", "src/third_party/x.cpp"], self.units(), self.root)
        self.assertEqual(selection.units, [])

    def test_include_filter_is_anchored_per_unit(self) -> None:
        pattern = RATCHET.include_filter(["src/core/alpha.cpp"])
        self.assertTrue(re.search(pattern, "W:/r/src/core/alpha.cpp"))
        self.assertFalse(re.search(pattern, "W:/r/src/core/alpha.cpp.bak"))
        self.assertFalse(re.search(pattern, "W:/r/src/core/xalpha.cpp"))


class BaselineCommandTests(TreeTestCase):
    def setUp(self) -> None:
        super().setUp()
        self.baseline = self.root / "baseline.txt"
        self.config = self.root / ".clang-tidy"
        self.config.write_text("Checks: '-*,misc-*'\n", encoding="ascii")
        for name, value in {"BASELINE_PATH": self.baseline, "CONFIG_PATH": self.config,
                            "REPO_ROOT": self.root}.items():
            patcher = mock.patch.object(RATCHET, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.previous = None
        history = mock.patch.object(RATCHET.ratchet_history, "previous_text",
                                    side_effect=lambda *_args: self.previous)
        history.start()
        self.addCleanup(history.stop)

    def run_main(self, log: str, *extra: str) -> tuple[int, str]:
        log_path = self.root / "tidy.log"
        log_path.write_text(log, encoding="utf-8")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = RATCHET.main(["--mode", "full", "--from-log", str(log_path),
                                 "--llvm-version", "23.1.3", *extra])
        return code, out.getvalue()

    def test_init_check_update_cycle(self) -> None:
        two = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x"),
                                      self.diag("src/core/alpha.cpp", 3, "misc-y")])
        self.assertEqual(self.run_main(two, "--init-baseline")[0], 0)
        self.assertEqual(sum(RATCHET.read_baseline(self.baseline).rows.values()), 2)
        self.assertEqual(self.run_main(two)[0], 0)
        self.assertEqual(self.run_main(two, "--init-baseline")[0], 2,
                         "an existing baseline for the same tool and config is never rewritten")

        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        code, text = self.run_main(one)
        self.assertEqual(code, 1, "a fixed finding fails until the baseline is lowered")
        self.assertIn("FIXED but still baselined", text)
        self.assertEqual(self.run_main(one, "--update-baseline")[0], 0)
        self.assertEqual(sum(RATCHET.read_baseline(self.baseline).rows.values()), 1)
        self.assertEqual(self.run_main(one)[0], 0)

    def test_update_refuses_while_a_new_finding_exists(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        self.run_main(one, "--init-baseline")
        before = self.baseline.read_bytes()
        swapped = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 3, "misc-x")])
        code, text = self.run_main(swapped, "--update-baseline")
        self.assertEqual(code, 1)
        self.assertIn("refused", text)
        self.assertEqual(self.baseline.read_bytes(), before)

    def test_config_or_tool_change_needs_a_rebaseline(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        self.run_main(one, "--init-baseline")
        self.config.write_text("Checks: '-*,misc-*,bugprone-*'\n", encoding="ascii")
        self.assertEqual(self.run_main(one)[0], 2)
        self.assertEqual(self.run_main(one, "--init-baseline")[0], 0,
                         "a changed config may be re-baselined from a full run")

    def test_an_older_identity_version_needs_a_rebaseline(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        self.run_main(one, "--init-baseline")
        self.assertIn(f"# identity: {RATCHET.IDENTITY_VERSION}",
                      self.baseline.read_text(encoding="ascii"))
        # A baseline written before the identity was versioned has no identity line: version 1.
        old = "\n".join(l for l in self.baseline.read_text(encoding="ascii").splitlines()
                        if not l.startswith("# identity:")) + "\n"
        self.baseline.write_text(old, encoding="ascii")
        self.assertEqual(RATCHET.read_baseline(self.baseline).identity, 1)
        code, text = self.run_main(one)
        self.assertEqual(code, 2)
        self.assertIn("identity version 1", text)
        self.previous = old
        self.assertEqual(self.run_main(one, "--init-baseline")[0], 0,
                         "a changed identity is re-baselined from a full run")
        self.assertEqual(RATCHET.weakened(RATCHET.parse_baseline(old, "old"),
                                          RATCHET.read_baseline(self.baseline)), [],
                         "baselines of two identity versions are not compared row by row")

    def test_unhealthy_run_compares_nothing(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        self.run_main(one, "--init-baseline")
        broken = one + "Error while processing W:\\x\\src\\core\\alpha.cpp.\n"
        self.assertEqual(self.run_main(broken)[0], 2)

    def test_hand_raised_baseline_fails_against_the_one_it_replaced(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        self.run_main(one, "--init-baseline")
        self.previous = self.baseline.read_text(encoding="ascii")
        # A hand edit writes a second finding into the baseline instead of fixing it.
        two = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x"),
                                      self.diag("src/core/alpha.cpp", 3, "misc-y")])
        added = RATCHET.parse_log(two, self.root, expected_units=2).findings[1]
        baseline = RATCHET.read_baseline(self.baseline)
        baseline.rows[added.key()] += 1
        RATCHET.write_baseline(baseline, self.baseline)
        code, text = self.run_main(two)
        self.assertEqual(code, 1)
        self.assertIn("accepts findings the baseline it replaced did not", text)
        self.previous = self.baseline.read_text(encoding="ascii")
        self.assertEqual(self.run_main(two)[0], 0, "a baseline is not weaker than itself")

    def test_unknown_history_is_an_error_not_a_pass(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        self.run_main(one, "--init-baseline")
        with mock.patch.object(RATCHET.ratchet_history, "previous_text",
                               side_effect=RATCHET.ratchet_history.HistoryError("shallow")):
            self.assertEqual(self.run_main(one)[0], 2)

    def test_windows_powershell_utf16_log_is_read(self) -> None:
        # run_clang_tidy.ps1 run by Windows PowerShell writes its *> log as UTF-16 with a BOM.
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        log_path = self.root / "tidy16.log"
        log_path.write_bytes(one.encode("utf-16"))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = RATCHET.main(["--mode", "full", "--from-log", str(log_path), "--llvm-version",
                                 "23.1.3", "--init-baseline"])
        self.assertEqual(code, 0, out.getvalue())
        self.assertEqual(sum(RATCHET.read_baseline(self.baseline).rows.values()), 1)

    def test_malformed_baseline_refuses(self) -> None:
        self.baseline.write_text("# sak-clang-tidy-baseline 1\n# llvm: 23.1.3\n"
                                 "# config-sha256: x\nsrc/a.cpp\tmisc\tid\n", encoding="ascii")
        with self.assertRaises(RATCHET.RatchetInputError):
            RATCHET.read_baseline(self.baseline)

    def test_inventory_lists_every_finding(self) -> None:
        one = healthy_log(self.root, [self.diag("src/core/alpha.cpp", 2, "misc-x")])
        inventory = self.root / "inventory.json"
        self.run_main(one, "--init-baseline", "--inventory", str(inventory))
        payload = json.loads(inventory.read_text(encoding="utf-8"))
        self.assertEqual(payload["total"], 1)
        self.assertEqual(payload["findings"][0]["line"], 2)


if __name__ == "__main__":
    unittest.main()
