# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""scripts/generate_chromium_notices.py: what it lists, what it leaves out, and what it refuses.

A fixture tree shaped like Qt's qtwebengine source package (only the files the procedure extracts):
shipped and unshipped components, a README.chromium with two components, a root-relative license
path, a special case, a license named but absent, and a text shared by two components.
"""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "scripts" / "generate_chromium_notices.py"
SPEC = importlib.util.spec_from_file_location("generate_chromium_notices", SCRIPT)
TOOL = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = TOOL
SPEC.loader.exec_module(TOOL)

TOP = f"qtwebengine-everywhere-src-{TOOL.QT_WEBENGINE_VERSION}"
MAJOR, MINOR, BUILD, PATCH = TOOL.CHROMIUM_VERSION.split(".")
APACHE = "Apache License\nVersion 2.0   \n\nshared text\n"


def write(root: Path, relative: str, text: str) -> None:
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("utf-8"))


class ChromiumNoticesTests(unittest.TestCase):
    def setUp(self) -> None:
        self.work = tempfile.TemporaryDirectory()
        self.top = Path(self.work.name) / TOP
        chromium = self.top / TOOL.CHROMIUM_DIR
        write(chromium, "LICENSE", "Copyright The Chromium Authors\n")
        write(chromium, "chrome/VERSION", f"MAJOR={MAJOR}\nMINOR={MINOR}\nBUILD={BUILD}\nPATCH={PATCH}\n")
        write(chromium, "third_party/alpha/README.chromium",
              "Name: Alpha\nURL: https://alpha.example\nVersion: 1.2\nLicense: Apache-2.0\n"
              "License File: LICENSE\nShipped: yes\n\nDescription:\nLicense: not a field here\n")
        write(chromium, "third_party/alpha/LICENSE", APACHE)
        write(chromium, "third_party/beta/README.chromium",
              "Name: Beta\nURL: https://beta.example\nLicense: MIT\nLicense File: COPYING\nShipped: no\n")
        write(chromium, "third_party/beta/COPYING", "beta is not shipped\n")
        write(chromium, "third_party/gamma/README.chromium",
              "Name: Gamma\nLicense: Apache-2.0\nLicense File: //third_party/alpha/LICENSE\nShipped: yes\n"
              "-------------------- DEPENDENCY DIVIDER --------------------\n"
              "Name: Gamma Two\nLicense: Zlib\nLicense File: zlib.txt\nShipped: yes\n")
        write(chromium, "third_party/gamma/zlib.txt", "zlib licence \u00e9\r\n")
        write(chromium, "third_party/delta/README.chromium",
              "Name: Delta\nLicense: BSD\nLicense File: src/LICENSE, Not Included\nShipped: yes\n")
        write(chromium, "v8/LICENSE", "V8 licence\n")
        self.chromium = chromium

    def tearDown(self) -> None:
        self.work.cleanup()

    def notices(self) -> str:
        return TOOL.notices(self.top)

    def test_inputs_lists_every_named_licence_file_and_the_special_cases(self) -> None:
        listed = TOOL.inputs(self.top)
        prefix = f"{TOP}/{TOOL.CHROMIUM_DIR}/"
        for relative in ("LICENSE", "chrome/VERSION", "third_party/alpha/LICENSE", "third_party/gamma/zlib.txt",
                         "third_party/delta/src/LICENSE", "v8/LICENSE",
                         "third_party/blink/LICENSE_FOR_ABOUT_CREDITS"):
            self.assertIn(prefix + relative, listed)
        self.assertNotIn(prefix + "third_party/beta/COPYING", listed)
        self.assertEqual(listed, sorted(set(listed)))

    def test_the_inputs_command_writes_tar_a_utf8_list(self) -> None:
        listing = Path(self.work.name) / "inputs.txt"
        self.assertEqual(TOOL.main(["inputs", str(self.top), str(listing)]), 0)
        raw = listing.read_bytes()
        self.assertFalse(raw.startswith((b"\xef\xbb\xbf", b"\xff\xfe")))
        self.assertEqual(raw.decode("utf-8").splitlines(), TOOL.inputs(self.top))

    def test_shipped_components_are_listed_and_unshipped_ones_are_not(self) -> None:
        text = self.notices()
        for title in ("Chromium\r\n", "Alpha 1.2\r\n", "Gamma\r\n", "Gamma Two\r\n", "Delta\r\n",
                      "V8 JavaScript Engine\r\n"):
            self.assertIn("\r\n" + title, text)
        self.assertNotIn("Beta", text)
        self.assertNotIn("beta is not shipped", text)

    def test_a_special_case_absent_from_the_tree_is_not_listed(self) -> None:
        self.assertNotIn("WebKit", self.notices())

    def test_a_shared_text_is_printed_once_and_named_by_both(self) -> None:
        text = self.notices()
        self.assertEqual(text.count("shared text"), 1)
        self.assertIn("used by: Alpha, Gamma\r\n", text)

    def test_a_licence_named_but_absent_is_stated(self) -> None:
        text = self.notices()
        self.assertIn("  License file named but not in Qt's source package: third_party/delta/src/LICENSE\r\n", text)
        self.assertIn("  License file named but not in Qt's source package: Not Included\r\n", text)
        self.assertIn("  License: BSD; text none in Qt's source package\r\n", text)

    def test_the_header_names_the_release_and_the_pinned_archive(self) -> None:
        text = self.notices()
        self.assertTrue(text.startswith(
            f"Qt WebEngine {TOOL.QT_WEBENGINE_VERSION} (Chromium {TOOL.CHROMIUM_VERSION}): third-party notices\r\n"))
        self.assertIn(TOOL.ARCHIVE_SHA256, text)
        self.assertIn(TOOL.ARCHIVE_URL, text)

    def test_output_is_crlf_without_trailing_space_and_repeatable(self) -> None:
        text = self.notices()
        self.assertNotIn("\n", text.replace("\r\n", ""))
        self.assertTrue(all(line == line.rstrip() for line in text.split("\r\n")))
        self.assertTrue(text.endswith("\r\n") and not text.endswith("\r\n\r\n"))
        self.assertIn("zlib licence \u00e9", text)
        self.assertEqual(text, self.notices())

    def test_another_chromium_version_is_refused(self) -> None:
        write(self.chromium, "chrome/VERSION", "MAJOR=1\nMINOR=0\nBUILD=0\nPATCH=0\n")
        with self.assertRaisesRegex(TOOL.NoticesError, "not the pinned"):
            self.notices()

    def test_another_source_tree_is_refused(self) -> None:
        other = Path(self.work.name) / "qtwebengine-everywhere-src-0.0.1"
        self.top.rename(other)
        with self.assertRaisesRegex(TOOL.NoticesError, "is not Qt's qtwebengine"):
            TOOL.notices(other)

    def test_a_licence_path_leaving_the_tree_is_refused(self) -> None:
        write(self.chromium, "third_party/alpha/README.chromium",
              "Name: Alpha\nLicense File: ../../../../../outside\nShipped: yes\n")
        with self.assertRaisesRegex(TOOL.NoticesError, "leaves Chromium's tree"):
            TOOL.inputs(self.top)


if __name__ == "__main__":
    unittest.main()
