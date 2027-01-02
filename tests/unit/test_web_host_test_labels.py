# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""What scripts/check_web_host_test_labels.py catches, on planted trees and on this repository."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "scripts" / "check_web_host_test_labels.py"
SPEC = importlib.util.spec_from_file_location("check_web_host_test_labels", SCRIPT)
GATE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = GATE
SPEC.loader.exec_module(GATE)

LABELS = (
    "set(_sak_labels_web_runtime)\n"
    "if(SAK_WEB_HOST)\n"
    "    set(_sak_labels_web_runtime test_page)\n"
    "endif()\n"
)


def registration(name: str) -> str:
    return (
        f"add_executable({name}\n    unit/{name}.cpp\n)\n"
        f"add_test(NAME {name} COMMAND {name}\n"
        f'         -o "${{TEST_OUTPUT_DIR}}/{name}.txt,txt" -o -,txt)\n'
    )


class WebHostTestLabelsTests(unittest.TestCase):
    def scan(self, cmake: str, sources: dict[str, str] | None = None,
             product: dict[str, str] | None = None) -> list[str]:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "tests" / "unit").mkdir(parents=True)
            (root / "src" / "gui").mkdir(parents=True)
            (root / "tests" / "CMakeLists.txt").write_text(cmake, encoding="utf-8")
            for name, text in (sources or {}).items():
                (root / "tests" / "unit" / name).write_text(text, encoding="utf-8")
            for name, text in (product or {}).items():
                (root / "src" / "gui" / name).write_text(text, encoding="utf-8")
            findings, _ = GATE.scan(root)
            return findings

    def test_an_on_only_registration_without_a_web_label_is_named(self) -> None:
        cmake = LABELS + "if(SAK_WEB_HOST)\n" + registration("test_loading") + "endif()\n"
        findings = self.scan(cmake, {"test_loading.cpp": "int main() {}\n"})
        self.assertEqual(len(findings), 1)
        self.assertIn("test_loading is registered only under if(SAK_WEB_HOST)", findings[0])

    def test_web_host_unit_or_web_runtime_satisfies_it(self) -> None:
        cmake = (
            LABELS
            + "if(SAK_WEB_HOST)\n" + registration("test_loading") + registration("test_page")
            + "    list(APPEND _sak_labels_web_host_unit test_loading)\nendif()\n"
        )
        self.assertEqual(self.scan(cmake, {"test_loading.cpp": "", "test_page.cpp": ""}), [])

    def test_an_and_condition_is_on_only_and_an_or_is_not(self) -> None:
        cmake = (
            LABELS
            + "if(SAK_WEB_HOST AND WIN32)\n" + registration("test_and") + "endif()\n"
            + "if(SAK_WEB_HOST OR SAK_OTHER)\n" + registration("test_or") + "endif()\n"
            + "if(NOT SAK_WEB_HOST)\n" + registration("test_off")
            + "else()\n" + registration("test_else") + "endif()\n"
        )
        findings = "\n".join(self.scan(cmake))
        self.assertIn("test_and is registered only", findings)
        self.assertIn("test_else is registered only", findings)
        self.assertNotIn("test_or", findings)
        self.assertNotIn("test_off", findings)

    def test_a_web_symbol_in_code_is_named_and_one_in_a_comment_or_string_is_not(self) -> None:
        cmake = LABELS + registration("test_code") + registration("test_quiet")
        findings = self.scan(
            cmake,
            {
                "test_code.cpp": "#if SAK_WEB_HOST_BUILT\nvoid f();\n#endif\n",
                "test_quiet.cpp": (
                    "// kWebHostBuilt is mentioned here only\n"
                    "/* SAK_WEB_HOST */\n"
                    'const char* text = "SAK_WEB_HOST_ENABLED";\n'
                ),
            },
        )
        self.assertEqual(len(findings), 1)
        self.assertIn("test_code has a web-host half", findings[0])
        self.assertIn("uses SAK_WEB_HOST_BUILT", findings[0])

    def test_a_target_compiled_with_the_built_flag_is_named(self) -> None:
        cmake = (
            LABELS + registration("test_flag")
            + "target_compile_definitions(test_flag PRIVATE\n"
            + "    SAK_WEB_HOST_BUILT=$<BOOL:${SAK_WEB_HOST}>)\n"
        )
        findings = self.scan(cmake, {"test_flag.cpp": ""})
        self.assertEqual(len(findings), 1)
        self.assertIn("compiled with SAK_WEB_HOST_BUILT", findings[0])

    def test_including_a_module_that_branches_on_the_web_host_is_named(self) -> None:
        cmake = LABELS + registration("test_canvas") + registration("test_plain")
        findings = self.scan(
            cmake,
            {
                "test_canvas.cpp": '#include "sak/canvas.h"\n',
                "test_plain.cpp": '#include "sak/plain.h"\n',
            },
            {
                "canvas.cpp": "#ifdef SAK_WEB_HOST_ENABLED\nvoid web();\n#else\nvoid text();\n#endif\n",
                "plain.cpp": "// SAK_WEB_HOST is not this module's business\nvoid plain();\n",
            },
        )
        self.assertEqual(len(findings), 1)
        self.assertIn("includes sak/canvas.h, which branches on the web host", findings[0])

    def test_a_name_in_a_cmake_comment_is_not_a_label(self) -> None:
        cmake = (
            LABELS
            + "# set(_sak_labels_web_host_unit test_loading)\n"
            + "if(SAK_WEB_HOST)\n" + registration("test_loading") + "endif()\n"
        )
        self.assertEqual(len(self.scan(cmake, {"test_loading.cpp": ""})), 1)

    def test_a_tree_it_cannot_read_is_refused_not_passed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "tests").mkdir()
            (root / "src").mkdir()
            (root / "tests" / "CMakeLists.txt").write_text("project(x)\n", encoding="utf-8")
            argv = sys.argv
            sys.argv = ["check_web_host_test_labels.py", "--root", str(root)]
            try:
                self.assertEqual(GATE.main(), 2)
            finally:
                sys.argv = argv

    def test_this_repository_has_no_web_host_half_that_runs_nowhere(self) -> None:
        findings, tree = GATE.scan(REPO)
        # The parse sees the tree (a reading that found nothing would pass vacuously): the ON-only
        # registrations and the page suites' label list are read.
        self.assertTrue(any(r.on_only for r in tree.registrations))
        self.assertIn("test_web_engine_loadable", tree.labeled)
        self.assertEqual(findings, [], "\n".join(findings))


if __name__ == "__main__":
    unittest.main()
