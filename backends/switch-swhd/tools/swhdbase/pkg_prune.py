#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Prunes old NRO + pack packages (build host $SWHD_RDIR/pkg, local $SWHD_DATA/yexp-pkg).
#
# Only packages this build line made are candidates: a package folder counts only when its PKGMETA file names the
# same slot AND the same branch (pack_remote.sh writes it). Folders without PKGMETA (older packages, other
# builds' exp-* / pmcs-* packs, hand-made folders) are never touched. Of the candidates the newest --keep stay; an older one
# is still kept when
#   - it is the package just built (--current),
#   - its name is listed in a keep file (--keep-file, one name per line, '#' comments; a missing file is fine),
#   - its name is given with --protect (comma lists allowed), or
#   - its name appears in an arm/env file under a --refs path (files whose name contains "env" or that sit in an
#     "arms" folder, < 256 KiB; any substring match counts, so a mention keeps it).
# Usage: pkg_prune.py --dir D --slot S --branch B [--keep 3] [--current NAME] [--keep-file F]... [--protect A,B]...
#                     [--refs PATH]... [--dry-run]
#        pkg_prune.py --referenced "NAME NAME ..." --refs PATH...   (prints the mentioned names, comma list: build_remote.sh
#                     uses it to protect build-host packages named in local arm/env files)
# Prints "removed old package <path>" / "kept <name>: <reason>"; exit 0.
import argparse, os, shutil, sys

SKIP_DIRS = {"runs", "corpus", "src", "pkg", "yexp-pkg", ".git", "pack-cache", "cache", "game", "keys", "hwlogs"}
MAX_REF = 256 * 1024


def read_meta(d):
    meta = {}
    try:
        with open(os.path.join(d, "PKGMETA")) as f:
            for line in f:
                k, sep, v = line.strip().partition("=")
                if sep: meta[k.strip()] = v.strip()
    except OSError:
        return None
    return meta


def keep_names(paths):
    names = set()
    for p in paths:
        try:
            with open(p) as f:
                for line in f:
                    line = line.split("#", 1)[0].strip()
                    if line: names.add(line)
        except OSError:
            pass
    return names


def ref_files(paths):
    for p in paths:
        if os.path.isfile(p):
            yield p
            continue
        for root, dirs, files in os.walk(p):
            dirs[:] = [x for x in dirs if x not in SKIP_DIRS and not x.startswith("build")]
            in_arms = "arms" in root.split(os.sep)
            for fn in files:
                if in_arms or "env" in fn.lower():
                    yield os.path.join(root, fn)


def referenced(names, paths):
    found = {}
    want = set(names)
    for fp in ref_files(paths):
        if not want: break
        try:
            if os.path.getsize(fp) > MAX_REF: continue
            with open(fp, "rb") as f: text = f.read().decode("utf-8", "replace")
        except OSError:
            continue
        for n in list(want):
            if n in text:
                found[n] = fp
                want.discard(n)
    return found


def prune(d, slot, branch, keep=3, current=None, keep_files=(), protect=(), refs=(), dry_run=False, out=sys.stdout):
    removed = []
    if not os.path.isdir(d): return removed
    cands = []
    for n in os.listdir(d):
        p = os.path.join(d, n)
        if not os.path.isdir(p) or os.path.islink(p): continue
        m = read_meta(p)
        if not m or m.get("slot") != slot or m.get("branch") != branch: continue
        cands.append((os.path.getmtime(p), n))
    cands.sort(reverse=True)
    old = [n for _, n in cands[max(keep, 0):]]
    if not old: return removed
    kept = {}
    for n in old:
        if n == current: kept[n] = "the package just built"
    kn = keep_names(keep_files)
    for n in old:
        if n in kn and n not in kept: kept[n] = "keep file"
    pr = {x.strip() for s in protect for x in s.split(",") if x.strip()}
    for n in old:
        if n in pr and n not in kept: kept[n] = "protected by the caller"
    for n, fp in referenced([n for n in old if n not in kept], refs).items():
        kept[n] = "referenced by " + fp
    for n in old:
        if n in kept:
            print(f"kept {n}: {kept[n]}", file=out)
            continue
        p = os.path.join(d, n)
        if not dry_run: shutil.rmtree(p)
        removed.append(p)
        print(("would remove " if dry_run else "removed old package ") + p, file=out)
    return removed


def referenced_names(names, refs):
    return sorted(referenced(names, refs))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dir")
    ap.add_argument("--slot")
    ap.add_argument("--branch")
    ap.add_argument("--keep", type=int, default=3)
    ap.add_argument("--current")
    ap.add_argument("--keep-file", action="append", default=[])
    ap.add_argument("--protect", action="append", default=[])
    ap.add_argument("--refs", action="append", default=[])
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--referenced", metavar="NAMES",
                    help="print which of these package names (comma/space list) the --refs files mention, then exit")
    a = ap.parse_args(argv)
    if a.referenced is not None:
        names = [n for n in a.referenced.replace(",", " ").split() if n]
        print(",".join(referenced_names(names, a.refs)))
        return 0
    if not (a.dir and a.slot and a.branch):
        ap.error("--dir, --slot and --branch are required to prune")
    prune(a.dir, a.slot, a.branch, a.keep, a.current, a.keep_file, a.protect, a.refs, a.dry_run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
