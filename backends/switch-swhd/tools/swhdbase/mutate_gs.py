#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0. Mutation check of the YEXP_GS tests: each mutation below breaks one rule of
# runtime/src/yexp/yexp_gs.h in a temporary copy (the source tree is never touched); tools/swhdbase/test_gs.cpp
# must fail for every one. Usage: tools/swhdbase/mutate_gs.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/yexp/yexp_gs.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_gs.cpp")
MUTATIONS = [
    ("word any", "if (!s || !*s || s[1]) return 0;", "if (!s || !*s) return 0;"),
    ("word 0 on", "return s[0] == '1' ? 1 : 0;", "return s[0] != '1' ? 1 : 0;"),
    ("mode bit 2", "return (vgtGsMode & 3u) != 0;", "return (vgtGsMode & 7u) != 0;"),
    ("mode bit 1 only", "return (vgtGsMode & 3u) != 0;", "return (vgtGsMode & 2u) != 0;"),
    ("skip ignores word", "return gs_mode(vgtGsMode) && !on;", "return gs_mode(vgtGsMode);"),
    ("skip all", "return gs_mode(vgtGsMode) && !on;", "return !on;"),
    ("null gs writes", "if (!gs) return 0;", ""),
    ("gs start unshifted", "put(kSqPgmStartGs, prog >> 8);", "put(kSqPgmStartGs, prog);"),
    ("gs size bytes", "put(kSqPgmStartGs + 1, size >> 3);", "put(kSqPgmStartGs + 1, size);"),
    ("gs resources", "put(kSqPgmResourcesGs, reg(0));", "put(kSqPgmResourcesGs, reg(1));"),
    ("out prim", "put(kVgtGsOutPrimType, reg(1));", "put(kVgtGsOutPrimType, reg(0));"),
    ("mode not forced", "if (!gs_mode(mode)) mode |= 3;", ""),
    ("mode always forced", "if (!gs_mode(mode)) mode |= 3;", "mode |= 3;"),
    ("vert itemsize", "put(kSqGsVertItemsize, reg(5));", "put(kSqGsVertItemsize, reg(6));"),
    ("streamout always", "if (ld(gs + kGsUseStreamout))", "if (true)"),
    ("streamout never", "if (ld(gs + kGsUseStreamout))", "if (false)"),
    ("stride bytes", "ld(gs + kGsStreamoutStride + 4 * i) >> 2", "ld(gs + kGsStreamoutStride + 4 * i)"),
    ("stride regs adjacent", "put(kVgtStrmoutVtxStride0 + 4 * i,", "put(kVgtStrmoutVtxStride0 + i,"),
    ("buffer en", "put(kVgtStrmoutBufferEn, reg(18));", "put(kVgtStrmoutBufferEn, reg(17));"),
    ("copy start", "put(kSqPgmStartVs, copy >> 8);", "put(kSqPgmStartVs, prog >> 8);"),
    ("copy size", "put(kSqPgmStartVs + 1, copySize >> 3);", "put(kSqPgmStartVs + 1, size >> 3);"),
    ("copy resources", "put(kSqPgmResourcesVs, reg(4));", "put(kSqPgmResourcesVs, reg(3));"),
    ("out cntl", "put(kPaClVsOutCntl, reg(3));", "put(kPaClVsOutCntl, reg(4));"),
    ("ids unclamped", "reg(7) < 10 ? reg(7) : 10", "reg(7) < 64 ? reg(7) : 64"),
    ("ids clamp 9", "reg(7) < 10 ? reg(7) : 10", "reg(7) < 9 ? reg(7) : 9"),
    ("ids offset", "put(kSpiVsOutId0 + i, reg(8 + i));", "put(kSpiVsOutId0 + i, reg(7 + i));"),
    ("out config", "put(kSpiVsOutConfig, reg(6));", "put(kSpiVsOutConfig, reg(5));"),
    ("ring mask", "ld(gs + kGsRingItemsize) & 0x7FFF", "ld(gs + kGsRingItemsize)"),
    ("ring not written", "put(kSqGsvsRingItemsize, ld(gs + kGsRingItemsize) & 0x7FFF);", ""),
    ("rbuffer size count only", "size = ld(gs + rbuffer + 4) * ld(gs + rbuffer + 8);", "size = ld(gs + rbuffer + 8);"),
    ("rbuffer ptr", "return ld(gs + rbuffer + 0xC);", "return ld(gs + rbuffer + 0x8);"),
    ("ptr ignored", "if (const uint32_t p = ld(gs + ptrAt)) {", "if (const uint32_t p = 0) {"),
    ("write cap", "if (n < kMaxWrites) out[n++] = {reg, value};", "if (n < 20) out[n++] = {reg, value};"),
    ("rec gs wins", "return geometry ? kRecGeometry : !vertex ? kRecPixel : es ? kRecVertexEs : kRecVertex;",
     "return !vertex ? kRecPixel : geometry ? kRecGeometry : es ? kRecVertexEs : kRecVertex;"),
    ("rec es ignored", "es ? kRecVertexEs : kRecVertex;", "kRecVertex;"),
    ("es not vertex", "return stage == kRecVertex || stage == kRecVertexEs;", "return stage == kRecVertex;"),
    ("gs vertex", "return stage == kRecVertex || stage == kRecVertexEs;", "return stage != kRecPixel;"),
    ("known 4", "return stage <= kRecVertexEs;", "return stage <= 4;"),
    ("head no hash", "    put(&h.glslHash, 8);\n", ""),
    ("head short ok", "if (n < kRecordHeadSize) return false;", "if (n < 25) return false;"),
    ("head units at", "std::memcpy(&h->units, p + 17, 4);", "std::memcpy(&h->units, p + 21, 4);"),
    ("head hash at", "std::memcpy(&h->glslHash, p + 25, 8);", "std::memcpy(&h->glslHash, p + 24, 8);"),
    ("tail for all", "    if (stage != kRecVertexEs) return;\n", ""),
    ("tail size", "return stage == kRecVertexEs ? 4 : 0;", "return 0;"),
    ("tail read short", "if (n < kRecordHeadSize + 4) return false;", ""),
    ("tail read others", "    *ringParams = 0;\n    if (stage != kRecVertexEs) return true;", "    *ringParams = 0;"),
    ("tail at end", "std::memcpy(ringParams, p + n - 4, 4);", "std::memcpy(ringParams, p + kRecordHeadSize, 4);"),
    ("accept any stage", "return h.stage == want && h.key == key;", "return h.key == key;"),
    ("accept vertex for es", "return h.stage == want && h.key == key;", "return (h.stage == want || (h.stage | 2) == want) && h.key == key;"),
    ("dk gs", "return wgs1 == kWgs1Geometry ? kDkGeometry : wgs1 ? kDkVertex : kDkFragment;", "return wgs1 ? kDkVertex : kDkFragment;"),
    ("seed gs", "return wgs1 == kWgs1Geometry ? kSeedGeometry : wgs1 ? kSeedVertex : kSeedPixel;", "return wgs1 ? kSeedVertex : kSeedPixel;"),
    ("seed value", "kSeedGeometry = 0x3333;", "kSeedGeometry = 0x2222;"),
    ("failure any", "return recordStage == wantStage;", "return true;"),
    ("es mask shared", "return es ? base ^ kEsMaskSalt : base;", "return base;"),
    ("vs mask salted", "return es ? base ^ kEsMaskSalt : base;", "return base ^ kEsMaskSalt;"),
    ("es record no mask", "{ return record_is_vertex(stage); }", "{ return stage == kRecVertex; }"),
    ("gs record mask", "{ return record_is_vertex(stage); }", "{ return stage != kRecPixel; }"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="gs_mut_")
    try:
        with open(os.path.join(d, "yexp_gs.h"), "w") as f: f.write(header)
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
