# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Writes resources/flows/builtin-manifest.json: the SHA-256 pin of every built-in workflow and part
compiled into the program, and of every command its steps run. The one generator of that file;
nothing of it is edited by hand.

The assistant's policy engine trusts a built-in step only when the step's command is one this
manifest pins and the manifest is the one the build pinned (CMake reads SAK_BUILTIN_FLOW_MANIFEST
beside sak_ai_core). The program's side is include/sak/flow/flow_builtin_manifest.h, and
test_flow_builtin_manifest checks the bytes compiled in against this file.

What is hashed, so the program and this script agree on every checkout:
  - a document: its file's bytes with each CRLF read as LF (a checkout may convert line endings;
    the JSON is the same either way);
  - a command: the UTF-8 bytes of the step's "command" argument exactly as the JSON string holds
    it, before any ${input} is filled in (the template the author wrote and S.A.K. ships).
Only steps whose action carries a string "command" argument are listed; a step that runs no
command text (a package, download or app action) has nothing for the engine to pin. A workflow's
steps are its nodes, by node id; a part is itself one step, listed with an empty node id.

The manifest: format 1, hash "sha256", documents [{collection, id, sha256, steps [{node, tool,
command_sha256, fills_inputs}]}] sorted by collection then id, each document's steps in file
order. fills_inputs is true when the command holds a ${...} reference.

Usage:
  builtin_flow_manifest.py [--root resources/flows]           write
  builtin_flow_manifest.py [--root resources/flows] --check   compare
--check writes nothing and exits 1 naming what differs from what the generator writes.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys

FORMAT = 1
MANIFEST_NAME = "builtin-manifest.json"
COLLECTIONS = ("flows", "parts")
REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_ROOT = REPO_ROOT / "resources" / "flows"


class ManifestError(Exception):
    """A built-in the generator cannot pin."""


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def document_bytes(path: Path) -> bytes:
    """A document's bytes as the program hashes them: CRLF read as LF."""
    return path.read_bytes().replace(b"\r\n", b"\n")


def step_nodes(path: Path, collection: str, document: object) -> list[object]:
    """A workflow's steps are its nodes; a part is itself one step (its node id is empty)."""
    if not isinstance(document, dict):
        raise ManifestError(f"{path}: not a JSON object")
    if collection == "parts":
        return [dict(document, id="")]
    nodes = document.get("nodes", [])
    if not isinstance(nodes, list):
        raise ManifestError(f"{path}: nodes is not a list")
    return nodes


def command_steps(path: Path, collection: str, document: object) -> list[dict[str, object]]:
    steps: list[dict[str, object]] = []
    for node in step_nodes(path, collection, document):
        if not isinstance(node, dict):
            raise ManifestError(f"{path}: a node is not an object")
        action = node.get("action")
        if not isinstance(action, dict):
            continue
        args = action.get("args")
        command = args.get("command") if isinstance(args, dict) else None
        if not isinstance(command, str):
            continue
        node_id = node.get("id")
        tool = action.get("tool")
        if not isinstance(node_id, str) or (collection == "flows" and not node_id):
            raise ManifestError(f"{path}: a step with a command has no id")
        if not isinstance(tool, str) or not tool:
            raise ManifestError(f"{path}: a step with a command has no tool")
        steps.append({
            "node": node_id,
            "tool": tool,
            "command_sha256": sha256_hex(command.encode("utf-8")),
            "fills_inputs": "${" in command,
        })
    return steps


def build_manifest(root: Path) -> dict[str, object]:
    store = root / "store"
    documents: list[dict[str, object]] = []
    for collection in COLLECTIONS:
        folder = store / collection
        if not folder.is_dir():
            raise ManifestError(f"{folder}: no such folder")
        for path in sorted(folder.glob("*.json"), key=lambda p: p.name):
            data = document_bytes(path)
            try:
                document = json.loads(data.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError) as error:
                raise ManifestError(f"{path}: {error}") from error
            documents.append({
                "collection": collection,
                "id": path.stem,
                "sha256": sha256_hex(data),
                "steps": command_steps(path, collection, document),
            })
    if not documents:
        raise ManifestError(f"{store}: no built-in documents")
    return {"format": FORMAT, "hash": "sha256", "documents": documents}


def render(manifest: dict[str, object]) -> bytes:
    return (json.dumps(manifest, indent=1, ensure_ascii=True) + "\n").encode("ascii")


def check(root: Path, wanted: bytes) -> list[str]:
    target = root / MANIFEST_NAME
    if not target.is_file():
        return [f"{target}: missing"]
    if target.read_bytes().replace(b"\r\n", b"\n") == wanted:
        return []
    problems = [f"{target}: differs from what the generator writes"]
    try:
        have = json.loads(target.read_text(encoding="utf-8"))
        want = json.loads(wanted.decode("ascii"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return problems
    have_docs = {(d.get("collection"), d.get("id")): d for d in have.get("documents", [])
                 if isinstance(d, dict)}
    want_docs = {(d["collection"], d["id"]): d for d in want["documents"]}
    for key in sorted(want_docs.keys() | have_docs.keys(), key=str):
        name = f"{key[0]}/{key[1]}"
        if key not in have_docs:
            problems.append(f"  {name}: not pinned")
        elif key not in want_docs:
            problems.append(f"  {name}: pinned but not a built-in")
        elif have_docs[key] != want_docs[key]:
            problems.append(f"  {name}: pin is stale")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", type=Path, default=DEFAULT_ROOT)
    parser.add_argument("--check", action="store_true")
    options = parser.parse_args(argv)
    try:
        wanted = render(build_manifest(options.root))
    except ManifestError as error:
        print(f"builtin_flow_manifest: {error}", file=sys.stderr)
        return 1
    if options.check:
        problems = check(options.root, wanted)
        for problem in problems:
            print(problem, file=sys.stderr)
        if problems:
            print("Run scripts/builtin_flow_manifest.py to write the manifest again.",
                  file=sys.stderr)
            return 1
        print(f"builtin_flow_manifest: {options.root / MANIFEST_NAME} is current")
        return 0
    (options.root / MANIFEST_NAME).write_bytes(wanted)
    print(f"builtin_flow_manifest: wrote {options.root / MANIFEST_NAME}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
