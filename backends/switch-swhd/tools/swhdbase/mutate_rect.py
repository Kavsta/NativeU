#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0. Mutation check of the YEXP_RECT tests: each mutation below breaks one rule of
# runtime/src/yexp/yexp_rect.h in a temporary copy (the source tree is never touched); tools/swhdbase/test_rect.cpp
# must fail for every one. Usage: tools/swhdbase/mutate_rect.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/yexp/yexp_rect.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_rect.cpp")
MUTATIONS = [
    ("apply ignores enable", "return enable ? uint16_t(flags | bit) : uint16_t(flags & ~bit);", "return uint16_t(flags | bit);"),
    ("apply takes id 9", "if (id >= kStates) return flags;", "if (id > kStates) return flags;"),
    ("on() any id", "return id < kStates && ((flags >> id) & 1u) != 0;", "return ((flags >> id) & 1u) != 0;"),
    ("word 2 off", "s[0] == '2' ? 2 : 0", "0"),
    ("word long string", "if (!s || !*s || s[1]) return 0;", "if (!s || !*s) return 0;"),
    ("state 0 not needed", "if (!on(flags, kClear)) return kNotState0;", ""),
    ("state 8 allowed", "if (on(flags, kClearAsDepth)) return kState8;", "", 0),
    ("count 3 refused", "if (count != 3 && count != 4) return kCount;", "if (count != 4) return kCount;", 0),
    ("any count", "if (count != 3 && count != 4) return kCount;", "", 0),
    ("indexed allowed", "if (indexed) return kIndexed;", "", 0),
    ("base vertex allowed", "if (baseVertex != 0) return kFirstVertex;", "", 0),
    ("instances allowed", "if (instances > 1) return kInstanced;", "", 0),
    ("vs inputs allowed", "if (vertexInputs != 0) return kVertexInputs;", "", 0),
    ("vs samplers allowed", "if (vertexSamplers != 0) return kVertexSamplers;", "", 0),
    ("uniform blocks allowed", "if (!uniformRegisters) return kUniforms;", "", 0),
    ("window-space VS allowed", "if (!viewportTransform) return kVte;", ""),
    ("short buffer", "words < 16 ||", "words < 12 ||"),
    ("zero target", "!(targetW > 0.0f) || !(targetH > 0.0f)", "!(targetW > 0.0f)"),
    ("range not checked", "if (!(v[i] >= -65536.0f && v[i] <= 65536.0f)) return false;", "if (false) return false;", 0),
    ("range exclusive", "v[i] >= -65536.0f && v[i] <= 65536.0f", "v[i] > -65536.0f && v[i] < 65536.0f", 0),
    ("z not checked", "for (unsigned i = 0; i < 3; ++i)\n            if (!(v[i]", "for (unsigned i = 0; i < 2; ++i)\n            if (!(v[i]"),
    ("box corner check", "if ((v[0] != x0 && v[0] != x1) || (v[1] != y0 && v[1] != y1)) return false;", "if (false) return false;"),
    ("degenerate allowed", "if (area == 0.0f) return false;", ""),
    # (dropping the x1 > x0 / y1 > y0 test is an equivalent mutant: in a flat box two of the 3 corners, each on a box
    # corner, are the same point, which the area test refuses. Kept in the source as NativeU has it; not listed)
    ("y not flipped", "const float t = 1.0f - y0 * 2.0f / targetH, b = 1.0f - y1 * 2.0f / targetH;",
     "const float t = y0 * 2.0f / targetH - 1.0f, b = y1 * 2.0f / targetH - 1.0f;"),
    ("x scale", "const float l = x0 * 2.0f / targetW - 1.0f", "const float l = x0 / targetW - 1.0f"),
    ("z not remapped", "const float z = halfZ ? p[0][2] : p[0][2] * 2.0f - 1.0f;", "const float z = p[0][2];"),
    ("winding ignored", "area > 0.0f ? cw : ccw", "ccw"),
    ("winding reversed", "area > 0.0f ? cw : ccw", "area > 0.0f ? ccw : cw"),
    ("bow-tie order", "{{l, b, z, 1.0f}, {r, b, z, 1.0f}, {r, t, z, 1.0f}, {l, t, z, 1.0f}}",
     "{{l, b, z, 1.0f}, {r, b, z, 1.0f}, {l, t, z, 1.0f}, {r, t, z, 1.0f}}"),
    ("w kept", "{{l, b, z, 1.0f}, {r, b, z, 1.0f}, {r, t, z, 1.0f}, {l, t, z, 1.0f}}",
     "{{l, b, z, p[0][3]}, {r, b, z, p[0][3]}, {r, t, z, p[0][3]}, {l, t, z, p[0][3]}}"),
    ("viewport y up", "-targetH * 0.5f, targetH * 0.5f", "targetH * 0.5f, targetH * 0.5f"),
    ("viewport depth", "halfZ ? 1.0f : 0.5f,", "1.0f,"),
    ("viewport z offset", "halfZ ? 0.0f : 0.5f", "0.0f"),
    # (yexprect2) corner_registers
    ("cfile any size", "if (cfileOffset >= 0) return cfileCount >= 4;", "if (cfileOffset >= 0) return true;"),
    ("cfile 3 enough", "return cfileCount >= 4;", "return cfileCount >= 3;"),
    ("cfile not taken", "if (cfileOffset >= 0) return cfileCount >= 4;", ""),
    ("cfile offset 0 refused", "if (cfileOffset >= 0) return", "if (cfileOffset > 0) return"),
    ("remap offset ignored", "if (remappedOffset < 0 || bufferGroups != 0) return false;", "if (bufferGroups != 0) return false;"),
    ("remap offset 0 refused", "if (remappedOffset < 0 ||", "if (remappedOffset <= 0 ||"),
    ("blocks allowed", "if (remappedOffset < 0 || bufferGroups != 0) return false;", "if (remappedOffset < 0) return false;"),
    ("any register", "return (seen & 7u) == 7u;", "return seen != 0;"),
    ("register 2 not needed", "return (seen & 7u) == 7u;", "return (seen & 3u) == 3u;"),
    ("register 0 not needed", "return (seen & 7u) == 7u;", "return (seen & 6u) == 6u;"),
    ("inside a register", "e.indexOffset < 64 && e.indexOffset % 16 == 0", "e.indexOffset < 64"),
    ("high registers wrap", "e.indexOffset < 64 && e.indexOffset % 16 == 0", "e.indexOffset % 16 == 0"),
    ("names shifted", '"ok",       "state 0 off"', '"state 0 off", "ok"'),
    # (gapsrect) state 8 + the log
    ("s8 without state 0", "return on(flags, kClear) && on(flags, kClearAsDepth);", "return on(flags, kClearAsDepth);"),
    ("s8 without state 8", "return on(flags, kClear) && on(flags, kClearAsDepth);", "return on(flags, kClear);"),
    ("alias swizzle exact", "(colorBase & ~0x700u) == (depthBase & ~0x700u)", "colorBase == depthBase"),
    ("alias wide mask", "(colorBase & ~0x700u) == (depthBase & ~0x700u)", "(colorBase & ~0x7FFu) == (depthBase & ~0x7FFu)"),
    ("alias zero depth", "return depthBase != 0 && colorBase != 0 &&", "return colorBase != 0 &&"),
    ("alias zero colour", "return depthBase != 0 && colorBase != 0 &&", "return depthBase != 0 &&"),
    ("value NaN kept", "out[i] = (f == f && f > -3.0e38f && f < 3.0e38f) ? f : 0.0f;", "out[i] = (f > -3.0e38f && f < 3.0e38f) || f != f ? f : 0.0f;"),
    ("value inf kept", "out[i] = (f == f && f > -3.0e38f && f < 3.0e38f) ? f : 0.0f;", "out[i] = f == f ? f : 0.0f;"),
    ("value null read", "if (psReg0) std::memcpy", "std::memcpy"),
    ("value 3 lanes", "for (unsigned i = 0; i < 4; ++i) {\n        float f = 0.0f;", "for (unsigned i = 0; i < 3; ++i) {\n        float f = 0.0f;"),
    ("rgba8 order", "out[i] = float((bits >> (8 * i)) & 0xFFu) / 255.0f;", "out[i] = float((bits >> (8 * (3 - i))) & 0xFFu) / 255.0f;"),
    ("rgba8 scale", "& 0xFFu) / 255.0f;", "& 0xFFu) / 256.0f;"),
    ("box null", "if (c == nullptr || targetW == 0 || targetH == 0) return false;", "if (targetW == 0 || targetH == 0) return false;" ),
    # (dropping the zero-target test of pixel_box is an equivalent mutant: a 0 size clamps the box to empty. Kept as a
    # guard; not listed)
    ("box NaN x", "if (!(v[0] >= -65536.0f && v[0] <= 65536.0f) || !(v[1] >= -65536.0f && v[1] <= 65536.0f)) return false;",
     "if (!(v[1] >= -65536.0f && v[1] <= 65536.0f)) return false;"),
    ("box NaN y", "if (!(v[0] >= -65536.0f && v[0] <= 65536.0f) || !(v[1] >= -65536.0f && v[1] <= 65536.0f)) return false;",
     "if (!(v[0] >= -65536.0f && v[0] <= 65536.0f)) return false;"),
    ("box 2 corners", "x0 = std::min(x0, v[0]), x1 = std::max(x1, v[0]), y0 = std::min(y0, v[1]), y1 = std::max(y1, v[1]);",
     "if (&v != &p[2]) x0 = std::min(x0, v[0]), x1 = std::max(x1, v[0]), y0 = std::min(y0, v[1]), y1 = std::max(y1, v[1]);"),
    ("box no clamp", "uint32_t(std::clamp(f, 0.0f, float(hi)) + 0.5f)", "uint32_t(std::max(f, 0.0f) + 0.5f)"),
    ("box truncates", "uint32_t(std::clamp(f, 0.0f, float(hi)) + 0.5f)", "uint32_t(std::clamp(f, 0.0f, float(hi)))"),
    ("box empty x", "return box[2] > box[0] && box[3] > box[1];", "return box[3] > box[1];"),
    ("box empty y", "return box[2] > box[0] && box[3] > box[1];", "return box[2] > box[0];"),
    ("box y from x", "box[1] = clamp(y0, targetH)", "box[1] = clamp(y0, targetW)"),
    ("sig drawn", "mix(drawn), mix(why)", "mix(why)"),
    ("sig why", "mix(drawn), mix(why), mix(flags)", "mix(drawn), mix(flags)"),
    ("sig flags", "mix(why), mix(flags), mix(count)", "mix(why), mix(count)"),
    ("sig count", "mix(flags), mix(count), mix(vs)", "mix(flags), mix(vs)"),
    ("sig vs", "mix(count), mix(vs);", "mix(count);"),
    ("sig 2 corners", "for (unsigned v = 0; v < 3; ++v) mix(", "for (unsigned v = 0; v < 2; ++v) mix("),
    ("sig y ignored", "mix(uint64_t(c[4 * v]) << 32 | c[4 * v + 1]);", "mix(uint64_t(c[4 * v]) << 32);"),
    ("sig z counted", "mix(uint64_t(c[4 * v]) << 32 | c[4 * v + 1]);", "mix(uint64_t(c[4 * v]) << 32 | c[4 * v + 1]), mix(c[4 * v + 2]);"),
    ("sig low bytes", "for (unsigned i = 0; i < 8; ++i) h = (h ^", "for (unsigned i = 0; i < 4; ++i) h = (h ^"),
    ("whole x0", "return box[0] == 0 && box[1] == 0 && box[2] >= w && box[3] >= h;", "return box[1] == 0 && box[2] >= w && box[3] >= h;"),
    ("whole y0", "return box[0] == 0 && box[1] == 0 && box[2] >= w && box[3] >= h;", "return box[0] == 0 && box[2] >= w && box[3] >= h;"),
    ("whole x1", "return box[0] == 0 && box[1] == 0 && box[2] >= w && box[3] >= h;", "return box[0] == 0 && box[1] == 0 && box[3] >= h;"),
    ("whole y1", "return box[0] == 0 && box[1] == 0 && box[2] >= w && box[3] >= h;", "return box[0] == 0 && box[1] == 0 && box[2] >= w;"),
    ("scale floor x0 ceil", "uint32_t(std::floor(box[0] * sx))", "uint32_t(std::ceil(box[0] * sx))"),
    ("scale ceil x1 floor", "uint32_t(std::ceil(box[2] * sx))", "uint32_t(std::floor(box[2] * sx))"),
    ("scale ceil y1 floor", "uint32_t(std::ceil(box[3] * sy))", "uint32_t(std::floor(box[3] * sy))"),
    ("scale y by x", "sy = h ? double(ph) / h : 1.0", "sy = sx"),
    ("scale no clamp", "std::min<uint32_t>(uint32_t(std::ceil(box[2] * sx)), pw)", "uint32_t(std::ceil(box[2] * sx))"),
    ("scale x1 not width", "out[2] = x1 > x0 ? x1 - x0 : 0", "out[2] = x1"),
    ("clip null", "    if (c == nullptr) return false;\n    float p[4][4];", "    float p[4][4];"),
    ("clip range", "if (!(v[i] >= -65536.0f && v[i] <= 65536.0f)) return false;  // (also NaN)", "if (false) return false;"),
    ("clip 3 comps", "for (unsigned i = 0; i < 4; ++i)\n        if (p[3][i] !=", "for (unsigned i = 0; i < 3; ++i)\n        if (p[3][i] !="),
    ("clip 4th unchecked", "if (p[3][i] != p[0][i] + p[2][i] - p[1][i]) return false;", "if (false) return false;"),
    ("clip w0", "if (p[0][3] != p[1][3] || p[2][3] != p[1][3] || !(p[1][3] > 0.0f)) return false;", "if (p[2][3] != p[1][3] || !(p[1][3] > 0.0f)) return false;"),
    ("clip w2", "if (p[0][3] != p[1][3] || p[2][3] != p[1][3] || !(p[1][3] > 0.0f)) return false;", "if (p[0][3] != p[1][3] || !(p[1][3] > 0.0f)) return false;"),
    ("clip w zero", "if (p[0][3] != p[1][3] || p[2][3] != p[1][3] || !(p[1][3] > 0.0f)) return false;", "if (p[0][3] != p[1][3] || p[2][3] != p[1][3]) return false;"),
    ("clip any angle", "return ax * bx + ay * by == 0.0f && ax * by - ay * bx != 0.0f;", "return ax * by - ay * bx != 0.0f;"),
    ("clip flat", "return ax * bx + ay * by == 0.0f && ax * by - ay * bx != 0.0f;", "return ax * bx + ay * by == 0.0f;"),
    ("clip state 0 taken", "if (on(flags, kClear)) return kNotState0;  // (wrong caller", "if (false) return kNotState0;  // (wrong caller"),
    ("clip state 8 taken", "    if (on(flags, kClearAsDepth)) return kState8;\n    if (count != 3 && count != 4) return kCount;\n    if (indexed) return kIndexed;\n    if (baseVertex != 0) return kFirstVertex;\n    if (instances > 1) return kInstanced;\n    if (vertexInputs != 0) return kVertexInputs;\n    if (vertexSamplers != 0) return kVertexSamplers;\n    if (!uniformRegisters) return kUniforms;\n    if (!clip_rect_quad",
     "    if (count != 3 && count != 4) return kCount;\n    if (indexed) return kIndexed;\n    if (baseVertex != 0) return kFirstVertex;\n    if (instances > 1) return kInstanced;\n    if (vertexInputs != 0) return kVertexInputs;\n    if (vertexSamplers != 0) return kVertexSamplers;\n    if (!uniformRegisters) return kUniforms;\n    if (!clip_rect_quad"),
    ("count 3 refused (clip)", "if (count != 3 && count != 4) return kCount;", "if (count != 4) return kCount;", 1),
    ("any count (clip)", "if (count != 3 && count != 4) return kCount;", "", 1),
    ("indexed allowed (clip)", "if (indexed) return kIndexed;", "", 1),
    ("base vertex allowed (clip)", "if (baseVertex != 0) return kFirstVertex;", "", 1),
    ("instances allowed (clip)", "if (instances > 1) return kInstanced;", "", 1),
    ("vs inputs allowed (clip)", "if (vertexInputs != 0) return kVertexInputs;", "", 1),
    ("vs samplers allowed (clip)", "if (vertexSamplers != 0) return kVertexSamplers;", "", 1),
    ("uniform blocks allowed (clip)", "if (!uniformRegisters) return kUniforms;", "", 1),
    ("clip corners unchecked", "if (!clip_rect_quad(c)) return kClipCorners;", ""),
    ("seen repeats", "if (sig[i] == s) return false;", ""),
    ("seen overflow", "if (n == N) return false;", "if (n == N) return true;"),
    ("seen first index", "for (size_t i = 0; i < n; ++i)\n            if (sig[i] == s)", "for (size_t i = 1; i < n; ++i)\n            if (sig[i] == s)"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="rect_mut_")
    try:
        with open(os.path.join(d, "yexp_rect.h"), "w") as f: f.write(header)
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-ffp-contract=off", "-w", "-I", d,
                            TEST, "-o", exe], capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        return "pass" if r.returncode == 0 else "fail"
    finally:
        shutil.rmtree(d)

base = open(SRC).read()
if run(base) != "pass": sys.exit("the unmutated source does not pass its tests")
survived = 0
# a pattern found more than once (window_rect_draw and clip_rect_draw share their shape checks) is mutated at its
# first place (window_rect_draw); the "... (clip)" rows below mutate the second one (clip_rect_draw)
def nth_replace(text, old, new, n):
    i = -1
    for _ in range(n + 1):
        i = text.index(old, i + 1)
    return text[:i] + new + text[i + len(old):]
for m in MUTATIONS:
    name, old, new = m[:3]
    nth = m[3] if len(m) > 3 else None
    c = base.count(old)
    if (nth is None and c != 1) or (nth is not None and c <= nth):
        print(f"STALE   {name}: pattern found {c} times"); survived += 1; continue
    res = run(nth_replace(base, old, new, nth or 0))
    ok = res == "fail"
    survived += not ok
    print(f"{'killed ' if ok else 'SURVIVED'} {name} ({res})")
print(f"{len(MUTATIONS) - survived} of {len(MUTATIONS)} mutations killed")
sys.exit(1 if survived else 0)
