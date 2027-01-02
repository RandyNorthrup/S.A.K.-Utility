# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
"""What scripts/license_headers.py refuses, and what its --fix writes, over planted repositories."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "scripts" / "license_headers.py"
SPEC = importlib.util.spec_from_file_location("license_headers", SCRIPT)
HEADERS = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = HEADERS
SPEC.loader.exec_module(HEADERS)

COPYRIGHT = "Copyright (c) 2019 Randy Northrup. All rights reserved."
LICENSE = "SPDX-License-Identifier: AGPL-3.0-or-later"
GOOD = f"// {COPYRIGHT}\n// {LICENSE}\n\nint x;\n"


def remove_tree(path: Path) -> None:
    def writable(function, name, _):
        os.chmod(name, stat.S_IWRITE)
        function(name)
    shutil.rmtree(path, onerror=writable)


class LicenseHeadersTest(unittest.TestCase):
    def setUp(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="sak-license-headers-")).resolve()
        self.addCleanup(remove_tree, self.root)
        self.git("init", "-q")

    def git(self, *arguments: str, root: Path | None = None) -> None:
        stamp = "2019-03-04T05:06:07+00:00"
        environment = dict(os.environ, GIT_AUTHOR_DATE=stamp, GIT_COMMITTER_DATE=stamp)
        subprocess.run(["git", "-C", str(root or self.root), "-c", "user.name=t", "-c", "user.email=t@example.test",
                        "-c", "core.autocrlf=false", "-c", "commit.gpgsign=false", "-c", "core.hooksPath=none",
                        *arguments],
                       check=True, capture_output=True, env=environment, timeout=60)

    def plant(self, files: dict[str, str]) -> None:
        """Writes the files byte for byte and commits them in 2019."""
        for name, text in files.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode("utf-8"))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "files")

    def run_script(self, *arguments: str, root: Path | None = None) -> tuple[int, str]:
        said = io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
            code = HEADERS.main(["--root", str(root or self.root), *arguments])
        return code, said.getvalue()

    def read(self, name: str) -> str:
        return (self.root / name).read_bytes().decode("utf-8")

    def test_a_full_header_passes(self) -> None:
        self.plant({"a.cpp": GOOD, "b.py": f"#!/usr/bin/env python3\n# {COPYRIGHT}\n# {LICENSE}\n"})
        code, said = self.run_script()
        self.assertEqual(code, 0, said)
        self.assertIn("2 source file(s) read, 0 without", said)

    def test_each_missing_line_is_named_and_refused(self) -> None:
        self.plant({"good.cpp": GOOD, "none.cpp": "int x;\n", "no_license.h": f"// {COPYRIGHT}\nint x;\n",
                    "no_copyright.h": f"// {LICENSE}\nint x;\n"})
        code, said = self.run_script()
        self.assertEqual(code, 1, said)
        self.assertIn("none.cpp: no copyright and license line", said)
        self.assertIn("no_license.h: no license line", said)
        self.assertIn("no_copyright.h: no copyright line", said)
        self.assertNotIn("good.cpp", said)
        self.assertEqual(self.read("none.cpp"), "int x;\n", "a check must not write")

    def test_words_that_are_not_a_header_do_not_count(self) -> None:
        late = "int x;\n" * HEADERS.HEAD_LINES + f"// {COPYRIGHT}\n// {LICENSE}\n"
        self.plant({"copyright_string.cpp": f'// {LICENSE}\nconst char* a = "// {COPYRIGHT}";\n',
                    "license_string.cpp": f'// {COPYRIGHT}\nconst char* a = "// {LICENSE}";\n',
                    "late.cpp": late, "no_year.cpp": f"// Copyright Randy Northrup\n// {LICENSE}\n",
                    "no_name.cpp": f"// Copyright (c) 2019\n// {LICENSE}\n",
                    "no_id.cpp": f"// {COPYRIGHT}\n// SPDX-License-Identifier:\n"})
        code, said = self.run_script()
        self.assertEqual(code, 1, said)
        for name in ("copyright_string.cpp", "license_string.cpp", "late.cpp", "no_year.cpp", "no_name.cpp",
                     "no_id.cpp"):
            self.assertIn(f"{name}: no ", said)

    def test_someone_elses_header_passes_and_is_not_changed(self) -> None:
        theirs = "/*\n * Copyright (c) 1999 Example, Inc.\n * SPDX-License-Identifier: (MIT OR X11)\n */\nint x;\n"
        self.plant({"theirs.c": theirs})
        self.assertEqual(self.run_script()[0], 0)
        self.assertEqual(self.run_script("--fix")[0], 0)
        self.assertEqual(self.read("theirs.c"), theirs)

    def test_fix_writes_each_language_its_comment_and_then_passes(self) -> None:
        slashes = f"// {COPYRIGHT}\n// {LICENSE}\n"
        hashes = f"# {COPYRIGHT}\n# {LICENSE}\n"
        before = {"a.cpp": "#pragma once\n", "b.ps1": "<#\n.SYNOPSIS\n    x\n#>\n",
                  "c.py": "#!/usr/bin/env python3\n'''x'''\n",
                  "CMakeLists.txt": "project(x)\n", "d.css": "a {}\n", "e.html": "<!doctype html>\n<html></html>\n",
                  "f.mjs": "\nlet x;\n", "version.h.in": "#pragma once\n", ".github/workflows/g.yml": "on: push\n",
                  "empty.h": ""}
        after = {"a.cpp": slashes + "\n#pragma once\n", "b.ps1": hashes + "\n<#\n.SYNOPSIS\n    x\n#>\n",
                 "c.py": "#!/usr/bin/env python3\n" + hashes + "\n'''x'''\n",
                 "CMakeLists.txt": hashes + "\nproject(x)\n",
                 "d.css": f"/* {COPYRIGHT} */\n/* {LICENSE} */\n\na {{}}\n",
                 "e.html": f"<!doctype html>\n<!-- {COPYRIGHT} -->\n<!-- {LICENSE} -->\n\n<html></html>\n",
                 "f.mjs": slashes + "\nlet x;\n", "version.h.in": slashes + "\n#pragma once\n",
                 ".github/workflows/g.yml": hashes + "\non: push\n", "empty.h": slashes}
        self.plant(before)
        self.assertEqual(self.run_script()[0], 1)
        code, said = self.run_script("--fix")
        self.assertEqual(code, 0, said)
        self.assertEqual({name: self.read(name) for name in after}, after)
        self.assertEqual(self.run_script()[0], 0)
        self.run_script("--fix")
        self.assertEqual({name: self.read(name) for name in after}, after, "a second --fix changed a file")

    def test_fix_adds_only_the_line_that_is_missing(self) -> None:
        self.plant({"mit.h": "// SPDX-License-Identifier: MIT\n//\n// What it is.\n",
                    "old.h": "// Copyright (c) 2001 Someone\nint x;\n"})
        self.assertEqual(self.run_script("--fix")[0], 0)
        self.assertEqual(self.read("mit.h"), f"// {COPYRIGHT}\n// SPDX-License-Identifier: MIT\n//\n// What it is.\n")
        self.assertEqual(self.read("old.h"), f"// Copyright (c) 2001 Someone\n// {LICENSE}\nint x;\n")

    def test_fix_keeps_windows_line_endings(self) -> None:
        self.plant({"a.ps1": "param()\r\n$x = 1\r\n"})
        self.assertEqual(self.run_script("--fix")[0], 0)
        self.assertEqual(self.read("a.ps1"), f"# {COPYRIGHT}\r\n# {LICENSE}\r\n\r\nparam()\r\n$x = 1\r\n")

    def test_files_that_are_not_ours_or_not_source_are_left_alone(self) -> None:
        plain = {"third_party/x/a.c": "int x;\n", "tools/y/b.ps1": "1\n", "tests/fixtures/web_host/app.js": "1;\n",
                 "README.md": "# x\n", "data.json": "{}\n"}
        self.plant({"good.cpp": GOOD, **plain})
        self.assertEqual(self.run_script()[0], 0)
        self.assertEqual(self.run_script("--fix")[0], 0)
        self.assertEqual(self.run_script(*plain)[0], 0, "a named file of someone else's was refused")
        self.assertEqual({name: self.read(name) for name in plain}, plain)

    def test_only_the_named_files_are_read(self) -> None:
        self.plant({"good.cpp": GOOD, "none.cpp": "int x;\n"})
        self.assertEqual(self.run_script("good.cpp")[0], 0)
        self.assertEqual(self.run_script("none.cpp")[0], 1)

    def test_a_check_that_could_not_be_done_is_not_a_pass(self) -> None:
        self.assertEqual(self.run_script()[0], 2, "a repository without a source file passed")
        self.plant({"good.cpp": GOOD, "broken.cpp": GOOD})
        self.assertEqual(self.run_script("absent.cpp")[0], 2)
        self.assertEqual(self.run_script(str(SCRIPT))[0], 2, "a file outside the repository passed")
        (self.root / "broken.cpp").write_bytes(GOOD.encode("utf-8") + b"\xff")
        code, said = self.run_script()
        self.assertEqual(code, 2, said)
        self.assertIn("broken.cpp", said)

    def test_fix_refuses_a_shallow_clone(self) -> None:
        self.plant({"none.cpp": "int x;\n"})
        self.plant({"second.cpp": GOOD})
        shallow = Path(tempfile.mkdtemp(prefix="sak-license-headers-shallow-")).resolve()
        self.addCleanup(remove_tree, shallow)
        self.git("clone", "-q", "--depth", "1", self.root.as_uri(), str(shallow / "c"))
        code, said = self.run_script("--fix", root=shallow / "c")
        self.assertEqual(code, 2, said)
        self.assertIn("shallow", said)
        self.assertNotIn("Copyright", (shallow / "c" / "none.cpp").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
