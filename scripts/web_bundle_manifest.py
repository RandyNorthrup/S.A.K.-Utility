# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Writes a TRUSTED web bundle's manifest.json, its entry page's CSP meta element and the integrity
attributes of its scripts. The one generator of that contract (docs/WEB_HOST_PLAN.md, W-D10; the
host's side is include/sak/web_host_manifest.h). Nothing of it is edited by hand.

A bundle is a folder compiled into the program under a qrc prefix (/web/<name>/). Its entry page
loads its scripts with <script src="..."> elements (no inline script: the CSP refuses one). The
generator, in this order:
  1. hashes each script the entry loads, in load order;
  2. rewrites the entry's <meta http-equiv="Content-Security-Policy" content="..."> to the TRUSTED
     policy those hashes make (the host's web_host::trustedCsp, byte for byte), and sets each
     script element's integrity="sha256-..." to its script's hash;
  3. hashes every file of the bundle but manifest.json (the entry as rewritten), sorted by path,
     and writes manifest.json: format 1, files [{path, bytes, sha256}], scripts, csp.
Files are read and hashed as bytes, never as text. A bundle inside a git work tree must be
checked out byte for byte ("-text" in .gitattributes), or a checkout that converts line endings
would ship other bytes than its manifest pins; the generator refuses one that is not.

Files and folders whose name starts with a dot are not part of a bundle (no page can request
one). Every other file must be one a page may request (web_host_bundle_policy.cpp: a plain name,
at most 8 levels and 256 characters, one of kBundleFileTypes); the generator refuses anything else.

Usage:
  web_bundle_manifest.py BUNDLE --prefix /web/<name>/ [--entry index.html]           write
  web_bundle_manifest.py BUNDLE --prefix /web/<name>/ [--entry index.html] --check   compare
  web_bundle_manifest.py --check-all ROOT     compare every bundle ROOT/<name>/ (entry index.html,
                                              prefix /web/<name>/); no folder, no bundle: passes
--check writes nothing and exits 1 naming each file that differs from what the generator writes.
"""

from __future__ import annotations

import argparse
import base64
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys

MANIFEST_NAME = "manifest.json"
MANIFEST_FORMAT = 1
DEFAULT_ENTRY = "index.html"
MAX_PATH_CHARS = 256
MAX_PATH_SEGMENTS = 8
MAX_FILES = 2048
MAX_SCRIPTS = 16
# The file types a S.A.K. page may load: web_host_bundle_policy.cpp's kBundleFileTypes
# (test_web_bundle_manifest compares the two lists).
BUNDLE_FILE_TYPES = ("html", "js", "mjs", "css", "json", "svg", "png", "jpg", "jpeg", "gif", "webp",
                     "woff", "woff2", "ttf", "wasm")
SEGMENT = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9._-]*$")
PREFIX = re.compile(r"^/web/[a-z][a-z0-9-]*/$")
# web_host::trustedCsp: only the scripts' hashes are variable.
TRUSTED_CSP = ("default-src 'none'; script-src {scripts}; style-src qrc:; img-src qrc: data:; font-src qrc:; "
               "connect-src 'none'; frame-src 'none'; worker-src 'none'; media-src 'none'; manifest-src 'none'; "
               "object-src 'none'; base-uri 'none'; form-action 'none'; require-trusted-types-for 'script'; "
               "trusted-types sak-highlight")
CSP_META = re.compile(r'(<meta\s+http-equiv="Content-Security-Policy"\s+content=")([^"]*)(")', re.IGNORECASE)
SCRIPT_TAG = re.compile(r"<script\b[^>]*>", re.IGNORECASE)
SRC = re.compile(r'\ssrc="([^"]*)"', re.IGNORECASE)
OTHER_SRC = re.compile(r"\ssrc\s*=\s*(?!\")", re.IGNORECASE)
INTEGRITY = re.compile(r'\sintegrity="[^"]*"', re.IGNORECASE)


class BundleError(Exception):
    """A bundle the generator cannot describe; the message says why."""


@dataclass
class Generated:
    entry_bytes: bytes
    manifest_bytes: bytes


def hash_source(data: bytes) -> str:
    return "sha256-" + base64.b64encode(hashlib.sha256(data).digest()).decode("ascii")


def trusted_csp(scripts: list[bytes]) -> str:
    return TRUSTED_CSP.format(scripts=" ".join("'%s'" % hash_source(data) for data in scripts))


def check_path(path: str) -> None:
    segments = path.split("/")
    extension = PurePosixPath(path).suffix.lower().lstrip(".")
    if (len(path) + 1 > MAX_PATH_CHARS or len(segments) > MAX_PATH_SEGMENTS
            or not all(SEGMENT.match(segment) for segment in segments) or extension not in BUNDLE_FILE_TYPES):
        raise BundleError("%s is not a file a S.A.K. page may load (a plain name of a page's file type, "
                          "at most %d levels and %d characters)" % (path, MAX_PATH_SEGMENTS, MAX_PATH_CHARS))


def bundle_files(bundle: Path) -> list[str]:
    """Every file of the bundle but manifest.json, by path, sorted; dot-named ones are not part of it."""
    paths = []
    for file in bundle.rglob("*"):
        relative = file.relative_to(bundle).as_posix()
        if file.is_dir() or relative == MANIFEST_NAME or any(part.startswith(".") for part in relative.split("/")):
            continue
        check_path(relative)
        paths.append(relative)
    if not paths or len(paths) > MAX_FILES:
        raise BundleError("a bundle has 1 to %d files; %s has %d" % (MAX_FILES, bundle, len(paths)))
    return sorted(paths)


def entry_scripts(entry_text: str, entry: str) -> list[str]:
    """The bundle paths of the scripts the entry loads, in order."""
    scripts = []
    base = PurePosixPath(entry).parent
    for tag in SCRIPT_TAG.finditer(entry_text):
        found = SRC.search(tag.group(0))
        if found is None:
            reason = "a src not in double quotes" if OTHER_SRC.search(tag.group(0)) else "an inline script"
            raise BundleError("%s has %s (%s); its scripts load from files" % (entry, reason, tag.group(0)))
        source = found.group(1)
        resolved = PurePosixPath(base, source).as_posix()
        if ":" in source or source.startswith("/") or ".." in source.split("/") or resolved in scripts:
            raise BundleError("%s loads '%s', which is not a script of its own bundle, or twice" % (entry, source))
        scripts.append(resolved)
    if not scripts or len(scripts) > MAX_SCRIPTS:
        raise BundleError("%s loads 1 to %d scripts, not %d" % (entry, MAX_SCRIPTS, len(scripts)))
    return scripts


def rewritten_entry(entry_text: str, entry: str, digests: dict[str, bytes]) -> str:
    """The entry with its CSP meta's policy and each script element's integrity made from @p digests."""
    scripts = entry_scripts(entry_text, entry)
    if len(CSP_META.findall(entry_text)) != 1:
        raise BundleError('%s has no <meta http-equiv="Content-Security-Policy" content="..."> element, '
                          "or more than one" % entry)
    text = CSP_META.sub(lambda m: m.group(1) + trusted_csp([digests[s] for s in scripts]) + m.group(3),
                        entry_text)
    base = PurePosixPath(entry).parent
    def with_integrity(tag: re.Match[str]) -> str:
        element = tag.group(0)
        path = PurePosixPath(base, SRC.search(element).group(1)).as_posix()
        attribute = ' integrity="%s"' % hash_source(digests[path])
        if INTEGRITY.search(element):
            return INTEGRITY.sub(lambda _: attribute, element, count=1)
        source = SRC.search(element)
        return element[:source.end()] + attribute + element[source.end():]
    return SCRIPT_TAG.sub(with_integrity, text)


def require_byte_checkout(bundle: Path, paths: list[str]) -> None:
    """Inside a git work tree, every file must be checked out as its bytes (-text)."""
    probe = subprocess.run(["git", "-C", str(bundle), "rev-parse", "--show-toplevel"],
                           capture_output=True, text=True)
    if probe.returncode != 0:
        return  # not in a work tree: no checkout can convert it
    root = Path(probe.stdout.strip())
    relative = [(bundle / path).resolve().relative_to(root.resolve()).as_posix() for path in paths]
    result = subprocess.run(["git", "-C", str(root), "check-attr", "text", "--stdin"], input="\n".join(relative) + "\n",
                            capture_output=True, text=True, check=True)
    converted = [line.split(": ")[0] for line in result.stdout.splitlines() if not line.endswith(": text: unset")]
    if converted:
        raise BundleError("not checked out byte for byte (mark the bundle '-text' in .gitattributes): "
                          + ", ".join(converted))


def generate(bundle: Path, entry: str, prefix: str) -> Generated:
    """What the generator writes for @p bundle: the entry's bytes and manifest.json's bytes."""
    if not PREFIX.match(prefix):
        raise BundleError("the prefix %s is not /web/<name>/" % prefix)
    if not bundle.is_dir():
        raise BundleError("%s is not a folder" % bundle)
    paths = bundle_files(bundle)
    if entry not in paths or not entry.endswith(".html"):
        raise BundleError("the entry %s is not an html file of %s" % (entry, bundle))
    require_byte_checkout(bundle, paths)
    entry_text = (bundle / entry).read_bytes().decode("utf-8")
    scripts = entry_scripts(entry_text, entry)
    missing = [script for script in scripts if script not in paths or script == entry]
    if missing:
        raise BundleError("%s loads %s, which the bundle does not hold" % (entry, ", ".join(missing)))
    digests = {script: (bundle / script).read_bytes() for script in scripts}
    entry_bytes = rewritten_entry(entry_text, entry, digests).encode("utf-8")
    rows = []
    for path in paths:
        data = entry_bytes if path == entry else (bundle / path).read_bytes()
        rows.append({"path": path, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()})
    document = {"format": MANIFEST_FORMAT, "files": rows, "scripts": scripts,
                "csp": trusted_csp([digests[s] for s in scripts])}
    return Generated(entry_bytes, (json.dumps(document, indent=2) + "\n").encode("ascii"))


def differences(bundle: Path, entry: str, generated: Generated) -> list[str]:
    differing = []
    if (bundle / entry).read_bytes() != generated.entry_bytes:
        differing.append("%s (its CSP meta or a script's integrity is not what its scripts make)" % (bundle / entry))
    manifest = bundle / MANIFEST_NAME
    if not manifest.is_file() or manifest.read_bytes() != generated.manifest_bytes:
        differing.append("%s (not what the bundle's files make)" % manifest)
    return differing


def run(bundle: Path, entry: str, prefix: str, check: bool) -> list[str]:
    """Writes the bundle (or, with @p check, compares it); the problems found."""
    try:
        generated = generate(bundle, entry, prefix)
    except BundleError as error:
        return ["%s: %s" % (bundle, error)]
    if check:
        return differences(bundle, entry, generated)
    (bundle / entry).write_bytes(generated.entry_bytes)
    (bundle / MANIFEST_NAME).write_bytes(generated.manifest_bytes)
    return []


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("bundle", nargs="?", type=Path)
    parser.add_argument("--prefix")
    parser.add_argument("--entry", default=DEFAULT_ENTRY)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--check-all", type=Path, metavar="ROOT")
    arguments = parser.parse_args(argv)
    if arguments.check_all is None and (arguments.bundle is None or not arguments.prefix):
        parser.error("give BUNDLE with --prefix, or --check-all ROOT")
    if arguments.check_all is not None:
        root = arguments.check_all
        bundles = sorted(path for path in root.iterdir() if path.is_dir()) if root.is_dir() else []
        problems = [problem for bundle in bundles
                    for problem in run(bundle, DEFAULT_ENTRY, "/web/%s/" % bundle.name, check=True)]
        checked = "%d bundle(s) under %s" % (len(bundles), root)
    else:
        problems = run(arguments.bundle, arguments.entry, arguments.prefix, arguments.check)
        checked = str(arguments.bundle)
    for problem in problems:
        print("WEB BUNDLE: %s" % problem)
    if problems:
        print("WEB BUNDLE MANIFESTS DIFFER: run scripts/web_bundle_manifest.py on each bundle named above")
        return 1
    print("web bundle manifests: %s %s" % (checked, "match their files" if arguments.check or arguments.check_all
                                          else "written"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
