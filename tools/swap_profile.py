"""Summarize inclusive swap ranges from SWAP-TIMING logs and optional probe rows.

Example: python3 tools/swap_profile.py latest.log --window load=101-175
Probe rows are whitespace separated. F <swap> <tick delta> <instructions on
cores 0,1,2> <errors> [histogram...] declares a frame. Sparse R <swap> <name>
<count> <nanoseconds> <payload> rows are totals for that swap. T rows are
scheduler records and are intentionally excluded. Counters may overlap.

Use --ftr for the generic Wii U renderer with NWIIU_FRAME_TIMES=1 and
NWIIU_FRAME_TRACE=101-175 on the runner. FTR durations are rounded in the source log. Render thread times, waits and swaps can overlap
and their sum is not frame time. Neither format measures device execution.
"""
import argparse
import json
import math
import re
from collections import defaultdict
from pathlib import Path

SWAP = re.compile(r"SWAP-TIMING swap=(\d+) ns=(\d+) draws=(\d+)")
TAG = re.compile(r"\S+-(HOST|PACE) (\d+) (\d+)(?: (\d+))?")


def load(log, probe=None):
    swaps, focus, pace, rows = {}, {}, {}, {}
    with Path(log).open(errors="replace") as stream:
        for line in stream:
            match = SWAP.search(line)
            if match:
                i, ns, draws = map(int, match.groups())
                if i in swaps:
                    raise ValueError(f"duplicate swap {i}")
                swaps[i] = ns, draws
            elif match := TAG.match(line):
                tag, i, first, second = match.groups()
                if tag == "HOST":
                    focus[int(i)] = int(first)
                elif second is not None:
                    pace[int(i)] = int(first), int(second)
    if probe:
        with Path(probe).open() as stream:
            for line in stream:
                kind, key, *fields = line.split()
                i = int(key)
                if kind == "F":
                    if i in rows or len(fields) < 5:
                        raise ValueError(f"invalid frame {i}")
                    rows[i] = tuple(map(int, fields)), {}
                elif kind == "R":
                    name, n, ns, payload = fields
                    if i not in rows or name in rows[i][1]:
                        raise ValueError(f"invalid row {name} at {i}")
                    rows[i][1][name] = int(n), int(ns), int(payload)
                elif kind != "T":
                    raise ValueError(f"unexpected probe row {kind}")
        if not rows:
            raise ValueError('empty probe')
    return swaps, focus, pace, rows


def summarize(data, start, end):
    swaps, focus, pace, rows = data
    ids = range(start, end + 1)
    n = len(ids)
    if not n or any(i not in swaps for i in range(start - 1, end + 1)):
        raise ValueError(f"missing swaps in {start-1}..{end}")
    dt = sorted((swaps[i][0] - swaps[i-1][0]) / 1e6 for i in ids)
    if dt[0] <= 0:
        raise ValueError("timestamps must increase")
    out = dict(first=start, last=end, frames=n, ms=sum(dt), fps=n*1000/sum(dt),
               mean_ms=sum(dt)/n, p95_ms=dt[math.ceil(.95*n)-1],
               p99_ms=dt[math.ceil(.99*n)-1], max_ms=dt[-1],
               draws=swaps[end][1]-swaps[start-1][1],
               focused=sum(focus.get(i) == 1 for i in ids),
               unknown_focus=sum(i not in focus for i in ids))
    if all(i in pace for i in ids):
        out.update(work_ms=sum(pace[i][0] for i in ids)/1e6,
                   wait_ms=sum(pace[i][1] for i in ids)/1e6)
    if rows:
        if any(i not in rows for i in ids):
            raise ValueError("probe coverage incomplete")
        ticks, c0, c1, c2, errors, *bins = [
            sum(col) for col in zip(*(rows[i][0] for i in ids), strict=True)]
        totals = defaultdict(lambda: [0, 0, 0])
        for i in ids:
            for name, values in rows[i][1].items():
                for j, value in enumerate(values):
                    totals[name][j] += value
        out.update(ticks=ticks, instructions=[c0,c1,c2], errors=errors, histogram=bins,
                   counters={k:dict(count=x, ns=y, payload=z, ms_per_frame=y/1e6/n)
                             for k,(x,y,z) in sorted(totals.items())})
    return out


def load_ftr(log):
    """Parse already differenced FTR records without inventing draw or focus data."""
    data = {}
    with Path(log).open(errors="replace") as stream:
        for line in stream:
            if not line.startswith("FTR "):
                continue
            fields = dict(item.split("=", 1) for item in line.split()[1:7])
            i = int(fields["swap"])
            if i in data:
                raise ValueError(f"duplicate FTR swap {i}")
            sample = {k: float(fields[k]) for k in ("ms", "rt_busy", "gwait", "swap_ms")}
            if any(not math.isfinite(v) or v < 0 for v in sample.values()):
                raise ValueError(f"invalid FTR timing at {i}")
            sample["rt_cmds"] = int(fields["rt_cmds"])
            if sample["rt_cmds"] < 0:
                raise ValueError(f"invalid FTR command count at {i}")
            data[i] = sample
    return data


def ftr_summary(data, start, end):
    ids = range(start, end + 1)
    n = len(ids)
    if not n or any(i not in data for i in ids):
        raise ValueError(f"missing FTR swaps in {start}..{end}")
    dt = sorted(data[i]["ms"] for i in ids)
    if not sum(dt):
        raise ValueError("FTR duration rounded to zero")
    return dict(first=start, last=end, frames=n, ms=sum(dt), fps=n*1000/sum(dt),
                mean_ms=sum(dt)/n, p95_ms=dt[math.ceil(.95*n)-1],
                p99_ms=dt[math.ceil(.99*n)-1], max_ms=dt[-1], unknown_focus=n,
                render_commands=sum(data[i]["rt_cmds"] for i in ids),
                mean_render_busy_ms=sum(data[i]["rt_busy"] for i in ids)/n,
                mean_fence_wait_ms=sum(data[i]["gwait"] for i in ids)/n,
                mean_swap_ms=sum(data[i]["swap_ms"] for i in ids)/n)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--probe", type=Path)
    mode.add_argument("--ftr", action="store_true")
    parser.add_argument("--window", action="append", required=True, metavar="NAME=FIRST-LAST")
    args = parser.parse_args()
    report = {}
    try:
        data = load_ftr(args.log) if args.ftr else load(args.log, args.probe)
        summary = ftr_summary if args.ftr else summarize
        for window in args.window:
            name, bounds = window.split("=")
            start, end = map(int, bounds.split("-"))
            if not name or name in report:
                raise ValueError("window names must be unique and nonempty")
            report[name] = summary(data, start, end)
    except (OSError, KeyError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
