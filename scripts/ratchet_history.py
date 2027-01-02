# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""The committed version of a ratchet baseline that the current one must not weaken.

The clang-tidy baseline, the coverage ledger and the mutation-sweep baseline each move one way:
findings and survivors only leave, coverage only rises. Their update commands enforce that, but a
hand edit could raise a baseline and the gate would then pass against it. Each tool's check
therefore also compares the baseline it reads with the one it replaced:

  * with a base ref (T2: the pull request's base or the commit the push moved from), the
    baseline at that ref;
  * with an uncommitted edit to the baseline, the committed version it changes;
  * otherwise the version before the last commit that changed the file, so a nightly checks the
    newest change to it.

A baseline that did not exist there has nothing to weaken. A checkout without that history (a
shallow clone) cannot answer, and that is an error, never a pass.
"""

from __future__ import annotations

import subprocess
from pathlib import Path


class HistoryError(Exception):
    """git cannot say what the previous baseline was."""


def _git(root: Path, *args: str) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(["git", *args], cwd=root, capture_output=True, text=True,
                              check=False, encoding="utf-8", errors="replace")
    except OSError as error:
        raise HistoryError(f"git is not available: {error}") from error


def _differs_from_head(path: Path, root: Path, relative: str) -> bool:
    committed = _git(root, "show", f"HEAD:{relative}")
    if committed.returncode != 0:
        return True
    try:
        current = path.read_bytes().replace(b"\r\n", b"\n").decode("utf-8", errors="replace")
    except OSError as error:
        raise HistoryError(f"cannot read {path}: {error}") from error
    return current != committed.stdout.replace("\r\n", "\n")


def previous_text(path: Path, root: Path, base_ref: str = "") -> str | None:
    """The baseline's text before the change under test, or None when it did not exist."""
    try:
        relative = path.resolve().relative_to(root.resolve()).as_posix()
    except ValueError as error:
        raise HistoryError(f"{path} is not inside the checkout {root}") from error
    if base_ref:
        revision = base_ref
    elif _differs_from_head(path, root, relative):
        # An uncommitted edit is judged against the committed baseline it changes.
        revision = "HEAD"
    else:
        shallow = _git(root, "rev-parse", "--is-shallow-repository")
        if shallow.returncode != 0:
            raise HistoryError(f"not a git checkout: {shallow.stderr.strip()}")
        if shallow.stdout.strip() == "true":
            raise HistoryError("a shallow clone cannot show the previous baseline; fetch the "
                               "history (actions/checkout fetch-depth: 0)")
        last = _git(root, "log", "-1", "--format=%H", "--", relative)
        if last.returncode != 0:
            raise HistoryError(f"git log failed: {last.stderr.strip()}")
        if not last.stdout.strip():
            return None
        revision = last.stdout.strip() + "^"
        if _git(root, "rev-parse", "--verify", "--quiet", revision).returncode != 0:
            return None
    shown = _git(root, "show", f"{revision}:{relative}")
    if shown.returncode == 0:
        return shown.stdout
    exists = _git(root, "cat-file", "-e", f"{revision}^{{commit}}")
    if exists.returncode != 0:
        raise HistoryError(f"{revision} is not a commit in this clone")
    return None
