# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Chromium's third-party notices for the Qt WebEngine that S.A.K. ships.

Qt's binary packages carry none of Chromium's notices (THIRD_PARTY_LICENSES.md, "Qt WebEngine
(Chromium)"), so they are generated here from Qt's qtwebengine source package for the same release
and committed as third_party/qtwebengine/CHROMIUM_NOTICES.txt, which scripts/stage_portable_release.ps1
ships in every package that carries Qt WebEngine.

Provenance of the pinned source package (ARCHIVE_* below): Qt's own download site, checked against the
SHA-256 Qt publishes beside it (<url>.sha256) and the MD5 in that folder's md5sums.txt before anything
was read from it.

Procedure for a new Qt WebEngine release (on a test PC; nothing in the package is ever run, only its
README.chromium files and license texts are read):
  1. Download the archive from download.qt.io; refuse it unless its size and SHA-256 equal Qt's
     published values. Move ARCHIVE_* and the versions below to it.
  2. tar -xf <archive> -C <work> --include '*README.chromium'
         --include '<top>/src/3rdparty/chromium/chrome/VERSION'
  3. python -I scripts/generate_chromium_notices.py inputs <work>/<top> inputs.txt
     (UTF-8, one archive path a line: a shell redirect could write another encoding, which tar
     reads as no path at all)
  4. tar -xf <archive> -C <work> -T inputs.txt   (a path the archive lacks is listed by step 5)
  5. python -I scripts/generate_chromium_notices.py notices <work>/<top>
         third_party/qtwebengine/CHROMIUM_NOTICES.txt
  6. THIRD_PARTY_LICENSES.md names the same Qt WebEngine and Chromium versions.

What is listed: Chromium itself, every component a README.chromium under src/3rdparty/chromium
describes (a file may describe several, split by a DEPENDENCY DIVIDER line) unless it says
"Shipped: no", and the directories Chromium's own credits generator describes in code rather than in
a README.chromium (SPECIAL_CASES; it wins over a README.chromium in the same directory). That is
every shipped component Qt's source package carries, which is more than the binaries link: a
superset is never a missing notice. A component's license text is the file its "License File" field
names (comma-separated; "//x" is relative to Chromium's root, anything else to the README's folder;
"LICENSE" when the field is absent). Each distinct text is printed once and the components point at
it by number. A component whose named file Qt's package does not carry is still listed, with the
license its README declares.
"""

from __future__ import annotations

import hashlib
import posixpath
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

QT_WEBENGINE_VERSION = "6.11.3"
CHROMIUM_VERSION = "140.0.7339.264"
ARCHIVE_NAME = f"qtwebengine-everywhere-src-{QT_WEBENGINE_VERSION}.tar.xz"
ARCHIVE_URL = f"https://download.qt.io/official_releases/qt/6.11/{QT_WEBENGINE_VERSION}/submodules/{ARCHIVE_NAME}"
ARCHIVE_BYTES = 580447120
ARCHIVE_SHA256 = "4f4701b4976d90571e67557f2c12cbfee8c64ecc8295430236921cae2f9f43ca"
ARCHIVE_MD5 = "4854599a1f9c307faca5dcdcc6ff5834"

CHROMIUM_DIR = "src/3rdparty/chromium"
DIVIDER = re.compile(r"^-+ ?DEPENDENCY DIVIDER ?-+\s*$", re.MULTILINE)
FIELD = re.compile(r"^(Name|URL|Version|License|License File|Shipped):[ \t]*(.*?)\s*$")
NEWLINE = "\r\n"

# Directories Chromium's credits generator (tools/licenses/licenses.py) describes in code.
SPECIAL_CASES: dict[str, dict[str, str]] = {
    "native_client": {"Name": "native client", "URL": "https://code.google.com/p/nativeclient",
                      "License": "BSD", "License File": "//native_client/LICENSE"},
    "third_party/angle": {"Name": "Almost Native Graphics Layer Engine",
                          "URL": "https://chromium.googlesource.com/angle/angle/", "License": "BSD"},
    "third_party/cros_system_api": {"Name": "Chromium OS system API", "URL": "https://www.chromium.org/chromium-os",
                                    "License": "BSD", "License File": "//LICENSE.chromium_os"},
    "third_party/ipcz": {"Name": "ipcz", "URL": "https://chromium.googlesource.com/chromium/src/third_party/ipcz",
                         "License": "BSD", "License File": "//third_party/ipcz/LICENSE"},
    "third_party/lss": {"Name": "linux-syscall-support", "URL": "https://chromium.googlesource.com/linux-syscall-support/",
                        "License": "BSD", "License File": "//third_party/lss/LICENSE"},
    "third_party/openscreen/src/third_party/abseil": {
        "Name": "abseil", "URL": "https://github.com/abseil/abseil-cpp/", "License": "Apache 2.0",
        "License File": "//third_party/abseil-cpp/LICENSE"},
    "third_party/openscreen/src/third_party/boringssl": {
        "Name": "BoringSSL", "URL": "https://boringssl.googlesource.com/boringssl/", "License": "BSDish",
        "License File": "//third_party/boringssl/src/LICENSE"},
    "third_party/openscreen/src/third_party/jsoncpp": {
        "Name": "jsoncpp", "URL": "https://github.com/open-source-parsers/jsoncpp", "License": "MIT",
        "License File": "//third_party/jsoncpp/LICENSE"},
    "third_party/openscreen/src/third_party/mozilla": {
        "Name": "mozilla", "URL": "https://github.com/mozilla", "License": "MPL 1.1/GPL 2.0/LGPL 2.1",
        "License File": "LICENSE.txt"},
    "third_party/pdfium": {"Name": "PDFium", "URL": "https://pdfium.googlesource.com/pdfium/", "License": "BSD"},
    "third_party/ppapi": {"Name": "ppapi", "URL": "https://code.google.com/p/ppapi/"},
    "third_party/crashpad/crashpad/third_party/getopt": {
        "Name": "getopt", "URL": "https://sourceware.org/ml/newlib/2005/msg00758.html", "License": "Public domain",
        "License File": "//third_party/crashpad/crashpad/third_party/getopt/LICENSE"},
    "third_party/crashpad/crashpad/third_party/xnu": {
        "Name": "xnu", "URL": "https://opensource.apple.com/source/xnu/",
        "License": "Apple Public Source License 2.0", "License File": "APPLE_LICENSE"},
    "third_party/v8-i18n": {"Name": "Internationalization Library for v8", "URL": "https://code.google.com/p/v8-i18n/",
                            "License": "Apache 2.0"},
    "third_party/blink": {"Name": "WebKit", "URL": "https://webkit.org/", "License": "BSD and LGPL v2 and LGPL v2.1",
                          "License File": "//third_party/blink/LICENSE_FOR_ABOUT_CREDITS"},
    "v8": {"Name": "V8 JavaScript Engine", "URL": "https://v8.dev/", "License": "BSD"},
    "v8/strongtalk": {"Name": "Strongtalk", "URL": "https://www.strongtalk.org/", "License": "BSD",
                      "License File": "//v8/LICENSE.strongtalk"},
    "v8/fdlibm": {"Name": "fdlibm", "URL": "https://www.netlib.org/fdlibm/", "License": "Freely Distributable",
                  "License File": "//v8/LICENSE.fdlibm"},
    "third_party/swiftshader": {"Name": "SwiftShader", "URL": "https://swiftshader.googlesource.com/SwiftShader",
                                "License": "Apache 2.0 and compatible licenses",
                                "License File": "//third_party/swiftshader/LICENSE.txt"},
    "third_party/swiftshader/third_party/SPIRV-Tools": {
        "Name": "SPIRV-Tools", "URL": "https://github.com/KhronosGroup/SPIRV-Tools", "License": "Apache 2.0",
        "License File": "//third_party/swiftshader/third_party/SPIRV-Tools/LICENSE"},
    "third_party/swiftshader/third_party/SPIRV-Headers": {
        "Name": "SPIRV-Headers", "URL": "https://github.com/KhronosGroup/SPIRV-Headers", "License": "Apache 2.0",
        "License File": "//third_party/swiftshader/third_party/SPIRV-Headers/LICENSE"},
    "third_party/dawn/third_party/khronos": {
        "Name": "khronos_platform", "URL": "https://registry.khronos.org/EGL/", "License": "Apache 2.0",
        "License File": "//third_party/dawn/third_party/khronos/LICENSE"},
}
CHROMIUM_ITSELF = {"Name": "Chromium", "URL": "https://www.chromium.org/", "License": "BSD-3-Clause",
                   "License File": "//LICENSE"}


class NoticesError(Exception):
    """The source tree is not the pinned release, or a path leaves Chromium's tree."""


@dataclass
class Component:
    directory: str
    fields: dict[str, str]
    files: list[str] = field(default_factory=list)
    not_files: list[str] = field(default_factory=list)


def chromium_root(top: Path) -> Path:
    if top.name != f"qtwebengine-everywhere-src-{QT_WEBENGINE_VERSION}":
        raise NoticesError(f"{top} is not Qt's qtwebengine {QT_WEBENGINE_VERSION} source tree")
    return top / CHROMIUM_DIR


def read_chromium_version(root: Path) -> str:
    version_file = root / "chrome" / "VERSION"
    if not version_file.is_file():
        raise NoticesError(f"{version_file} is missing: extract chrome/VERSION with the README.chromium files")
    parts = dict(re.findall(r"^(MAJOR|MINOR|BUILD|PATCH)=(\d+)\s*$", version_file.read_text("ascii"), re.MULTILINE))
    version = ".".join(parts.get(key, "?") for key in ("MAJOR", "MINOR", "BUILD", "PATCH"))
    if version != CHROMIUM_VERSION:
        raise NoticesError(f"the source tree is Chromium {version}, not the pinned {CHROMIUM_VERSION}")
    return version


def parse_readme(text: str) -> list[dict[str, str]]:
    blocks = []
    for block in DIVIDER.split(text):
        fields: dict[str, str] = {}
        for line in block.splitlines():
            match = FIELD.match(line)
            if match and match.group(1) not in fields:
                fields[match.group(1)] = match.group(2)
        if fields.get("Name"):
            blocks.append(fields)
    return blocks


def resolve_licence_files(directory: str, value: str) -> tuple[list[str], list[str]]:
    """Chromium-relative paths for a License File value, and the parts that name no file."""
    paths, not_files = [], []
    for token in (part.strip() for part in value.split(",")):
        if not token:
            continue
        if " " in token or token.upper() in ("N/A", "NOT_SHIPPED"):
            not_files.append(token)
            continue
        joined = token.lstrip("/") if token.startswith("/") else posixpath.join(directory, token)
        normal = posixpath.normpath(joined)
        if normal.startswith("..") or posixpath.isabs(normal):
            raise NoticesError(f"{directory}: license file {token} leaves Chromium's tree")
        paths.append(normal)
    return paths, not_files


def collect(root: Path, special_cases_present_only: bool) -> list[Component]:
    """Every shipped component. A special case counts once its directory is in the extracted tree
    (its README.chromium or its license file); `inputs` lists them all so that step 4 extracts them."""
    found: dict[str, list[dict[str, str]]] = {}
    for readme in sorted(root.rglob("README.chromium")):
        directory = readme.parent.relative_to(root).as_posix()
        found[directory] = parse_readme(readme.read_text("utf-8", errors="replace"))
    for directory, fields in SPECIAL_CASES.items():
        if not special_cases_present_only or (root / directory).is_dir():
            found[directory] = [dict(fields)]
    components = [Component(".", dict(CHROMIUM_ITSELF))]
    for directory in sorted(found):
        for fields in found[directory]:
            if fields.get("Shipped", "yes").strip().lower() == "no":
                continue
            components.append(Component(directory, fields))
    for component in components:
        component.files, component.not_files = resolve_licence_files(
            component.directory, component.fields.get("License File", "LICENSE"))
    return components


def inputs(top: Path) -> list[str]:
    root = chromium_root(top)
    wanted = {"chrome/VERSION"}
    for component in collect(root, special_cases_present_only=False):
        wanted.update(component.files)
    return [f"{top.name}/{CHROMIUM_DIR}/{path}" for path in sorted(wanted)]


def normalise(raw: bytes) -> str:
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        text = raw.decode("latin-1")
    lines = [line.rstrip() for line in text.replace("\r\n", "\n").replace("\r", "\n").split("\n")]
    while lines and not lines[0]:
        lines.pop(0)
    while lines and not lines[-1]:
        lines.pop()
    return "\n".join(lines)


def component_lines(component: Component, refs: list[int], absent: list[str]) -> list[str]:
    fields = component.fields
    version = fields.get("Version", "")
    title = fields["Name"] + (f" {version}" if version and version.upper() not in ("N/A", "0") else "")
    path = CHROMIUM_DIR if component.directory == "." else f"{CHROMIUM_DIR}/{component.directory}"
    lines = [title, f"  Path: {path}"]
    if fields.get("URL"):
        lines.append(f"  URL: {fields['URL']}")
    licence = fields.get("License", "not stated in its README.chromium")
    texts = ", ".join(f"[{ref}]" for ref in refs) if refs else "none in Qt's source package"
    lines.append(f"  License: {licence}; text {texts}")
    for missing in absent + component.not_files:
        lines.append(f"  License file named but not in Qt's source package: {missing}")
    return lines


def notices(top: Path) -> str:
    root = chromium_root(top)
    chromium_version = read_chromium_version(root)
    texts: dict[str, int] = {}
    ordered: list[tuple[str, list[str]]] = []
    entries: list[tuple[str, list[str]]] = []
    for component in collect(root, special_cases_present_only=True):
        refs, absent = [], []
        for path in component.files:
            source = root / path
            if not source.is_file():
                absent.append(path)
                continue
            text = normalise(source.read_bytes())
            digest = hashlib.sha256(text.encode("utf-8")).hexdigest()
            if digest not in texts:
                texts[digest] = len(ordered) + 1
                ordered.append((text, []))
            ref = texts[digest]
            if ref not in refs:
                refs.append(ref)
                ordered[ref - 1][1].append(component.fields["Name"])
        key = f"{component.fields['Name'].lower()}\0{component.directory}" if component.directory != "." else ""
        entries.append((key, component_lines(component, refs, absent)))
    heading = f"Qt WebEngine {QT_WEBENGINE_VERSION} (Chromium {chromium_version}): third-party notices"
    out = [heading, "=" * len(heading), "",
           "S.A.K. Utility ships Qt WebEngine, which is built on Chromium. These are the notices of Chromium",
           "and of the third-party components in Qt's qtwebengine source package for that release: every",
           "component it carries that is shipped, which is more than the binaries link.", "",
           f"Source: {ARCHIVE_URL}",
           f"  {ARCHIVE_BYTES} bytes, SHA-256 {ARCHIVE_SHA256}, MD5 {ARCHIVE_MD5}",
           "Generated by S.A.K.'s scripts/generate_chromium_notices.py from the package's README.chromium",
           "files and the license files they name. Each license text is printed once; a component names",
           "the texts it is under by number.",
           f"Components: {len(entries)}. License texts: {len(ordered)}.", "",
           "Components", "----------", ""]
    for _, lines in sorted(entries, key=lambda entry: entry[0]):
        out.extend(lines + [""])
    out.extend(["License texts", "-------------", ""])
    for number, (text, users) in enumerate(ordered, start=1):
        out.append(f"[{number}] used by: {', '.join(users)}")
        out.append("")
        out.extend(text.split("\n"))
        out.extend(["", "-" * 72, ""])
    while out and not out[-1]:
        out.pop()
    return NEWLINE.join(out) + NEWLINE


def main(argv: list[str]) -> int:
    try:
        if len(argv) == 3 and argv[0] == "inputs":
            Path(argv[2]).write_bytes(("\n".join(inputs(Path(argv[1]))) + "\n").encode("utf-8"))
            return 0
        if len(argv) == 3 and argv[0] == "notices":
            Path(argv[2]).write_bytes(notices(Path(argv[1])).encode("utf-8"))
            return 0
    except NoticesError as error:
        print(f"generate_chromium_notices: {error}", file=sys.stderr)
        return 1
    print("usage: generate_chromium_notices.py inputs <top> <list> | notices <top> <out>", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
