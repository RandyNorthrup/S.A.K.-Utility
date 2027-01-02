# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Tests for scripts/repository_cleanup.py: which runs, artifacts, caches and wip/0.10.0 branches
the hourly cleanup deletes and which it keeps, its second look before a delete, and that a dry run
deletes nothing. Everything runs on fixtures: no network, no git."""

import contextlib
import importlib.util
import io
import re
import sys
import tempfile
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path
from unittest import mock


# No cached bytecode of the module under test: a .pyc is trusted while the source keeps its size
# and its whole-second mtime, so a drill whose mutant has the same length and lands in the same
# second as the previous restore would run the previous mutant (seen in this file's drills).
sys.dont_write_bytecode = True

PROJECT_ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = PROJECT_ROOT / "scripts" / "repository_cleanup.py"
WORKFLOW_PATH = PROJECT_ROOT / ".github" / "workflows" / "cleanup.yml"
SPEC = importlib.util.spec_from_file_location("sak_repository_cleanup", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"Could not load {MODULE_PATH}")
TOOL = importlib.util.module_from_spec(SPEC)
# dataclasses looks its module up in sys.modules while the module is still loading.
sys.modules[SPEC.name] = TOOL
SPEC.loader.exec_module(TOOL)

REPO = "owner/repo"
NOW = datetime(2026, 11, 30, 12, 0, tzinfo=timezone.utc)
WORKFLOW_IDS = {"ci.yml": 1, "secret-scan.yml": 2, "nightly.yml": 3, "release.yml": 4,
                "build-release.yml": 5}
TREE = "7de3ab015cc44e651d29a1336cee7c6e944b02bc"
SNAPSHOT = f"wip/0.10.0/h4/{TREE[:9]}"
RUNNER = "wip/0.10.0/ciproof/runner-3"


def ago(**delta: float) -> datetime:
    return NOW - timedelta(**delta)


def run(run_id: int, workflow: str = "ci.yml", branch: str = "dev", event: str = "push",
        status: str = "completed", conclusion: str = "success", created: datetime | None = None,
        updated: datetime | None = None, title: str = "", prs: tuple = (),
        head_repo: str = REPO) -> "TOOL.Run":
    created = created or ago(hours=1)
    return TOOL.Run(run_id, WORKFLOW_IDS[workflow], f".github/workflows/{workflow}", branch,
                    head_repo, event, status, conclusion if status == "completed" else "",
                    created, updated or created + timedelta(minutes=30), title, prs)


def state(runs: list, branches: tuple = ("main", "dev"), **extra) -> "TOOL.State":
    branch_map = {name: f"{index:040x}" for index, name in enumerate(branches, start=1)}
    branch_map.update(extra.pop("branch_map", {}))
    return TOOL.State(REPO, NOW, runs, branch_map, **extra)


def decisions_by_key(decisions: list) -> dict:
    return {decision.key: decision for decision in decisions}


def run_verdicts(current: "TOOL.State") -> dict:
    return {int(d.key): (d.delete, d.reason) for d in TOOL.decide_runs(current)}


class FakeGitHub:
    """Records every delete; answers exists() and delete() from fixed tables."""

    def __init__(self, existing_runs: tuple = (), failing: tuple = (), gone: tuple = ()) -> None:
        self.existing_runs = set(existing_runs)
        self.failing = set(failing)
        self.gone = set(gone)
        self.deleted: list[str] = []

    def exists(self, path: str) -> bool | None:
        return int(path.rsplit("/", 1)[1]) in self.existing_runs

    def delete(self, path: str) -> tuple[str, str]:
        if path in self.failing:
            return "failed", "HTTP 500"
        if path in self.gone:
            return "gone", "already gone"
        self.deleted.append(path)
        return "deleted", ""


class CitationTests(unittest.TestCase):
    def test_urls_and_bare_ids_cite_listed_runs_only(self) -> None:
        messages = (
            "CI lane proof: https://github.com/o/r/actions/runs/46319587110, kit runner-3.\n"
            "Drills RED in run 46103012549; page suites in runs 46306841657, 46312352973.\n"
            "Not a run: 146301071525 and 4630107152 and 99999999999.\n")
        listed = [46319587110, 46103012549, 46306841657, 46312352973, 46301071525]
        self.assertEqual(TOOL.cited_run_ids(messages, listed),
                         {46319587110, 46103012549, 46306841657, 46312352973})


class RunRuleTests(unittest.TestCase):
    def test_runs_still_going_are_kept(self) -> None:
        current = state([run(1, branch="gone-branch", status="in_progress"),
                         run(2, branch="gone-branch", status="queued")])
        self.assertEqual(run_verdicts(current), {1: (False, TOOL.KEEP_RUNNING),
                                                 2: (False, TOOL.KEEP_RUNNING)})

    def test_release_runs_are_never_deleted(self) -> None:
        old_build = run(1, "build-release.yml", branch="main", created=ago(days=200))
        newer_build = run(2, "build-release.yml", branch="main", created=ago(days=100))
        cancelled_tag = run(3, "release.yml", branch="v0.9.3", conclusion="cancelled")
        at_ref = run(4, "release.yml", branch="gone-branch")
        at_ref = TOOL.Run(**{**at_ref.__dict__, "path": ".github/workflows/release.yml@refs/heads/x"})
        verdicts = run_verdicts(state([old_build, newer_build, cancelled_tag, at_ref]))
        for run_id in (1, 2, 3, 4):
            self.assertEqual(verdicts[run_id], (False, TOOL.KEEP_RELEASE), run_id)

    def test_cited_runs_are_kept_whatever_else_holds(self) -> None:
        superseded = run(1, branch="main", created=ago(days=3))
        newest = run(2, branch="main", created=ago(days=1))
        cancelled = run(3, branch="gone-branch", conclusion="cancelled")
        old_runner = run(4, branch=RUNNER, event="workflow_dispatch", created=ago(days=60))
        newer_runner = run(5, branch=RUNNER, event="workflow_dispatch", created=ago(days=40))
        current = state([superseded, newest, cancelled, old_runner, newer_runner],
                        branches=("main", RUNNER), cited={1, 3, 4})
        verdicts = run_verdicts(current)
        for run_id in (1, 3, 4):
            self.assertEqual(verdicts[run_id], (False, TOOL.KEEP_CITED), run_id)

    def test_runner_ref_runs_are_kept_for_30_days(self) -> None:
        young = [run(1, branch=RUNNER, event="workflow_dispatch", conclusion="cancelled",
                     created=ago(days=29)),
                 run(2, branch=RUNNER, event="workflow_dispatch", conclusion="failure",
                     created=ago(days=28)),
                 run(3, branch=RUNNER, event="workflow_dispatch", created=ago(days=27))]
        old = [run(4, branch=RUNNER, event="workflow_dispatch", created=ago(days=33)),
               run(5, branch=RUNNER, event="workflow_dispatch", created=ago(days=32))]
        verdicts = run_verdicts(state(young + old, branches=("main", RUNNER)))
        for run_id in (1, 2, 3):
            self.assertEqual(verdicts[run_id], (False, TOOL.KEEP_RUNNER), run_id)
        self.assertEqual(verdicts[4], (True, TOOL.DELETE_SUPERSEDED))
        self.assertEqual(verdicts[5], (True, TOOL.DELETE_SUPERSEDED))

    def test_runs_holding_an_unexpired_base_build_are_kept(self) -> None:
        # Past every other hold: a gone snapshot branch, ended days ago, superseded on a runner ref.
        runs = [run(1, branch="wip/0.10.0/h4/a6986962a", event="workflow_dispatch", created=ago(days=5)),
                run(2, branch=RUNNER, event="workflow_dispatch", created=ago(days=40)),
                run(3, branch=RUNNER, event="workflow_dispatch", created=ago(days=35)),
                run(4, branch=RUNNER, event="workflow_dispatch", created=ago(days=34)),
                run(5, branch=RUNNER, event="workflow_dispatch", created=ago(days=33)),
                run(6, branch=RUNNER, event="workflow_dispatch", created=ago(days=31))]
        current = state(runs, branches=("main", RUNNER))
        current.artifacts = [TOOL.Artifact(10, "base-build-tar", 1, False, 1, ago(days=1)),
                             TOOL.Artifact(11, "web-build-tar", 1, False, 2, ago(days=1)),
                             TOOL.Artifact(12, "base-build-tar", 1, True, 3, ago(days=3)),
                             TOOL.Artifact(13, "t2-shard-0", 1, False, 4, ago(days=1))]
        verdicts = run_verdicts(current)
        self.assertEqual(verdicts[1], (False, TOOL.KEEP_BASE_BUILD))
        self.assertEqual(verdicts[2], (False, TOOL.KEEP_BASE_BUILD))
        self.assertEqual(verdicts[3], (True, TOOL.DELETE_SUPERSEDED))
        self.assertEqual(verdicts[4], (True, TOOL.DELETE_SUPERSEDED))
        self.assertEqual(verdicts[5], (True, TOOL.DELETE_SUPERSEDED))

    def test_nightly_runs_are_kept_for_14_days(self) -> None:
        runs = [run(1, "nightly.yml", branch="main", event="schedule", created=ago(days=13)),
                run(2, "nightly.yml", branch="main", event="schedule", created=ago(days=15)),
                run(3, "nightly.yml", branch="main", event="schedule", created=ago(days=1))]
        verdicts = run_verdicts(state(runs))
        self.assertEqual(verdicts[1], (False, TOOL.KEEP_NIGHTLY))
        self.assertEqual(verdicts[2], (True, TOOL.DELETE_SUPERSEDED))

    def test_newest_run_of_each_workflow_on_protected_branches_is_kept(self) -> None:
        runs = []
        for offset, branch in enumerate(("main", "dev", "v094-integration")):
            base = offset * 10
            runs += [run(base + 1, branch=branch, created=ago(days=5)),
                     run(base + 2, branch=branch, created=ago(days=2)),
                     run(base + 3, "secret-scan.yml", branch=branch, created=ago(days=4))]
        # v094-integration is not on the remote here: its newest runs are kept all the same.
        verdicts = run_verdicts(state(runs, branches=("main", "dev")))
        for base in (0, 10, 20):
            self.assertEqual(verdicts[base + 1], (True, TOOL.DELETE_SUPERSEDED), base)
            self.assertEqual(verdicts[base + 2], (False, TOOL.KEEP_NEWEST), base)
            self.assertEqual(verdicts[base + 3], (False, TOOL.KEEP_NEWEST), base)

    def test_each_event_on_a_branch_keeps_its_own_newest_run(self) -> None:
        runs = [run(1, branch="main", event="push", created=ago(days=3)),
                run(2, branch="main", event="workflow_dispatch", created=ago(days=1))]
        self.assertEqual(run_verdicts(state(runs)), {1: (False, TOOL.KEEP_NEWEST),
                                                     2: (False, TOOL.KEEP_NEWEST)})

    def test_only_a_completed_uncancelled_newer_run_supersedes(self) -> None:
        runs = [run(1, branch="dev", created=ago(days=3)),
                run(2, branch="dev", conclusion="cancelled", created=ago(days=2)),
                run(3, branch="dev", status="in_progress", created=ago(hours=1))]
        self.assertEqual(run_verdicts(state(runs)), {1: (False, TOOL.KEEP_NEWEST),
                                                     2: (True, TOOL.DELETE_CANCELLED),
                                                     3: (False, TOOL.KEEP_RUNNING)})
        runs.append(run(4, branch="dev", conclusion="failure", created=ago(days=1)))
        self.assertEqual(run_verdicts(state(runs))[1], (True, TOOL.DELETE_SUPERSEDED))

    def test_open_pull_requests_keep_their_newest_runs(self) -> None:
        runs = [run(1, branch="topic", event="pull_request", prs=("7",), created=ago(days=2)),
                run(2, branch="topic", event="pull_request", prs=("7",), created=ago(days=1)),
                # A fork's pull request carries no number in the run; its head identifies it.
                run(3, branch="fork-topic", event="pull_request", head_repo="fork/repo",
                    created=ago(days=2)),
                run(4, branch="fork-topic", event="pull_request", head_repo="fork/repo",
                    conclusion="action_required", created=ago(days=1)),
                run(5, branch="closed-topic", event="pull_request", prs=("5",)),
                run(6, "secret-scan.yml", branch="refs/pull/7/head", event="dynamic")]
        current = state(runs, open_prs=[("7", REPO, "topic"), ("8", "fork/repo", "fork-topic")])
        self.assertEqual(run_verdicts(current), {1: (True, TOOL.DELETE_SUPERSEDED),
                                                 2: (False, TOOL.KEEP_NEWEST),
                                                 3: (True, TOOL.DELETE_SUPERSEDED),
                                                 4: (False, TOOL.KEEP_NEWEST),
                                                 5: (True, TOOL.DELETE_GONE),
                                                 6: (False, TOOL.KEEP_NEWEST)})

    def test_other_branches_and_tags_keep_their_newest_run_while_they_exist(self) -> None:
        runs = [run(1, branch="feature"), run(2, branch="v0.9.1.8", created=ago(days=2)),
                run(3, branch="v0.9.1.8", created=ago(days=1)), run(4, branch="deleted-feature"),
                run(5, branch="v0.0.1")]
        current = state(runs, branches=("main", "dev", "feature"), tags={"v0.9.1.8"})
        self.assertEqual(run_verdicts(current), {1: (False, TOOL.KEEP_BRANCH),
                                                 2: (True, TOOL.DELETE_SUPERSEDED),
                                                 3: (False, TOOL.KEEP_TAG),
                                                 4: (True, TOOL.DELETE_GONE),
                                                 5: (True, TOOL.DELETE_GONE)})

    def test_snapshot_branch_runs_wait_3_days_after_the_branch_is_gone(self) -> None:
        existing = "wip/0.10.0/int/3717fcd47"
        runs = [run(1, branch=existing, event="workflow_dispatch", created=ago(days=20)),
                run(2, branch="wip/0.10.0/h6/1e460d166", event="workflow_dispatch",
                    conclusion="cancelled", created=ago(days=2, hours=12)),
                run(3, branch="wip/0.10.0/cifix/b9efc3285", event="workflow_dispatch",
                    conclusion="failure", created=ago(days=4)),
                run(4, branch="wip/0.10.0/h4/d9a93d7f", event="workflow_dispatch",
                    created=ago(days=10))]
        current = state(runs, branches=("main", existing), cited={4})
        self.assertEqual(run_verdicts(current), {1: (False, TOOL.KEEP_SNAPSHOT),
                                                 2: (False, TOOL.KEEP_SNAPSHOT),
                                                 3: (True, TOOL.DELETE_SNAPSHOT),
                                                 4: (False, TOOL.KEEP_CITED)})


class ArtifactRuleTests(unittest.TestCase):
    def test_artifacts(self) -> None:
        runs = [run(1, branch="dev", created=ago(days=2)), run(2, branch="dev"),
                run(3, "release.yml", branch="v0.9.3")]
        current = state(runs)
        current.artifacts = [
            TOOL.Artifact(10, "t2-shard-0", 100, False, 1, ago(days=2)),
            TOOL.Artifact(11, "lost", 200, False, 99, ago(days=2)),
            TOOL.Artifact(12, "expired", 300, True, 2, ago(days=2)),
            TOOL.Artifact(13, "release-expired", 400, True, 3, ago(days=2)),
            TOOL.Artifact(14, "live", 500, False, 2, ago(days=2)),
            TOOL.Artifact(15, "no-run", 600, False, None, ago(days=2))]
        verdicts = {d.key: (d.delete, d.reason)
                    for d in TOOL.decide_artifacts(current, TOOL.decide_runs(current))}
        self.assertEqual(verdicts, {"10": (True, TOOL.WITH_RUN),
                                    "11": (True, TOOL.DELETE_ORPHAN),
                                    "12": (True, TOOL.DELETE_EXPIRED),
                                    "13": (False, TOOL.KEEP_RELEASE_ARTIFACT),
                                    "14": (False, TOOL.KEEP_ARTIFACT),
                                    "15": (True, TOOL.DELETE_ORPHAN)})


class CacheRuleTests(unittest.TestCase):
    def test_caches(self) -> None:
        caches = [TOOL.Cache(1, "refs/heads/main", "k", 1),
                  TOOL.Cache(2, f"refs/heads/{RUNNER}", "k", 1),
                  TOOL.Cache(3, "refs/heads/dev", "k", 1),
                  TOOL.Cache(4, "refs/heads/wip/0.10.0/h4/c8530d30e", "k", 1),
                  TOOL.Cache(5, "refs/pull/7/merge", "k", 1),
                  TOOL.Cache(6, "refs/pull/5/merge", "k", 1),
                  TOOL.Cache(7, "refs/tags/v0.9.3", "k", 1),
                  TOOL.Cache(8, "refs/tags/v0.0.1", "k", 1),
                  TOOL.Cache(9, "refs/remotes/odd", "k", 1)]
        # Neither main nor the runner branch is listed: their caches are kept all the same.
        current = state([], branches=("dev",), caches=caches, tags={"v0.9.3"},
                        open_prs=[("7", REPO, "topic")])
        verdicts = {d.key: (d.delete, d.reason) for d in TOOL.decide_caches(current)}
        self.assertEqual(verdicts, {"1": (False, TOOL.KEEP_CACHE_MAIN),
                                    "2": (False, TOOL.KEEP_CACHE_RUNNER),
                                    "3": (False, TOOL.KEEP_CACHE_LIVE),
                                    "4": (True, TOOL.DELETE_CACHE_BRANCH),
                                    "5": (False, TOOL.KEEP_CACHE_LIVE),
                                    "6": (True, TOOL.DELETE_CACHE_PR),
                                    "7": (False, TOOL.KEEP_CACHE_LIVE),
                                    "8": (True, TOOL.DELETE_CACHE_TAG),
                                    "9": (False, TOOL.KEEP_CACHE_OTHER)})


def snapshot_commit(lane: str = "h4", tree: str = TREE, parents: int = 1) -> "TOOL.Commit":
    return TOOL.Commit(tree, parents, f"{lane} lane proof snapshot of tree {tree}\n\nCo-Authored-By: x\n")


class BranchRuleTests(unittest.TestCase):
    def branch_state(self, runs: list, commit: "TOOL.Commit | None" = None,
                     branch: str = SNAPSHOT) -> "TOOL.State":
        sha = "a" * 40
        return state(runs, branches=("main",), branch_map={branch: sha, RUNNER: "b" * 40},
                     commits={sha: commit or snapshot_commit()})

    def verdict(self, current: "TOOL.State", branch: str = SNAPSHOT) -> tuple:
        decision = decisions_by_key(TOOL.decide_branches(current))[branch]
        return decision.delete, re.sub(r" \(.*\)$", "", decision.reason)

    def test_stale_snapshot_branch_is_deleted(self) -> None:
        proof = run(1, branch=RUNNER, event="workflow_dispatch", title=f"proof h4 {TREE} 43343a49fc42",
                    created=ago(hours=14), updated=ago(hours=13))
        current = self.branch_state([proof])
        self.assertEqual(self.verdict(current), (True, TOOL.DELETE_STALE))
        self.assertEqual(self.verdict(current, RUNNER), (False, TOOL.KEEP_RUNNER_BRANCH))

    def test_runs_on_the_branch_itself_count_too(self) -> None:
        runs = [run(1, branch=SNAPSHOT, event="workflow_dispatch", created=ago(hours=3),
                    updated=ago(hours=2))]
        self.assertEqual(self.verdict(self.branch_state(runs)), (False, TOOL.KEEP_RECENT))

    def test_branch_with_a_run_going_or_a_recent_run_is_kept(self) -> None:
        title = f"proof h4 {TREE} key"
        going = [run(1, branch=RUNNER, event="workflow_dispatch", title=title, created=ago(days=2),
                     updated=ago(days=2)),
                 run(2, branch=RUNNER, event="workflow_dispatch", title=title, status="queued")]
        self.assertEqual(self.verdict(self.branch_state(going)), (False, TOOL.KEEP_IN_USE))
        recent = [run(1, branch=RUNNER, event="workflow_dispatch", title=title, created=ago(hours=13),
                      updated=ago(hours=11))]
        self.assertEqual(self.verdict(self.branch_state(recent)), (False, TOOL.KEEP_RECENT))
        self.assertEqual(self.verdict(self.branch_state([])), (False, TOOL.KEEP_UNRUN))

    def test_only_kit_snapshots_are_ever_deleted(self) -> None:
        stale = [run(1, branch=RUNNER, event="workflow_dispatch", title=f"proof h4 {TREE} key",
                     created=ago(days=3), updated=ago(days=3))]
        not_kit = {
            "two parents": snapshot_commit(parents=2),
            "another tree": snapshot_commit(tree="f" * 40),
            "another lane's message": snapshot_commit(lane="h6"),
        }
        for why, commit in not_kit.items():
            with self.subTest(why=why):
                self.assertEqual(self.verdict(self.branch_state(stale, commit)), (False, TOOL.KEEP_NOT_KIT))
        eight_hex = f"wip/0.10.0/h4/{TREE[:8]}"
        self.assertEqual(self.verdict(self.branch_state(stale, branch=eight_hex), eight_hex),
                         (False, TOOL.KEEP_NOT_KIT))
        outside = self.branch_state(stale)
        outside.branches["feature/stale"] = "c" * 40
        self.assertNotIn("feature/stale", decisions_by_key(TOOL.decide_branches(outside)))

    def test_the_branch_job_deletes_only_unchanged_and_still_stale_branches(self) -> None:
        stale = [run(1, branch=RUNNER, event="workflow_dispatch", title=f"proof h4 {TREE} key",
                     created=ago(days=3), updated=ago(days=3))]
        current = self.branch_state(stale)
        plan = [{"branch": SNAPSHOT, "sha": "a" * 40}]
        self.assertEqual([d.delete for d in TOOL.confirm_branch_plan(plan, current)], [True])
        moved = [{"branch": SNAPSHOT, "sha": "d" * 40}]
        self.assertEqual([(d.delete, d.reason) for d in TOOL.confirm_branch_plan(moved, current)],
                         [(False, "moved since the plan")])
        gone = [{"branch": "wip/0.10.0/h4/123456789", "sha": "a" * 40}]
        self.assertEqual([(d.delete, d.reason) for d in TOOL.confirm_branch_plan(gone, current)],
                         [(False, "already gone")])
        relaunched = self.branch_state(stale + [run(2, branch=RUNNER, event="workflow_dispatch",
                                                    title=f"proof h4 {TREE} again", status="queued")])
        self.assertEqual([d.delete for d in TOOL.confirm_branch_plan(plan, relaunched)], [False])


class ApplyTests(unittest.TestCase):
    def mixed_state(self) -> "TOOL.State":
        runs = [run(1, branch="dev", created=ago(days=2)), run(2, branch="dev"),
                run(3, "release.yml", branch="v0.9.3", conclusion="cancelled")]
        current = state(runs, caches=[TOOL.Cache(7, "refs/heads/gone-a", "k", 1),
                                      TOOL.Cache(8, "refs/heads/gone-b", "k", 1)])
        current.artifacts = [TOOL.Artifact(10, "with-run", 1, False, 1, ago(days=2)),
                             TOOL.Artifact(11, "orphan", 1, False, 98, ago(days=2)),
                             TOOL.Artifact(12, "orphan-unsure", 1, False, 99, ago(days=2))]
        return current

    def all_decisions(self, current: "TOOL.State") -> list:
        runs = TOOL.decide_runs(current)
        return runs + TOOL.decide_artifacts(current, runs) + TOOL.decide_caches(current)

    def test_deletes_exactly_what_was_decided_and_looks_twice(self) -> None:
        current = self.mixed_state()
        github = FakeGitHub(existing_runs=(99,), failing=("actions/caches/8",))
        outcome = TOOL.apply_storage(github, current, self.all_decisions(current),
                                     lambda: {"main": "1", "dev": "2", "gone-a": "3"})
        self.assertEqual(github.deleted, ["actions/runs/1", "actions/artifacts/11"])
        self.assertEqual(sorted(d.key for d, _ in outcome.kept_late), ["12", "7"])
        self.assertEqual([d.key for d, _ in outcome.failed], ["8"])

    def test_a_dry_run_deletes_nothing_and_plans_no_branch(self) -> None:
        current = self.mixed_state()
        current.branches[SNAPSHOT] = "a" * 40
        current.commits["a" * 40] = snapshot_commit()
        current.runs.append(run(4, branch=RUNNER, event="workflow_dispatch", title=f"proof h4 {TREE} k",
                                created=ago(days=2), updated=ago(days=2)))
        github = FakeGitHub()

        class Store:
            def close(self) -> None:
                pass

        out = io.StringIO()
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(TOOL, "GitHub", lambda repo: github), \
                mock.patch.object(TOOL, "CommitStore", Store), \
                mock.patch.object(TOOL, "collect", lambda *args, **kwargs: current), \
                mock.patch.object(TOOL, "remote_refs", lambda url: ({}, set())), \
                contextlib.redirect_stdout(out):
            output_file = Path(folder) / "github_output.txt"
            code = TOOL.main(["prune", "--dry-run", "--github-output", str(output_file)])
            written = output_file.read_text(encoding="utf-8")
        self.assertEqual(code, 0)
        self.assertEqual(github.deleted, [])
        self.assertEqual(written, "branch-plan=[]\n")
        summary = out.getvalue()
        self.assertIn("dry run: nothing was deleted", summary)
        for line in ("run      1 ci.yml dev", "artifact 11 orphan", "cache    7 refs/heads/gone-a",
                     f"branch   {SNAPSHOT}"):
            self.assertIn(line, summary)


class WorkflowTests(unittest.TestCase):
    def test_a_manual_run_is_a_dry_run_unless_turned_off(self) -> None:
        text = WORKFLOW_PATH.read_text(encoding="utf-8")
        self.assertRegex(text, r"dry-run:\n\s+description: [^\n]+\n\s+type: boolean\n\s+default: true\n")
        self.assertIn("DRY_RUN: ${{ github.event_name == 'workflow_dispatch' && inputs.dry-run }}", text)
        for line in re.findall(r"^\s*(?:- )?uses: (\S+)", text, re.MULTILINE):
            self.assertRegex(line, r"^[\w.-]+/[\w.-]+@[0-9a-f]{40}$")


if __name__ == "__main__":
    unittest.main()
