#!/usr/bin/env python3
"""Assemble the reviewed Switch source in a new checkout outside NativeU."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
UPSTREAM = "https://github.com/computerguy526/swhd-switch-share.git"
REVISION = "df201c01e87e22d2756cd57dc0d0482aa97fe9c5"
REVIEWED_TREE = "e861fab5895d75fdb4792baaa23f646a62fc5810"


def prepare(dest):
    if dest.is_relative_to(HERE.parents[1]):
        raise ValueError("Choose a fresh directory outside the NativeU checkout")
    dest.mkdir()  # Never reuse a directory containing somebody's code, saves or build.
    env = {k: v for k, v in os.environ.items() if k not in (
        "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR",
        "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES")}

    def git(*args):
        return subprocess.check_output(
            ["git", "-c", "core.autocrlf=false", "-C", dest, *args], env=env,
            text=True).strip()

    git("init", "--quiet")
    git("fetch", "--no-tags", "--depth=1", UPSTREAM, REVISION)
    git("checkout", "--quiet", "--detach", REVISION)
    if git("rev-parse", "HEAD") != REVISION:
        raise RuntimeError("Unexpected upstream revision")

    # Keep the caller's new checkout on the detached upstream base. A temporary
    # index lets us compare every resulting path, mode and blob to the review.
    with tempfile.TemporaryDirectory() as tmp:
        env["GIT_INDEX_FILE"] = str(Path(tmp) / "review.index")
        git("read-tree", "HEAD")
        git("update-index", "--refresh")
        git("apply", "--index", "--unidiff-zero", "--whitespace=error",
            str(HERE / "runtime.patch"))
        guide = Path("docs/BUILDING-switch-pmcs.md")
        lines = (dest / guide).read_bytes().splitlines(keepends=True)
        lines[3:5] = [
            b"For the EU opening movie, required codec libraries, optional generated-unit hooks, private shader conversion,\n",
            b"handheld presets and actual Switch timings, see [Color Splash EU handheld testing](PMCS-HANDHELD.md).\n",
        ]
        (dest / guide).write_bytes(b"".join(lines))
        added = [guide]
        for rel in (HERE / "overlay.txt").read_text().splitlines():
            src, dst = HERE / rel, dest / rel
            if (src.is_symlink() or not src.resolve().is_relative_to(HERE)
                    or not dst.resolve().is_relative_to(dest)):
                raise ValueError(f"Invalid overlay path {rel}")
            dst.parent.mkdir(parents=True, exist_ok=True)
            with src.open("rb") as original, dst.open("xb") as new:
                shutil.copyfileobj(original, new)
            added.append(rel)
        git("add", "--", *added)
        git("diff", "--cached", "--check")
        tree = git("write-tree")
        if tree != REVIEWED_TREE:
            raise RuntimeError(f"Source tree mismatch ({tree}). Do not build this checkout.")
    print(f"Verified Switch source tree {tree}\nBuild from {dest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="New directory under an existing parent")
    prepare(parser.parse_args().destination.expanduser().resolve())
