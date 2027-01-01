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
SHARED_TREE = "6e2220db0a542c79c8249060a78d7e049eea38e6"
TITLE_NAMES = {"yoshi": "Woolly World", "pmcs": "Color Splash EU"}
# Optional Color Splash EU layers (variants/<name>/: runtime.patch + overlay.txt), applied on the verified shared tree.
# "lab" is the shared tree itself. The timing experiment (clock-test) never enters a player build.
VARIANT_TREES = {
    "lab": SHARED_TREE,
    "player": "1b0b1789e7fb4a069d4b5cfc96e92827cc85401a",
    "clock-test": "a05301660e48e3e2a32506f73e0b6175f64b1038",
}


# Opt-in Color Splash source snapshots. The default shared and player pins stay reproducible.
FOUNTAIN_TREES = {
    "lab": "6c4198a2e6320ae7b8fe6b1be347f85d82b0c13b",
    "player": "2731aa1e2d4654ea7b485149fd1c293ee2973c7a",
}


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


def apply_local_overlay(dest, overlay):
    """Copy a developer's local overlay (outside NativeU: its local-paths.txt, "mode path" rows) into an assembled
    tree. Only new paths: an overlay never replaces a file of the verified tree. Returns the paths."""
    overlay = Path(overlay).expanduser().resolve(strict=True)
    dest = Path(dest).resolve(strict=True)
    rows = []
    for row in (overlay / "local-paths.txt").read_text().splitlines():
        if not row.strip() or row.startswith("#"):
            continue
        mode, rel = row.split(" ", 1)
        if (dest / rel).exists() or (dest / rel).is_symlink():
            raise ValueError(f"local overlay would replace {rel} of the verified tree")
        install(overlay, dest, rel, mode)
        rows.append(rel)
    return rows


def prepare(dest, title="pmcs", cache=None, local_overlay=None, variant="lab", fountain=False):
    if title not in ("pmcs", "yoshi"):
        raise ValueError("Unknown Switch title")
    if variant not in VARIANT_TREES or (variant != "lab" and title != "pmcs"):
        raise ValueError("Player and clock-test variants require Color Splash EU")
    if fountain and (title != "pmcs" or variant not in FOUNTAIN_TREES):
        raise ValueError("The fountain fixes require Color Splash EU lab or player")
    verified_tree = (FOUNTAIN_TREES if fountain else VARIANT_TREES)[variant]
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
        if variant != "lab":
            layer = HERE / "variants" / variant
            subprocess.run(["git", "-C", dest, "update-index", "-q", "--refresh"], env=env,
                           check=False)  # a fresh review index has no file stats yet
            git("apply", "--index", "--whitespace=error", str(layer / "runtime.patch"))
            extra = (layer / "overlay.txt").read_text().splitlines()
            for rel in extra:
                if (dest / rel).exists():
                    raise ValueError(f"variant {variant} would replace {rel}")
                install(layer, dest, rel)
            git("add", "--", *extra)
            git("diff", "--cached", "--check", SHARED_TREE)
            verify(VARIANT_TREES[variant])
        if fountain:
            fixes = HERE / "variants" / "fountain"
            subprocess.run(["git", "-C", dest, "update-index", "-q", "--refresh"], env=env,
                           check=False)
            git("apply", "--index", "--whitespace=error", str(fixes / "common.patch"))
            if variant == "lab":
                git("apply", "--index", "--whitespace=error", str(fixes / "queue.patch"))
            git("diff", "--cached", "--check", VARIANT_TREES[variant])
            verify(verified_tree)
        if local_overlay is not None:
            added = apply_local_overlay(dest, local_overlay)
            git("add", "--force", "--", *added)
            print(f"Local overlay: {len(added)} file(s), tree {git('write-tree')} (not a player build)")
    print(f"Verified {TITLE_NAMES[title]} source tree {verified_tree}\n"
          f"Build from {dest} with -DYEXP_TITLE={title}"
          + (" -DYEXP_DEV_TOOLS=ON (developer build)" if local_overlay is not None else ""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="New directory under an existing parent")
    parser.add_argument("--title", choices=("pmcs", "yoshi"), default="pmcs")
    parser.add_argument("--cache", type=Path, help="Trusted local Git repository containing the scbl-nx base")
    parser.add_argument("--local-overlay", type=Path,
                        help="a developer's own tool folder outside NativeU (local-paths.txt), added after verification")
    parser.add_argument("--variant", choices=tuple(VARIANT_TREES), default="lab",
                        help="Color Splash EU source layer (player, clock-test); the default lab is the shared tree")
    parser.add_argument("--fountain", action="store_true",
                        help="apply the PMCS vertex, pacing and mask fixes (lab or player only)")
    args = parser.parse_args()
    if args.fountain and (args.title != "pmcs" or args.variant not in FOUNTAIN_TREES):
        parser.error("--fountain requires --title pmcs with --variant lab or player")
    if args.title != "pmcs" and args.variant != "lab":
        parser.error("--variant player and clock-test require --title pmcs")
    prepare(args.destination, args.title, args.cache, args.local_overlay, args.variant, args.fountain)
