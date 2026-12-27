#!/usr/bin/env python3
"""nxlayout: profile-guided .text layout of the Switch NRO from HARDWARE samples (NWIIU_NX_PROF prof.tsv).

Why: the NRO's .text is ~400 MB (760 k generated blocks). On the console (Cortex-A57: 48 KB L1 I-cache, 48-entry L1
iTLB, 1024-entry L2 TLB, 4 KB pages) the code that runs must sit in as few pages as possible. The export's
`--hot-order ... --hot-tiers` packs tiers 0/1 of a Ryujinx/Mac profile at the front, sorted by NAME (guest address), and
only libnwiiu_runtime.a goes right after them: newlib / libnx / libstdc++ / the renderer TUs stay at the END of the
400 MB text, so every runtime -> memcpy / mutexLock / svc* / malloc call is a long-branch veneer (a console
profile + the NRO's nm show memcpy, free, mutexLock, svcSendSyncRequest ... veneers 32 MB into .text).

What it does (link only: no export regeneration, shard objects unchanged):
  build  prof.tsv... + `nm -n -S` of the .elf THAT RAN  ->  hw_layout.txt (heat buckets of input-section names).
         Samples are mapped to symbols, symbols to the input sections GCC gives them (-ffunction-sections):
           recomp_X / recomp_X_p / nwii_t<n>_recomp_X_p -> .text.hot.nwii_t0_recomp_X_p, .text.hot.nwii_t1_recomp_X_p,
                                                          .text.hot.recomp_X_p, .text.recomp_X_p, .text.recomp_X
           <sym>.cold                                    -> .text.unlikely.<sym>
           <other function>                              -> .text.<sym>, .text.hot.<sym>
         The names are build independent (a block keeps its symbol across codegen words), so samples of one NRO lay
         out another one of the same title. Wait / sleep svc stubs carry no I-side weight and are not ranked.
         Buckets: cumulative share of ranked samples <= each --cover value (default 0.5, 0.9, 0.99, 0.999).
  order  hw_layout.txt [+ the export's hot_sections.ld]  ->  the linker's --section-ordering-file:
           crt0, fault entry, buckets (hottest first), the export's tiers, libnwiiu_runtime.a, then every other
           non-shard input (newlib, libnx, libstdc++, deko3d, renderer TUs) so the runtime reaches them by BL.
         One statement per bucket (GNU ld 2.46 is quadratic in statements: nxcode, 35 k statements > 7 min).
         An input section is placed by its first matching statement, so the later tier / runtime statements only
         pick up what the buckets did not take.

Used by platform/switch/CMakeLists.txt when -DNWIIU_NX_HW_LAYOUT=<hw_layout.txt> is set (default empty = old link,
byte-identical). Large pages: Horizon gives user mode no way to ask for 64 KB / 2 MB code mappings (no svc / libnx
call takes a page size); this layout is the lever that exists: fewer distinct 4 KB pages + no veneers.
"""
import argparse
import bisect
import collections
import re
import sys

WAIT_SYMS = re.compile(r"^(svcWait|svcSleepThread|svcWaitSynchronization|svcWaitProcessWideKeyAtomic|"
                       r"svcArbitrateLock|svcReplyAndReceive)")
BLOCK = re.compile(r"^(?:nwii_t(\d)_)?recomp_([0-9A-Fa-f]{8})(_p)?(\.cold)?$")
VENEER = re.compile(r"_veneer$")
KINDS_DEFAULT = ("guest", "render")
SHARD_FILES = "*block_*.cpp.o*"   # the generated shards (nx_recompiled objects): stay behind everything else


def parse_nm(lines):
    """`nm -n [-S]` text -> sorted [(addr, size, name)] of text symbols (size 0 when nm had no -S)."""
    rows = []
    for line in lines:
        p = line.split()
        if len(p) == 4 and p[2] in "tTwW":
            rows.append((int(p[0], 16), int(p[1], 16), p[3]))
        elif len(p) == 3 and p[1] in "tTwW":
            rows.append((int(p[0], 16), 0, p[2]))
    rows.sort()
    return rows


class Symbols:
    def __init__(self, rows):
        self.rows = rows
        self.addrs = [r[0] for r in rows]

    def lookup(self, pc):
        """Symbol containing pc; among aliases at one address the plainest name (no .localalias, no tier prefix)."""
        i = bisect.bisect_right(self.addrs, pc) - 1
        if i < 0:
            return None
        a = self.rows[i][0]
        cands = []
        while i >= 0 and self.rows[i][0] == a:
            cands.append(self.rows[i])
            i -= 1
        sized = [r for r in cands if r[1]]
        if sized and all(pc >= r[0] + r[1] for r in sized):
            return None   # past the end of a sized symbol: padding / unnamed code
        cands.sort(key=lambda r: (r[2].endswith(".localalias"), r[2].startswith("nwii_t"), len(r[2])))
        return cands[0][2]


def strip_alias(name):
    return name[:-len(".localalias")] if name.endswith(".localalias") else name


# GCC clone / LTO suffixes: the same source function under another assembler name in another build (-Os vs O2+LTO).
CLONE_SUFFIX = re.compile(r"(?:\.(?:constprop|isra|part|lto_priv|localalias)(?:\.\d+)?)+$")


def base_name(name):
    """Source-level identity of a function symbol: `f.constprop.0`, `f.lto_priv.3`, `f.isra.0.lto_priv.1` -> `f`."""
    return CLONE_SUFFIX.sub("", name)


class Retarget:
    """nxpgo: maps symbols ranked in the build that RAN to the names the same functions carry in the TARGET build
    (`nm` of a build of the same source and flags, e.g. O2+LTO, where -Os names gained .lto_priv.N / .constprop.N or
    lost them). Exact names only (no linker wildcards: ld matches literal names by prefix tree). Blocks keep their
    names in every build and pass through; `.cold` parts stay out (they are not hot). A name with no target variant
    is kept as is."""

    def __init__(self, rows):
        self.by_base = collections.defaultdict(set)
        for _, _, n in rows:
            n = strip_alias(n)
            if n.endswith(".cold") or VENEER.search(n) or BLOCK.match(n):
                continue
            self.by_base[base_name(n)].add(n)

    def names(self, name):
        name = strip_alias(name)
        if BLOCK.match(name) or name.endswith(".cold"):
            return [name]
        hit = self.by_base.get(base_name(name))
        if not hit:
            return [name]
        return sorted(hit)


def section_names(name):
    """Input sections a symbol's code can live in (ELF, GCC -ffunction-sections); [] for linker stubs."""
    name = strip_alias(name)
    if VENEER.search(name):
        return []
    m = BLOCK.match(name)
    if m:
        x, cold = m.group(2).upper(), m.group(4)
        if cold:
            base = name[:-len(".cold")]
            return [".text.unlikely." + base]
        return [".text.hot.nwii_t0_recomp_%s_p" % x, ".text.hot.nwii_t1_recomp_%s_p" % x,
                ".text.hot.recomp_%s_p" % x, ".text.recomp_%s_p" % x, ".text.recomp_%s" % x]
    if name.endswith(".cold"):
        return [".text.unlikely." + name[:-len(".cold")]]
    return [".text." + name, ".text.hot." + name]


def parse_prof(text, kinds, lo=None, hi=None):
    """nx_prof.cpp prof.tsv -> Counter{pc: samples} for the chosen kinds and window range."""
    out = collections.Counter()
    win = None
    for line in text.splitlines():
        if line.startswith("#window"):
            win = int(line.split()[1])
            continue
        if not line or line.startswith("#"):
            continue
        p = line.split("\t")
        if len(p) < 3 or p[0] not in kinds:
            continue
        if (lo is not None and (win is None or win < lo)) or (hi is not None and (win is None or win > hi)):
            continue
        try:
            out[int(p[1], 16)] += int(p[2])
        except ValueError:
            continue   # '!0x..' rows (failed context reads)
    return out


def rank(samples, syms):
    """-> (ranked [(name, weight)] hottest first, waits [names], unmapped weight)."""
    w = collections.Counter()
    waits = set()
    unmapped = 0
    for pc, c in samples.items():
        n = syms.lookup(pc)
        if n is None:
            unmapped += c
            continue
        n = strip_alias(n)
        if WAIT_SYMS.match(n):
            waits.add(n)
            continue
        if not section_names(n):
            unmapped += c   # veneer: the target is sampled on its own when it runs
            continue
        w[n] += c
    ranked = sorted(w.items(), key=lambda kv: (-kv[1], kv[0]))
    return ranked, sorted(waits), unmapped


def buckets(ranked, cover):
    """Split hottest-first symbols at cumulative shares; a symbol goes to the first bucket whose bound it reaches."""
    total = sum(c for _, c in ranked)
    out = [[] for _ in cover]
    acc = 0
    for name, c in ranked:
        share_before = acc / total if total else 1.0
        acc += c
        for i, bound in enumerate(cover):
            if share_before < bound:
                out[i].append(name)
                break
    return out


def write_layout(bks, waits, cover, f, header="", retarget=None):
    f.write("# nx_hw_layout v1%s\n" % header)
    seen = set()
    for i, (bound, names) in enumerate(zip(cover, bks)):
        syms = (list(waits) if i == 0 else []) + list(names)
        if retarget is not None:
            syms = [t for n in syms for t in retarget.names(n)]
        sec = []
        for n in syms:
            for x in section_names(n):
                if x not in seen:   # ld places a section by its first match: a later duplicate only costs time
                    seen.add(x)
                    sec.append(x)
        f.write("bucket %d cover=%g symbols=%d\n" % (i, bound, len(names) + (len(waits) if i == 0 else 0)))
        for s in sec:
            f.write("  %s\n" % s)


def read_layout(text):
    """hw_layout.txt -> [[section names] per bucket]; raises ValueError on a malformed file."""
    lines = text.splitlines()
    if not lines or not lines[0].startswith("# nx_hw_layout v1"):
        raise ValueError("not an nx_hw_layout v1 file")
    out = []
    for line in lines[1:]:
        if line.startswith("bucket "):
            out.append([])
        elif line.startswith("  ") and out:
            s = line.strip()
            if not re.match(r"^\.text\.[A-Za-z0-9_.$]+$", s):
                raise ValueError("bad section name: %r" % s)
            out[-1].append(s)
        elif line.strip() and not line.startswith("#"):
            raise ValueError("unexpected line: %r" % line)
    return out


def order_file(layout_buckets, hot_sections="", runtime_lib="libnwiiu_runtime.a", shard_files=SHARD_FILES):
    """The --section-ordering-file text (see the module doc). Without layout buckets it equals the old CMake text."""
    t = ".text : {\n  KEEP (*(.crt0))\n  KEEP (*(.text.nwii_fault_entry))\n"
    for names in layout_buckets:
        if names:
            t += "  *(" + "\n    ".join(names) + ")\n"
    t += hot_sections
    if hot_sections or layout_buckets:
        t += "  *%s:*(.text.unlikely .text.unlikely.* .text.hot .text.hot.* .text .text.*)\n" % runtime_lib
    if layout_buckets:
        # EXCLUDE_FILE before the file pattern applies to every section in the list (inside the parentheses it
        # would only cover the first one: ld manual, "Input Section Basics")
        t += "  EXCLUDE_FILE(%s) *(.text.unlikely .text.unlikely.* .text.hot .text.hot.* .text .text.*)\n" % shard_files
    return t + "}\n"


def stats(ranked, bks, syms_by_name):
    lines = []
    total = sum(c for _, c in ranked) or 1
    acc = 0
    for i, names in enumerate(bks):
        b = sum(syms_by_name.get(n, 0) for n in names)
        c = sum(dict(ranked)[n] for n in names) if names else 0
        acc += c
        lines.append("bucket %d: %d symbols, %d bytes (%d 4K pages packed), %.1f %% of ranked samples (cum %.1f %%)"
                     % (i, len(names), b, (b + 4095) // 4096, 100.0 * c / total, 100.0 * acc / total))
    return lines


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("prof", nargs="+")
    b.add_argument("--nm", required=True, help="`aarch64-none-elf-nm -n -S` of the .elf of the NRO that wrote prof.tsv")
    b.add_argument("--kinds", default=",".join(KINDS_DEFAULT))
    b.add_argument("--cover", default="0.5,0.9,0.99,0.999")
    b.add_argument("--target-nm", help="`nm -n -S` of a build of the SAME source + flags as the one to link (e.g. the "
                   "previous O2lto NRO): runtime names are rewritten to that build's clone / LTO names")
    b.add_argument("--swaps", help="LO-HI window range")
    b.add_argument("-o", "--out", required=True)
    o = sub.add_parser("order")
    o.add_argument("layout")
    o.add_argument("--hot-sections", help="the export's hot_sections.ld (absent: no tiers)")
    o.add_argument("-o", "--out", required=True)
    a = ap.parse_args(argv)
    if a.cmd == "build":
        cover = [float(x) for x in a.cover.split(",")]
        if not cover or cover != sorted(cover) or cover[-1] > 1.0 or cover[0] <= 0.0:
            ap.error("--cover: increasing shares in (0, 1]")
        lo = hi = None
        if a.swaps:
            lo, hi = (int(x) for x in a.swaps.split("-"))
        kinds = tuple(k for k in a.kinds.split(",") if k)
        with open(a.nm) as f:
            rows = parse_nm(f)
        syms = Symbols(rows)
        samples = collections.Counter()
        for p in a.prof:
            with open(p) as f:
                samples.update(parse_prof(f.read(), kinds, lo, hi))
        ranked, waits, unmapped = rank(samples, syms)
        if not ranked:
            print("nx_hw_layout: no ranked samples (kinds %s)" % ",".join(kinds), file=sys.stderr)
            return 2
        bks = buckets(ranked, cover)
        by_name = {}
        for addr, size, n in rows:
            n = strip_alias(n)
            by_name[n] = max(by_name.get(n, 0), size)
        rt = None
        if a.target_nm:
            with open(a.target_nm) as f:
                rt = Retarget(parse_nm(f))
        with open(a.out, "w") as f:
            write_layout(bks, waits, cover, f, " kinds=%s samples=%d unmapped=%d%s" %
                         (",".join(kinds), sum(samples.values()), unmapped, " retargeted" if rt else ""), rt)
        for line in stats(ranked, bks, by_name):
            print(line)
        print("waits (unranked, bucket 0): %d; unmapped samples: %d" % (len(waits), unmapped))
        return 0
    with open(a.layout) as f:
        lb = read_layout(f.read())
    hs = ""
    if a.hot_sections:
        with open(a.hot_sections) as f:
            hs = f.read()
    with open(a.out, "w") as f:
        f.write(order_file(lb, hs))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
