#!/usr/bin/env python3
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#
# (yoshi-hitchfix-1231) Mutation check of runtime/tools/detile_fast_test.cpp: each mutation breaks one rule of
# runtime/src/gfx/deko/detile_fast.h in a temporary copy (the tree is never touched); the test must fail for every one.
# Usage: tools/swhdbase/mutate_detile.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HEADER = "runtime/src/gfx/deko/detile_fast.h"
TEST = "runtime/tools/detile_fast_test.cpp"
MUTATIONS = [
    ("word: any value", 'return v && !strcmp(v, "1");', "return v && *v;"),
    ("word: prefix", 'return v && !strcmp(v, "1");', "return v && v[0] == '1';"),
    ("thin: 3B thin dropped", "case 12: case 14: return true;", "case 12: return true;"),
    ("thin: thick 2D counted", "case 2: case 4: case 5:", "case 2: case 7: case 4: case 5:"),
    ("thick: 2D thick dropped", "case 3: case 7: case 11:", "case 3: case 11:"),
    ("thick: 1D thick dropped", "case 3: case 7: case 11:", "case 7: case 11:"),
    ("thick: 3B thick dropped", "case 13: case 15: return true;", "case 13: return true;"),
    ("fast: word ignored", "return thin_mode(tm) || (thick && thick_mode(tm));", "return thin_mode(tm) || thick_mode(tm);"),
    ("fast: thick never", "return thin_mode(tm) || (thick && thick_mode(tm));", "return thin_mode(tm);"),
    ("pattern: 3 slices", "return thick_mode(tm) ? 4 : 1;", "return thick_mode(tm) ? 3 : 1;"),
    ("pattern: 1 slice", "return thick_mode(tm) ? 4 : 1;", "return 1;"),
    ("full: one more bit", "return uint8_t((1u << pattern_slices(tm)) - 1);", "return uint8_t((2u << pattern_slices(tm)) - 1);"),
    ("settled: bad ignored", "return c.bad || (c.mask & full_mask(tm)) == full_mask(tm);", "return (c.mask & full_mask(tm)) == full_mask(tm);"),
    ("settled: any bit", "return c.bad || (c.mask & full_mask(tm)) == full_mask(tm);", "return c.bad || (c.mask & full_mask(tm)) != 0;"),
    ("use: bad allowed", "return !c.bad && fast_mode(tm, thick);", "return fast_mode(tm, thick);"),
    ("use: mode ignored", "return !c.bad && fast_mode(tm, thick);", "return !c.bad;"),
    ("check: mask ignored", "return z < pattern_slices(tm) && !((c.mask >> z) & 1);", "return z < pattern_slices(tm);"),
    ("check: slice 0 only", "return z < pattern_slices(tm) && !((c.mask >> z) & 1);", "return z == 0 && !(c.mask & 1);"),
    ("check: every slice", "return z < pattern_slices(tm) && !((c.mask >> z) & 1);", "return !((c.mask >> (z & 7)) & 1);"),
    ("after: mismatch not bad", "if (!good) c.bad = 1;", "if (!good) c.mask = 0;"),
    ("after: mismatch recorded", "if (!good) c.bad = 1;\n    else c.mask", "c.bad |= !good;\n    c.mask"),
    ("after: wrong bit", "else c.mask |= uint8_t(1u << z);", "else c.mask |= uint8_t(1u << (z + 1));"),
    ("rel: x/y swapped", "rel[i] = ref(i & 7, i >> 3) - base0;", "rel[i] = ref(i >> 3, i & 7) - base0;"),
    ("rel: no base", "rel[i] = ref(i & 7, i >> 3) - base0;", "rel[i] = ref(i & 7, i >> 3);"),
    ("check: 4-wide tile", "if (ref(x, y) != ref(x & ~7u, y & ~7u)", "if (ref(x, y) != ref(x & ~3u, y & ~7u)"),
    ("check: last row skipped", "for (uint32_t y = 0; y < bh; y++)\n        for (uint32_t x = 0; x < bw; x++)\n            if",
     "for (uint32_t y = 0; y + 1 < bh; y++)\n        for (uint32_t x = 0; x < bw; x++)\n            if"),
    ("check: last column skipped", "for (uint32_t x = 0; x < bw; x++)\n            if", "for (uint32_t x = 0; x + 1 < bw; x++)\n            if"),
    ("check: rel row", "+ rel[(y & 7) * 8 + (x & 7)]", "+ rel[(x & 7) * 8 + (y & 7)]"),
    ("copy: 16 as 8", "case 16: memcpy(dst, src, 16);", "case 16: memcpy(dst, src, 8);"),
    ("copy: 2 as 1", "case 2: memcpy(dst, src, 2);", "case 2: *dst = *src;"),
    ("copy: odd sizes as 4", "default: memcpy(dst, src, bytes);", "default: memcpy(dst, src, 4);"),
    ("decode: full band rows", "const uint32_t rows = std::min<uint32_t>(8, bh - ty);", "const uint32_t rows = 8;"),
    ("decode: full tile cols", "const uint32_t cols = std::min<uint32_t>(8, bw - tx);", "const uint32_t cols = std::min<uint32_t>(8, bw);"),
    ("decode: rel row stride", "const uint32_t* r = rel + ry * 8;", "const uint32_t* r = rel + ry;"),
    ("decode: emit row", "emit(ty + ry, band + ry * rawRow);", "emit(ty, band + ry * rawRow);"),
    ("decode: tile x", "uint8_t* o = band + ry * rawRow + size_t(tx) * bpb;", "uint8_t* o = band + ry * rawRow + size_t(tx);"),
]


def run(header):
    d = tempfile.mkdtemp(prefix="detile_mut_")
    try:
        os.makedirs(os.path.join(d, "src", "gfx", "deko"))
        os.makedirs(os.path.join(d, "tools"))
        with open(os.path.join(d, "src", "gfx", "deko", "detile_fast.h"), "w") as f:
            f.write(header)
        shutil.copy(os.path.join(ROOT, TEST), os.path.join(d, "tools", "detile_fast_test.cpp"))
        env = dict(os.environ, DETILE_TEST=os.path.join(d, "tools", "detile_fast_test.cpp"), TMPDIR=d)
        r = subprocess.run([os.path.join(ROOT, "tools", "swhdbase", "test_detile_fast.sh")], env=env,
                           capture_output=True, text=True, timeout=300)
        if r.returncode and "error:" in r.stderr and "FAIL" not in r.stdout:
            return "build failed"
        return "pass" if r.returncode == 0 else "fail"
    except subprocess.TimeoutExpired:
        return "fail"
    finally:
        shutil.rmtree(d)


def main():
    src = open(os.path.join(ROOT, HEADER)).read()
    base = run(src)
    if base != "pass":
        print(f"{TEST}: the unmutated test does not pass: {base}")
        return 2
    killed = 0
    for name, old, new in MUTATIONS:
        if src.count(old) != 1:
            print(f"MUTATION NOT APPLICABLE ({src.count(old)} matches): {name}")
            return 2
        r = run(src.replace(old, new))
        ok = r != "pass"
        killed += ok
        print(f"{'killed ' if ok else 'SURVIVED'} {name} ({r})")
    print(f"{killed}/{len(MUTATIONS)} killed")
    return 0 if killed == len(MUTATIONS) else 1


if __name__ == "__main__":
    sys.exit(main())
