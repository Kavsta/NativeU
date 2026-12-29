# SPDX-License-Identifier: MPL-2.0
"""What the user's dump is. The repository's own `native_build.py --inspect` answers; it compiles nothing."""
import dataclasses
import os
from pathlib import Path
import re
import subprocess
import sys

from .errors import GAME, REFUSED, NuError
from .runner import child_env, sha256_file, sha256_json
from .safety import is_key_path, refuse_keys

SUFFIXES = (".rpx", ".wua", ".rvz", ".iso", ".wbfs")
# The parts of a Wii U title folder the builder opens or copies.
WIIU_PARTS = ("code", "content", "meta")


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


def walk(folder, seen=None):
    """Every file under folder, following links, by name only: nothing is opened.
    A key file or keys folder, directly or behind a link, refuses the whole dump."""
    seen = set() if seen is None else seen
    real = os.path.realpath(folder)
    if real in seen:
        return
    seen.add(real)
    with os.scandir(folder) as entries:
        for entry in sorted(entries, key=lambda e: e.name):
            if is_key_path(entry.name) or (entry.is_symlink()
                                           and is_key_path(os.path.realpath(entry.path))):
                raise NuError(REFUSED, f"Refused: the dump holds a key file or keys folder: {entry.path}")
            if entry.is_dir():
                yield from walk(entry.path, seen)
            elif entry.is_file():
                yield Path(entry.path)


def title_root(path):
    """The Wii U title folder around an input, or None."""
    if path.is_dir():
        return path
    return path.parent.parent if path.parent.name.lower() == "code" else None


def dump_files(path):
    """The files of one input the builder can reach, after refusing keys among them."""
    root = title_root(path)
    if root is None:
        return [path] if path.is_file() else []
    if not (root / "code").is_dir():  # a Wii disc folder: the builder reads all of it
        return list(walk(root))
    files = []
    for part in WIIU_PARTS:
        folder = root / part
        if folder.is_symlink() and is_key_path(os.path.realpath(folder)):
            raise NuError(REFUSED, f"Refused: {folder} leads into a keys folder")
        if folder.is_dir():
            files += walk(folder)
    return files


def check_paths(game, updates=()):
    """Refusals and existence, before anything opens a file."""
    paths = []
    for given in (game, *updates):
        path = refuse_keys(given)
        if not path.exists():
            raise NuError(GAME, f"Not found: {given}")
        if not path.is_dir() and path.suffix.lower() not in SUFFIXES:
            raise NuError(GAME, f"Not a supported form: {given}. Use a Wii disc image or folder, or a "
                                "decrypted Wii U folder, .rpx or .wua.")
        # The given spelling and the resolved one can sit in different title folders.
        dump_files(path)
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
            # An image shows no executable hash until the build has extracted it.
            return None if game.dol_sha256 is None else game.dol_sha256 == k["dol_sha256"]
    return False


def names_title(title, game):
    """Is this dump this title's: the known executable, or for a disc image its header."""
    if game.platform != title.platform:
        return False
    if title.platform == "wiiu":
        return match_known(title, game) is True
    return any((game.disc_id, game.revision) == (k["disc_id"], k["revision"]) for k in title.known)


def listing_digest(path):
    """Names, sizes and times of a title folder: cheap, and it moves when content does."""
    root = title_root(path)
    rows = []
    for file in dump_files(path):
        stat = file.stat()
        rows.append((str(file.relative_to(root or path.parent)), stat.st_size, stat.st_mtime_ns))
    return sha256_json(sorted(rows))


def input_hashes(game):
    """Hashes of what the build reads, for the step key."""
    hashes = {}
    for path in (game.path, *game.updates):
        files = dump_files(path)
        if game.updates:
            # The builder stages a copy of base and update, so their content shapes the app.
            hashes[f"{path}#listing"] = listing_digest(path)
        if path.is_file():
            hashes[str(path)] = sha256_file(path)
            if path.suffix.lower() == ".rpx":
                for meta in (path.parent / "app.xml", path.parent.parent / "meta/meta.xml"):
                    if meta.is_file():
                        hashes[str(meta)] = sha256_file(refuse_keys(meta))
            continue
        if game.platform == "wiiu":
            # Without an update, assets stay in the folder and are read at run time.
            files = [*path.glob("code/*.rpx"), *path.glob("code/app.xml"), *path.glob("meta/meta.xml")]
        hashes[str(path)] = sha256_json({str(p.relative_to(path)): sha256_file(p) for p in sorted(files)})
    return hashes
