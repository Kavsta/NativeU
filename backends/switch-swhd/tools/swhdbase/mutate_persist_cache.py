#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base drawcpu) licence TBD by USER. Mutation check of the YEXP_IDX_PERSIST / YEXP_VTX_PERSIST cache tests: each
# mutation breaks one rule of runtime/src/gfx/deko/persist_cache.h in a temporary copy (the tree is never touched);
# tools/swhdbase/test_persist_cache.cpp must fail for every one. Usage: tools/swhdbase/mutate_persist_cache.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/gfx/deko/persist_cache.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_persist_cache.cpp")
MUTATIONS = [
    ("hash ignored", "if (!(r.id == id) || r.hash != hash) {", "if (!(r.id == id)) {"),
    ("identity ignored", "if (!(r.id == id) || r.hash != hash) {", "if (r.hash != hash) {"),
    ("ident compares 5 words", "return !memcmp(w, o.w, sizeof w);", "return !memcmp(w, o.w, sizeof w - 4);"),
    ("hit keeps old last use", "if (r.lastUse < frame) r.lastUse = frame;", ""),
    ("in-flight copies dropped", "if (!retired(fifo_[drop].lastUse)) {", "if (false) {"),
    ("wrap when it does not fit", "if (sz <= f) {", "if (true) {"),
    ("wrapped overlap", "} else if (uint64_t(head) + sz <= f) {", "} else if (uint64_t(head) + sz <= f + 1) {"),
    ("unwrap missed", "if (drop < fifo_.size() && wrapped && fifo_[drop].offset < head) wrapped = false;", ""),
    # ('unwrap early', offset < head -> <= head, is an equivalent mutant: after a drop in the wrapped state the next
    # record is either in the lower part (offset < head) or after the dropped one, whose offset was >= head and whose
    # size is > 0, so an offset equal to head cannot occur. Not listed)
    ("end of arena", "if (uint64_t(head) + sz <= cap_) {", "if (uint64_t(head) + sz <= cap_ + 1) {"),
    ("replaced copy stays live", "if (const auto k = byKey_.find(key); k != byKey_.end()) fifo_[k->second - frontId_].live = false;", ""),
    ("dead copy drops the key", "if (r.live) byKey_.erase(r.key);", "byKey_.erase(r.key);"),
    ("no alignment", "const uint64_t want = (uint64_t(size) + align_ - 1) / align_ * align_;", "const uint64_t want = size;"),
    ("head unaligned", "head_ = at + sz;", "head_ = at + size;"),
    ("too big allowed", "if (!size || want > cap_) {", "if (!size) {"),
    ("zero size allowed", "if (!size || want > cap_) {", "if (want > cap_) {"),
    ("failed insert drops", "                stats.insertBlocked++;\n                return kNone;",
     "                stats.insertBlocked++;\n                for (size_t i = 0; i < drop; i++) { if (fifo_.front().live) byKey_.erase(fifo_.front().key); fifo_.pop_front(); frontId_++; }\n                return kNone;"),
    ("volatile after 3", "if (++v.streak >= kVolatileAfter)", "if (++v.streak > kVolatileAfter)"),
    ("skip window one short", "if (v == vol_.end() || v->second.skipUntil <= frame) return false;",
     "if (v == vol_.end() || v->second.skipUntil <= frame + 1) return false;"),
    ("skip never ends", "if (v == vol_.end() || v->second.skipUntil <= frame) return false;", "if (v == vol_.end()) return false;"),
    ("hit keeps streak", "if (const auto v = vol_.find(key); v != vol_.end()) vol_.erase(v);", ""),
    ("out words lost", "if (out) memcpy(r.out, out, sizeof r.out);", ""),
    ("hit size wrong", "hit.size = r.size;", "hit.size = r.size + 1;"),
    ("new key id wrong", "byKey_[key] = frontId_ + fifo_.size() - 1;", "byKey_[key] = frontId_ + fifo_.size();"),
    ("empty ring not at 0", "            if (drop == fifo_.size()) {  // (empty after the drops)\n                at = 0;",
     "            if (drop == fifo_.size()) {  // (empty after the drops)\n                at = head;"),
    ("blocking copy kept live", "                if (r.live) {\n                    byKey_.erase(r.key);\n                    r.live = false;\n                }", ""),
    ("forget keeps key", "        fifo_[k->second - frontId_].live = false;\n        byKey_.erase(k);", "        fifo_[k->second - frontId_].live = false;"),
    ("skipped key inserted", "v != vol_.end() && v->second.skipUntil > frame) {", "v != vol_.end() && false) {"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="persist_mut_")
    try:
        with open(os.path.join(d, "persist_cache.h"), "w") as f: f.write(header)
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
