# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Refuses a test whose web-host half runs nowhere.

T2 builds with SAK_WEB_HOST off, and the web job builds it on but runs only the tests labeled
web-runtime or web-host-unit. A test that exists only in the ON build, or whose ON form differs
from the one T2 runs, is therefore proved only when it carries one of those labels. This reads
tests/CMakeLists.txt and the test sources, and names every test that needs one and has neither:

  1. a test registered inside if(SAK_WEB_HOST) (it exists only in the ON build);
  2. a native test whose own sources (the files under tests/ its add_executable lists) use
     SAK_WEB_HOST_BUILT, SAK_WEB_HOST_ENABLED, SAK_WEB_HOST or kWebHostBuilt in code, or whose
     target is compiled with SAK_WEB_HOST_BUILT;
  3. a native test whose sources include sak/<module>.h or sak/<folders>/<module>.h where
     src/.../<module>.cpp branches on SAK_WEB_HOST, SAK_WEB_HOST_ENABLED or SAK_WEB_HOST_BUILT in
     a preprocessor line (one hop).

It reads text, so it answers for what it can follow. A test that reaches a branching module through
another module (two hops), or tells the builds apart at run time (a file that exists only ON), is
not seen: tests/CMakeLists.txt labels those by hand, each with its reason. Comments and string
literals are left out of the match.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from pathlib import Path
import re
import sys

LABEL_LISTS = ("_sak_labels_web_runtime", "_sak_labels_web_host_unit")
WEB_SYMBOL = re.compile(r"\b(SAK_WEB_HOST_BUILT|SAK_WEB_HOST_ENABLED|SAK_WEB_HOST|kWebHostBuilt)\b")
BRANCH_LINE = re.compile(
    r"^[ \t]*#[ \t]*(?:if|ifdef|ifndef|elif)\b[^\n]*\bSAK_WEB_HOST(?:_ENABLED|_BUILT)?\b", re.M
)
INCLUDE = re.compile(r'#include\s+"sak/((?:\w+/)*(\w+))\.h"')
COMMAND = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
CPP_COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
CPP_STRING = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'')
SOURCE_DIR = "${CMAKE_CURRENT_SOURCE_DIR}/"


@dataclass
class Registration:
    name: str
    executable: str
    line: int
    on_only: bool


@dataclass
class TestTree:
    registrations: list[Registration] = field(default_factory=list)
    sources: dict[str, list[str]] = field(default_factory=dict)
    defines_built: set[str] = field(default_factory=set)
    labeled: set[str] = field(default_factory=set)


def without_cmake_comments(text: str) -> str:
    """The CMake text with each # comment blanked, keeping line numbers and quoted text."""
    out = []
    in_string = False
    in_comment = False
    for character in text:
        if in_comment:
            if character == "\n":
                in_comment = False
                out.append(character)
            continue
        if character == '"':
            in_string = not in_string
        elif character == "#" and not in_string:
            in_comment = True
            continue
        out.append(character)
    return "".join(out)


def cmake_commands(text: str) -> list[tuple[str, str, int]]:
    """Every command call: (lower-case name, argument text, line), in order."""
    commands = []
    position = 0
    while True:
        match = COMMAND.search(text, position)
        if match is None:
            return commands
        depth = 1
        index = match.end()
        in_string = False
        while index < len(text) and depth > 0:
            character = text[index]
            if character == '"':
                in_string = not in_string
            elif not in_string:
                depth += character == "("
                depth -= character == ")"
            index += 1
        line = text.count("\n", 0, match.start()) + 1
        commands.append((match.group(1).lower(), text[match.end() : index - 1], line))
        position = index


def is_web_host_on(condition: str) -> bool:
    """Whether an if() condition holds only with the web host on: it requires SAK_WEB_HOST
    (alone or AND-ed with more) and neither negates it nor offers an OR."""
    return (
        re.search(r"\bSAK_WEB_HOST\b", condition) is not None
        and re.search(r"\bNOT\s+SAK_WEB_HOST\b", condition) is None
        and re.search(r"\bOR\b", condition) is None
    )


def read_tests(root: Path) -> TestTree:
    tree = TestTree()
    cmake = without_cmake_comments(
        (root / "tests" / "CMakeLists.txt").read_text(encoding="utf-8", errors="replace")
    )
    # Each open if(): whether its current branch is the ON side of if(SAK_WEB_HOST).
    stack: list[bool] = []
    conditions: list[str] = []
    for name, arguments, line in cmake_commands(cmake):
        words = arguments.split()
        if name == "if":
            stack.append(is_web_host_on(arguments))
            conditions.append(arguments.strip())
        elif name == "elseif" and stack:
            stack[-1] = is_web_host_on(arguments)
        elif name == "else" and stack:
            # The else of if(NOT SAK_WEB_HOST) is the ON side.
            stack[-1] = re.fullmatch(r"NOT\s+SAK_WEB_HOST", conditions[-1]) is not None
        elif name == "endif" and stack:
            stack.pop()
            conditions.pop()
        elif name == "add_test" and len(words) >= 4 and words[0] == "NAME" and words[2] == "COMMAND":
            executable = re.sub(r"^\$<TARGET_FILE:(\w+)>$", r"\1", words[3])
            tree.registrations.append(Registration(words[1], executable, line, any(stack)))
        elif name == "add_executable" and words and words[0].startswith("test_"):
            # Files under tests/ only; a ${VARIABLE} list of product sources is not followed.
            listed = (word.replace(SOURCE_DIR, "") for word in words[1:])
            tree.sources[words[0]] = [
                word for word in listed if word.endswith((".cpp", ".h")) and "$" not in word
            ]
        elif name == "target_compile_definitions" and words and "SAK_WEB_HOST_BUILT" in arguments:
            tree.defines_built.add(words[0])
        elif name in ("set", "list") and words:
            variable = words[1] if name == "list" and len(words) > 1 else words[0]
            if variable in LABEL_LISTS:
                tree.labeled.update(words[2:] if name == "list" else words[1:])
    return tree


def branching_modules(root: Path) -> set[str]:
    """Product modules whose .cpp branches on the web host in a preprocessor line."""
    modules = set()
    for path in (root / "src").rglob("*.cpp"):
        if BRANCH_LINE.search(path.read_text(encoding="utf-8", errors="replace")):
            modules.add(path.stem)
    return modules


def reasons_for(root: Path, tree: TestTree, executable: str, modules: set[str]) -> list[str]:
    reasons = set()
    if executable in tree.defines_built:
        reasons.add("its target is compiled with SAK_WEB_HOST_BUILT")
    for source in tree.sources.get(executable, []):
        path = (root / "tests" / source).resolve()
        if not path.is_file() or (root / "tests").resolve() not in path.parents:
            continue
        uncommented = CPP_COMMENT.sub(" ", path.read_text(encoding="utf-8", errors="replace"))
        for match in WEB_SYMBOL.finditer(CPP_STRING.sub(" ", uncommented)):
            reasons.add(f"{source} uses {match.group(1)}")
        for match in INCLUDE.finditer(uncommented):
            if match.group(2) in modules:
                reasons.add(f"{source} includes sak/{match.group(1)}.h, which branches on the web host")
    return sorted(reasons)


def scan(root: Path) -> tuple[list[str], TestTree]:
    """The findings, one line each, and the tree as read (for the caller's sanity checks)."""
    tree = read_tests(root)
    modules = branching_modules(root)
    labeled_executables = {r.executable for r in tree.registrations if r.name in tree.labeled}
    findings = []
    for registration in tree.registrations:
        if registration.on_only and registration.name not in tree.labeled:
            findings.append(
                f"tests/CMakeLists.txt:{registration.line}: {registration.name} is registered only "
                "under if(SAK_WEB_HOST) and carries neither web-runtime nor web-host-unit"
            )
    seen = set()
    for registration in tree.registrations:
        executable = registration.executable
        if executable in seen or executable in labeled_executables:
            continue
        seen.add(executable)
        reasons = reasons_for(root, tree, executable, modules)
        if reasons:
            findings.append(
                f"tests/CMakeLists.txt:{registration.line}: {executable} has a web-host half "
                f"({'; '.join(reasons)}) and no registration of it carries web-runtime or "
                "web-host-unit"
            )
    return findings, tree


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    arguments = parser.parse_args()
    findings, tree = scan(arguments.root)
    if not tree.registrations or not any(r.on_only for r in tree.registrations) or not tree.labeled:
        print(
            "The gate read no tests, no if(SAK_WEB_HOST) registration or no web label list from "
            "tests/CMakeLists.txt: its parsing no longer sees the tree."
        )
        return 2
    for finding in findings:
        print(finding)
    if findings:
        print(
            f"{len(findings)} test(s) whose web-host half runs nowhere. Add each to "
            "_sak_labels_web_host_unit (or _sak_labels_web_runtime for a page suite) in "
            "tests/CMakeLists.txt."
        )
        return 1
    print("Every test with a web-host half carries web-runtime or web-host-unit.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
