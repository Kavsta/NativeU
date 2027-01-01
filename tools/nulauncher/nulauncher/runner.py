# SPDX-License-Identifier: MPL-2.0
"""Children, the one-build lock, the disk floor, hashes."""
from contextlib import contextmanager
import datetime
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import time

from .errors import DISK, INTERRUPTED, REFUSED, NuError

GRACE_S = 10
# Words that change what a build emits come from the manifest, never from the caller's shell.
# NATIVEU_ covers the standardised names (NATIVEU_WII_ENGINE_NATIVELIB* = WII_RECOMP_NATIVELIB*,
# NATIVEU_WII_SWHD_* = WII_SWHD_*), which the Wii translator reads as well as the legacy ones.
SCRUB = ("NWIIU_", "NWII_", "WII_RECOMP_", "WII_SWHD_", "YEXP_", "NATIVEU_")
NINJA = re.compile(rb"^\[(\d+)/(\d+)\]")


def child_env(environ=None):
    environ = os.environ if environ is None else environ
    env = {k: v for k, v in environ.items() if not k.startswith(SCRUB)}
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


def sha256_file(path):
    with Path(path).open("rb") as fp:
        return hashlib.file_digest(fp, "sha256").hexdigest()


def sha256_json(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()


def tree_digest(folder):
    """One hash for a folder: names, exec bits, contents and link targets."""
    digest = hashlib.sha256()
    for path in sorted(Path(folder).rglob("*")):
        rel = os.fsencode(path.relative_to(folder))
        if path.is_symlink():
            digest.update(b"l" + rel + b"\0" + os.fsencode(os.readlink(path)) + b"\0")
        elif path.is_file():
            digest.update(b"x" if os.access(path, os.X_OK) else b"f")
            digest.update(rel + b"\0" + bytes.fromhex(sha256_file(path)))
    return digest.hexdigest()


def write_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    new = path.with_name(path.name + ".new")
    new.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")
    new.replace(path)


def read_json(path):
    try:
        return json.loads(Path(path).read_text())
    except (OSError, ValueError):
        return None


def check_disk(folder, floor_gb, usage=shutil.disk_usage):
    free = usage(folder).free
    if free < floor_gb * 1e9:
        raise NuError(DISK, f"Only {free / 1e9:.1f} GB free at {folder}; the floor is {floor_gb} GB")


@contextmanager
def build_lock(home, reason):
    """One build (or clean) at a time. The file says who holds it; the flock dies with them."""
    home.mkdir(parents=True, exist_ok=True)
    with (home / "build.lock").open("a+") as fp:
        try:
            fcntl.flock(fp, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            fp.seek(0)
            raise NuError(REFUSED, f"Another build holds the lock: {fp.read().strip()}")
        fp.seek(0)
        fp.truncate()
        json.dump({"owner": os.environ.get("USER", "?"), "pid": os.getpid(), "reason": reason,
                   "time": datetime.datetime.now().isoformat(timespec="seconds")}, fp)
        fp.flush()
        try:
            yield
        finally:
            fp.seek(0)
            fp.truncate()


def _stop_group(process):
    for sig, wait in ((signal.SIGTERM, GRACE_S), (signal.SIGKILL, None)):
        try:
            os.killpg(process.pid, sig)
        except (ProcessLookupError, PermissionError):
            break
        try:
            process.wait(timeout=wait)
            break
        except subprocess.TimeoutExpired:
            continue


def run_logged(argv, cwd, log, env=None, on_count=None):
    """Run a child in its own process group, stdin closed, output to log. Returns its exit code."""
    log = Path(log)
    log.parent.mkdir(parents=True, exist_ok=True)
    if log.exists():
        log.replace(log.with_suffix(".prev.log"))

    def interrupted(signum, frame):
        raise NuError(INTERRUPTED, f"Stopped by signal {signum}")

    previous = {s: signal.signal(s, interrupted) for s in (signal.SIGINT, signal.SIGTERM)}
    process = None
    try:
        with log.open("wb") as out:
            process = subprocess.Popen(argv, cwd=cwd, env=child_env() if env is None else env,
                                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                       stderr=subprocess.STDOUT, start_new_session=True)
            last = 0.0
            for line in process.stdout:
                out.write(line)
                out.flush()
                match = on_count and NINJA.match(line)
                if match:
                    n, of = int(match[1]), int(match[2])
                    if n == of or time.monotonic() - last >= 1:
                        last = time.monotonic()
                        on_count(n, of)
            return process.wait()
    finally:
        if process is not None and process.poll() is None:
            _stop_group(process)
        for s, handler in previous.items():
            signal.signal(s, handler)
