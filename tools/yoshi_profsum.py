#!/usr/bin/env python3
"""yoshi_profsum.py LOG [--from SWAP] [--to SWAP]: per-window summary of a NativeU Yoshi run log (FPS, RT-STATS,
GPU-STAGE lines). Pure text; no game data. Windows are 600 swaps."""
import re, sys, argparse


def parse(lines):
    """-> {swap: {key: value}} merged per swap number, numeric fields only."""
    rows = {}
    for l in lines:
        m = re.match(r"^(FPS) .*?\| ([\d.]+) fps \| ([\d.]+) ms \| swap (\d+)", l)
        if m:
            rows.setdefault(int(m.group(4)), {}).update(fps=float(m.group(2)), ms=float(m.group(3)))
            continue
        m = re.match(r"^RT-STATS swap=(\d+) cmds=(\d+) busy_ms=([\d.]+).*?drawdone=([\d.]+)/([\d.]+)ms", l)
        if m:
            rows.setdefault(int(m.group(1)), {}).update(cmds=int(m.group(2)), busy=float(m.group(3)),
                                                         dd_n=float(m.group(4)), dd_ms=float(m.group(5)))
            continue
        m = re.match(r"^GPU-STAGE swap=(\d+) .*?frames=(\d+) batches=(\d+) draws=(\d+) passes=(\d+) uploaded=(\d+)", l)
        if m:
            f = max(1, int(m.group(2)))
            rows.setdefault(int(m.group(1)), {}).update(draws=int(m.group(4)) / f, passes=int(m.group(5)) / f,
                                                         up_mb=int(m.group(6)) / f / 1e6)
    return rows


def windows(rows, size=600, lo=0, hi=10 ** 9):
    out = {}
    for s, r in rows.items():
        if lo <= s <= hi:
            out.setdefault(s // size * size, []).append(r)
    res = []
    for w in sorted(out):
        agg = {}
        for k in ("fps", "ms", "cmds", "busy", "dd_ms", "draws", "passes", "up_mb"):
            v = [r[k] for r in out[w] if k in r]
            if v:
                agg[k] = sum(v) / len(v)
        res.append((w, agg))
    return res


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--from", dest="lo", type=int, default=0)
    ap.add_argument("--to", dest="hi", type=int, default=10 ** 9)
    a = ap.parse_args()
    rows = parse(open(a.log, errors="replace").read().splitlines())
    print("%8s %6s %6s %6s %6s %6s %6s %6s %6s" % ("swap", "fps", "ms", "rtbusy", "drawdn", "cmds", "draws", "passes", "upMB"))
    for w, g in windows(rows, lo=a.lo, hi=a.hi):
        print("%8d" % w + "".join(" %6.1f" % g[k] if k in g else "      -" for k in ("fps", "ms", "busy", "dd_ms", "cmds", "draws", "passes", "up_mb")))
