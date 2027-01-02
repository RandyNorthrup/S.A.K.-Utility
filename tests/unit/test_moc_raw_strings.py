# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""What scripts/check_moc_raw_strings.py catches, and that its reading of a file is moc's.

Run with --moc <path to moc.exe> (tests/CMakeLists.txt passes Qt6::moc). The cases that run the real
moc compare the classes it generates, by their meta tags (qt_meta_tag_<mangled name>_t), with the
classes the check predicts moc reads: over planted files and over every file in this repository that
moc reads and that has a raw string literal. A drift between the check and moc fails here.
"""

from __future__ import annotations

import argparse
import importlib.util
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "scripts" / "check_moc_raw_strings.py"
SPEC = importlib.util.spec_from_file_location("check_moc_raw_strings", SCRIPT)
GATE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = GATE
SPEC.loader.exec_module(GATE)

MOC: Path | None = None
MOC_TIMEOUT_SECONDS = 60
META_TAG = re.compile(r"struct qt_meta_tag_(\w+)_t")


def planted(body: str, *, namespace: bool = True) -> str:
    """A file moc reads: body, then a Q_OBJECT class, in sak (and the body in an anonymous
    namespace) unless namespace is False."""
    if not namespace:
        return f"#include <QObject>\n{body}\nclass T : public QObject {{\n    Q_OBJECT\n}};\n"
    return (
        "#include <QObject>\n#include <string>\nnamespace sak {\nnamespace {\n"
        f"{body}\n}}  // namespace\nclass T : public QObject {{\n    Q_OBJECT\n}};\n"
        "}  // namespace sak\n"
    )


# (rp)'s raw strings (tests/unit/test_ai_panel_web_mount.cpp at 1a5c7b37c), whole.
RP_BODY = (
    "std::string chunk(const std::string& text) {\n"
    "    return\n"
    '        R"({"id":"c1","object":"chat.completion.chunk","created":1764000000,"model":")" +\n'
    '        std::string("m") +\n'
    '        R"(","choices":[{"index":0,"delta":{"role":"assistant","content":")" + text +\n'
    '        R"("},"finish_reason":null}]})";\n'
    "}"
)
STRAY_PAREN_BODY = 'const char* a = R"({"m":")";\nconst char* b = R"("})";'
FINE_BODIES = {
    "braces only": 'const char* k = R"(QLabel { color: red; })";',
    "even quotes": 'const char* k = R"({"a":1,"b":[{"c":2}]})";',
    "multi-line": 'const char* k = R"(QLabel {\n  color: red;\n})";',
    "an odd pair moc reads in step": (
        'QString f(QString t) { return QString(R"({"m":")") + t + R"("}]})"; }'
    ),
    "a digit separator": "constexpr int k = 200'000;\nconst char* s = R\"({\"a\":1})\";",
    "a delimiter": 'const char* k = R"json({"a":"b"})json";',
}


def moc_tags(source: Path) -> set[str]:
    """The meta tags moc generates for source (read in place; its output goes to a scratch folder,
    never into the tree); empty when it generates nothing."""
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / (source.name + ".moc")
        result = subprocess.run(
            [str(MOC), "-I", str(REPO / "include"), "-I", str(REPO / "tests"), str(source), "-o",
             str(output)],
            capture_output=True,
            text=True,
            timeout=MOC_TIMEOUT_SECONDS,
            check=False,
        )
        if result.returncode != 0:
            raise AssertionError(f"moc failed on {source}: {result.stderr.strip()}")
        if not output.exists():
            return set()
        return set(META_TAG.findall(output.read_text(errors="replace")))


def predicted_tags(text: str) -> set[str]:
    """The meta tags the check predicts moc generates for this text."""
    tokens, _ = GATE.tokens_as(text, understands_raw=False)
    return {
        "ZN" + "".join(f"{len(part)}{part}" for part in found.namespace + (found.name,)) + "E"
        for found in GATE.moc_classes(tokens, text).values()
    }


class MocRawStringsTests(unittest.TestCase):
    def test_rps_raw_strings_put_the_class_outside_its_namespace(self) -> None:
        problems = GATE.check_text(planted(RP_BODY))
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("generates class sak::T as T", problems[0])
        self.assertTrue(problems[0].startswith("7: moc misreads this raw string literal"))
        self.assertIn("Move the raw string after the Q_OBJECT class or build it with QJsonObject",
                      problems[0])

    def test_one_odd_quote_hides_the_class_even_at_global_scope(self) -> None:
        problems = GATE.check_text(planted('const char* k = R"({"a":")";', namespace=False))
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("does not see class T", problems[0])

    def test_an_odd_pair_that_leaves_a_stray_paren_is_named(self) -> None:
        # moc reads the second literal's ( as code: an unmatched ( ends sak early (Moc::until).
        problems = GATE.check_text(planted(STRAY_PAREN_BODY))
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("generates class sak::T as T", problems[0])

    def test_braces_even_quotes_and_pairs_are_fine(self) -> None:
        for name, body in FINE_BODIES.items():
            with self.subTest(name):
                self.assertEqual(GATE.check_text(planted(body)), [])

    def test_a_class_before_the_raw_string_is_fine(self) -> None:
        text = (
            "#include <QObject>\nnamespace sak {\nclass T : public QObject {\n    Q_OBJECT\n};\n"
            'const char* k = R"({"a":")";\n}  // namespace sak\n'
        )
        self.assertEqual(GATE.check_text(text), [])

    def test_a_raw_string_in_a_comment_or_string_is_not_one(self) -> None:
        body = '// R"({"a":")"\nconst char* k = "R\\"(not raw)";'
        self.assertEqual(GATE.check_text(planted(body)), [])

    def test_moc_agrees_on_planted_files(self) -> None:
        bodies = {
            "rp": RP_BODY,
            **FINE_BODIES,
            "one odd quote": 'const char* k = R"({"a":")";',
            "a stray paren": STRAY_PAREN_BODY,
        }
        with tempfile.TemporaryDirectory() as directory:
            for index, (name, body) in enumerate(bodies.items()):
                for namespace in (True, False):
                    with self.subTest(name, namespace=namespace):
                        text = planted(body, namespace=namespace)
                        source = Path(directory) / f"planted_{index}_{int(namespace)}.cpp"
                        source.write_text(text, encoding="utf-8")
                        self.assertEqual(moc_tags(source), predicted_tags(text))

    def test_moc_agrees_on_every_file_moc_reads_with_a_raw_string(self) -> None:
        checked = 0
        for path, text in GATE.moc_inputs(REPO):
            checked += 1
            with self.subTest(path.relative_to(REPO).as_posix()):
                self.assertEqual(moc_tags(path), predicted_tags(text))
        self.assertGreater(checked, 0, "no file moc reads has a raw string: the reading sees nothing")

    def test_this_repository_passes(self) -> None:
        findings, read = GATE.scan(REPO)
        self.assertGreater(read, 0)
        self.assertEqual(findings, [], "\n".join(findings))

    def test_a_tree_it_cannot_read_is_refused_not_passed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            argv = sys.argv
            sys.argv = ["check_moc_raw_strings.py", "--root", directory]
            try:
                self.assertEqual(GATE.main(), 2)
            finally:
                sys.argv = argv


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--moc", type=Path, required=True, help="the moc the build uses")
    arguments, rest = parser.parse_known_args()
    if not arguments.moc.is_file():
        parser.error(f"--moc {arguments.moc} is not a file")
    MOC = arguments.moc
    unittest.main(argv=[sys.argv[0], *rest])
