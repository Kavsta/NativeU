#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""(swhd-base, base/cpuprof; licence TBD by USER) yexp-events.txt (the runtime's event trace, threads.cpp evtrace, started
by YEXP_PROF_EVENTS) -> where the main thread's waits for the job workers go, per frame.

  evtrace_batches.py yexp-events.txt

Yoshi's job system: the main thread continues the two workers (C), the workers run their share, arrive at the
rendezvous (R/r) and suspend themselves (U ... u); the main thread waits at the rendezvous (R ... r) and then polls
OSIsThreadSuspended until both have suspended (I). Records: `ns kind thread object lr`, `T thread core prio name`.
Printed (means per frame, a frame = the main thread's F to its next F):
  main rdv        the main thread's R..r waits: count, ms
  main join poll  from its r to the last I before its next C: ms, polls that found a worker still running
  worker X        batches (U records), wake latency (the main thread's C to the worker's u), work wall (u to its own R,
                  or to U when it does not arrive), CPU (the U records' CPU clock), rendezvous wait of its own (R..r),
                  tail (r to U), waits for its emulated core (Q..q)
  overlap         the time both workers' work intervals run at once, as a share of the shorter one's total: 100 % = side
                  by side, 0 % = one after the other
  cpu/wall        a worker's CPU over its work wall: well below 1 = it sat ready without a host core
The decision it is for: workers one after the other, or cpu/wall low -> placement / priority; side by side with
cpu/wall near 1 -> the wait is the work itself (code speed, clock)."""
import collections
import sys


def parse(text):
    """-> (threads {guest: (core, prio, name)}, events [(ns, kind, thread, obj, lr)]) sorted by time"""
    threads, events = {}, []
    for ln in text.splitlines():
        if not ln or ln[0] == "#":
            continue
        p = ln.split(" ")
        if p[0] == "T":
            if len(p) >= 4:
                threads[int(p[1], 16)] = (int(p[2]), int(p[3]), " ".join(p[4:]))
            continue
        if len(p) != 5 or len(p[1]) != 1:
            continue
        try:
            events.append((int(p[0]), p[1], int(p[2], 16), int(p[3], 16), int(p[4], 16)))
        except ValueError:
            continue
    events.sort(key=lambda e: e[0])
    return threads, events


def intersect(a, b):
    """total overlap of two lists of [start, end) intervals, each sorted and non-overlapping"""
    i = j = 0
    total = 0
    while i < len(a) and j < len(b):
        lo, hi = max(a[i][0], b[j][0]), min(a[i][1], b[j][1])
        if hi > lo:
            total += hi - lo
        if a[i][1] < b[j][1]:
            i += 1
        else:
            j += 1
    return total


def analyse(threads, events):
    """-> dict of the numbers the text is made of (ns totals over whole frames, counts), or None without frames"""
    swaps = collections.Counter(e[2] for e in events if e[1] == "F")
    if not swaps:
        return None
    main = swaps.most_common(1)[0][0]
    ft = [e[0] for e in events if e[1] == "F" and e[2] == main]
    if len(ft) < 2:
        return None
    t0, t1 = ft[0], ft[-1]
    ev = [e for e in events if t0 <= e[0] < t1]
    res = {"main": main, "frames": len(ft) - 1, "span_ns": t1 - t0, "workers": {}}
    # the main thread
    rdv_n = rdv_ns = poll_ns = poll_miss = joins = 0
    r_open = None
    last_r = last_i = None
    continues = collections.defaultdict(list)  # worker -> times the main thread continued it
    for ns, kind, th, obj, lr in ev:
        if th != main:
            continue
        if kind == "R":
            r_open = ns
        elif kind == "r" and r_open is not None:
            rdv_n += 1
            rdv_ns += ns - r_open
            r_open = None
            last_r, last_i = ns, None
        elif kind == "I":
            poll_miss += lr
            if last_r is not None:
                last_i = ns
        elif kind == "C":
            continues[obj].append(ns)
            if last_r is not None and last_i is not None:
                poll_ns += last_i - last_r
                joins += 1
            last_r = last_i = None
    res.update(rdv_n=rdv_n, rdv_ns=rdv_ns, poll_ns=poll_ns, poll_miss=poll_miss, joins=joins)
    # the workers: every thread that suspends itself
    work = {}
    for w in sorted({e[2] for e in ev if e[1] == "U" and e[2] != main}):
        d = dict(batches=0, wake_n=0, wake_ns=0, work_ns=0, cpu_us=0, cpu_n=0, own_rdv_ns=0, tail_ns=0, core_ns=0, cpu_wall_ns=0)
        iv = []
        woke = arrived = left = q_open = None
        last_cpu = None
        cs = continues.get(w, [])
        ci = 0
        for ns, kind, th, obj, lr in ev:
            if th != w:
                continue
            if kind == "u":
                woke, arrived, left = ns, None, None
                while ci < len(cs) and cs[ci] <= ns:
                    ci += 1
                if ci:  # the last continue before it woke
                    d["wake_n"] += 1
                    d["wake_ns"] += ns - cs[ci - 1]
            elif kind == "R" and woke is not None and arrived is None:
                arrived = ns
            elif kind == "r" and arrived is not None and left is None:
                left = ns
                d["own_rdv_ns"] += ns - arrived
            elif kind == "Q":
                q_open = ns
            elif kind == "q" and q_open is not None:
                d["core_ns"] += ns - q_open
                q_open = None
            elif kind == "U":
                if woke is not None:
                    end = arrived if arrived is not None else ns
                    d["batches"] += 1
                    d["work_ns"] += end - woke
                    iv.append((woke, end))
                    if left is not None:
                        d["tail_ns"] += ns - left
                    if last_cpu is not None:  # CPU of this batch against its work wall (both only where known)
                        d["cpu_us"] += (lr - last_cpu) & 0xFFFFFFFF
                        d["cpu_n"] += 1
                        d["cpu_wall_ns"] += (end - woke) + ((ns - left) if left is not None else 0)
                last_cpu = lr
                woke = None
        work[w] = iv
        res["workers"][w] = d
    ws = sorted(work)
    res["overlap"] = None
    if len(ws) >= 2:
        a, b = work[ws[0]], work[ws[1]]
        shorter = min(sum(e - s for s, e in a), sum(e - s for s, e in b))
        if shorter > 0:
            res["overlap"] = intersect(a, b) / shorter
    return res


def text(threads, res):
    if res is None:
        return "no frames in the trace (the main thread's F records)\n"
    f = res["frames"]
    ms = lambda ns: ns / 1e6 / f
    out = ["frames %d, %.2f ms each; main thread %08X" % (f, ms(res["span_ns"]), res["main"])]
    out.append("main rdv: %.1f waits/frame, %.3f ms/frame (%.0f us each)" % (
        res["rdv_n"] / f, ms(res["rdv_ns"]), res["rdv_ns"] / 1e3 / max(res["rdv_n"], 1)))
    out.append("main join poll: %.3f ms/frame over %.1f joins/frame, %.1f polls/frame found a worker still running" % (
        ms(res["poll_ns"]), res["joins"] / f, res["poll_miss"] / f))
    for w, d in res["workers"].items():
        name = threads.get(w, (0, 0, "?"))[2]
        cw = d["cpu_us"] * 1000.0 / d["cpu_wall_ns"] if d["cpu_wall_ns"] else float("nan")
        out.append("worker %08X %s: %.1f batches/frame, wake %.0f us each, work %.3f ms/frame, CPU %.3f ms/frame, "
                   "cpu/wall %.2f, own rdv wait %.3f, tail %.3f, core waits %.3f ms/frame" % (
                       w, name, d["batches"] / f, d["wake_ns"] / 1e3 / max(d["wake_n"], 1), ms(d["work_ns"]),
                       d["cpu_us"] / 1e3 / f, cw, ms(d["own_rdv_ns"]), ms(d["tail_ns"]), ms(d["core_ns"])))
    if res["overlap"] is not None:
        out.append("overlap of the first two workers' work: %.0f%% of the shorter one" % (100 * res["overlap"]))
    return "\n".join(out) + "\n"


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) != 1:
        sys.exit(__doc__)
    with open(argv[0], errors="replace") as f:
        threads, events = parse(f.read())
    sys.stdout.write(text(threads, analyse(threads, events)))


if __name__ == "__main__":
    main()
