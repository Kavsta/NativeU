#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""A section ordering file for the Switch link (CMake -DNX_WII_HOT_ORDER=<file>: ld --section-ordering-file) from
a sampler profile (prof-samples.txt, src/nx_sampler.c) of the same code: the functions the busy threads were in
most, together and first in .text, so the hot code shares instruction-cache lines, TLB entries and pages.

  wii_hot_order.py prof-samples.txt --elf build/kirby_nx.elf -o hot_order.ld [--min 2] [--align 64] [--max 4000]
  wii_hot_order.py prof-samples.txt --nm kirby_nx.nm.txt -o hot_order.ld

A function's weight is its samples where the thread was running (the pc, not a kernel wait), plus half of those
where it was the caller (the lr), so a small helper and the function that calls it in a loop sit together.
Functions are named by the ELF the samples were taken with; the ordering file names sections (.text.<name>, as
-ffunction-sections writes them), so it fits any build of the same sources: a function a build renamed or dropped is
simply not matched. libnx's crt0 stays first (the NRO's entry and MOD0 header), as in switch.ld.
"""
import argparse
import collections
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wii_prof  # noqa: E402

# a C identifier as -ffunction-sections names a section after it (GCC's clones, .isra.0 / .part.0 / .constprop.0,
# have their own section names with the suffix: kept as they are)
SECTION_NAME = re.compile(r"^[A-Za-z_][A-Za-z0-9_.$]*$")


def weights(records, symbols, waits=wii_prof.WAIT_LEAVES):
    w = collections.Counter()
    for _thread, frames in records:
        if not frames or frames[0][0] != "p":
            continue
        leaf = symbols.name(frames[0][1])
        if leaf in waits:
            continue
        w[leaf] += 2
        if len(frames) > 1 and frames[1][0] == "p":
            caller = symbols.name(frames[1][1])
            if caller != leaf:
                w[caller] += 1
    return w


def order_text(w, minimum=2, align=None, most=4000):
    """The ordering file's text: heaviest first, ties by name (the same profile gives the same file)."""
    names = [n for n, c in sorted(w.items(), key=lambda kv: (-kv[1], kv[0]))
             if c >= minimum and SECTION_NAME.match(n) and not n.startswith("?")][:most]
    lines = ["/* wii_hot_order.py: %d functions first in .text, by sampled weight */" % len(names), ".text : {",
             "  KEEP (*(.crt0))  /* first, as in libnx's switch.ld: the NRO's entry and MOD0 header */"]
    for n in names:
        if align:
            lines.append("  . = ALIGN(%d);" % align)
        lines.append("  *(.text.%s .text.hot.%s)" % (n, n))
    lines.append("}")
    return "\n".join(lines) + "\n", names


# (kirbyregcc) s_X_rc: a WII_REGCC fast body (s_X is then its wrapper)
GUEST_FUNCTION = re.compile(r"^s_([0-9A-F]{8})(?:_rc)?(?:\.\w+)*$")


def swhd_hot_text(w, share=0.95, most=1500):
    """translate/swhd_wii.py's WII_SWHD_HOT_LIST: guest functions (SWHD's s_X) by weight, until `share` of the
    guest functions' weight is listed (SWHD puts them first, in their own files, and gives the small leaves among
    them an inline copy for their callers)."""
    guest = collections.Counter()
    for n, c in w.items():
        m = GUEST_FUNCTION.match(n)
        if m:
            guest[m.group(1)] += c
    total = sum(guest.values())
    listed, run = [], 0
    for a, c in sorted(guest.items(), key=lambda kv: (-kv[1], kv[0])):
        if run >= share * total or len(listed) >= most:
            break
        listed.append(a)
        run += c
    return ("# wii_hot_order.py: %d guest functions, %.0f%% of the sampled guest weight\n" % (
        len(listed), 100.0 * run / total if total else 0) + "".join("%s\n" % a for a in listed)), listed


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("samples")
    ap.add_argument("--elf")
    ap.add_argument("--nm", help="`nm -n` of the ELF, saved")
    ap.add_argument("--nm-tool", default="aarch64-none-elf-nm")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--min", type=int, default=2, help="least weight to be listed (2 = one running sample)")
    ap.add_argument("--align", type=int, default=0, help="align each listed function (bytes), 0 = as compiled")
    ap.add_argument("--max", type=int, default=4000)
    ap.add_argument("--swhd-hot", help="also write the guest functions' list for WII_SWHD_HOT_LIST")
    ap.add_argument("--swhd-share", type=float, default=0.95)
    a = ap.parse_args(argv)
    if a.nm:
        nm = Path(a.nm).read_text()
    elif a.elf:
        nm = subprocess.run([a.nm_tool, "-n", a.elf], capture_output=True, text=True, check=True).stdout
    else:
        ap.error("--elf or --nm")
    _tags, _base, records = wii_prof.parse(Path(a.samples).read_text())
    symbols = wii_prof.Symbols(nm)
    w = weights(records, symbols)
    text, names = order_text(w, a.min, a.align or None, a.max)
    Path(a.out).write_text(text)
    print("wii_hot_order: %d functions listed in %s" % (len(names), a.out))
    if a.swhd_hot:
        text, listed = swhd_hot_text(w, a.swhd_share)
        Path(a.swhd_hot).write_text(text)
        print("wii_hot_order: %d guest functions listed in %s" % (len(listed), a.swhd_hot))
    return 0


if __name__ == "__main__":
    sys.exit(main())
