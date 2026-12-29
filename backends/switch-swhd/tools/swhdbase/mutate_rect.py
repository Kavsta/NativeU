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
    ("state 8 allowed", "if (on(flags, kClearAsDepth)) return kState8;", ""),
    ("count 3 refused", "if (count != 3 && count != 4) return kCount;", "if (count != 4) return kCount;"),
    ("any count", "if (count != 3 && count != 4) return kCount;", ""),
    ("indexed allowed", "if (indexed) return kIndexed;", ""),
    ("base vertex allowed", "if (baseVertex != 0) return kFirstVertex;", ""),
    ("instances allowed", "if (instances > 1) return kInstanced;", ""),
    ("vs inputs allowed", "if (vertexInputs != 0) return kVertexInputs;", ""),
    ("vs samplers allowed", "if (vertexSamplers != 0) return kVertexSamplers;", ""),
    ("uniform blocks allowed", "if (!uniformRegisters) return kUniforms;", ""),
    ("window-space VS allowed", "if (!viewportTransform) return kVte;", ""),
    ("short buffer", "words < 16 ||", "words < 12 ||"),
    ("zero target", "!(targetW > 0.0f) || !(targetH > 0.0f)", "!(targetW > 0.0f)"),
    ("range not checked", "if (!(v[i] >= -65536.0f && v[i] <= 65536.0f)) return false;", "if (false) return false;"),
    ("range exclusive", "v[i] >= -65536.0f && v[i] <= 65536.0f", "v[i] > -65536.0f && v[i] < 65536.0f"),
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
for name, old, new in MUTATIONS:
    if base.count(old) != 1:
        print(f"STALE   {name}: pattern found {base.count(old)} times"); survived += 1; continue
    res = run(base.replace(old, new))
    ok = res == "fail"
    survived += not ok
    print(f"{'killed ' if ok else 'SURVIVED'} {name} ({res})")
print(f"{len(MUTATIONS) - survived} of {len(MUTATIONS)} mutations killed")
sys.exit(1 if survived else 0)
