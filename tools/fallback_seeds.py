#!/usr/bin/env python3
"""Classify NWIIU_FALLBACK_LOG output and write a per-game seed list for `nwiiu-recompile --extra-roots`.

Input : one or more fallback TSVs (pc, kind, entries, steps; kind I = interpreter entered at an address with no
        native block, B = a native block exists but did not fit the slice budget), plus the analyzer manifest JSON
        (`nwiiu-analyze game.rpx manifest.json`).
Output: a report (class x count / entries / steps) and, with --out, the seed file: one hex address per line, the
        reason as a comment. B rows never become seeds (a function entry exists already).
Classes (by the manifest): function_start | jump_table_target | inside_function | code_gap | outside_code.
Seeds = I rows that are word aligned, inside a code range, not already function starts, with entries >= --min-entries.
The seed list is game-derived data: keep it with the game profile (configs/<game>/), never in generic code.
"""
import argparse
import bisect
import json
import sys


def load_log(paths):
    rows = {}
    for path in paths:
        with open(path) as fp:
            for line in fp:
                if not line.strip() or line.startswith("#"):
                    continue
                parts = line.split()
                pc, kind, entries, steps = int(parts[0], 16), parts[1], int(parts[2]), int(parts[3])
                old = rows.get(pc, (kind, 0, 0))
                rows[pc] = (kind if old[0] != "B" else "B", old[1] + entries, old[2] + steps)
    return rows


class Layout:
    def __init__(self, manifest):
        funcs = sorted((int(f["start"], 16) if isinstance(f["start"], str) else f["start"],
                        int(f["end"], 16) if isinstance(f["end"], str) else f["end"]) for f in manifest["functions"])
        self.starts = [s for s, _ in funcs]
        self.ends = [e for _, e in funcs]
        self.jt = set()
        for f in manifest["functions"]:
            for a in f.get("jump_table_targets", []):
                self.jt.add(int(a, 16) if isinstance(a, str) else a)
        self.code = []
        for s in manifest.get("sections", []):
            flags = s.get("flags", 0)
            if (flags & 4 and s.get("type") == 1) or s.get("executable"):  # SHF_EXECINSTR progbits
                lo = s["address"]
                lo = int(lo, 16) if isinstance(lo, str) else lo
                self.code.append((lo, s.get("decompressed_size") or s.get("stored_size") or s.get("size", 0)))
        lo = self.starts[0] if self.starts else 0
        hi = max(self.ends) if self.ends else 0
        self.fallback_code = (lo, hi)

    def in_code(self, pc):
        if self.code:
            return any(lo <= pc < lo + size for lo, size in self.code)
        return self.fallback_code[0] <= pc < self.fallback_code[1] + 0x100000  # no section list: function span + slack

    def classify(self, pc):
        i = bisect.bisect_right(self.starts, pc) - 1
        if i >= 0 and self.starts[i] == pc:
            return "function_start"
        if pc in self.jt:
            return "jump_table_target"
        if i >= 0 and pc < self.ends[i]:
            return "inside_function"
        if self.in_code(pc):
            return "code_gap"
        return "outside_code"


def classify_rows(rows, layout):
    out = []
    for pc, (kind, entries, steps) in sorted(rows.items(), key=lambda kv: -kv[1][1]):
        out.append((pc, kind, entries, steps, layout.classify(pc)))
    return out


def seeds(classified, min_entries=1):
    return [pc for pc, kind, entries, _, cls in classified
            if kind == "I" and entries >= min_entries and pc % 4 == 0
            and cls in ("jump_table_target", "inside_function", "code_gap")]


def report(classified, top=15):
    lines = ["class\tkind\taddresses\tentries\tsteps"]
    agg = {}
    for pc, kind, entries, steps, cls in classified:
        a = agg.setdefault((cls, kind), [0, 0, 0])
        a[0] += 1; a[1] += entries; a[2] += steps
    for (cls, kind), (n, e, s) in sorted(agg.items(), key=lambda kv: -kv[1][1]):
        lines.append(f"{cls}\t{kind}\t{n}\t{e}\t{s}")
    lines.append("top by entries:")
    for pc, kind, entries, steps, cls in classified[:top]:
        lines.append(f"  {pc:08X} {kind} entries={entries} steps={steps} {cls}")
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--out")
    ap.add_argument("--min-entries", type=int, default=1)
    a = ap.parse_args(argv)
    with open(a.manifest) as fp:
        layout = Layout(json.load(fp))
    classified = classify_rows(load_log(a.logs), layout)
    print(report(classified))
    if a.out:
        picked = set(seeds(classified, a.min_entries))
        with open(a.out, "w") as fp:
            fp.write("# fallback seeds (game-derived, keep with the game profile); pc  # class entries\n")
            for pc, kind, entries, steps, cls in classified:
                if pc in picked:
                    fp.write(f"{pc:08X} # {cls} entries={entries} steps={steps}\n")
        print(f"{len(picked)} seeds -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
