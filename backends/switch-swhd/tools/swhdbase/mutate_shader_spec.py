#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yexpshspec) Mutation check of the YEXP_SHADER_SPEC tests: each mutation breaks one rule of
# runtime/src/gfx/deko/shader_spec.h in a temporary copy (the tree is never touched); tools/swhdbase/test_shader_spec.cpp
# must fail for every one. Usage: tools/swhdbase/mutate_shader_spec.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/gfx/deko/shader_spec.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_shader_spec.cpp")
MUTATIONS = [
    ("hex max ignored", "    if (v > max) return false;\n    *out = v;\n    return true;\n}\n\ninline bool parse_dec", "    *out = v;\n    return true;\n}\n\ninline bool parse_dec"),
    ("hex length unchecked", "if (s.empty() || s.size() > 16) return false;", "if (s.empty()) return false;"),
    ("hex bad digit accepted", "        if (d < 0) return false;\n        v = v << 4", "        if (d < 0) d = 0;\n        v = v << 4"),
    ("dec bad digit accepted", "if (c < '0' || c > '9') return false;", ""),
    ("dec max ignored", "    if (v > max) return false;\n    *out = v;\n    return true;\n}\n\n// one match", "    *out = v;\n    return true;\n}\n\n// one match"),
    ("slot limit off by one", "kMaxSlots - 1, &slot)", "kMaxSlots, &slot)"),
    ("offset alignment ignored", " || (off & 3) ||", " ||"),
    ("duplicate word accepted", "            if (w.slot == slot && w.offset == off) return false;\n", ""),
    ("duplicate ignores slot", "if (w.slot == slot && w.offset == off) return false;", "if (w.offset == off) return false;"),
    # (equivalent, not listed: dropping `eq < colon` (the slot then holds '=' and fails), a fourth-column check (the
    # tab fails the hex parse), an empty-list check (its one item has no ':'))
    ("variant == ps accepted", "            vh == ps || !parse_match", "            !parse_match"),
    ("bad table kept", "            out->byPs.clear();\n            out->variants = 0;\n            return false;", "            return false;"),
    ("CR kept", "if (!line.empty() && line.back() == '\\r') line.pop_back();", ""),
    ("comment parsed", "if (line.empty() || line[0] == '#') continue;", "if (line.empty()) continue;"),
    ("select ignores value", "if (!read(w.slot, w.offset, &v) || v != w.value) {", "if (!read(w.slot, w.offset, &v)) {"),
    ("select ignores unreadable", "if (!read(w.slot, w.offset, &v) || v != w.value) {", "if (read(w.slot, w.offset, &v) && v != w.value) {"),
    ("select last match", "        if (all) return int(i);\n    }\n    return -1;", "        if (all && i + 1 == vs.size()) return int(i);\n    }\n    return -1;"),
    ("word crossing bound", "if (offset + 4 > bound) return false;", "if (offset >= bound) return false;"),
    ("data past size read", "(data && at < dataSize) ? data[at] : 0", "data ? data[at] : 0"),
    ("big-endian word", "v |= b << (8 * k);", "v |= b << (8 * (3 - k));"),
    ("enabled any 1x", "s && s[0] == '1' && s[1] == 0", "s && s[0] == '1'"),
    ("enabled any value", "s && s[0] == '1' && s[1] == 0", "s && *s && s[0] != '0'"),
]

def run(text):
    d = tempfile.mkdtemp(prefix="shspec_mut_")
    try:
        with open(os.path.join(d, "shader_spec.h"), "w") as f: f.write(text)
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w", "-I", d, TEST, "-o", exe],
                           capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        return "pass" if r.returncode == 0 else "fail"
    except subprocess.TimeoutExpired:
        return "fail (timeout)"
    finally:
        shutil.rmtree(d)

base = open(SRC).read()
if run(base) != "pass": sys.exit("the unmutated source does not pass its tests")
survived = 0
for name, old, new in MUTATIONS:
    n = base.count(old)
    res = "stale" if n != 1 else run(base.replace(old, new))
    ok = res.startswith("fail")
    survived += not ok
    print(f"{'killed ' if ok else 'SURVIVED'} {name} ({res}{'' if n == 1 else f', {n} matches'})", flush=True)
print(f"{len(MUTATIONS) - survived} of {len(MUTATIONS)} mutations killed")
sys.exit(1 if survived else 0)
