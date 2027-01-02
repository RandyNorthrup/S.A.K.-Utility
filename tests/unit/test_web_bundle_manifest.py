# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""scripts/web_bundle_manifest.py: what it writes, what --check refuses, and that it agrees with the host.

The host side (include/sak/web_host_manifest.h) is proven by test_web_host_manifest over the fixture
bundles; here those same fixtures must pass --check, so the generator and the host build one policy.
"""

from __future__ import annotations

import base64
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "scripts" / "web_bundle_manifest.py"
SPEC = importlib.util.spec_from_file_location("web_bundle_manifest", SCRIPT)
TOOL = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = TOOL
SPEC.loader.exec_module(TOOL)

PREFIX = "/web/probe/"
ENTRY = (b'<!DOCTYPE html>\n<html lang="en">\n<head>\n<meta charset="utf-8">\n'
         b'<meta http-equiv="Content-Security-Policy" content="default-src \'none\'">\n'
         b'<link rel="stylesheet" href="styles/site.css">\n</head>\n<body>\n'
         b'<script src="vendor.js"></script>\n'
         b'<script src="main.js" integrity="sha256-stale"></script>\n</body>\n</html>\n')


def digest_source(data: bytes) -> str:
    return "sha256-" + base64.b64encode(hashlib.sha256(data).digest()).decode("ascii")


def quiet_main(*arguments: str) -> int:
    with contextlib.redirect_stdout(io.StringIO()):
        return TOOL.main(list(arguments))


class WebBundleManifestTests(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.bundle = self.make_bundle("probe")

    def make_bundle(self, name: str) -> Path:
        bundle = self.root / name
        (bundle / "styles").mkdir(parents=True)
        (bundle / "index.html").write_bytes(ENTRY)
        (bundle / "vendor.js").write_bytes(b"// vendor\r\n")
        (bundle / "main.js").write_bytes(b"// main\n")
        (bundle / "styles" / "site.css").write_bytes(b"body { margin: 0; }\n")
        (bundle / ".hidden.js").write_bytes(b"// never part of the bundle\n")
        return bundle

    def generate(self, bundle: Path | None = None) -> list[str]:
        return TOOL.run(bundle or self.bundle, "index.html", PREFIX, check=False)

    def check(self, bundle: Path | None = None) -> list[str]:
        return TOOL.run(bundle or self.bundle, "index.html", PREFIX, check=True)

    def test_writes_the_format_and_the_entry(self) -> None:
        self.assertEqual(self.generate(), [])
        manifest = json.loads((self.bundle / "manifest.json").read_bytes())
        self.assertEqual(list(manifest), ["format", "files", "scripts", "csp"])
        self.assertEqual(manifest["format"], 1)
        self.assertEqual([row["path"] for row in manifest["files"]],
                         ["index.html", "main.js", "styles/site.css", "vendor.js"])
        self.assertEqual(manifest["scripts"], ["vendor.js", "main.js"])
        entry = (self.bundle / "index.html").read_bytes()
        for row in manifest["files"]:
            data = entry if row["path"] == "index.html" else (self.bundle / row["path"]).read_bytes()
            self.assertEqual(row["bytes"], len(data))
            self.assertEqual(row["sha256"], hashlib.sha256(data).hexdigest())
        vendor = digest_source(b"// vendor\r\n")
        main = digest_source(b"// main\n")
        self.assertEqual(manifest["csp"], TOOL.TRUSTED_CSP.format(scripts="'%s' '%s'" % (vendor, main)))
        text = entry.decode()
        self.assertIn('content="%s"' % manifest["csp"], text)
        self.assertIn('<script src="vendor.js" integrity="%s"></script>' % vendor, text)
        self.assertIn('<script src="main.js" integrity="%s"></script>' % main, text)
        self.assertEqual(self.check(), [])
        before = (self.bundle / "manifest.json").read_bytes(), entry
        self.assertEqual(self.generate(), [])
        self.assertEqual(((self.bundle / "manifest.json").read_bytes(), (self.bundle / "index.html").read_bytes()),
                         before)

    def test_policy_is_the_hosts(self) -> None:
        # The coordinator's reference example for one script (manifest format 1, 2026-11-22).
        script_src = "'sha256-FpaMvgcfUcMCiVICSk9w0E5WL6Siad5med8gXNVRk/s='"
        self.assertEqual(TOOL.TRUSTED_CSP.format(scripts=script_src),
                         "default-src 'none'; script-src 'sha256-FpaMvgcfUcMCiVICSk9w0E5WL6Siad5med8gXNVRk/s='; "
                         "style-src qrc:; img-src qrc: data:; font-src qrc:; connect-src 'none'; frame-src 'none'; "
                         "worker-src 'none'; media-src 'none'; manifest-src 'none'; object-src 'none'; "
                         "base-uri 'none'; form-action 'none'; require-trusted-types-for 'script'; "
                         "trusted-types sak-highlight")

    def test_fixture_bundles_the_host_accepts_pass(self) -> None:
        # test_web_host_manifest proves the host accepts these; the generator must agree byte for byte.
        fixtures = REPO / "tests" / "fixtures" / "web_host"
        for name in ("test", "other"):
            self.assertEqual(TOOL.run(fixtures / name, "index.html", "/web/%s/" % name, check=True), [], name)

    def test_drill_changed_script_without_manifest_update(self) -> None:
        self.assertEqual(self.generate(), [])
        (self.bundle / "main.js").write_bytes(b"// main, changed\n")
        problems = self.check()
        self.assertTrue(any("manifest.json" in problem for problem in problems), problems)
        self.assertTrue(any("index.html" in problem for problem in problems), problems)

    def test_drill_stale_csp_meta(self) -> None:
        self.assertEqual(self.generate(), [])
        entry = self.bundle / "index.html"
        text = entry.read_bytes().decode()
        entry.write_bytes(re.sub(r"script-src [^;]*;", "script-src 'self';", text, count=1).encode())
        problems = self.check()
        self.assertTrue(any("index.html" in problem and "CSP meta" in problem for problem in problems), problems)

    def test_drill_missing_integrity_attribute(self) -> None:
        self.assertEqual(self.generate(), [])
        entry = self.bundle / "index.html"
        text = entry.read_bytes().decode()
        entry.write_bytes(re.sub(r' integrity="[^"]*"', "", text, count=1).encode())
        problems = self.check()
        self.assertTrue(any("index.html" in problem for problem in problems), problems)

    def test_refuses_what_no_page_may_be(self) -> None:
        cases = {
            "inline script": ("index.html", ENTRY.replace(b'<script src="vendor.js">', b"<script>")),
            "single-quoted src": ("index.html", ENTRY.replace(b'src="vendor.js"', b"src='vendor.js'")),
            "no CSP meta": ("index.html", ENTRY.replace(b'http-equiv="Content-Security-Policy"', b'name="x"')),
            "outside script": ("index.html", ENTRY.replace(b'src="vendor.js"', b'src="../vendor.js"')),
            "a file type no page loads": ("README.md", b"# notes\n"),
        }
        for reason, (path, data) in cases.items():
            bundle = self.make_bundle("case-" + reason.replace(" ", "-"))
            (bundle / path).write_bytes(data)
            problems = self.check(bundle)
            self.assertEqual(len(problems), 1, reason)
            self.assertNotIn("manifest.json (not what", problems[0], reason)
        self.assertNotEqual(TOOL.run(self.bundle, "index.html", "/web/Probe/", check=True), [])

    def test_file_types_are_the_hosts(self) -> None:
        source = (REPO / "src" / "gui" / "web_host" / "web_host_bundle_policy.cpp").read_text(encoding="utf-8")
        block = re.search(r"kBundleFileTypes = std::to_array<const char\*>\(\{(.*?)\}\);", source, re.DOTALL)
        self.assertIsNotNone(block)
        self.assertEqual(tuple(re.findall(r'"([a-z0-9]+)"', block.group(1))), TOOL.BUNDLE_FILE_TYPES)

    def test_a_converting_checkout_is_refused(self) -> None:
        def git(*arguments: str) -> None:
            subprocess.run(["git", "-C", str(self.root), "-c", "core.autocrlf=false", *arguments],
                           check=True, capture_output=True)

        git("init")
        problems = self.check()
        self.assertEqual(len(problems), 1)
        self.assertIn("-text", problems[0])
        (self.root / ".gitattributes").write_bytes(b"probe/** -text\n")
        self.assertEqual(self.generate(), [])
        self.assertEqual(self.check(), [])

    def test_check_all(self) -> None:
        web = self.root / "web"
        good = self.make_bundle("web/good")
        self.assertEqual(TOOL.run(good, "index.html", "/web/good/", check=False), [])
        self.assertEqual(quiet_main("--check-all", str(web)), 0)
        self.make_bundle("web/stale")
        self.assertEqual(quiet_main("--check-all", str(web)), 1)
        self.assertEqual(quiet_main("--check-all", str(self.root / "absent")), 0)


if __name__ == "__main__":
    unittest.main()
