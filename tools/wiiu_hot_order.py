#!/usr/bin/env python3
"""Hot-block link order from NWIIU_EXEC_PROFILE runs (hotcold, docs/hot-layout.md).

  wiiu_hot_order.py order PROFILE... -o hot_pcs.txt [--hot 0.90] [--warm 0.999]
      PROFILE = "PC COUNT" lines of a run with NWIIU_EXEC_PROFILE=<file>
      NWIIU_EXEC_PROFILE_BLOCKS=1 (every block entry counted). Each profile is
      normalised to 1, so a long run does not outweigh a short one. Blocks are
      ranked by summed share and cut into tiers: 0 = the hottest blocks that
      make up --hot of all block entries, 1 = up to --warm, 2 = every other
      block that ran. Output "PC ppm tier" lines, tier by tier, ascending PC
      inside a tier (neighbours in the guest stay neighbours on the host).
      Feed it to `nwiiu-recompile --hot-order`.
  wiiu_hot_order.py size ORDER SYMBOLS [--page 16384]
      SYMBOLS = `nm -n` of the linked program. Reports, per tier, the blocks,
      their bytes, the span they cover and the distinct pages they touch.
"""
import argparse
from pathlib import Path
import re
import sys


def read_profile(path):
    counts = {}
    for row, line in enumerate(Path(path).read_text().splitlines(), 1):
        fields = line.split()
        if not fields or fields[0].startswith("#"):
            continue
        if len(fields) != 2 or not fields[1].isdecimal():
            raise ValueError(f"Expected a hex PC and a decimal count on line {row} of {path}")
        pc = int(fields[0], 16)
        if not 0 <= pc <= 0xFFFFFFFF or pc in counts:
            raise ValueError(f"Invalid or duplicate PC on line {row} of {path}")
        counts[pc] = int(fields[1])
    return counts


def order(profiles, hot=0.90, warm=0.999):
    """[(pc, share, tier)] in link order. profiles = list of {pc: count}."""
    if not 0 < hot <= warm <= 1:
        raise ValueError("Need 0 < hot <= warm <= 1")
    share = {}
    used = 0
    for counts in profiles:
        total = sum(counts.values())
        if total == 0:
            continue
        used += 1
        for pc, hits in counts.items():
            if hits:
                share[pc] = share.get(pc, 0.0) + hits / total
    if not used:
        return []
    ranked = sorted(share, key=lambda pc: (-share[pc], pc))
    rows, running = [], 0.0
    for pc in ranked:
        # the share before this block decides (1e-9: float sums of exact shares)
        tier = 0 if running < hot * used - 1e-9 else 1 if running < warm * used - 1e-9 else 2
        running += share[pc]
        rows.append((pc, share[pc] / used, tier))
    rows.sort(key=lambda row: (row[2], row[0]))
    return rows


def read_order(path):
    rows = []
    for line in Path(path).read_text().splitlines():
        fields = line.split()
        if not fields or fields[0].startswith("#"):
            continue
        rows.append((int(fields[0], 16), int(fields[2]) if len(fields) > 2 else 0))
    return rows


def read_symbols(path):
    """`nm -n` text -> sorted [(address, name)] of text symbols."""
    symbols = []
    for line in Path(path).read_text().splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[1] in "tT":
            symbols.append((int(fields[0], 16), fields[2]))
    symbols.sort()
    return symbols


def sizes(order_rows, symbols, page=16384):
    """Per tier: blocks found, bytes, span and distinct pages of their code."""
    where = {}
    for index, (address, name) in enumerate(symbols):
        match = re.fullmatch(r"_?recomp_([0-9A-Fa-f]{8})", name)
        if match and index + 1 < len(symbols):
            where[int(match.group(1), 16)] = (address, symbols[index + 1][0] - address)
    tiers = {}
    for pc, tier in order_rows:
        if pc not in where:
            continue
        address, size = where[pc]
        entry = tiers.setdefault(tier, {"blocks": 0, "bytes": 0, "lo": address,
                                        "hi": address + size, "pages": set()})
        entry["blocks"] += 1
        entry["bytes"] += size
        entry["lo"] = min(entry["lo"], address)
        entry["hi"] = max(entry["hi"], address + size)
        entry["pages"].update(range(address // page, (address + size - 1) // page + 1))
    return {tier: {"blocks": e["blocks"], "bytes": e["bytes"], "span": e["hi"] - e["lo"],
                   "pages": len(e["pages"])} for tier, e in sorted(tiers.items())}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("order")
    make.add_argument("profiles", nargs="+", type=Path)
    make.add_argument("-o", "--output", type=Path, required=True)
    make.add_argument("--hot", type=float, default=0.90)
    make.add_argument("--warm", type=float, default=0.999)
    measure = commands.add_parser("size")
    measure.add_argument("order", type=Path)
    measure.add_argument("symbols", type=Path)
    measure.add_argument("--page", type=int, default=16384)
    args = parser.parse_args(argv)
    try:
        if args.command == "order":
            rows = order([read_profile(path) for path in args.profiles], args.hot, args.warm)
            if not rows:
                raise ValueError("The profiles hold no block entries")
            args.output.write_text("".join(f"{pc:08X} {round(share * 1e6)} {tier}\n"
                                           for pc, share, tier in rows))
            for tier in (0, 1, 2):
                print(f"tier {tier}: {sum(1 for row in rows if row[2] == tier)} blocks")
        else:
            report = sizes(read_order(args.order), read_symbols(args.symbols), args.page)
            total = {"blocks": 0, "bytes": 0}
            for tier, entry in report.items():
                total["blocks"] += entry["blocks"]
                total["bytes"] += entry["bytes"]
                print(f"tier {tier}: blocks={entry['blocks']} bytes={entry['bytes']} "
                      f"span={entry['span']} pages={entry['pages']}")
            print(f"all: blocks={total['blocks']} bytes={total['bytes']}")
    except (OSError, ValueError) as error:
        print(f"wiiu_hot_order: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
