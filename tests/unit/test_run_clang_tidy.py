# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Regression tests for scripts/run_clang_tidy.ps1's analysis database (what clang-tidy is given).

They were the run_clang_tidy cases of test_clang_tidy_naming_gate.py, kept when the naming gate was
retired (2026-11-17): the clang-tidy ratchet (scripts/clang_tidy_ratchet.py) holds naming with every
other check and runs through this script.
"""

import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


PROJECT_ROOT = Path(__file__).resolve().parents[2]
RUN_CLANG_TIDY = PROJECT_ROOT / "scripts" / "run_clang_tidy.ps1"


def powershells() -> list[str]:
    shells = []
    for name in ("pwsh", "powershell"):
        path = shutil.which(name)
        if path is None:
            raise RuntimeError(f"{name} is required for run_clang_tidy regression tests")
        shells.append(path)
    return shells


def run_script(shell: str, script: Path, *arguments: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [shell, "-NoProfile", "-NonInteractive", "-File", str(script), *arguments],
        capture_output=True,
        text=True,
        check=False,
    )


class RunClangTidyDatabaseTests(unittest.TestCase):
    def test_analysis_database_strips_only_proven_driver_flags(self) -> None:
        for shell in powershells():
            with self.subTest(shell=Path(shell).name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                core_dir = root / "src" / "core"
                gui_dir = root / "src" / "gui"
                include_dir = root / "include"
                core_dir.mkdir(parents=True)
                gui_dir.mkdir(parents=True)
                include_dir.mkdir()
                (core_dir / "core_sample.cpp").write_text("int core_sample = 0;\n", encoding="ascii")
                (gui_dir / "gui_sample.cpp").write_text("int gui_sample = 0;\n", encoding="ascii")
                (include_dir / "sample.h").write_text("#pragma once\n", encoding="ascii")
                (root / "build-tidy").mkdir()
                entries = [
                    {
                        "directory": str(root),
                        "command": (
                            "cl /GL /MP /Zc:preprocessor /external:anglebrackets "
                            "/permissive- /std:c++latest /c sample.cpp"
                        ),
                        "file": str(core_dir / "core_sample.cpp"),
                    },
                    {
                        "directory": str(root),
                        "arguments": [
                            "cl",
                            "/GL",
                            "/MP8",
                            "/Zc:preprocessor",
                            "/external:anglebrackets",
                            "/permissive-",
                            "/std:c++latest",
                            "/c",
                            "sample.h",
                        ],
                        "file": str(gui_dir / "gui_sample.cpp"),
                    },
                    {
                        "directory": str(root),
                        "command": "cl /GL /permissive- /std:c++latest /c sample.h",
                        "file": str(include_dir / "sample.h"),
                    },
                ]
                (root / "build-tidy" / "compile_commands.json").write_text(
                    json.dumps(entries), encoding="utf-8"
                )
                result = run_script(
                    shell,
                    RUN_CLANG_TIDY,
                    "-Root",
                    str(root),
                    "-PrepareOnly",
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                prepared = json.loads(
                    (root / "build-tidy-fp" / "compile_commands.json").read_text(encoding="utf-8")
                )
                rendered = json.dumps(prepared)
                for forbidden in ("/GL", "/MP", "/Zc:preprocessor", "/external:anglebrackets"):
                    self.assertNotIn(forbidden, rendered)
                self.assertIn("/permissive-", rendered)
                self.assertIn("/std:c++latest", rendered)

                core_result = run_script(
                    shell,
                    RUN_CLANG_TIDY,
                    "-Root",
                    str(root),
                    "-PrepareOnly",
                    "-FirstPartyDir",
                    "build-tidy-core",
                    "-IncludeFilter",
                    "/src/core/",
                )
                self.assertEqual(core_result.returncode, 0, core_result.stdout + core_result.stderr)
                core_entries = json.loads(
                    (root / "build-tidy-core" / "compile_commands.json").read_text(encoding="utf-8")
                )
                self.assertIsInstance(core_entries, list)
                self.assertEqual(len(core_entries), 1)
                self.assertIn("/src/core/", core_entries[0]["file"].replace("\\", "/"))

    def test_analysis_database_prunes_deleted_source_entries(self) -> None:
        for shell in powershells():
            with self.subTest(shell=Path(shell).name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                source_dir = root / "src" / "gui"
                source_dir.mkdir(parents=True)
                live = source_dir / "live.cpp"
                missing = source_dir / "removed.cpp"
                live.write_text("int live = 0;\n", encoding="ascii")
                (root / "build-tidy").mkdir()
                entries = [
                    {"directory": str(root), "command": "cl /c live.cpp", "file": str(live)},
                    {
                        "directory": str(root),
                        "command": "cl /c removed.cpp",
                        "file": str(missing),
                    },
                ]
                (root / "build-tidy" / "compile_commands.json").write_text(
                    json.dumps(entries), encoding="utf-8"
                )

                result = run_script(shell, RUN_CLANG_TIDY, "-Root", str(root), "-PrepareOnly")
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("stale missing-source entries pruned: 1", result.stdout)
                prepared = json.loads(
                    (root / "build-tidy-fp" / "compile_commands.json").read_text(encoding="utf-8")
                )
                self.assertIsInstance(prepared, list)
                self.assertEqual([entry["file"] for entry in prepared], [str(live)])

    def test_analysis_database_reads_paths_relative_to_the_checkout(self) -> None:
        # Every ctest test's TEMP is <build>\tt\<n>, and a checkout can sit in a folder named src.
        # Only the path inside the checkout says what is first-party: the 0b6286416 nightly's
        # run_clang_tidy cases threw "No first-party entries found" because the absolute path
        # had a build folder in it, and a src folder above the checkout let tests in.
        for shell in powershells():
            with self.subTest(shell=Path(shell).name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory) / "build" / "src" / "checkout"
                outside = Path(directory) / "build" / "src" / "elsewhere" / "src" / "outside.cpp"
                first_party = {
                    "src/core/kept.cpp": True,
                    "include/sak/kept.h": True,
                    "tests/unit/test_not_kept.cpp": False,
                    "scripts/not_kept.cpp": False,
                    "src/third_party/not_kept.cpp": False,
                    "build-tidy/generated/src/not_kept.cpp": False,
                }
                for relative in (*first_party, "src/gui/relative.cpp"):
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_text("int sample = 0;\n", encoding="ascii")
                outside.parent.mkdir(parents=True)
                outside.write_text("int outside = 0;\n", encoding="ascii")
                entries = [
                    {"directory": str(root), "command": "cl /c x.cpp", "file": str(root / relative)}
                    for relative in first_party
                ]
                entries.append(
                    {"directory": str(root), "command": "cl /c x.cpp", "file": str(outside)}
                )
                entries.append(
                    {"directory": str(root), "command": "cl /c x.cpp",
                     "file": "src\\gui\\relative.cpp"}
                )
                (root / "build-tidy" / "compile_commands.json").write_text(
                    json.dumps(entries), encoding="utf-8"
                )

                result = run_script(shell, RUN_CLANG_TIDY, "-Root", str(root), "-PrepareOnly")
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("first-party translation units: 3", result.stdout)
                prepared = json.loads(
                    (root / "build-tidy-fp" / "compile_commands.json").read_text(encoding="utf-8")
                )
                expected = [str(root / relative) for relative, kept in first_party.items() if kept]
                self.assertEqual(
                    [entry["file"] for entry in prepared], [*expected, "src\\gui\\relative.cpp"]
                )


if __name__ == "__main__":
    unittest.main()
