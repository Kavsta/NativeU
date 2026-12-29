# SPDX-License-Identifier: MPL-2.0
"""A work copy of the repository under NU_HOME. native_build.py writes build/ beside itself,
so it must not run from the checkout: outputs never go inside a git tree."""
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

from .errors import PREREQUISITE, NuError
from .runner import child_env

MARKER = ".nu-source"
SKIP = shutil.ignore_patterns(".git", "build", "__pycache__")


def repo_root(environ=None):
    environ = os.environ if environ is None else environ
    if environ.get("NU_REPO"):
        return Path(environ["NU_REPO"]).resolve()
    return Path(__file__).resolve().parents[3]


def _git(repo, *args):
    return subprocess.run(["git", "-C", str(repo), *args], env=child_env(), check=True,
                          capture_output=True).stdout


def identity(repo):
    """(tree id, commit, dirty) of the tool sources."""
    if (repo / ".git").exists():
        try:
            tree = _git(repo, "rev-parse", "HEAD^{tree}").decode().strip()
            commit = _git(repo, "rev-parse", "HEAD").decode().strip()
            dirty = bool(_git(repo, "status", "--porcelain", "--untracked-files=no").strip())
        except (OSError, subprocess.CalledProcessError) as exc:
            raise NuError(PREREQUISITE, f"git cannot read {repo}: {exc}")
        return tree, commit, dirty
    digest = hashlib.sha256()
    for folder, names, files in os.walk(repo):
        skip = SKIP(folder, names + files)
        names[:] = sorted(n for n in names if n not in skip)
        for name in sorted(set(files) - skip):
            path = Path(folder) / name
            digest.update(str(path.relative_to(repo)).encode() + b"\0" + path.read_bytes())
    return digest.hexdigest()[:40], None, False


def source_dir(home, tree):
    return home / "work/src" / tree


def ready(home, tree):
    return (source_dir(home, tree) / MARKER).is_file()


def export(repo, home, tree):
    """Make the work copy for this tree id, or keep the one that is there (with its build/)."""
    folder = source_dir(home, tree)
    if (folder / MARKER).is_file():
        return folder
    partial = folder.with_name(folder.name + ".partial")
    shutil.rmtree(partial, ignore_errors=True)
    shutil.rmtree(folder, ignore_errors=True)
    if (repo / ".git").exists():
        partial.mkdir(parents=True)
        with tarfile.open(fileobj=io.BytesIO(_git(repo, "archive", "--format=tar", tree))) as tar:
            tar.extractall(partial, filter="data")
    else:
        shutil.copytree(repo, partial, ignore=SKIP, symlinks=True)
    (partial / MARKER).write_text(tree + "\n")
    partial.rename(folder)
    return folder
