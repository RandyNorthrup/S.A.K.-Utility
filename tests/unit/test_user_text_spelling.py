# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""The application spells "Wi-Fi" and "Ethernet" one way in what it shows.

Review 4 (Y11, Y19): "WiFi" stayed on the restore welcome page, the Network Management tabs, the
adapter table's Type column and a dozen messages beside "Wi-Fi" elsewhere; and the backup and
restore pages that keep every adapter's IP settings called them "ethernet adapters", lowercase,
counting Wi-Fi and Bluetooth adapters among them.

This reads every string literal under src/ and include/, comments left out. "WiFi" on its own is
the adapter type the data keeps (JSON exports, the AI tools, comparisons); sak::adapterTypeLabel
shows it as "Wi-Fi". A Settings page address ("ms-settings:network-ethernet") is not wording.

Review 5: the restore's plan still counted every adapter as "Ethernet adapters (4)", and the
welcome page, the backup's log and the restore worker's messages said "Ethernet" for the same
settings. The user-profile backup and restore keep every adapter's settings, so no string literal
in their sources (src/*/user_profile_*) says "Ethernet".
"""

from __future__ import annotations

import collections
import json
from pathlib import Path
import re
import sys
import tempfile
from typing import NamedTuple
import unittest

REPO = Path(__file__).resolve().parents[2]
CODE = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
    re.S,
)
DIGIT_SEPARATOR = re.compile(r"(?<=[0-9A-Fa-f])'(?=[0-9A-Fa-f])")
# "WiFi" followed by an underscore is a name a user reads too: Screenshot Settings saved
# "WiFi_Settings_<time>.png" and named it so in its "Not on this PC" line (review 5).
WIFI = re.compile(r"\bWiFi(?![A-Za-z0-9])")
LOWERCASE_ETHERNET = re.compile(r"(?<![-:])\bethernet\b")
ADAPTER_TYPE_TOKEN = '"WiFi"'
SOURCE_SUFFIXES = (".cpp", ".h")


def misspellings(root: Path) -> list[str]:
    """Every string literal under root's src/ and include/ with "WiFi" or "ethernet" in it."""
    found: list[str] = []
    for top in ("src", "include"):
        for path in sorted((root / top).rglob("*")):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            text = DIGIT_SEPARATOR.sub("_", path.read_text(encoding="utf-8", errors="replace"))
            for match in CODE.finditer(text):
                literal = match.group(0)
                if not literal.startswith('"'):
                    continue
                wifi = literal != ADAPTER_TYPE_TOKEN and WIFI.search(literal)
                if wifi or LOWERCASE_ETHERNET.search(literal):
                    line = text.count("\n", 0, match.start()) + 1
                    found.append(f"{path.relative_to(root).as_posix()}:{line}: {literal}")
    return found


ETHERNET = re.compile(r"\bEthernet\b")


def ethernet_in_profile_text(root: Path) -> list[str]:
    """Every string literal in the user-profile backup and restore sources that says "Ethernet"."""
    found: list[str] = []
    for path in sorted((root / "src").rglob("user_profile_*")):
        if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
            continue
        text = DIGIT_SEPARATOR.sub("_", path.read_text(encoding="utf-8", errors="replace"))
        for match in CODE.finditer(text):
            literal = match.group(0)
            if literal.startswith('"') and ETHERNET.search(literal):
                line = text.count("\n", 0, match.start()) + 1
                found.append(f"{path.relative_to(root).as_posix()}:{line}: {literal}")
    return found


# ---------------------------------------------------------------------------------------------
# US English. Everything S.A.K. shows or ships in English is US English (owner rule 2026-11-25);
# the 2026-12-05 audit found 398 British spellings in it ("cancelled" 288 times, "catalogue" in the
# AI chat's start error, "licence" in a workflow), and nothing caught them.
#
# What is read, the text a user, a technician or a support bundle sees:
#   - every string literal in src/ and include/, raw strings too, comments left out (log lines
#     count: technicians read the log and it goes into support bundles);
#   - every JSON string value (not key) in resources/flows/ and resources/ai/workflows/;
#   - the Workflows page's own scripts and page (resources/web/flows/);
#   - the AI chat page's English display catalog in the vendored chat UI bundle (CHAT_SCRIPT below):
#     its values, never its keys or its code;
#   - the AI's bundled skills and instructions, CHANGELOG.md and README.md, code left out.
# What is not wording: a one-word lowercase literal outside tr() is a value the program stores or
# sends ("cancelled" is a status the chat protocol carries), and a token joined to others by an
# underscore, a dot or a slash ("colour.surface", "catalogue_facts", "sak/ai_models_dev_catalogue.h")
# is a name. tr("cancelled") is wording: a translator and a user both read it.
# Names keep their own spelling ("Fibre Channel"), and so does a released changelog note's quote of
# what S.A.K. showed then: ALLOWED lists each one with its reason.
# Text the sweep has not reached yet is listed in user_text_spelling_baseline.txt. That list may
# shrink and may not grow, and a line nothing matches any more fails, so the commit that fixes a
# spelling deletes its line.
# ---------------------------------------------------------------------------------------------

_OUR_WORDS = (
    "colour", "behaviour", "favour", "honour", "neighbour", "flavour", "harbour", "labour", "humour",
    "rumour", "vapour", "armour", "endeavour", "odour", "rigour", "vigour", "savour", "splendour",
    "valour", "clamour", "tumour", "saviour", "parlour", "ardour", "candour", "fervour", "demeanour",
)
_OUR = (
    r"(?:multi|dis|un|mis|water)?(?:" + "|".join(_OUR_WORDS) + r")"
    r"(?:s|ed|ing|ings|ful|fully|less|able|ably|ite|ites|itism|al|ally|hood|hoods|ly|er|ers"
    r"|ise|ised|ises|ising|isation)?"
)
# Stems whose -ise, -ised, -ising, -isation and -iser forms are British (US: -ize, -ization).
_ISE_STEMS = (
    "recogn", "normal", "synthes", "optim", "sanit", "initial", "serial", "parenthes", "organ",
    "local", "summar", "raster", "capital", "token", "emphas", "author", "apolog", "synchron",
    "standard", "stabil", "parameter", "parametr", "memor", "homogen", "general", "custom",
    "central", "canonical", "real", "categor", "priorit", "util", "visual", "special", "final",
    "maxim", "minim", "random", "character", "virtual", "personal", "neutral", "penal", "critic",
    "jeopard", "hypothes", "harmon", "item", "digit", "equal", "formal", "internal", "material",
    "modern", "pressur", "privat", "quant", "regular", "sensit", "trivial", "vector", "winter",
    "anonym", "container", "linear", "binar", "theor", "modular", "contextual", "operational",
    "monet", "econom", "sympath", "global", "polar", "rational", "ideal", "energ", "symbol",
    "mobil", "immun", "steril", "fertil", "subsid", "scrutin", "public", "patron", "familiar",
    "marginal", "hospital", "national", "galvan", "accessor", "alphabet", "incentiv", "italic",
    "miniatur", "natural", "popular", "radical", "revital", "stigmat", "systemat", "monopol",
    "legitim", "dramat", "terror", "urban", "verbal", "victim", "western", "conceptual",
)
_ISE = (
    r"(?:un|re|de|non|over|under|pre|dis|mis|auto)?(?:" + "|".join(_ISE_STEMS) + r")"
    r"is(?:e|ed|es|ing|ation|ations|er|ers|able)"
)
_DOUBLED_L = (
    "level", "fuel", "total", "dial", "channel", "tunnel", "counsel", "quarrel", "panel", "pencil",
    "rival", "shovel", "unravel", "equal", "funnel", "bevel", "chisel", "duel", "parcel", "initial",
)
_OTHER = (
    r"(?:un|pre)?cancell(?:ed|ing)",
    r"(?:re)?catalogu(?:e|es|ed|ing)",
    r"(?:epi)?centr(?:e|es|ed)|centring|centrelines?|centrepieces?",
    r"grey(?:s|ed|ing|ish|er|est|scale)?",
    r"programmes?",
    r"(?:sub)?licences?|licenced",
    r"analys(?:e|ed|ing|er|ers)|paralys(?:e|ed|es|ing)",
    r"(?:un|re|mis)?labell(?:ed|ing)",
    r"modell(?:ed|ing|er|ers)",
    r"travell(?:ed|ing|er|ers)",
    r"signall(?:ed|ing)",
    r"marshall(?:ed|ing)",
    r"(?:" + "|".join(_DOUBLED_L) + r")l(?:ed|ing)",
    r"marvellous|jewellery|woollen",
    r"defences?|offences?|pretences?",
    r"judgements?|acknowledgements?",
    r"(?:kilo|milli|centi)?metres?|litres?|fibres?|theatres?|calibre|spectre|lustre|sombre|meagre",
    r"sabres?|manoeuvr(?:e|es|ed|ing)",
    r"enrolments?|fulfil(?:s|ment|ments)?|instalments?|skilful(?:ly)?|wilful(?:ly)?|distils?",
    r"whilst|amongst|learnt|spelt|artefacts?|aluminium|cheques?|tyres?|kerbs?",
    r"sceptic(?:s|al|ally|ism)?|mould(?:s|y|ed|ing)?|storeys|ploughs?|sulphur|cosy",
    r"practis(?:e|ed|es|ing)|aeroplanes?|ageing|enquir(?:y|ies|e|ed|es|ing)|anticlockwise|maths",
    r"connexion|specialit(?:y|ies)|draughts?|tranquillity",
)
BRITISH = re.compile(
    r"(?<![A-Za-z0-9_])(" + "|".join((_OUR, _ISE, *_OTHER)) + r")(?![A-Za-z0-9_])",
    re.IGNORECASE,
)

# Names and quotes keep their spelling. Each entry: (path, word, text the hit sits in, reason). An
# entry that no longer matches anything fails, so this list cannot outlive the text it excuses.
_RELEASED_QUOTE = ("a released note quoting what S.A.K. showed then; a quote keeps its spelling "
                   "(coordinator ruling, 2026-12-05)")
ALLOWED = (
    ("src/core/hardware_inventory_scanner.cpp", "fibre", "Fibre Channel",
     "the storage standard's own name, spelled so in the US too"),
    ("src/win32mcp/browser_contract.cpp", "grey", "Group color: grey,",
     "Chrome's tabGroups API names this color value grey; the browser accepts no other"),
    ("CHANGELOG.md", "cancelled", 'carries on with "cancelled"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelled", 'reads "Cancelled:"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelled", 'goes on with "cancelled"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelled", 'operation batch cancelled"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelling", '"Exit after cancelling"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelled", '"Flash cancelled"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelled", '"scan cancelled"', _RELEASED_QUOTE),
    ("CHANGELOG.md", "cancelled", 'says "Cancelled"', _RELEASED_QUOTE),
)
BASELINE = Path(__file__).resolve().with_name("user_text_spelling_baseline.txt")

_CPP_TOKENS = re.compile(
    r'//[^\n]*|/\*.*?\*/'
    r'|(?:u8|[uUL])?R"(?P<delim>[^()\\\s"]{0,16})\((?P<raw>.*?)\)(?P=delim)"'
    r'|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
    re.S,
)
_JS_TOKENS = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|`(?:\\.|[^`\\])*`',
    re.S,
)
_JSON_STRING = re.compile(r'"(?:\\.|[^"\\\n])*"')
_JSON_KEY_END = re.compile(r"\s*:")
_ESCAPE = re.compile(r"\\.")
_BLOCK_COMMENT = re.compile(r"/\*.*?\*/", re.S)
# The text before a literal that makes it tr()'s source text: tr("...", QT_TR_NOOP("..."), or the
# second argument of translate("context", "...") and QT_TRANSLATE_NOOP("context", "...").
_TRANSLATED = re.compile(
    r'(?:\b(?:tr|QT_TR_NOOP)\s*\(|\b(?:translate|QT_TRANSLATE_NOOP)\s*\(\s*"[^"\n]*"\s*,)\s*$'
)
_VENDORED_PARTS = {"third_party", "3rdparty", "external", "vendor"}

# The AI chat page is the vendored chat UI bundle (resources/web/chat/), and main.js holds its English
# as one object literal (on the script's second line in 0.18.2-sak.5): each key is a name the page
# looks its text up by, each value is text the page shows. Only the values are read, the catalog
# parsed as data rather than the script matched as text, so nothing else in main.js is read. Its
# keys, and every status, outcome and kind value, theme-role key, redaction literal and schema enum
# the page and the host exchange (the bundle's keep list: "cancelled" is a status the chat protocol
# carries) keep their spelling, and so does a {placeholder}'s name in a value.
CHAT_SCRIPT = "resources/web/chat/main.js"
# The catalog is the object literal, assigned to a name, made only of strings, objects and arrays,
# that holds at least this many strings: sak.5's holds 839, the next largest in main.js 45.
CATALOG_MIN_STRINGS = 300
_DATA_START = re.compile(r"=\s*\{")
_DATA_SPACE = re.compile(r"\s*")
_DATA_KEY = re.compile(r'\s*([A-Za-z_$][\w$]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|\d+)\s*:')
_DATA_STRING = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|`(?:\\.|[^`\\$])*`')
_DATA_PUNCTUATION = re.compile(r"\s*([,}\]])")
_PLACEHOLDER = re.compile(r"\{[A-Za-z_$][\w$]*\}")
# A catalog's strings, each with its key path.
Catalog = list[tuple[str, re.Match[str]]]


class Hit(NamedTuple):
    path: str
    line: int
    word: str
    context: str

    def key(self) -> tuple[str, str, str]:
        return (self.path, self.word, self.context)


def _is_wording(content: str, translated: bool) -> bool:
    """True for text a person reads; False for a stored or sent value such as "cancelled"."""
    stripped = content.strip()
    return (
        translated
        or bool(re.search(r"\s", content))
        or stripped[:1].isupper()
        or stripped.endswith((".", "!", "?"))
    )


def _joined(text: str, start: int, end: int) -> bool:
    """True when the word is part of a dotted or slashed name ("theme.colour", "a/colour/b")."""
    before = text[start - 2:start] if start >= 2 else ""
    after = text[end:end + 2]
    return (len(before) == 2 and before[1] in "./\\" and before[0].isalnum()) or (
        len(after) == 2 and after[0] in "./\\" and after[1].isalnum())


def _collapse(text: str) -> str:
    return " ".join(text.split())


def _line_of(text: str, position: int) -> int:
    return text.count("\n", 0, position) + 1


def _line_text(text: str, position: int) -> str:
    start = text.rfind("\n", 0, position) + 1
    end = text.find("\n", position)
    return _collapse(text[start:] if end < 0 else text[start:end])


def _words(path: str, text: str, scanned: str, offset: int, context: str | None,
           prose: bool = False) -> list[Hit]:
    """Every British word in scanned (which starts at offset in text), as hits in path.

    In a literal, a word joined to a name by a dot or a slash is part of that name; in prose
    ("write-back acknowledgement/bounds") a slash only separates words.
    """
    hits = []
    for match in BRITISH.finditer(scanned):
        if not prose and _joined(scanned, match.start(), match.end()):
            continue
        position = offset + match.start()
        hits.append(Hit(path, _line_of(text, position), match.group(1).lower(),
                        context if context is not None else _line_text(text, position)))
    return hits


def _cpp_hits(path: str, text: str) -> list[Hit]:
    text = DIGIT_SEPARATOR.sub("_", text)
    hits: list[Hit] = []
    for match in _CPP_TOKENS.finditer(text):
        token = match.group(0)
        if match.group("raw") is not None:
            raw = match.group("raw")
            # A raw string holds a style sheet or a script: its comments are not wording.
            scanned = _BLOCK_COMMENT.sub(_blank, raw)
            hits += _words(path, text, scanned, match.start("raw"), None)
        elif token.startswith('"'):
            content = token[1:-1]
            translated = bool(_TRANSLATED.search(text, max(0, match.start() - 80), match.start()))
            if _is_wording(content, translated):
                hits += _words(path, text, _ESCAPE.sub("  ", content), match.start() + 1,
                               _collapse(content))
    return hits


def _js_hits(path: str, text: str) -> list[Hit]:
    hits: list[Hit] = []
    for match in _JS_TOKENS.finditer(text):
        token = match.group(0)
        if token[0] in "\"'`" and _is_wording(token[1:-1], False):
            content = token[1:-1]
            context = _collapse(content) if "\n" not in content else None
            hits += _words(path, text, _ESCAPE.sub("  ", content), match.start() + 1, context)
    return hits


def _blank(match: re.Match[str]) -> str:
    """The match's text as spaces, its line breaks kept, so line numbers stay true."""
    return re.sub(r"[^\n]", " ", match.group(0))


def _data(text: str, i: int, path: str, strings: Catalog) -> int | None:
    """Where the data literal at text[i] ends: a string, or an object or an array of data literals.

    Each string goes into strings with its key path ("agentOutcomes.cancelled"). None when the
    literal holds anything else (a name, a number, a call), so code is never read as a catalog.
    """
    i = _DATA_SPACE.match(text, i).end()
    string = _DATA_STRING.match(text, i)
    if string:
        strings.append((path, string))
        return string.end()
    if text.startswith("{", i):
        return _data_items(text, i + 1, "}", path, strings)
    if text.startswith("[", i):
        return _data_items(text, i + 1, "]", path, strings)
    return None


def _data_items(text: str, i: int, closing: str, path: str, strings: Catalog) -> int | None:
    """Where an object's items (closing "}") or an array's (closing "]") end, from text[i]."""
    index = 0
    while True:
        mark = _DATA_PUNCTUATION.match(text, i)
        if mark and mark.group(1) == closing:
            return mark.end()
        name = str(index)
        if closing == "}":
            key = _DATA_KEY.match(text, i)
            if not key:
                return None
            name, i = key.group(1).strip("\"'"), key.end()
        end = _data(text, i, f"{path}.{name}" if path else name, strings)
        mark = _DATA_PUNCTUATION.match(text, end) if end is not None else None
        if not mark or mark.group(1) not in (",", closing):
            return None
        i = mark.end() if mark.group(1) == "," else end
        index += 1


def chat_catalogs(text: str, min_strings: int = CATALOG_MIN_STRINGS) -> list[Catalog]:
    """Each English display catalog in the chat script: its strings, each with its key path."""
    catalogs, resume = [], 0
    for start in _DATA_START.finditer(text):
        if start.start() < resume:
            continue
        strings: Catalog = []
        end = _data(text, start.end() - 1, "", strings)
        if end is not None:
            resume = end
            if len(strings) >= min_strings:
                catalogs.append(strings)
    return catalogs


def _chat_hits(path: str, text: str) -> list[Hit]:
    """Every British word in the chat page's display catalog: in its values, not in its keys."""
    hits: list[Hit] = []
    for catalog in chat_catalogs(text):
        for key, value in catalog:
            content = value.group(0)[1:-1]
            scanned = _PLACEHOLDER.sub(_blank, _ESCAPE.sub("  ", content))
            hits += _words(path, text, scanned, value.start() + 1, f"{key}: {_collapse(content)}",
                           prose=True)
    return hits


def _html_hits(path: str, text: str) -> list[Hit]:
    hits: list[Hit] = []
    text_only = re.sub(r"<!--.*?--!?>", _blank, text, flags=re.S)
    for script in re.finditer(r"(<script\b[^>]*>)(.*?)</script\b[^>]*>", text_only, re.S | re.I):
        hits += [h._replace(line=h.line + _line_of(text, script.start(2)) - 1)
                 for h in _js_hits(path, script.group(2))]
    text_only = re.sub(r"<(script|style)\b.*?</\1\b[^>]*>", _blank, text_only, flags=re.S | re.I)
    for tag in re.finditer(r"<[^>]*>", text_only):
        for value in re.finditer(r'"([^"]*)"|\'([^\']*)\'', tag.group(0)):
            content = value.group(1) if value.group(1) is not None else value.group(2)
            if _is_wording(content, False):
                hits += _words(path, text, content, tag.start() + value.start() + 1, _collapse(content))
    hits += _words(path, text, re.sub(r"<[^>]*>", _blank, text_only), 0, None, prose=True)
    return hits


def _json_hits(path: str, text: str) -> list[Hit]:
    hits: list[Hit] = []
    for match in _JSON_STRING.finditer(text):
        if _JSON_KEY_END.match(text, match.end()):
            continue
        value = json.loads(match.group(0))
        if isinstance(value, str) and _is_wording(value, False):
            hits += _words(path, text, _ESCAPE.sub("  ", match.group(0)[1:-1]), match.start() + 1,
                           _collapse(match.group(0)[1:-1]))
    return hits


def _markdown_hits(path: str, text: str) -> list[Hit]:
    prose = re.sub(r"^[ \t]*(```|~~~).*?^[ \t]*\1[^\n]*$", _blank, text, flags=re.S | re.M)
    prose = re.sub(r"`[^`\n]*`", _blank, prose)
    return _words(path, text, prose, 0, None, prose=True)


def _shipped_text(root: Path) -> list[tuple[str, Path]]:
    """(reader, file) for every file whose English S.A.K. shows or ships."""
    files: list[tuple[str, Path]] = []
    for top in ("src", "include"):
        for path in sorted((root / top).rglob("*")):
            if path.suffix in SOURCE_SUFFIXES and path.is_file() and not (
                    _VENDORED_PARTS & set(path.relative_to(root).parts[:-1])):
                files.append(("cpp", path))
    for top in ("resources/flows", "resources/ai/workflows"):
        files += [("json", p) for p in sorted((root / top).rglob("*.json")) if p.is_file()]
    for path in sorted((root / "resources/web/flows").rglob("*")):
        if path.suffix in (".js", ".mjs"):
            files.append(("js", path))
        elif path.suffix == ".html":
            files.append(("html", path))
    if (root / CHAT_SCRIPT).is_file():
        files.append(("chat", root / CHAT_SCRIPT))
    for top in ("resources/ai/skills", "resources/ai/instructions"):
        files += [("md", p) for p in sorted((root / top).glob("*.md"))]
    files += [("md", root / name) for name in ("CHANGELOG.md", "README.md") if (root / name).is_file()]
    return files


_READERS = {"cpp": _cpp_hits, "js": _js_hits, "html": _html_hits, "json": _json_hits,
            "chat": _chat_hits, "md": _markdown_hits}


def british_text(root: Path, allowed=ALLOWED) -> tuple[list[Hit], list[str]]:
    """Every British spelling in what S.A.K. shows, and every ALLOWED entry that matched nothing."""
    hits: list[Hit] = []
    for reader, path in _shipped_text(root):
        text = path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
        hits += _READERS[reader](path.relative_to(root).as_posix(), text)
    kept, used = [], set()
    for hit in hits:
        excused = [i for i, (path, word, within, _) in enumerate(allowed)
                   if hit.path == path and hit.word == word and within in hit.context]
        used.update(excused)
        if not excused:
            kept.append(hit)
    stale = [f"ALLOWED entry no longer matches anything: {entry[:3]}"
             for i, entry in enumerate(allowed) if i not in used]
    return kept, stale


def read_baseline(path: Path) -> list[tuple[int, tuple[str, str, str]]]:
    entries = []
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        if line.strip() and not line.startswith("#"):
            fields = line.split("\t")
            if len(fields) != 3:
                raise ValueError(f"{path.name}:{number}: expected path<TAB>word<TAB>text: {line!r}")
            entries.append((number, (fields[0], fields[1], fields[2])))
    return entries


def compare_with_baseline(hits: list[Hit], entries: list[tuple[int, tuple[str, str, str]]]) -> list[str]:
    """Each hit the baseline does not list, and each baseline line no hit matches."""
    waiting = collections.defaultdict(list)
    for number, key in entries:
        waiting[key].append(number)
    problems = []
    for hit in hits:
        if waiting[hit.key()]:
            waiting[hit.key()].pop(0)
        else:
            problems.append(
                f"{hit.path}:{hit.line}: British spelling \"{hit.word}\" in text S.A.K. shows: write "
                f"US English (a name keeps its spelling: add it to ALLOWED with its reason): {hit.context}")
    for numbers in waiting.values():
        problems += [f"{BASELINE.name}:{n}: nothing matches this line any more: delete it"
                     for n in numbers]
    return problems


def baseline_text(hits: list[Hit]) -> str:
    header = (
        "# British spellings in text S.A.K. shows that the US English sweep has not reached yet.\n"
        "# Read by tests/unit/test_user_text_spelling.py. One hit per line: path, word and the\n"
        "# literal, value or line it sits in, separated by tabs, whitespace collapsed.\n"
        "# This list may shrink and may not grow. The commit that fixes a spelling deletes its line;\n"
        "# a line nothing matches fails the test. Never add a line: write US English instead.\n"
    )
    return header + "".join("\t".join(h.key()) + "\n" for h in sorted(hits, key=Hit.key))


class UserTextSpellingTests(unittest.TestCase):
    def scan(self, source: str) -> list[str]:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "src").mkdir()
            (root / "src" / "panel.cpp").write_text(source, encoding="utf-8")
            return misspellings(root)

    def test_wifi_in_a_message_is_named(self) -> None:
        found = self.scan('void f() {\n    status(tr("Scanning WiFi networks..."));\n}\n')
        self.assertEqual(len(found), 1)
        self.assertTrue(found[0].startswith("src/panel.cpp:2:"), found[0])

    def test_lowercase_ethernet_is_named(self) -> None:
        self.assertEqual(len(self.scan('auto x = tr("Scanning ethernet adapters...");\n')), 1)

    def test_wifi_in_a_file_name_is_named(self) -> None:
        found = self.scan('Page p{.name = QStringLiteral("WiFi_Settings")};\n')
        self.assertEqual(len(found), 1, found)

    def test_the_adapter_type_token_is_data(self) -> None:
        self.assertEqual(self.scan('bool w = type == QStringLiteral("WiFi");\n'), [])

    def test_a_settings_address_is_not_wording(self) -> None:
        self.assertEqual(self.scan('auto x = QStringLiteral("ms-settings:network-ethernet");\n'), [])

    def test_the_right_spellings_pass(self) -> None:
        self.assertEqual(self.scan('auto x = tr("Wi-Fi and Ethernet adapters");\n'), [])

    def test_a_comment_and_an_identifier_are_not_wording(self) -> None:
        self.assertEqual(self.scan('// "WiFi" in a comment\nvoid createWiFiTab();\n'), [])

    def test_this_tree_has_none(self) -> None:
        found = misspellings(REPO)
        self.assertEqual(found, [], "\n".join(found))

    def test_profile_backup_text_says_network_adapters(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "src" / "gui").mkdir(parents=True)
            (root / "src" / "gui" / "user_profile_restore_wizard_pages.cpp").write_text(
                'auto x = tr("* Ethernet adapters (%1): settings changed");\n', encoding="utf-8")
            (root / "src" / "gui" / "network_panel.cpp").write_text(
                'auto y = tr("Ethernet");\n', encoding="utf-8")
            found = ethernet_in_profile_text(root)
        self.assertEqual(len(found), 1, found)
        self.assertTrue(found[0].startswith("src/gui/user_profile_restore_wizard_pages.cpp:1:"))

    def test_this_trees_profile_backup_has_none(self) -> None:
        found = ethernet_in_profile_text(REPO)
        self.assertEqual(found, [], "\n".join(found))


class UsEnglishTextTests(unittest.TestCase):
    """The US English gate, on planted trees first, then on this tree against its baseline."""

    def plant(self, files: dict[str, str], allowed=()) -> tuple[list[Hit], list[str]]:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name, text in files.items():
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text(text, encoding="utf-8")
            return british_text(root, allowed)

    def words(self, files: dict[str, str]) -> list[str]:
        return [f"{hit.path}:{hit.line}:{hit.word}" for hit in self.plant(files)[0]]

    def test_a_british_word_in_tr_is_named(self) -> None:
        found = self.words({"src/panel.cpp": 'void f() {\n    status(tr("Search cancelled"));\n}\n'})
        self.assertEqual(found, ["src/panel.cpp:2:cancelled"])

    def test_a_lowercase_tr_word_is_named(self) -> None:
        self.assertEqual(self.words({"src/panel.cpp": 'auto s = tr("cancelled");\n'}),
                         ["src/panel.cpp:1:cancelled"])

    def test_a_lowercase_data_token_is_not_wording(self) -> None:
        self.assertEqual(self.words({"src/run.cpp": 'auto s = QStringLiteral("cancelled");\n'}), [])

    def test_a_joined_name_is_not_wording(self) -> None:
        source = ('#include "sak/ai/ai_models_dev_catalogue.h"\n'
                  'role("colour.surface"); row.value(QStringLiteral("catalogue_facts"));\n'
                  'token.cancel(QStringLiteral("user_cancelled"));\n'
                  'auto p = QStringLiteral("Read the theme.colour.text key");\n')
        self.assertEqual(self.words({"src/theme.cpp": source}), [])

    def test_a_comment_and_an_identifier_are_not_wording(self) -> None:
        source = '// the "cancelled" state, in grey\nvoid setColour(); bool m_cancelled = false;\n'
        self.assertEqual(self.words({"include/sak/theme.h": source}), [])

    def test_a_capitalized_word_and_a_sentence_are_wording(self) -> None:
        source = ('auto a = QStringLiteral("Cancelled");\nauto b = QStringLiteral("cancelled.");\n'
                  'logInfo("smartctl cancelled for drive {}", n);\n')
        self.assertEqual(self.words({"src/core/x.cpp": source}),
                         ["src/core/x.cpp:1:cancelled", "src/core/x.cpp:2:cancelled",
                          "src/core/x.cpp:3:cancelled"])

    def test_a_fragment_with_a_space_is_wording(self) -> None:
        source = 'return QStringLiteral(" (cancelled)");\nsummary += tr(", %1 cancelled");\n'
        self.assertEqual(self.words({"src/ai/r.cpp": source}),
                         ["src/ai/r.cpp:1:cancelled", "src/ai/r.cpp:2:cancelled"])

    def test_a_raw_string_is_read_and_its_comments_are_not(self) -> None:
        source = ('auto s = QStringLiteral(R"(\n/* the grey band */\nQLabel { color: #888; }\n'
                  'Shown in grey when off\n)");\n')
        self.assertEqual(self.words({"include/sak/style.h": source}), ["include/sak/style.h:4:grey"])

    def test_vendored_code_is_not_read(self) -> None:
        self.assertEqual(self.words({"src/third_party/lib/x.cpp": 'auto s = "Colour key";\n'}), [])

    def test_a_flow_value_is_named_and_a_key_or_an_id_is_not(self) -> None:
        flow = ('{\n "id": "licence-status",\n "colour": "blue",\n'
                ' "title": "Read the Windows licence status"\n}\n')
        self.assertEqual(self.words({"resources/flows/store/flows/a.json": flow}),
                         ["resources/flows/store/flows/a.json:4:licence"])

    def test_a_workflow_prompt_is_named(self) -> None:
        workflow = '{"steps": [{"prompt": "Claims are labelled unverified."}]}\n'
        self.assertEqual(self.words({"resources/ai/workflows/w.json": workflow}),
                         ["resources/ai/workflows/w.json:1:labelled"])

    def test_a_page_string_is_named_and_a_comment_is_not(self) -> None:
        script = "// a cancelled run\nif (reply.code !== 'cancelled') { show('Run cancelled'); }\n"
        page = '<!-- grey -->\n<button title="Pick a colour">Colour</button>\n'
        self.assertEqual(self.words({"resources/web/flows/run.js": script,
                                     "resources/web/flows/index.html": page}),
                         ["resources/web/flows/index.html:2:colour",
                          "resources/web/flows/index.html:2:colour",
                          "resources/web/flows/run.js:2:cancelled"])

    def test_an_end_tag_with_a_space_still_ends_its_script(self) -> None:
        # A browser ends the element at "</script >" and a comment at "--!>" too.
        page = ("<!-- a > grey --!>\n"
                "<script>const colour = 1; show('Run cancelled');</script >\n"
                "<style>.colour { color: red }</style\t>\n"
                "<p>Centre</p>\n")
        self.assertEqual(self.words({"resources/web/flows/index.html": page}),
                         ["resources/web/flows/index.html:2:cancelled",
                          "resources/web/flows/index.html:4:centre"])

    def test_a_chat_catalog_value_is_named_and_its_keys_and_the_code_are_not(self) -> None:
        tips = ",".join(f'tip{n}:"Tip {n}"' for n in range(CATALOG_MIN_STRINGS))
        script = ('if(e.status==="cancelled")t("Colour");var c={colour:"grey"};\n'
                  f'var a,b=x(()=>{{a={{{tips},agentOutcomes:{{cancelled:"Cancelled",failed:"Failed"}},'
                  'pick:"Pick a {colour}",steps:["Centre the view"],"paid:x":"Labelled"}});\n'
                  f'var d={{{tips},run:go(),note:"Colour"}};\n')
        hits, _ = self.plant({CHAT_SCRIPT: script})
        self.assertEqual([f"{hit.path}:{hit.line}:{hit.word}: {hit.context}" for hit in hits],
                         [f"{CHAT_SCRIPT}:2:cancelled: agentOutcomes.cancelled: Cancelled",
                          f"{CHAT_SCRIPT}:2:centre: steps.0: Centre the view",
                          f"{CHAT_SCRIPT}:2:labelled: paid:x: Labelled"])

    def test_changelog_prose_is_named_and_code_is_not(self) -> None:
        changelog = ("# Changelog\n\n- The key `colour.surface` stays.\n\n```\ncancelled\n```\n"
                     "- A cancelled scan says so, and write-back acknowledgement/bounds too.\n")
        self.assertEqual(self.words({"CHANGELOG.md": changelog}),
                         ["CHANGELOG.md:8:cancelled", "CHANGELOG.md:8:acknowledgement"])

    def test_distil_is_named_and_distilled_is_not(self) -> None:
        # US English writes "distill" and "distills"; "distilled" and "distilling" are the same in both.
        source = ('auto a = tr("Distil this conversation into a brief");\n'
                  'auto b = tr("It distils the run: distilled, distilling");\n')
        self.assertEqual(self.words({"src/ai/handoff.cpp": source}),
                         ["src/ai/handoff.cpp:1:distil", "src/ai/handoff.cpp:2:distils"])

    def test_us_spellings_pass(self) -> None:
        source = ('auto s = tr("Canceled, color, catalog, gray, license, center, behavior, judgment, '
                  'acknowledgment, analyses, cancellation, organization, labeled, EndeavourOS");\n')
        self.assertEqual(self.words({"src/ok.cpp": source}), [])

    def test_an_allowed_name_passes_and_a_stale_allowance_is_named(self) -> None:
        source = 'auto s = QStringLiteral("Fibre Channel");\n'
        allowed = (("src/hw.cpp", "fibre", "Fibre Channel", "a name"),
                   ("src/hw.cpp", "grey", "Group color: grey,", "an API value"))
        hits, stale = self.plant({"src/hw.cpp": source}, allowed)
        self.assertEqual(hits, [])
        self.assertEqual(len(stale), 1, stale)
        self.assertIn("grey", stale[0])

    def test_a_baselined_hit_passes_and_a_second_copy_is_named(self) -> None:
        hits, _ = self.plant({"src/a.cpp": 'auto a = tr("Scan cancelled");\nauto b = tr("Scan cancelled");\n'})
        entries = [(6, ("src/a.cpp", "cancelled", "Scan cancelled"))]
        problems = compare_with_baseline(hits, entries)
        self.assertEqual(len(problems), 1, problems)
        self.assertTrue(problems[0].startswith("src/a.cpp:2:"), problems[0])

    def test_a_stale_baseline_line_is_named(self) -> None:
        entries = [(9, ("src/a.cpp", "cancelled", "Scan cancelled"))]
        self.assertEqual(compare_with_baseline([], entries),
                         [f"{BASELINE.name}:9: nothing matches this line any more: delete it"])

    def test_this_tree_adds_no_british_text(self) -> None:
        hits, stale = british_text(REPO)
        self.assertGreater(len(_shipped_text(REPO)), 1000, "the gate found almost nothing to read")
        problems = stale + compare_with_baseline(hits, read_baseline(BASELINE))
        self.assertEqual(problems, [], "\n".join(problems))

    def test_this_trees_chat_catalog_is_read(self) -> None:
        catalogs = chat_catalogs((REPO / CHAT_SCRIPT).read_text(encoding="utf-8"))
        self.assertTrue(catalogs, f"no English display catalog found in {CHAT_SCRIPT}: the bundle "
                                  "changed its layout, so teach this gate the new one")


if __name__ == "__main__":
    if sys.argv[1:] == ["--print-baseline"]:
        # The baseline as this tree stands: for the US English sweep's own commits only. Bytes, so a
        # redirect on Windows still writes the LF file the repository keeps.
        sys.stdout.buffer.write(baseline_text(british_text(REPO)[0]).encode("utf-8"))
        sys.exit(0)
    unittest.main()
