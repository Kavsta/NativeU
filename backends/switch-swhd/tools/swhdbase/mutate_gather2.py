#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (yshgather2) Mutation check of the level-harvest pieces: the route's poke / peek statements
# (runtime/src/yexp/yexp_route.cpp, runtime/tools/yexp_route_test.cpp) and the capture's corpus shape quota + quiet
# gauge (runtime/src/gfx/deko/shcap.h, tools/swhdbase/test_shcap.cpp). Each mutation edits a temporary copy of the
# tree's file (the source tree is never touched); its test must fail. Usage: tools/swhdbase/mutate_gather2.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ROUTE = "runtime/src/yexp/yexp_route.cpp"
SHCAP = "runtime/src/gfx/deko/shcap.h"
# Equivalent mutants left out: ShapeQuota::want without its on_ test (an off quota never counts, take returns early);
# the key/count separator test in load (a non-blank right after 16 hex digits always fails the count parse or the
# 16-digit length test); parse_hex32's empty test (a route token is never empty and "0x" alone keeps o = 0, so 'x' fails).
MUTATIONS = [
    # route: poke / peek parse + range
    (ROUTE, "poke any address", "return (addr & 3) == 0 && addr >= kPokeLo && addr < kPokeHi && words <= (kPokeHi - addr) / 4;", "return true;"),
    (ROUTE, "poke unaligned", "return (addr & 3) == 0 && addr >=", "return addr >="),
    (ROUTE, "poke below range", "addr >= kPokeLo && addr < kPokeHi", "addr < kPokeHi"),
    (ROUTE, "peek past range", " && words <= (kPokeHi - addr) / 4;", ";"),
    (ROUTE, "hex 9 digits", "if (s.size() == o || s.size() - o > 8) return false;", "if (s.size() == o || s.size() - o > 9) return false;"),
    (ROUTE, "hex no 0x", "const size_t o = s.size() > 2 && s[0] == '0'", "const size_t o = false && s[0] == '0'"),
    (ROUTE, "hex bad digit", ": ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;", ": ch - 'A' + 10;"),
    (ROUTE, "hex lowercase", "ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 :", ""),
    (ROUTE, "poke field count", "if (w.size() != 5 || !parse_pos(w[1], out, k.from)", "if (w.size() < 5 || !parse_pos(w[1], out, k.from)"),
    (ROUTE, "poke value ignored", "!parse_hex32(w[4], k.value) ||", ""),
    (ROUTE, "peek 0 words", "num < 1 ||\n", "\n"),
    (ROUTE, "peek 257 words", "num > 256 ||", "num > 257 ||"),
    (ROUTE, "peek kind", "out.shots.push_back({p, 'p', int(num), false, addr});", "out.shots.push_back({p, 's', int(num), false, addr});"),
    (ROUTE, "peek addr lost", "out.shots.push_back({p, 'p', int(num), false, addr});", "out.shots.push_back({p, 'p', int(num), false, 0});"),
    (ROUTE, "poke end inclusive", "return !resolve(k.to, fired, to) || swap < to;\n}\n\nbool route_down",
     "return !resolve(k.to, fired, to) || swap <= to;\n}\n\nbool route_down"),
    (ROUTE, "poke open end closed", "return !resolve(k.to, fired, to) || swap < to;\n}\n\nbool route_down",
     "return resolve(k.to, fired, to) && swap < to;\n}\n\nbool route_down"),
    (ROUTE, "poke unfired start", "if (!resolve(k.from, fired, from) || swap < from) return false;\n    return !resolve(k.to",
     "resolve(k.from, fired, from);\n    if (swap < from) return false;\n    return !resolve(k.to"),
    # shcap: shape key, quota, index text, quiet
    (SHCAP, "shape ignores vs", "const uint64_t k[5] = {vs, ps,", "const uint64_t k[5] = {0, ps,"),
    (SHCAP, "shape ignores state", "ps, state_blob, xxh64(color_fmt", "ps, 0, xxh64(color_fmt"),
    (SHCAP, "shape first target only", "xxh64(color_fmt, 8 * sizeof(uint32_t))", "xxh64(color_fmt, sizeof(uint32_t))"),
    (SHCAP, "shape ignores depth", "8 * sizeof(uint32_t)) ^ depth_fmt,", "8 * sizeof(uint32_t)),"),
    (SHCAP, "shape ignores flip", "uint64_t(prim) << 32 | flip_y};", "uint64_t(prim) << 32};"),
    (SHCAP, "shape ignores prim", "uint64_t(prim) << 32 | flip_y};", "flip_y};"),
    (SHCAP, "want <=", "return it == count_.end() || it->second < n_;\n    }\n    bool take(uint64_t k) {\n        if (!on_)",
     "return it == count_.end() || it->second <= n_;\n    }\n    bool take(uint64_t k) {\n        if (!on_)"),
    (SHCAP, "take over quota", "        if (c >= n_) return false;\n        ++c;\n        return true;\n    }\n    void give_back(uint64_t k) {\n        if (!on_)",
     "        ++c;\n        return true;\n    }\n    void give_back(uint64_t k) {\n        if (!on_)"),
    (SHCAP, "give_back lost", "        if (it != count_.end() && it->second > 0) --it->second;\n    }\n\nprivate:\n    bool on_",
     "    }\n\nprivate:\n    bool on_"),
    (SHCAP, "counts not added", "c = uint32_t(std::min<uint64_t>(uint64_t(c) + cnt, 1000000));", "c = uint32_t(cnt);"),
    (SHCAP, "default count 0", "uint64_t cnt = 1;", "uint64_t cnt = 0;"),
    (SHCAP, "short keys", "bool ok = b - a == 16;", "bool ok = b - a >= 1 && b - a <= 16;"),
    (SHCAP, "comments kept", "if (const size_t h = l.find('#'); h != std::string::npos) l.resize(h);", ""),
    (SHCAP, "CR kept", "l.back() == '\\t' || l.back() == '\\r'", "l.back() == '\\t'"),
    (SHCAP, "huge count", "&& cnt <= 1000000;", ";"),
    (SHCAP, "bad line keeps index", "                count_.clear();\n                known_ = 0;\n                return false;",
     "                return false;"),
    (SHCAP, "known counts lines", "if (c == 0) ++known_;", "++known_;"),
    (SHCAP, "load keeps n", "        on_ = true;\n        n_ = n;\n        size_t i = 0", "        on_ = true;\n        size_t i = 0"),
    (SHCAP, "quiet not reset", "frames = added ? 0 : frames + 1;", "frames = frames + 1;"),
    (SHCAP, "quiet total lost", "total += added;", ""),
]

TESTS = {
    ROUTE: ("runtime/tools/yexp_route_test.cpp", ["-DYEXP_ROUTE_TEST"], "runtime/src/yexp/yexp_route.cpp"),
    SHCAP: ("tools/swhdbase/test_shcap.cpp", [], None),
}



def main():
    cxx = os.environ.get("CXX", "clang++")
    killed = 0
    for path, name, old, new in MUTATIONS:
        src = open(os.path.join(ROOT, path)).read()
        if src.count(old) != 1:
            print("MUTANT TEXT NOT FOUND ONCE: %s (%s)" % (name, path))
            return 2
        d = tempfile.mkdtemp(prefix="gather2_mut_")
        try:
            # a copy of the files the two tests compile (the test includes are relative to their folders)
            for rel in ("runtime/src/yexp", "runtime/src/scbl", "runtime/src/gfx/deko", "runtime/tools", "tools/swhdbase/shbench"):
                shutil.copytree(os.path.join(ROOT, rel), os.path.join(d, rel), dirs_exist_ok=True,
                                ignore=shutil.ignore_patterns("*.o", "build*"))
            shutil.copy(os.path.join(ROOT, "tools/swhdbase/test_shcap.cpp"), os.path.join(d, "tools/swhdbase/test_shcap.cpp"))
            with open(os.path.join(d, path), "w") as f:
                f.write(src.replace(old, new))
            test, flags, extra = TESTS[path]
            exe = os.path.join(d, "t")
            cmd = [cxx, "-std=c++20", "-O0", "-w", *flags, os.path.join(d, test)]
            if extra:
                cmd.append(os.path.join(d, extra))
            if path == SHCAP:
                cmd.append("-I" + os.path.join(d, "tools/swhdbase"))
            cmd += ["-o", exe]
            b = subprocess.run(cmd, capture_output=True, text=True)
            if b.returncode != 0:
                print("killed (build)  %s" % name)
                killed += 1
                continue
            r = subprocess.run([exe], capture_output=True, text=True, cwd=ROOT, timeout=60)
            if r.returncode != 0:
                killed += 1
                print("killed          %s" % name)
            else:
                print("SURVIVED        %s" % name)
        finally:
            shutil.rmtree(d, ignore_errors=True)
    print("mutate_gather2: %d/%d killed" % (killed, len(MUTATIONS)))
    return 0 if killed == len(MUTATIONS) else 1


if __name__ == "__main__":
    sys.exit(main())
