"""Refusals. Every path the user names passes through here before anything opens it."""
import fnmatch
import os
from pathlib import Path
import sys

from .errors import REFUSED, NuError

KEY_NAMES = ("prod.keys", "title.keys", "dev.keys", "keys.txt", "*.keys", "*.key", "keys.bin",
             "otp.bin", "seeprom.bin", "common-key*", "common_key*", "commonkey*", "ckey.bin")
KEY_FOLDER = "keys"


def is_key_path(path):
    """True for a key file name, or anything inside a folder called keys."""
    parts = [part.lower() for part in Path(path).parts]
    if not parts:
        return False
    return (KEY_FOLDER in parts
            or any(fnmatch.fnmatchcase(parts[-1], pattern) for pattern in KEY_NAMES))


def refuse_keys(path):
    """Check the path as written and where its links lead; return the resolved path."""
    written = Path(path).expanduser()
    resolved = written.resolve()
    if is_key_path(written) or is_key_path(resolved):
        raise NuError(REFUSED, f"Refused: {written} is a key file or is inside a keys folder. "
                               "nu never opens key material.")
    return resolved


def git_tree_of(path):
    """The git work tree that holds path (which need not exist yet), or None."""
    path = Path(path).resolve()
    for folder in (path, *path.parents):
        if (folder / ".git").exists():
            return folder
    return None


def nu_home(environ=None):
    environ = os.environ if environ is None else environ
    if environ.get("NU_HOME"):
        home = Path(environ["NU_HOME"])
    elif sys.platform == "darwin":
        home = Path(environ["HOME"]) / "Library/Application Support/nulauncher"
    else:
        home = Path(environ["HOME"]) / ".local/share/nulauncher"
    home = refuse_keys(home)
    if git_tree_of(home):
        raise NuError(REFUSED, f"Refused: NU_HOME {home} is inside a git work tree. "
                               "Everything nu builds is game-derived and must stay out of repositories.")
    return home


def output_folder(out, home):
    """--out: outside every git tree, and only under NU_HOME."""
    out = refuse_keys(out)
    tree = git_tree_of(out)
    if tree:
        raise NuError(REFUSED, f"Refused: --out {out} is inside the git work tree {tree}")
    if not out.is_relative_to(home):
        raise NuError(REFUSED, f"Refused: --out {out} is outside NU_HOME ({home}); "
                               "nu only writes there")
    return out
