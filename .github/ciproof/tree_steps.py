#!/usr/bin/env python3
"""Runs steps of the TESTED TREE's own workflow file (lane proof kit, lane CIPROOF).

The kit's workflow orchestrates the jobs (build once, shards, drills, tidy), but what a gate IS
belongs to the tree under test: its static gates, its Configure line, its standard-user
environment, its post-build gates, its test step, its elevated steps and its T2 audit. This script
reads .github/workflows/ci.yml from the checked-out tree and runs the selected `run:` steps of one
job the way the Actions runner would: the same pwsh wrapper, the workflow, job and step `env:`,
`if:` conditions, `${{ }}` expressions, and the GITHUB_OUTPUT / GITHUB_ENV / GITHUB_PATH files.

It fails closed (exit 3) on anything it cannot reproduce: an unknown `uses:` step in the selected
range, a shell it does not know, an expression it cannot evaluate, or a selection that matches no
step. Exit 1: a step failed. Exit 0: every selected step succeeded or was skipped by its `if:`.

`uses:` steps in the range that the kit's workflow performs itself (checkout, cache, artifacts,
the toolchain action) are recorded as "handled by the kit" with outcome success.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

HANDLED_USES = (
    "actions/checkout@",
    "actions/cache@",
    "actions/upload-artifact@",
    "actions/download-artifact@",
    "./.github/actions/windows-build-env",
)
STATUS_FUNCTIONS = ("success", "failure", "always", "cancelled")
KNOWN_ROOTS = ("matrix", "strategy", "steps", "needs", "runner", "github", "env", "inputs")


class Unsupported(Exception):
    """Something the kit cannot reproduce faithfully."""


def load_yaml(path: Path):
    try:
        import yaml  # type: ignore
    except ImportError:
        for extra in ([], ["--user"], ["--user", "--break-system-packages"]):
            code = subprocess.run([sys.executable, "-m", "pip", "install", "--quiet",
                                   "--disable-pip-version-check", *extra, "pyyaml==6.0.3"],
                                  check=False).returncode
            if code == 0:
                break
        import importlib
        import site
        importlib.invalidate_caches()
        user_site = site.getusersitepackages()
        if user_site not in sys.path:
            sys.path.append(user_site)
        import yaml  # type: ignore
    with open(path, encoding="utf-8") as handle:
        return yaml.safe_load(handle)


# --------------------------------------------------------------------------------------------
# GitHub Actions expressions (the subset workflows of this repository use; anything else raises)
# --------------------------------------------------------------------------------------------

TOKEN_RE = re.compile(r"""
    (?P<ws>\s+)
  | (?P<str>'(?:[^']|'')*')
  | (?P<num>-?\d+(?:\.\d+)?)
  | (?P<op>\|\||&&|==|!=|<=|>=|<|>|!|\(|\)|\[|\]|,|\.)
  | (?P<id>[A-Za-z_][A-Za-z0-9_-]*)
""", re.VERBOSE)


def tokenize(text: str) -> list[tuple[str, str]]:
    tokens = []
    position = 0
    while position < len(text):
        match = TOKEN_RE.match(text, position)
        if not match:
            raise Unsupported(f"expression character not understood at {position}: {text!r}")
        position = match.end()
        kind = match.lastgroup
        if kind == "ws":
            continue
        tokens.append((kind, match.group()))
    return tokens


def truthy(value) -> bool:
    return not (value is None or value is False or value == 0 or value == "")


def to_number(value):
    if value is None:
        return 0
    if isinstance(value, bool):
        return 1 if value else 0
    if isinstance(value, (int, float)):
        return value
    if isinstance(value, str):
        if value.strip() == "":
            return 0
        try:
            return float(value)
        except ValueError:
            return float("nan")
    return float("nan")


def loose_equal(left, right) -> bool:
    if isinstance(left, str) and isinstance(right, str):
        return left.lower() == right.lower()
    if type(left) is type(right) or (isinstance(left, (int, float)) and isinstance(right, (int, float))
                                     and not isinstance(left, bool) and not isinstance(right, bool)):
        return left == right
    a, b = to_number(left), to_number(right)
    return a == b


def to_text(value) -> str:
    if value is None:
        return ""
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    if isinstance(value, (dict, list)):
        return json.dumps(value)
    return str(value)


class Evaluator:
    def __init__(self, tokens: list[tuple[str, str]], context: dict, status: str, text: str) -> None:
        self.tokens = tokens
        self.index = 0
        self.context = context
        self.status = status
        self.text = text

    def peek(self):
        return self.tokens[self.index] if self.index < len(self.tokens) else (None, None)

    def take(self, value=None):
        kind, token = self.peek()
        if kind is None or (value is not None and token != value):
            raise Unsupported(f"expression not understood near token {self.index}: {self.text!r}")
        self.index += 1
        return kind, token

    def parse(self):
        value = self.parse_or()
        if self.index != len(self.tokens):
            raise Unsupported(f"expression has trailing tokens: {self.text!r}")
        return value

    def parse_or(self):
        value = self.parse_and()
        while self.peek()[1] == "||":
            self.take()
            right = self.parse_and()
            value = value if truthy(value) else right
        return value

    def parse_and(self):
        value = self.parse_compare()
        while self.peek()[1] == "&&":
            self.take()
            right = self.parse_compare()
            value = right if truthy(value) else value
        return value

    def parse_compare(self):
        left = self.parse_unary()
        operator = self.peek()[1]
        if operator in ("==", "!=", "<", ">", "<=", ">="):
            self.take()
            right = self.parse_unary()
            if operator == "==":
                return loose_equal(left, right)
            if operator == "!=":
                return not loose_equal(left, right)
            a, b = to_number(left), to_number(right)
            return {"<": a < b, ">": a > b, "<=": a <= b, ">=": a >= b}[operator]
        return left

    def parse_unary(self):
        if self.peek()[1] == "!":
            self.take()
            return not truthy(self.parse_unary())
        return self.parse_primary()

    def parse_primary(self):
        kind, token = self.peek()
        if kind == "str":
            self.take()
            return token[1:-1].replace("''", "'")
        if kind == "num":
            self.take()
            number = float(token)
            return int(number) if number.is_integer() else number
        if token == "(":
            self.take()
            value = self.parse_or()
            self.take(")")
            return value
        if kind == "id":
            self.take()
            if token in ("true", "false"):
                return token == "true"
            if token == "null":
                return None
            if self.peek()[1] == "(":
                return self.call(token)
            return self.lookup(token)
        raise Unsupported(f"expression not understood: {self.text!r}")

    def call(self, name: str):
        self.take("(")
        arguments = []
        while self.peek()[1] != ")":
            arguments.append(self.parse_or())
            if self.peek()[1] == ",":
                self.take()
        self.take(")")
        lowered = name.lower()
        if lowered == "success":
            return self.status == "success"
        if lowered == "failure":
            return self.status == "failure"
        if lowered == "always":
            return True
        if lowered == "cancelled":
            return False
        if lowered == "contains" and len(arguments) == 2:
            hay, needle = arguments
            if isinstance(hay, list):
                return any(loose_equal(item, needle) for item in hay)
            return to_text(needle).lower() in to_text(hay).lower()
        if lowered == "startswith" and len(arguments) == 2:
            return to_text(arguments[0]).lower().startswith(to_text(arguments[1]).lower())
        if lowered == "endswith" and len(arguments) == 2:
            return to_text(arguments[0]).lower().endswith(to_text(arguments[1]).lower())
        if lowered == "format" and arguments:
            text = to_text(arguments[0])
            for number, argument in enumerate(arguments[1:]):
                text = text.replace("{" + str(number) + "}", to_text(argument))
            return text
        raise Unsupported(f"expression function {name}() is not reproduced by the kit: {self.text!r}")

    def lookup(self, root: str):
        if root not in KNOWN_ROOTS:
            raise Unsupported(f"expression context '{root}' is not reproduced by the kit: {self.text!r}")
        value = self.context.get(root)
        while True:
            token = self.peek()[1]
            if token == ".":
                self.take()
                kind, name = self.take()
                if kind not in ("id", "num"):
                    raise Unsupported(f"expression not understood: {self.text!r}")
                key = name
            elif token == "[":
                self.take()
                key = to_text(self.parse_or())
                self.take("]")
            else:
                return value
            if isinstance(value, dict):
                value = value.get(key)
            else:
                value = None


def evaluate(text: str, context: dict, status: str):
    return Evaluator(tokenize(text), context, status, text).parse()


TEMPLATE_RE = re.compile(r"\$\{\{(.*?)\}\}", re.DOTALL)


def render(text, context: dict, status: str) -> str:
    return TEMPLATE_RE.sub(lambda match: to_text(evaluate(match.group(1).strip(), context, status)),
                           to_text(text))


def condition(step: dict, context: dict, status: str) -> bool:
    raw = step.get("if")
    if raw is None:
        return status == "success"
    if isinstance(raw, bool):
        return raw and status == "success"
    text = str(raw).strip()
    whole = TEMPLATE_RE.fullmatch(text)
    if whole:
        text = whole.group(1).strip()
    elif "${{" in text:
        raise Unsupported(f"an if: mixing text and an expression is not reproduced: {raw!r}")
    has_status = re.search(r"\b(" + "|".join(STATUS_FUNCTIONS) + r")\s*\(", text) is not None
    value = truthy(evaluate(text, context, status))
    return value if has_status else (status == "success" and value)


# --------------------------------------------------------------------------------------------
# Step selection and execution
# --------------------------------------------------------------------------------------------

def set_path(context: dict, dotted: str, value) -> None:
    parts = dotted.split(".")
    node = context
    for part in parts[:-1]:
        node = node.setdefault(part, {})
    node[parts[-1]] = value


def parse_value(text: str):
    try:
        return json.loads(text)
    except ValueError:
        return text


def select_steps(steps: list[dict], args: argparse.Namespace) -> list[int]:
    def find(key: str, value: str) -> int:
        hits = [i for i, step in enumerate(steps) if str(step.get(key, "")) == value]
        if len(hits) != 1:
            raise Unsupported(f"the tree's job '{args.job}' has {len(hits)} step(s) with {key} '{value}'")
        return hits[0]

    start, stop = 0, len(steps)
    if args.from_id:
        start = find("id", args.from_id)
    if args.from_name:
        start = find("name", args.from_name)
    if args.after_id:
        start = find("id", args.after_id) + 1
    if args.until_name:
        stop = find("name", args.until_name)
    chosen = list(range(start, stop))
    if args.only_id or args.only_name:
        wanted = [find("id", value) for value in args.only_id] + \
                 [find("name", value) for value in args.only_name]
        chosen = [i for i in chosen if i in wanted]
    chosen = [i for i in chosen if str(steps[i].get("name", "")) not in args.skip_name]
    if not chosen:
        raise Unsupported(f"the selection matches no step of the tree's job '{args.job}'")
    return chosen


def parse_file_commands(path: Path) -> dict[str, str]:
    if not path.is_file():
        return {}
    text = path.read_text(encoding="utf-8-sig", errors="replace").replace("\r\n", "\n")
    values: dict[str, str] = {}
    lines = text.split("\n")
    index = 0
    while index < len(lines):
        line = lines[index]
        index += 1
        if not line.strip():
            continue
        heredoc = re.match(r"^([^=<]+)<<(.+)$", line)
        if heredoc:
            name, delimiter = heredoc.group(1), heredoc.group(2)
            body = []
            while index < len(lines) and lines[index] != delimiter:
                body.append(lines[index])
                index += 1
            index += 1
            values[name] = "\n".join(body)
        elif "=" in line:
            name, value = line.split("=", 1)
            values[name] = value
    return values


def shell_command(shell: str | None, script: Path) -> list[str]:
    shell = (shell or "pwsh").strip()
    if shell == "pwsh":
        return ["pwsh", "-command", f". '{script}'"]
    if shell == "powershell":
        return ["powershell", "-command", f". '{script}'"]
    if shell == "bash":
        return ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", str(script)]
    if shell == "python":
        return [sys.executable, str(script)]
    raise Unsupported(f"shell '{shell}' is not reproduced by the kit")


def script_text(shell: str | None, run: str) -> tuple[str, str]:
    shell = (shell or "pwsh").strip()
    if shell in ("pwsh", "powershell"):
        # What the Actions runner wraps a PowerShell step in.
        return ("$ErrorActionPreference = 'stop'\n" + run +
                "\nif ((Test-Path -LiteralPath variable:\\LASTEXITCODE)) { exit $LASTEXITCODE }\n", ".ps1")
    if shell == "bash":
        return run, ".sh"
    if shell == "python":
        return run, ".py"
    raise Unsupported(f"shell '{shell}' is not reproduced by the kit")


def run_step(command: list[str], cwd: Path, environment: dict, timeout_minutes, log_path: Path | None) -> int:
    """Runs one step. With a log path its output goes to the job log AND to that file (ctest
    overwrites its own LastTest.log when the tree records its registration, so the step's output
    is the only record of which tests passed). 124 = the step's own timeout-minutes ran out."""
    seconds = float(timeout_minutes) * 60 if timeout_minutes else None
    if log_path is None:
        try:
            return subprocess.run(command, cwd=cwd, env=environment, check=False, timeout=seconds).returncode
        except subprocess.TimeoutExpired:
            print(f"step timed out after {timeout_minutes} minute(s)")
            return 124
    log_path.parent.mkdir(parents=True, exist_ok=True)
    process = subprocess.Popen(command, cwd=cwd, env=environment, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
    assert process.stdout is not None

    def pump() -> None:
        with open(log_path, "wb") as handle:
            for line in iter(process.stdout.readline, b""):
                sys.stdout.buffer.write(line)
                sys.stdout.buffer.flush()
                handle.write(line)
                handle.flush()

    reader = threading.Thread(target=pump, daemon=True)
    reader.start()
    try:
        code = process.wait(timeout=seconds)
    except subprocess.TimeoutExpired:
        process.kill()
        code = 124
        print(f"step timed out after {timeout_minutes} minute(s)")
    # A grandchild that outlives the step can hold the pipe open; the step is over all the same.
    reader.join(30)
    return code


def static_env(mapping, context: dict, where: str) -> dict[str, str]:
    result = {}
    for key, value in (mapping or {}).items():
        try:
            result[str(key)] = render(value, context, "success")
        except Unsupported as error:
            raise Unsupported(f"{where} env {key}: {error}") from error
    return result


def export_env(workflow: dict, overrides: dict[str, str]) -> int:
    values = static_env(workflow.get("env"), {root: {} for root in KNOWN_ROOTS}, "workflow")
    values.update(overrides)
    target = os.environ.get("GITHUB_ENV")
    for key, value in values.items():
        if "\n" in value:
            raise Unsupported(f"workflow env {key} spans lines")
        print(f"tree env: {key}={value}")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            for key, value in values.items():
                handle.write(f"{key}={value}\n")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--workflow", default=".github/workflows/ci.yml")
    parser.add_argument("--job", action="append", default=[],
                        help="job id in the tree's workflow; repeat for fallbacks (first present wins)")
    parser.add_argument("--export-env", action="store_true",
                        help="append the tree workflow's env block to GITHUB_ENV and stop")
    parser.add_argument("--from-id", default="")
    parser.add_argument("--from-name", default="")
    parser.add_argument("--after-id", default="")
    parser.add_argument("--until-name", default="")
    parser.add_argument("--only-id", action="append", default=[])
    parser.add_argument("--only-name", action="append", default=[])
    parser.add_argument("--skip-name", action="append", default=[])
    parser.add_argument("--ignore-if", action="store_true",
                        help="run the selected steps whatever their if: says")
    parser.add_argument("--set", action="append", default=[], metavar="CONTEXT.PATH=VALUE")
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE",
                        help="wins over the tree's workflow, job and step env")
    parser.add_argument("--results", default="")
    parser.add_argument("--log-dir", default="", help="also keep each step's output as a file here")
    parser.add_argument("--label", default="", help="a name for this invocation in the results file")
    parser.add_argument("--dry-run", action="store_true",
                        help="check the selection can be reproduced; run nothing")
    args = parser.parse_args()
    try:
        sys.stdout.reconfigure(line_buffering=True, errors="replace")
    except (AttributeError, ValueError):
        pass

    root = Path.cwd()
    try:
        workflow = load_yaml(root / args.workflow)
        overrides = dict(item.split("=", 1) for item in args.env)
        if args.export_env:
            return export_env(workflow, overrides)
        jobs = workflow.get("jobs") or {}
        job_id = next((name for name in args.job if name in jobs), None)
        if job_id is None:
            raise Unsupported(f"the tree's workflow has none of the jobs {args.job}")
        args.job = job_id
        job = jobs[job_id]
        steps = job.get("steps") or []
        chosen = select_steps(steps, args)

        context: dict = {root_name: {} for root_name in KNOWN_ROOTS}
        context["runner"] = {"os": "Windows" if os.name == "nt" else "Linux", "arch": "X64",
                             "temp": os.environ.get("RUNNER_TEMP", tempfile.gettempdir()),
                             "tool_cache": os.environ.get("RUNNER_TOOL_CACHE", "")}
        context["github"] = {"workspace": str(root), "repository": os.environ.get("GITHUB_REPOSITORY", ""),
                             "run_id": os.environ.get("GITHUB_RUN_ID", ""),
                             "event_name": "workflow_dispatch", "workflow": to_text(workflow.get("name"))}
        for item in args.set:
            dotted, value = item.split("=", 1)
            set_path(context, dotted, parse_value(value))
        # Steps before the range were done by the kit's workflow or by an earlier invocation.
        for index, step in enumerate(steps):
            if index < chosen[0] and step.get("id"):
                context["steps"].setdefault(str(step["id"]), {"outcome": "success", "conclusion": "success",
                                                              "outputs": {}})
        base_env = static_env(workflow.get("env"), context, "workflow")
        base_env.update(static_env(job.get("env"), context, f"job {job_id}"))
        context["env"] = dict(base_env)
        default_shell = ((workflow.get("defaults") or {}).get("run") or {}).get("shell") or \
                        ((job.get("defaults") or {}).get("run") or {}).get("shell")

        # Preflight: everything in the range must be reproducible before anything runs.
        for index in chosen:
            step = steps[index]
            name = str(step.get("name") or step.get("id") or f"step {index}")
            if "uses" in step:
                if not str(step["uses"]).startswith(HANDLED_USES):
                    raise Unsupported(f"step '{name}' uses {step['uses']}, which the kit does not perform")
                continue
            if "run" not in step:
                raise Unsupported(f"step '{name}' has neither run nor uses")
            script_text(step.get("shell") or default_shell, "")
            if not args.ignore_if:
                condition(step, context, "success")
            static_env(step.get("env"), context, f"step '{name}'")
            render(step["run"], context, "success")
            if step.get("working-directory"):
                render(step["working-directory"], context, "success")
    except Unsupported as error:
        print(f"::error::LANE PROOF KIT cannot reproduce the tree's workflow: {error}")
        return 3

    results = []
    status = "success"
    unsupported = False
    live_env = dict(os.environ)
    real_env_file = os.environ.get("GITHUB_ENV")
    real_path_file = os.environ.get("GITHUB_PATH")
    scratch = Path(tempfile.mkdtemp(prefix="ciproof-steps-"))
    for index in chosen:
        step = steps[index]
        name = str(step.get("name") or step.get("id") or f"step {index}")
        step_id = str(step.get("id") or "")
        record = {"job": job_id, "name": name, "id": step_id, "outcome": "", "exit_code": None,
                  "seconds": 0.0, "note": ""}
        results.append(record)
        if "uses" in step:
            record["outcome"] = "success"
            record["note"] = f"handled by the kit's workflow ({step['uses'].split('@')[0]})"
            if step_id:
                context["steps"][step_id] = {"outcome": "success", "conclusion": "success", "outputs": {}}
            print(f"[tree step] {name}: handled by the kit's workflow")
            continue
        try:
            wanted = True if args.ignore_if else condition(step, context, status)
            step_env = static_env(step.get("env"), context, f"step '{name}'")
            run = render(step["run"], context, status)
            shell = step.get("shell") or default_shell
            body, suffix = script_text(shell, run)
            cwd = root / render(step["working-directory"], context, status) \
                if step.get("working-directory") else root
        except Unsupported as error:
            print(f"::error::LANE PROOF KIT cannot reproduce step '{name}': {error}")
            record["outcome"] = "failure"
            record["note"] = f"unsupported: {error}"
            status = "failure"
            unsupported = True
            continue
        if not wanted:
            record["outcome"] = "skipped"
            record["note"] = f"if: {step.get('if')}"
            if step_id:
                context["steps"][step_id] = {"outcome": "skipped", "conclusion": "skipped", "outputs": {}}
            print(f"[tree step] {name}: skipped by its if:")
            continue
        if args.dry_run:
            record["outcome"] = "success"
            record["note"] = "dry run"
            if step_id:
                context["steps"][step_id] = {"outcome": "success", "conclusion": "success", "outputs": {}}
            print(f"[tree step] {name}: would run ({(shell or 'pwsh')}, {len(run.splitlines())} line(s))")
            continue

        script = scratch / f"step-{index}{suffix}"
        script.write_text(body, encoding="utf-8", newline="\n")
        files = {key: scratch / f"step-{index}-{key}.txt" for key in ("output", "env", "path")}
        for path in files.values():
            path.write_text("", encoding="utf-8")
        environment = dict(live_env)
        environment.update(base_env)
        environment.update(step_env)
        environment.update(overrides)
        environment["GITHUB_OUTPUT"] = str(files["output"])
        environment["GITHUB_ENV"] = str(files["env"])
        environment["GITHUB_PATH"] = str(files["path"])
        print(f"::group::[tree step] {name}", flush=True)
        started = time.time()
        log_path = None
        if args.log_dir:
            safe = re.sub(r"[^A-Za-z0-9]+", "-", name).strip("-")[:60]
            log_path = Path(args.log_dir) / f"{(args.label or job_id)}-{index:02d}-{safe}.log"
            record["log"] = log_path.name
        sys.stdout.flush()
        code = run_step(shell_command(shell, script), cwd, environment, step.get("timeout-minutes"), log_path)
        record["seconds"] = round(time.time() - started, 1)
        record["exit_code"] = code
        print("::endgroup::", flush=True)
        outcome = "success" if code == 0 else "failure"
        record["outcome"] = outcome
        print(f"[tree step] {name}: {outcome} (exit {code}, {record['seconds']} s)", flush=True)
        if outcome == "failure":
            print(f"::error::tree step failed: {name} (exit {code})")
        outputs = parse_file_commands(files["output"])
        if step_id:
            conclusion = "success" if (outcome == "success" or step.get("continue-on-error")) else "failure"
            context["steps"][step_id] = {"outcome": outcome, "conclusion": conclusion, "outputs": outputs}
        added_env = parse_file_commands(files["env"])
        if added_env:
            live_env.update(added_env)
            if real_env_file:
                with open(real_env_file, "a", encoding="utf-8") as handle:
                    handle.write(files["env"].read_text(encoding="utf-8-sig"))
        added_path = [line.strip() for line in
                      files["path"].read_text(encoding="utf-8-sig").splitlines() if line.strip()]
        if added_path:
            live_env["PATH"] = os.pathsep.join(added_path[::-1] + [live_env.get("PATH", "")])
            if real_path_file:
                with open(real_path_file, "a", encoding="utf-8") as handle:
                    handle.write("\n".join(added_path) + "\n")
        if outcome == "failure" and not step.get("continue-on-error"):
            status = "failure"

    if args.results:
        path = Path(args.results)
        path.parent.mkdir(parents=True, exist_ok=True)
        existing = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else []
        existing.append({"label": args.label or job_id, "job": job_id, "status": status,
                         "dry_run": args.dry_run, "steps": results})
        path.write_text(json.dumps(existing, indent=1) + "\n", encoding="utf-8")
    ran = sum(1 for r in results if r["outcome"] == "success" and not r["note"].startswith("handled"))
    failed = [r["name"] for r in results if r["outcome"] == "failure"]
    print(f"[tree steps] job {job_id}: {ran} ran green, {len(failed)} failed, "
          f"{sum(1 for r in results if r['outcome'] == 'skipped')} skipped by if:")
    if unsupported:
        return 3
    return 0 if status == "success" else 1


if __name__ == "__main__":
    sys.exit(main())
