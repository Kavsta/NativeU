#!/usr/bin/env python3
"""lock60b: report for NWIIU_SPIKE_SAMPLE files (runtime/spike_sample.h).

spike_sample_report.py FILE EXE [--funcs F] [--rpx-syms F] [--labels F] [--top N] [--max-ms M] [--import-detail]

FILE      spike_sample.txt written by the runtime (S = spike-frame samples, A = all frames).
EXE       the runner binary that wrote it (symbols via `nm -n`, cached next to FILE as <FILE>.nm).
--funcs   guest function starts, one hex address per line (e.g. every `bl` target of the RPX .text);
          blocks are grouped under the nearest start at or below them. Without it: per block.
--rpx-syms  "<hex addr> <size> <name>" rows (RPX symtab: import stubs C000xxxx -> names).
--labels  "<hex lo>-<hex hi> <name>" rows: own names for guest ranges (checked before --funcs).
--max-ms  leave spike frames longer than M ms out of the S tables (a single load frame can dominate).
--thread HEX  only rows of that guest thread (FFFFFFFE = the render thread, NWIIU_SPIKE_SAMPLE_RT=1);
          --thread -FFFFFFFE = every thread but that one.
--import-detail  split import rows by the host function they are in (a wait in a system library is
          shown as syslib<-<first runner frame>, from the frame-record walk).

Attribution per sample: inside an HLE import (guest pc C000xxxx recorded) -> import:<name>;
host pc in recomp_<addr> -> that guest block's function; host pc elsewhere but lr / frame return in
recomp_<addr> -> helper:<host sym> charged to that guest function; else runtime:<host sym>
(executor / dispatch / scheduler). Prints samples per frame for spike vs normal frames and the
excess (spike - normal) per row: what grows in the burst frames.
"""
import bisect, collections, os, re, subprocess, sys


def load_nm(exe, cache):
    if not os.path.exists(cache) or os.path.getmtime(cache) < os.path.getmtime(exe):
        out = subprocess.run(["nm", "-n", exe], capture_output=True, text=True, check=True).stdout
        with open(cache, "w") as f:
            f.write(out)
    addrs, names = [], []
    for line in open(cache):
        p = line.split()
        if len(p) == 3 and p[1] in "Tt":
            addrs.append(int(p[0], 16)); names.append(p[2])
    return addrs, names


def main(argv):
    opts = {"--funcs": None, "--rpx-syms": None, "--labels": None, "--top": "15", "--max-ms": "0",
            "--import-detail": None, "--thread": None}
    pos = []
    i = 0
    while i < len(argv):
        if argv[i] == "--import-detail": opts[argv[i]] = "1"; i += 1
        elif argv[i] in opts: opts[argv[i]] = argv[i + 1]; i += 2
        else: pos.append(argv[i]); i += 1
    if len(pos) != 2:
        print(__doc__); return 2
    path, exe = pos
    top = int(opts["--top"])
    head, rows, fms = None, [], {}
    for line in open(path):
        if line.startswith("#"): head = line.strip(); continue
        p = line.split()
        if p and p[0] == "F": fms[int(p[1])] = float(p[2]); continue
        if len(p) >= 6:
            rows.append((p[0], int(p[1], 16), int(p[2], 16), int(p[3], 16), int(p[4], 16), int(p[5]),
                         int(p[6], 16) if len(p) > 6 else 0, int(p[7], 16) if len(p) > 7 else 0,
                         int(p[8]) if len(p) > 8 else 0))
    h = dict(kv.split("=", 1) for kv in head.split()[2:]) if head else {}
    if opts["--thread"]:
        t = opts["--thread"]
        neg = t.startswith("-")
        tv = int(t.lstrip("-"), 16)
        rows = [r for r in rows if (r[4] == tv) != neg]
    frames, sframes = int(h.get("frames", 0)), int(h.get("spike_frames", 0))
    # --max-ms M: leave spike frames longer than M out of the S tables (one huge load frame can dominate)
    max_ms = float(opts["--max-ms"])
    nframes = max(1, frames - sframes)  # normal frames: never includes the left-out spike frames
    if max_ms > 0 and fms:
        drop = {f for f, v in fms.items() if v > max_ms}
        # their samples leave S and A alike (tag D = subtract from A)
        rows = [r if not (r[0] == "S" and r[8] in drop) else ("D",) + r[1:] for r in rows]
        sframes -= len(drop)
        print("left out %d spike frames > %.0f ms: %s" % (len(drop), max_ms, " ".join("%.0f" % fms[f] for f in sorted(drop))))
    addrs, names = load_nm(exe, path + ".nm")
    # nm addresses are unslid (vmaddr); samples were written minus the slide -> same space
    text_end = (addrs[-1] + (1 << 20)) if addrs else 0
    def host_sym(a):
        if a >= text_end or a < (addrs[0] if addrs else 0): return "syslib"
        k = bisect.bisect_right(addrs, a) - 1
        return names[k] if k >= 0 else "?"
    def guest_of(sym):
        m = re.match(r"_?recomp_([0-9A-F]{8})$", sym)
        return int(m[1], 16) if m else None
    imports = {}
    if opts["--rpx-syms"]:
        for line in open(opts["--rpx-syms"]):
            p = line.split()
            if len(p) >= 3: imports[int(p[0], 16)] = p[2]
    funcs = []
    if opts["--funcs"]:
        with open(opts["--funcs"]) as f:
            funcs = sorted(int(l.split()[0], 16) for l in f if l.strip())
    labels = []
    if opts["--labels"]:
        for line in open(opts["--labels"]):
            m = re.match(r"\s*([0-9A-Fa-f]+)-([0-9A-Fa-f]+)\s+(\S+)", line)
            if m: labels.append((int(m[1], 16), int(m[2], 16), m[3]))
    def func_name(g):
        for lo, hi, n in labels:
            if lo <= g < hi: return "%s(%08X)" % (n, lo)
        if funcs:
            k = bisect.bisect_right(funcs, g) - 1
            if k >= 0: return "fn_%08X" % funcs[k]
        return "blk_%08X" % g
    S, A = collections.Counter(), collections.Counter()
    SB, AB = collections.Counter(), collections.Counter()
    ST, AT = collections.Counter(), collections.Counter()
    cls_s, cls_a = collections.Counter(), collections.Counter()
    per_frame = collections.defaultdict(collections.Counter)
    for tag, pc, lr, ret, thr, n, ipc, ilr, fr in rows:
        if ipc:
            key = "import:" + imports.get(ipc, "%08X" % ipc); cls = "import"; blk = None
            if opts.get("--import-detail"):
                ps = host_sym(pc)
                where = ps if ps != "syslib" else "syslib<-" + host_sym(ret)
                key += " @" + where.lstrip("_")[:70]
        else:
            ps = host_sym(pc); g = guest_of(ps)
            if g is not None:
                key = func_name(g); cls = "guest"; blk = "blk_%08X" % g
            else:
                gl = guest_of(host_sym(lr)) if lr else None
                gr = guest_of(host_sym(ret)) if ret else None
                gc = gl if gl is not None else gr
                if gc is not None:
                    key = "helper:%s<-%s" % (ps.lstrip("_")[:40], func_name(gc)); cls = "helper"; blk = None
                else:
                    where = ps if ps != "syslib" else "syslib<-" + host_sym(ret)
                    key = "runtime:%s" % where.lstrip("_")[:70]; cls = "runtime"; blk = None
        if tag == "S" and fr: per_frame[fr][key] += n
        if tag == "D":
            A[key] -= n; AT["%08X" % thr] -= n; cls_a[cls] -= n
            if blk: AB["%s %s" % (blk, key)] -= n
            continue
        tgt, tb, tt, tc = (S, SB, ST, cls_s) if tag == "S" else (A, AB, AT, cls_a)
        tgt[key] += n; tt["%08X" % thr] += n; tc[cls] += n
        if blk: tb["%s %s" % (blk, key)] += n
    ns, na = sum(S.values()), sum(A.values())
    nn = na - ns
    ms = int(h.get("us", 1000)) / 1000.0  # one sample = <us> of guest-slice time
    print(head)
    print("frames=%d spike_frames=%d  sampled guest ms/frame: spike %.2f normal %.2f" % (
        frames, sframes, ns * ms / max(1, sframes), nn * ms / nframes))
    def table(title, sc, ac):
        print("\n== %s (ms per frame: spike / normal / excess; %% of spike samples)" % title)
        rowsx = []
        for k in set(sc) | set(ac):
            sp = sc[k] * ms / max(1, sframes); no = (ac[k] - sc[k]) * ms / nframes
            rowsx.append((sp - no, sp, no, k, 100.0 * sc[k] / max(1, ns)))
        for ex, sp, no, k, pct in sorted(rowsx, key=lambda r: -r[1])[:top]:
            print("  %6.2f %6.2f %+6.2f %5.1f%%  %s" % (sp, no, ex, pct, k))
        print("  -- by excess:")
        for ex, sp, no, k, pct in sorted(rowsx, key=lambda r: -r[0])[:max(5, top // 2)]:
            print("  %6.2f %6.2f %+6.2f %5.1f%%  %s" % (sp, no, ex, pct, k))
    table("class", cls_s, cls_a)
    table("guest thread", ST, AT)
    table("function / import / helper", S, A)
    table("guest block", SB, AB)
    if per_frame:
        print("\n== spike frames (frame index, ms, sampled ms, top 3)")
        for fr in sorted(per_frame):
            c = per_frame[fr]
            print("  %6d %7.1f %6.1f  %s" % (fr, fms.get(fr, 0), sum(c.values()) * ms,
                                           ", ".join("%s %.1f" % (k[:48], v * ms) for k, v in c.most_common(3))))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
