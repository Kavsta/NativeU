#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""The counts of an instrumented run where GCC looks for them.

usage: wii_pgo_profile.py BUILD PROFILE

BUILD: a build folder configured with -DNX_WII_PGO_USE (cmake done, ninja not yet). PROFILE: the folder of .gcda files
the instrumented program wrote (src/nx_pgo.c): one per source file, named after it alone. GCC's -fprofile-use=DIR wants
DIR/<the object's whole path with # for />.gcda, so BUILD/pgo gets a link of that name for each object that has one.
Fails when no file of the game's code has any (another program's profile, or an empty one)."""
import os
import re
import sys
from pathlib import Path

OBJECT = re.compile(r"^build (CMakeFiles/(wii_\w+)\.dir/(\S+)\.(?:o|obj)):", re.M)


def objects(build):
    """[(object without its suffix, target, source file name)] from the build's rules."""
    return [(m.group(1).rsplit(".", 1)[0], m.group(2), Path(m.group(3)).name) for m in OBJECT.finditer((build / "build.ninja").read_text())]


def place(build, profile):
    """Links the profile's files; returns {target: (objects with counts, objects)}."""
    folder = build / "pgo"
    folder.mkdir(exist_ok=True)
    for old in folder.glob("*.gcda"):
        old.unlink()
    counts, users = {}, {}
    rules = objects(build)
    for path, target, name in rules:
        users.setdefault(name, []).append(path)
    for name, paths in sorted(users.items()):
        # The instrumented program names a file of counts after its source alone: two objects of one name wrote into the same
        # file, so its counts are of neither for sure. Neither gets them (GCC builds both without a profile).
        if len(paths) > 1 and (profile / (name + ".gcda")).exists():
            print("wii_pgo_profile.py: %s share one file of counts (%s.gcda): left without" % (" and ".join(paths), name), file=sys.stderr)
    for path, target, name in rules:
        source = profile / (name + ".gcda")
        have, total = counts.get(target, (0, 0))
        found = source.exists() and len(users[name]) == 1
        counts[target] = have + found, total + 1
        if not found:
            continue
        (folder / (str(build / path).replace("/", "#") + ".gcda")).symlink_to(source)
    return counts


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    build, profile = Path(os.path.realpath(sys.argv[1])), Path(os.path.realpath(sys.argv[2]))
    counts = place(build, profile)
    for target, (have, total) in sorted(counts.items()):
        print("pgo: %s: counts for %d of %d files" % (target, have, total))
    if not counts.get("wii_title_nx", (0, 0))[0]:
        sys.exit("wii_pgo_profile.py: no counts for the game's code in %s" % profile)


if __name__ == "__main__":
    main()
