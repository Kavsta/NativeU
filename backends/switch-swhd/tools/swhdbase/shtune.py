# SPDX-License-Identifier: MPL-2.0
"""(swhd-base yexpshtune) Tuned-shader candidates for any title's DKSH pack. Title-generic: no title's keys or data in here.

Pipeline (per title; the title's data stays in its local folder, e.g. work/wiiu/<title>/shtune/, never in a repo):
  1. rank      the MEASURED per-pixel-shader GPU ms from a console run with YEXP_SHADER_CENSUS (gt= ticks), summed over
               the chosen census frames and divided by their count; share = of the summed per-draw ticks. Per-draw
               ticks are taken between two serialising reports, so their sum is above the frame's busy time: use
               the share, not the sum, to size a gain.
  2. (host)    dksh_cache convert <title's sources.wgs1> <in> <hash>...   -> glsl_to_deko GLSL of the chosen shaders
  3. tune      <in> -> <out>: glslangValidator (Vulkan) -> spirv-opt <passes> -> spirv-cross GLSL 460, per file.
               The default passes are control-flow / dead-code / local-variable passes only: no constant folding,
               no instruction simplification, no redundancy elimination (those changed uam's FFMA / FMUL / FADD mix
               on the first title, i.e. rounding).
  4. (host)    dksh_cache compile-dir <out> <cand.wdk1>                   -> DKSH with the pack's own uam
  5. gate      <base pack or wdk1> <cand.wdk1> (same uamId): per shader KEEP only when the code differs, has fewer
               instructions, at least the base's warps, no more scratch, the same program header, the SAME multiset of
               value-producing instructions (FFMA FMUL FADD FMNMX RRO MUFU FSWZADD FSETP FSET FCMP F2F F2I I2F KIL TEX)
               compared with only their register / predicate fields cleared (opcode, modifiers, sub-op, immediates,
               constant-buffer operands kept), and the same SET of interpolations. A longer shortest way is flagged.
               That is a NECESSARY condition for bit-exact output, not a proof: a kept shader is a candidate until an
               output bench on captured inputs passes it (the gate never says "exact").
  6. shader_cost.py arm <base pack> <dir of kept DKSH> <out pack> --hash <kept>...  (header, uamId, bindings, trailer kept)

    shtune.py rank <pack> <log> [--frames a,b,..] [--top N] [--tsv f]
    shtune.py tune <in dir> <empty out dir> [--passes="<spirv-opt args>"] [--tools glslang,spirv-opt,spirv-cross]
    shtune.py gate <base> <cand.wdk1> [--tsv f] [--dksh-dir d]   (exit 0; kept hashes on the last line "keep: ...")
"""
import argparse
import os
import shlex
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_cost as sc  # noqa: E402

DEFAULT_PASSES = ("--eliminate-dead-branches --merge-return --eliminate-local-single-block --eliminate-local-single-store "
                  "--eliminate-local-multi-store --eliminate-dead-code-aggressive --merge-blocks")

RD, RA, PG = 0xFF, 0xFF << 8, 0xF << 16   # destination, source A, guard predicate
RB, RC, PA = 0xFF << 20, 0xFF << 39, 0x7 << 39  # register source B (register forms), source C, predicate source
# (name, value, mask on the high 32 bits, register / predicate fields cleared before comparing). Everything else in the
# word stays: opcode, modifiers (FTZ/FMZ, SAT, NEG/ABS, rounding), MUFU sub-op, compare op, immediates, constant-buffer
# slot and offset, texture index / write mask. Encodings from nv50_ir_emit_gm107.cpp (as shader_cost.OPS).
VALUE_OPS = [
    ("FFMA", 0x59800000, 0xFF800000, RD | RA | PG | RB | RC), ("FFMA", 0x49800000, 0xFF800000, RD | RA | PG | RC),
    ("FFMA", 0x51800000, 0xFF800000, RD | RA | PG | RC),  # register B in 39-46, constant-buffer C in 20-38
    ("FFMA", 0x32800000, 0xFF800000, RD | RA | PG | RC),
    ("FFMA", 0x0C000000, 0xFC000000, RD | RA | PG),
    ("FMUL", 0x5C680000, 0xFFF80000, RD | RA | PG | RB), ("FMUL", 0x4C680000, 0xFFF80000, RD | RA | PG),
    ("FMUL", 0x38680000, 0xFFF80000, RD | RA | PG), ("FMUL", 0x1E000000, 0xFF000000, RD | RA | PG),
    ("FADD", 0x5C580000, 0xFFF80000, RD | RA | PG | RB), ("FADD", 0x4C580000, 0xFFF80000, RD | RA | PG),
    ("FADD", 0x38580000, 0xFFF80000, RD | RA | PG), ("FADD", 0x08000000, 0xFC000000, RD | RA | PG),
    ("FMNMX", 0x5C600000, 0xFFF80000, RD | RA | PG | RB | PA), ("FMNMX", 0x4C600000, 0xFFF80000, RD | RA | PG | PA),
    ("FMNMX", 0x38600000, 0xFFF80000, RD | RA | PG | PA),
    ("RRO", 0x5C900000, 0xFFF80000, RD | PG | RB), ("RRO", 0x4C900000, 0xFFF80000, RD | PG),
    ("RRO", 0x38900000, 0xFFF80000, RD | PG),
    ("MUFU", 0x50800000, 0xFFF80000, RD | RA | PG),
    ("FSWZADD", 0x50F80000, 0xFFF80000, RD | RA | PG | RB),
    ("FSETP", 0x5BB00000, 0xFFF00000, 0x3F | RA | PG | RB | PA), ("FSETP", 0x4BB00000, 0xFFF00000, 0x3F | RA | PG | PA),
    ("FSETP", 0x36B00000, 0xFFF00000, 0x3F | RA | PG | PA),
    ("FSET", 0x58000000, 0xFF000000, RD | RA | PG | RB | PA), ("FSET", 0x48000000, 0xFF000000, RD | RA | PG | PA),
    ("FSET", 0x30000000, 0xFE000000, RD | RA | PG | PA),
    ("FCMP", 0x5BA00000, 0xFFF00000, RD | RA | PG | RB | RC), ("FCMP", 0x4BA00000, 0xFFF00000, RD | RA | PG | RC),
    ("FCMP", 0x36A00000, 0xFFF00000, RD | RA | PG | RC), ("FCMP", 0x53A00000, 0xFFF00000, RD | RA | PG | RC),
    ("F2F", 0x5CA80000, 0xFFF80000, RD | PG | RB), ("F2F", 0x4CA80000, 0xFFF80000, RD | PG),
    ("F2F", 0x38A80000, 0xFFF80000, RD | PG),
    ("F2I", 0x5CB00000, 0xFFF80000, RD | PG | RB), ("F2I", 0x4CB00000, 0xFFF80000, RD | PG),
    ("F2I", 0x38B00000, 0xFFF80000, RD | PG),
    ("I2F", 0x5CB80000, 0xFFF80000, RD | PG | RB), ("I2F", 0x4CB80000, 0xFFF80000, RD | PG),
    ("I2F", 0x38B80000, 0xFFF80000, RD | PG),
    ("KIL", 0xE3300000, 0xFFF00000, PG),
    ("TEX", 0xD8000000, 0xFE000000, RD | RA | PG | RB | 0xFF << 28),  # TEXS: second destination in 28-35
    ("TEX", 0xC0000000, 0xE0000000, RD | RA | PG | RB),
]
# IPA is compared as a SET: removing a repeated interpolation of the same attribute (same mode) is exact, the values
# are equal; a new attribute, mode or sample source is not.
IPA = (0xE0000000, 0xFF000000, RD | RA | PG | RB | RC)


def value_ops(dksh):
    """({(name, masked word): count} of the value-producing float / SFU / texture / kill instructions, {masked IPA
    words}) of a DKSH: two DKSH whose results can be bit-identical must have equal multisets (and IPA sets)."""
    out, ipa = {}, set()
    for w in sc.code_words(dksh) or []:
        hi = w >> 32
        if hi & IPA[1] == IPA[0]:
            ipa.add(w & ~IPA[2])
            continue
        for n, v, m, clear in VALUE_OPS:
            if hi & m == v:
                k = (n, w & ~clear)
                out[k] = out.get(k, 0) + 1
                break
    return out, ipa


def value_counts(ops):
    out = {}
    for (n, _), c in ops.items():
        out[n] = out.get(n, 0) + c
    return out


def sph(b):
    """the shader program header bytes of a single-program DKSH (output masks, attribute use, kill / depth flags)"""
    import struct
    if len(b) < 48:
        return None
    ctl, progs = struct.unpack_from("<I", b, 8)[0], struct.unpack_from("<I", b, 16)[0]
    entry = struct.unpack_from("<I", b, progs + 4)[0]
    return bytes(b[ctl + entry:ctl + entry + sc.SPH_SIZE])


def records(path):
    """{hash: (stage, dksh)} of a WDK1 file or pack; the first record of a hash wins (as the runtime)"""
    _, recs, _ = sc.read_wdk1(open(path, "rb").read())
    out = {}
    for _, st, h, d in recs:
        if h not in out:
            out[h] = (st, d)
    return out


def gate_one(base, cand):
    """(keep, why) for one shader: base / cand DKSH bytes"""
    if not cand:
        return False, "no candidate"
    if not base:
        return False, "not in base"
    a, b = sc.dksh_stats(base), sc.dksh_stats(cand)
    if a is None or b is None:
        return False, "not a DKSH"
    if sc.code_words(base) == sc.code_words(cand):
        return False, "same code"
    if a["type"] != b["type"]:
        return False, "stage differs"
    if b["insns"] >= a["insns"]:
        return False, "not shorter (%d -> %d)" % (a["insns"], b["insns"])
    if b["warps"] < a["warps"]:
        return False, "fewer warps (%d -> %d)" % (a["warps"], b["warps"])
    if b["scratch"] > a["scratch"]:
        return False, "more scratch (%d -> %d)" % (a["scratch"], b["scratch"])
    if sph(base) != sph(cand):
        return False, "program header differs"
    (va, ia), (vb, ib) = value_ops(base), value_ops(cand)
    if va != vb:
        ca, cb = value_counts(va), value_counts(vb)
        diff = " ".join("%s %d->%d" % (k, ca.get(k, 0), cb.get(k, 0)) for k in sorted(set(ca) | set(cb))
                        if ca.get(k, 0) != cb.get(k, 0))
        return False, "value ops differ: " + (diff or "same counts, other modifiers / operands")
    if ia != ib:
        return False, "interpolations differ"
    short = " SHORT WAY LONGER" if a["min_ok"] and b["min_ok"] and b["min_insns"] > a["min_insns"] else ""
    return True, "candidate (static gate only; bench pending): insns %d -> %d (%.1f%%), min %s -> %s%s, gprs %d -> %d" % (
        a["insns"], b["insns"], 100.0 * (b["insns"] - a["insns"]) / a["insns"],
        a["min_insns"] if a["min_ok"] else "?", b["min_insns"] if b["min_ok"] else "?", short, a["gprs"], b["gprs"])


def uam_id(path):
    return sc.read_wdk1(open(path, "rb").read())[0]


def gate(base_path, cand_path):
    if uam_id(base_path) != uam_id(cand_path):
        raise ValueError("uamId differs: base %016x, candidate %016x (arm keeps the base's header)" %
                         (uam_id(base_path), uam_id(cand_path)))
    base, cand = records(base_path), records(cand_path)
    rows = []
    for h in sorted(cand):
        keep, why = gate_one(base.get(h, (None, None))[1], cand[h][1])
        rows.append((h, keep, why))
    return rows, cand


def parse_frames(s):
    return [int(x) for x in s.split(",") if x.strip()] if s else []


def rank_measured(lines, frames=None):
    """[(hash, draws per frame, px per frame, gt ms per frame, share)] of the pixel shaders, by measured gt; frames: the
    census frames to use (default: every complete frame). Raises ValueError for a frame not in the log or no gt."""
    fr = sc.read_draws(lines)
    bad = sc.incomplete_frames(lines)
    use = frames or sorted(f for f in fr if f not in bad)
    if not use:
        raise ValueError("no complete census frame in the log")
    for f in use:
        if f not in fr:
            raise ValueError("frame %d not in the log (have %s)" % (f, sorted(fr)))
        if f in bad:
            raise ValueError("frame %d is incomplete (%d draws over the cap, %d without reports)" % (f, *bad[f]))
    rows = {}
    for f in use:
        for d in fr[f]:
            if d.get("gt") is None:
                raise ValueError("frame %d has draws without gt= (not a console census)" % f)
            r = rows.setdefault(d["ps"], [0, 0.0, 0.0])
            r[0] += 1
            r[1] += d["px"] or 0
            r[2] += d["gt"] * sc.GPU_TICK_NS / 1e6
    n = float(len(use)) or 1.0
    total = sum(r[2] for r in rows.values())
    out = [(h, r[0] / n, r[1] / n, r[2] / n, r[2] / total if total else 0.0) for h, r in rows.items()]
    out.sort(key=lambda x: (-x[3], x[0]))
    return out, use, total / n


def tune_file(src, dst, passes, tools=("glslangValidator", "spirv-opt", "spirv-cross")):
    """one GLSL file through the SPIR-V round trip; (ok, why)"""
    stage = "vert" if src.endswith(".vert") else "frag"
    with tempfile.TemporaryDirectory() as t:
        a, b = os.path.join(t, "a.spv"), os.path.join(t, "b.spv")
        steps = [[tools[0], "-V", "--target-env", "vulkan1.1", "-S", stage, src, "-o", a],
                 [tools[1]] + shlex.split(passes) + [a, "-o", b],
                 [tools[2], b, "--version", "460", "--no-es", "--output", dst]]
        for cmd in steps:
            try:
                p = subprocess.run(cmd, capture_output=True, text=True)
            except OSError as e:
                return False, "%s: %s" % (cmd[0], e.strerror)
            if p.returncode:
                if os.path.exists(dst):
                    os.remove(dst)
                last = (p.stderr or p.stdout).strip().splitlines()
                return False, "%s rc %d: %s" % (os.path.basename(cmd[0]), p.returncode, last[-1] if last else "")
    return True, "ok"


def main(argv):
    ap = argparse.ArgumentParser(prog="shtune.py")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("rank"); r.add_argument("pack"); r.add_argument("log"); r.add_argument("--frames")
    r.add_argument("--top", type=int, default=20); r.add_argument("--tsv")
    t = sub.add_parser("tune"); t.add_argument("indir"); t.add_argument("outdir"); t.add_argument("--passes", default=DEFAULT_PASSES)
    t.add_argument("--tools", default="glslangValidator,spirv-opt,spirv-cross")
    g = sub.add_parser("gate"); g.add_argument("base"); g.add_argument("cand"); g.add_argument("--tsv"); g.add_argument("--dksh-dir")
    o = ap.parse_args(argv)
    if o.cmd == "rank":
        lines = open(o.log, errors="replace").read().splitlines()
        try:
            rows, used, per_frame = rank_measured(lines, parse_frames(o.frames))
        except ValueError as e:
            print(e, file=sys.stderr)
            return 2
        idx = sc.pack_index(open(o.pack, "rb").read(), {h for h, *_ in rows[:o.top]})
        head = "rank\thash\tdraws_f\tpx_f\tgt_ms_f\tshare\tcum\tinsns_min\tinsns\tgprs"
        out, cum = [head], 0.0
        for i, (h, dr, px, ms, share) in enumerate(rows[:o.top]):
            cum += share
            st = idx.get(h, (None, None))[1]
            out.append("%d\t%016x\t%.1f\t%.0f\t%.3f\t%.1f%%\t%.1f%%\t%s\t%s\t%s" % (
                i + 1, h, dr, px, ms, 100 * share, 100 * cum, st["min_insns"] if st else "-", st["insns"] if st else "-",
                st["gprs"] if st else "-"))
        print("# frames %s: per-draw gt summed %.2f ms/frame (MEASURED, serialised per draw: use the share)" %
              (",".join(map(str, used)), per_frame))
        print("\n".join(out))
        if o.tsv:
            with open(o.tsv, "w") as f:
                f.write("\n".join(out) + "\n")
        return 0
    if o.cmd == "tune":
        if os.path.realpath(o.indir) == os.path.realpath(o.outdir):
            print("tune: the output folder is the input folder", file=sys.stderr)
            return 2
        os.makedirs(o.outdir, exist_ok=True)
        if any(f.endswith((".frag", ".vert")) for f in os.listdir(o.outdir)):
            print("tune: %s holds shaders of an earlier run: give an empty folder" % o.outdir, file=sys.stderr)
            return 2
        tools = tuple(o.tools.split(","))
        n = bad = 0
        for f in sorted(os.listdir(o.indir)):
            if not (f.endswith(".frag") or f.endswith(".vert")):
                continue
            ok, why = tune_file(os.path.join(o.indir, f), os.path.join(o.outdir, f), o.passes, tools)
            n += ok
            if not ok:
                bad += 1
                print("%s: %s" % (f, why), file=sys.stderr)
        print("tune: %d written, %d failed -> %s" % (n, bad, o.outdir))
        return 0 if not bad else 2
    try:
        rows, cand = gate(o.base, o.cand)
    except ValueError as e:
        print(e, file=sys.stderr)
        return 2
    keep = [h for h, k, _ in rows if k]
    text = ["%016x\t%s\t%s" % (h, "keep" if k else "drop", why) for h, k, why in rows]
    print("\n".join(text))
    if o.tsv:
        with open(o.tsv, "w") as f:
            f.write("hash\tverdict\twhy\n" + "\n".join(text) + "\n")
    if o.dksh_dir:
        os.makedirs(o.dksh_dir, exist_ok=True)
        for f in os.listdir(o.dksh_dir):
            if f.endswith(".dksh"):
                os.remove(os.path.join(o.dksh_dir, f))
        for h in keep:
            with open(os.path.join(o.dksh_dir, "%016x.dksh" % h), "wb") as f:
                f.write(cand[h][1])
    print("keep: " + " ".join("%016x" % h for h in keep))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
