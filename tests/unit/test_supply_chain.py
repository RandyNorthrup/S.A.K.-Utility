# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline tests for .github/supply-chain/supply_chain.py: the component list, the snapshot sent to
GitHub's dependency graph, and the advisory check. No request leaves this PC: every answer of
osv.dev, NVD, vcpkg and GitHub is a fixture here."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / ".github" / "supply-chain" / "supply_chain.py"
SPEC = importlib.util.spec_from_file_location("supply_chain", SCRIPT)
assert SPEC and SPEC.loader
sc = importlib.util.module_from_spec(SPEC)
sys.modules["supply_chain"] = sc
SPEC.loader.exec_module(sc)

ENVIRONMENT = {
    "GITHUB_API_URL": "https://api.example",
    "GITHUB_SERVER_URL": "https://git.example",
    "GITHUB_REPOSITORY": "owner/repo",
    "GITHUB_SHA": "a" * 40,
    "GITHUB_REF": "refs/heads/main",
    "GITHUB_RUN_ID": "42",
    "GITHUB_TOKEN": "token",
}
VCPKG_PORTS = {"default": {n: {"baseline": "9.9"} for n in ("zlib", "bzip2", "liblzma")}}


class FakeWeb:
    """Answers by URL prefix, and records what was asked."""

    def __init__(self, **answers: Any) -> None:
        self.osv: dict[str, list[str]] = answers.get("osv", {})
        self.advisories: dict[str, Any] = answers.get("advisories", {})
        self.known: set[str] = answers.get("known", set())
        self.nvd: list[Any] = answers.get("nvd", [])
        self.tags: list[str] = answers.get("tags", ["v6.11.3"])
        self.issues: list[Any] = answers.get("issues", [])
        self.sent: list[tuple[str, str, Any]] = []

    def __call__(self, url: str, body: Any = None, *, method: str | None = None, token: str = ""):
        if url.startswith("https://raw.githubusercontent.com/microsoft/vcpkg/"):
            return VCPKG_PORTS
        if url.endswith("/querybatch"):
            return {"results": [self._hits(query) for query in body["queries"]]}
        if url.endswith("/v1/query"):
            return {"vulns": [{}]} if body["package"]["name"] in self.known else {}
        if "/v1/vulns/" in url:
            return self.advisories[url.rsplit("/", 1)[1]]
        if url.startswith(sc.NVD):
            return {"totalResults": len(self.nvd), "vulnerabilities": self.nvd}
        if "/git/matching-refs/" in url:
            return [{"ref": f"refs/tags/{tag}"} for tag in self.tags]
        assert token == "token", url
        if body is None:
            return self.issues
        self.sent.append((method or "POST", url, body))
        return {"number": 7, "result": "SUCCESS"}

    def _hits(self, query: dict[str, Any]) -> dict[str, Any]:
        key = query.get("commit") or f"{query['package']['name']}@{query['version']}"
        return {"vulns": [{"id": i} for i in self.osv[key]]} if key in self.osv else {}


def component(name: str = "zlib", version: str = "1.2.11", **more: Any) -> Any:
    repo = f"https://github.com/x/{name}"
    return sc.Component(
        name=name,
        version=version,
        purl=f"pkg:generic/{name}@{version}",
        manifest="vcpkg.json",
        osv=more.pop("osv", sc.osv_query({"repo": repo, "tag": "v{version}"}, version)),
        osv_project=more.pop("osv_project", {"ecosystem": "GIT", "name": repo}),
        **more,
    )


def run_check(components: list[Any], web: FakeWeb, by_hand: dict[str, str] | None = None):
    """(1 when something is found, what it prints). The run that keeps the issue ends with 0."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        kept, code = (
            sc.check(components, by_hand or {}, ENVIRONMENT, issue=issue, fetch=web, pause=print)
            for issue in (True, False)
        )
    assert kept == 0
    return code, out.getvalue()


OLD_ZLIB = {
    "osv": {"https://github.com/x/zlib@v1.2.11": ["CVE-2022-37434"]},
    "advisories": {"CVE-2022-37434": {"id": "CVE-2022-37434", "summary": "inflate | overflow"}},
    "known": {"https://github.com/x/zlib"},
}


class TheList(unittest.TestCase):
    """components.json against the files of this repository it reads."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.listed = json.loads((ROOT / sc.COMPONENTS).read_text(encoding="utf-8"))
        cls.components = sc.load_components(ROOT, FakeWeb())

    def test_every_version_is_found_where_it_is_recorded(self) -> None:
        by_name = {c.name: c for c in self.components}
        self.assertEqual(by_name["zlib"].version, "9.9")
        for name in ("iPerf3", "aria2", "wimlib", "7-Zip (in Chocolatey)", "e2fsprogs"):
            self.assertRegex(by_name[name].version, r"^\d+\.\d+")
        self.assertEqual(len({c.purl for c in self.components}), len(self.components))

    def test_every_nuget_pin_is_listed(self) -> None:
        script = (ROOT / "scripts/build_uup_media_converter.ps1").read_text(encoding="utf-8-sig")
        block = script.split("$NuGetPins = [ordered]@{", 1)[1].split("}", 1)[0]
        pins = [line for line in block.splitlines() if "=" in line]
        listed = [c for c in self.components if c.name.endswith("(NuGet)")]
        self.assertGreater(len(pins), 10)
        self.assertEqual(len(listed), len(pins))

    def test_every_section_of_the_license_file_is_answered_for(self) -> None:
        text = (ROOT / "THIRD_PARTY_LICENSES.md").read_text(encoding="utf-8-sig")
        named = {entry["section"] for entry in self.listed["components"]}
        named |= {self.listed["npm_packages"]["section"], *self.listed["by_hand"]}
        named |= set(self.listed["no_code"])
        self.assertEqual(set(re.findall(r"^## (.+?)\s*$", text, re.M)) - named, set())

    def test_every_exception_says_why(self) -> None:
        for entry in self.listed["components"]:
            for advisory, why in entry.get("not_affected", {}).items():
                self.assertRegex(advisory, r"^(CVE|GHSA|OSV)-")
                self.assertGreater(len(why), 40, advisory)


class ReadingVersions(unittest.TestCase):
    def test_a_pattern_that_finds_nothing_or_two_versions_is_an_error(self) -> None:
        self.assertEqual(sc.match_once("v=1 v=1", r"v=(\d)", "x"), "1")
        for text in ("", "v=1 v=2"):
            with self.assertRaises(sc.SupplyChainError):
                sc.match_once(text, r"v=(\d)", "x")

    def test_a_program_version_is_read_past_its_padding(self) -> None:
        resource = "FileVersion".encode("utf-16-le") + b"\0" * 6 + "26.06\0".encode("utf-16-le")
        self.assertEqual(sc.program_version(b"MZ" + resource, "x"), "26.06")
        with self.assertRaises(sc.SupplyChainError):
            sc.program_version(b"MZ", "x")

    def test_a_package_list_of_another_bundle_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "b.ps1").write_text(f"$PinnedNoticesSha256 = '{'A' * 64}'", encoding="utf-8")
            listed = {"notices_sha256": "B" * 64, "packages": {"@x/y": "1.0.0"}}
            (root / "p.json").write_text(json.dumps(listed), encoding="utf-8")
            spec = {"file": "p.json", "bundle_script": "b.ps1"}
            with self.assertRaises(sc.SupplyChainError):
                sc.npm_components(root, spec)
            listed["notices_sha256"] = "a" * 64
            (root / "p.json").write_text(json.dumps(listed), encoding="utf-8")
            self.assertEqual(sc.npm_components(root, spec)[0].purl, "pkg:npm/%40x/y@1.0.0")


class TheSnapshot(unittest.TestCase):
    def test_it_names_each_component_in_the_file_that_records_it(self) -> None:
        web = FakeWeb()
        with contextlib.redirect_stdout(io.StringIO()):
            sc.submit([component(), component("bzip2", "1.0.8")], ENVIRONMENT, web)
        method, url, body = web.sent[0]
        self.assertEqual(method, "POST")
        self.assertEqual(url, "https://api.example/repos/owner/repo/dependency-graph/snapshots")
        self.assertEqual((body["sha"], body["ref"]), ("a" * 40, "refs/heads/main"))
        manifest = body["manifests"]["vcpkg.json"]
        self.assertEqual(manifest["file"]["source_location"], "vcpkg.json")
        self.assertEqual(
            set(manifest["resolved"]), {"pkg:generic/zlib@1.2.11", "pkg:generic/bzip2@1.0.8"}
        )

    def test_a_refused_snapshot_is_an_error(self) -> None:
        with self.assertRaises(sc.SupplyChainError):
            sc.submit([component()], ENVIRONMENT, lambda *_, **__: {"result": "INVALID"})


class TheCheck(unittest.TestCase):
    def test_an_old_version_opens_an_issue(self) -> None:
        web = FakeWeb(**OLD_ZLIB)
        code, text = run_check([component()], web)
        self.assertEqual(code, 1)
        method, url, body = web.sent[0]
        self.assertEqual((method, url), ("POST", "https://api.example/repos/owner/repo/issues"))
        self.assertIn(sc.ISSUE_MARK, body["body"])
        self.assertIn("| zlib 1.2.11 (`vcpkg.json`) | [CVE-2022-37434]", body["body"])
        self.assertIn("inflate overflow", text)

    def test_an_issue_that_is_open_is_brought_up_to_date_not_repeated(self) -> None:
        issue = {"number": 7, "body": f"{sc.ISSUE_MARK}\nold"}
        web = FakeWeb(**OLD_ZLIB, issues=[{"number": 3, "body": None}, issue])
        run_check([component()], web)
        self.assertEqual([(m, u.rsplit("/", 1)[1]) for m, u, _ in web.sent], [("PATCH", "7")])
        again = FakeWeb(**OLD_ZLIB, issues=[{"number": 7, "body": web.sent[0][2]["body"]}])
        run_check([component()], again)
        self.assertEqual(again.sent, [])

    def test_nothing_found_closes_the_issue(self) -> None:
        issue = {"number": 7, "body": sc.ISSUE_MARK}
        web = FakeWeb(known={"https://github.com/x/zlib"}, issues=[issue])
        code, text = run_check([component(version="1.4")], web)
        self.assertEqual(code, 0)
        self.assertIn("No known vulnerability", text)
        self.assertEqual(web.sent[-1][2], {"state": "closed"})

    def test_an_advisory_ruled_out_or_withdrawn_is_left_out(self) -> None:
        ruled_out = component(not_affected={"CVE-2022-37434": "why"})
        self.assertEqual(run_check([ruled_out], FakeWeb(**OLD_ZLIB))[0], 0)
        web = FakeWeb(**OLD_ZLIB)
        web.advisories = {"CVE-2022-37434": {"id": "CVE-2022-37434", "withdrawn": "2023"}}
        self.assertEqual(run_check([component()], web)[0], 0)

    def test_a_project_no_source_knows_is_named_not_called_clean(self) -> None:
        _, text = run_check([component("lzfse", "1.0")], FakeWeb(), {"runtime": "by the build"})
        self.assertIn("- lzfse 1.0", text)
        self.assertIn("- runtime: by the build", text)

    def test_a_short_answer_is_an_error_not_a_pass(self) -> None:
        with self.assertRaises(sc.SupplyChainError):
            sc.osv_findings([component()], lambda *_, **__: {"results": []})

    def test_a_newer_patch_release_is_reported_and_a_missing_tag_is_an_error(self) -> None:
        qt = component("Qt", "6.11.3", github_tags="qt/qtbase")
        known = {"https://github.com/x/Qt"}
        self.assertEqual(run_check([qt], FakeWeb(known=known))[0], 0)
        beta = FakeWeb(known=known, tags=["v6.11.3", "v6.11.4-beta1"])
        self.assertEqual(run_check([qt], beta)[0], 0)
        self.assertEqual(run_check([qt], FakeWeb(known=known, tags=["v6.11.4", "v6.11.3"]))[0], 1)
        newer = FakeWeb(known=known, tags=["v6.11.3", "v6.11.10", "v6.11.9"])
        code, text = run_check([qt], newer)
        self.assertEqual(code, 1)
        self.assertIn("6.11.10 is out", text)
        with self.assertRaises(sc.SupplyChainError):
            run_check([qt], FakeWeb(known=known, tags=[]))


class Nvd(unittest.TestCase):
    @staticmethod
    def entry(criteria: str = "cpe:2.3:a:bzip:bzip2:*:*", **limits: str) -> dict[str, Any]:
        match = {"vulnerable": True, "criteria": criteria, **limits}
        return {
            "cve": {
                "id": "CVE-2019-12900",
                "descriptions": [{"lang": "en", "value": "out of bounds"}],
                "configurations": [{"nodes": [{"cpeMatch": [match]}]}],
            }
        }

    def found(self, version: str, entry: dict[str, Any]) -> bool:
        part = component("bzip2", version, osv=None, osv_project=None, cpe="bzip:bzip2")
        return run_check([part], FakeWeb(nvd=[entry]))[0] == 1

    def test_ranges(self) -> None:
        self.assertTrue(self.found("1.0.6", self.entry(versionEndIncluding="1.0.6")))
        self.assertFalse(self.found("1.0.8", self.entry(versionEndIncluding="1.0.6")))
        self.assertFalse(self.found("1.0.8", self.entry(versionEndExcluding="1.0.8")))
        self.assertTrue(self.found("1.0.10", self.entry(versionStartIncluding="1.0.9")))
        self.assertTrue(self.found("1.0.9", self.entry(versionStartIncluding="1.0.9")))
        self.assertFalse(self.found("1.0.9", self.entry(versionStartExcluding="1.0.9")))

    def test_one_version_every_version_and_another_product(self) -> None:
        self.assertTrue(self.found("1.0.8", self.entry("cpe:2.3:a:bzip:bzip2:1.0.8:*")))
        self.assertFalse(self.found("1.0.8", self.entry("cpe:2.3:a:bzip:bzip2:1.0.7:*")))
        self.assertTrue(self.found("1.0.8", self.entry()))
        self.assertFalse(self.found("1.0.8", self.entry("cpe:2.3:a:other:bzip2:*:*")))
        not_this_part = self.entry()
        not_this_part["cve"]["configurations"][0]["nodes"][0]["cpeMatch"][0]["vulnerable"] = False
        self.assertFalse(self.found("1.0.8", not_this_part))


if __name__ == "__main__":
    unittest.main()
