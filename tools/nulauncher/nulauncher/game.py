# SPDX-License-Identifier: MPL-2.0
"""What the user's dump is. The repository's own `native_build.py --inspect` answers; it compiles nothing."""
import dataclasses
from pathlib import Path
import re
import subprocess
import sys

from .errors import GAME, REFUSED, NuError
from .runner import child_env, sha256_file, sha256_json
from .safety import is_key_path, refuse_keys

SUFFIXES = (".rpx", ".wua", ".rvz", ".iso", ".wbfs")
# Files of a folder dump that the builder opens: a link among them must not lead to key material.
INNER = ("code/*", "meta/meta.xml", "sys/main.dol", "sys/boot.bin", "sys/fst.bin", "tmd.bin")


@dataclasses.dataclass
class Game:
    path: Path
    updates: tuple = ()
    platform: str | None = None
    digest: str | None = None          # effective Wii U executable SHA-256
    disc_id: str | None = None
    revision: int | None = None
    dol_sha256: str | None = None
    text: str = ""


def check_paths(game, updates=()):
    """Refusals and existence, before anything opens a file."""
    paths = []
    for given in (game, *updates):
        path = refuse_keys(given)
        if not path.exists():
            raise NuError(GAME, f"Not found: {given}")
        if path.is_dir():
            for pattern in INNER:
                for inner in path.glob(pattern):
                    refuse_keys(inner)
        elif path.suffix.lower() not in SUFFIXES:
            raise NuError(GAME, f"Not a supported form: {given}. Use a Wii disc image or folder, or a "
                                "decrypted Wii U folder, .rpx or .wua.")
        paths.append(path)
    return paths[0], tuple(paths[1:])


def parse_inspect(text, game):
    match = re.search(r"^(wiiu|wii) builder selected", text, re.M)
    if not match:
        raise NuError(GAME, "The builder did not recognise the input")
    game.platform = match[1]
    if match := re.search(r"^RPX SHA-256 ([0-9a-f]{64})", text, re.M):
        game.digest = match[1]
    if match := re.search(r"^Wii ([A-Z0-9]{6}) disc \d+ revision (\d+)", text, re.M):
        game.disc_id, game.revision = match[1], int(match[2])
    if match := re.search(r"^DOL SHA-256 ([0-9a-f]{64})", text, re.M):
        game.dol_sha256 = match[1]
    game.text = text
    return game


def inspect_argv(repo, game, updates=(), config=None):
    argv = [sys.executable, str(Path(repo) / "tools/native_build.py"), str(game)]
    for update in updates:
        argv += ["--update", str(update)]
    if config:
        argv += ["--config", config]
    return argv + ["--inspect"]


def inspect(repo, game, updates=()):
    path, updates = check_paths(game, updates)
    done = subprocess.run(inspect_argv(repo, path, updates), cwd=repo, env=child_env(),
                          stdin=subprocess.DEVNULL, capture_output=True, text=True)
    if done.returncode:
        raise NuError(GAME, (done.stderr or done.stdout).strip() or "inspect failed")
    return parse_inspect(done.stdout, Game(path, updates))


def match_known(title, game):
    """True: a proven version. False: something else. None: this form cannot be told before the build."""
    if game.platform != title.platform:
        raise NuError(GAME, f"{title.name} is a {title.platform} title; this input is {game.platform}")
    if title.platform == "wiiu":
        if game.digest is None:
            return None
        return any(game.digest == k["sha256"] for k in title.known)
    if game.disc_id is None:
        return None
    for k in title.known:
        if (game.disc_id, game.revision) == (k["disc_id"], k["revision"]):
            # A folder shows the executable, so a modified one does not pass as known.
            return game.dol_sha256 in (None, k["dol_sha256"])
    return False


def input_hashes(game):
    """Hashes of what the build reads, for the step key."""
    hashes = {}
    for path in (game.path, *game.updates):
        if path.is_file():
            hashes[str(path)] = sha256_file(path)
            if path.suffix.lower() == ".rpx":
                for meta in (path.parent / "app.xml", path.parent.parent / "meta/meta.xml"):
                    if meta.is_file():
                        hashes[str(meta)] = sha256_file(refuse_keys(meta))
            continue
        if game.platform == "wiiu":
            # Assets stay in the folder and are read at run time; only these shape the app.
            files = [*path.glob("code/*.rpx"), *path.glob("code/app.xml"), *path.glob("meta/meta.xml")]
        else:
            files = [p for p in path.rglob("*") if p.is_file()]
        for inner in files:
            if is_key_path(inner.relative_to(path)) or is_key_path(inner.resolve()):
                raise NuError(REFUSED, f"Refused: the dump folder holds a key file: {inner}")
        hashes[str(path)] = sha256_json({str(p.relative_to(path)): sha256_file(p) for p in sorted(files)})
    return hashes
