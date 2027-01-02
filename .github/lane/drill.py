"""Lane lint-hand: build and run the named unit tests, then plant each drill and see them fail.

Usage: drill.py <drills.json> [part of]   (run from the repository root, after Configure)
{"tests": [...], "drills": [{"id", "tests": [...], "expect": [...], "edits": [[file, old, new]]}]}
"expect" is {test: [functions]}: each function must pass under ctest on the clean build and fail
under ctest on the mutant, read from the result file the test writes. A function with no result
(the program ended before it) is run on its own. A mutant that does not build proves nothing.
"probe" is [[test, function], ...]: run once elevated, outside ctest, and only printed.
"""
import json
import os
import pathlib
import re
import subprocess
import sys
import time

LOGS = pathlib.Path("lane-logs")
LOGS.mkdir(exist_ok=True)


def run(command, log):
    with open(LOGS / log, "w", encoding="utf-8", errors="replace") as handle:
        code = subprocess.run(command, stdout=handle, stderr=subprocess.STDOUT, check=False).returncode
    return code, (LOGS / log).read_text(encoding="utf-8", errors="replace")


def build(targets, log):
    return run(["msbuild", "build/SAK_Utility.sln", "/m", "/nologo", "/verbosity:minimal",
                "/p:Configuration=Release", "/p:Platform=x64", "/t:" + ";".join(targets)], log)


def results(name, log):
    """{function: PASS or FAIL!} from the result file, which is kept with the logs."""
    path = pathlib.Path("build/test_results") / f"{name}.txt"
    if not path.exists():
        return {}
    text = path.read_text(encoding="utf-8", errors="replace")
    (LOGS / f"{pathlib.Path(log).stem}-{name}.txt").write_text(text, encoding="utf-8")
    found = {}
    for line in text.splitlines():
        hit = re.match(r"(PASS|FAIL!)\s*: [\w:]+::(\w+)\(", line)
        if hit and found.get(hit[2]) != "FAIL!":
            found[hit[2]] = hit[1]
    return found


def test(names, log):
    for name in names:
        (pathlib.Path("build/test_results") / f"{name}.txt").unlink(missing_ok=True)
    regex = "^(" + "|".join(names) + ")$"
    return run(["pwsh", "-NoProfile", "-NonInteractive", "-Command",
                "& scripts/invoke_unelevated.ps1 -FilePath ctest -- --interactive-debug-mode 0 "
                "--test-dir build -C Release --output-on-failure --no-tests=error --timeout 600 "
                f"-R '{regex}'; exit $LASTEXITCODE"], log)


def function_passes(name, function, show=False):
    """Run one test function of one executable; a QtTest program's exit code counts its failures."""
    env = dict(os.environ)
    env["PATH"] = os.path.join(os.environ["QT_ROOT_DIR"], "bin") + os.pathsep + env["PATH"]
    env["QT_QPA_PLATFORM"] = "offscreen"
    folder = pathlib.Path("build/Release").resolve()
    done = subprocess.run([str(folder / f"{name}.exe"), function], env=env, cwd=folder,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False, timeout=600)
    if show:
        print(f"PROBE {name} {function}: exit {done.returncode}")
        print(done.stdout.decode("utf-8", errors="replace")[-6000:])
    return done.returncode == 0


def main():
    spec = json.loads(pathlib.Path(sys.argv[1]).read_text(encoding="utf-8"))
    if len(sys.argv) > 3:
        spec["drills"] = spec["drills"][int(sys.argv[2])::int(sys.argv[3])]
    bad = 0
    code, text = build(spec["tests"], "build-clean.log")
    print("BUILD EXIT", code)
    if code != 0:
        print("\n".join(line for line in text.splitlines() if ": error " in line or "fatal error" in line)[:20000])
        return 1
    code, text = test(spec["tests"], "test-clean.log")
    print("CTEST EXIT", code)
    print(text[-6000:])
    if code != 0:
        print("\n".join(line for line in text.splitlines() if "FAIL!" in line or "Loc:" in line))
        bad += 1
    clean = {name: results(name, "test-clean.log") for name in spec["tests"]}
    for name, function in spec.get("probe", []):
        function_passes(name, function, show=True)
    for drill in spec["drills"]:
        for name, functions in drill["expect"].items():
            for function in functions:
                if clean[name].get(function) != "PASS":
                    print(f"CLEAN {name} {function}: {clean[name].get(function)} without a mutant")
                    bad += 1
        originals = []
        problem = ""
        try:
            for name, old, new in drill["edits"]:
                path = pathlib.Path(name)
                raw = path.read_bytes()
                body = raw.decode("utf-8").replace("\r\n", "\n")
                if body.count(old) != 1:
                    problem = f"{body.count(old)} matches in {name}"
                    break
                originals.append((path, raw))
                body = body.replace(old, new)
                path.write_bytes((body.replace("\n", "\r\n") if b"\r\n" in raw else body).encode("utf-8"))
            if not problem:
                time.sleep(2)
                code, text = build(drill["tests"], f"build-{drill['id']}.log")
                if code != 0:
                    problem = "the mutant does not build: " + "; ".join(
                        line.strip() for line in text.splitlines() if ": error " in line)[:1500]
            if not problem:
                code, text = test(drill["tests"], f"test-{drill['id']}.log")
                seen = {name: results(name, f"test-{drill['id']}.log") for name in drill["tests"]}
                missing = [f"{name}::{function}" for name, functions in drill["expect"].items()
                           for function in functions
                           if seen[name].get(function) == "PASS" or
                           (function not in seen[name] and function_passes(name, function))]
                fails = [line for line in text.splitlines() if "***" in line]
                fails += [f"{name}::{function} FAIL!" for name in seen
                          for function, state in seen[name].items() if state == "FAIL!"]
                print(f"DRILL {drill['id']}: ctest exit {code}")
                print("\n".join("    " + line for line in fails))
                if code == 0:
                    problem = "the tests still pass"
                elif missing:
                    problem = f"still passes: {missing}"
        finally:
            for path, raw in originals:
                path.write_bytes(raw)
                os.utime(path, None)
        print(f"DRILL {drill['id']}: {'NOT PROVEN -- ' + problem if problem else 'RED as expected'}")
        bad += bool(problem)
    if spec["drills"]:
        code, text = build(spec["tests"], "build-restored.log")
        print("RESTORED BUILD EXIT", code)
        bad += code != 0
        code, text = test(spec["tests"], "test-restored.log")
        print("RESTORED CTEST EXIT", code)
        print(text[-3000:])
        bad += code != 0
    return 1 if bad else 0


sys.exit(main())
