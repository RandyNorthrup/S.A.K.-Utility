#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Find, and optionally remove, the trailing colon of user-visible form labels.

Owner rule (2026-11-19): form labels carry NO trailing colon. This tool finds the label
strings that still end with one, lists them (--dry-run, the default) or rewrites them in place
(--apply), and prints the TSV list check_label_colons.ps1 compares with its baseline (--tsv).

What counts as a label (each is a string literal, bare or wrapped in tr(), X::tr(),
QStringLiteral(), QString(), QLatin1String() or QCoreApplication::translate(ctx, text), that is
the WHOLE argument -- no .arg(), no concatenation):
  - the text argument of a QLabel constructor (new QLabel(text, ...), QLabel name(text, ...));
  - the first argument of addRow(label, field) (QFormLayout rows, two or more arguments);
  - the second argument of insertRow(row, label, field) (three or more arguments);
  - the one argument of setText on a label: a receiver whose name contains "label"/"lbl", or
    one the file (or its header) declares as a QLabel;
  - the label argument of a small project helper: a lambda or function whose QString parameter
    goes straight into one of the above inside its body (InfoButton::createInfoLabel,
    add_info_row, make_ip_row, ...). Lambdas count in their own file; named functions everywhere;
  - an input-dialog prompt: the label argument (the third) of QInputDialog::getText, getItem,
    getInt, getDouble or getMultiLineText (coordinator ruling 2026-11-22: owner rule 12 covers it);
  - a check box's caption: the text argument of a QCheckBox constructor, or the one argument of
    setText on a check box (a receiver whose name contains "checkbox"/"check_box"/"chk", or one
    the file or its header declares as a QCheckBox) (same ruling);
  - in .ui files, the "text" property of a QLabel or QCheckBox widget (form-layout labels are
    QLabels).

What is never touched (the classifier's exclusions; it prefers missing a label to changing a
string that is not one):
  - any other call: log text (logInfo, qDebug, ...), message boxes, input-dialog titles, tool
    tips, status tips, status-bar messages, placeholders, window titles, menu entries, radio
    buttons, push buttons, style sheets, regular expressions, data keys, startsWith/append/...
    (not a sink);
  - a string with more after the label: .arg(...), concatenation, or text after the colon (a
    "Note: ..." sentence inside a paragraph);
  - format strings: %1, %L1, %s, %d, {} anywhere in the text;
  - multi-line or rich text: an escape such as \\n or \\t, or HTML tags;
  - URL schemes and lower-case keys: an all-lower-case single word ("https:", "file:", "data:");
  - drive letters ("C:", "C:\\\\") and device paths;
  - times and ratios (a digit on both sides of a colon: 12:30, 16:9);
  - key:value data: more than one colon in the text;
  - keyboard hints: Ctrl+/Alt+/Shift+/Win+, a function key (F1-F24) or the word "Press";
  - sentences and prompts: sentence punctuation (". ", "? ", "! ") before the end, or more than
    seven words;
  - files outside src/ and include/ (tests, third_party, build trees).

After --apply: run the pinned clang-format (.venv, requirements-gates.txt) on the changed files,
since a shorter label can let a wrapped call fit on one line, then
scripts/check_label_colons.ps1 -UpdateBaseline. Tests that compare a label's text with its colon
must change with it (grep tests/ for each "before" text).

Exit status: 0 always for --dry-run/--tsv/--apply unless an input cannot be read (2).
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path


CPP_EXTENSIONS = {".cpp", ".h", ".hpp", ".cc", ".cxx", ".hxx"}
SCAN_ROOTS = ("src", "include")
EXCLUDED_PARTS = {".git", "build", "third_party", "3rdparty", "external", "tests", "node_modules"}
MAX_LABEL_WORDS = 7

# Wrapper call -> index of its text argument.
WRAPPERS = {"tr": 0, "QStringLiteral": 0, "QString": 0, "QLatin1String": 0,
            "QStringView": 0, "translate": 1}
# Calls whose string arguments are never labels, named so the docstring's promise is checkable.
NEVER_LABEL_CALLS = {
    "setToolTip", "setStatusTip", "setWhatsThis", "setPlaceholderText", "setWindowTitle",
    "showMessage", "setStyleSheet", "QRegularExpression", "setAccessibleName",
    "setAccessibleDescription", "information", "warning", "critical", "question", "about",
    "addAction", "QRadioButton",
    "QPushButton", "QGroupBox", "setTitle", "logInfo", "logWarning", "logError", "logDebug",
    "qDebug", "qWarning", "qInfo", "qCritical",
}

# Strings that are label-like but outside the owner rule's "form labels": listed by
# --show-excluded for the integrator to decide, never changed. Call -> text argument index.
REVIEW_CALLS = {"QRadioButton": 0}

# QInputDialog's static prompts -> index of the label argument (parent, title, label, ...).
INPUT_DIALOG_PROMPTS = {"getText": 2, "getItem": 2, "getInt": 2, "getDouble": 2,
                        "getMultiLineText": 2}

TOKEN_RE = re.compile(r'//|/\*|R"|"|\'|[(){}\[\],]')
# A widget declared on the stack: QLabel caption(text), QCheckBox box(text).
WIDGET_DECL_RE = re.compile(r"\b(QLabel|QCheckBox)\s+([A-Za-z_]\w*)\s*$")
FORMAT_RE = re.compile(r"%L?\d|%[sdifu]|\{\d*\}")
SCHEME_RE = re.compile(r"^[a-z][a-z0-9+.\-]*:$")
DRIVE_RE = re.compile(r"^[A-Za-z]:(\\\\)*$")
TIME_RE = re.compile(r"\d\s*:\s*\d")
KEY_HINT_RE = re.compile(r"\b(?:Ctrl|Alt|Shift|Win|Cmd)\s*\+|\bF(?:[1-9]|1\d|2[0-4])\b|\bPress\b")
SENTENCE_RE = re.compile(r"[.!?]\s+\S")
HTML_RE = re.compile(r"<\s*/?\s*[A-Za-z][^>]*>")
ESCAPE_RE = re.compile(r"\\[ntr]")


@dataclass
class Frame:
    """One (...) / {...} / [...] group: its callee (for parentheses) and argument spans."""

    kind: str
    open_pos: int
    name: str = ""
    name_start: int = -1
    parent: "Frame | None" = None
    args: list = field(default_factory=list)
    arg_start: int = 0
    close_pos: int = -1


@dataclass
class Literal:
    start: int
    end: int  # one past the closing quote
    content: str  # raw text between the quotes, escapes as written
    frame: "Frame | None"
    arg_index: int


@dataclass
class Finding:
    path: str
    line: int
    before: str
    after: str
    sink: str
    # Offsets of the last literal piece's content in the decoded file text (for --apply).
    content_start: int = -1
    content_end: int = -1


def classify_text(text: str) -> str | None:
    """None when @p text (raw literal text, escapes as written) is a label that ends with a
    colon; otherwise the reason it is left alone. Pure: the classifier's text rules."""
    stripped = text.rstrip(" ")
    if not stripped.endswith(":"):
        return "no trailing colon"
    body = stripped[:-1]
    if not body.strip():
        return "nothing before the colon"
    checks = (
        (ESCAPE_RE.search(text) or "\n" in text, "multi-line text"),
        (HTML_RE.search(text), "rich text"),
        (FORMAT_RE.search(text), "format string"),
        (SCHEME_RE.match(stripped), "URL scheme or lower-case key"),
        (DRIVE_RE.match(stripped) or stripped.startswith("\\\\"), "drive letter or device path"),
        (TIME_RE.search(stripped), "time or ratio"),
        (":" in body, "key:value data (more than one colon)"),
        (KEY_HINT_RE.search(stripped), "keyboard hint"),
        (SENTENCE_RE.search(body), "sentence"),
        (len(body.split()) > MAX_LABEL_WORDS, "sentence (too many words for a label)"),
    )
    for hit, reason in checks:
        if hit:
            return reason
    return None


def remove_colon(text: str) -> str:
    """The label without its trailing colon and the spaces around it."""
    return text.rstrip(" ")[:-1].rstrip(" ")


def classify_sink(method: str, arg_index: int, arg_count: int, receiver_is_label: bool,
                  helper_sinks: dict[str, int], receiver: str = "",
                  receiver_is_check_box: bool = False) -> str | None:
    """The sink name when argument @p arg_index of a call to @p method (on @p receiver) is a
    label, else None. Pure: the classifier's call rules."""
    if method in NEVER_LABEL_CALLS:
        return None
    if method == "QLabel" and arg_index == 0:
        return "QLabel"
    if receiver == "QInputDialog" and INPUT_DIALOG_PROMPTS.get(method) == arg_index:
        return f"QInputDialog {method}"
    if method == "QCheckBox" and arg_index == 0:
        return "QCheckBox"
    if method == "setText" and arg_index == 0 and arg_count == 1 and receiver_is_check_box:
        return "check box setText"
    if method == "addRow" and arg_index == 0 and arg_count >= 2:
        return "addRow"
    if method == "insertRow" and arg_index == 1 and arg_count >= 3:
        return "insertRow"
    if method == "setText" and arg_index == 0 and arg_count == 1 and receiver_is_label:
        return "label setText"
    if method in helper_sinks and helper_sinks[method] == arg_index:
        return f"helper {method}"
    return None


def _skip_raw_string(text: str, pos: int) -> int:
    """@p pos at R" -> index after the raw string."""
    open_paren = text.find("(", pos + 2)
    if open_paren < 0:
        return len(text)
    delimiter = text[pos + 2:open_paren]
    close = text.find(")" + delimiter + '"', open_paren)
    return len(text) if close < 0 else close + len(delimiter) + 2


def _skip_quoted(text: str, pos: int, quote: str) -> int:
    """Index after the literal opening at @p pos (escape-aware, stops at a newline)."""
    i = pos + 1
    while i < len(text):
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == quote or c == "\n":
            return i + 1
        i += 1
    return i


def _skip_space_back(text: str, i: int) -> int:
    while i >= 0 and text[i].isspace():
        i -= 1
    return i


def _identifier_chain_start(text: str, pos: int) -> int:
    """Start of the identifier chain (a::b->c.d, optional <...>) that ends right before @p pos,
    or -1. A backward walk: a regex anchored at the end of a window is quadratic."""
    i = _skip_space_back(text, pos - 1)
    if i >= 0 and text[i] == ">":
        opening = text.rfind("<", max(0, i - 120), i)
        if opening < 0 or any(c in text[opening:i] for c in "();{}"):
            return -1
        i = _skip_space_back(text, opening - 1)
    start = -1
    while i >= 0 and (text[i].isalnum() or text[i] == "_"):
        while i >= 0 and (text[i].isalnum() or text[i] == "_"):
            i -= 1
        if text[i + 1].isdigit():
            break
        start = i + 1
        j = _skip_space_back(text, i)
        if j >= 1 and text[j - 1:j + 1] in ("::", "->"):
            i = _skip_space_back(text, j - 2)
        elif j >= 0 and text[j] == "." and not (j >= 1 and text[j - 1].isdigit()):
            i = _skip_space_back(text, j - 1)
        else:
            break
    return start


def _callee_before(text: str, pos: int) -> tuple[str, int]:
    start = _identifier_chain_start(text, pos)
    if start < 0:
        return "", -1
    raw = text[start:pos]
    raw = raw[:raw.find("<")] if "<" in raw else raw
    name = re.sub(r"\s+", "", raw)
    head = text[max(0, start - 60):start]
    if re.search(r"\bnew\s*$", head):
        return name, start
    declared = WIDGET_DECL_RE.search(head + name)
    if declared and not re.search(r"::|->|\.", name):
        return declared.group(1), start
    return name, start


class CppScan:
    """Literals and call frames of one C++ file (comments and raw strings skipped)."""

    def __init__(self, text: str) -> None:
        self.text = text
        self.literals: list[Literal] = []
        self.frames: list[Frame] = []
        self._scan()

    def _open(self, stack: list, c: str, pos: int) -> None:
        parent = stack[-1] if stack else None
        frame = Frame(kind=c, open_pos=pos, parent=parent, arg_start=pos + 1)
        if c == "(":
            frame.name, frame.name_start = _callee_before(self.text, pos)
        stack.append(frame)
        self.frames.append(frame)

    def _close(self, stack: list, pos: int) -> None:
        if not stack:
            return
        frame = stack.pop()
        if self.text[frame.arg_start:pos].strip() or frame.args:
            frame.args.append((frame.arg_start, pos))
        frame.close_pos = pos

    def _scan(self) -> None:
        text = self.text
        stack: list[Frame] = []
        pos = 0
        while True:
            match = TOKEN_RE.search(text, pos)
            if not match:
                return
            token, start = match.group(0), match.start()
            pos = self._step(stack, token, start)

    def _step(self, stack: list, token: str, start: int) -> int:
        text = self.text
        if token == "//":
            end = text.find("\n", start)
            return len(text) if end < 0 else end
        if token == "/*":
            end = text.find("*/", start + 2)
            return len(text) if end < 0 else end + 2
        if token == 'R"' and (start == 0 or not (text[start - 1].isalnum() or text[start - 1] == "_")
                              or text[start - 2:start] in ("u8", "LR")):
            return _skip_raw_string(text, start)
        if token == 'R"':
            return start + 1
        if token == "'":
            prev = text[start - 1] if start else ""
            if prev.isalnum() and start + 1 < len(text) and text[start + 1].isalnum():
                return start + 1  # digit separator
            return _skip_quoted(text, start, "'")
        if token == '"':
            end = _skip_quoted(text, start, '"')
            frame = stack[-1] if stack else None
            index = len(frame.args) if frame else -1
            self.literals.append(Literal(start, end, text[start + 1:end - 1], frame, index))
            return end
        if token in "({[":
            self._open(stack, token, start)
        elif token in ")}]":
            self._close(stack, start)
        elif token == "," and stack:
            frame = stack[-1]
            frame.args.append((frame.arg_start, start))
            frame.arg_start = start + 1
        return start + 1

    def string_expressions(self) -> list[list[Literal]]:
        """Adjacent literals ("a" "b") grouped, in file order."""
        groups: list[list[Literal]] = []
        for literal in self.literals:
            if groups:
                last = groups[-1][-1]
                gap = self.text[last.end:literal.start]
                if last.frame is literal.frame and last.arg_index == literal.arg_index and \
                        not gap.strip():
                    groups[-1].append(literal)
                    continue
            groups.append([literal])
        return groups


def wrapper_text_index(method: str) -> int | None:
    """The text argument's index when @p method wraps a string (tr, QStringLiteral, a
    project's camelCase xxxTr translation helper such as dedupTr), else None."""
    if method in WRAPPERS:
        return WRAPPERS[method]
    return 0 if re.fullmatch(r"[a-z][a-z0-9]*Tr", method) else None


def _method_and_receiver(name: str) -> tuple[str, str]:
    parts = re.split(r"::|->|\.", name)
    method = parts[-1]
    receiver = parts[-2] if len(parts) > 1 else ""
    return method, receiver


def _arg_index_of(frame: Frame, pos: int) -> int:
    for index, (start, end) in enumerate(frame.args):
        if start <= pos <= end:
            return index
    return -1


def _whole_argument(text: str, frame: Frame, index: int, start: int, end: int) -> bool:
    if index < 0 or index >= len(frame.args):
        return False
    arg_start, arg_end = frame.args[index]
    return text[arg_start:arg_end].strip() == text[start:end].strip()


def _label_names(text: str) -> set[str]:
    names = set(re.findall(r"\bQLabel\s*\*\s*(?:const\s+)?([A-Za-z_]\w*)", text))
    names |= set(re.findall(r"\b([A-Za-z_]\w*)\s*=\s*new\s+QLabel\b", text))
    names |= set(re.findall(r"\bQLabel\s+([A-Za-z_]\w*)\s*[;({]", text))
    return names


def _is_label_receiver(receiver: str, label_names: set[str]) -> bool:
    return bool(re.search(r"label|lbl", receiver, re.IGNORECASE)) or receiver in label_names


def _check_box_names(text: str) -> set[str]:
    names = set(re.findall(r"\bQCheckBox\s*\*\s*(?:const\s+)?([A-Za-z_]\w*)", text))
    names |= set(re.findall(r"\b([A-Za-z_]\w*)\s*=\s*new\s+QCheckBox\b", text))
    names |= set(re.findall(r"\bQCheckBox\s+([A-Za-z_]\w*)\s*[;({]", text))
    return names


def _is_check_box_receiver(receiver: str, check_box_names: set[str]) -> bool:
    return bool(re.search(r"check_?box|chk", receiver, re.IGNORECASE)) or receiver in check_box_names


def _label_expression(scan: CppScan, group: list[Literal]) -> tuple[Frame, int, int] | None:
    """(the call the expression is an argument of, its argument index, argument count), or
    None when the literal is not the whole argument of any call."""
    first, last = group[0], group[-1]
    frame = first.frame
    if frame is None or frame.kind != "(":
        return None
    method, _ = _method_and_receiver(frame.name)
    wrapped = wrapper_text_index(method)
    if wrapped is not None and frame.name_start >= 0:
        if first.arg_index != wrapped or len(frame.args) <= first.arg_index:
            return None
        outer = frame.parent
        if outer is None or outer.kind != "(":
            return None
        index = _arg_index_of(outer, frame.name_start)
        if not _whole_argument(scan.text, outer, index, frame.name_start, frame.close_pos + 1):
            return None
        return outer, index, len(outer.args)
    if not _whole_argument(scan.text, frame, first.arg_index, first.start, last.end):
        return None
    return frame, first.arg_index, len(frame.args)


def helper_sinks_in(text: str, scan: CppScan | None = None) -> tuple[dict[str, int], dict[str, int]]:
    """(lambda helpers of this file, named-function helpers): name -> label argument index.
    A helper's QString parameter goes straight into a label sink inside its body."""
    scan = scan or CppScan(text)
    lambdas: dict[str, int] = {}
    functions: dict[str, int] = {}
    braces = {f.open_pos: f for f in scan.frames if f.kind == "{"}
    for frame in scan.frames:
        if frame.kind != "(" or frame.close_pos < 0:
            continue
        after = re.match(r"\s*(?:const\s*)?(?:noexcept\s*)?(?:->\s*[\w:<>*&\s]+?)?\s*\{",
                         text[frame.close_pos + 1:frame.close_pos + 160])
        if not after:
            continue
        body = braces.get(frame.close_pos + after.end())
        if body is None or body.close_pos < 0:
            continue
        lambda_name = re.search(r"\b([A-Za-z_]\w*)\s*=\s*\[[^\]]*\]\s*$", text[max(0, frame.open_pos - 120):frame.open_pos])
        name = lambda_name.group(1) if lambda_name else _method_and_receiver(frame.name)[0]
        # A widget's own setter (StatusChip::setText forwarding to its label) or a sink's name
        # would make every call of that name a label call, on any receiver (a message box's
        # setText): never a helper.
        if re.fullmatch(r"set[A-Z]\w*", name or "") or name in ("QLabel", "addRow", "insertRow"):
            continue
        if not name or wrapper_text_index(name) is not None or name in ("if", "for", "while", "switch", "catch"):
            continue
        body_text = text[body.open_pos:body.close_pos]
        for index, (start, end) in enumerate(frame.args):
            param = re.search(r"QString\s*&?\s*([A-Za-z_]\w*)\s*$", text[start:end].split("=")[0].strip())
            if not param:
                continue
            if _feeds_label_sink(body_text, param.group(1)):
                (lambdas if lambda_name else functions)[name] = index
    return lambdas, functions


def _feeds_label_sink(body: str, name: str) -> bool:
    word = re.escape(name)
    patterns = (
        rf"\bnew\s+QLabel\s*\(\s*{word}\s*[,)]",
        rf"\bQLabel\s+\w+\s*\(\s*{word}\s*[,)]",
        rf"\baddRow\s*\(\s*{word}\s*,",
        rf"\b\w*(?:label|lbl)\w*\s*(?:->|\.)\s*setText\s*\(\s*{word}\s*\)",
    )
    return any(re.search(p, body, re.IGNORECASE if "label" in p else 0) for p in patterns)


def find_cpp_labels(path: str, text: str, global_helpers: dict[str, int],
                    header_text: str = "", excluded: list | None = None) -> list[Finding]:
    """Every label with a trailing colon in one C++ file's @p text."""
    scan = CppScan(text)
    lambdas, functions = helper_sinks_in(text, scan)
    helpers = {**global_helpers, **functions, **lambdas}
    label_names = _label_names(text + "\n" + header_text)
    check_box_names = _check_box_names(text + "\n" + header_text)
    findings: list[Finding] = []
    for group in scan.string_expressions():
        if not group[-1].content.rstrip(" ").endswith(":"):
            continue
        located = _label_expression(scan, group)
        if located is None:
            continue
        call, index, count = located
        method, receiver = _method_and_receiver(call.name)
        sink = classify_sink(method, index, count, _is_label_receiver(receiver, label_names), helpers,
                             receiver, _is_check_box_receiver(receiver, check_box_names))
        before = "".join(piece.content for piece in group)
        line = text.count("\n", 0, group[-1].start) + 1
        reason = classify_text(before)
        if sink is None:
            if excluded is not None and reason is None and REVIEW_CALLS.get(method) == index:
                excluded.append((path, line, before, f"{method} text: not a form label (review)"))
            continue
        if reason is not None:
            if excluded is not None:
                excluded.append((path, line, before, reason))
            continue
        last = group[-1]
        findings.append(Finding(path, line, before, remove_colon(before), sink,
                                last.start + 1, last.end - 1))
    return findings


def find_ui_labels(path: str, text: str, excluded: list | None = None) -> list[Finding]:
    """QLabel and QCheckBox "text" properties in a Qt Designer .ui file that end with a colon."""
    findings: list[Finding] = []
    stack: list[str] = []
    pending_text = False
    for match in re.finditer(r'<widget\s+class="([^"]+)"[^>]*?(/?)>|</widget>|'
                             r'<property\s+name="([^"]+)"\s*>|<string(?:\s[^>]*)?>([^<]*)</string>',
                             text):
        if match.group(0).startswith("<widget"):
            if match.group(2) != "/":
                stack.append(match.group(1))
        elif match.group(0) == "</widget>":
            if stack:
                stack.pop()
        elif match.group(3) is not None:
            pending_text = match.group(3) == "text"
        else:
            if pending_text and stack and stack[-1] in ("QLabel", "QCheckBox"):
                content = match.group(4)
                line = text.count("\n", 0, match.start()) + 1
                if content.rstrip(" ").endswith(":"):
                    reason = classify_text(content.replace("&amp;", "&"))
                    if reason is None:
                        findings.append(Finding(path, line, content, remove_colon(content),
                                                f"ui {stack[-1]}", match.start(4), match.end(4)))
                    elif excluded is not None:
                        excluded.append((path, line, content, reason))
            pending_text = False
    return findings


def read_text(path: Path) -> str:
    return path.read_bytes().decode("utf-8", errors="surrogateescape")


def write_text(path: Path, text: str) -> None:
    path.write_bytes(text.encode("utf-8", errors="surrogateescape"))


def source_files(root: Path) -> list[Path]:
    files: list[Path] = []
    for top in SCAN_ROOTS:
        base = root / top
        if not base.is_dir():
            continue
        for path in base.rglob("*"):
            if not path.is_file() or EXCLUDED_PARTS.intersection(path.relative_to(root).parts):
                continue
            if path.suffix in CPP_EXTENSIONS or path.suffix == ".ui":
                files.append(path)
    return sorted(files)


def global_helper_sinks(files: list[Path]) -> dict[str, int]:
    helpers: dict[str, int] = {}
    for path in files:
        if path.suffix not in CPP_EXTENSIONS:
            continue
        text = read_text(path)
        if "QLabel" not in text and "addRow" not in text:
            continue
        _, functions = helper_sinks_in(text)
        helpers.update(functions)
    return helpers


def header_index(root: Path) -> dict[str, list[Path]]:
    """Header name -> its paths under include/ (members are declared in the class's header)."""
    index: dict[str, list[Path]] = {}
    include = root / "include"
    if include.is_dir():
        for header in include.rglob("*.h"):
            index.setdefault(header.name.lower(), []).append(header)
    return index


def header_for(path: Path, index: dict[str, list[Path]]) -> str:
    if path.suffix != ".cpp":
        return ""
    name = path.stem + ".h"
    candidates = [path.with_name(name)] + index.get(name.lower(), [])
    return "\n".join(read_text(c) for c in candidates if c.is_file())


def scan_tree(root: Path, only: list[Path] | None,
              excluded: list | None = None) -> tuple[list[Finding], int]:
    """(the findings, the number of files scanned) for the tree or the @p only files in it."""
    every = source_files(root)
    helpers = global_helper_sinks(every)
    in_scope = set(every)
    targets = every if only is None else [p for p in only if p in in_scope]
    headers = header_index(root)
    findings: list[Finding] = []
    for path in targets:
        relative = path.relative_to(root).as_posix()
        text = read_text(path)
        if path.suffix == ".ui":
            findings += find_ui_labels(relative, text, excluded)
        else:
            findings += find_cpp_labels(relative, text, helpers, header_for(path, headers),
                                        excluded)
    return findings, len(targets)


def apply_findings(root: Path, findings: list[Finding]) -> int:
    by_file: dict[str, list[Finding]] = {}
    for finding in findings:
        by_file.setdefault(finding.path, []).append(finding)
    for relative, items in by_file.items():
        path = root / relative
        text = read_text(path)
        for item in sorted(items, key=lambda f: f.content_start, reverse=True):
            piece = text[item.content_start:item.content_end]
            text = text[:item.content_start] + remove_colon(piece) + text[item.content_end:]
        write_text(path, text)
    return len(by_file)


def print_listing(findings: list[Finding], excluded: list, show_excluded: bool) -> None:
    for finding in findings:
        print(f'{finding.path}:{finding.line}: "{finding.before}" -> "{finding.after}"'
              f'  [{finding.sink}]')
    if show_excluded:
        for path, line, text, reason in excluded:
            print(f'EXCLUDED {path}:{line}: "{text}" ({reason})')


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="list the changes (default)")
    mode.add_argument("--apply", action="store_true", help="rewrite the files in place")
    mode.add_argument("--tsv", action="store_true",
                      help="print path<TAB>label for the gate, then #scanned<TAB><files>")
    parser.add_argument("--json", action="store_true", help="dry-run listing as JSON")
    parser.add_argument("--show-excluded", action="store_true",
                        help="also list label-call strings left alone, with the reason")
    parser.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    parser.add_argument("files", nargs="*", help="limit to these files (relative to --root)")
    args = parser.parse_args(argv)
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="surrogateescape")

    root = Path(args.root).resolve()
    if not (root / "src").is_dir():
        print(f"No src folder under {root}", file=sys.stderr)
        return 2
    only = [(root / f).resolve() for f in args.files] if args.files else None
    excluded: list = []
    findings, scanned = scan_tree(root, only, excluded)
    if args.tsv:
        for finding in sorted(findings, key=lambda f: (f.path, f.before)):
            print(f"{finding.path}\t{finding.before}")
        print(f"#scanned\t{scanned}")
        return 0
    if args.json:
        print(json.dumps([{"path": f.path, "line": f.line, "before": f.before, "after": f.after,
                           "sink": f.sink} for f in findings], indent=1))
        return 0
    print_listing(findings, excluded, args.show_excluded)
    files = len({f.path for f in findings})
    if args.apply:
        apply_findings(root, findings)
        print(f"Applied: removed {len(findings)} label colon(s) in {files} file(s).")
    else:
        print(f"{len(findings)} label colon(s) in {files} file(s), {scanned} file(s) scanned.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
