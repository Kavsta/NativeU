#!/usr/bin/env python3
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#
# (yexpgpucut) Mutation check of runtime/tools/yexp_gpucut_test.cpp and yexp_cmd_block_test.cpp: each mutation breaks
# one rule of runtime/src/gfx/deko/gpucut.h or runtime/src/gx2/cmd_block.h in a temporary copy (the tree is never
# touched); the test must fail for every one.
# Usage: tools/swhdbase/mutate_gpucut.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MUTATIONS = [
    ("word: any value on", 'return v && !strcmp(v, "1");', "return v && *v;"),
    ("word: always on", 'return v && !strcmp(v, "1");', "return true;"),
    ("word: prefix 1 on", 'return v && !strcmp(v, "1");', "return v && v[0] == '1';"),
    ("copies label", 'case FullWhy::TransferAfter: return "wait: copies";', 'case FullWhy::TransferAfter: return "wait: full barrier";'),
    ("before label", 'case FullWhy::TransferBefore: return "wait: before a copy";', 'case FullWhy::TransferBefore: return "wait: copies";'),
    ("uploads label", 'case FullWhy::UploadsAfter: return "wait: uploads";', 'case FullWhy::UploadsAfter: return "wait: copies";'),
    ("after label ignores the word", "return split && interrupted && *interrupted ? interrupted", "return interrupted && *interrupted ? interrupted"),
    ("after label empty resumes", "return split && interrupted && *interrupted ? interrupted", "return split && interrupted ? interrupted"),
    ("after label never resumes", "return split && interrupted && *interrupted ? interrupted", "return false ? interrupted"),
    ("rect: corner area full width", "const int areaW = corner ? int(winW) / 3 : int(winW)", "const int areaW = int(winW)"),
    ("rect: no height fit", "    if (h > areaH) {\n        h = areaH;", "    if (false) {\n        h = areaH;"),
    ("rect: fit by >=", "    if (h > areaH) {", "    if (h >= areaH) {"),
    ("rect: rounding", "int w = areaW, h = int(float(areaW) / a);", "int w = areaW, h = int(float(areaW) / a + 0.5f);"),
    ("rect: margin", "const int margin = corner ? int(winH) / 40 : 0;", "const int margin = corner ? int(winH) / 30 : 0;"),
    ("rect: not centred x", "r.x = corner ? int(winW) - w - margin : (int(winW) - w) / 2;", "r.x = corner ? int(winW) - w - margin : 0;"),
    ("rect: not centred y", "r.y = corner ? int(winH) - h - margin : (int(winH) - h) / 2;", "r.y = corner ? int(winH) - h - margin : 0;"),
    ("rect: zero size accepted", "if (!width || !height) return r;", "if (!width) return r;"),
    ("covers: x ignored", "r.x == 0 && r.y == 0 &&", "r.y == 0 &&"),
    ("covers: y ignored", "r.x == 0 && r.y == 0 &&", "r.x == 0 &&"),
    ("covers: width ignored", "r.w == int(winW) && r.h == int(winH)", "r.h == int(winH)"),
    ("covers: height ignored", "r.w == int(winW) && r.h == int(winH)", "r.w == int(winW)"),
    ("covers: >= width", "r.w == int(winW) && r.h == int(winH)", "r.w >= int(winW) - 1 && r.h == int(winH)"),
    ("covers: empty window", "return winW && winH && r.x == 0", "return r.x == 0"),
    ("dead: copy over unread not counted", "if (dead) t.overwritten++, t.by[size_t(Writer::Copy)]++;", "if (false) t.overwritten++;"),
    ("dead: copy over unread by draw", "if (dead) t.overwritten++, t.by[size_t(Writer::Copy)]++;", "if (dead) t.overwritten++, t.by[size_t(Writer::Draw)]++;"),
    ("dead: copied reports nothing", "        t.copies++;\n        return dead;", "        t.copies++;\n        return false;"),
    ("dead: copies not counted", "        pending[dst] = true;\n        t.copies++;", "        pending[dst] = true;"),
    ("dead: read twice counted", "        it->second = false;\n        t.read++;", "        t.read++;"),
    ("dead: read not cleared", "        it->second = false;\n        t.read++;", "        t.read++;\n        return;"),
    ("dead: written counts read ones", "const bool dead = it->second;\n        if (dead) t.overwritten++, t.by[size_t(w < Writer::Count ? w : Writer::Draw)]++;", "const bool dead = true;\n        if (dead) t.overwritten++, t.by[size_t(w < Writer::Count ? w : Writer::Draw)]++;"),
    ("dead: written by wrong kind", "t.by[size_t(w < Writer::Count ? w : Writer::Draw)]++;", "t.by[size_t(Writer::Draw)]++;"),
    ("dead: written keeps pending", "        pending.erase(it);\n        return dead;", "        it->second = false;\n        return dead;"),
    ("dead: written reports nothing", "        pending.erase(it);\n        return dead;", "        pending.erase(it);\n        return false;"),
    ("dead: gone counts read ones", "        if (it->second) t.gone++;", "        t.gone++;"),
    ("dead: gone not counted", "        if (it->second) t.gone++;", "        (void)0;"),
    ("dead: unread counts all", "for (const auto& [k, v] : pending) n += v;", "for (const auto& [k, v] : pending) n += 1;"),
    ("dead: take keeps totals", "        t = Totals{};\n", ""),
    ("dead: take drops pending", "        t = Totals{};\n", "        t = Totals{};\n        pending.clear();\n"),
    ("dead: writer names shifted", '{"draw", "clear", "transfer", "upload", "copy"}', '{"draw", "clear", "upload", "transfer", "copy"}'),
    ("dead: null copy counted", "        if (!dst) return false;\n        auto it = pending.find(dst);", "        auto it = pending.find(dst);"),
]
BLOCK_MUTATIONS = [
    ("scan: op limit off by one", "if (op >= opCount ||", "if (op > opCount ||"),
    ("scan: op limit lost", "if (op >= opCount ||", "if ("),
    ("scan: payload past end", "n > count - i - 1 ||", "n > count - i ||"),
    ("scan: payload check lost", "n > count - i - 1 ||", ""),
    ("scan: stop range low", "(op >= stopLo && op <= stopHi)", "(op > stopLo && op <= stopHi)"),
    ("scan: stop range high", "(op >= stopLo && op <= stopHi)", "(op >= stopLo && op < stopHi)"),
    ("scan: stop range lost", " || (op >= stopLo && op <= stopHi)) return false;", ") return false;"),
    ("scan: last not updated", "        l = i;\n", ""),
    ("scan: cmds not counted", "        c++;\n", ""),
    ("scan: empty accepted", "if (!w || !count) return false;", "if (!w) return false;"),
    ("scan: outputs before the check", "    uint32_t l = 0, c = 0;\n", "    uint32_t l = 0, c = 0;\n    last = 0; cmds = 0;\n"),
    ("ends: trailing words ignored", "last + 1 + n != size", "last + 1 + n > size"),
    ("ends: header ignored", "return words[last] == (op | (n << 8)) &&", "return"),
    ("ends: payload ignored", " && (n == 0 || !memcmp(words + last + 1, p, 4 * size_t(n)));", ";"),
    ("ends: payload short compare", "!memcmp(words + last + 1, p, 4 * size_t(n))", "!memcmp(words + last + 1, p, 4 * size_t(n - 1))"),
    ("ends: range check lost", "if (!words || last >= size || last + 1 + n != size) return false;", "if (!words) return false;"),
]
TARGETS = [
    ("runtime/src/gfx/deko/gpucut.h", "src/gfx/deko/gpucut.h", "runtime/tools/yexp_gpucut_test.cpp", "tools/yexp_gpucut_test.cpp", MUTATIONS),
    ("runtime/src/gx2/cmd_block.h", "src/gx2/cmd_block.h", "runtime/tools/yexp_cmd_block_test.cpp", "tools/yexp_cmd_block_test.cpp", BLOCK_MUTATIONS),
]


def run(header, hrel, test, trel):
    d = tempfile.mkdtemp(prefix="gpucut_mut_")
    try:
        os.makedirs(os.path.dirname(os.path.join(d, hrel)))
        os.makedirs(os.path.join(d, "tools"))
        with open(os.path.join(d, hrel), "w") as f: f.write(header)
        shutil.copy(os.path.join(ROOT, test), os.path.join(d, trel))
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w", "-fsanitize=address,undefined",
                            os.path.join(d, trel), "-o", exe], capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
        return "pass" if r.returncode == 0 else "fail"
    except subprocess.TimeoutExpired:
        return "fail"
    finally:
        shutil.rmtree(d)


def main():
    killed = total = 0
    for header, hrel, test, trel, muts in TARGETS:
        src = open(os.path.join(ROOT, header)).read()
        base = run(src, hrel, test, trel)
        if base != "pass":
            print(f"{test}: the unmutated test does not pass: {base}")
            return 2
        for name, old, new in muts:
            if src.count(old) != 1:
                print(f"MUTATION NOT APPLICABLE ({src.count(old)} matches): {name}")
                return 2
            r = run(src.replace(old, new), hrel, test, trel)
            ok = r != "pass"
            killed += ok
            total += 1
            print(f"{'killed ' if ok else 'SURVIVED'} {name} ({r})")
    print(f"{killed}/{total} killed")
    return 0 if killed == total else 1


if __name__ == "__main__":
    sys.exit(main())
