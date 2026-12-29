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
YOSHI_TREE = "0c956a007c0c519901f0d6c4dac589d90ed235f5"
PMCS_TREE = "5b28dea7fbafe0d3d1b212e74ecec806d86ca7ec"
REVIEWED_TREE = "84e028e67d8d195fd6017b074cce5ab7a134ad5a"

VARIANT_TREES = {
    "lab": REVIEWED_TREE,
    "player": "8e546a2a19a1992483bad717a6b409fbb58fc4f6",
    "clock-test": "2fefbad0e28d4d8d2791b8644648a374f2c9b047",
}


def install(root, dest, rel, mode="100644", *, new=False):
    path = Path(rel)
    src, dst = root / path, dest / path
    if (path.is_absolute() or ".." in path.parts or ".git" in path.parts
            or not src.is_file() or src.is_symlink() or dst.is_symlink()
            or not src.resolve().is_relative_to(root)
            or not dst.resolve().is_relative_to(dest)
            or mode not in ("100644", "100755")):
        raise ValueError(f"Invalid source path or mode for {rel}")
    dst.parent.mkdir(parents=True, exist_ok=True)
    with src.open("rb") as original, dst.open("xb" if new else "wb") as output:
        shutil.copyfileobj(original, output)
    dst.chmod(int(mode, 8) & 0o777)


def prepare(dest, title="pmcs", cache=None, variant="lab"):
    if variant not in VARIANT_TREES or (variant != "lab" and title != "pmcs"):
        raise ValueError("Player and clock-test variants require Color Splash EU")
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
        verify(YOSHI_TREE)
        if title == "yoshi":
            print(f"Verified Woolly World source tree {YOSHI_TREE}\nBuild from {dest}")
            return

        # The second contributor commit changes only the notice and the title guide.
        yoshi_guide = "docs/BUILDING-switch-yoshi.md"
        guide = "docs/BUILDING-switch-pmcs.md"
        (dest / yoshi_guide).unlink()
        install(HERE / "upstream", dest, "NOTICE.md")
        install(HERE / "upstream", dest, guide, new=True)
        git("add", "--force", "--", yoshi_guide, guide, "NOTICE.md")
        verify(PMCS_TREE)

        # Only Color Splash uses the additional movie, audio and renderer units.
        git("update-index", "--refresh")
        git("apply", "--index", "--unidiff-zero", "--whitespace=error",
            str(HERE / "runtime.patch"))
        lines = (dest / guide).read_bytes().splitlines(keepends=True)
        lines[3:5] = [
            b"For the EU opening movie, required codec libraries, optional generated-unit hooks, private shader conversion,\n",
            b"handheld presets and actual Switch timings, see [Color Splash EU handheld testing](PMCS-HANDHELD.md).\n",
        ]
        (dest / guide).write_bytes(b"".join(lines))
        added = (HERE / "overlay.txt").read_text().splitlines()
        for rel in added:
            install(HERE, dest, rel, new=True)
        git("add", "--", guide, *added)
        git("diff", "--cached", "--check", PMCS_TREE)
        verify(REVIEWED_TREE)
        # Each optional layer is based on the exact same checked lab tree.
        # The timing experiment must never enter a manual player build.
        if variant != "lab":
            layer = HERE / "variants" / variant
            git("apply", "--index", "--unidiff-zero", "--whitespace=error",
                str(layer / "runtime.patch"))
            extra = (layer / "overlay.txt").read_text().splitlines()
            for rel in extra:
                install(layer, dest, rel, new=True)
            git("add", "--", *extra)
            git("diff", "--cached", "--check", REVIEWED_TREE)
            verify(VARIANT_TREES[variant])
    print(f"Verified Color Splash EU source tree {VARIANT_TREES[variant]}\nBuild from {dest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="New directory under an existing parent")
    parser.add_argument("--title", choices=("pmcs", "yoshi"), default="pmcs")
    parser.add_argument("--cache", type=Path, help="Trusted local Git repository containing the scbl-nx base")
    parser.add_argument("--variant", choices=tuple(VARIANT_TREES), default="lab",
                        help="Select the PMCS source layer. The default lab stays unchanged.")
    args = parser.parse_args()
    if args.title != "pmcs" and args.variant != "lab":
        parser.error("--variant player and clock-test require --title pmcs")
    prepare(args.destination, args.title, args.cache, args.variant)
