# SPDX-License-Identifier: MPL-2.0 (MPL-2.0)
"""(swhd-base yexpshopt) Per-shader GPU cost estimate for the deko3d renderer, without the console.

Reads a WDK1 shader pack (runtime gfx/deko/shader_files.h: DKSH by GLSL hash, from uam) and the draws of a frame from
a yexp log, and ranks the shaders by an ESTIMATED GPU time. Nothing here is measured on the console.

Per DKSH (static, exact): instructions (bundle words without the scheduling word, trailing NOP / self-branch dropped),
GPRs, Maxwell occupancy (warps per SM from GPRs), and instruction classes by opcode (texture, interpolation, MUFU,
FP32, FP16, integer, conversion, move, control, constant/attribute loads, other).

Draw sources (the log of a rig or console run):
  '[yexp] shc ...'      YEXP_SHADER_CENSUS lines: hashes, target, count, instances, samples passed (px)
  '[trace]   draw #...' WWHD_DK_TRACE_FRAMES / capture lines: hashes, target, count, instances (no pixel count)
With no px (trace lines, or px=-1), a draw's pixels are unknown: the rank then uses --px-guess (fraction of the target).

Cost model (Tegra X1 GM20B, 2 SMM; every rate below is an ASSUMPTION, not a measurement):
  per SMM and clock: 4 warp instructions issued (no dual issue: uam patch 7), 128 FP32/int lanes, 32 MUFU/IPA/convert
  lanes, 8 bilinear texels (a texture instruction = 1 texel quad per pixel; trilinear/aniso cost more: not modelled),
  16 ROP pixels per clock for the GPU. Per pixel: max(instructions / 128, (mufu + ipa + conv) / 32, tex / 8) / 2 SMM
  clocks, at least 1/16 clock (ROP). Per vertex the same without ROP; vertex invocations = index count x instances
  (upper bound: no post-transform cache).
  ms = clocks / (MHz x 1000), default 460.8 MHz.

Usage:
  shader_cost.py stats PACK [--hash H ...]                 per-DKSH static table (TSV)
  shader_cost.py rank PACK LOG [--frame F] [--top 20] [--mhz 460.8] [--px-guess 0.25] [--tsv OUT]
  shader_cost.py diff PACK_A PACK_B [--hash H ...]         static deltas of the same hashes (lever arms)
  shader_cost.py arm BASE ARM OUT --hash H [...]           OUT = BASE with the listed hashes' DKSH taken from ARM
                                                           (a WDK1 pack, or a directory of <hash>.dksh files; header,
                                                           uamId, bindings, order, trailer of BASE kept)
  shader_cost.py samecode A.dksh B.dksh                    exit 0 when both have the same instruction words
                                                           (scheduling words ignored), 1 when not, 2 not a DKSH
"""
import argparse
import os
import re
import struct
import sys

WDK1_HEADER = 16
WDK1_RECORD_HEADER = 1 + 8 + 64 + 64 + 1 + 1 + 1 + 1 + 4  # 145
DKSH_MAGIC = 0x48534B44
SPH_SIZE = 0x50  # Maxwell shader program header
STAGE_VERTEX, STAGE_FRAGMENT = 0, 4
STAGE_GEOMETRY = 3  # (best1230 review) WDK1 GS records (YEXP_GS): read past, never returned (VS / PS tools)
# the end of a program: NOP and the self-branch uam emits after EXIT (as nxpak/uampatch/arms.py)
TAIL_WORDS = {0x50b0000000070f00, 0xe2400fffff87000f, 0xe2400fffff07000f, 0}

# (value, mask, class) on the instruction's high 32 bits; the first match wins (most specific first).
# From mesa nv50_ir_emit_gm107.cpp emitInsn() values (uam's emitter) plus the FP16 opcodes uam does not emit.
OPS = [
    (0xE3300000, 0xFFF00000, "kil"),
    (0xC0000000, 0xE0000000, "tex"),       # 0xC0..0xDF: TEX TLD TLD4 TEXS TLDS TLD4S TXD TXQ TMML
    (0xE0000000, 0xFF000000, "ipa"),
    (0xE2000000, 0xFE000000, "ctrl"),      # BRA SSY PBK SYNC EXIT RET ...
    (0xF0F80000, 0xFFF80000, "ctrl"),      # SYNC
    (0xF0F00000, 0xFFF80000, "ctrl"),      # DEPBAR
    (0xF0A80000, 0xFFF80000, "ctrl"),      # BAR
    (0x50B00000, 0xFFF80000, "ctrl"),      # NOP
    (0x50800000, 0xFFF80000, "mufu"),
    (0xEF900000, 0xFFF80000, "ldc"),
    (0xEFD80000, 0xFFF80000, "attr"),      # ALD
    (0xEFF00000, 0xFFF80000, "attr"),      # AST
    (0xF0C80000, 0xFFF80000, "move"),      # S2R
    (0x50C80000, 0xFFF80000, "move"),      # CS2R
    (0x5D000000, 0xFFF80000, "fp16"),      # HFMA2
    (0x5D080000, 0xFFF80000, "fp16"),      # HMUL2
    (0x5D100000, 0xFFF80000, "fp16"),      # HADD2
    (0x5C980000, 0xFFF80000, "move"), (0x4C980000, 0xFFF80000, "move"), (0x38980000, 0xFFF80000, "move"),
    (0x01000000, 0xFFF00000, "move"),      # MOV32I
    (0x5CA00000, 0xFFF80000, "move"), (0x4CA00000, 0xFFF80000, "move"), (0x38A00000, 0xFFF80000, "move"),  # SEL
    (0x5CA80000, 0xFFF80000, "conv"), (0x4CA80000, 0xFFF80000, "conv"), (0x38A80000, 0xFFF80000, "conv"),  # F2F
    (0x5CB00000, 0xFFF80000, "conv"), (0x4CB00000, 0xFFF80000, "conv"), (0x38B00000, 0xFFF80000, "conv"),  # F2I
    (0x5CB80000, 0xFFF80000, "conv"), (0x4CB80000, 0xFFF80000, "conv"), (0x38B80000, 0xFFF80000, "conv"),  # I2F
    (0x5CE00000, 0xFFF80000, "conv"), (0x4CE00000, 0xFFF80000, "conv"), (0x38E00000, 0xFFF80000, "conv"),  # I2I
    (0x59800000, 0xFF800000, "fp32"), (0x49800000, 0xFF800000, "fp32"), (0x51800000, 0xFF800000, "fp32"),
    (0x32800000, 0xFF800000, "fp32"),      # FFMA
    (0x0C000000, 0xFC000000, "fp32"),      # FFMA32I
    (0x5C680000, 0xFFF80000, "fp32"), (0x4C680000, 0xFFF80000, "fp32"), (0x38680000, 0xFFF80000, "fp32"),  # FMUL
    (0x1E000000, 0xFF000000, "fp32"),      # FMUL32I
    (0x5C580000, 0xFFF80000, "fp32"), (0x4C580000, 0xFFF80000, "fp32"), (0x38580000, 0xFFF80000, "fp32"),  # FADD
    (0x08000000, 0xFC000000, "fp32"),      # FADD32I
    (0x5C600000, 0xFFF80000, "fp32"), (0x4C600000, 0xFFF80000, "fp32"), (0x38600000, 0xFFF80000, "fp32"),  # FMNMX
    (0x5C900000, 0xFFF80000, "fp32"), (0x4C900000, 0xFFF80000, "fp32"), (0x38900000, 0xFFF80000, "fp32"),  # RRO
    (0x5BB00000, 0xFFF00000, "fp32"), (0x4BB00000, 0xFFF00000, "fp32"), (0x36B00000, 0xFFF00000, "fp32"),  # FSETP
    (0x5BA00000, 0xFFF00000, "fp32"), (0x4BA00000, 0xFFF00000, "fp32"), (0x36A00000, 0xFFF00000, "fp32"),
    (0x53A00000, 0xFFF00000, "fp32"),      # FCMP
    (0x58000000, 0xFF000000, "fp32"), (0x48000000, 0xFF000000, "fp32"), (0x30000000, 0xFE000000, "fp32"),  # FSET
    (0x50F80000, 0xFFF80000, "fp32"),      # FSWZADD
    (0x80000000, 0xC0000000, "mem"),       # LD / ST (generic)
    (0xEC000000, 0xFC000000, "mem"),       # LDL STL LDS STS LDG STG ATOM RED ...
    (0x1C000000, 0xFC000000, "int"),       # IADD32I
    (0x1F000000, 0xFF000000, "int"),       # IMUL32I
    (0x04000000, 0xFC000000, "int"),       # LOP32I
    (0x30000000, 0xF0000000, "int"),       # the remaining 0x3x / 0x4x / 0x5x ALU: integer, predicate, bit ops
    (0x40000000, 0xF0000000, "int"),
    (0x50000000, 0xF0000000, "int"),
]
CLASSES = ["tex", "ipa", "mufu", "fp32", "fp16", "int", "conv", "move", "ctrl", "kil", "ldc", "attr", "mem", "other"]


def op_class(word):
    hi = word >> 32
    for v, m, c in OPS:
        if hi & m == v:
            return c
    return "other"


def occupancy(gprs):
    """Warps per SMM (Maxwell: 64 K registers, per-thread count rounded up to 8, at most 64 warps)."""
    g = max(1, gprs)
    per_thread = (g + 7) // 8 * 8
    return min(64, 65536 // (per_thread * 32))


def program(b):
    """(program type, GPRs, scratch, [(byte address from the code start, instruction word)]) of a single-program
    DKSH, None when it is not one. Scheduling words, all-zero padding words and the tail are dropped."""
    if len(b) < 24:
        return None
    magic, hsz, ctl, code, progs, n = struct.unpack_from("<6I", b, 0)
    if magic != DKSH_MAGIC or n < 1 or progs + 24 > len(b):
        return None
    typ, entry, gprs, cb_off, cb_sz, scratch = struct.unpack_from("<6I", b, progs)
    # the program: its shader program header (0x50 bytes, not for compute) at the entry point, then the code
    start = ctl + entry + (SPH_SIZE if typ != 5 else 0)
    end = ctl + (cb_off if cb_sz else code)
    if end > len(b) or start > end:
        return None
    words = struct.unpack_from("<%dQ" % ((end - start) // 8), b, start)
    # word 0 of every 32-byte bundle = scheduling; all-zero words are alignment padding, not instructions.
    # Branch targets are byte addresses.
    out = [(8 * i, w) for i, w in enumerate(words) if i % 4 and w]
    while out and out[-1][1] in TAIL_WORDS:
        out.pop()
    return typ, gprs, scratch, out


def code_words(b):
    """the instruction words, None when not a DKSH: two DKSH with equal code_words differ only in scheduling
    (e.g. the same uam codegen with other stall counts)."""
    p = program(b)
    return None if p is None else [w for _, w in p[3]]


def dksh_stats(b):
    """Static figures of one single-program DKSH; None when it is not one."""
    p = program(b)
    if p is None:
        return None
    typ, gprs, scratch, code = p
    cls = dict.fromkeys(CLASSES, 0)
    for _, w in code:
        cls[op_class(w)] += 1
    lo = min_path(code)
    return {"type": typ, "gprs": gprs, "insns": len(code), "scratch": scratch, "warps": occupancy(gprs), "cls": cls,
            "min_insns": lo[0] if lo else len(code), "min_cls": lo[1] if lo else dict(cls), "min_ok": lo is not None}


# ---- the shortest way through a program (a lower bound of the instructions a pixel / vertex runs)
# Maxwell control flow (mesa gm107 emitter): guard predicate bits 16-18 (7 = PT), bit 19 negates it; BRA / SSY / PBK /
# PCNT targets = the next instruction's address + signed 24-bit offset at bits 20-43 (a bundle's address = its first
# instruction); BRA's condition code bits 0-4 (15 = always). SSY / PBK / PCNT push a target, SYNC / BRK / CONT jump to the latest one of their kind, EXIT ends.
OP_BRA, OP_SSY, OP_PBK, OP_PCNT = 0xE2400000, 0xE2900000, 0xE2A00000, 0xE2B00000
OP_EXIT, OP_BRK, OP_CONT, OP_RET, OP_SYNC = 0xE3000000, 0xE3400000, 0xE3500000, 0xE3200000, 0xF0F80000
OP_KIL = 0xE3300000


def _guard(w):
    p, neg = (w >> 16) & 7, (w >> 19) & 1
    if p == 7:
        return "never" if neg else "always"
    return "maybe"


def _target(addr, w):
    off = (w >> 20) & 0xFFFFFF
    if off & 0x800000:
        off -= 0x1000000
    t = addr + 8 + off
    return t + 8 if t % 32 == 0 else t  # a bundle's address: its scheduling word, then its first instruction


def min_path(code, max_states=200000):
    """(instructions, class counts) on the way with the fewest instructions from the first instruction to an EXIT
    or KIL, or None when the control flow is not understood (then the caller uses the static count and marks it).
    It bounds the instruction count from below; the cost model's max(issue, sfu, tex) of that way is an estimate,
    not a strict bound (a longer way with fewer texture ops could cost less)."""
    import heapq
    if not code:
        return 0, dict.fromkeys(CLASSES, 0)
    at = {a: i for i, (a, _) in enumerate(code)}
    n = len(code)
    best = {(0, ()): 0}  # (the start: a back-edge to it must not give it a parent)
    heap = [(0, 0, ())]  # (instructions so far, index, stack of (kind, target index))
    parent = {}
    seen = 0
    while heap:
        cost, i, stack = heapq.heappop(heap)
        key = (i, stack)
        if best.get(key, 1 << 60) < cost:
            continue
        seen += 1
        if seen > max_states:
            return None
        if i == -1:  # an EXIT was reached: the cheapest one comes out of the heap first
            return _reconstruct(parent, parent[key], code, cost)
        if i >= n:
            return None  # ran off the end without EXIT
        a, w = code[i]
        hi = w >> 32
        op12 = hi & 0xFFF00000
        # SSY / PBK / PCNT have no guard predicate (their bits 16-19 are 0): they always push
        g = "always" if op12 in (OP_SSY, OP_PBK, OP_PCNT) else _guard(w)
        c = cost + 1
        nxt = []  # (index, stack)
        if g == "never":
            nxt.append((i + 1, stack))
        elif op12 in (OP_EXIT, OP_KIL):
            # EXIT ends the invocation, and so does KIL (the pixel is discarded); a guard or a condition code
            # other than T makes it a maybe
            nxt.append((-1, stack))
            if g == "maybe" or (w & 0x1F) != 0xF:
                nxt.append((i + 1, stack))
        elif op12 in (OP_BRA, OP_SSY, OP_PBK, OP_PCNT):
            t = at.get(_target(a, w))
            if t is None:
                return None
            if op12 == OP_BRA:
                if g == "always" and (w & 0x1F) == 0xF:
                    nxt.append((t, stack))
                else:
                    nxt += [(t, stack), (i + 1, stack)]
            else:
                kind = {OP_SSY: "s", OP_PBK: "b", OP_PCNT: "c"}[op12]
                if len(stack) >= 16:
                    return None
                nxt.append((i + 1, stack + ((kind, t),)))
        elif op12 in (OP_BRK, OP_CONT) or (hi & 0xFFF80000) == OP_SYNC:
            kind = "b" if op12 == OP_BRK else "c" if op12 == OP_CONT else "s"
            j = len(stack) - 1
            while j >= 0 and stack[j][0] != kind:
                j -= 1
            if j < 0:
                return None
            # SYNC / BRK pop their entry; CONT keeps it (the loop's continue point stays)
            nxt.append((stack[j][1], stack[:j] if kind != "c" else stack[:j + 1]))
            if g == "maybe" or (w & 0x1F) != 0xF:
                nxt.append((i + 1, stack))
        elif op12 == OP_RET:
            return None
        else:
            nxt.append((i + 1, stack))
        for ni, ns in nxt:
            k2 = (ni, ns)
            if c < best.get(k2, 1 << 60):
                best[k2] = c
                parent[k2] = key
                heapq.heappush(heap, (c, ni, ns))
    return None


def _reconstruct(parent, key, code, total):
    cls = dict.fromkeys(CLASSES, 0)
    k = key
    while True:
        cls[op_class(code[k[0]][1])] += 1
        if k not in parent:
            break
        k = parent[k]
    return total, cls


def read_wdk1(data):
    """(uamId, [(offset, stage, glslHash, dksh bytes)], end offset of the records)."""
    if len(data) < WDK1_HEADER or data[:4] != b"WDK1":
        raise ValueError("not a WDK1 file")
    uam = struct.unpack_from("<Q", data, 8)[0]
    i, out = WDK1_HEADER, []
    while i + WDK1_RECORD_HEADER <= len(data):
        stage = data[i]
        n = struct.unpack_from("<I", data, i + WDK1_RECORD_HEADER - 4)[0]
        if stage not in (STAGE_VERTEX, STAGE_FRAGMENT, STAGE_GEOMETRY) or i + WDK1_RECORD_HEADER + n > len(data):
            break  # a trailer (package stamp) or a cut record ends the records
        if stage == STAGE_GEOMETRY:
            i += WDK1_RECORD_HEADER + n
            continue
        h = struct.unpack_from("<Q", data, i + 1)[0]
        out.append((i, stage, h, bytes(data[i + WDK1_RECORD_HEADER:i + WDK1_RECORD_HEADER + n])))
        i += WDK1_RECORD_HEADER + n
    return uam, out, i


def pack_index(data, only=None):
    """{hash: (stage, stats or None)}; a hash's first record wins (as the runtime). only: the hashes to analyse
    (the shortest-way search takes a few ms per shader), None = all."""
    _, recs, _ = read_wdk1(data)
    idx = {}
    for _, stage, h, d in recs:
        if h not in idx and (only is None or h in only):
            idx[h] = (stage, dksh_stats(d) if d else None)
    return idx


SHC_FRAME = re.compile(r"\[yexp\] shc-frame f=(\d+) draws=\d+ overflow=(\d+) unwritten=(\d+)")
SHC = re.compile(r"\[yexp\] shc f=(\d+) d=(\d+) vs=([0-9a-f]{16}) ps=([0-9a-f]{16}) tgt=(\d+)x(\d+) prim=(\d+) "
                 r"n=(\d+) inst=(\d+) z=([01]) px=(-?\d+)(?: gt=(-?\d+))?")
TRACE = re.compile(r"\[trace\]   draw #(\d+) c0=(\S+) d=(\S+) vs [0-9A-F]{8}/([0-9A-F]{16}) ps [0-9A-F]{8}/([0-9A-F]{16}) "
                   r"prim (\d+) count (\d+) inst (\d+)")
TRACE_FRAME = re.compile(r"\[trace\] frame (\d+) ")
SIZE = re.compile(r":(\d+)x(\d+)/")


def incomplete_frames(lines):
    """{frame: (overflow, unwritten)} of the census frames that miss draws or reports"""
    out = {}
    for l in lines:
        m = SHC_FRAME.search(l)
        if m and (int(m.group(2)) or int(m.group(3))):
            out[int(m.group(1))] = (int(m.group(2)), int(m.group(3)))
    return out


def read_draws(lines):
    """{frame: [draw dict]} from census lines, else from trace lines (px None)."""
    frames = {}
    for l in lines:
        m = SHC.search(l)
        if m:
            g = m.groups()
            px = int(g[10])
            gt = int(g[11]) if g[11] is not None else -1
            frames.setdefault(int(g[0]), []).append({
                "vs": int(g[2], 16), "ps": int(g[3], 16), "w": int(g[4]), "h": int(g[5]), "prim": int(g[6]),
                "n": int(g[7]), "inst": int(g[8]), "z": g[9] == "1", "px": px if px >= 0 else None,
                "gt": gt if gt >= 0 else None})
    if frames:
        return frames
    frame = None
    for l in lines:
        m = TRACE_FRAME.search(l)
        if m:
            frame = int(m.group(1))
        m = TRACE.search(l)
        if m and frame is not None:
            g = m.groups()
            tgt = g[1] if g[1] != "-" else g[2]
            s = SIZE.search(tgt)
            w, h = (int(s.group(1)), int(s.group(2))) if s else (0, 0)
            frames.setdefault(frame, []).append({
                "vs": int(g[3], 16), "ps": int(g[4], 16), "w": w, "h": h, "prim": int(g[5]), "n": int(g[6]),
                "inst": int(g[7]), "z": None, "px": None, "gt": None})
    return frames


def clocks_per_invocation(st, pixel, lower=False):
    """GPU clocks per pixel / vertex (model in the module doc); lower: on the shortest way through the program."""
    n, c = (st["min_insns"], st["min_cls"]) if lower else (st["insns"], st["cls"])
    issue = n / 128.0
    sfu = (c["mufu"] + c["ipa"] + c["conv"]) / 32.0
    tex = c["tex"] / 8.0
    sm = max(issue, sfu, tex) / 2.0
    return max(sm, 1.0 / 16.0) if pixel else sm


def limiter(st, lower=False):
    n, c = (st["min_insns"], st["min_cls"]) if lower else (st["insns"], st["cls"])
    v = {"issue": n / 128.0, "sfu": (c["mufu"] + c["ipa"] + c["conv"]) / 32.0, "tex": c["tex"] / 8.0}
    k = max(v, key=v.get)
    return k if max(v.values()) / 2.0 >= 1.0 / 16.0 else "rop"


def rank(idx, draws, mhz=460.8, px_guess=0.25):
    """Per shader: draws, invocations, est. ms (ms = static: every instruction once, neither bound with loops;
    ms_lo = the way with the fewest instructions, or static when the flow was not understood: '?'); sorted by
    the mean of the two. Shaders not in the pack are listed with 0 ms."""
    k = 1.0 / (mhz * 1000.0)
    rows = {}
    for d in draws:
        px = d["px"] if d["px"] is not None else d["w"] * d["h"] * px_guess
        verts = d["n"] * max(1, d["inst"])
        for h, inv, pixel in ((d["ps"], px, True), (d["vs"], verts, False)):
            r = rows.setdefault(h, {"hash": h, "stage": "ps" if pixel else "vs", "draws": 0, "inv": 0.0, "ms": 0.0,
                                    "ms_lo": 0.0, "gt_ms": 0.0, "known": h in idx and idx[h][1] is not None, "guessed": 0})
            r["draws"] += 1
            r["inv"] += inv
            r["guessed"] += int(pixel and d["px"] is None)
            if pixel and d.get("gt") is not None:  # MEASURED (console only): the draw's GPU time, by its pixel shader
                r["gt_ms"] += d["gt"] * GPU_TICK_NS / 1e6
            if r["known"]:
                r["ms"] += inv * clocks_per_invocation(idx[h][1], pixel) * k
                r["ms_lo"] += inv * clocks_per_invocation(idx[h][1], pixel, True) * k
    out = sorted(rows.values(), key=lambda r: (-(r["ms"] + r["ms_lo"]), r["hash"]))
    total = sum(r["ms"] for r in out)
    total_lo = sum(r["ms_lo"] for r in out)
    for r in out:
        r["share"] = (r["ms"] + r["ms_lo"]) / (total + total_lo) if total + total_lo else 0.0
    return out, total, total_lo


HEAD = ("hash\tstage\tdraws\tinvocations\test_ms_short\test_ms_static\tshare\tpx\tgt_ms\tinsns_min\tinsns\tgprs\twarps\t"
        "limiter_lo/hi\ttex_min/tex\tclasses")
# the Switch GPU timer: 19.2 MHz read as 31.25 MHz (deko3d dkTimestampToNs: x625/384)
GPU_TICK_NS = 625.0 / 384.0


def fmt_row(r, idx):
    st = idx.get(r["hash"], (None, None))[1]
    base = "%016x\t%s\t%d\t%.0f\t%.3f\t%.3f\t%.1f%%\t%s\t%s" % (
        r["hash"], r["stage"], r["draws"], r["inv"], r["ms_lo"], r["ms"], 100 * r["share"],
        "guess" if r["guessed"] else "px", "%.3f" % r["gt_ms"] if r["stage"] == "ps" else "-")
    if not st:
        return base + "\t-\t-\t-\t-\t-\t-\t(not in pack)"
    c = st["cls"]
    lim = "%s/%s" % (limiter(st, True), limiter(st)) if r["stage"] == "ps" else "-"
    return base + "\t%s\t%d\t%d\t%d\t%s\t%d/%d\t%s" % (
        str(st["min_insns"]) if st["min_ok"] else "?", st["insns"], st["gprs"], st["warps"], lim, st["min_cls"]["tex"], c["tex"],
        " ".join("%s=%d" % (n, c[n]) for n in CLASSES if c[n]))


def main(argv):
    ap = argparse.ArgumentParser(prog="shader_cost.py")
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("stats"); s.add_argument("pack"); s.add_argument("--hash", nargs="*", default=[])
    r = sub.add_parser("rank"); r.add_argument("pack"); r.add_argument("log"); r.add_argument("--frame", type=int)
    r.add_argument("--top", type=int, default=20); r.add_argument("--mhz", type=float, default=460.8)
    r.add_argument("--px-guess", type=float, default=0.25); r.add_argument("--tsv")
    d = sub.add_parser("diff"); d.add_argument("a"); d.add_argument("b"); d.add_argument("--hash", nargs="*", default=[])
    a = sub.add_parser("arm"); a.add_argument("base"); a.add_argument("arm"); a.add_argument("out")
    a.add_argument("--hash", nargs="+", required=True)
    c = sub.add_parser("samecode"); c.add_argument("a"); c.add_argument("b")
    o = ap.parse_args(argv)
    if o.cmd == "stats":
        idx = pack_index(open(o.pack, "rb").read())
        want = {int(h, 16) for h in o.hash}
        print("hash\tstage\tinsns\tgprs\twarps\t" + "\t".join(CLASSES))
        for h in sorted(idx):
            st = idx[h][1]
            if (want and h not in want) or not st:
                continue
            print("%016x\t%s\t%d\t%d\t%d\t%s" % (h, "ps" if idx[h][0] == STAGE_FRAGMENT else "vs", st["insns"], st["gprs"],
                                                 st["warps"], "\t".join(str(st["cls"][c]) for c in CLASSES)))
        return 0
    if o.cmd == "rank":
        lines = open(o.log, errors="replace").read().splitlines()
        frames = read_draws(lines)
        bad = incomplete_frames(lines)
        if not frames:
            print("no '[yexp] shc' or '[trace]   draw #' lines in %s" % o.log, file=sys.stderr)
            return 2
        f = o.frame if o.frame is not None else max((k for k in frames if k not in bad), key=lambda k: len(frames[k]),
                                                     default=max(frames, key=lambda k: len(frames[k])))
        if f not in frames:
            print("frame %d not in the log (have %s)" % (f, sorted(frames)), file=sys.stderr)
            return 2
        idx = pack_index(open(o.pack, "rb").read(), {h for d in frames[f] for h in (d["vs"], d["ps"])})
        rows, total, total_lo = rank(idx, frames[f], o.mhz, o.px_guess)
        px = sum(1 for x in frames[f] if x["px"] is not None)
        gt = sum(x["gt"] for x in frames[f] if x.get("gt") is not None) * GPU_TICK_NS / 1e6
        print("# frame %d: %d draws (%d with px), est. %.2f..%.2f ms at %.1f MHz (ESTIMATE, model in shader_cost.py); "
              "gt %.2f ms summed over draws (MEASURED on a console only; an emulator's ticks mean nothing)" %
              (f, len(frames[f]), px, total_lo, total, o.mhz, gt))
        if f in bad:
            print("# WARNING frame %d is incomplete: %d draws over the census cap, %d draws without reports" % (f, *bad[f]))
        unk = sum(1 for h in idx if idx[h][1] and not idx[h][1]["min_ok"])
        if unk:
            print("# %d shaders' control flow not understood: their short estimate is the static one ('?')" % unk)
        print(HEAD)
        for x in rows[:o.top]:
            print(fmt_row(x, idx))
        if o.tsv:
            with open(o.tsv, "w") as t:
                t.write(HEAD + "\n")
                for x in rows:
                    t.write(fmt_row(x, idx) + "\n")
        return 0
    if o.cmd == "diff":
        A, B = pack_index(open(o.a, "rb").read()), pack_index(open(o.b, "rb").read())
        want = [int(h, 16) for h in o.hash] or sorted(set(A) & set(B))
        print("hash\tinsns_a\tinsns_b\tgprs_a\tgprs_b\twarps_a\twarps_b\tdelta_insns")
        for h in want:
            sa, sb = A.get(h, (0, None))[1], B.get(h, (0, None))[1]
            if not sa or not sb:
                print("%016x\t(missing in %s)" % (h, "a" if not sa else "b"))
                continue
            print("%016x\t%d\t%d\t%d\t%d\t%d\t%d\t%+d" % (h, sa["insns"], sb["insns"], sa["gprs"], sb["gprs"], sa["warps"],
                                                       sb["warps"], sb["insns"] - sa["insns"]))
        return 0
    if o.cmd == "samecode":
        a, b = code_words(open(o.a, "rb").read()), code_words(open(o.b, "rb").read())
        if a is None or b is None:
            print("not a DKSH: %s" % (o.a if a is None else o.b), file=sys.stderr)
            return 2
        same = a == b
        print("%s: %d vs %d instructions" % ("same code" if same else "DIFFERENT code", len(a), len(b)))
        return 0 if same else 1
    if o.cmd == "arm":
        base = open(o.base, "rb").read()
        uam, recs, end = read_wdk1(base)
        want = {int(h, 16) for h in o.hash}
        take = {}
        if os.path.isdir(o.arm):  # <hash>.dksh files: the stage is the base record's
            stages = {h: stage for _, stage, h, _ in recs}
            for h in want:
                f = os.path.join(o.arm, "%016x.dksh" % h)
                if h in stages and os.path.exists(f):
                    take[h] = (stages[h], open(f, "rb").read())
        else:
            _, arecs, _ = read_wdk1(open(o.arm, "rb").read())
            for _, stage, h, dk in arecs:
                if h in want and h not in take and dk:
                    take[h] = (stage, dk)
        # every arm DKSH must be one program of the record's stage (an empty / cut / other-stage file would be
        # loaded by the runtime as that shader, or as "failed")
        want_type = {STAGE_VERTEX: 0, STAGE_FRAGMENT: 1}
        for h, (stage, dk) in sorted(take.items()):
            p = program(dk)
            if p is None or p[0] != want_type.get(stage):
                print("%016x: the arm's DKSH is not a %s program" % (h, "vertex" if stage == STAGE_VERTEX else "fragment"),
                      file=sys.stderr)
                return 2
        missing = sorted(want - set(take))
        if missing:
            print("not in the arm pack (or failed there): %s" % " ".join("%016x" % h for h in missing), file=sys.stderr)
            return 2
        out = bytearray(base[:WDK1_HEADER])
        swapped = set()
        for off, stage, h, dk in recs:
            head = bytearray(base[off:off + WDK1_RECORD_HEADER])
            if h in take and h not in swapped and take[h][0] == stage:
                dk = take[h][1]
                struct.pack_into("<I", head, WDK1_RECORD_HEADER - 4, len(dk))
                swapped.add(h)
            out += head + dk
        out += base[end:]
        if swapped != want:
            print("not in the base pack: %s" % " ".join("%016x" % h for h in sorted(want - swapped)), file=sys.stderr)
            return 2
        open(o.out, "wb").write(out)
        print("%s: %d of %d records from %s, uamId %016x and trailer kept" % (o.out, len(swapped), len(recs), o.arm, uam))
        return 0
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
