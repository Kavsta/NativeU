#!/usr/bin/env python3
"""Select native Wii U functions from a local interpreter dispatch histogram."""
import argparse
from bisect import bisect_left
import hashlib
import json
from pathlib import Path
import sys


def histogram(path):
    counts = {}
    for row, line in enumerate(path.read_text().splitlines(), 1):
        fields = line.split()
        if len(fields) != 2:
            raise ValueError(f"Expected a hex PC and a decimal count on line {row} of {path}")
        pc, hits = int(fields[0], 16), int(fields[1])
        if pc in counts or not 0 <= pc <= 0xffffffff or pc % 4 or not 0 <= hits <= 0xffffffff:
            raise ValueError(f"Invalid or duplicate sample on line {row} of {path}")
        counts[pc] = hits
    return counts


def selection_starts(path):
    """Read selector output. Counts can exceed a single 32-bit PC counter."""
    starts = set()
    for row, line in enumerate(path.read_text().splitlines(), 1):
        fields = line.split()
        if len(fields) != 2 or not fields[1].isdecimal():
            raise ValueError(f"Expected selector output on line {row} of {path}")
        pc = int(fields[0], 16)
        if not 0 <= pc <= 0xffffffff or pc % 4 or pc in starts:
            raise ValueError(f"Invalid or duplicate function on line {row} of {path}")
        starts.add(pc)
    return starts


def select(functions, counts, minimum, earlier=None, keep=frozenset()):
    if minimum < 0:
        raise ValueError("Negative threshold")
    if earlier and any(counts.get(pc, 0) < count for pc, count in earlier.items()):
        raise ValueError("The earlier snapshot must come from the same cumulative profile")
    pcs = sorted(counts)
    total, recent = [0], [0]
    for pc in pcs:
        total.append(total[-1] + counts[pc])
        recent.append(recent[-1] + counts[pc] - (earlier or {}).get(pc, 0))
    chosen = {}
    for f in functions:
        lo, hi = int(f["start"], 16), int(f["end"], 16)
        size = f["instruction_count"]
        if not 0 <= lo < hi <= 2**32 or lo % 4 or hi % 4 or not isinstance(size, int) or size <= 0:
            raise ValueError("Invalid analyzer function range")
        left, right = bisect_left(pcs, lo), bisect_left(pcs, hi)
        hits = total[right] - total[left]
        # A short final scene gets its own smaller threshold, so a long
        # loading loop cannot crowd recently active code out of the list.
        if lo in keep or hits > minimum * size or (earlier is not None and
                recent[right] - recent[left] > max(1, minimum // 6) * size):
            chosen[lo] = hits
    if keep - chosen.keys():
        raise ValueError("Previous selection contains functions absent from this manifest")
    if not chosen:
        raise ValueError("No functions selected. Check the revision, profile and threshold.")
    return chosen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rpx", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("profile", type=Path, help="NWIIU_EXEC_PROFILE output from interpreter")
    parser.add_argument("output", type=Path, help="new local --only-functions file")
    parser.add_argument("--keep", type=Path, help="retain function starts from an earlier selection for this RPX")
    parser.add_argument("--before", type=Path, help="earlier snapshot from the same process")
    parser.add_argument("--minimum", type=int, default=10, help="minimum mean hits per static instruction")
    args = parser.parse_args()
    try:
        manifest = json.loads(args.manifest.read_text())
        with args.rpx.open("rb") as fp:
            if hashlib.file_digest(fp, "sha256").hexdigest() != manifest["target"]["sha256"].lower():
                raise ValueError("RPX does not match the analyzer manifest")
        chosen = select(manifest["functions"], histogram(args.profile), args.minimum,
                        histogram(args.before) if args.before else None,
                        selection_starts(args.keep) if args.keep else frozenset())
        with args.output.open("x") as fp:
            for pc in sorted(chosen):
                fp.write(f"{pc:08X} {chosen[pc]}\n")
        print(f"Selected {len(chosen)} functions from {len(manifest['functions'])}", file=sys.stderr)
    except (ValueError, KeyError, TypeError, AttributeError, OSError) as exc:
        parser.exit(1, f"Selection stopped: {exc}\n")


if __name__ == "__main__":
    main()
