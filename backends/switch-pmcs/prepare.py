#!/usr/bin/env python3
"""Assemble one independent Switch source tree from NativeU and the pinned scbl-nx base."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SWHD = HERE.parent / "switch-swhd"
UPSTREAM = "https://github.com/itouchdennis/scbl-nx.git"
REVISION = "08baf3c77ec441b3740a7c54371a8f999af1d28f"
BASE_TREE = "55fe88ca86b0dd900926b335ddc30df0a209e28a"
# One shared tree for both titles: the switch-swhd overlay now carries the Color Splash movie, audio and renderer
# units (formerly runtime.patch + overlay.txt here) behind title hooks. Choose the title at configure time
# (-DYEXP_TITLE=yoshi|pmcs); tools/switch_swhd_sync.py pins prints this id.
SHARED_TREE = "58a9afe83e7ba9fb3b9762e755900c2edda6e9e2"
TITLE_NAMES = {"yoshi": "Woolly World", "pmcs": "Color Splash EU"}


def install(root, dest, rel, mode="100644"):
    path = Path(rel)
    src, dst = root / path, dest / path
    if (path.is_absolute() or ".." in path.parts or ".git" in path.parts
            or not src.is_file() or src.is_symlink() or dst.is_symlink()
            or not src.resolve().is_relative_to(root)
            or not dst.resolve().is_relative_to(dest)
            or mode not in ("100644", "100755")):
        raise ValueError(f"Invalid source path or mode for {rel}")
    dst.parent.mkdir(parents=True, exist_ok=True)
    with src.open("rb") as original, dst.open("wb") as output:
        shutil.copyfileobj(original, output)
    dst.chmod(int(mode, 8) & 0o777)


def prepare(dest, title="pmcs", cache=None):
    if title not in ("pmcs", "yoshi"):
        raise ValueError("Unknown Switch title")
    dest = dest.expanduser().resolve()
    if dest.is_relative_to(HERE.parents[1]):
        raise ValueError("Choose a fresh directory outside the NativeU checkout")
    upstream = UPSTREAM if cache is None else cache.expanduser().resolve(strict=True).as_uri()
    dest.mkdir()  # Never reuse an existing project, game or save directory.
    env = {k: v for k, v in os.environ.items() if k not in (
        "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR",
        "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES")}

    def git(*args):
        return subprocess.check_output(
            ["git", "-c", "core.autocrlf=false", "-C", dest, *args], env=env,
            text=True).strip()

    def verify(expected):
        if git("write-tree") != expected:
            raise RuntimeError(f"Source tree mismatch, expected {expected}. Do not build this checkout.")

    git("init", "--quiet")
    git("fetch", "--no-tags", "--depth=1", upstream, REVISION)
    git("checkout", "--quiet", "--detach", REVISION)
    if git("rev-parse", "HEAD") != REVISION:
        raise RuntimeError("Unexpected scbl-nx revision")

    # Compare complete trees including modes and the uninitialised decomp gitlink.
    # Preserve the real checkout's index at the base. Only the review index changes.
    with tempfile.TemporaryDirectory() as tmp:
        env["GIT_INDEX_FILE"] = str(Path(tmp) / "review.index")
        git("read-tree", "HEAD")
        verify(BASE_TREE)
        files = []
        for row in (SWHD / "source-paths.txt").read_text().splitlines():
            mode, rel = row.split(" ", 1)
            install(SWHD, dest, rel, mode)
            files.append(rel)
        git("add", "--force", "--", *files)
        verify(SHARED_TREE)
    print(f"Verified {TITLE_NAMES[title]} source tree {SHARED_TREE}\n"
          f"Build from {dest} with -DYEXP_TITLE={title}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="New directory under an existing parent")
    parser.add_argument("--title", choices=("pmcs", "yoshi"), default="pmcs")
    parser.add_argument("--cache", type=Path, help="Trusted local Git repository containing the scbl-nx base")
    args = parser.parse_args()
    prepare(args.destination, args.title, args.cache)
