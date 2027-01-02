#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
"""What a S.A.K. release ships from other projects: told to GitHub, and looked up for advisories.

  supply_chain.py list     print every component with its version
  supply_chain.py submit   send them to GitHub's dependency graph (needs contents: write)
  supply_chain.py check    look every one up at osv.dev and NVD, and fail when something is
                           found; with --issue keep one GitHub issue open while something is
                           found instead (needs issues: write)

components.json names them and says where this repository records each version, so a version is
never written twice. A lookup that fails ends the run with an error: no answer is not "nothing
found". A project neither source knows is printed as not covered, never as clean.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from collections.abc import Callable
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[2]
COMPONENTS = ".github/supply-chain/components.json"
ISSUE_TITLE = "A bundled component has a known vulnerability"
ISSUE_MARK = "<!-- supply-chain-check -->"
OSV = "https://api.osv.dev/v1"
NVD = "https://services.nvd.nist.gov/rest/json/cves/2.0"
VCPKG_BASELINE = "https://raw.githubusercontent.com/microsoft/vcpkg/{}/versions/baseline.json"
NVD_PAUSE_SECONDS = 7  # NVD answers five requests in 30 seconds without a key
ATTEMPTS = 4
OSV_BATCH = 500

Fetch = Callable[..., Any]


class SupplyChainError(Exception):
    """The list, a version or a lookup could not be read."""


@dataclasses.dataclass(frozen=True)
class Component:
    name: str
    version: str
    purl: str
    manifest: str
    osv: dict[str, Any] | None = None
    osv_project: dict[str, str] | None = None
    cpe: str = ""
    github_tags: str = ""
    not_affected: dict[str, str] = dataclasses.field(default_factory=dict)


@dataclasses.dataclass(frozen=True)
class Finding:
    component: Component
    advisory: str
    summary: str
    url: str


def fetch_json(url: str, body: Any = None, *, method: str | None = None, token: str = "") -> Any:
    """One JSON request, tried again on an outage. Anything else that fails raises."""
    headers = {"User-Agent": "supply-chain-check", "Accept": "application/json"}
    if token:
        headers["Authorization"] = f"Bearer {token}"
    data = None if body is None else json.dumps(body).encode()
    if data:
        headers["Content-Type"] = "application/json"
    failure = ""
    for attempt in range(ATTEMPTS):
        if attempt:
            time.sleep(10 * attempt)
        request = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(request, timeout=60) as reply:
                text = reply.read()
                return json.loads(text) if text else None
        except urllib.error.HTTPError as error:
            failure = f"HTTP {error.code}: {error.read(300).decode('utf-8', 'replace')}"
            if error.code not in (403, 429) and error.code < 500:
                break
        except (urllib.error.URLError, TimeoutError, json.JSONDecodeError) as error:
            failure = str(error)
    raise SupplyChainError(f"{url.split('?', maxsplit=1)[0]}: {failure}")


# ---------------------------------------------------------------- the list and its versions


def read_text(root: Path, name: str) -> str:
    try:
        return (root / name).read_text(encoding="utf-8-sig").replace("\r\n", "\n")
    except OSError as error:
        raise SupplyChainError(f"{name}: {error}") from error


def match_once(text: str, pattern: str, where: str) -> str:
    """The pattern's group. Two different matches are as wrong as none."""
    found = set(re.findall(pattern, text))
    if len(found) != 1:
        raise SupplyChainError(f"{where}: expected one version, found {sorted(found)}")
    return str(found.pop())


def program_version(data: bytes, where: str) -> str:
    """The leading dotted number of a Windows program's FileVersion string."""
    key = "FileVersion".encode("utf-16-le")
    match = re.search(key + rb"(?:\0\0)+((?:[0-9.]\0)+)", data)
    if not match:
        raise SupplyChainError(f"{where}: no FileVersion")
    return match[1].decode("utf-16-le").strip(".")


class Versions:
    """Reads a version from where components.json says this repository records it."""

    def __init__(self, root: Path, fetch: Fetch) -> None:
        self._root = root
        self._fetch = fetch
        self._ports: dict[str, Any] = {}

    def read(self, source: dict[str, str], where: str) -> tuple[str, str]:
        """(version, the file that records it)."""
        if "fixed" in source:
            return source["fixed"], source["file"]
        if "vcpkg" in source:
            return self._port(source["vcpkg"]), "vcpkg.json"
        if "program" in source:
            name = source["program"]
            try:
                data = (self._root / name).read_bytes()
            except OSError as error:
                raise SupplyChainError(f"{where}: {error}") from error
            return program_version(data, name), name
        text = read_text(self._root, source["file"])
        return match_once(text, source["pattern"], f"{where} in {source['file']}"), source["file"]

    def _port(self, name: str) -> str:
        manifest = json.loads(read_text(self._root, "vcpkg.json"))
        for override in manifest.get("overrides", []):
            if override["name"] == name:
                return str(override["version"])
        if not self._ports:
            url = VCPKG_BASELINE.format(manifest["builtin-baseline"])
            self._ports = self._fetch(url)["default"]
        if name not in self._ports:
            raise SupplyChainError(f"vcpkg's baseline has no port {name}")
        return str(self._ports[name]["baseline"])


def osv_project(spec: dict[str, Any] | None) -> dict[str, str] | None:
    """The project as osv.dev names it, whatever the version."""
    if spec is None:
        return None
    if "ecosystem" in spec:
        return {"ecosystem": spec["ecosystem"], "name": spec["package"]}
    return {"ecosystem": "GIT", "name": spec["repo"]}


def osv_query(spec: dict[str, Any] | None, version: str) -> dict[str, Any] | None:
    if spec is None:
        return None
    if spec.get("commit"):
        return {"commit": version}
    asked = spec.get("tag", "{version}").format(version=version)
    return {"package": osv_project(spec), "version": asked}


def nuget_components(root: Path, spec: dict[str, str]) -> list[Component]:
    """Every package the converter's build pins: they are compiled into its one program."""
    pins = re.findall(r'^\s+"([\w.\-]+)/([\w.\-]+)"\s*=\s*"', read_text(root, spec["file"]), re.M)
    if not pins:
        raise SupplyChainError(f"{spec['file']}: no NuGet pins")
    return [
        Component(
            name=f"{name} (NuGet)",
            version=version,
            purl=f"pkg:nuget/{name}@{version}",
            manifest=spec["file"],
            osv={"package": {"ecosystem": "NuGet", "name": name}, "version": version},
        )
        for name, version in pins
    ]


def npm_components(root: Path, spec: dict[str, str]) -> list[Component]:
    """The packages inside the chat UI bundle. The list must be the one of the pinned bundle."""
    listed = json.loads(read_text(root, spec["file"]))
    pinned = match_once(
        read_text(root, spec["bundle_script"]),
        r"PinnedNoticesSha256 = '([0-9A-Fa-f]{64})'",
        spec["bundle_script"],
    )
    if listed["notices_sha256"].lower() != pinned.lower():
        raise SupplyChainError(f"{spec['file']} is not the package list of the pinned chat bundle")
    return [
        Component(
            name=f"{name} (npm)",
            version=version,
            purl=f"pkg:npm/{name.replace('@', '%40')}@{version}",
            manifest=spec["file"],
            osv={"package": {"ecosystem": "npm", "name": name}, "version": version},
        )
        for name, version in listed["packages"].items()
    ]


def load_components(root: Path, fetch: Fetch = fetch_json) -> list[Component]:
    listed = json.loads(read_text(root, COMPONENTS))
    versions = Versions(root, fetch)
    components = []
    for entry in listed["components"]:
        version, manifest = versions.read(entry["version"], entry["name"])
        components.append(
            Component(
                name=entry["name"],
                version=version,
                purl=f"{entry['purl']}@{urllib.parse.quote(version, safe='.-')}",
                manifest=manifest,
                osv=osv_query(entry.get("osv"), version),
                osv_project=osv_project(entry.get("osv")),
                cpe=entry.get("cpe", ""),
                github_tags=entry.get("github_tags", ""),
                not_affected=entry.get("not_affected", {}),
            )
        )
    components += nuget_components(root, listed["nuget_pins"])
    components += npm_components(root, listed["npm_packages"])
    return components


# ---------------------------------------------------------------- GitHub's dependency graph


def snapshot(components: list[Component], environment: dict[str, str]) -> dict[str, Any]:
    """The dependency submission of one run: a manifest for each file that records versions."""
    server, repository = environment["GITHUB_SERVER_URL"], environment["GITHUB_REPOSITORY"]
    manifests: dict[str, Any] = {}
    for component in components:
        manifest = manifests.setdefault(
            component.manifest,
            {
                "name": component.manifest,
                "file": {"source_location": component.manifest},
                "resolved": {},
            },
        )
        manifest["resolved"][component.purl] = {
            "package_url": component.purl,
            "relationship": "direct",
            "scope": "runtime",
        }
    return {
        "version": 0,
        "sha": environment["GITHUB_SHA"],
        "ref": environment["GITHUB_REF"],
        "job": {
            "id": environment["GITHUB_RUN_ID"],
            "correlator": "shipped-components",
            "html_url": f"{server}/{repository}/actions/runs/{environment['GITHUB_RUN_ID']}",
        },
        "detector": {
            "name": "sak-supply-chain",
            "version": "1",
            "url": f"{server}/{repository}/blob/main/.github/supply-chain/supply_chain.py",
        },
        "scanned": datetime.datetime.now(datetime.UTC).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "manifests": manifests,
    }


def submit(components: list[Component], environment: dict[str, str], fetch: Fetch) -> None:
    url = (
        f"{environment['GITHUB_API_URL']}/repos/{environment['GITHUB_REPOSITORY']}"
        "/dependency-graph/snapshots"
    )
    body = snapshot(components, environment)
    reply = fetch(url, body, token=environment["GITHUB_TOKEN"])
    if reply.get("result") not in ("SUCCESS", "ACCEPTED"):
        raise SupplyChainError(f"GitHub did not take the snapshot: {reply}")
    print(f"Sent {len(components)} components in {len(body['manifests'])} manifests: {reply}")


# ---------------------------------------------------------------- advisories


def version_key(version: str) -> tuple[int, ...]:
    return tuple(int(part) for part in re.findall(r"\d+", version))


def ids_of(advisory: dict[str, Any]) -> set[str]:
    return {advisory["id"], *advisory.get("aliases", []), *advisory.get("upstream", [])}


def osv_findings(components: list[Component], fetch: Fetch) -> list[Finding]:
    asked = [component for component in components if component.osv]
    hits: list[tuple[Component, str]] = []
    for start in range(0, len(asked), OSV_BATCH):
        part = asked[start : start + OSV_BATCH]
        answers = fetch(f"{OSV}/querybatch", {"queries": [component.osv for component in part]})
        results = answers.get("results", [])
        if len(results) != len(part):
            raise SupplyChainError(f"osv.dev answered {len(results)} of {len(part)} questions")
        for component, result in zip(part, results, strict=True):
            if result.get("next_page_token"):
                raise SupplyChainError(f"osv.dev has more advisories for {component.name}")
            hits += [(component, hit["id"]) for hit in result.get("vulns", [])]
    findings = []
    for component, advisory_id in hits:
        advisory = fetch(f"{OSV}/vulns/{advisory_id}")
        if advisory.get("withdrawn") or ids_of(advisory) & component.not_affected.keys():
            continue
        text = advisory.get("summary") or advisory.get("details", "")
        url = f"https://osv.dev/vulnerability/{advisory_id}"
        findings.append(Finding(component, advisory_id, text, url))
    return findings


def cpe_match_covers(match: dict[str, Any], cpe: str, version: str) -> bool:
    """Whether one NVD match line names this product at this version."""
    fields = match["criteria"].split(":")
    if not match.get("vulnerable") or ":".join(fields[3:5]) != cpe:
        return False
    if fields[5] not in ("*", "-"):
        return version_key(fields[5]) == version_key(version)
    have = version_key(version)
    limits: list[tuple[str, Callable[[tuple[int, ...]], bool]]] = [
        ("versionStartIncluding", lambda limit: have >= limit),
        ("versionStartExcluding", lambda limit: have > limit),
        ("versionEndIncluding", lambda limit: have <= limit),
        ("versionEndExcluding", lambda limit: have < limit),
    ]
    return all(test(version_key(match[name])) for name, test in limits if name in match)


def nvd_findings(
    component: Component, fetch: Fetch, pause: Callable[[float], None]
) -> tuple[list[Finding], bool]:
    """What NVD lists for the component's version, and whether NVD lists its product at all."""
    entries = nvd_entries(component.cpe, fetch, pause)
    findings = []
    for cve in entries:
        lines = [
            match
            for configuration in cve.get("configurations", [])
            for node in configuration.get("nodes", [])
            for match in node.get("cpeMatch", [])
        ]
        if cve.get("vulnStatus") == "Rejected" or cve["id"] in component.not_affected:
            continue
        if not any(cpe_match_covers(line, component.cpe, component.version) for line in lines):
            continue
        text = next((d["value"] for d in cve["descriptions"] if d["lang"] == "en"), "")
        url = f"https://nvd.nist.gov/vuln/detail/{cve['id']}"
        findings.append(Finding(component, cve["id"], text, url))
    return findings, bool(entries)


def nvd_entries(cpe: str, fetch: Fetch, pause: Callable[[float], None]) -> list[dict[str, Any]]:
    """Every CVE NVD lists for a product, all pages."""
    entries: list[dict[str, Any]] = []
    while True:
        query = {"virtualMatchString": f"cpe:2.3:a:{cpe}", "startIndex": str(len(entries))}
        answer = fetch(f"{NVD}?{urllib.parse.urlencode(query)}")
        pause(NVD_PAUSE_SECONDS)
        page = [item["cve"] for item in answer["vulnerabilities"]]
        entries += page
        if not page or len(entries) >= answer["totalResults"]:
            return entries


def newer_patch_releases(
    components: list[Component], fetch: Fetch, environment: dict[str, str]
) -> list[Finding]:
    """A newer patch release of the same line, for a project that fixes its bundled parts there
    (Qt WebEngine's Chromium) without an advisory of its own for each."""
    findings = []
    for component in components:
        if not component.github_tags:
            continue
        line = ".".join(component.version.split(".")[:2])
        url = f"https://api.github.com/repos/{component.github_tags}/git/matching-refs/tags/v{line}."
        refs = fetch(url, token=environment.get("GITHUB_TOKEN", ""))
        names = [ref["ref"].rsplit("/v", 1)[1] for ref in refs]
        released = [name for name in names if re.fullmatch(r"[\d.]+", name)]
        if component.version not in released:
            raise SupplyChainError(f"{component.github_tags} has no tag v{component.version}")
        newest = max(released, key=version_key)
        if newest != component.version:
            text = f"{newest} is out; its security fixes are not in {component.version}."
            link = f"https://github.com/{component.github_tags}/releases/tag/v{newest}"
            findings.append(Finding(component, f"{component.name} {newest}", text, link))
    return findings


def osv_knows(component: Component, fetch: Fetch) -> bool:
    """Whether osv.dev holds any advisory of the project, whatever the version."""
    if component.osv_project is None:
        return False
    return bool(fetch(f"{OSV}/query", {"package": component.osv_project}))


def look_up(
    components: list[Component],
    environment: dict[str, str],
    fetch: Fetch,
    pause: Callable[[float], None],
) -> tuple[list[Finding], list[Component]]:
    """Every finding, and the components whose project no source holds a single advisory for:
    silence about those says nothing."""
    findings = osv_findings(components, fetch)
    seen = {(finding.component.name, finding.advisory) for finding in findings}
    silent = []
    for component in components:
        if component.osv_project is None and not component.cpe:
            continue  # a package of an ecosystem osv.dev covers as a whole (NuGet, npm)
        known = osv_knows(component, fetch)
        if component.cpe:
            found, listed = nvd_findings(component, fetch, pause)
            known = known or listed
            findings += [f for f in found if (component.name, f.advisory) not in seen]
        if not known:
            silent.append(component)
    return findings + newer_patch_releases(components, fetch, environment), silent


def report(findings: list[Finding], silent: list[Component], by_hand: dict[str, str]) -> str:
    lines = []
    if findings:
        lines += ["| Component | Advisory | What it says |", "|---|---|---|"]
        for finding in findings:
            text = re.sub(r"[\s|]+", " ", finding.summary).strip()
            text = text if len(text) <= 300 else text[:297] + "..."
            component = finding.component
            lines.append(
                f"| {component.name} {component.version} (`{component.manifest}`) "
                f"| [{finding.advisory}]({finding.url}) | {text} |"
            )
        lines += [
            "",
            "For each line: take the version with the fix, or, when the fault cannot be reached in "
            f"S.A.K., say why under `not_affected` in `{COMPONENTS}`.",
        ]
    else:
        lines.append("No known vulnerability in what a release ships.")
    if silent or by_hand:
        lines += ["", "Not looked up, or no source holds an advisory of the project. By hand:", ""]
        lines += [f"- {component.name} {component.version}" for component in silent]
        lines += [f"- {name}: {why}" for name, why in by_hand.items()]
    return "\n".join(lines)


def keep_issue(text: str, found: bool, environment: dict[str, str], fetch: Fetch) -> str:
    """One open issue while something is found: opened, brought up to date, or closed."""
    token = environment["GITHUB_TOKEN"]
    issues = f"{environment['GITHUB_API_URL']}/repos/{environment['GITHUB_REPOSITORY']}/issues"
    query = "?state=open&creator=github-actions%5Bbot%5D&per_page=100"
    opened = [i for i in fetch(issues + query, token=token) if ISSUE_MARK in (i["body"] or "")]
    body = f"{ISSUE_MARK}\n{text}"
    if not found:
        for issue in opened:
            url = f"{issues}/{issue['number']}"
            fetch(f"{url}/comments", {"body": "The check finds nothing any more."}, token=token)
            fetch(url, {"state": "closed"}, method="PATCH", token=token)
        return f"closed {len(opened)}"
    if not opened:
        issue = fetch(issues, {"title": ISSUE_TITLE, "body": body}, token=token)
        return f"opened #{issue['number']}"
    number = opened[0]["number"]
    if opened[0]["body"] == body:
        return f"#{number} already says so"
    fetch(f"{issues}/{number}", {"body": body}, method="PATCH", token=token)
    return f"updated #{number}"


def check(
    components: list[Component],
    by_hand: dict[str, str],
    environment: dict[str, str],
    *,
    issue: bool,
    fetch: Fetch = fetch_json,
    pause: Callable[[float], None] = time.sleep,
) -> int:
    findings, silent = look_up(components, environment, fetch, pause)
    text = report(findings, silent, by_hand)
    print(text)
    if "GITHUB_STEP_SUMMARY" in environment:
        with open(environment["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write(text + "\n")
    if issue:  # the open issue is the record; the run fails only when a lookup does
        print("Issue:", keep_issue(text, bool(findings), environment, fetch))
        return 0
    return 1 if findings else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=(__doc__ or "").split("\n", maxsplit=1)[0])
    parser.add_argument("command", choices=("list", "submit", "check"))
    parser.add_argument("--issue", action="store_true", help="keep a GitHub issue (check only)")
    arguments = parser.parse_args()
    environment = dict(os.environ)
    try:
        components = load_components(ROOT)
        if arguments.command == "submit":
            submit(components, environment, fetch_json)
        elif arguments.command == "check":
            by_hand = json.loads(read_text(ROOT, COMPONENTS))["by_hand"]
            return check(components, by_hand, environment, issue=arguments.issue)
        else:
            for component in components:
                print(f"{component.name} {component.version}  {component.purl}  "
                      f"[{component.manifest}]")
    except SupplyChainError as error:
        print(f"::error::{error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
