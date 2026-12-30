# SPDX-License-Identifier: MPL-2.0
"""Tests of shspec.py on synthetic GLSL in the decompiler's shape (no game data).
    python3 -I tools/swhdbase/test_shspec.py"""
import io
import os
import sys
import tempfile
from contextlib import redirect_stdout, redirect_stderr

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shspec as sp  # noqa: E402

N = [0, 0]


def check(cond, what):
    N[0] += 1
    if not cond:
        N[1] += 1
        print("FAIL:", what)


def run(argv):
    o, e = io.StringIO(), io.StringIO()
    with redirect_stdout(o), redirect_stderr(e):
        rc = sp.main(argv)
    return rc, o.getvalue(), e.getvalue()


# a synthetic shader: ufBlock in slot 0 (vec4 + ivec4[3] + float), block A in slot 1 (vec4[8]), block B slot 2 (vec4[100])
GLSL = """#version 460
layout(binding = 0, std140) uniform ufBlock
{
uniform vec4 uf_fragCoordScale;
uniform ivec4 uf_remappedPS[3];
uniform float uf_alphaTestRef;
};
layout(binding = 1, std140) uniform uniformBlockPS1
{
vec4 uf_blockPS1[8];
};
layout(binding = 2, std140) uniform uniformBlockPS3
{
vec4 uf_blockPS3[100];
};
layout(binding = 0) uniform sampler2D textureUnitPS0;
layout(location = 0) in vec4 passParameterSem0;
layout(location = 0) out vec4 passPixelColor0;
void main()
{
ivec4 R0i = ivec4(0);
ivec4 R1i = ivec4(0);
ivec4 R2i = ivec4(0);
bool predResult = true;
R0i = floatBitsToInt(passParameterSem0);
R1i.x = floatBitsToInt(uf_blockPS1[2].y * intBitsToFloat(R0i.x));
R2i.x = int(uf_blockPS3[46].x);
predResult = (0x4 >= R2i.x);
if( predResult == true ) {
R1i.y = floatBitsToInt(uf_blockPS3[47].xy.x + intBitsToFloat(R0i.y));
}
predResult = (uf_blockPS3[79].w != 0.0);
R1i.z = floatBitsToInt(texture(textureUnitPS0, vec2(intBitsToFloat(R0i.x), uf_blockPS1[3].z)).x);
predResult = (intBitsToFloat(R1i.z) > uf_blockPS1[4].x);
R0i.w = (uf_blockPS1[5].w != 0.0) ? -1 : 0;
R0i.z = ((intBitsToFloat(R0i.x) > uf_blockPS1[6].x)?-1:0);
R2i.y = floatBitsToInt(uf_blockPS3[R0i.w].x);
R1i.w = floatBitsToInt(intBitsToFloat(uf_remappedPS[1].z) * uf_fragCoordScale.x);
R2i.z = floatBitsToInt(passParameterSem0.z);
R2i.z = floatBitsToInt(uf_blockPS1[1].x);
predResult = (R2i.z != 0);
R2i.w = (uf_blockPS1[0].y != 0.0) ? floatBitsToInt(passParameterSem0.w) : 0;
R3i.xy = uf_remappedPS[2].xy;
if( ((vec4(intBitsToFloat(R1i.x), 0.0, 0.0, 0.0)).a > uf_alphaTestRef) == false) discard;
passPixelColor0 = vec4(intBitsToFloat(R1i.x), uf_blockPS1[7].xyz);
}
"""


def main():
    mem = sp.members(GLSL)
    check(mem["uf_fragCoordScale"].offset == 0 and mem["uf_remappedPS"].offset == 16 and
          mem["uf_alphaTestRef"].offset == 64, "std140 offsets of the ufBlock (vec4, ivec4[3], float)")
    check(mem["uf_blockPS1"].slot == 1 and mem["uf_blockPS3"].slot == 2, "slots = binding numbers")
    check(mem["uf_blockPS3"].word(46, 0) == 736 and mem["uf_blockPS3"].word(79, 3) == 1276, "word offsets")
    check(mem["uf_remappedPS"].word(1, 2) == 16 + 16 + 8, "ivec4 array element offset")
    m2 = sp.members("layout(binding = 3, std140) uniform B\n{\nfloat a;\nvec2 b;\nfloat c;\nvec4 d[2];\nfloat e[3];\n};")
    check(m2["e"].offset == 64 and m2["e"].word(1, 0) == 80 and m2["e"].word(2, 0) == 96, "std140: float array stride 16")
    check(m2["a"].offset == 0 and m2["b"].offset == 8 and m2["c"].offset == 16 and m2["d"].offset == 32,
          "std140: vec2 aligned to 8, an array to 16")

    kinds, dyn = sp.words(GLSL)
    check(kinds[(2, 736)] == "ctl", "int(uniform) -> register -> predicate: ctl")
    check(kinds[(2, 1276)] == "ctl", "a uniform compared in a predicate: ctl")
    check(kinds[(1, 36)] == "data", "uniform in arithmetic only: data (%s)" % kinds.get((1, 36)))
    check(kinds[(1, 64)] == "data", "uniform compared with a texture result: data (pixel-dependent condition)")
    check(kinds[(1, 92)] == "ctl", "a uniform-only select condition: ctl")
    check(kinds[(1, 96)] == "data", "a select condition on an interpolant: data")
    check(kinds[(0, 64)] == "data", "the alpha test compares a pixel value: data")
    check(kinds[(1, 56)] == "data", "uniform as texture coordinate: data")
    check(kinds[(2, 752)] == "data" and kinds[(2, 756)] == "data", "a swizzled read: data, each component")
    check(any("uf_blockPS3[R0i.w]" in d for d in dyn) and (2, 0) not in kinds, "dynamic index listed, not a word")
    check(kinds[(1, 112)] == "data" and kinds[(1, 116)] == "data" and kinds[(1, 120)] == "data" and
          (1, 124) not in kinds, "an .xyz read: three words, not .w")
    check((1, 0) not in kinds, "unread words absent")
    # a register first written from an interpolant and later from a uniform: the latest write decides
    check(kinds[(2, 736)] == "ctl", "latest write decides purity")
    check(kinds[(1, 16)] == "ctl", "a register rewritten from a uniform after an interpolant: ctl")
    check(kinds[(1, 4)] == "ctl", "a pure select condition with a pixel-dependent value: ctl")
    reuse = GLSL.replace("R2i.x = int(uf_blockPS3[46].x);", "R2i.x = int(uf_blockPS3[46].x) + floatBitsToInt(passParameterSem0.x);")
    check(sp.words(reuse)[0][(2, 736)] == "data", "uniform mixed with an interpolant: data")
    before_main = GLSL.replace("void main()\n{", "int f(){ predResult = (uf_blockPS1[0].x != 0.0); }\nvoid main()\n{")
    check((1, 0) not in sp.words(before_main)[0], "lines before main() are not read")

    # spec
    text, n = sp.spec(GLSL, {(2, 736): 0x40800000, (2, 1276): 0})
    check("int((uintBitsToFloat(0x40800000u)))" in text, "float word in int(): exact bit pattern")
    check("((uintBitsToFloat(0x00000000u)) != 0.0)" in text, "compare folded")
    check(n == 2, "2 reads replaced (%d)" % n)
    check("uf_blockPS3[47].xy.x" in text and "uf_blockPS3[R0i.w].x" in text, "other reads and dynamic index untouched")
    text, n = sp.spec(GLSL, {(1, 116): 0x3f800000})
    check("vec3(uf_blockPS1[7].x, uintBitsToFloat(0x3f800000u), uf_blockPS1[7].z)" in text, "partial vector")
    check(n == 1, "one component")
    text, n = sp.spec(GLSL, {(0, 48): 7})
    check("ivec2(int(0x00000007u), uf_remappedPS[2].y)" in text, "ivec member: ivec constructor")
    text, n = sp.spec(GLSL, {(0, 40): 0xFFFFFFFF})
    check("(int(0xffffffffu))" in text, "ivec4 member: int() literal keeps the bits")
    text, n = sp.spec(GLSL, {(0, 64): 0x3f000000, (0, 0): 0x3f800000})
    check("> (uintBitsToFloat(0x3f000000u))" in text and "* (uintBitsToFloat(0x3f800000u))" in text,
          "scalar and vec4 members")
    text, n = sp.spec(GLSL, {(2, 752): 1, (2, 756): 2})
    check("vec2(uintBitsToFloat(0x00000001u), uintBitsToFloat(0x00000002u)).x" in text, "a swizzle then a swizzle")
    try:
        sp.spec(GLSL, {(1, 128): 0})
        check(False, "a word past the block refused")
    except ValueError:
        check(True, "")
    try:
        sp.spec(GLSL, {(9, 0): 0})
        check(False, "an unknown slot refused")
    except ValueError:
        check(True, "")
    text, n = sp.spec(GLSL, {(2, 0): 5})
    check(n == 0 and text == GLSL, "a word only read through a dynamic index: nothing replaced")
    crlf = GLSL.replace("\n", "\r\n")
    text, n = sp.spec(crlf, {(2, 736): 1})
    check(n == 1 and "\r\n" in text and text.count("\r\n") == crlf.count("\r\n"), "CRLF kept")

    check(sp.words("void main()\n{\nfloat a = 1.0;\n}\n") == ({}, []), "no uniform blocks: nothing, no error")
    check(sp.spec("void main()\n{\n}\n", {}) == ("void main()\n{\n}\n", 0), "spec of a shader without blocks")
    try:
        sp.members("layout(binding = 1, std140) uniform B\n{\nvec3 a;\nvec4 b;\n};")
        check(False, "an unknown member type refused")
    except ValueError:
        check(True, "")
    t, n = sp.spec(GLSL, {(0, 64): 0x3f000000})
    check("uniform float uf_alphaTestRef;" in t and n == 1, "declarations are not rewritten")
    # match parsing
    check(sp.parse_match("ps:1:4=3f800000,2:8=0") == {(1, 4): 0x3f800000, (2, 8): 0}, "parse with ps: prefix")
    check(sp.format_match({(2, 8): 0, (1, 4): 1}) == "1:4=00000001,2:8=00000000", "format sorted, 8 hex digits")
    for bad in ("1:6=0", "1:4=100000000", "-1:4=0", "vs:1:4=0"):
        try:
            sp.parse_match(bad)
            check(False, "refused: " + bad)
        except ValueError:
            check(True, "")
    check(sp.parse_match("") == {}, "empty -> {}")
    h1 = sp.variant_hash(0x1234, {(1, 4): 1}, "a")
    check(h1 == sp.variant_hash(0x1234, {(1, 4): 1}, "a") and h1 != sp.variant_hash(0x1234, {(1, 4): 2}, "a") and
          h1 != sp.variant_hash(0x1235, {(1, 4): 1}, "a") and h1 != sp.variant_hash(0x1234, {(1, 4): 1}, "b"),
          "variant hash stable and distinct (text included)")

    # model
    ps = 0xabc
    rows = [(ps, "r1", "1-1", {(2, 736): 4, (2, 1276): 0, (1, 36): 7, (1, 92): 0, (1, 16): 0, (1, 4): 0}),
            (ps, "r2", "1-1", {(2, 736): 4, (2, 1276): 0, (1, 36): 7, (1, 92): 0, (1, 16): 0, (1, 4): 0}),
            (ps, "r3", "1-4", {(2, 736): 4, (2, 1276): 0, (1, 36): 8, (1, 92): 0, (1, 16): 0, (1, 4): 0}),
            (ps, "r4", "1-4", {(2, 736): 8, (2, 1276): 1, (1, 36): 7, (1, 92): 0, (1, 16): 0, (1, 4): 0}),
            (ps, "r5", "1-4", {(2, 736): 8}),
            (0xdef, "r6", "1-1", {(2, 736): 4, (2, 1276): 0, (1, 92): 0, (1, 16): 0, (1, 4): 0})]
    allc, kept, missing = sp.model(GLSL, ps, rows)
    check(len(allc) == 2 and allc[0][1] == 3 and allc[0][2] == ["1-1", "1-4"], "two classes, biggest first")
    check(allc[0][0] == {(2, 736): 4, (2, 1276): 0, (1, 92): 0, (1, 16): 0, (1, 4): 0}, "class keyed by ctl words only")
    check((2, 1276) in missing and (1, 92) in missing, "a record lacking a ctl word is not classed; reported")
    allc, kept, _ = sp.model(GLSL, ps, rows, min_records=2)
    check(len(kept) == 1 and kept[0][1] == 3, "min records floor")
    allc, kept, _ = sp.model(GLSL, ps, rows, min_sources=2)
    check(len(kept) == 1 and kept[0][2] == ["1-1", "1-4"], "min sources floor")
    allc, _, _ = sp.model(GLSL, ps, rows, key="const")
    check((1, 36) not in allc[0][0], "const key: a data word that differs inside the class is not folded")
    check(allc[1][0].get((1, 36)) == 7, "const key: a data word constant in the class is folded")
    try:
        sp.model(GLSL, ps, rows, key="guess")
        check(False, "bad key refused")
    except ValueError:
        check(True, "")

    # emit + CLI
    with tempfile.TemporaryDirectory() as d:
        gd = os.path.join(d, "glsl")
        os.makedirs(gd)
        with open(os.path.join(gd, "%016x.frag" % ps), "w") as f:
            f.write(GLSL)
        cls = os.path.join(d, "classes.tsv")
        with open(cls, "w") as f:
            f.write("ps\ttag\tmatch\n%016x\ts0\t2:736=40800000,2:1276=00000000\n" % ps)
        out = os.path.join(d, "out")
        rc, o, e = run(["emit", gd, cls, out])
        check(rc == 0 and "1 variants" in o, "emit ok (%s %s)" % (o, e))
        m0 = {(2, 736): 0x40800000, (2, 1276): 0}
        vh = sp.variant_hash(ps, m0, sp.spec(GLSL, m0)[0])
        check(os.path.exists(os.path.join(out, "%016x.frag" % vh)), "variant file named by its hash (with its text)")
        check(open(os.path.join(out, "%016x.frag" % vh)).read() == sp.spec(GLSL, m0)[0], "variant text = spec()")
        bench = open(os.path.join(out, "variants.tsv")).read()
        check(bench == "%016x\ts0\t%016x.dksh\tps:2:736=40800000,ps:2:1276=00000000\n" % (ps, vh), "bench row: %r" % bench)
        table = open(os.path.join(out, "shspec.tsv")).read().splitlines()
        check(table[0].startswith("#") and table[1] == "%016x\t%016x\t2:736=40800000,2:1276=00000000" % (ps, vh),
              "runtime table row")
        rc, _, e = run(["emit", gd, cls, out])
        check(rc == 2 and "earlier run" in e, "non-empty out refused")
        with open(cls, "w") as f:
            f.write("%016x\tu\t0:64=3f000000\n" % ps)
        rc, o, e = run(["emit", gd, cls, os.path.join(d, "o2")])
        check(rc == 0 and "1 variants" in o, "a ufBlock word is keyed (the runtime reads the bound ufBlock)")
        with open(cls, "w") as f:
            f.write("%016x\tok\t2:736=40800000\n%016x\tbad\t2:0=00000005\n" % (ps, ps))
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o5")])
        check(rc == 2 and not os.path.exists(os.path.join(d, "o5")), "a bad later row: nothing written")
        with open(cls, "w") as f:
            f.write("%016x\ta\t2:736=40800000\n%016x\tb\t2:736=40800000\n" % (ps, ps))
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o6")])
        check(rc == 2 and "twice" in e, "the same match twice refused")
        with open(cls, "w") as f:
            f.write("%016x\tn\t2:1276=7fc00000,1:16=00000002,2:736=40800000\n" % ps)
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o7")])
        check(rc == 0 and "NaN/Inf/denormal" in e and "2:1276" in e and "1:16" in e and "2:736" not in e,
              "odd float literals noted (%r)" % e)
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o8"), "--strict-floats"])
        check(rc == 2 and not os.path.exists(os.path.join(d, "o8")), "--strict-floats refuses them")
        with open(cls, "w") as f:
            f.write("%016x\ti\t0:40=7f800000\n" % ps)
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o9"), "--strict-floats"])
        check(rc == 0, "an int member's bits are never odd floats")
        with open(cls, "w") as f:
            f.write("%016x\tz\t2:0=00000005\n" % ps)
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o3")])
        check(rc == 2 and "no read replaced" in e, "a match that folds nothing refused")
        with open(cls, "w") as f:
            f.write("%016x\te\t\n" % ps)
        rc, _, e = run(["emit", gd, cls, os.path.join(d, "o4")])
        check(rc == 2 and "empty match" in e, "empty match refused")
        recs = os.path.join(d, "recs.tsv")
        with open(recs, "w") as f:
            f.write("ps\trecord\tsource\twords\n")
            for p, r, s, v in rows:
                f.write("%016x\t%s\t%s\t%s\n" % (p, r, s, sp.format_match(v)))
        rc, o, e = run(["model", os.path.join(gd, "%016x.frag" % ps), recs, "--min-records", "2"])
        check(rc == 0 and o.count("\ts0\t") == 1 and "records 3" in o and "below the floor" in o, "model CLI: %r %r" % (o, e))
        cf = os.path.join(d, "cls_out.tsv")
        rc, o, e = run(["model", os.path.join(gd, "%016x.frag" % ps), recs, "--min-records", "2", "--classes", cf])
        lines = open(cf).read().splitlines()
        check(len(lines) == 1 and lines[0].split("\t")[1] == "s0" and len(lines[0].split("\t")) == 3, "--classes: kept rows only")
        rc, o, e = run(["emit", gd, cf, os.path.join(d, "fromcls")])
        check(rc == 0, "--classes output feeds emit (%s)" % e)
        # a shader without ctl words (one class, empty match): printed, never written as an emit row
        ps0 = 0x2d755970dea5d9ef
        with open(os.path.join(gd, "%016x.frag" % ps0), "w") as f:
            f.write("#version 460\nlayout(location = 0) out vec4 o;\nvoid main() { o = vec4(1.0); }\n")
        recs0 = os.path.join(d, "recs0.tsv")
        with open(recs0, "w") as f:
            f.write("ps\trecord\tsource\twords\n" + "".join("%016x\tr%d\t1-1\t\n" % (ps0, i) for i in range(3)))
        cf0 = os.path.join(d, "cls0.tsv")
        rc, o, e = run(["model", os.path.join(gd, "%016x.frag" % ps0), recs0, "--min-records", "2", "--classes", cf0])
        check(rc == 0 and "\ts0\t" in o and (not os.path.exists(cf0) or open(cf0).read() == ""),
              "--classes: an empty-match class is not an emit row (%r %r)" % (o, e))
        with open(recs, "a") as f:
            f.write("%016x\tr9\t1-1\t1:4=0\textra\n" % ps)
        rc, _, e = run(["model", os.path.join(gd, "%016x.frag" % ps), recs])
        check(rc == 2 and "4 columns" in e, "a 5-column record row refused")
        with open(recs, "a") as f:
            f.write("bad row\n")
        rc, _, e = run(["model", os.path.join(gd, "%016x.frag" % ps), recs])
        check(rc == 2 and "4 columns" in e, "a bad record row refused")
        rc, o, _ = run(["words", os.path.join(gd, "%016x.frag" % ps)])
        check(rc == 0 and "2:736\tctl" in o and "dynamic" in o, "words CLI")
        rc, o, _ = run(["spec", os.path.join(gd, "%016x.frag" % ps), "2:0=1", "-o", os.path.join(d, "s.frag")])
        check(rc == 2, "spec CLI: nothing replaced -> 2")

        # records from a dump --words text
        ufw = ["%08x" % i for i in range(20)]
        b1w = ["%08x" % (0x100 + i) for i in range(32)]
        b2w = ["%08x" % (0x200 + i) for i in range(400)]
        dump = ["# note: x", "# 2 records", "rec\tframe\tps\tvs\tstate_key\tflags\tuf_slot_ps\tubo_slots",
                "0\t1100\t%016x\t%016x\t%016x\t0\t0\tps0:80,ps1:512" % (ps, 1, 2),
                "  vs:0 deadbeef", "  ps:0 " + " ".join(ufw), "  ps:1 " + " ".join(b1w), "  ps:2 " + " ".join(b2w),
                "1\t1130\t%016x\t%016x\t%016x\t0\t0\tps0:80" % (0x999, 1, 3), "  ps:1 00000001"]
        dp = os.path.join(d, "dump.txt")
        with open(dp, "w") as f:
            f.write("\n".join(dump) + "\n")
        rp = os.path.join(d, "r.tsv")
        rc, o, e = run(["records", dp, gd, "w1-1", "-o", rp])
        check(rc == 0 and "1 rows, 1 records" in o, "records CLI (%s %s)" % (o, e))
        rr = sp.read_records([rp])
        check(len(rr) == 1 and rr[0][1] == "w1-1:0" and rr[0][2] == "w1-1", "record id and source")
        v = rr[0][3]
        check(v[(2, 736)] == 0x200 + 184 and v[(1, 36)] == 0x100 + 9 and v[(0, 64)] == 16, "words by slot and offset")
        check((1, 0) not in v and all(k in sp.words(GLSL)[0] for k in v), "only words the shader reads")
        check(not any(val == 0xdeadbeef for val in v.values()), "vertex words ignored")

        # split / select on a synthetic compile-dir WDK1
        import struct
        from test_shader_cost import record, pack
        with open(cls, "w") as f:
            f.write("%016x\ts0\t2:736=40800000\n%016x\ts1\t2:736=41000000\n" % (ps, ps))
        ed = os.path.join(d, "e2")
        rc, _, _ = run(["emit", gd, cls, ed, "--dksh-prefix", "sdmc:/x/"])
        vrows = [l.split("\t") for l in open(os.path.join(ed, "variants.tsv")).read().splitlines()]
        check(rc == 0 and all(r[2].startswith("sdmc:/x/") for r in vrows), "dksh prefix in the bench rows")
        v0, v1 = (int(r[2].split("/")[-1].split(".")[0], 16) for r in vrows)
        wd = os.path.join(d, "v.wdk1")
        with open(wd, "wb") as f:
            f.write(pack([record(4, v0, b"AAAA"), record(4, v1, b"BBBBBB")], uam=0x77))
        rc, o, _ = run(["split", wd, os.path.join(d, "dk")])
        check(rc == 0 and open(os.path.join(d, "dk", "%016x.dksh" % v1), "rb").read() == b"BBBBBB", "split writes bodies")
        vt = os.path.join(d, "verdict.tsv")
        with open(vt, "w") as f:
            f.write("ps\ttag\tverdict\tship\n%016x\ts0\tEXACT\t1\n%016x\ts1\tSTORED\t0\n" % (ps, ps))
        rc, o, e = run(["select", wd, ed, vt, os.path.join(d, "card")])
        check(rc == 0 and "1 EXACT variants kept, 1 dropped" in o, "select keeps EXACT only (%s %s)" % (o, e))
        cw = open(os.path.join(d, "card", "yexp-shspec.wdk1"), "rb").read()
        check(cw[:4] == b"WDK1" and struct.unpack_from("<Q", cw, 8)[0] == 0x77 and b"AAAA" in cw and b"BBBBBB" not in cw,
              "card WDK1: header kept, only the EXACT record")
        ct = open(os.path.join(d, "card", "yexp-shspec.tsv")).read().splitlines()
        check(len(ct) == 2 and ct[1] == "%016x\t%016x\t2:736=40800000" % (ps, v0), "card table: the EXACT row only")
        with open(vt, "w") as f:
            f.write("ps\ttag\tverdict\tship\n%016x\ts0\tEXACT\t0\n%016x\ts1\tEXACT\t1\n" % (ps, ps))
        run(["select", wd, ed, vt, os.path.join(d, "card2")])
        ct = open(os.path.join(d, "card2", "yexp-shspec.tsv")).read().splitlines()
        check(len(ct) == 2 and "%016x" % v1 in ct[1], "EXACT with ship 0 (stock bytes differ) is not kept")
        with open(wd, "wb") as f:
            f.write(pack([record(4, v0, b"AAAA")]))
        rc, _, e = run(["select", wd, ed, vt, os.path.join(d, "card3")])
        check(rc == 2 and "missing" in e, "an EXACT row without its DKSH refused")
        with open(wd, "wb") as f:
            f.write(pack([record(0, v0, b"AAAA")]))
        rc, _, e = run(["split", wd, os.path.join(d, "dk2")])
        check(rc == 2 and "not a pixel shader" in e, "a vertex record refused")
        with open(wd, "wb") as f:
            f.write(pack([record(4, v0, b"AAAA")]))
        with open(vt, "w") as f:
            f.write("a\tb\n")
        rc, _, e = run(["select", wd, ed, vt, os.path.join(d, "card4")])
        check(rc == 2 and "verdict file" in e, "not a verdict file refused")

    print("test_shspec: %d checks, %d failed" % (N[0], N[1]))
    return 1 if N[1] else 0


if __name__ == "__main__":
    sys.exit(main())
