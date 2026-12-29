# SPDX-License-Identifier: LicenseRef-TBD-by-USER (licence TBD by USER)
"""(swhd-base yexpload) Loading-screen gate: no stream-out draw skipped across a level load.

Yoshi's level transition (map -> card -> page lift -> NOW LOADING -> the page slides off the level) draws the page
from stream-out vertex buffers. With those draws skipped (gx2_skip_so > 0, YEXP_SO_CPU off) the card is never
written: the map stays visible behind "NOW LOADING" and the level is revealed without the page (rig run ld-before,
2026-12-28). With YEXP_SO_CPU=1 the page is drawn.

Reads a yexp.log (YEXP_STATS windows + a route's marks) and fails when any stats window that overlaps
[mark FROM - lead, mark TO] has gx2_skip_so, gx2_so_verts_skipped or so_cpu_refused above 0. The windows must cover
that range without a hole (a window header without its work line is a hole), else the log cannot pass.
Resolution: the counters are printed per frame with 2 decimals, so one skipped draw in a 300-frame window can print
0.00; gx2_so_verts_skipped (vertices per frame) still shows it for any draw of 2 or more vertices.
so_cpu_refused is absent when YEXP_SO_CPU is off (then gx2_skip_so carries the skips) and counts as 0.

    check_load_so.py yexp.log [--from level] [--to music] [--lead 300]
exit 0 = pass, 1 = fail (a skipped/refused SO draw in the load), 2 = the log lacks the marks or the windows.
"""
import re
import sys

WINDOW = re.compile(r"^\[yexp\] frame swaps=(\d+)\.\.(\d+)\b")
WORK = re.compile(r"^\[yexp\] work \(per frame\) (.*)$")
MARK = re.compile(r"^\[route\] swap (\d+): mark (\S+)")
FIELD = re.compile(r"(\w+)=(-?[0-9.]+)")


def parse(lines):
    """-> (marks {name: swap}, windows [(first, last, {field: float})])"""
    marks, windows, cur = {}, [], None
    for line in lines:
        m = MARK.match(line)
        if m:
            marks.setdefault(m.group(2), int(m.group(1)))
            continue
        m = WINDOW.match(line)
        if m:
            cur = (int(m.group(1)), int(m.group(2)))
            continue
        m = WORK.match(line)
        if m and cur:
            windows.append((cur[0], cur[1], {k: float(v) for k, v in FIELD.findall(m.group(1))}))
            cur = None
    return marks, windows


def check(lines, start="level", end="music", lead=300):
    """-> (code, messages)"""
    marks, windows = parse(lines)
    if start not in marks or end not in marks:
        return 2, [f"marks missing: {start}={marks.get(start)} {end}={marks.get(end)}"]
    if marks[end] < marks[start]:
        return 2, [f"mark {end} ({marks[end]}) before mark {start} ({marks[start]})"]
    lo, hi = max(0, marks[start] - lead), marks[end]
    hit = sorted(w for w in windows if w[0] <= hi and w[1] >= lo)
    if not hit:
        return 2, [f"no stats window overlaps swaps {lo}..{hi}"]
    if hit[0][0] > lo or hit[-1][1] < hi:
        return 2, [f"windows cover {hit[0][0]}..{hit[-1][1]}, not all of {lo}..{hi}"]
    for (a0, b0, _), (a1, b1, _) in zip(hit, hit[1:]):
        if a1 > b0:
            return 2, [f"hole between windows {a0}..{b0} and {a1}..{b1}"]
    bad = []
    for a, b, f in hit:
        if "gx2_skip_so" not in f or "gx2_so_verts_skipped" not in f:
            return 2, [f"window {a}..{b}: no gx2_skip_so / gx2_so_verts_skipped field"]
        skip, verts, refused = f["gx2_skip_so"], f["gx2_so_verts_skipped"], f.get("so_cpu_refused", 0.0)
        if skip > 0 or verts > 0 or refused > 0:
            bad.append(f"window {a}..{b}: gx2_skip_so={skip:g} gx2_so_verts_skipped={verts:g} so_cpu_refused={refused:g}")
    if bad:
        return 1, [f"FAIL: stream-out draws skipped across the load (swaps {lo}..{hi})"] + bad
    return 0, [f"PASS: {len(hit)} windows over swaps {lo}..{hi}, no skipped or refused stream-out draw"]


def main(argv):
    args, opts = [], {"--from": "level", "--to": "music", "--lead": "300"}
    it = iter(argv)
    for a in it:
        if a in opts:
            opts[a] = next(it, "")
        else:
            args.append(a)
    if len(args) != 1:
        print(__doc__)
        return 2
    try:
        lead = int(opts["--lead"])
        with open(args[0], errors="replace") as fh:
            lines = fh.read().splitlines()
    except (ValueError, OSError) as e:
        print(f"check_load_so: {e}")
        return 2
    code, msgs = check(lines, opts["--from"], opts["--to"], lead)
    print("\n".join(msgs))
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
