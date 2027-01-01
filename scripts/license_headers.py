# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Checks that every source file names its copyright holder and its license, and adds what is missing.

  python scripts/license_headers.py               check every tracked source file
  python scripts/license_headers.py FILE ...      check these only
  python scripts/license_headers.py --fix         add the missing lines
  python scripts/license_headers.py --fix FILE .. add them to these only

The two lines, in the comment form of the language, within the first 15 lines of the file:

  // Copyright (c) 2026 Randy Northrup. All rights reserved.
  // SPDX-License-Identifier: AGPL-3.0-or-later

The check takes any holder and any SPDX license, because a file may hold someone else's work beside
ours (include/sak/partition_hfs_case_folding.h). --fix writes only a line that is not there, so it
never changes a license that a file already names. The year it writes is the year of the file's first
commit; a file git does not know yet gets this year. Put a new header in by hand when a file holds
code from elsewhere: --fix cannot see that.

Files that are not ours to label, or that must stay byte for byte as they are, are listed in
NOT_LABELED with the reason. Data, documents, pictures and settings files are not source and are
not looked at.

Exit codes: 0 every file has both lines (or --fix added them); 1 a file lacks one; 2 the check could
not be done.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import datetime
from pathlib import Path
import re
import subprocess
import sys

HOLDER = "Randy Northrup"
LICENSE_ID = "AGPL-3.0-or-later"
HEAD_LINES = 15
GIT_TIMEOUT_SECONDS = 120


@dataclass(frozen=True)
class Comment:
    start: str
    end: str = ""

    def line(self, text: str) -> str:
        return f"{self.start} {text}{' ' + self.end if self.end else ''}"


SLASHES = Comment("//")
HASH = Comment("#")
COMMENT_BY_SUFFIX = {
    ".c": SLASHES, ".cpp": SLASHES, ".cs": SLASHES, ".h": SLASHES, ".h.in": SLASHES, ".hpp": SLASHES,
    ".js": SLASHES, ".mjs": SLASHES, ".rc.in": SLASHES,
    ".cmake": HASH, ".ps1": HASH, ".psd1": HASH, ".psm1": HASH, ".py": HASH, ".sh": HASH, ".yml": HASH,
    ".css": Comment("/*", "*/"),
    ".html": Comment("<!--", "-->"),
}
NOT_LABELED = {
    ".github/FUNDING.yml": "a setting of the GitHub page",
    ".github/ISSUE_TEMPLATE/": "the forms GitHub shows",
    "browser/shared-extension/": "the chrome-control-mcp project's, pinned by browser/shared-extension.lock.json",
    "resources/web/chat/": "a built bundle, pinned by scripts/bundle_chat_ui.ps1",
    "src/third_party/": "another project's source, with its own notice",
    "third_party/": "other projects' source, with their own notices",
    "tools/": "programs by others as their makers ship them, pinned by checksum",
    "tests/fixtures/image_catalog/": "saved pages of other websites",
    "tests/fixtures/web_host/": "test pages whose checksums are the test",
}
# A line that has to stay first: a script's interpreter, a page's document type.
FIRST_LINE_RE = re.compile(r"#!|<!doctype\b", re.IGNORECASE)
MARK = r"^\s*(?://[/!]?|#|/?\*+|<!--)\s*"
COPYRIGHT_RE = re.compile(MARK + r"Copyright \(c\) \d{4}(?:-\d{4})? \S")
LICENSE_RE = re.compile(MARK + r"SPDX-License-Identifier: [A-Za-z0-9(]")


class InputError(Exception):
    """The check could not be done."""


def git(root: Path, *arguments: str) -> str:
    try:
        done = subprocess.run(["git", "-C", str(root), *arguments], capture_output=True, encoding="utf-8",
                              timeout=GIT_TIMEOUT_SECONDS, check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise InputError(f"git {arguments[0]} did not run: {error}") from error
    if done.returncode != 0:
        raise InputError(f"git {arguments[0]} exited {done.returncode}: {done.stderr.strip()}")
    return done.stdout


def comment_for(path: str) -> Comment | None:
    """How the file's language writes a comment, or None when it is not a source file of ours."""
    if any(path.startswith(prefix) for prefix in NOT_LABELED):
        return None
    name = path.rsplit("/", 1)[-1].lower()
    if name == "cmakelists.txt":
        return HASH
    return next((comment for suffix, comment in COMMENT_BY_SUFFIX.items() if name.endswith(suffix)), None)


def read_text(path: Path) -> str:
    try:
        return path.read_bytes().decode("utf-8")
    except (OSError, UnicodeDecodeError) as error:
        raise InputError(f"{path} could not be read as UTF-8: {error}") from error


def missing_lines(text: str) -> tuple[bool, bool]:
    """Whether the copyright line and the license line are missing."""
    head = text.splitlines()[:HEAD_LINES]
    return (not any(COPYRIGHT_RE.match(line) for line in head),
            not any(LICENSE_RE.match(line) for line in head))


def first_year(root: Path, path: str) -> int:
    years = git(root, "log", "--follow", "--format=%ad", "--date=format:%Y", "--", path).split()
    return int(years[-1]) if years else datetime.date.today().year


def with_header(text: str, comment: Comment, year: int) -> str:
    """The text with the lines it lacks. A license line that is there keeps its place and its words."""
    no_copyright, no_license = missing_lines(text)
    newline = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines(keepends=True)
    copyright_line = comment.line(f"Copyright (c) {year} {HOLDER}. All rights reserved.") + newline
    license_line = comment.line(f"SPDX-License-Identifier: {LICENSE_ID}") + newline
    at = 1 if lines and FIRST_LINE_RE.match(lines[0]) else 0
    if no_copyright and no_license:
        gap = [newline] if lines[at:] and lines[at].strip() else []
        return "".join([*lines[:at], copyright_line, license_line, *gap, *lines[at:]])
    wanted, there, offset = (copyright_line, LICENSE_RE, 0) if no_copyright else (license_line, COPYRIGHT_RE, 1)
    at = next(index for index, line in enumerate(lines) if there.match(line)) + offset
    return "".join([*lines[:at], wanted, *lines[at:]])


def source_files(root: Path, named: list[str]) -> list[str]:
    """The source files of ours among the named ones, or among everything git tracks."""
    if not named:
        tracked = [path for path in git(root, "ls-files", "-z").split("\0") if path]
        found = [path for path in tracked if comment_for(path)]
        if not found:
            raise InputError(f"git tracks no source file under {root}")
        return found
    paths = []
    for name in named:
        try:
            paths.append((root / name).resolve(strict=True).relative_to(root.resolve()).as_posix())
        except (OSError, ValueError) as error:
            raise InputError(f"{name} is not a file in {root}: {error}") from error
    return [path for path in paths if comment_for(path)]


def describe(no_copyright: bool, no_license: bool) -> str:
    return " and ".join(name for name, missing in (("copyright", no_copyright), ("license", no_license)) if missing)


def run(root: Path, named: list[str], fix: bool) -> int:
    files = source_files(root, named)
    lacking = [(path, text, missing_lines(text)) for path in files
               for text in [read_text(root / path)] if any(missing_lines(text))]
    if fix and lacking and git(root, "rev-parse", "--is-shallow-repository").strip() != "false":
        raise InputError("this is a shallow clone, so the year of a file's first commit is not known here")
    for path, text, missing in lacking:
        print(f"{path}: {'added' if fix else 'no'} {describe(*missing)} line")
        if fix:
            (root / path).write_bytes(with_header(text, comment_for(path), first_year(root, path)).encode("utf-8"))
    print(f"{len(files)} source file(s) read, {len(lacking)} {'changed' if fix else 'without a full header'}.")
    if lacking and not fix:
        print("Add the lines with: python scripts/license_headers.py --fix")
    return 1 if lacking and not fix else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="*", metavar="FILE")
    parser.add_argument("--fix", action="store_true", help="add the missing lines")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1],
                        help="the repository (default: this one)")
    arguments = parser.parse_args(argv)
    try:
        return run(arguments.root, arguments.files, arguments.fix)
    except InputError as error:
        print(f"license_headers: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
