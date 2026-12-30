# SPDX-License-Identifier: MPL-2.0
"""Tests of shtune.py on synthetic DKSH, WDK1 files, census lines and fake SPIR-V tools (no game data).
    python3 -I tools/swhdbase/test_shtune.py"""
import io
import os
import stat
import sys
import tempfile
from contextlib import redirect_stdout, redirect_stderr

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shtune as st  # noqa: E402
import shader_cost as sc  # noqa: E402
from test_shader_cost import dksh, record, pack, w, EXIT, FFMA, TEX, MOV, MUFU, IPA  # noqa: E402

N = [0, 0]
FMUL = 0x5C680000
FADD = 0x5C580000
KIL = 0xE3300000
I2F = 0x5CB80000
FMNMX = 0x5C600000


def check(cond, what):
    N[0] += 1
    if not cond:
        N[1] += 1
        print("FAIL:", what)


def run(argv):
    o, e = io.StringIO(), io.StringIO()
    with redirect_stdout(o), redirect_stderr(e):
        rc = st.main(argv)
    return rc, o.getvalue(), e.getvalue()


def shc(f, d, ps, px, gt, vs=1):
    return "[yexp] shc f=%d d=%d vs=%016x ps=%016x tgt=1280x720 prim=4 n=3 inst=1 z=0 px=%d gt=%d" % (f, d, vs, ps, px, gt)


def main():
    base = dksh([w(FFMA), w(FMUL), w(MOV), w(MOV), w(MOV), w(TEX), EXIT], gprs=16)
    # ---- value_ops
    v = st.value_counts(st.value_ops(dksh([w(FFMA), w(FFMA), w(FMUL), w(FADD), w(MUFU), w(TEX), w(KIL), w(I2F), w(FMNMX),
                                            w(MOV), w(0x50F80000), w(0x5BB00000), w(0x5CB00000), w(0x5CA80000), EXIT]))[0])
    check(v == {"FFMA": 2, "FMUL": 1, "FADD": 1, "FMNMX": 1, "MUFU": 1, "KIL": 1, "TEX": 1, "I2F": 1, "FSWZADD": 1,
                "FSETP": 1, "F2I": 1, "F2F": 1}, "value_ops counts %s" % v)
    ops, ipa = st.value_ops(dksh([w(MOV), w(IPA), w(IPA), w(IPA, 0x0F0F), EXIT]))
    check(ops == {} and len(ipa) == 1, "moves are not value ops; IPA a set, registers ignored")
    check(st.value_counts(st.value_ops(dksh([w(0xDF580000), EXIT]))[0]) == {"TEX": 1}, "TMML (0xDx) is a texture op")
    # registers / guard predicate are ignored, every other bit counts
    a = st.value_ops(dksh([w(FMUL, 0x0102), w(FFMA, 0x0304), EXIT]))
    check(a == st.value_ops(dksh([w(FMUL, 0x0506), w(FFMA, 0x0708, guard=0)])), "register renaming ignored")
    check(a != st.value_ops(dksh([w(FMUL | 0x1000, 0x0102), w(FFMA, 0x0304), EXIT])), "an FMUL modifier bit counts")
    check(a != st.value_ops(dksh([w(FMUL, 0x0102), w(FFMA | 0x40, 0x0304), EXIT])), "an FFMA modifier bit counts")
    check(st.value_ops(dksh([w(MUFU), EXIT])) != st.value_ops(dksh([w(MUFU, 1 << 20), EXIT])),
          "MUFU sub-op (bits 20-23) counts")
    f51 = 0x51800000
    check(st.value_ops(dksh([w(f51 | 0x7F80, 0x0102), EXIT])) == st.value_ops(dksh([w(f51, 0x0102), EXIT])),
          "FFMA reg/cbuf form: register B (39-46) ignored")
    check(st.value_ops(dksh([w(f51, 0x0102 | 1 << 20), EXIT])) != st.value_ops(dksh([w(f51, 0x0102), EXIT])),
          "FFMA reg/cbuf form: constant-buffer offset (20-38) counts")
    check(st.value_ops(dksh([w(0xD8240000, 1 << 28), EXIT])) == st.value_ops(dksh([w(0xD8240000), EXIT])),
          "TEXS second destination ignored")
    check(st.value_ops(dksh([w(0xD8240000 | 1 << 4), EXIT])) != st.value_ops(dksh([w(0xD8240000), EXIT])),
          "TEXS texture index counts")
    check(st.value_ops(dksh([w(0x4C680000, 0x0102), EXIT])) != st.value_ops(dksh([w(0x4C680000, 0x0102 | 1 << 20), EXIT])),
          "constant-buffer offset counts")
    cov = [(v, m) for v, m, c in sc.OPS if c in ("fp32", "mufu", "tex", "kil", "conv")]
    known = [(v, m) for _, v, m, _ in st.VALUE_OPS]
    left = [hex(v) for v, m in cov if (v, m) not in known and v not in (0x5CE00000, 0x4CE00000, 0x38E00000)]  # I2I: integer
    check(not left, "every float / sfu / tex / kil / conversion form of shader_cost.OPS is compared: missing %s" % left)
    # ---- gate_one
    shorter = dksh([w(FFMA), w(FMUL), w(MOV), w(TEX), EXIT], gprs=16)
    k, why = st.gate_one(base, shorter)
    check(k and "candidate" in why and "bench pending" in why, "shorter, same value ops: kept (%s)" % why)
    check("exact" not in why.replace("bench", ""), "the gate never claims exactness")
    check(st.gate_one(base, base) == (False, "same code"), "same code dropped")
    check(not st.gate_one(base, None)[0], "no candidate dropped")
    check(not st.gate_one(None, shorter)[0], "not in base dropped")
    fused = dksh([w(FFMA), w(FFMA), w(MOV), w(TEX), EXIT], gprs=16)  # FMUL+? -> FFMA: a rounding change
    k, why = st.gate_one(base, fused)
    check(not k and "value ops differ" in why and "FMUL 1->0" in why, "fusion change dropped (%s)" % why)
    k, why = st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), w(MOV), w(MOV), w(MOV), w(TEX), EXIT], gprs=16))
    check(not k and "not shorter" in why, "longer dropped")
    k, why = st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), w(MOV), w(TEX), EXIT], gprs=16))
    check(k, "one fewer: kept")
    k, why = st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), w(MOV), w(MOV), w(MOV), w(TEX), EXIT][:6] + [EXIT], gprs=16))
    check(not k and "not shorter" in why, "equal length dropped (%s)" % why)
    k, why = st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), w(TEX), EXIT], gprs=48))
    check(not k and "fewer warps" in why, "occupancy loss dropped (%s)" % why)
    k, why = st.gate_one(dksh([w(FFMA), w(FMUL), w(MOV), w(MOV), w(TEX), EXIT], gprs=48),
                         dksh([w(FFMA), w(FMUL), w(MOV), w(TEX), EXIT], gprs=56))
    check(not k and "fewer warps (42 -> 36)" in why, "a small occupancy loss dropped too (%s)" % why)
    k, _ = st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), w(TEX), EXIT], gprs=8))
    check(k, "fewer registers kept")
    k, why = st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), w(TEX), EXIT], gprs=16, typ=0))
    check(not k and "stage" in why, "stage change dropped (%s)" % why)
    check(not st.gate_one(base, dksh([w(FFMA), w(FMUL), w(MOV), EXIT], gprs=16))[0], "lost TEX dropped")
    check(not st.gate_one(base, dksh([w(FFMA), w(FMUL), w(KIL), w(TEX), EXIT], gprs=16))[0], "added KIL dropped")
    k, why = st.gate_one(base, dksh([w(FFMA), w(FMUL | 0x1000), w(MOV), w(TEX), EXIT], gprs=16))
    check(not k and "other modifiers" in why, "same counts, a changed modifier dropped (%s)" % why)
    k, why = st.gate_one(dksh([w(FFMA), w(IPA), w(MOV), w(MOV), EXIT]), dksh([w(FFMA), w(IPA), w(IPA), EXIT]))
    check(k, "a repeated interpolation is not a change (%s)" % why)
    k, why = st.gate_one(dksh([w(FFMA), w(IPA), w(MOV), w(MOV), EXIT]), dksh([w(FFMA), w(IPA | 0x10), EXIT]))
    check(not k and "interpolations" in why, "another interpolation dropped (%s)" % why)
    check(st.gate_one(base, b"junk") == (False, "not a DKSH"), "unparseable candidate dropped")
    import struct
    y = bytearray(shorter)
    struct.pack_into("<I", y, 24 + 20, 64)  # program scratch
    k, why = st.gate_one(base, bytes(y))
    check(not k and "scratch" in why, "more scratch dropped (%s)" % why)
    x = bytearray(shorter)
    x[256 + 48 + 1] ^= 1  # a program-header byte (ctl 256 + entry 48)
    k, why = st.gate_one(base, bytes(x))
    check(not k and "header" in why, "program header change dropped (%s)" % why)

    with tempfile.TemporaryDirectory() as d:
        bp, cp = os.path.join(d, "base.wdk1"), os.path.join(d, "cand.wdk1")
        open(bp, "wb").write(pack([record(4, 0xA, base), record(4, 0xB, base), record(4, 0xA, fused)]))
        open(cp, "wb").write(pack([record(4, 0xA, shorter), record(4, 0xB, fused), record(4, 0xC, shorter)]))
        rows, _ = st.gate(bp, cp)
        check([(h, k) for h, k, _ in rows] == [(0xA, True), (0xB, False), (0xC, False)],
              "gate rows (first base record wins, missing base dropped) %s" % rows)
        out = os.path.join(d, "kept")
        rc, o, _ = run(["gate", bp, cp, "--tsv", os.path.join(d, "g.tsv"), "--dksh-dir", out])
        check(rc == 0 and o.strip().splitlines()[-1] == "keep: 000000000000000a", "gate cli keep line: %r" % o[-60:])
        check(sorted(os.listdir(out)) == ["000000000000000a.dksh"], "only kept DKSH written")
        check(open(os.path.join(out, "000000000000000a.dksh"), "rb").read() == shorter, "kept DKSH bytes = candidate")
        tsv = open(os.path.join(d, "g.tsv")).read().splitlines()
        check(tsv[0] == "hash\tverdict\twhy" and len(tsv) == 4, "gate tsv")
        up = os.path.join(d, "other.wdk1")
        open(up, "wb").write(pack([record(4, 0xA, shorter)], uam=0x9999))
        rc, _, e = run(["gate", bp, up])
        check(rc == 2 and "uamId differs" in e, "uamId mismatch refused")
        open(os.path.join(out, "00000000000000ff.dksh"), "wb").write(b"old")
        run(["gate", bp, cp, "--dksh-dir", out])
        check(sorted(os.listdir(out)) == ["000000000000000a.dksh"], "old DKSH of an earlier gate removed")
        # arm round trip with shader_cost (the next step of the pipeline): only the kept hash changes
        ap = os.path.join(d, "arm.wdk1")
        with redirect_stdout(io.StringIO()):
            sc.main(["arm", bp, out, ap, "--hash", "a"])
        arm = st.records(ap)
        check(arm[0xA][1] == shorter and arm[0xB][1] == base, "arm swapped only the kept shader")

        # ---- rank_measured
        lines = [shc(600, 0, 0xA, 100, 1000), shc(600, 1, 0xB, 50, 3000),
                 shc(1200, 0, 0xA, 300, 3000), shc(1200, 1, 0xB, 50, 1000), shc(1200, 2, 0xB, 10, 2000),
                 "[yexp] shc-frame f=1800 draws=9 overflow=1 unwritten=0", shc(1800, 0, 0xC, 1, 99999)]
        rows, used, per = st.rank_measured(lines)
        check(used == [600, 1200], "incomplete frame left out by default: %s" % used)
        tick = sc.GPU_TICK_NS / 1e6
        check([r[0] for r in rows] == [0xB, 0xA], "order by gt")
        check(abs(rows[0][3] - 6000 * tick / 2) < 1e-9 and abs(rows[1][3] - 4000 * tick / 2) < 1e-9, "gt per frame")
        check(abs(rows[0][4] - 0.6) < 1e-9 and abs(rows[1][4] - 0.4) < 1e-9, "shares")
        check(rows[0][1] == 1.5 and rows[0][2] == 55.0, "draws / px per frame")
        check(abs(per - 10000 * tick / 2) < 1e-9, "summed per frame")
        rows, used, _ = st.rank_measured(lines, [1200])
        check(used == [1200] and [r[0] for r in rows] == [0xA, 0xB] and abs(rows[0][4] - 0.5) < 1e-9, "chosen frame only; a tie goes by hash")
        try:
            st.rank_measured(lines, [1800]); check(False, "incomplete named frame raises")
        except ValueError as e:
            check("incomplete" in str(e), "incomplete named frame raises")
        try:
            st.rank_measured(["nothing"]); check(False, "empty log raises")
        except ValueError:
            check(True, "empty log raises")
        try:
            st.rank_measured(lines, [42]); check(False, "missing frame raises")
        except ValueError:
            check(True, "missing frame raises")
        try:
            st.rank_measured([l.rsplit(" gt=", 1)[0] for l in lines]); check(False, "no gt raises")
        except ValueError as e:
            check("gt" in str(e), "no gt raises")
        lp, pp = os.path.join(d, "log"), os.path.join(d, "p.wdk1")
        open(lp, "w").write("\n".join(lines) + "\n")
        open(pp, "wb").write(pack([record(4, 0xA, base), record(4, 0xB, shorter)]))
        rc, o, _ = run(["rank", pp, lp, "--top", "1", "--tsv", os.path.join(d, "r.tsv")])
        check(rc == 0 and "\n1\t000000000000000b\t" in o and "000000000000000a" not in o, "rank cli top 1: %r" % o)
        check(open(os.path.join(d, "r.tsv")).read().splitlines()[1].split("\t")[5] == "60.0%", "rank tsv share")
        rc, _, e = run(["rank", pp, lp, "--frames", "7"])
        check(rc == 2 and "frame 7" in e, "rank cli bad frame rc 2")

        # ---- tune with fake tools (records the commands; the third writes the output)
        fake = os.path.join(d, "tool.sh")
        log = os.path.join(d, "calls")
        open(fake, "w").write('#!/bin/sh\necho "$(basename $0) $*" >> %s\n'
                              'case "$(basename $0)" in failcross*) while [ $# -gt 0 ]; do [ "$1" = --output ] && echo half > "$2"; shift; done; exit 4;; '
                              'fail*) echo boom >&2; exit 3;; '
                              'cross*) while [ $# -gt 0 ]; do [ "$1" = --output ] && echo out > "$2"; shift; done;; esac\n' % log)
        os.chmod(fake, stat.S_IRWXU)
        for n in ("glsl", "opt", "cross", "failopt", "failcross"):
            os.symlink(fake, os.path.join(d, n))
        ind = os.path.join(d, "in")
        os.makedirs(ind)
        for f in ("0000000000000001.frag", "0000000000000002.vert", "notes.txt"):
            open(os.path.join(ind, f), "w").write("x")
        tools = ",".join(os.path.join(d, n) for n in ("glsl", "opt", "cross"))
        rc, o, _ = run(["tune", ind, os.path.join(d, "out"), "--tools", tools, "--passes=--merge-blocks"])
        calls = open(log).read().splitlines()
        check(rc == 0 and "2 written, 0 failed" in o, "tune counts: %r" % o)
        check(sorted(os.listdir(os.path.join(d, "out"))) == ["0000000000000001.frag", "0000000000000002.vert"], "tune outputs")
        check(any(c.startswith("glsl ") and "-S frag" in c for c in calls) and any("-S vert" in c for c in calls),
              "stage from the extension")
        check(any(c.startswith("opt --merge-blocks ") for c in calls), "passes given to spirv-opt")
        check(any(c.startswith("cross ") and "--version 460 --no-es" in c for c in calls), "spirv-cross GLSL 460")
        check(not any("notes" in c for c in calls), "other files ignored")
        bad = ",".join(os.path.join(d, n) for n in ("glsl", "failopt", "cross"))
        rc, o, e = run(["tune", ind, os.path.join(d, "out2"), "--tools", bad])
        check(rc == 2 and "0 written, 2 failed" in o and "failopt rc 3" in e, "tool failure reported: %r %r" % (o, e))
        check(not os.listdir(os.path.join(d, "out2")), "no output for a failed file")
        rc, _, e = run(["tune", ind, ind, "--tools", tools])
        check(rc == 2 and "input folder" in e, "same in / out folder refused")
        rc, _, e = run(["tune", ind, os.path.join(d, "out"), "--tools", tools])
        check(rc == 2 and "earlier run" in e, "non-empty out folder refused")
        rc, _, e = run(["tune", ind, os.path.join(d, "out4"), "--tools", os.path.join(d, "nope") + "," + tools.split(",", 1)[1]])
        check(rc == 2 and "nope" in e, "missing tool reported, no traceback (%r)" % e)
        bad = ",".join(os.path.join(d, n) for n in ("glsl", "opt", "failcross"))
        rc, o, e = run(["tune", ind, os.path.join(d, "out3"), "--tools", bad])
        check(rc == 2 and not os.listdir(os.path.join(d, "out3")), "a half-written output of a failed step is removed")
        check(st.DEFAULT_PASSES.split() and all(p not in st.DEFAULT_PASSES for p in
                                                ("--ccp", "--simplify-instructions", "--redundancy-elimination", "-O")),
              "default passes leave float math alone")

    print("test_shtune: %d checks, %d failed" % (N[0], N[1]))
    return 1 if N[1] else 0


if __name__ == "__main__":
    sys.exit(main())
