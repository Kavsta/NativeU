#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""One row for a bench run of the Wii runtime: medians over a window of seconds of the log.

The log's own lines, one set a second (WII_RECOMP_FPS_LOG=1, + WII_RECOMP_CPU_LOG=1 and
WII_RECOMP_GX_ZONES=1 when wanted):
    fps F
    cpu game G commands C frames N mmio M
    zones game ... | gx parse ... idle I
and every few seconds the backend's running totals:
    present P: D draws (...), ..., K copies, ...
Second i is the i-th fps line (1-based). The window is [--from, --to] (default 50 to the
last second but two). Draws and copies a frame come from the present lines inside the window
(totals' difference over presents' difference), so windows compare like for like. Zones are
the median of each zone's per-second value.

    wii_bench_summary.py LOG [--from S] [--to S] [--tag T] [--tsv FILE] [--meta k=v ...]
prints a short text summary; with --tsv appends one row (header written when the file is new).
"""
import argparse
import os
import re
import statistics
import sys

ZONES = ["game", "ring-full", "handed", "idle", "audio", "pipe", "disc", "irq", "gx-parse", "gx-draw", "gx-vertex", "gx-tev", "gx-xf",
         "gx-shader", "gx-texture", "gx-state", "gx-backend", "gx-copy", "gx-present", "gx-clear", "gx-fence", "gx-acquire", "gx-handed",
         "gx-held", "gx-yield", "gx-idle", "mix-run", "mix-wait"]
COLUMNS = ["tag", "seconds", "window", "fps", "fps_p10", "game_ms", "gx_ms", "draws_f", "copies_f", "uploads_f"] + \
          ["z_" + z for z in ZONES] + ["meta"]

PRESENT = re.compile(r"^present (\d+): (\d+) draws .*? (\d+) uploads .*? (\d+) copies")
CPU = re.compile(r"^cpu game (-?[\d.]+) commands (-?[\d.]+) frames (\d+)")


def zone_values(line):
    """{'game': 1.0, ..., 'gx-parse': ...} from a zones line."""
    head, _, gx = line[len("zones "):].partition(" | gx ")
    gx, _, mix = gx.partition(" | mix ")  # Older logs have no mix part (and no pipe/disc/irq: those stay empty).
    values = {}
    for part, prefix in ((head, ""), (gx, "gx-"), (mix, "mix-")):
        words = part.split()
        for name, value in zip(words[0::2], words[1::2]):
            values[prefix + name] = float(value)
    return values


def parse(lines):
    """Seconds: a list of dicts {fps, game, gx, zones}; presents: (second, present, draws, uploads, copies)."""
    seconds, presents = [], []
    for line in lines:
        line = line.rstrip("\n")
        if line.startswith("fps "):
            try:
                seconds.append({"fps": float(line.split()[1])})
            except (IndexError, ValueError):
                continue
        elif not seconds:
            continue
        elif m := CPU.match(line):
            seconds[-1]["game"], seconds[-1]["gx"] = float(m.group(1)), float(m.group(2))
        elif line.startswith("zones "):
            seconds[-1]["zones"] = zone_values(line)
        elif m := PRESENT.match(line):
            presents.append((len(seconds), int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4))))
    return seconds, presents


def median(values):
    values = [v for v in values if v is not None and v >= 0]
    return statistics.median(values) if values else None


def summarize(lines, first=50, last=None):
    seconds, presents = parse(lines)
    if last is None:
        last = len(seconds) - 2
    window = seconds[first - 1:last] if first >= 1 else seconds[:last]
    row = {"seconds": len(seconds), "window": f"{first}-{last}"}
    fps = sorted(s["fps"] for s in window)
    row["fps"] = median(fps)
    row["fps_p10"] = fps[len(fps) // 10] if fps else None
    row["game_ms"] = median([s.get("game") for s in window])
    row["gx_ms"] = median([s.get("gx") for s in window])
    inside = [p for p in presents if first <= p[0] <= last]
    if len(inside) >= 2 and inside[-1][1] > inside[0][1]:
        frames = inside[-1][1] - inside[0][1]
        row["draws_f"] = (inside[-1][2] - inside[0][2]) / frames
        row["uploads_f"] = (inside[-1][3] - inside[0][3]) / frames
        row["copies_f"] = (inside[-1][4] - inside[0][4]) / frames
    for zone in ZONES:
        row["z_" + zone] = median([s["zones"].get(zone) for s in window if "zones" in s])
    return row


def cell(value):
    if value is None:
        return "-"
    if isinstance(value, float):
        return f"{value:.2f}"
    return str(value)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--from", dest="first", type=int, default=50)
    ap.add_argument("--to", dest="last", type=int)
    ap.add_argument("--tag", default="")
    ap.add_argument("--tsv")
    ap.add_argument("--meta", nargs="*", default=[])
    args = ap.parse_args(argv)
    with open(args.log, errors="replace") as f:
        row = summarize(f, args.first, args.last)
    row["tag"] = args.tag
    row["meta"] = " ".join(args.meta)
    print(f"{args.tag}: window s{row['window']} of {row['seconds']}: fps {cell(row['fps'])} (p10 {cell(row['fps_p10'])}), "
          f"game {cell(row['game_ms'])} ms/f, gx {cell(row['gx_ms'])} ms/f, draws/f {cell(row.get('draws_f'))}, "
          f"copies/f {cell(row.get('copies_f'))}, uploads/f {cell(row.get('uploads_f'))}")
    zones = [(z, row["z_" + z]) for z in ZONES if row["z_" + z] is not None]
    if zones:
        print("  zones ms/f (median): " + ", ".join(f"{z} {v:.2f}" for z, v in zones))
    if args.tsv:
        new = not os.path.exists(args.tsv) or os.path.getsize(args.tsv) == 0
        with open(args.tsv, "a") as out:
            if new:
                out.write("\t".join(COLUMNS) + "\n")
            out.write("\t".join(cell(row.get(c)) for c in COLUMNS) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
