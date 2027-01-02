# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Contracts of scripts/ratchet_history.py: which committed baseline a ratchet compares with."""

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = PROJECT_ROOT / "scripts" / "ratchet_history.py"
SPEC = importlib.util.spec_from_file_location("sak_ratchet_history", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"Could not load {MODULE_PATH}")
HISTORY = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = HISTORY
SPEC.loader.exec_module(HISTORY)


class HistoryTests(unittest.TestCase):
    """scripts/ratchet_history.py against a real git repository."""

    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.git("init", "-q")
        self.git("config", "user.email", "test@example.invalid")
        self.git("config", "user.name", "test")
        self.git("config", "core.autocrlf", "false")
        self.path = self.root / "baseline.txt"

    def git(self, *args: str) -> str:
        result = subprocess.run(["git", *args], cwd=self.root, capture_output=True, text=True,
                                check=True)
        return result.stdout.strip()

    def commit(self, name: str, text: str) -> str:
        (self.root / name).write_text(text, encoding="ascii")
        self.git("add", name)
        self.git("commit", "-q", "-m", f"{name} {text.strip()}")
        return self.git("rev-parse", "HEAD")

    def test_previous_version_is_the_one_before_the_last_change(self) -> None:
        history = HISTORY
        first = self.commit("baseline.txt", "one\n")
        self.assertIsNone(history.previous_text(self.path, self.root),
                          "a baseline with no earlier version has nothing to weaken")
        self.commit("baseline.txt", "two\n")
        self.commit("other.txt", "unrelated\n")
        self.assertEqual(history.previous_text(self.path, self.root), "one\n")
        self.assertEqual(history.previous_text(self.path, self.root, first), "one\n")

    def test_uncommitted_edit_is_judged_against_the_committed_baseline(self) -> None:
        history = HISTORY
        self.commit("baseline.txt", "one\n")
        self.commit("baseline.txt", "two\n")
        self.path.write_text("three\n", encoding="ascii")
        self.assertEqual(history.previous_text(self.path, self.root), "two\n")
        self.path.write_text("two\n", encoding="ascii")
        self.assertEqual(history.previous_text(self.path, self.root), "one\n")

    def test_outside_a_checkout_is_an_error(self) -> None:
        history = HISTORY
        with tempfile.TemporaryDirectory() as other:
            loose = Path(other) / "baseline.txt"
            loose.write_text("one\n", encoding="ascii")
            with self.assertRaises(history.HistoryError):
                history.previous_text(loose, Path(other))

    def test_base_without_the_file_has_nothing_to_weaken_and_bad_ref_refuses(self) -> None:
        history = HISTORY
        base = self.commit("other.txt", "start\n")
        self.commit("baseline.txt", "one\n")
        self.assertIsNone(history.previous_text(self.path, self.root, base))
        with self.assertRaises(history.HistoryError):
            history.previous_text(self.path, self.root, "0" * 40)


if __name__ == "__main__":
    unittest.main()
