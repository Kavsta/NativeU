#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (yoshi-imgheap-1231) MPL-2.0. Mutation check of runtime/tools/image_chunks_start_test.cpp: each mutation breaks one
# rule of gfx/deko/image_chunks_start.h in a temporary copy of runtime/src (the tree is never touched); the test
# (ASan+UBSan) must fail or hang (60 s limit) for every mutant.
# Usage: tools/swhdbase/mutate_imgheap.py [name-filter]
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
H = "gfx/deko/image_chunks_start.h"
TEST = "image_chunks_start_test"
MUTATIONS = [
    ("1 is on", "    if (v <= 1) return 0;", "    if (v < 1) return 0;"),
    ("1 and 2 off", "    if (v <= 1) return 0;", "    if (v <= 2) return 0;"),
    ("no clamp", "    return v > kMax ? kMax : uint32_t(v);", "    return uint32_t(v);"),
    ("clamp to 0", "    return v > kMax ? kMax : uint32_t(v);", "    return v > kMax ? 0 : uint32_t(v);"),
    ("clamp off by one", "    return v > kMax ? kMax : uint32_t(v);", "    return v >= kMax ? kMax - 1 : uint32_t(v);"),
    ("signs taken", "    if (!e || *e < '0' || *e > '9') return 0;", "    if (!e || !*e) return 0;"),
    ("trailing text taken", "    if (end == e || *end) return 0;", "    if (end == e) return 0;"),
    ("kMax 16", "constexpr uint32_t kMax = 8;", "constexpr uint32_t kMax = 16;"),
    ("fill one more", "    while (have + made < want) {", "    while (have + made <= want) {"),
    ("fill ignores have", "    while (have + made < want) {", "    while ((void)have, made < want) {"),
    ("fill keeps asking", "        if (!add()) break;\n        made++;", "        if (!add()) { if (made > 64) break; continue; }\n        made++;"),
    ("fill counts a no", "        if (!add()) break;\n        made++;", "        const bool ok = add();\n        made++;\n        if (!ok) break;"),
    ("fill never", "    while (have + made < want) {", "    while (false && have + made < want) {"),
]


def build_run(src, out):
    exe = os.path.join(out, TEST)
    cxx = os.environ.get("CXX", "clang++")
    r = subprocess.run([cxx, "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        "-I" + src, os.path.join(ROOT, "runtime", "tools", TEST + ".cpp"), "-o", exe],
                       capture_output=True, text=True)
    if r.returncode:
        return "build failed"
    try:
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return "hang"
    return "pass" if r.returncode == 0 else "fail"


def main():
    filt = sys.argv[1] if len(sys.argv) > 1 else ""
    tmp = tempfile.mkdtemp(prefix="mut_imgheap.")
    try:
        src = os.path.join(tmp, "src")
        os.makedirs(os.path.join(src, "gfx", "deko"))
        shutil.copy(os.path.join(ROOT, "runtime", "src", H), os.path.join(src, H))
        orig = open(os.path.join(src, H)).read()
        base = build_run(src, tmp)
        if base != "pass":
            print("unmutated test: %s" % base)
            return 1
        escaped = 0
        n = 0
        for name, a, b in MUTATIONS:
            if filt not in name:
                continue
            n += 1
            if orig.count(a) != 1:
                print("MUTANT TEXT NOT FOUND ONCE: %s" % name)
                escaped += 1
                continue
            open(os.path.join(src, H), "w").write(orig.replace(a, b))
            r = build_run(src, tmp)
            ok = r in ("fail", "hang", "build failed")
            print("%-24s %s%s" % (name, r, "" if ok else "  <- ESCAPED"))
            escaped += 0 if ok else 1
        open(os.path.join(src, H), "w").write(orig)
        print("mutate_imgheap: %d/%d killed" % (n - escaped, n))
        return 1 if escaped else 0
    finally:
        shutil.rmtree(tmp)


if __name__ == "__main__":
    sys.exit(main())
