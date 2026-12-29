#!/usr/bin/env python3
"""Read a private native 720p replay directory. Print only aggregate timings."""

import argparse
import csv
from math import ceil
from pathlib import Path
import re
from statistics import mean, median

# Inclusive offsets from script loads, kept away from the four screenshot readbacks.
WINDOWS = [
    ("Blue District", "blue", 360, 435),
    ("Red entry", "port", 230, 350),
    ("Walk", "port", 470, 541),
    ("Fountain", "port", 625, 900),
]


def measure(directory):
    log = (directory / "yexp.log").read_text(errors="replace")
    for evidence in ("[exit] leaving: PMCS_PORT_COMPLETE", "0 unimplemented imports hit",
                     "GamePad screen: 1280x720"):
        if evidence not in log:
            raise ValueError(f"Missing replay evidence: {evidence}")
    if "[exit] last.txt:" in log:
        if not re.search(r"\[exit\] last.txt: .* status=ok exit=0\b", log):
            raise ValueError("Unsuccessful launcher receipt")
    elif "Returning to the loader" not in log:
        raise ValueError("Missing clean exit")
    marks = {}
    for index, tag in re.findall(r"\[route\] swap (\d+): mark (blue|port)\b", log):
        if tag in marks:
            raise ValueError(f"Duplicate {tag} marker")
        marks[tag] = int(index)
    if set(marks) != {"blue", "port"} or marks["blue"] >= marks["port"]:
        raise ValueError("Expected a Blue District load followed by Red District")
    samples = [(int(i), float(t)) for i, t in
               re.findall(r"gpu frame=(\d+) .*?busy_ms=([0-9.]+)", log)]
    with (directory / "pmcs-frames.csv").open(newline="") as stream:
        rows = list(csv.DictReader(stream))
    results = []
    for scene, tag, start, end in WINDOWS:
        lo, hi = marks[tag] + start, marks[tag] + end
        selected = [r for r in rows if lo - 1 <= int(r["guest_swap"]) <= hi]
        if [int(r["guest_swap"]) for r in selected] != list(range(lo - 1, hi + 1)):
            raise ValueError(f"Incomplete or duplicated swaps in {scene}")
        if any(float(r["scale"]) != 1 or int(r["movie"]) or not int(r["picture"]) for r in selected):
            raise ValueError(f"Expected fixed 720p non-movie presentations in {scene}")
        dt = sorted((int(b["ns"]) - int(a["ns"])) / 1e6 for a, b in zip(selected, selected[1:]))
        if dt[0] <= 0:
            raise ValueError(f"Invalid timestamps in {scene}")
        gpu = [ms for i, ms in samples if lo <= i <= hi]
        if not gpu:
            raise ValueError(f"Missing GPU pass census in {scene}")
        results.append((scene, len(dt), 1000 / mean(dt), median(dt), dt[ceil(.95 * len(dt)) - 1],
                        max(dt), sum(ms > 40 for ms in dt), median(gpu), len(gpu)))
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Contains yexp.log and pmcs-frames.csv")
    args = parser.parse_args()
    try:
        stats = measure(args.directory)
    except (OSError, KeyError, ValueError) as exc:
        parser.error(str(exc))
    print("Scene           N    FPS     p50    p95    max  >40ms   GPU ms  samples")
    for name, n, fps, p50, p95, peak, late, gpu, count in stats:
        print(f"{name:14} {n:3}  {fps:5.2f}  {p50:6.2f} {p95:6.2f} {peak:6.2f}  {late:4}    {gpu:5.2f}   {count:3}")
