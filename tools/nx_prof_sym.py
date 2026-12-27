#!/usr/bin/env python3
"""nxbest3: symbolise sdmc:/nxport/prof.tsv (NWIIU_NX_PROF=1, platform/switch/src/nx_prof.cpp) against the NRO's .elf.

usage: nx_prof_sym.py prof.tsv yoshi_nx.elf [--top 40] [--window N|all] [--mode nm|addr2line]
                      [--nm aarch64-none-elf-nm] [--addr2line aarch64-none-elf-addr2line]
The .elf is the one linked with the NRO (devkitA64 links at 0, so a TSV offset = an .elf address). Prints, per thread,
the top functions by sample share (and the per-window CPU ms from #ticks), summed over the chosen windows.

nxover: --mode nm (default) maps PCs through the .elf symbol table (bisect over `nm -n`): fast for the ~800k generated
functions, works on an .elf without debug info and names linker veneers (`<target>_veneer`, the long-branch stubs between
generated code and the runtime). --mode addr2line is the old path (debug info; inlined frames report the innermost
function). Each thread also gets a category roll-up (generated code, paged-store accessors, dispatch/scheduler, HLE
imports, renderer, libc/kernel, other), which is the split the runtime-overhead question needs. Rows of the
`guest_lr` thread (NWIIU_NX_PROF_LR=1) are the guest thread's link register: the callers of leaf helpers.
"""
import argparse
import bisect
import collections
import re
import subprocess
import sys


def parse(path):
    windows, cur = [], None
    with open(path) as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("#window"):
                parts = line.split()
                extra = dict(p.split("=", 1) for p in parts[5:] if "=" in p)
                cur = {"swap": int(parts[1]), "rows": [], "ticks": {}, "extra": extra}
                windows.append(cur)
            elif line.startswith("#ticks") and cur is not None:
                _, thread, ms = line.split()
                cur["ticks"][thread] = int(ms)
            elif line and cur is not None:
                thread, pc, count, _ = line.split("\t")
                cur["rows"].append((thread, pc, int(count)))
    return windows


def symbolise_addr2line(elf, addrs, tool):
    if not addrs:
        return {}
    out = subprocess.run([tool, "-f", "-C", "-e", elf] + addrs, capture_output=True, text=True, check=True).stdout
    lines = out.splitlines()
    return {a: lines[2 * i] for i, a in enumerate(addrs) if 2 * i < len(lines)}


class SymbolTable:
    """Text symbols sorted by address (from `nm -n -C` lines: '<hex> <type> <name>')."""

    def __init__(self, nm_lines):
        rows = []
        for line in nm_lines:
            parts = line.split(" ", 2)
            if len(parts) != 3 or parts[1] not in ("t", "T", "W", "w"):
                continue
            try:
                rows.append((int(parts[0], 16), parts[2]))
            except ValueError:
                continue
        rows.sort()
        self.addrs = [a for a, _ in rows]
        self.names = [n for _, n in rows]

    def lookup(self, addr):
        i = bisect.bisect_right(self.addrs, addr) - 1
        if i < 0:
            return None
        return self.names[i]


def symbolise_nm(elf, addrs, tool, table=None):
    if not addrs:
        return {}
    if table is None:
        out = subprocess.run([tool, "-n", "-C", elf], capture_output=True, text=True, check=True).stdout
        table = SymbolTable(out.splitlines())
    names = {}
    for a in addrs:
        name = table.lookup(int(a, 16))
        names[a] = name if name is not None else "?" + a
    return names


_CATEGORIES = [
    # (category, regex) in priority order; matched against the (demangled or veneer) name
    ("paged-store", re.compile(r"GuestMemory|legacy_fast|load_miss|store_miss|gmemcensus")),
    ("dispatch", re.compile(r"Executor::|Machine::|dispatch_recompiled|select_native_entry|aligned_native|"
                            r"execcount|framecost|CafeTurnBudget|lean_dispatch|run_slice")),
    ("hle", re.compile(r"Cafe[A-Z]|cafe_|Gx2Runtime|gx2|GX2|coreinit|HleHandler|_Function_handler.*CPUContext|"
                       r"register_handler")),
    ("generated", re.compile(r"^_*recomp_|ppc::|ppc_|nwii::runtime::ppc")),
    ("renderer", re.compile(r"WiiURenderer|deko|dk[A-Z]|SDL_|nx_sdl|rthread|Latte|latte|shader", re.I)),
    ("libc/kernel", re.compile(r"^(memcpy|memmove|memset|memcmp|strlen|malloc|free|_?_?svc|__libnx|operator new|"
                               r"operator delete|_malloc|__aeabi|__memcpy|__memset|armGetSystemTick)")),
]


def category(name):
    base = name[:-len("_veneer")] if name.endswith("_veneer") else name
    for cat, rx in _CATEGORIES:
        if rx.search(base):
            return cat
    return "other"


def report(windows, names, top, out=sys.stdout):
    per = collections.defaultdict(collections.Counter)
    cats = collections.defaultdict(collections.Counter)
    totals = collections.Counter()
    ticks = collections.Counter()
    for w in windows:
        for thread, ms in w["ticks"].items():
            ticks[thread] += ms
        for thread, pc, n in w["rows"]:
            name = names.get(pc, pc if pc.startswith("!") else "?" + pc)
            per[thread][name] += n
            cats[thread]["!abs" if pc.startswith("!") else category(name)] += n
            totals[thread] += n
    print(f"windows={len(windows)} swaps={[w['swap'] for w in windows]}", file=out)
    for w in windows:
        if w["extra"]:
            print(f"  window {w['swap']}: " + " ".join(f"{k}={v}" for k, v in w["extra"].items()), file=out)
    for thread in sorted(per):
        print(f"== {thread}: {totals[thread]} samples in the top rows, cpu {ticks[thread]} ms", file=out)
        cms = ticks[thread] / max(1, len(windows))
        print("   categories: " + ", ".join(
            f"{c} {100.0 * n / max(1, totals[thread]):.1f}%" for c, n in cats[thread].most_common()), file=out)
        if cms:
            print(f"   (cpu ms per window {cms:.0f}; multiply a share by it for ms)", file=out)
        for name, n in per[thread].most_common(top):
            print(f"{100.0 * n / max(1, totals[thread]):6.2f}%  {n:7d}  {name}", file=out)
    return cats


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("tsv")
    ap.add_argument("elf")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--window", default="all")
    ap.add_argument("--mode", choices=("nm", "addr2line"), default="nm")
    ap.add_argument("--nm", default="aarch64-none-elf-nm")
    ap.add_argument("--addr2line", default="aarch64-none-elf-addr2line")
    a = ap.parse_args(argv)
    windows = parse(a.tsv)
    if a.window != "all":
        windows = [w for w in windows if w["swap"] == int(a.window)]
    if not windows:
        print("no windows")
        return 1
    addrs = sorted({pc for w in windows for _, pc, _ in w["rows"] if not pc.startswith("!")})
    if a.mode == "nm":
        names = symbolise_nm(a.elf, addrs, a.nm)
    else:
        names = symbolise_addr2line(a.elf, addrs, a.addr2line)
    report(windows, names, a.top)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
