#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The Switch sampler's file (src/nx_sampler.c: prof-samples.txt in the run folder, NX_WII_PROF_S) as a
table of where each thread's time goes, named from the build's ELF.

  wii_prof.py prof-samples.txt --elf build/kirby_nx.elf [--thread game] [--top 30] [--log kirby.log]
  wii_prof.py prof-samples.txt --nm kirby_nx.nm.txt ...        # `aarch64-none-elf-nm -n <elf>` saved

The file is swhd-base's YEXPPROFT1 text (base/cpuprof yexp_prof_text.h): a header, the thread tags,
the program's base as loaded, then one sample a line: <thread> <frame>..., a frame being <hex> (inside
the program, minus its base: the ELF's address from __start__), g<hex> (a guest return address, from
the PowerPC stack) or x<hex> (anything else). The first frame is where the thread was (its pc), the
second the lr, then the frame records the stack still holds.

Per thread: the share of samples waiting in the kernel (the pc in one of libnx's svc stubs) against the
rest ("busy": running, or ready and waiting for its core), then the busy samples' top functions by self
time (the pc), by time inside (any frame, once a sample), and the guest functions the time was spent
under (the innermost guest return address). Translated guest code is f_XXXXXXXX (its guest address).
With --log, the sampler's line ("game thread N ms of processor a picture") turns shares into ms a picture.
"""
import argparse
import bisect
import collections
import re
import subprocess
import sys

GUEST = 1 << 63
WAIT_LEAVES = ("svcWaitSynchronization", "svcWaitProcessWideKeyAtomic", "svcArbitrateLock", "svcSleepThread",
               "svcWaitForAddress", "svcReplyAndReceive", "svcSendSyncRequest", "svcWaitSynchronizationSingle")


class Bad(Exception):
    pass


def parse(text):
    """-> (tags, base, [(thread, [frame...])]); frames: ("p", offset) | ("g", guest) | ("x", value)."""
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
    for no, line in enumerate(lines[2 + n:], 3 + n):
        parts = line.split(" ")
        try:
            thread = int(parts[0])
            frames = []
            for f in parts[1:]:
                if f[0] in "gx":
                    frames.append((f[0], int(f[1:], 16)))
                else:
                    frames.append(("p", int(f, 16)))
        except (ValueError, IndexError):
            raise Bad("line %d: bad record" % no)
        if not 0 <= thread < n:
            raise Bad("line %d: thread %d of %d" % (no, thread, n))
        records.append((thread, frames))
    return tags, base, records


class Symbols:
    """Text symbols from `nm -n`: an address -> the function holding it."""

    def __init__(self, nm_text):
        pairs = []
        self.start = 0
        for line in nm_text.splitlines():
            parts = line.split()
            if len(parts) != 3:
                continue
            address, kind, name = parts
            try:
                value = int(address, 16)
            except ValueError:
                continue
            if name == "__start__":
                self.start = value
            if kind in "tTwW":
                pairs.append((value, name))
        pairs.sort()
        self.addresses = [a for a, _ in pairs]
        self.names = [n for _, n in pairs]

    def name(self, offset):
        address = offset + self.start
        i = bisect.bisect_right(self.addresses, address) - 1
        return self.names[i] if i >= 0 else "?%x" % address


# emit.py's functions are f_xxxxxxxx; with translate/swhd_wii.py the body is SWHD's s_XXXXXXXX (f_ is then a thin entry).
# (kirbyregcc) s_X_rc: a WII_REGCC fast body
GUEST_NAME = re.compile(r"^(?:f_([0-9a-f]{8})|s_([0-9A-F]{8})(?:_rc)?)$")


def label(name):
    m = GUEST_NAME.match(name)
    return "%s (guest %s)" % (name, (m.group(1) or m.group(2)).lower()) if m else name


def summarise(tags, records, symbols, thread=None, top=30, ms_per_picture=None):
    out = []
    wanted = [i for i, t in enumerate(tags) if thread is None or t == thread]
    if thread is not None and not wanted:
        raise Bad("no thread %r (threads: %s)" % (thread, ", ".join(tags)))
    for t in wanted:
        mine = [frames for th, frames in records if th == t]
        if not mine:
            out.append("thread %s: no samples" % tags[t])
            continue
        waits, busy = 0, []
        for frames in mine:
            leaf = symbols.name(frames[0][1]) if frames and frames[0][0] == "p" else None
            if leaf in WAIT_LEAVES:
                waits += 1
            else:
                busy.append(frames)
        total = len(mine)
        out.append("thread %s: %d samples, %.1f %% waiting in the kernel, %d busy" % (tags[t], total, 100.0 * waits / total, len(busy)))
        if not busy:
            continue
        scale = None
        # A thread's processor ms a picture over its busy samples: a number is the game thread's (older
        # logs), a dict holds each thread's ("prof: thread <tag> N ms of processor a picture" lines).
        thread_ms = ms_per_picture.get(tags[t]) if isinstance(ms_per_picture, dict) else (
            ms_per_picture if tags[t] == "game" else None)
        if thread_ms is not None:
            scale = thread_ms / len(busy)
        self_count, inside, under = collections.Counter(), collections.Counter(), collections.Counter()
        for frames in busy:
            names = [symbols.name(v) if k == "p" else None for k, v in frames]
            if names and names[0]:
                self_count[names[0]] += 1
            for n in set(n for n in names if n):
                inside[n] += 1
            guest = next((v for k, v in frames if k == "g"), None)
            under["guest %08x" % guest if guest is not None else "(no guest frame)"] += 1

        def table(title, counter):
            out.append("  %s:" % title)
            for name, count in counter.most_common(top):
                share = 100.0 * count / len(busy)
                ms = "  %6.2f ms/picture" % (count * scale) if scale is not None else ""
                out.append("    %6.2f %%  %6d%s  %s" % (share, count, ms, label(name)))

        table("self (where the pc was)", self_count)
        table("inside (any frame)", inside)
        table("under the guest return address", under)
    return "\n".join(out)


def parse_ranges(text):
    """--ranges "name=lo-hi,name=lo-hi" (guest addresses, hex, hi exclusive) -> [(name, lo, hi)]."""
    out = []
    for part in filter(None, (x.strip() for x in text.split(","))):
        m = re.match(r"^([\w.-]+)=([0-9a-fA-F]{1,8})-([0-9a-fA-F]{1,8})$", part)
        if not m:
            raise Bad("bad range %r (want name=lo-hi, hex guest addresses)" % part)
        lo, hi = int(m.group(2), 16), int(m.group(3), 16)
        if hi <= lo:
            raise Bad("empty range %r" % part)
        out.append((m.group(1), lo, hi))
    return out


def sample_guest(frames, symbols):
    """The guest function a busy sample's time is charged to: the innermost translated function on the host
    stack (pc first: runtime helpers count under the guest code that called them), else the innermost guest
    return address; None for runtime work with no guest code under it."""
    for k, v in frames:
        if k == "p":
            m = GUEST_NAME.match(symbols.name(v))
            if m:
                return int(m.group(1) or m.group(2), 16)
    return next((v for k, v in frames if k == "g"), None)


def split_by_ranges(tags, records, symbols, ranges, thread="game", ms_per_picture=None):
    """One thread's busy samples split by guest address range (first match wins), as shares and, with the
    sampler's ms a picture, ms a picture: the game thread's time by library (step 0 of kirbyengine1)."""
    if thread not in tags:
        raise Bad("no thread %r (threads: %s)" % (thread, ", ".join(tags)))
    t = tags.index(thread)
    counts, busy = collections.Counter(), 0
    for th, frames in records:
        if th != t:
            continue
        leaf = symbols.name(frames[0][1]) if frames and frames[0][0] == "p" else None
        if leaf in WAIT_LEAVES:
            continue
        busy += 1
        guest = sample_guest(frames, symbols)
        if guest is None:
            counts["(runtime, no guest code)"] += 1
            continue
        counts[next((name for name, lo, hi in ranges if lo <= guest < hi), "(other guest code)")] += 1
    thread_ms = ms_per_picture.get(thread) if isinstance(ms_per_picture, dict) else ms_per_picture
    out = ["split of thread %s by guest range: %d busy samples" % (thread, busy)]
    order = [name for name, _, _ in ranges] + ["(other guest code)", "(runtime, no guest code)"]
    for name in order:
        count = counts.get(name, 0)
        share = 100.0 * count / busy if busy else 0.0
        ms = "  %6.2f ms/picture" % (count * thread_ms / busy) if thread_ms is not None and busy else ""
        out.append("  %6.2f %%  %6d%s  %s" % (share, count, ms, name))
    return "\n".join(out)


def ms_from_log(text):
    found = re.findall(r"prof: .*game thread ([0-9.]+) ms of processor a picture", text)
    return float(found[-1]) if found else None


def thread_ms_from_log(text):
    """Each sampled thread's ms a picture: the per-thread lines (hw9 on), else the game thread's alone."""
    found = dict(re.findall(r"prof: thread (.+?) ([0-9.]+) ms of processor a picture", text))
    ms = {tag: float(value) for tag, value in found.items()}
    if "game" not in ms and ms_from_log(text) is not None:
        ms["game"] = ms_from_log(text)
    return ms or None


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("samples")
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--elf", help="the build's ELF (aarch64-none-elf-nm is run on it)")
    g.add_argument("--nm", help="saved output of aarch64-none-elf-nm -n <elf>")
    p.add_argument("--nm-tool", default="aarch64-none-elf-nm")
    p.add_argument("--thread")
    p.add_argument("--top", type=int, default=30)
    p.add_argument("--log", help="the run's log: the sampler's ms a picture for the game thread")
    p.add_argument("--ranges", help="also split one thread (--thread, default game) by guest address range: "
                                    "\"name=lo-hi,...\" (hex; title addresses stay in local notes, not here)")
    a = p.parse_args(argv)
    with open(a.samples) as f:
        tags, _, records = parse(f.read())
    if a.nm:
        with open(a.nm) as f:
            nm_text = f.read()
    else:
        nm_text = subprocess.run([a.nm_tool, "-n", a.elf], check=True, capture_output=True, text=True).stdout
    ms = None
    if a.log:
        with open(a.log, errors="replace") as f:
            ms = thread_ms_from_log(f.read())
    symbols = Symbols(nm_text)
    if a.ranges:
        print(split_by_ranges(tags, records, symbols, parse_ranges(a.ranges), a.thread or "game", ms))
        return 0
    print(summarise(tags, records, symbols, a.thread, a.top, ms))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Bad as e:
        print("wii_prof: %s" % e, file=sys.stderr)
        sys.exit(2)
