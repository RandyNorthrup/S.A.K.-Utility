"""Lane proof kit v4.7 (v4.7.1): fetch a base-build artifact (base-build-tar / web-build-tar) without the
download-artifact action, whose transfer only gives up when NO data arrives for 30 s, so a connection
that trickles runs for an hour (actions/toolkit PR #2584; INT runs 46836191596 and 46852962697).

    python fetch_base.py --name base-build-tar --run <run id> --dest <dir>

1. The artifact's id and size_in_bytes come from the REST API (GH_TOKEN from the environment, sent
   only in a request header).
2. Every attempt resolves the zip endpoint again for a fresh signed URL (it expires after about a
   minute) and asks for the bytes it does not have yet (HTTP Range), so a retry resumes from the byte
   it reached and never reuses an expired URL.
3. An attempt is aborted, and the next one starts, when no data arrives for 30 s or when less than
   1 MiB/s arrived on average over the trailing 30 s (checked after its first 30 s). The last attempt
   runs without the rate check.
4. Progress (bytes, percent, rate) about every 30 s, and a final line with the time and average rate.
5. Free space is checked before the download (zip plus what it extracts to) and again before the
   extract, with the real uncompressed size from the zip's own directory.
6. Before anything is extracted, the file's size must equal size_in_bytes; then every member is
   extracted with its CRC-32 checked (a mismatch fails, and the partial output is removed).
The token and the signed URL are never printed: errors show only an HTTP status or an error class.
The step that runs this keeps its 10-minute limit and one retry as a backstop (a second run of this
script resumes from the bytes already on disk).

Self-test switches (scratch runner only; the published workflow never sets CIPROOF_FETCH_TEST):
  throttle  attempt 1 reads at about 200 KiB/s, so the trickle check must abort it;
  expire    attempt 1 stops after 256 MiB and asks for the rest with a STALE copy of its signed URL
            (expiry moved into the past, so the storage service must refuse it, HTTP 403); the next
            try resolves a fresh URL and resumes from the byte reached. (A real URL lasts about 10
            minutes, longer than the step's limit, so the self-test cannot simply wait it out.)
  mismatch  one byte is cut off the finished file, so the size check must fail before extracting;
  slow      every try reads at about 3 MiB/s (healthy but slow): the fetch must finish, not be cut;
  flip      one byte in the middle of the finished file is changed (same size), so the CRC-32 check
            must fail during the streamed extract and the partial build/ must be removed.

With --unpack-into DIR (the workspace) and a zip that holds one .tar, the tar is streamed straight from
the zip into tar.exe -xmf - in DIR (no 12.75 GB intermediate tar on disk); zipfile checks the CRC-32 as
it reads, and on any failure the partly extracted DIR/build is removed. A flag file
<dest>/<member>.streamed tells unpack_base.ps1 that the tree is already extracted.
"""
import argparse
import json
import os
import shutil
import sys
import time
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

API = os.environ.get("GITHUB_API_URL", "https://api.github.com")
REPO = os.environ.get("GITHUB_REPOSITORY", "")
CHUNK = 1 << 20
IDLE_SECONDS = 30
WINDOW = 30
MIN_RATE = 1 << 20          # bytes per second over the trailing window
ATTEMPTS = 8
# Kit v4.7.1: this script owns the time. The step around it has only a 40-minute backstop for a
# crash; the download and the extract each have their own budget, and a slow-but-healthy transfer
# (above the trickle floor) is never cut by a wall clock (run 46887828617: the old 10-minute step
# limit killed a transfer at 3-10 MiB/s, then killed the extract).
DOWNLOAD_BUDGET = 27 * 60
EXTRACT_BUDGET = 10 * 60
REPORT_EVERY = 30
TEST = os.environ.get("CIPROOF_FETCH_TEST", "")


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def api(path: str):
    request = urllib.request.Request(f"{API}{path}", headers={
        "Authorization": f"Bearer {os.environ.get('GH_TOKEN', '')}",
        "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.load(response)


def find_artifact(name: str, run: str) -> dict:
    data = api(f"/repos/{REPO}/actions/runs/{run}/artifacts?name={name}&per_page=100")
    found = [a for a in data.get("artifacts", []) if a.get("name") == name and not a.get("expired")]
    if not found:
        raise SystemExit(f"FETCH FAILED: run {run} holds no unexpired artifact named {name}")
    return max(found, key=lambda a: a.get("created_at", ""))


def signed_url(artifact_id: int) -> str:
    """A fresh signed download URL; never printed."""
    opener = urllib.request.build_opener(NoRedirect)
    request = urllib.request.Request(f"{API}/repos/{REPO}/actions/artifacts/{artifact_id}/zip", headers={
        "Authorization": f"Bearer {os.environ.get('GH_TOKEN', '')}",
        "Accept": "application/vnd.github+json"})
    try:
        opener.open(request, timeout=30)
    except urllib.error.HTTPError as error:
        if error.code in (301, 302, 303, 307, 308) and error.headers.get("Location"):
            return error.headers["Location"]
        raise RuntimeError(f"the zip endpoint answered HTTP {error.code}") from None
    raise RuntimeError("the zip endpoint gave no redirect")


def valid_until(url: str) -> str:
    """The signed URL's expiry time (its 'se' field): not secret, unlike the signature."""
    import urllib.parse
    return urllib.parse.parse_qs(urllib.parse.urlsplit(url).query).get("se", ["?"])[0]


def stale_copy(url: str) -> str:
    import urllib.parse
    parts = urllib.parse.urlsplit(url)
    query = urllib.parse.parse_qs(parts.query, keep_blank_values=True)
    query["se"] = ["2000-01-01T00:00:00Z"]
    return urllib.parse.urlunsplit(parts._replace(query=urllib.parse.urlencode(query, doseq=True)))


def human(n: float) -> str:
    return f"{n / (1 << 20):,.0f} MiB"


def free_bytes(path: Path) -> int:
    return shutil.disk_usage(path).free


class Abort(Exception):
    pass


class RangeFile:
    """A read-only, seekable view of the remote zip through HTTP Range requests, so zipfile can read
    its central directory (the exact extracted size) before anything is downloaded."""

    def __init__(self, url: str, size: int):
        self.url, self.size, self.pos = url, size, 0

    def seekable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=0):
        self.pos = offset if whence == 0 else self.pos + offset if whence == 1 else self.size + offset
        return self.pos

    def read(self, n=-1):
        end = self.size if n is None or n < 0 else min(self.size, self.pos + n)
        if end <= self.pos:
            return b""
        request = urllib.request.Request(self.url, headers={"Range": f"bytes={self.pos}-{end - 1}"})
        with urllib.request.urlopen(request, timeout=IDLE_SECONDS) as response:
            data = response.read()
        self.pos += len(data)
        return data


def extracted_size(artifact_id: int, total: int) -> int:
    """The zip's own uncompressed total, read from its central directory (a few KiB)."""
    with zipfile.ZipFile(RangeFile(signed_url(artifact_id), total)) as archive:
        return sum(member.file_size for member in archive.infolist())


def attempt(url: str, part: Path, total: int, number: int, last: bool, clock: dict,
            deadline: float = 0) -> None:
    have = part.stat().st_size if part.exists() else 0
    request = urllib.request.Request(url, headers={"Range": f"bytes={have}-"} if have else {})
    try:
        response = urllib.request.urlopen(request, timeout=IDLE_SECONDS)
    except urllib.error.HTTPError as error:
        raise Abort(f"the blob answered HTTP {error.code}") from None
    except Exception as error:
        raise Abort(f"connecting failed ({type(error).__name__})") from None
    status = getattr(response, "status", 200)
    if have and status != 206:
        response.close()
        raise Abort(f"the blob ignored the Range request (HTTP {status})")
    started = time.monotonic()
    samples = [(started, 0)]
    got = 0
    with response, open(part, "ab") as handle:
        while True:
            try:
                block = response.read(CHUNK)
            except Exception as error:
                raise Abort(f"no data for {IDLE_SECONDS} s or a broken read ({type(error).__name__})") from None
            if not block:
                break
            handle.write(block)
            got += len(block)
            now = time.monotonic()
            if TEST == "throttle" and number == 1:
                time.sleep(len(block) / (200 * 1024))
                now = time.monotonic()
            if TEST == "slow":                      # healthy but slow: about 3 MiB/s, every try
                time.sleep(len(block) / (3 << 20))
                now = time.monotonic()
            if deadline and now > deadline:
                raise Abort(f"the download budget ({DOWNLOAD_BUDGET // 60} minutes) ran out")
            samples.append((now, got))
            while samples and samples[0][0] < now - WINDOW:
                samples.pop(0)
            if now - clock["report"] >= REPORT_EVERY:
                clock["report"] = now
                done = have + got
                rate = got / max(now - started, 0.001)
                print(f"  {human(done)} of {human(total)} ({100 * done / total:.0f}%), "
                      f"this try {rate / (1 << 20):.1f} MiB/s", flush=True)
            if not last and now - started >= WINDOW and len(samples) > 1:
                window_rate = (samples[-1][1] - samples[0][1]) / max(samples[-1][0] - samples[0][0], 0.001)
                if window_rate < MIN_RATE:
                    raise Abort(f"trickling at {window_rate / 1024:.0f} KiB/s over the last {WINDOW} s")
            if TEST == "expire" and number == 1 and have + got >= 256 << 20:
                raise Abort("self-test: stopping after 256 MiB to let the signed URL expire")


def kill_tree(pid: int) -> None:
    """End a process and every process it started (taskkill /T on Windows)."""
    import subprocess
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(pid)], capture_output=True, check=False)
    else:
        try:
            os.kill(pid, 9)
        except OSError:
            pass


def take_ownership(dest: Path, name: str) -> Path:
    """One fetch of an artifact at a time: a fetch left running by an earlier, killed step (and the
    tar it started) is ended before this one touches the zip (run 46887828617: WinError 32 on it)."""
    import atexit
    owner = dest / f"{name}.fetch.pid"
    if owner.exists():
        for word in owner.read_text(encoding="ascii", errors="ignore").split():
            if word.isdigit() and int(word) != os.getpid() and is_ours(int(word)):
                kill_tree(int(word))
                print(f"ended process {word} left by an earlier fetch of {name}", flush=True)
    owner.write_text(str(os.getpid()), encoding="ascii")
    atexit.register(lambda: owner.unlink(missing_ok=True))
    return owner


def is_ours(pid: int) -> bool:
    """Only a process that is really an earlier fetch (python running fetch_base.py) or the tar it
    started is ended: a PID left in the file may since belong to anything else."""
    import subprocess
    if os.name != "nt":
        return False
    query = (f"$p = Get-CimInstance Win32_Process -Filter 'ProcessId={pid}'; "
             f"if ($p) {{ $p.Name + '|' + $p.CommandLine }}")
    result = subprocess.run(["pwsh", "-NoProfile", "-Command", query], capture_output=True, text=True, check=False)
    line = result.stdout.strip().lower()
    return line.startswith("tar.exe|") or ("fetch_base.py" in line and line.startswith("python"))


def unlink_patiently(path: Path) -> None:
    """Remove a file; on Windows a handle closed a moment ago can still block it briefly."""
    for wait in (0, 0.5, 1, 2, 4):
        time.sleep(wait)
        try:
            path.unlink(missing_ok=True)
            return
        except PermissionError:
            continue
    path.unlink(missing_ok=True)


def stream_unpack(zip_path: Path, dest: Path, into: Path, owner: Path) -> bool:
    """Stream the zip's one .tar member into tar.exe -xmf - in `into`. False when the zip is not one
    .tar (the caller extracts files instead). On any failure the partly extracted build/ is removed."""
    import subprocess
    with zipfile.ZipFile(zip_path) as archive:
        members = [m for m in archive.infolist() if not m.is_dir()]
        if len(members) != 1 or not members[0].filename.endswith(".tar") or "/" in members[0].filename:
            return False
        member = members[0]
        build = into / "build"
        if build.exists():
            print(f"removing a build/ left by an earlier try before extracting", flush=True)
            shutil.rmtree(build)
        free = free_bytes(into)
        if free < member.file_size + (1 << 30):
            raise SystemExit(f"FETCH FAILED: not enough disk to extract: {human(free)} free, "
                             f"{human(member.file_size)} needed plus 1 GiB")
        tar = (os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "tar.exe")
               if os.name == "nt" else "tar")
        import threading
        t1 = time.monotonic()
        print(f"extract budget: {EXTRACT_BUDGET // 60} minutes for {human(member.file_size)}", flush=True)
        errors = dest / "tar-stderr.txt"
        error_file = open(errors, "wb")
        process = subprocess.Popen([tar, "-xmf", "-"], cwd=into, stdin=subprocess.PIPE, stderr=error_file)
        owner.write_text(f"{os.getpid()} {process.pid}", encoding="ascii")
        over = threading.Event()

        def out_of_time():
            over.set()
            kill_tree(process.pid)                 # unblocks a write into a tar that stopped reading
        timer = threading.Timer(EXTRACT_BUDGET, out_of_time)
        timer.daemon = True
        timer.start()
        budget_note = f"the extract budget ({EXTRACT_BUDGET // 60} minutes) ran out"
        try:
            with archive.open(member) as source:       # zipfile checks the CRC-32 at the end
                while True:
                    block = source.read(CHUNK)
                    if not block:
                        break
                    process.stdin.write(block)
                    if over.is_set():
                        raise TimeoutError(budget_note)
            process.stdin.close()
            code = process.wait(timeout=max(1.0, EXTRACT_BUDGET - (time.monotonic() - t1)))
            if over.is_set():
                raise TimeoutError(budget_note)
            if code != 0:
                raise RuntimeError(f"tar exited {code}")
        except BaseException as error:
            timer.cancel()
            kill_tree(process.pid)
            try:
                process.wait(timeout=30)
            except Exception:
                pass
            if over.is_set() and not isinstance(error, TimeoutError):
                error = TimeoutError(budget_note)
            error_file.close()
            lines = errors.read_text(encoding="utf-8", errors="replace").splitlines()
            if lines:
                print(f"tar said ({len(lines)} line(s), first 3): " + " | ".join(lines[:3]), flush=True)
            shutil.rmtree(build, ignore_errors=True)
            if isinstance(error, (zipfile.BadZipFile, RuntimeError, OSError, TimeoutError)) \
                    or type(error).__name__ in ("error", "TimeoutExpired"):
                raise SystemExit(f"FETCH FAILED: the streamed extract failed ({type(error).__name__}: {error}); "
                                 f"the partly extracted build/ was removed") from None
            raise
        timer.cancel()
    error_file.close()
    errors.unlink(missing_ok=True)
    (dest / (member.filename + ".streamed")).write_text("1", encoding="ascii")
    unlink_patiently(zip_path)
    print(f"streamed {member.filename} ({human(member.file_size)}) into {into}, CRC-32 checked, in "
          f"{time.monotonic() - t1:.0f} s", flush=True)
    return True


def main() -> int:
    try:
        sys.stdout.reconfigure(errors="replace")
    except (AttributeError, ValueError):
        pass
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--run", required=True)
    parser.add_argument("--dest", required=True)
    parser.add_argument("--unpack-into", default="")
    args = parser.parse_args()
    dest = Path(args.dest).resolve()
    dest.mkdir(parents=True, exist_ok=True)
    artifact = find_artifact(args.name, args.run)
    total = int(artifact["size_in_bytes"])
    part = dest / f"{args.name}.zip.part"
    print(f"artifact {args.name} of run {args.run}: id {artifact['id']}, {human(total)}"
          + (f"; resuming from {human(part.stat().st_size)} already on disk" if part.exists() else ""), flush=True)
    try:
        unpacked = extracted_size(int(artifact["id"]), total)
    except Exception as error:
        unpacked = total * 4                  # a lower bound guess; the exact check runs before extracting
        print(f"could not read the zip's directory ahead ({type(error).__name__}); assuming "
              f"{human(unpacked)} extracted", flush=True)
    need = total + unpacked + (2 << 30) - (part.stat().st_size if part.exists() else 0)
    free = free_bytes(dest)
    print(f"disk: {human(free)} free on {dest.anchor}; the zip ({human(total)}) and what it extracts to "
          f"({human(unpacked)}) need {human(need)} with 2 GiB to spare", flush=True)
    if free < need:
        raise SystemExit(f"FETCH FAILED: not enough disk on {dest.anchor}: {human(free)} free, "
                         f"{human(need)} needed (the zip, what it extracts to, 2 GiB to spare)")
    owner = take_ownership(dest, args.name)
    t0 = time.monotonic()
    deadline = t0 + DOWNLOAD_BUDGET
    clock = {"report": t0}
    print(f"download budget: {DOWNLOAD_BUDGET // 60} minutes, up to {ATTEMPTS} tries, each dropped after "
          f"{IDLE_SECONDS} s without data or under {MIN_RATE >> 20} MiB/s over {WINDOW} s", flush=True)
    for number in range(1, ATTEMPTS + 1):
        have = part.stat().st_size if part.exists() else 0
        if have >= total:
            break
        if time.monotonic() > deadline:
            print(f"the download budget ({DOWNLOAD_BUDGET // 60} minutes) ran out before try {number}", flush=True)
            break
        last = number == ATTEMPTS
        try:
            url = signed_url(int(artifact["id"]))
        except Exception as error:
            print(f"try {number} of {ATTEMPTS}: could not resolve the download URL ({error}); next try in 10 s",
                  flush=True)
            time.sleep(10)
            continue
        print(f"try {number} of {ATTEMPTS}: fresh signed URL (valid until {valid_until(url)}), from byte {have:,}"
              + ("" if not last else " (last try: no rate check)"), flush=True)
        try:
            attempt(url, part, total, number, last, clock, deadline)
        except Abort as reason:
            print(f"try {number} of {ATTEMPTS} stopped at {human(part.stat().st_size if part.exists() else 0)}: "
                  f"{reason}", flush=True)
            if TEST == "expire" and number == 1:
                print("self-test: asking for the rest with a STALE copy of that signed URL", flush=True)
                try:
                    attempt(stale_copy(url), part, total, 99, False, clock)
                    print("self-test: FAILED, the stale signed URL was accepted", flush=True)
                except Abort as refused:
                    print(f"self-test: the stale signed URL was refused ({refused})", flush=True)
            continue
    have = part.stat().st_size if part.exists() else 0
    seconds = time.monotonic() - t0
    if TEST == "mismatch" and have == total:
        with open(part, "r+b") as handle:
            handle.truncate(total - 1)
        have = total - 1
        print("self-test: cut one byte off the downloaded file", flush=True)
    if TEST == "flip" and have == total:
        with open(part, "r+b") as handle:
            handle.seek(total // 2)
            byte = handle.read(1)
            handle.seek(total // 2)
            handle.write(bytes([byte[0] ^ 0x01]))
        print("self-test: changed one byte in the middle of the downloaded file", flush=True)
    if have > total:
        part.unlink(missing_ok=True)          # more bytes than the artifact: a resume cannot fix that
    if have != total:
        if have < total and time.monotonic() > deadline:
            raise SystemExit(f"FETCH FAILED: {human(have)} of {human(total)} in the {DOWNLOAD_BUDGET // 60}-minute "
                             f"download budget; nothing extracted")
        raise SystemExit(f"FETCH FAILED: size mismatch: {have:,} bytes on disk, the artifact is {total:,}; "
                         f"nothing extracted")
    print(f"downloaded {human(total)} in {seconds:.0f} s, average {total / max(seconds, 0.001) / (1 << 20):.1f} MiB/s",
          flush=True)
    zip_path = dest / f"{args.name}.zip"
    part.replace(zip_path)
    if args.unpack_into:
        try:
            if stream_unpack(zip_path, dest, Path(args.unpack_into).resolve(), owner):
                owner.unlink(missing_ok=True)
                return 0
        except BaseException:
            unlink_patiently(zip_path)            # a damaged zip is fetched again, never reused
            owner.unlink(missing_ok=True)
            raise
    written: list[Path] = []
    try:
        with zipfile.ZipFile(zip_path) as archive:
            members = archive.infolist()
            unpacked = sum(m.file_size for m in members)
            free = free_bytes(dest)
            if free < unpacked + (1 << 30):
                raise SystemExit(f"FETCH FAILED: not enough disk to extract: {human(free)} free, "
                                 f"{human(unpacked)} needed plus 1 GiB")
            t1 = time.monotonic()
            root = dest.resolve()
            for member in members:
                target = (dest / member.filename).resolve()
                if root not in target.parents:
                    raise SystemExit(f"FETCH FAILED: the zip names a path outside {dest}: {member.filename}")
                if member.is_dir():
                    target.mkdir(parents=True, exist_ok=True)
                    continue
                target.parent.mkdir(parents=True, exist_ok=True)
                written.append(target)
                with archive.open(member) as source, open(target, "wb") as sink:
                    shutil.copyfileobj(source, sink, CHUNK)   # zipfile checks the CRC-32 at the end
            print(f"extracted {len(members)} file(s), {human(unpacked)}, CRC-32 checked, in "
                  f"{time.monotonic() - t1:.0f} s", flush=True)
    except BaseException as error:
        for path in written:                      # never leave a partial or unchecked extract behind
            path.unlink(missing_ok=True)
        if isinstance(error, zipfile.BadZipFile):
            raise SystemExit(f"FETCH FAILED: the zip is damaged ({error}); nothing extracted kept") from None
        raise
    finally:
        unlink_patiently(zip_path)
        owner.unlink(missing_ok=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
