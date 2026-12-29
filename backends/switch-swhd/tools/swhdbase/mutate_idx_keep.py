#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p7) licence TBD by USER. Mutation check of the YEXP_IDX_KEEP tests: each mutation breaks one rule of
# runtime/src/gfx/deko/idx_keep.h in a temporary copy (the tree is never touched); tools/swhdbase/test_idx_keep.cpp must
# fail for every one. Usage: tools/swhdbase/mutate_idx_keep.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/gfx/deko/idx_keep.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_idx_keep.cpp")
MUTATIONS = [
    ("size 0 not everything", "if (!size || hi - lo + 1 >= kSlots) {", "if (hi - lo + 1 >= kSlots) {"),
    # (dropping the kSlots-pages shortcut of invalidate, or moving it by one, is an equivalent mutant: the page loop then
    # marks every slot, the same answers more slowly. Not listed; nor is a 32-bit wrap of addr + bytes in the query:
    # the wrapped range is then read as huge, which answers "changed" as the page does)
    ("last page not marked", "for (uint64_t p = lo; p <= hi; p++) page[p % kSlots] = seq;", "for (uint64_t p = lo; p < hi; p++) page[p % kSlots] = seq;"),
    ("first page not marked", "for (uint64_t p = lo; p <= hi; p++) page[p % kSlots] = seq;", "for (uint64_t p = lo + 1; p <= hi; p++) page[p % kSlots] = seq;"),
    ("invalidate keeps the number", "    void invalidate(uint32_t addr, uint32_t size) {\n        ++seq;", "    void invalidate(uint32_t addr, uint32_t size) {"),
    ("wipe ignored", "void wipe() { all = ++seq; }", "void wipe() { ++seq; }"),
    ("all ignored", "if (all > since) return true;", ""),
    ("all inclusive", "if (all > since) return true;", "if (all >= since) return true;"),
    ("no bytes checks pages", "if (!bytes) return false;", ""),
    ("query last page", "if (page[p % kSlots] > since) return true;", "if (p < hi && page[p % kSlots] > since) return true;"),
    ("query inclusive", "if (page[p % kSlots] > since) return true;", "if (page[p % kSlots] >= since) return true;"),
    ("huge list never changed", "if (hi - lo + 1 >= kSlots) return seq > since;", "if (hi - lo + 1 >= kSlots) return false;"),
    ("memo key ignored", "if (!x.used || x.key != key || mode == 2", "if (!x.used || mode == 2"),
    ("memo verify mode", "|| mode == 2 ||", "||"),
    ("memo ignores invalidates", "|| ps.changed_since(addr, bytes, x.seq)) return false;", ") return false;"),
    ("no rehash turn", "if (++x.uses % kRehash == 0) return false;", "++x.uses;"),
    ("stale ignores invalidates", "const bool isStale = same && !ps.changed_since(addr, bytes, x.seq) && x.hash != hash;",
     "const bool isStale = same && x.hash != hash;"),
    ("stale not counted", "stale += isStale;", ""),
    ("memo keeps old seq", "x.seq = ps.now();", ""),
    ("memo keeps old hash", "x.hash = hash;", ""),
    ("new key keeps uses", "x.uses = same ? x.uses : 0;", ""),
    ("note always true", "return !isStale;", "return true;"),
    # (base/p8) invalidate classes and callers
    ("class ignores the flag", "if (!(flags & 1)) return kInvalSmall;", ""),
    ("class whole without size 0", "if (size == 0 || size >= kWholeBytes) return kInvalWhole;", "if (size >= kWholeBytes) return kInvalWhole;"),
    ("class whole above", "size >= kWholeBytes) return kInvalWhole;", "size > kWholeBytes) return kInvalWhole;"),
    ("class large above", "return size >= kLargeBytes ? kInvalLarge", "return size > kLargeBytes ? kInvalLarge"),
    ("callers ignore flags", "const uint64_t want = uint64_t(lr) << 32 | uint64_t(flags & 0x7FFFFFFF) << 1 | 1;",
     "const uint64_t want = uint64_t(lr) << 32 | 1;"),
    ("callers not counted", "                calls[i].fetch_add(1, std::memory_order_relaxed);\n", ""),
    ("callers bytes not counted", "                bytes[i].fetch_add(size, std::memory_order_relaxed);\n", ""),
    ("callers never new", "                    if (isNew) *isNew = true;\n", ""),
    ("callers first not kept", "                    firstSize[i].store(size, std::memory_order_relaxed);\n", ""),
    ("callers full not other", "        other.fetch_add(1, std::memory_order_relaxed);\n", ""),
]

def run(text):
    d = tempfile.mkdtemp(prefix="idxkeep_mut_")
    try:
        with open(os.path.join(d, "idx_keep.h"), "w") as f: f.write(text)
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
