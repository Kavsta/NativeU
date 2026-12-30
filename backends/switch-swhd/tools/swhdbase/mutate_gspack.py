#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base gspack) MPL-2.0. Mutation check of the GS pack work (dksh_cache --gs): each mutant is one textual change
# in a temporary copy (the source tree is never touched) and must make its test fail:
#   tools/switch/dksh_cache/gs_programs.h  -> tools/swhdbase/test_gs_programs.sh (GS_PROGRAMS_INCLUDE=<copy>)
#   tools/switch/dksh_cache/variant_key.h  -> tools/swhdbase/test_variant_key_sync.py (VARIANT_KEY_HEADER=<copy>)
#   tools/switch/dksh_cache/translate.cpp  -> test_variant_key_sync.py (VARIANT_KEY_TOOL=<copy>)
#   tools/swhdbase/yexp_pack.py / yexp_transpack.py -> their tests, run from a copy of tools/swhdbase
# A mutant that does not build counts as surviving. Usage: python3 tools/swhdbase/mutate_gspack.py
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
DK = os.path.join(ROOT, "tools/switch/dksh_cache")

GSP = [
    ("magic", 'memcmp(d.data(), "WGP1", 4)', 'memcmp(d.data(), "WGP2", 4)'),
    ("short header ok", "if (d.size() < 8 ||", "if (d.size() < 4 ||"),
    ("size past end", "if (n > d.size() - at - 4) return false;", ""),
    ("size off by one", "at += 4 + size_t(n);", "at += 3 + size_t(n);"),
    ("regs count unchecked", "if (n > (d.size() - at) / 6) return false;", ""),
    ("reg stride", "for (uint32_t r = 0; r < n; r++, at += 6) {", "for (uint32_t r = 0; r < n; r++, at += 8) {"),
    ("trailing ok", "if (at != d.size()) return false;", ""),
    ("partial append", "    if (at != d.size()) return false;\n    for (auto& g : got) out.push_back(std::move(g));",
     "    for (auto& g : got) out.push_back(std::move(g));\n    if (at != d.size()) return false;"),
    ("copy hash of gs", "g.copyHash = hash(g.copy.data(), g.copy.size());", "g.copyHash = hash(g.gs.data(), g.gs.size());"),
    ("gs hash unset", "g.gsHash = hash(g.gs.data(), g.gs.size());", ""),
    ("gs size ignored", "g.gs.size() != size_t(regs[yexp_gs::kSqPgmStartGs + 1]) << 3 ||\n", ""),
    ("copy size ignored", "||\n            g.copy.size() != size_t(regs[yexp_gs::kSqPgmStartVs + 1]) << 3)", ")"),
    ("size words", "size_t(regs[yexp_gs::kSqPgmStartGs + 1]) << 3", "size_t(regs[yexp_gs::kSqPgmStartGs + 1])"),
    ("empty ok", "if (g.gs.empty() || g.copy.empty() ||", "if ("),
    ("ring not matched", ", yexp_gs::kSqGsvsRingItemsize};", "};"),
    ("resources not matched", "{yexp_gs::kSqPgmStartGs + 1, yexp_gs::kSqPgmResourcesGs,", "{yexp_gs::kSqPgmStartGs + 1,"),
    ("absent not 0", "if ((it == g.regs.end() ? 0u : it->second) != regs[r]) same = false;",
     "if (it != g.regs.end() && it->second != regs[r]) same = false;"),
    ("no narrowing", "if (out.size() > 1) {", "if (false) {"),
    ("narrow gs only", "a->second == regs[yexp_gs::kSqPgmStartGs] &&\n                c->second == regs[yexp_gs::kSqPgmStartVs]",
     "a->second == regs[yexp_gs::kSqPgmStartGs]"),
    ("narrow to none", "if (!at.empty()) out = std::move(at);", "out = std::move(at);"),
    ("base copy not mixed", "gsHash ^ copyHash * 0x9E3779B97F4A7C15ull", "gsHash ^ copyHash"),
    ("base swapped", "return gsHash ^ copyHash * 0x9E3779B97F4A7C15ull", "return copyHash ^ gsHash * 0x9E3779B97F4A7C15ull"),
    ("base ring unclamped", "std::min<uint32_t>(ringParams, 255)", "ringParams"),
    ("base ring shift", "<< 48) ^ yexp_gs::kSeedGeometry", "<< 40) ^ yexp_gs::kSeedGeometry"),
    ("base seed", "^ yexp_gs::kSeedGeometry;\n}", ";\n}"),
]
VK = [
    ("gs key out ids", "    put(mmSPI_VS_OUT_ID_0, 10);\n    put(mmSPI_VS_OUT_CONFIG, 1);\n    put(mmPA_CL_VS_OUT_CNTL, 1);\n    put(mmVGT_GS_OUT_PRIM_TYPE",
     "    put(mmSPI_VS_OUT_ID_0, 9);\n    put(mmSPI_VS_OUT_CONFIG, 1);\n    put(mmPA_CL_VS_OUT_CNTL, 1);\n    put(mmVGT_GS_OUT_PRIM_TYPE"),
    ("gs key ring", "    put(mmSQ_GSVS_RING_ITEMSIZE, 1);\n", ""),
    ("gs key seed", "hash_words4(state.data(), count, yexp_gs::kSeedGeometry)", "hash_words4(state.data(), count, 0x1111)"),
    ("gs key tex base", "texture_state_hash_at(regs, REGADDR::SQ_TEX_RESOURCE_WORD0_N_GS, units)",
     "texture_state_hash_at(regs, REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS, units)"),
    ("gs key strict", "* 0xC2B2AE3D27D4EB4Full ^ strictTerm;\n}", "* 0xC2B2AE3D27D4EB4Full;\n}"),
    ("tex at mask", "h = (h ^ (((w[0] & 7) | (w[4] & 0x300)) | t << 16))", "h = (h ^ (((w[0] & 7) | (w[4] & 0x300))))"),
    ("ubo gs name", 'geometry ? "GS" : vertex ? "VS" : "PS"', 'vertex ? "VS" : "PS"'),
]
TOOL = [
    ("payload head by hand", "    yexp_gs::put_head(w.b, head);\n    w.put<uint8_t>(stage == yexp_gs::kRecPixel ? why : 0);",
     "    w.put<uint8_t>(stage);\n    w.put<uint8_t>(stage == yexp_gs::kRecPixel ? why : 0);"),
    ("payload why put", "    w.put<uint8_t>(stage == yexp_gs::kRecPixel ? why : 0);", "    w.put<uint32_t>(stage == yexp_gs::kRecPixel ? why : 0);"),
    ("version", "constexpr uint32_t kTransVersion = 5;", "constexpr uint32_t kTransVersion = 6;"),
]
PACK = [
    ("yexp_pack.py", "gs = gs if gs and os.path.exists(gs) else None", "gs = None"),
    ("yexp_pack.py", 'key.update(b"gs|" + sha256_file(gs).encode())', "pass"),
    ("yexp_pack.py", '(["--gs", gs] if gs else [])', "[]"),
    ("yexp_pack.py", '("gs", "cemu/cemu_gs.bin"))}', '("gs", "cemu/gs.bin"))}'),
    ("yexp_transpack.py", 'gs = a.cemu_gs if a.cemu_gs and os.path.exists(a.cemu_gs) else None', 'gs = a.cemu_gs or None'),
    ("yexp_transpack.py", 'h.update(b"gs|" + yp.sha256_file(gs).encode())', "pass"),
    ("yexp_transpack.py", '+ (["--gs", gs] if gs else []), env=env)', ", env=env)"),
    ("yexp_transpack.py", 'es = sum(1 for _, p in records if p[0] == REC_ES)', 'es = sum(1 for _, p in records if p[0] == REC_GS)'),
]


def run(cmd, env=None, cwd=None):
    r = subprocess.run(cmd, env=dict(os.environ, **(env or {})), cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       timeout=900)
    return r.returncode == 0


def gsp_test(text):
    d = tempfile.mkdtemp(prefix="gspack_mut_")
    try:
        with open(os.path.join(d, "gs_programs.h"), "w") as f:
            f.write(text)
        return run(["bash", os.path.join(HERE, "test_gs_programs.sh"), "-w"], {"GS_PROGRAMS_INCLUDE": d, "TMPDIR": d})
    finally:
        shutil.rmtree(d)


def sync_test(var, name):
    def t(text):
        d = tempfile.mkdtemp(prefix="gspack_mut_")
        try:
            p = os.path.join(d, name)
            with open(p, "w") as f:
                f.write(text)
            return run([sys.executable, os.path.join(HERE, "test_variant_key_sync.py")], {var: p})
        finally:
            shutil.rmtree(d)
    return t


def py_test(fname):
    tests = {"yexp_pack.py": ["test_yexp_pack.py"], "yexp_transpack.py": ["test_yexp_transpack.py"]}[fname]

    def t(text):
        d = tempfile.mkdtemp(prefix="gspack_mut_")
        try:
            for n in os.listdir(HERE):
                if n.endswith(".py"):
                    shutil.copy(os.path.join(HERE, n), d)
            with open(os.path.join(d, fname), "w") as f:
                f.write(text)
            return all(run([sys.executable, os.path.join(d, x)], cwd=d) for x in tests)
        finally:
            shutil.rmtree(d)
    return t


def main():
    groups = [("gs_programs.h", os.path.join(DK, "gs_programs.h"), gsp_test, [(n, o, w) for n, o, w in GSP]),
              ("variant_key.h", os.path.join(DK, "variant_key.h"), sync_test("VARIANT_KEY_HEADER", "variant_key.h"), VK),
              ("translate.cpp", os.path.join(DK, "translate.cpp"), sync_test("VARIANT_KEY_TOOL", "translate.cpp"), TOOL)]
    for fname in ("yexp_pack.py", "yexp_transpack.py"):
        groups.append((fname, os.path.join(HERE, fname), py_test(fname), [(fname, o, w) for f, o, w in PACK if f == fname]))
    total = killed = 0
    for label, path, test, muts in groups:
        with open(path) as f:
            base = f.read()
        if not test(base):
            sys.exit("%s: the unmutated source does not pass its test" % label)
        for name, old, new in muts:
            total += 1
            if base.count(old) != 1:
                print("STALE    %s %s: pattern found %d times" % (label, name, base.count(old)))
                continue
            ok = not test(base.replace(old, new))
            killed += ok
            print("%s %s: %s" % ("killed  " if ok else "SURVIVED", label, name if name != label else old[:50]))
    print("killed %d/%d" % (killed, total))
    return 0 if killed == total else 1


if __name__ == "__main__":
    sys.exit(main())
