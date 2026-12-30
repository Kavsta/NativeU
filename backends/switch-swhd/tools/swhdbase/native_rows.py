#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(base/spikes) Are the native rows (tools/recomp/nativelib.py) really in a build?

A title with features.nativelib = true (title.toml) expects its generated code to carry the shape-matched native rows
(g3d ResDic finds, the heap rows of YEXP_HEAPIDX ...). The build host's shared generated-code folder can predate them:
package cdcd567 (shared2, 12-30) linked a gen from 12-28 with no rows at all, so YEXP_HEAPIDX=1 in jobs 227/229 did
nothing ("[heapidx] off" at exit) and an A/B read "HW-neutral" for a change that never ran.

    native_rows.py gen <gen dir> [--expect 0|1] [--title-rows <titles/t/native.txt>]
        the generator's report.txt: prints the rows placed ("none" = a gen from before nativelib). With --expect 1,
        exit 1 when nativelib is off or absent, no row is placed, a "MISSING title row" line is there, or (with
        --title-rows) a row of the title's native.txt that has a body (tools/recomp/nativelib.py ROWS) is not placed:
        "on, N rows" alone counts the rows switched on, not placed, and a gen from an older nativelib lacks newer rows
    native_rows.py nm <nm> <scbl.elf>             prints "native_fns=<n> heapidx=<0|1|2>" from the linked ELF
    native_rows.py --nm-output <file>             the same from saved `nm` output (tests)

native_fns = functions a row replaced (each keeps the game's code as f_XXXXXXXX_game); heapidx = the heap index
(yexp_hx_free) is linked, 2 = with the alloc row of YEXP_HEAPIDX_ALLOC (yexp_hx_alloc: only an alloc row of this tree's
nativelib calls it; the build drops unreferenced functions, as it drops yexp_hx_free without rows). pack_remote.sh writes both into PACKAGE.txt / PKGMETA; pkg_env_check.py refuses the
native words on a package with native_fns=0."""
import os
import re
import subprocess
import sys

ROWLINE = re.compile(r"^  ([a-z0-9_]+) +((?:[0-9A-F]{8} ?)+|-)$")
REPORT = re.compile(r"^native library \(nativelib\.py\): (on|off)\b")
GAME = re.compile(r"^[0-9a-fA-F]+(?: [0-9a-fA-F]+)? [tTwW] f_[0-9A-F]{8}_game$")
HXFREE = re.compile(r"^[0-9a-fA-F]+(?: [0-9a-fA-F]+)? [tTwW] yexp_hx_free$")
HXALLOC = re.compile(r"^[0-9a-fA-F]+(?: [0-9a-fA-F]+)? [tTwW] yexp_hx_alloc$")  # (yoshispikes2)


def parse_report(text):
    """-> (state, {row: [addresses]}, [missing title rows]); state None (no nativelib line), "off" or "on" """
    state, rows, missing, inside = None, {}, [], False
    for line in text.splitlines():
        m = REPORT.match(line.strip())
        if m:
            state, inside = m.group(1), True
            continue
        if not inside:
            continue
        r = ROWLINE.match(line.rstrip())
        if r:
            rows[r.group(1)] = [] if r.group(2) == "-" else r.group(2).split()
        elif line.startswith("  MISSING title row "):
            missing.append(line.split()[3])
        else:
            inside = False
    return state, rows, missing


def body_rows():
    """names of the rows that have a body (tools/recomp/nativelib.py of this tree)"""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "recomp"))
    import nativelib
    return {r.name for r in nativelib.ROWS if r.body is not None}


def title_rows(path):
    """row names of a titles/<t>/native.txt (address + name; # comments)"""
    out = []
    with open(path) as f:
        for line in f:
            p = line.split("#", 1)[0].split()
            if len(p) >= 2:
                out.append(p[1])
    return out


def nm_counts(text):
    """-> (native_fns, heapidx) from `nm` / `nm -S` output"""
    fns = hx = hxa = 0
    for line in text.splitlines():
        s = line.strip()
        if GAME.match(s):
            fns += 1
        elif HXFREE.match(s):
            hx = 1
        elif HXALLOC.match(s):
            hxa = 1
    return fns, hx + (hx and hxa)


HOWTO = ("regenerate it with this tree's tools/recomp/recomp.py --title <t>, or set SWHD_ALLOW_NO_NATIVE=1 for a "
         "build without them on purpose")


def gen_check(gen_dir, expect, expected_rows=None, bodies=None):
    """-> (exit code, message). expected_rows: the title's native.txt names; bodies: rows with a body"""
    path = os.path.join(gen_dir, "report.txt")
    try:
        with open(path, errors="replace") as f:
            state, rows, missing = parse_report(f.read())
    except OSError:
        if expect:
            return 1, "NATIVE ROWS MISSING: %s has no report.txt (title expects nativelib rows); %s" % (gen_dir, HOWTO)
        return 0, "native rows in %s: none (no report.txt)" % gen_dir
    placed = sorted(n for n, a in rows.items() if a)
    if expect:
        why = None
        if state != "on":
            why = "nativelib is %s in it" % ("absent" if state is None else "off")
        elif not placed:
            why = "no row is placed"
        elif missing:
            why = "title rows MISSING (code differs from the row's shape): %s" % ", ".join(missing)
        elif expected_rows is not None:
            lost = [n for n in expected_rows if n in (bodies or ()) and not rows.get(n)]
            if lost:
                why = "rows of the title not placed (a gen from an older nativelib?): %s" % ", ".join(lost)
        if why:
            return 1, "NATIVE ROWS MISSING: generated code %s: %s; %s" % (gen_dir, why, HOWTO)
    return 0, "native rows in %s: %s" % (gen_dir, "none" if state is None else "%d placed (%s)" % (
        len(placed), ", ".join(placed) or "-"))


def main(argv):
    if len(argv) >= 2 and argv[0] == "gen":
        expect, trows, rest = 0, None, argv[2:]
        while rest:
            if len(rest) >= 2 and rest[0] == "--expect" and rest[1] in ("0", "1"):
                expect = int(rest[1])
            elif len(rest) >= 2 and rest[0] == "--title-rows":
                trows = title_rows(rest[1])
            else:
                print(__doc__.strip(), file=sys.stderr)
                return 2
            rest = rest[2:]
        rc, msg = gen_check(argv[1], expect, trows, body_rows() if trows is not None else None)
        print(msg, file=sys.stderr if rc else sys.stdout)
        return rc
    if len(argv) == 2 and argv[0] == "--nm-output":
        with open(argv[1], errors="replace") as f:
            text = f.read()
    elif len(argv) == 3 and argv[0] == "nm":
        text = subprocess.run([argv[1], argv[2]], check=True, capture_output=True, text=True).stdout
    else:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    fns, hx = nm_counts(text)
    print("native_fns=%d heapidx=%d" % (fns, hx))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
