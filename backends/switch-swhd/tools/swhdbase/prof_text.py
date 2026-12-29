#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""(swhd-base, base/cpuprof; licence TBD by USER) prof-samples.txt (runtime/src/yexp/yexp_prof_text.h, the thread
sampler's file as text, pulled from a HW run folder) back into the sampler's binary file, and a first table.

  prof_text.py to-bin prof-samples.txt prof.samples      # byte for byte the card's prof.samples
  prof_text.py summary prof-samples.txt [--wall-ms W --swaps N] [--nm scbl.nm.txt] [--top 25]

Then: tools/switch/main_profile.py prof.samples --elf <the build's scbl.elf> --thread <tag> (build host: the build slot or the
package's ELF; the samples hold the executable's base, not a build id).

summary: per thread the share of its samples in a kernel wait (the leaf is one of libnx's svc stubs: needs --nm, the
output of `aarch64-none-elf-nm -n <elf>`) against the rest ("busy": running, or ready and waiting for a host core:
the sampler cannot tell these apart), busy ms per frame with --wall-ms/--swaps (the '[yexp-prof] done' line), and
the top leaf functions of the busy samples. Guest functions are f_XXXXXXXX."""
import argparse
import bisect
import collections
import struct
import sys

GUEST_TAG = 1 << 63
MAX_FRAMES = 64
INSIDE = 1 << 32  # yexp_prof_text.h kInside: an address this far past the base is not in the executable
# libnx svc stubs a parked thread is sampled in (the pc is the instruction after the svc)
WAIT_LEAVES = ("svcWaitSynchronization", "svcWaitProcessWideKeyAtomic", "svcArbitrateLock", "svcSleepThread",
               "svcWaitForAddress", "svcReplyAndReceive", "svcCancelSynchronization", "svcSendSyncRequest")


class Bad(Exception):
    pass


def parse(text):
    """-> (tags, base, records [(thread, [frame, ...])]) with frames as the binary's 64-bit values"""
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    if not lines or not lines[0].startswith("YEXPPROFT1 "):
        raise Bad("not a YEXPPROFT1 file")
    try:
        n = int(lines[0].split()[1])
    except (IndexError, ValueError):
        raise Bad("bad thread count")
    if n < 0 or len(lines) < n + 2:
        raise Bad("header cut off")
    tags = lines[1:1 + n]
    b = lines[1 + n].split()
    if len(b) != 2 or b[0] != "base":
        raise Bad("no base line")
    base = int(b[1], 16)
    records = []
    for no, ln in enumerate(lines[2 + n:], 3 + n):
        p = ln.split(" ")
        try:
            thread = int(p[0])
            frames = []
            for f in p[1:]:
                if f[0] == "g":
                    v = int(f[1:], 16)
                    if v & GUEST_TAG:
                        raise ValueError
                    frames.append(GUEST_TAG | v)
                elif f[0] == "x":
                    frames.append(int(f[1:], 16))
                else:
                    frames.append(base + int(f, 16))
        except (ValueError, IndexError):
            raise Bad("line %d: bad record" % no)
        if len(frames) > MAX_FRAMES or not 0 <= thread < 1 << 32 or any(not 0 <= f < 1 << 64 for f in frames):
            raise Bad("line %d: out of range" % no)
        records.append((thread, frames))
    return tags, base, records


def to_bin(tags, base, records):
    out = [("WWHDSAMP1 %d\n" % len(tags)).encode()]
    out += [(t + "\n").encode() for t in tags]
    out.append(("base %x\n" % base).encode())
    for thread, frames in records:
        out.append(struct.pack("<II%dQ" % len(frames), thread, len(frames), *frames))
    return b"".join(out)


def read_nm(path):
    addrs, names = [], []
    with open(path, errors="replace") as f:
        for ln in f:
            p = ln.split()
            # `nm -n` (address type name) or `nm -n -S` (address size type name)
            if len(p) >= 3 and p[-2] in ("t", "T", "w", "W"):
                addrs.append(int(p[0], 16))
                names.append(p[-1])
    order = sorted(range(len(addrs)), key=lambda i: addrs[i])
    return [addrs[i] for i in order], [names[i] for i in order]


def leaf_name(frame, base, sym):
    if frame & GUEST_TAG:
        return "guest_ret_%08X" % (frame & 0xFFFFFFFF)
    if frame < base or frame - base >= INSIDE:
        return "abs_%x" % frame  # (a library or the kernel's side: never the executable's last symbol)
    if not sym:
        return "+%x" % (frame - base)
    addrs, names = sym
    i = bisect.bisect_right(addrs, frame - base) - 1
    return names[i] if i >= 0 else "+%x" % (frame - base)


def summary(tags, base, records, sym=None, wall_ms=None, swaps=None, top=25):
    """-> text. Per thread: samples, wait share (needs symbols), busy ms/frame, top busy leaves."""
    by = collections.defaultdict(list)
    for thread, frames in records:
        if thread < len(tags) and frames:
            by[thread].append(frames[0])
    out = []
    frame_ms = wall_ms / swaps if wall_ms and swaps else None
    for t in sorted(by):
        leaves = [leaf_name(f, base, sym) for f in by[t]]
        n = len(leaves)
        waits = sum(1 for x in leaves if x in WAIT_LEAVES)
        busy = n - waits
        line = "== %s: %d samples, in a kernel wait %.1f%%, busy %.1f%%" % (tags[t], n, 100.0 * waits / n, 100.0 * busy / n)
        if frame_ms:
            line += " = %.2f ms/frame of %.2f" % (frame_ms * busy / n, frame_ms)
        if not sym:
            line += " (no symbols: every sample counts as busy)"
        out.append(line)
        c = collections.Counter(x for x in leaves if x not in WAIT_LEAVES)
        for name, k in c.most_common(top):
            row = "   %6.2f%%" % (100.0 * k / n)
            if frame_ms:
                row += " %7.3f ms/f" % (frame_ms * k / n)
            out.append(row + "  " + name)
    return "\n".join(out) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("to-bin")
    b.add_argument("text")
    b.add_argument("out")
    s = sub.add_parser("summary")
    s.add_argument("text")
    s.add_argument("--nm")
    s.add_argument("--wall-ms", type=float)
    s.add_argument("--swaps", type=int)
    s.add_argument("--top", type=int, default=25)
    a = ap.parse_args(argv)
    try:
        with open(a.text, errors="replace") as f:
            tags, base, records = parse(f.read())
    except Bad as e:
        sys.exit("%s: %s" % (a.text, e))
    if a.cmd == "to-bin":
        with open(a.out, "wb") as f:
            f.write(to_bin(tags, base, records))
        print("%s: %d threads, %d records" % (a.out, len(tags), len(records)))
    else:
        sys.stdout.write(summary(tags, base, records, read_nm(a.nm) if a.nm else None, a.wall_ms, a.swaps, a.top))


if __name__ == "__main__":
    main()
