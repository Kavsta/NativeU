# SPDX-License-Identifier: MPL-2.0 (MPL-2.0)
"""Tests of shader_cost.py on synthetic DKSH, WDK1 packs and log lines (no game data).
    python3 -I tools/swhdbase/test_shader_cost.py"""
import io
import os
import struct
import sys
import tempfile
from contextlib import redirect_stdout, redirect_stderr

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_cost as sc  # noqa: E402

N = [0, 0]


def check(cond, what):
    N[0] += 1
    if not cond:
        N[1] += 1
        print("FAIL:", what)


PT = 0x7 << 16          # guard: always
P0 = 0x0 << 16          # guard: P0
NOTPT = 0xF << 16       # guard: never (!PT)


def w(hi, lo=0, guard=PT):
    return (hi << 32) | (lo & 0xFFFFFFFF & ~(0xF << 16)) | guard


def branch(op_hi, at, target, guard=PT, cc=0xF):
    """a BRA/SSY/PBK/PCNT word at byte address `at` to `target` (relative to the next instruction)."""
    off = (target - (at + 8)) & 0xFFFFFF
    v = (op_hi << 32) | (off << 20) | guard | cc
    return v


FFMA = 0x59800000
TEX = 0xC0380000
MUFU = 0x50800000
IPA = 0xE0000000
I2F = 0x5CB80000
ISETP = 0x5B600000
MOV = 0x5C980000
SYNC = 0xF0F80000
EXIT = w(0xE3000000, 0x0F)
BRK = 0xE3400000
NOP_TAIL = 0x50B0000000070F00


def program(insns):
    """code words with a scheduling word before every 3 instructions; returns (words, address of each insn)."""
    words, addrs = [], []
    for i, x in enumerate(insns):
        if i % 3 == 0:
            words.append(0x001F8000FC0007E0)  # a scheduling word (never decoded)
        addrs.append(8 * len(words))
        words.append(x)
    while len(words) % 4:
        words.append(0)
    return words, addrs


def addr_of(i):
    """byte address (from the code start) of instruction i in program()'s layout"""
    return 32 * (i // 3) + 8 * (i % 3 + 1)


def dksh(insns, gprs=8, typ=1, cbuf=b""):
    words, _ = program(insns)
    code = b"\0" * 48 + b"\0" * sc.SPH_SIZE + struct.pack("<%dQ" % len(words), *words)
    cb_off = len(code) if cbuf else 0
    code += cbuf
    ctl = 256
    head = struct.pack("<6I", sc.DKSH_MAGIC, 24, ctl, len(code), 24, 1)
    prog = struct.pack("<6I", typ, 48, gprs, cb_off, len(cbuf), 0)
    return (head + prog).ljust(ctl, b"\0") + code


def record(stage, h, body, fill=0x11):
    return struct.pack("<BQ", stage, h) + bytes([fill]) * 128 + bytes(4) + struct.pack("<I", len(body)) + body


def pack(records, uam=0x1234, trailer=b""):
    return b"WDK1" + struct.pack("<IQ", 1, uam) + b"".join(records) + trailer


def main():
    # ---- classes
    check(sc.op_class(w(TEX)) == "tex", "tex")
    check(sc.op_class(w(0xDF580000)) == "tex", "tmml is tex")
    check(sc.op_class(w(IPA)) == "ipa", "ipa")
    check(sc.op_class(w(0xE2400000)) == "ctrl", "bra is ctrl, not ipa")
    check(sc.op_class(w(MUFU)) == "mufu", "mufu")
    check(sc.op_class(w(FFMA)) == "fp32", "ffma")
    check(sc.op_class(w(0x0C000000)) == "fp32", "ffma32i")
    check(sc.op_class(w(0x5C680000)) == "fp32", "fmul")
    check(sc.op_class(w(0x5D000000)) == "fp16", "hfma2")
    check(sc.op_class(w(I2F)) == "conv", "i2f")
    check(sc.op_class(w(ISETP)) == "int", "isetp")
    check(sc.op_class(w(0x37600000)) == "int", "isetp imm")
    check(sc.op_class(w(0x4C100000)) == "int", "iadd cbuf")
    check(sc.op_class(w(MOV)) == "move", "mov")
    check(sc.op_class(w(0xE3300000)) == "kil", "kil")
    check(sc.op_class(w(0xEF900000)) == "ldc", "ldc")
    check(sc.op_class(w(0xEFD80000)) == "attr", "ald")
    check(sc.op_class(w(SYNC)) == "ctrl", "sync")
    check(sc.op_class(w(0xF0000000)) == "other", "unknown -> other")
    # ---- occupancy
    check(sc.occupancy(32) == 64, "32 gprs -> 64 warps")
    check(sc.occupancy(33) == 51, "33 -> 40 per thread -> 51 warps")
    check(sc.occupancy(53) == 36, "53 -> 56 -> 36 warps")
    check(sc.occupancy(255) == 8, "255 -> 256 -> 8 warps")
    check(sc.occupancy(0) == 64, "0 gprs")
    # ---- straight-line program, tail dropped, padding ignored
    st = sc.dksh_stats(dksh([w(IPA), w(TEX), w(FFMA), w(FFMA), w(MUFU), EXIT, NOP_TAIL], gprs=20))
    check(st is not None, "stats")
    check(st["insns"] == 6, "6 instructions (tail NOP dropped): %s" % st["insns"])
    check(st["cls"]["tex"] == 1 and st["cls"]["fp32"] == 2 and st["cls"]["ipa"] == 1 and st["cls"]["mufu"] == 1,
          "classes %s" % st["cls"])
    check(st["gprs"] == 20 and st["warps"] == 64, "gprs/warps")
    check(st["min_ok"] and st["min_insns"] == 6, "min path = all on a straight line: %s" % st["min_insns"])
    check(sc.dksh_stats(b"XXXX" + bytes(40)) is None, "not a DKSH")
    stz = sc.dksh_stats(dksh([w(FFMA), 0, w(FFMA), EXIT]))
    check(stz["insns"] == 3, "an all-zero word is padding: %s" % stz["insns"])
    check(sc.dksh_stats(b"") is None, "empty")
    # constant buffer after the code is not code
    st2 = sc.dksh_stats(dksh([w(FFMA), EXIT], cbuf=struct.pack("<8Q", *([w(FFMA)] * 8))))
    check(st2["insns"] == 2, "constbuf not counted: %s" % st2["insns"])
    # ---- if / else: SSY end; @P0 BRA else; then-block (5); BRA end... ; else (1); end: SYNC; EXIT
    # layout: 0 SSY ->end, 1 @P0 BRA ->else, 2..6 FFMA x5, 7 SYNC, 8 FFMA (else), 9 SYNC, 10 FFMA, 11 EXIT
    end_i, else_i = 10, 8
    ins = [0] * 12
    ins[0] = branch(0xE2900000, addr_of(0), addr_of(end_i), guard=0)
    ins[1] = branch(0xE2400000, addr_of(1), addr_of(else_i), guard=P0)
    for i in range(2, 7):
        ins[i] = w(FFMA)
    ins[7] = w(SYNC, 0x0F)
    ins[8] = w(FFMA)
    ins[9] = w(SYNC, 0x0F)
    ins[10] = w(TEX)
    ins[11] = EXIT
    st = sc.dksh_stats(dksh(ins))
    check(st["min_ok"], "if/else understood")
    # shortest: SSY, BRA, FFMA(else), SYNC, TEX, EXIT = 6
    check(st["min_insns"] == 6, "if/else min = 6: %s" % st["min_insns"])
    check(st["min_cls"]["fp32"] == 1 and st["min_cls"]["tex"] == 1, "min classes %s" % st["min_cls"])
    check(st["insns"] == 12, "static 12")
    # a bundle-address target (the scheduling word) lands on its first instruction
    ins2 = list(ins)
    ins2[0] = branch(0xE2900000, addr_of(0), addr_of(end_i) - 8 if end_i % 3 == 0 else addr_of(end_i), guard=0)
    check(addr_of(9) % 32 == 8, "layout: instruction 9 starts a bundle")
    ins3 = list(ins)
    ins3[1] = branch(0xE2400000, addr_of(1), addr_of(9) - 8, guard=P0)  # -> bundle of insn 9 (SYNC)
    st = sc.dksh_stats(dksh(ins3))
    check(st["min_ok"] and st["min_insns"] == 5, "bundle-address target: %s %s" % (st["min_ok"], st["min_insns"]))
    # ---- never-taken guard falls through; unconditional BRA jumps
    ins4 = [branch(0xE2400000, addr_of(0), addr_of(3)), w(FFMA), w(FFMA), w(MOV), EXIT]
    st = sc.dksh_stats(dksh(ins4))
    check(st["min_ok"] and st["min_insns"] == 3, "BRA skips 2: %s" % st["min_insns"])
    ins5 = [branch(0xE2400000, addr_of(0), addr_of(3), guard=NOTPT), w(FFMA), w(FFMA), w(MOV), EXIT]
    st = sc.dksh_stats(dksh(ins5))
    check(st["min_insns"] == 5, "never-taken BRA: %s" % st["min_insns"])
    # BRA on a condition code (CC != T) is conditional even with PT
    ins6 = [branch(0xE2400000, addr_of(0), addr_of(3), cc=0x2), w(FFMA), w(FFMA), w(MOV), EXIT]
    check(sc.dksh_stats(dksh(ins6))["min_insns"] == 3, "CC branch: shortest takes it")
    ins6b = [branch(0xE2400000, addr_of(0), addr_of(3), cc=0x2), w(FFMA), EXIT, w(FFMA), w(FFMA), w(FFMA), EXIT]
    check(sc.dksh_stats(dksh(ins6b))["min_insns"] == 3, "CC branch: may fall through")
    # a predicated SYNC may fall through: 0 SSY ->3, 1 @P0 SYNC, 2 EXIT, 3..5 FFMA, 6 EXIT
    ins6c = [branch(0xE2900000, addr_of(0), addr_of(3), guard=0), w(SYNC, 0x0F, guard=P0), EXIT, w(FFMA), w(FFMA),
             w(FFMA), EXIT]
    check(sc.dksh_stats(dksh(ins6c))["min_insns"] == 3, "predicated SYNC falls through")
    # ---- predicated EXIT: the early way out is the shortest
    ins7 = [w(FFMA), w(0xE3000000, 0x0F, guard=P0), w(FFMA), w(FFMA), w(FFMA), EXIT]
    check(sc.dksh_stats(dksh(ins7))["min_insns"] == 2, "predicated EXIT")
    # ---- loop: PBK ->out; body; @P0 BRK; BRA ->body; out: EXIT
    # 0 PBK ->5, 1 FFMA, 2 FFMA, 3 @P0 BRK, 4 BRA ->1, 5 TEX, 6 EXIT
    ins8 = [branch(0xE2A00000, addr_of(0), addr_of(5), guard=0), w(FFMA), w(FFMA), w(BRK, 0x0F, guard=P0),
            branch(0xE2400000, addr_of(4), addr_of(1)), w(TEX), EXIT]
    st = sc.dksh_stats(dksh(ins8))
    check(st["min_ok"] and st["min_insns"] == 6, "loop once then break: %s %s" % (st["min_ok"], st["min_insns"]))
    # ---- a back-edge to the first instruction (must not hang), KIL ends the invocation
    ins9 = [w(FFMA), branch(0xE2400000, addr_of(1), addr_of(0), guard=P0), w(FFMA), EXIT]
    st = sc.dksh_stats(dksh(ins9))
    check(st["min_ok"] and st["min_insns"] == 4, "back-edge to 0: %s" % st["min_insns"])
    ins10 = [w(0xE3300000, 0x0F, guard=P0), w(FFMA), w(FFMA), w(FFMA), EXIT]
    check(sc.dksh_stats(dksh(ins10))["min_insns"] == 1, "predicated KIL ends the shortest way")
    ins11 = [w(FFMA), w(0xE3000000, 0x02), w(FFMA), w(FFMA), EXIT]
    st = sc.dksh_stats(dksh(ins11))
    check(st["min_insns"] == 2 and st["min_ok"], "EXIT on a condition code: may exit")
    ins12 = [w(0xE3300000, 0x0F), w(FFMA), EXIT]
    check(sc.dksh_stats(dksh(ins12))["min_insns"] == 1, "unconditional KIL")
    # ---- not understood: branch into nowhere, RET, SYNC without SSY, no EXIT
    bad1 = [branch(0xE2400000, addr_of(0), 0x4000), EXIT]
    st = sc.dksh_stats(dksh(bad1))
    check(not st["min_ok"] and st["min_insns"] == st["insns"], "unknown target -> static count")
    row = sc.fmt_row({"hash": 1, "stage": "ps", "draws": 1, "inv": 1, "ms_lo": 0, "ms": 0, "share": 0, "guessed": 0,
                      "gt_ms": 0}, {1: (4, st)})
    check(row.split("\t")[9] == "?", "not understood -> '?': %r" % row.split("\t")[9])
    check(not sc.dksh_stats(dksh([w(0xE3200000, 0x0F), EXIT]))["min_ok"], "RET -> not understood")
    check(not sc.dksh_stats(dksh([w(SYNC, 0x0F), EXIT]))["min_ok"], "SYNC without SSY")
    check(not sc.dksh_stats(dksh([w(FFMA), w(FFMA)]))["min_ok"], "no EXIT")
    check(sc.min_path([]) == (0, dict.fromkeys(sc.CLASSES, 0)), "empty program")
    # ---- WDK1
    d1 = dksh([w(FFMA), EXIT])
    d2 = dksh([w(TEX), w(FFMA), EXIT])
    p = pack([record(0, 0xA, d1), record(4, 0xB, d2), record(4, 0xB, d1), record(4, 0xC, b"")],
             trailer=b"YSTP" + bytes(196))
    uam, recs, end = sc.read_wdk1(p)
    check(uam == 0x1234 and len(recs) == 4, "records %d" % len(recs))
    check(p[end:end + 4] == b"YSTP", "trailer after the records")
    idx = sc.pack_index(p)
    check(idx[0xB][1]["insns"] == 3, "first record of a hash wins")
    check(idx[0xC][1] is None, "failed record = None")
    check(set(sc.pack_index(p, {0xA})) == {0xA}, "only the asked hashes analysed")
    try:
        sc.read_wdk1(b"WGS1" + bytes(20))
        check(False, "not WDK1 raises")
    except ValueError:
        check(True, "")
    check(len(sc.read_wdk1(p[:-206])[1]) == 3, "a cut last record ends the list")
    # (best1230 review) a GS record (stage 3, YEXP_GS) is read past: the records after it still count
    pg = pack([record(0, 0xA, d1), record(3, 0xD, d2), record(4, 0xB, d2)], trailer=b"YSTP" + bytes(196))
    _, rg, eg = sc.read_wdk1(pg)
    check([r[2] for r in rg] == [0xA, 0xB], "GS record skipped, later records kept")
    check(pg[eg:eg + 4] == b"YSTP", "trailer after a GS record")
    check(0xD not in sc.pack_index(pg), "no GS hash in the VS/PS index")
    # ---- log lines
    shc = ["[yexp] shc f=300 d=0 vs=000000000000000a ps=000000000000000c tgt=640x360 prim=4 n=3 inst=1 z=0 px=5",
           "[yexp] shc f=600 d=0 vs=000000000000000a ps=000000000000000b tgt=1280x720 prim=4 n=6 inst=1 z=1 px=1000",
           "[yexp] shc f=600 d=1 vs=000000000000000a ps=000000000000000b tgt=1280x720 prim=4 n=6 inst=2 z=0 px=-1 gt=3840",
           "noise",
           "[yexp] shc f=840 d=0 vs=000000000000000a ps=000000000000000c tgt=640x360 prim=4 n=3 inst=1 z=0 px=5"]
    fr = sc.read_draws(shc)
    check(sorted(fr) == [300, 600, 840] and len(fr[600]) == 2, "census frames")
    check(fr[600][0]["px"] == 1000 and fr[600][1]["px"] is None and fr[600][1]["inst"] == 2, "px -1 -> None")
    check(fr[600][0]["z"] is True and fr[600][1]["z"] is False, "z flag")
    check(fr[600][0]["gt"] is None and fr[600][1]["gt"] == 3840, "gt optional")
    trace = ["[trace] frame 77 pass x",
             "[trace]   draw #0 c0=- d=F55D1000:1024x1024/f5/depth vs 33D7E200/000000000000000A ps 33D65700/000000000000000B "
             "prim 4 count 120 inst 1 idx32; depth on",
             "[trace]   draw #1 c0=F4001000:1280x720/f1A d=- vs 00000001/000000000000000A ps 00000002/000000000000000B prim 4 count 3 inst 1",
             "[trace]   draw #1 uniforms ps[0]=(1 2 3 4)"]
    fr = sc.read_draws(trace)
    check(list(fr) == [77] and len(fr[77]) == 2, "trace frame: %s" % {k: len(v) for k, v in fr.items()})
    check(fr[77][0]["w"] == 1024 and fr[77][1]["w"] == 1280 and fr[77][0]["px"] is None, "trace targets")
    check(sc.read_draws(shc + trace).keys() == {300, 600, 840}, "census lines win over trace lines")
    # ---- rank: px weights, guess, unknown shader, order
    idx = {0xA: (0, sc.dksh_stats(dksh([w(FFMA)] * 10 + [EXIT]))), 0xB: (4, sc.dksh_stats(dksh([w(FFMA)] * 255 + [EXIT]))),
           0xC: (4, sc.dksh_stats(dksh([w(FFMA), EXIT])))}
    draws = sc.read_draws(shc)[600]
    rows, hi, lo = sc.rank(idx, draws, mhz=1000.0, px_guess=0.5)
    rb = [r for r in rows if r["hash"] == 0xB][0]
    check(rb["guessed"] == 1 and abs(rb["inv"] - (1000 + 1280 * 720 * 0.5)) < 1e-6, "px + guess: %s" % rb["inv"])
    # 256 insns -> 2 issue clocks per SMM / 2 SMM = 1 clock per pixel; 1000 MHz -> 1e-6 ms per clock
    check(abs(rb["ms"] - rb["inv"] * 1.0 / 1e6) < 1e-9, "ms model: %s" % rb["ms"])
    ra = [r for r in rows if r["hash"] == 0xA][0]
    check(ra["inv"] == 6 + 12 and ra["stage"] == "vs", "vertex invocations = count x instances")
    check(rows[0]["hash"] == 0xB, "the big pixel shader first")
    check(abs(rb["gt_ms"] - 3840 * 625.0 / 384.0 / 1e6) < 1e-12 and ra["gt_ms"] == 0, "gt ms by pixel shader")
    check(abs(sum(r["share"] for r in rows) - 1.0) < 1e-9, "shares sum to 1")
    rows, _, _ = sc.rank({}, draws)
    check(all(r["ms"] == 0 and not r["known"] for r in rows), "unknown shaders: 0 ms")
    st = idx[0xC][1]
    check(sc.clocks_per_invocation(st, True) == 1.0 / 16.0, "ROP floor for a tiny pixel shader")
    check(sc.clocks_per_invocation(st, False) < 1.0 / 16.0, "no ROP floor for vertices")
    check(sc.limiter(st) == "rop", "limiter rop")
    texy = sc.dksh_stats(dksh([w(TEX)] * 8 + [EXIT]))
    check(sc.limiter(texy) == "tex", "limiter tex: %s" % sc.limiter(texy))
    sfu = sc.dksh_stats(dksh([w(MUFU)] * 8 + [EXIT]))
    check(sc.limiter(sfu) == "sfu", "limiter sfu")
    check(abs(sc.clocks_per_invocation(sfu, True) - 0.125) < 1e-12, "sfu clocks: 8 MUFU / 32 lanes / 2 SMM")
    check(sc.limiter(idx[0xB][1]) == "issue", "limiter issue")
    # ---- CLI: stats / rank / diff / arm
    with tempfile.TemporaryDirectory() as t:
        base = os.path.join(t, "base.nxpak")
        arm = os.path.join(t, "arm.nxpak")
        out = os.path.join(t, "out.nxpak")
        log = os.path.join(t, "y.log")
        tr = b"YSTP" + bytes(60)
        open(base, "wb").write(pack([record(0, 0xA, d1), record(4, 0xB, d2), record(4, 0xC, d1, fill=0x22),
                                     record(4, 0xB, d2)], trailer=tr))
        d2s = dksh([w(TEX)] * 7 + [EXIT])
        open(arm, "wb").write(pack([record(4, 0xB, d2s, fill=0x77), record(4, 0xC, b"")], uam=0x9999))
        open(log, "w").write("\n".join(shc) + "\n")
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = sc.main(["stats", base])
        check(rc == 0 and buf.getvalue().count("\n") == 4, "stats rows")
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = sc.main(["rank", base, log, "--top", "2", "--tsv", os.path.join(t, "r.tsv")])
        check(rc == 0 and "frame 600" in buf.getvalue(), "rank picks the frame with most draws")
        check(open(os.path.join(t, "r.tsv")).read().count("\n") == 3, "rank tsv has every shader")
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            check(sc.main(["rank", base, log, "--frame", "5"]) == 2, "missing frame -> 2")
            open(os.path.join(t, "empty.log"), "w").write("x\n")
            check(sc.main(["rank", base, os.path.join(t, "empty.log")]) == 2, "no lines -> 2")
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = sc.main(["diff", base, arm, "--hash", "b"])
        check(rc == 0 and "\t3\t8\t" in buf.getvalue() and "+5" in buf.getvalue(), "diff: %r" % buf.getvalue())
        with redirect_stdout(io.StringIO()):
            rc = sc.main(["arm", base, arm, out, "--hash", "b"])
        check(rc == 0, "arm rc")
        o = open(out, "rb").read()
        b0 = open(base, "rb").read()
        u, recs, end = sc.read_wdk1(o)
        check(u == 0x1234 and o[:16] == b0[:16], "base header / uamId kept")
        check(o[end:] == tr, "trailer kept")
        check([r[2] for r in recs] == [0xA, 0xB, 0xC, 0xB], "order kept")
        check(recs[1][3] == d2s and recs[0][3] == d1 and recs[2][3] == d1, "B swapped")
        check(recs[3][3] == d2, "only the first record of B swapped (the one the runtime uses)")
        check(o[recs[1][0] + 9:recs[1][0] + 9 + 128] == bytes([0x11]) * 128, "base bindings kept for the swapped record")
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            check(sc.main(["arm", base, arm, out + "2", "--hash", "c"]) == 2, "failed arm record -> refused")
            check(sc.main(["arm", base, arm, out + "3", "--hash", "d"]) == 2, "hash missing in the arm -> refused")
            open(arm, "ab").write(record(4, 0xD, d1))
            check(sc.main(["arm", base, arm, out + "4", "--hash", "d"]) == 2, "hash missing in the base -> refused")
        check(not os.path.exists(out + "2") and not os.path.exists(out + "4"), "no output on refusal")
        # arm from a directory of <hash>.dksh files
        ad = os.path.join(t, "armdir")
        os.mkdir(ad)
        open(os.path.join(ad, "%016x.dksh" % 0xC), "wb").write(d2s)
        with redirect_stdout(io.StringIO()):
            rc = sc.main(["arm", base, ad, out + "5", "--hash", "c"])
        u, recs, end = sc.read_wdk1(open(out + "5", "rb").read())
        check(rc == 0 and recs[2][3] == d2s and recs[2][1] == 4 and recs[1][3] == d2, "arm from a directory")
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            check(sc.main(["arm", base, ad, out + "6", "--hash", "b"]) == 2, "directory without the file -> refused")
            open(os.path.join(ad, "%016x.dksh" % 0xE), "wb").write(d2s)
            check(sc.main(["arm", base, ad, out + "7", "--hash", "e"]) == 2, "file for a hash the base lacks -> refused")
        # samecode: scheduling words ignored, instructions compared
        x = dksh([w(FFMA), w(TEX), EXIT])
        y = bytearray(x)
        so = 256 + 48 + sc.SPH_SIZE
        y[so:so + 8] = struct.pack("<Q", 0x1234)  # another scheduling word
        z = dksh([w(FFMA), w(MUFU), EXIT])
        for n_, b_ in (("x", x), ("y", bytes(y)), ("z", z), ("bad", b"nope")):
            open(os.path.join(t, n_), "wb").write(b_)
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            check(sc.main(["samecode", os.path.join(t, "x"), os.path.join(t, "y")]) == 0, "samecode: sched only")
            check(sc.main(["samecode", os.path.join(t, "x"), os.path.join(t, "z")]) == 1, "samecode: other insn")
            check(sc.main(["samecode", os.path.join(t, "x"), os.path.join(t, "bad")]) == 2, "samecode: not a DKSH")
        check(sc.code_words(x) == [w(FFMA), w(TEX), EXIT], "code_words")
        # arm refusals: not a DKSH, a vertex program for a fragment record
        bd = os.path.join(t, "baddir")
        os.mkdir(bd)
        open(os.path.join(bd, "%016x.dksh" % 0xB), "wb").write(b"")
        open(os.path.join(bd, "%016x.dksh" % 0xC), "wb").write(dksh([w(FFMA), EXIT], typ=0))
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            check(sc.main(["arm", base, bd, out + "8", "--hash", "b"]) == 2, "empty arm file refused")
            check(sc.main(["arm", base, bd, out + "9", "--hash", "c"]) == 2, "vertex DKSH for a fragment record refused")
        open(os.path.join(bd, "%016x.dksh" % 0xA), "wb").write(dksh([w(FFMA), EXIT], typ=0))
        with redirect_stdout(io.StringIO()):
            check(sc.main(["arm", base, bd, out + "10", "--hash", "a"]) == 0, "vertex DKSH for a vertex record")
        # incomplete census frames: warned, not picked by default
        inc = os.path.join(t, "inc.log")
        open(inc, "w").write("\n".join(shc + ["[yexp] shc-frame f=600 draws=2 overflow=3 unwritten=0"]) + "\n")
        check(sc.incomplete_frames(open(inc).read().splitlines()) == {600: (3, 0)}, "incomplete frames")
        buf = io.StringIO()
        with redirect_stdout(buf):
            sc.main(["rank", base, inc])
        check("frame 600" not in buf.getvalue().splitlines()[0], "an incomplete frame is not the default")
        buf = io.StringIO()
        with redirect_stdout(buf):
            sc.main(["rank", base, inc, "--frame", "600"])
        check("WARNING frame 600 is incomplete" in buf.getvalue(), "incomplete frame warned")
    print("%s: %d checks, %d failed" % ("OK" if not N[1] else "FAIL", N[0], N[1]))
    return 1 if N[1] else 0


if __name__ == "__main__":
    sys.exit(main())
