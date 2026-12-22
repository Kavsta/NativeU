#!/usr/bin/env python3
"""Summarize paired run measurements from a portable CSV table."""

import argparse
import csv
import math
import statistics
import sys
from collections import defaultdict
from pathlib import Path


def paired_means(path, control, candidate):
    """Return (pair, n, mean delta, median delta) for each matched pair.

    CSV columns are pair, condition, sample, value. Each pair must contain one
    control and one candidate value for every sample key. Other conditions are
    ignored, allowing one table to contain a wider experiment matrix.
    """
    if control == candidate:
        raise ValueError("control and candidate must differ")
    cells = defaultdict(dict)
    with Path(path).open(newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        required = {"pair", "condition", "sample", "value"}
        fields = reader.fieldnames or []
        if len(fields) != len(set(fields)):
            raise ValueError("CSV column names must be unique")
        if not required.issubset(fields):
            raise ValueError("CSV needs pair, condition, sample, and value columns")
        for line, row in enumerate(reader, 2):
            if None in row or any(row.get(name) is None for name in required):
                raise ValueError(f"line {line}: incomplete or extra CSV fields")
            condition = row["condition"].strip()
            if condition not in (control, candidate):
                continue
            pair, sample = row["pair"].strip(), row["sample"].strip()
            if not pair or not sample:
                raise ValueError(f"line {line}: pair and sample must be nonempty")
            key = (pair, sample)
            if condition in cells[key]:
                raise ValueError(f"line {line}: duplicate {condition} for {pair}/{sample}")
            try:
                value = float(row["value"])
            except (TypeError, ValueError) as exc:
                raise ValueError(f"line {line}: value must be numeric") from exc
            if not math.isfinite(value):
                raise ValueError(f"line {line}: value must be finite")
            cells[key][condition] = value

    by_pair = defaultdict(list)
    for (pair, sample), values in cells.items():
        if set(values) != {control, candidate}:
            raise ValueError(f"incomplete pair {pair}/{sample}")
        by_pair[pair].append(values[candidate] - values[control])
    if not by_pair:
        raise ValueError("no matched measurements")
    rows = []
    for pair in sorted(by_pair):
        diffs = by_pair[pair]
        rows.append((pair, len(diffs), statistics.fmean(diffs), statistics.median(diffs)))
    return rows


def render(rows, control, candidate):
    means = [row[2] for row in rows]
    wins = sum(x < 0 for x in means)
    ties = sum(x == 0 for x in means)
    losses = sum(x > 0 for x in means)
    out = [f"# Paired measurements: {candidate} minus {control}", "",
           "Positive deltas mean the candidate value is larger.", "",
           "|Pair|Samples|Mean delta|Median delta|", "|---|---:|---:|---:|"]
    out.extend(f"|{pair}|{n}|{mean:.6g}|{median:.6g}|" for pair, n, mean, median in rows)
    out.extend(["", f"Pairs: {len(rows)}; mean of pair means: {statistics.fmean(means):.6g}; "
                f"pair wins/ties/losses: {wins}/{ties}/{losses}."])
    return "\n".join(out)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", help="CSV with pair, condition, sample, value columns")
    parser.add_argument("--control", required=True)
    parser.add_argument("--candidate", required=True)
    args = parser.parse_args(argv)
    if args.control == args.candidate:
        parser.error("control and candidate must differ")
    try:
        print(render(paired_means(args.csv, args.control, args.candidate),
                     args.control, args.candidate))
    except (OSError, ValueError) as exc:
        print(f"paired_runs: {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
