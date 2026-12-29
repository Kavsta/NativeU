#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base cpupkg) licence TBD by USER. Mutation check of the texture check schedule tests: each mutation breaks one
# rule of runtime/src/gfx/deko/tex_check.h in a temporary copy (the tree is never touched);
# tools/swhdbase/test_tex_check.cpp must fail for every one. Usage: tools/swhdbase/mutate_tex_check.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/gfx/deko/tex_check.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_tex_check.cpp")
MUTATIONS = [
    ("default not 32", "if (!v || !*v) return 32;", "if (!v || !*v) return 256;"),
    ("trailing text accepted", "if (*end || n < 4", "if (n < 4"),
    ("lower bound off", "n < 4 ||", "n < 2 ||"),
    ("upper bound off", "n > 256 ||", "n > 512 ||"),
    ("non power of two accepted", " || (n & (n - 1))) return 32;", ") return 32;"),
    ("dirty ignored", "bool full = s.dirty || !s.dataSize ||", "bool full = !s.dataSize ||"),
    ("never uploaded not full", "bool full = s.dirty || !s.dataSize ||", "bool full = s.dirty ||"),
    ("256 cadence lost", "(s.phase & 255) == 0;", "false;"),
    ("small edge", "constexpr uint32_t kSmall = 4u << 20;", "constexpr uint32_t kSmall = (4u << 20) - 1;"),
    ("changed-before rule for any size", "if (!full && s.reuploads && s.dataSize <= kSmall) {", "if (!full && s.reuploads) {"),
    ("changed-before rule lost", "if (!full && s.reuploads && s.dataSize <= kSmall) {", "if (false) {"),
    ("recent window 120 -> 119", "s.frame - s.changedFrame < 120", "s.frame - s.changedFrame < 119"),
    ("4th frame lost", "|| (s.phase & 3) == 0) full = true;", ") full = true;"),
    ("first-change rule fixed 32", "(s.phase & (firstN - 1)) == 0", "(s.phase & 31) == 0"),
    ("first-change rule for any size", "if (!full && s.dataSize <= kSmall && (s.phase", "if (!full && (s.phase"),
    ("first-change mask off by one", "(s.phase & (firstN - 1)) == 0", "(s.phase & firstN) == 0"),
    ("idle 64 -> 65", "s.frame - s.changedFrame >= 64", "s.frame - s.changedFrame >= 65"),
    ("idle skip every frame", "&& (s.phase & 3) != 0) return TexCheck::Skip;", ") return TexCheck::Skip;"),
    ("never skip", "return TexCheck::Skip;", "return TexCheck::Sparse;"),
    ("env name wrong", 'getenv("YEXP_TEX_FIRST_N")', 'getenv("YEXP_TEX_FIRSTN")'),
    ("read every call", "static const uint32_t n = tex_first_n_parse", "const uint32_t n = tex_first_n_parse"),
    # (swhd-base shared1) YEXP_TEX_PER_USE
    ("per-use word: any value on", "return v && v[0] == '1' && v[1] == '\\0';", "return v && v[0] == '1';"),
    ("per-use word: always on", "return v && v[0] == '1' && v[1] == '\\0';", "return true;"),
    ("per-use word read every call", "static const bool on = tex_per_use_parse", "const bool on = tex_per_use_parse"),
    ("per-use env name wrong", 'getenv("YEXP_TEX_PER_USE")', 'getenv("YEXP_TEX_PERUSE")'),
    ("off path counts uses", "return perUse ? uint64_t(texture_phase(address, visits)) : frame +", "return perUse ? uint64_t(texture_phase(address, visits)) : visits + frame +"),
    ("off path without stagger", ": frame + ((address * 0x9E3779B1u) >> 20);", ": frame;"),
    ("per-use ignored", "return perUse ? uint64_t(texture_phase(address, visits))", "return false ? uint64_t(texture_phase(address, visits))"),
    ("intermittent without the word", "return perUse && lastCheckedFrame + 1 != frame;", "return lastCheckedFrame + 1 != frame;"),
    ("intermittent every visit", "return perUse && lastCheckedFrame + 1 != frame;", "return perUse;"),
    ("intermittent probe lost", "if (s.intermittent && s.reuploads > 1", "if (false && s.reuploads > 1"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="texcheck_mut_")
    try:
        with open(os.path.join(d, "tex_check.h"), "w") as f: f.write(header)
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w", "-fsanitize=address,undefined",
                            "-I", d, TEST, "-o", exe], capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
        return "pass" if r.returncode == 0 else "fail"
    except subprocess.TimeoutExpired:
        return "fail"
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
