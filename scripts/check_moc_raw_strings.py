# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Refuses a raw string literal that moc misreads ahead of a Q_OBJECT or Q_GADGET class.

moc does not understand C++ raw string literals (src/tools/moc/preprocessor.cpp has no raw-string
case): it reads R"( ... )" as an identifier R followed by ordinary "..." strings. A raw string whose
body holds an odd number of double quotes therefore puts moc out of step with the compiler until
another one puts it back, and what it reads meanwhile is wrong:
  - a later Q_OBJECT or Q_GADGET inside what moc takes for a string is not seen ("No relevant
    classes found. No output generated.");
  - a ) or ] that moc reads as code ends the namespace around it early (Moc::until stops at the
    first unmatched closer), so a later class is generated outside its namespace (an "undeclared
    identifier" in the .moc).
Braces alone are harmless. (rp)'s tests/unit/test_ai_panel_web_mount.cpp (1a5c7b37c) lost sak:: for
its test class this way in the web build (moc 6.11.3); moc 6.12.0 does the same.

This reads each file moc reads (a header with Q_OBJECT or Q_GADGET under src/, include/ or tests/,
and a .cpp that includes its own .moc) twice, both times as moc tokenizes and parses it: once with
raw strings read as the compiler reads them, once as moc reads them. It fails for every class whose
Q_OBJECT or Q_GADGET moc would not see, or would place in another namespace. The check's self-test,
tests/unit/test_moc_raw_strings.py, runs the real moc over planted files and over every such file in
the tree and checks that this reading agrees with moc's output.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import sys

MACRO = re.compile(r"\bQ_(?:OBJECT|GADGET)\b")
RAW_START = re.compile(r'(?:u8|u|U|L)?R"([^()\\\s"]{0,16})\(')
# A number keeps its digit separators (200'000), as moc's lexer reads them.
IDENT = re.compile(r"[A-Za-z_$][\w$]*|[0-9](?:[\w.]|'(?=\w))*")
SCANNED = ("src", "include", "tests")
SUFFIXES = (".h", ".hpp", ".cpp")


@dataclass
class Token:
    kind: str  # "ident", "punct", "literal"
    text: str
    position: int


@dataclass
class MocClass:
    name: str
    line: int
    namespace: tuple[str, ...]


def tokens_as(text: str, understands_raw: bool) -> tuple[list[Token], list[tuple[int, int]]]:
    """The file tokenized as moc tokenizes it (src/tools/moc/preprocessor.cpp, utils.h): a "..."
    string runs to the next unescaped quote, across lines; a character literal starts at any ' and
    runs to the next unescaped '; comments and directive lines give no tokens. With understands_raw,
    raw string literals are one literal each (moc if it read them as the compiler does); the second
    value is their spans, from that reading."""
    found: list[Token] = []
    raws: list[tuple[int, int]] = []
    i, n = 0, len(text)
    line_start = True
    while i < n:
        character = text[i]
        previous = text[i - 1] if i else ""
        if character == "\n":
            line_start = True
            i += 1
            continue
        if character in " \t\r\f\v":
            i += 1
            continue
        if line_start and character == "#":
            # A directive line (with its backslash continuations): moc's preprocessor takes it.
            while i < n and not (text[i] == "\n" and text[i - 1] != "\\"):
                i += 1
            continue
        line_start = False
        if text.startswith("//", i):
            end = text.find("\n", i)
            i = n if end < 0 else end
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
            continue
        match = RAW_START.match(text, i) if understands_raw else None
        if match and not (previous.isalnum() or previous == "_"):
            close = ")" + match.group(1) + '"'
            end = text.find(close, match.end())
            end = n if end < 0 else end + len(close)
            raws.append((i, end))
            found.append(Token("literal", text[i:end], i))
            i = end
            continue
        if character in "\"'":
            end = i + 1
            while end < n and text[end] != character:
                end += 2 if text[end] == "\\" else 1
            end = min(end + 1, n)
            found.append(Token("literal", text[i:end], i))
            i = end
            continue
        word = IDENT.match(text, i)
        if word:
            found.append(Token("ident", word.group(0), i))
            i = word.end()
            continue
        for punct in ("::", ">>"):
            if text.startswith(punct, i):
                found.append(Token("punct", punct, i))
                i += len(punct)
                break
        else:
            found.append(Token("punct", character, i))
            i += 1
    return found, raws


def until_rbrace(tokens: list[Token], index: int) -> int:
    """Moc::until(RBRACE) from just after a namespace's {: where moc takes the namespace to end. It
    counts braces, brackets and parentheses together and gives up (one token back) when any count
    goes below zero, so a stray ) in what it read closes the namespace early."""
    counts = {"{": 1, "[": 0, "(": 0}
    closers = {"}": "{", "]": "[", ")": "("}
    while index < len(tokens):
        token = tokens[index]
        index += 1
        if token.kind != "punct":
            continue
        if token.text in counts:
            counts[token.text] += 1
        elif token.text in closers:
            counts[closers[token.text]] -= 1
            if min(counts.values()) < 0:
                return index - 1
            if token.text == "}" and all(count <= 0 for count in counts.values()):
                return index
    return index


def moc_classes(tokens: list[Token], text: str) -> dict[int, MocClass]:
    """Every Q_OBJECT or Q_GADGET moc reads, by position: its class and the namespaces moc puts it
    in (Moc::parse: each namespace's extent from until(RBRACE); an anonymous one adds no name)."""
    spans: list[tuple[int, int, list[str]]] = []
    for index, token in enumerate(tokens):
        if token.kind != "ident" or token.text != "namespace":
            continue
        names: list[str] = []
        cursor = index + 1
        while cursor < len(tokens) and (
            tokens[cursor].kind == "ident" or tokens[cursor].text == "::"
        ):
            if tokens[cursor].kind == "ident" and tokens[cursor].text != "inline":
                names.append(tokens[cursor].text)
            cursor += 1
        if cursor < len(tokens) and tokens[cursor].text == "{":
            spans.append((cursor + 1, until_rbrace(tokens, cursor + 1), names))
    found: dict[int, MocClass] = {}
    for index, token in enumerate(tokens):
        if token.kind != "ident" or not MACRO.fullmatch(token.text):
            continue
        name = "?"
        for back in range(index - 1, -1, -1):
            if tokens[back].text in ("class", "struct") and back + 1 < len(tokens):
                follower = back + 1
                if tokens[follower].text.endswith("_EXPORT") and follower + 1 < len(tokens):
                    follower += 1
                name = tokens[follower].text
                break
        path = tuple(part for begin, end, names in spans if begin <= index < end for part in names)
        found[token.position] = MocClass(name, text.count("\n", 0, token.position) + 1, path)
    return found


def is_moc_input(path: Path, text: str) -> bool:
    if path.suffix in (".h", ".hpp"):
        return True
    return re.search(r'#include\s+"%s\.moc"' % re.escape(path.stem), text) is not None


def check_text(text: str) -> list[str]:
    """What moc would get wrong in this file because of its raw strings, one line each (no path)."""
    compiler_tokens, raws = tokens_as(text, understands_raw=True)
    if not raws:
        return []
    moc_tokens, _ = tokens_as(text, understands_raw=False)
    expected = moc_classes(compiler_tokens, text)
    seen = moc_classes(moc_tokens, text)
    moc_literal_ends = {t.position + len(t.text) for t in moc_tokens if t.kind == "literal"}
    problems = []
    for position, wanted in sorted(expected.items()):
        got = seen.get(position)
        if got is not None and got.namespace == wanted.namespace:
            continue
        misread = [start for start, end in raws if start < position and end not in moc_literal_ends]
        culprit = text.count("\n", 0, misread[0]) + 1 if misread else wanted.line
        qualified = "::".join(wanted.namespace + (wanted.name,))
        what = (
            f"does not see class {qualified}"
            if got is None
            else f"generates class {qualified} as {'::'.join(got.namespace + (got.name,))}"
        )
        problems.append(
            f"{culprit}: moc misreads this raw string literal (it reads raw strings as plain "
            f"strings, and this one leaves it out of step), so it {what} (line {wanted.line}). "
            "Move the raw string after the Q_OBJECT class or build it with QJsonObject."
        )
    return problems


def moc_inputs(root: Path):
    for top in SCANNED:
        for path in sorted((root / top).rglob("*")):
            if path.suffix not in SUFFIXES or "third_party" in path.parts or not path.is_file():
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            if 'R"' in text and MACRO.search(text) and is_moc_input(path, text):
                yield path, text


def scan(root: Path) -> tuple[list[str], int]:
    """Every finding as 'path:line: message', and how many moc inputs with a raw string were read."""
    findings = []
    read = 0
    for path, text in moc_inputs(root):
        read += 1
        relative = path.relative_to(root).as_posix()
        findings.extend(f"{relative}:{problem}" for problem in check_text(text))
    return findings, read


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    arguments = parser.parse_args()
    findings, read = scan(arguments.root)
    if read == 0:
        print(
            "The gate found no file moc reads that has a raw string literal under src/, include/ "
            "or tests/: its reading no longer sees the tree."
        )
        return 2
    for finding in findings:
        print(finding)
    if findings:
        print(f"{len(findings)} class(es) moc would misread after a raw string literal.")
        return 1
    print(f"moc reads every Q_OBJECT and Q_GADGET class right in the {read} files with raw strings.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
