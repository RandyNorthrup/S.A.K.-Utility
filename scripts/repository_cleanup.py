#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""What this repository no longer needs on GitHub Actions, and deleting it.

.github/workflows/cleanup.yml runs this every hour. Every rule lives here, so the workflow, a
person running it by hand and tests/unit/test_repository_cleanup.py all decide the same way:

  python scripts/repository_cleanup.py prune --dry-run         list what would go, delete nothing
  python scripts/repository_cleanup.py prune                   delete runs, artifacts and caches
  python scripts/repository_cleanup.py branches --plan JSON    delete the stale branches prune named

With --dry-run it makes read-only calls only: GET requests through gh, git ls-remote, and one
commit-only git fetch into a temporary bare repository.

RUNS. Kept, whatever else holds (the first rule that matches is the reason given):
  - a run still going (queued, waiting, in progress);
  - a Release run: release.yml, or build-release.yml, the release workflow before it;
  - a run a commit message cites (CITATIONS below): lane proof evidence;
  - a run still holding an unexpired base build (base-build-tar or web-build-tar): a later lane
    proof run of the same tree may be reusing it (-ReuseBase), and deleting the run deletes it;
  - a lane proof run on a wip/0.10.0/ciproof/runner-<n> ref, under 30 days old;
  - a nightly run under 14 days old;
  - a run on a wip/0.10.0 snapshot branch that still exists, or that ended under 3 days ago: the
    lane may still be collecting it.
Deleted, of the rest:
  - a canceled run;
  - a superseded run: a newer run of the same workflow for the same pull request, or for the
    same branch and event, has completed and was not canceled. A newer run that is still going
    replaces nothing yet, so a branch never loses its last result to a run that may not finish;
  - a run whose branch, tag or pull request is gone (deleted, merged or closed).
Everything else is kept: the newest run of each workflow on main, dev, v094-integration, each
open pull request, and any other branch or tag that still exists.

CITATIONS. Commit messages cite lane proof runs as a URL (.../actions/runs/<id>) and, as often,
as a bare id ("run 46103012549", "runs 46306841657, 46312352973"). Every number of 8 or more
digits in a commit message reachable from main, dev, v094-integration or a branch named v0100-*
or h*-* that is the id of a listed run protects that run: a stray number can only keep a run,
never delete one. The messages come from ONE fetch of those refs with --filter=tree:0 into a
temporary bare repository, which downloads commit objects only (no trees, no blobs): the whole
history of every such ref on the remote was about 2 MB and a second in 2026-11. Only refs that
exist on the remote can be read; --cite-repo adds a local clone's refs for a hand run.

ARTIFACTS. An artifact of a run deleted here goes with its run. Deleted on their own: an
expired artifact the API still lists (its files are already gone), unless its run is a Release
run, and an orphaned artifact, whose run no longer exists; that run is asked for once more right
before its artifact goes. Artifacts are listed before runs, so a run that starts in between
cannot make its artifacts look orphaned.

CACHES. Deleted when the ref it was made on is gone: a branch that no longer exists, a pull
request that is closed (refs/pull/<n>/...), a tag that no longer exists. Never main's or a runner
ref's, and never a ref of any other shape. The branch list is read again right before the first
cache delete.

BRANCHES (the rules of the lane proof kit's housekeeping.ps1). Only refs/heads/wip/0.10.0/*, never
wip/0.10.0/ciproof/runner-<n>. A branch is deleted only when it is a kit snapshot (named
wip/0.10.0/<lane>/<9 hex of the tree>, its tip "<lane> lane proof snapshot of tree <tree>" with
that tree and one parent), no run of it is queued or in progress, and its last run ended more
than 12 hours ago. Its runs are the runs on that branch and the kit's runs titled
"proof <lane> <tree> ...". A snapshot no run has used yet, and anything that is not a kit
snapshot, is reported and kept. The workflow's second job, the only one whose token may delete
a branch, reads everything again and deletes a planned branch only if it still points at the
planned commit and is still stale.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from collections import Counter
from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from pathlib import Path, PurePosixPath
from typing import Callable, Iterable

DEFAULT_REPO = "RandyNorthrup/S.A.K.-Utility"

RELEASE_WORKFLOWS = frozenset({"release.yml", "build-release.yml"})
NIGHTLY_WORKFLOW = "nightly.yml"
PROTECTED_BRANCHES = frozenset({"main", "dev", "v094-integration"})
CITING_BRANCH = re.compile(r"^(main|dev|v094-integration|v0100-.+|h[^/]*-.+)$")
RUNNER_BRANCH = re.compile(r"^wip/0\.10\.0/ciproof/runner-\d+$")
WIP_PREFIX = "wip/0.10.0/"
BASE_BUILD_ARTIFACTS = frozenset({"base-build-tar", "web-build-tar"})
SNAPSHOT_BRANCH = re.compile(r"^wip/0\.10\.0/([a-z0-9][a-z0-9-]{0,30})/([0-9a-f]{9})$")
CITED_NUMBER = re.compile(r"(?<![0-9])[0-9]{8,20}(?![0-9])")
PR_EVENTS = frozenset({"pull_request", "pull_request_target"})
BRANCH_EVENTS = frozenset({"push", "schedule", "workflow_dispatch", "dynamic"})

RUNNER_KEEP = timedelta(days=30)
NIGHTLY_KEEP = timedelta(days=14)
SNAPSHOT_RUN_KEEP = timedelta(days=3)
BRANCH_IDLE = timedelta(hours=12)

KEEP_RUNNING = "still going"
KEEP_RELEASE = "a Release run"
KEEP_CITED = "cited by a commit message (lane proof evidence)"
KEEP_BASE_BUILD = "holds a base build a lane proof run may reuse"
KEEP_RUNNER = "a lane proof run on a runner ref, under 30 days old"
KEEP_NIGHTLY = "a nightly run under 14 days old"
KEEP_SNAPSHOT = "its wip/0.10.0 branch exists or ended under 3 days ago"
KEEP_NEWEST = "the newest run of its workflow on main, dev, v094-integration or an open pull request"
KEEP_BRANCH = "the newest run of its workflow on a branch that exists"
KEEP_TAG = "the newest run of its workflow on a tag that exists"
DELETE_CANCELLED = "cancelled"
DELETE_SUPERSEDED = "superseded by a newer completed run of its workflow"
DELETE_GONE = "its branch, tag or pull request is gone"
DELETE_SNAPSHOT = "its wip/0.10.0 snapshot branch is gone and it ended over 3 days ago, uncited"

KEEP_ARTIFACT = "its run is kept and it has not expired"
KEEP_RELEASE_ARTIFACT = "expired, but a Release run's"
KEEP_ORPHAN_UNSURE = "its run is not listed, but asking for the run did not answer 404"
WITH_RUN = "goes with its run"
DELETE_EXPIRED = "expired, still listed"
DELETE_ORPHAN = "orphaned: its run no longer exists"

KEEP_CACHE_MAIN = "main's"
KEEP_CACHE_RUNNER = "a runner ref's"
KEEP_CACHE_LIVE = "its ref exists"
KEEP_CACHE_OTHER = "a ref of another shape"
DELETE_CACHE_BRANCH = "its branch is gone"
DELETE_CACHE_PR = "its pull request is closed"
DELETE_CACHE_TAG = "its tag is gone"

KEEP_RUNNER_BRANCH = "a runner branch"
KEEP_NOT_KIT = "not a kit snapshot"
KEEP_IN_USE = "a run of it is still going"
KEEP_UNRUN = "no run has used it yet"
KEEP_RECENT = "its last run ended under 12 hours ago"
DELETE_STALE = "stale: idle, last run ended over 12 hours ago"


def parse_time(text: str) -> datetime:
    return datetime.fromisoformat(text.replace("Z", "+00:00"))


@dataclass(frozen=True)
class Run:
    id: int
    workflow_id: int
    path: str
    head_branch: str
    head_repo: str
    event: str
    status: str
    conclusion: str
    created_at: datetime
    updated_at: datetime
    display_title: str = ""
    pr_numbers: tuple[str, ...] = ()

    @staticmethod
    def from_api(item: dict) -> "Run":
        return Run(
            id=int(item["id"]), workflow_id=int(item["workflow_id"]), path=item.get("path") or "",
            head_branch=item.get("head_branch") or "",
            head_repo=(item.get("head_repository") or {}).get("full_name") or "",
            event=item.get("event") or "", status=item.get("status") or "",
            conclusion=item.get("conclusion") or "", created_at=parse_time(item["created_at"]),
            updated_at=parse_time(item["updated_at"]), display_title=item.get("display_title") or "",
            pr_numbers=tuple(str(pr["number"]) for pr in item.get("pull_requests") or []))

    @property
    def workflow_file(self) -> str:
        return PurePosixPath(self.path.split("@", 1)[0]).name

    @property
    def label(self) -> str:
        return (f"{self.id} {self.workflow_file} {self.head_branch or '-'} {self.event} "
                f"{self.conclusion or self.status} {self.created_at:%Y-%m-%d %H:%M}")


@dataclass(frozen=True)
class Artifact:
    id: int
    name: str
    size: int
    expired: bool
    run_id: int | None
    created_at: datetime

    @staticmethod
    def from_api(item: dict) -> "Artifact":
        run = item.get("workflow_run") or {}
        return Artifact(int(item["id"]), item.get("name") or "", int(item.get("size_in_bytes") or 0),
                        bool(item.get("expired")), int(run["id"]) if run.get("id") else None,
                        parse_time(item["created_at"]))


@dataclass(frozen=True)
class Cache:
    id: int
    ref: str
    key: str
    size: int

    @staticmethod
    def from_api(item: dict) -> "Cache":
        return Cache(int(item["id"]), item.get("ref") or "", item.get("key") or "",
                     int(item.get("size_in_bytes") or 0))


@dataclass(frozen=True)
class Commit:
    tree: str
    parents: int
    message: str


@dataclass
class State:
    repo: str
    now: datetime
    runs: list[Run]
    branches: dict[str, str]
    tags: set[str] = field(default_factory=set)
    open_prs: list[tuple[str, str, str]] = field(default_factory=list)
    cited: set[int] = field(default_factory=set)
    commits: dict[str, Commit] = field(default_factory=dict)
    artifacts: list[Artifact] = field(default_factory=list)
    caches: list[Cache] = field(default_factory=list)


@dataclass(frozen=True)
class Decision:
    kind: str
    key: str
    delete: bool
    reason: str
    label: str
    size: int = 0
    run_id: int | None = None


# ----------------------------------------------------------------------------------------------
# Selection: pure functions of the state.
# ----------------------------------------------------------------------------------------------

def cited_run_ids(messages: str, run_ids: Iterable[int]) -> set[int]:
    numbers = {int(match) for match in CITED_NUMBER.findall(messages)}
    return numbers & set(run_ids)


def run_context(run: Run) -> tuple[str, str]:
    """What a run belongs to: one pull request, or one branch (or tag) and event."""
    if run.head_branch.startswith("refs/pull/"):
        return ("pr", run.head_branch.split("/")[2])
    if run.event in PR_EVENTS:
        return ("pr", run.pr_numbers[0] if run.pr_numbers else f"{run.head_repo}:{run.head_branch}")
    kind = run.event if run.event in BRANCH_EVENTS else "other"
    return (kind, f"{run.head_repo}:{run.head_branch}")


def context_keep_reason(context: tuple[str, str], state: State) -> str | None:
    """Why the newest run of a context stays, or None when its branch, tag or PR is gone."""
    kind, key = context
    if kind == "pr":
        numbers = {number for number, _, _ in state.open_prs}
        heads = {(head_repo, head) for _, head_repo, head in state.open_prs}
        return KEEP_NEWEST if key in numbers or tuple(key.split(":", 1)) in heads else None
    head_repo, branch = key.split(":", 1)
    if head_repo != state.repo:
        return None
    if branch in PROTECTED_BRANCHES:
        return KEEP_NEWEST
    if branch in state.branches:
        return KEEP_BRANCH
    if branch in state.tags:
        return KEEP_TAG
    return None


def is_snapshot_ref(branch: str) -> bool:
    return branch.startswith(WIP_PREFIX) and not RUNNER_BRANCH.match(branch)


def base_build_runs(state: State) -> set[int]:
    """Runs that still hold a base build the kit's -ReuseBase can download."""
    return {a.run_id for a in state.artifacts
            if a.name in BASE_BUILD_ARTIFACTS and not a.expired and a.run_id is not None}


def _protected_reason(run: Run, state: State, base_builds: set[int]) -> str | None:
    if run.status != "completed":
        return KEEP_RUNNING
    if run.workflow_file in RELEASE_WORKFLOWS:
        return KEEP_RELEASE
    if run.id in state.cited:
        return KEEP_CITED
    if run.id in base_builds:
        return KEEP_BASE_BUILD
    if RUNNER_BRANCH.match(run.head_branch) and state.now - run.created_at < RUNNER_KEEP:
        return KEEP_RUNNER
    if run.workflow_file == NIGHTLY_WORKFLOW and state.now - run.created_at < NIGHTLY_KEEP:
        return KEEP_NIGHTLY
    if is_snapshot_ref(run.head_branch) and (
            run.head_branch in state.branches or state.now - run.updated_at < SNAPSHOT_RUN_KEEP):
        return KEEP_SNAPSHOT
    return None


def decide_runs(state: State) -> list[Decision]:
    base_builds = base_build_runs(state)
    replacing: dict[tuple, tuple[datetime, int]] = {}
    for run in state.runs:
        if run.status == "completed" and run.conclusion != "cancelled":
            group = (run.workflow_id, run_context(run))
            stamp = (run.created_at, run.id)
            if stamp > replacing.get(group, (datetime.min.replace(tzinfo=timezone.utc), 0)):
                replacing[group] = stamp
    decisions = []
    for run in sorted(state.runs, key=lambda r: (r.created_at, r.id), reverse=True):
        reason = _protected_reason(run, state, base_builds)
        delete = False
        if reason is None:
            context = run_context(run)
            newest = replacing.get((run.workflow_id, context))
            keep_reason = context_keep_reason(context, state)
            delete = True
            if run.conclusion == "cancelled":
                reason = DELETE_CANCELLED
            elif newest is not None and newest > (run.created_at, run.id):
                reason = DELETE_SUPERSEDED
            elif keep_reason is None:
                reason = DELETE_SNAPSHOT if is_snapshot_ref(run.head_branch) else DELETE_GONE
            else:
                reason, delete = keep_reason, False
        decisions.append(Decision("run", str(run.id), delete, reason, run.label))
    return decisions


def decide_artifacts(state: State, run_decisions: list[Decision]) -> list[Decision]:
    runs = {run.id: run for run in state.runs}
    deleted = {int(d.key) for d in run_decisions if d.delete}
    decisions = []
    for artifact in state.artifacts:
        run = runs.get(artifact.run_id) if artifact.run_id is not None else None
        if artifact.run_id in deleted:
            delete, reason = True, WITH_RUN
        elif run is None:
            delete, reason = True, DELETE_ORPHAN
        elif artifact.expired and run.workflow_file in RELEASE_WORKFLOWS:
            delete, reason = False, KEEP_RELEASE_ARTIFACT
        elif artifact.expired:
            delete, reason = True, DELETE_EXPIRED
        else:
            delete, reason = False, KEEP_ARTIFACT
        decisions.append(Decision("artifact", str(artifact.id), delete, reason,
                                  f"{artifact.id} {artifact.name} (run {artifact.run_id})",
                                  artifact.size, artifact.run_id))
    return decisions


def cache_decision(cache: Cache, branches: dict[str, str], tags: set[str],
                   open_numbers: set[str]) -> tuple[bool, str]:
    ref = cache.ref
    if ref == "refs/heads/main":
        return False, KEEP_CACHE_MAIN
    if ref.startswith("refs/heads/"):
        branch = ref[len("refs/heads/"):]
        if RUNNER_BRANCH.match(branch):
            return False, KEEP_CACHE_RUNNER
        return (False, KEEP_CACHE_LIVE) if branch in branches else (True, DELETE_CACHE_BRANCH)
    pull = re.match(r"^refs/pull/(\d+)/(merge|head)$", ref)
    if pull:
        return (False, KEEP_CACHE_LIVE) if pull.group(1) in open_numbers else (True, DELETE_CACHE_PR)
    if ref.startswith("refs/tags/"):
        return (False, KEEP_CACHE_LIVE) if ref[len("refs/tags/"):] in tags else (True, DELETE_CACHE_TAG)
    return False, KEEP_CACHE_OTHER


def decide_caches(state: State) -> list[Decision]:
    open_numbers = {number for number, _, _ in state.open_prs}
    decisions = []
    for cache in state.caches:
        delete, reason = cache_decision(cache, state.branches, state.tags, open_numbers)
        label = f"{cache.id} {cache.ref} {cache.key[:60]}"
        decisions.append(Decision("cache", str(cache.id), delete, reason, label, cache.size))
    return decisions


def snapshot_lane_tree(branch: str, commit: Commit | None) -> tuple[str, str] | None:
    """(lane, tree) when the branch is a kit snapshot (housekeeping.ps1's test), else None."""
    match = SNAPSHOT_BRANCH.match(branch)
    if not match or commit is None:
        return None
    lane, short = match.groups()
    title = f"{lane} lane proof snapshot of tree {commit.tree}"
    if commit.tree.startswith(short) and commit.message.startswith(title) and commit.parents == 1:
        return lane, commit.tree
    return None


def branch_decision(branch: str, state: State) -> tuple[bool, str]:
    if RUNNER_BRANCH.match(branch):
        return False, KEEP_RUNNER_BRANCH
    snapshot = snapshot_lane_tree(branch, state.commits.get(state.branches[branch]))
    if snapshot is None:
        return False, KEEP_NOT_KIT
    lane, tree = snapshot
    title = f"proof {lane} {tree} "
    mine = [run for run in state.runs
            if run.head_branch == branch or run.display_title.startswith(title)]
    live = [run for run in mine if run.status != "completed"]
    if live:
        return False, f"{KEEP_IN_USE} ({', '.join(str(run.id) for run in live)})"
    if not mine:
        return False, KEEP_UNRUN
    idle = state.now - max(run.updated_at for run in mine)
    hours = idle.total_seconds() / 3600
    if idle < BRANCH_IDLE:
        return False, f"{KEEP_RECENT} ({hours:.1f} h)"
    return True, f"{DELETE_STALE} ({hours:.1f} h)"


def decide_branches(state: State) -> list[Decision]:
    decisions = []
    for branch in sorted(b for b in state.branches if b.startswith(WIP_PREFIX)):
        delete, reason = branch_decision(branch, state)
        decisions.append(Decision("branch", branch, delete, reason,
                                  f"{branch} {state.branches[branch][:9]}"))
    return decisions


def confirm_branch_plan(plan: list[dict], state: State) -> list[Decision]:
    """The planned branches that still point at the planned commit and are still stale."""
    fresh = {d.key: d for d in decide_branches(state)}
    confirmed = []
    for entry in plan:
        branch, sha = entry["branch"], entry["sha"]
        decision = fresh.get(branch)
        if decision is None:
            confirmed.append(Decision("branch", branch, False, "already gone", branch))
        elif state.branches[branch] != sha:
            confirmed.append(Decision("branch", branch, False, "moved since the plan", branch))
        else:
            confirmed.append(decision)
    return confirmed


# ----------------------------------------------------------------------------------------------
# GitHub and git.
# ----------------------------------------------------------------------------------------------

class CleanupError(Exception):
    """A read the decisions depend on failed: nothing is deleted."""


class GitHub:
    def __init__(self, repo: str) -> None:
        self.repo = repo

    def _gh(self, *args: str) -> subprocess.CompletedProcess:
        return subprocess.run(["gh", "api", *args], capture_output=True, text=True,
                              encoding="utf-8", check=False)

    def items(self, path: str, jq: str) -> list[dict]:
        result = self._gh("--paginate", f"repos/{self.repo}/{path}", "--jq", jq)
        if result.returncode != 0:
            raise CleanupError(f"gh api {path} exited {result.returncode}: {result.stderr.strip()}")
        return [json.loads(line) for line in result.stdout.splitlines() if line.strip()]

    def exists(self, path: str) -> bool | None:
        """True, False on HTTP 404, None on any other failure."""
        result = self._gh(f"repos/{self.repo}/{path}", "--silent")
        if result.returncode == 0:
            return True
        return False if "HTTP 404" in result.stderr else None

    def delete(self, path: str) -> tuple[str, str]:
        """('deleted' | 'gone' | 'failed', detail)."""
        result = self._gh("-X", "DELETE", f"repos/{self.repo}/{path}", "--silent")
        if result.returncode == 0:
            return "deleted", ""
        if "HTTP 404" in result.stderr:
            return "gone", "already gone"
        return "failed", result.stderr.strip()


def _git(*args: str, cwd: Path | None = None) -> str:
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    command = ["git", "-c", "credential.helper=", "-c", "credential.helper=!gh auth git-credential",
               *args]
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, encoding="utf-8",
                            errors="replace", env=env, check=False)
    if result.returncode != 0:
        raise CleanupError(f"git {args[0]} exited {result.returncode}: {result.stderr.strip()}")
    return result.stdout


def remote_refs(url: str) -> tuple[dict[str, str], set[str]]:
    branches, tags = {}, set()
    for line in _git("ls-remote", "--heads", "--tags", url).splitlines():
        sha, ref = line.split("\t", 1)
        if ref.startswith("refs/heads/"):
            branches[ref[len("refs/heads/"):]] = sha
        elif ref.startswith("refs/tags/"):
            tags.add(ref[len("refs/tags/"):].removesuffix("^{}"))
    return branches, tags


def _remove_tree(path: Path) -> None:
    def make_writable(function: Callable, target: str, _info: object) -> None:
        os.chmod(target, stat.S_IWRITE)
        function(target)
    shutil.rmtree(path, onexc=make_writable)


class CommitStore:
    """Commit objects only, fetched once into a temporary bare repository."""

    def __init__(self) -> None:
        self.path = Path(tempfile.mkdtemp(prefix="repo-cleanup-"))
        _git("init", "--quiet", "--bare", str(self.path))

    def close(self) -> None:
        _remove_tree(self.path)

    def fetch(self, url: str, refspecs: list[str]) -> None:
        if refspecs:
            _git("fetch", "--quiet", "--no-tags", "--filter=tree:0", url, *refspecs, cwd=self.path)

    def messages(self, refs: list[str], repo: Path | None = None) -> str:
        """Every commit message reachable from these full ref names (not --glob, which reads a
        name without a wildcard as <name>/* and so matches nothing)."""
        if not refs:
            return ""
        return _git("log", "--format=%B", *refs, "--", cwd=repo or self.path)

    def commit(self, sha: str) -> Commit:
        text = _git("cat-file", "commit", sha, cwd=self.path)
        header, _, message = text.partition("\n\n")
        lines = header.splitlines()
        tree = next(line.split(" ", 1)[1] for line in lines if line.startswith("tree "))
        return Commit(tree, sum(1 for line in lines if line.startswith("parent ")), message)


def collect(github: GitHub, store: CommitStore, cite_repo: Path | None, branches_only: bool = False) -> State:
    """Everything the decisions read. branches_only reads what the branch rule needs and no more:
    the workflow's branch job has no pull-requests permission."""
    url = f"https://github.com/{github.repo}"
    artifacts, caches, open_prs = [], [], []
    if not branches_only:
        artifacts = [Artifact.from_api(a) for a in github.items("actions/artifacts?per_page=100", ".artifacts[]")]
    runs = [Run.from_api(r) for r in github.items("actions/runs?per_page=100", ".workflow_runs[]")]
    if not branches_only:
        open_prs = [(str(p["number"]), (p["head"].get("repo") or {}).get("full_name") or "", p["head"]["ref"])
                    for p in github.items("pulls?state=open&per_page=100", ".[]")]
        caches = [Cache.from_api(c) for c in github.items("actions/caches?per_page=100", ".actions_caches[]")]
    branches, tags = remote_refs(url)
    citing = [] if branches_only else sorted(b for b in branches if CITING_BRANCH.match(b))
    wip = sorted(b for b in branches if b.startswith(WIP_PREFIX))
    store.fetch(url, [f"+refs/heads/{b}:refs/cite/{b}" for b in citing] +
                [f"+refs/heads/{b}:refs/wip/{b}" for b in wip])
    messages = store.messages([f"refs/cite/{b}" for b in citing])
    if cite_repo is not None:
        local = _git("for-each-ref", "--format=%(refname:short)", "refs/heads", cwd=cite_repo).split()
        messages += store.messages([f"refs/heads/{b}" for b in local if CITING_BRANCH.match(b)], cite_repo)
    run_ids = [run.id for run in runs]
    commits = {branches[b]: store.commit(branches[b]) for b in wip}
    return State(github.repo, datetime.now(timezone.utc), runs, branches, tags, open_prs,
                 cited_run_ids(messages, run_ids), commits, artifacts, caches)


# ----------------------------------------------------------------------------------------------
# Deleting and reporting.
# ----------------------------------------------------------------------------------------------

@dataclass
class Outcome:
    deleted: list[Decision] = field(default_factory=list)
    gone: list[Decision] = field(default_factory=list)
    failed: list[tuple[Decision, str]] = field(default_factory=list)
    kept_late: list[tuple[Decision, str]] = field(default_factory=list)


def _record(outcome: Outcome, decision: Decision, result: tuple[str, str]) -> None:
    status, detail = result
    if status == "deleted":
        outcome.deleted.append(decision)
    elif status == "gone":
        outcome.gone.append(decision)
    else:
        outcome.failed.append((decision, detail))


def apply_storage(github: GitHub, state: State, decisions: list[Decision],
                  reread_branches: Callable[[], dict[str, str]]) -> Outcome:
    """Deletes the runs, then the artifacts that do not go with a run, then the caches."""
    outcome = Outcome()
    for decision in (d for d in decisions if d.kind == "run" and d.delete):
        _record(outcome, decision, github.delete(f"actions/runs/{decision.key}"))
    for decision in (d for d in decisions if d.kind == "artifact" and d.delete and d.reason != WITH_RUN):
        if (decision.reason == DELETE_ORPHAN and decision.run_id is not None
                and github.exists(f"actions/runs/{decision.run_id}") is not False):
            outcome.kept_late.append((decision, KEEP_ORPHAN_UNSURE))
            continue
        _record(outcome, decision, github.delete(f"actions/artifacts/{decision.key}"))
    caches = [d for d in decisions if d.kind == "cache" and d.delete]
    if caches:
        try:
            branches = reread_branches()
        except CleanupError as error:
            outcome.kept_late += [(d, f"the branch list could not be read again: {error}") for d in caches]
            return outcome
        open_numbers = {number for number, _, _ in state.open_prs}
        by_id = {str(cache.id): cache for cache in state.caches}
        for decision in caches:
            still, reason = cache_decision(by_id[decision.key], branches, state.tags, open_numbers)
            if not still:
                outcome.kept_late.append((decision, reason))
                continue
            _record(outcome, decision, github.delete(f"actions/caches/{decision.key}"))
    return outcome


def apply_branches(github: GitHub, decisions: list[Decision]) -> Outcome:
    outcome = Outcome()
    for decision in (d for d in decisions if d.delete):
        _record(outcome, decision, github.delete(f"git/refs/heads/{decision.key}"))
    return outcome


def _megabytes(size: int) -> str:
    return f"{size / (1024 * 1024):,.0f} MB"


def render_summary(decisions: list[Decision], dry_run: bool, outcome: Outcome | None,
                   cited: int | None, title: str) -> str:
    mode = "dry run: nothing was deleted" if dry_run else "deleting"
    lines = [f"## {title} ({mode})", ""]
    if cited is not None:
        lines += [f"Runs cited by commit messages and listed: {cited}.", ""]
    lines += ["| What | Deleted | Kept |", "|---|---:|---:|"]
    for kind in ("run", "artifact", "cache", "branch"):
        mine = [d for d in decisions if d.kind == kind]
        if mine:
            gone = [d for d in mine if d.delete]
            size = sum(d.size for d in gone)
            extra = f" ({_megabytes(size)})" if size else ""
            lines.append(f"| {kind}{'es' if kind == 'branch' else 's'} | {len(gone)}{extra} | {len(mine) - len(gone)} |")
    lines += ["", "| What | Decision | Why | Count |", "|---|---|---|---:|"]
    for (kind, delete, reason), count in sorted(Counter(
            (d.kind, d.delete, re.sub(r" \(.*\)$", "", d.reason)) for d in decisions).items()):
        lines.append(f"| {kind} | {'delete' if delete else 'keep'} | {reason} | {count} |")
    if outcome is not None:
        lines += ["", f"Deleted {len(outcome.deleted)}, already gone {len(outcome.gone)}, "
                      f"kept on a second look {len(outcome.kept_late)}, failed {len(outcome.failed)}."]
        for decision, detail in outcome.failed:
            lines.append(f"- FAILED {decision.kind} {decision.label}: {detail}")
        for decision, detail in outcome.kept_late:
            lines.append(f"- kept {decision.kind} {decision.label}: {detail}")
    listed = [d for d in decisions if d.delete and (dry_run or d.kind == "branch")]
    if listed:
        lines += ["", "### Would delete" if dry_run else "### Deleting", "", "```"]
        lines += [f"{d.kind:8} {d.label}  [{d.reason}]" for d in listed if d.reason != WITH_RUN]
        with_run = sum(1 for d in listed if d.reason == WITH_RUN)
        if with_run:
            lines.append(f"artifact (and {with_run} more artifacts that go with their runs)")
        lines.append("```")
    kept = [d for d in decisions if not d.delete and d.kind != "artifact"]
    if kept:
        lines += ["", "<details><summary>Kept, and why</summary>", "", "```"]
        lines += [f"{d.kind:8} {d.label}  [{d.reason}]" for d in kept]
        lines += ["```", "", "</details>"]
    return "\n".join(lines) + "\n"


def _write(path: str | None, text: str) -> None:
    if path:
        with open(path, "a", encoding="utf-8") as handle:
            handle.write(text)


def command_prune(args: argparse.Namespace) -> int:
    github = GitHub(args.repo)
    store = CommitStore()
    try:
        state = collect(github, store, args.cite_repo)
    finally:
        store.close()
    run_decisions = decide_runs(state)
    decisions = (run_decisions + decide_artifacts(state, run_decisions) + decide_caches(state) +
                 decide_branches(state))
    outcome = None
    if not args.dry_run:
        outcome = apply_storage(github, state, decisions,
                                lambda: remote_refs(f"https://github.com/{args.repo}")[0])
    # A dry run plans no branch deletes either, so the branch job has nothing to do even if its
    # own dry-run test were wrong; the summary still lists the branches that would go.
    plan = [{"branch": d.key, "sha": state.branches[d.key]}
            for d in decisions if d.kind == "branch" and d.delete and not args.dry_run]
    _write(args.github_output, f"branch-plan={json.dumps(plan, separators=(',', ':'))}\n")
    summary = render_summary(decisions, args.dry_run, outcome, len(state.cited), "Repository cleanup")
    _write(args.summary, summary)
    print(summary)
    return 1 if outcome is not None and outcome.failed else 0


def command_branches(args: argparse.Namespace) -> int:
    plan = json.loads(args.plan)
    github = GitHub(args.repo)
    store = CommitStore()
    try:
        state = collect(github, store, None, branches_only=True)
    finally:
        store.close()
    decisions = confirm_branch_plan(plan, state)
    outcome = None if args.dry_run else apply_branches(github, decisions)
    summary = render_summary(decisions, args.dry_run, outcome, None, "Stale wip/0.10.0 branches")
    _write(args.summary, summary)
    print(summary)
    return 1 if outcome is not None and outcome.failed else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("prune", "branches"):
        sub = commands.add_parser(name)
        sub.add_argument("--repo", default=DEFAULT_REPO)
        sub.add_argument("--dry-run", action="store_true", help="delete nothing")
        sub.add_argument("--summary", help="append the Markdown summary to this file")
    prune = commands.choices["prune"]
    prune.add_argument("--github-output", help="append branch-plan=<json> to this file")
    prune.add_argument("--cite-repo", type=Path,
                       help="also read the citing refs of this local clone (a hand run)")
    commands.choices["branches"].add_argument("--plan", required=True,
                                              help="the branch plan prune wrote, as JSON")
    args = parser.parse_args(argv)
    try:
        return command_prune(args) if args.command == "prune" else command_branches(args)
    except CleanupError as error:
        print(f"Repository cleanup stopped, having deleted nothing: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
