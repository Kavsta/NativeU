#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base rdvfast) MPL-2.0. Mutation check of the YEXP_RDV_FAST / YEXP_MP_QUIET / sampler-list tests: each
# mutation breaks one rule of a header in a temporary copy of runtime/src (the tree is never touched); the matching
# test (runtime/tools/*_test.cpp, ASan+UBSan, then TSan for the threaded ones) must fail or hang (60 s limit) for
# every mutant. EQUIVALENT lists mutants that only change cost, not behaviour (noted, not counted as escapes).
# Usage: tools/swhdbase/mutate_rdvfast.py [name-filter]
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RDV, MP, ST, MS = "rendezvous.h", "hle/yexp_mp_quiet.h", "platform/sampler_targets.h", "mutex_spin.h"
MF = "mutex_fast.h"  # (yoshispikes2) YEXP_MUTEX_FAST
YW = "yield_watch.h"  # (yoshi-heap-1231) YEXP_MUTEX_LEAN
TESTS = {RDV: "rendezvous_test", MP: "yexp_mp_quiet_test", ST: "sampler_targets_test", MS: "mutex_spin_test",
         MF: "mutex_fast_test", YW: "yield_watch_test"}
MUTATIONS = [
    (MF, "mf recursion not counted",
     "        mx.mw.count.fetch_add(1, std::memory_order_relaxed);\n        return true;\n    }\n    if (cur == 0",
     "        return true;\n    }\n    if (cur == 0"),
    (MF, "mf fast claim of an owned word", "    if (cur == 0 && mx.mw.word.compare_exchange_strong(", "    if (mx.mw.word.compare_exchange_strong("),
    (MF, "mf fast unlock ignores kWait", "        if (!(cur & MutexWord::kWait) &&\n            mx.mw.word.compare_exchange_strong(cur, 0,",
     "        if (mx.mw.word.compare_exchange_strong(cur, 0,"),
    (MF, "mf claim never keeps kWait", "mw_self(self) | (mx.waiters > 1 ? MutexWord::kWait : 0)", "mw_self(self)"),
    (MF, "mf waiter does not set kWait", "cur | MutexWord::kWait, std::memory_order_relaxed", "cur, std::memory_order_relaxed"),
    (MF, "mf park waits for a free word", "return !(w & MutexWord::kWait) || (w & ~MutexWord::kWait) == mw_self(self);",
     "return w == 0 || (w & ~MutexWord::kWait) == mw_self(self);"),
    (MF, "mf park ignores a hand-over", "return !(w & MutexWord::kWait) || (w & ~MutexWord::kWait) == mw_self(self);",
     "return !(w & MutexWord::kWait);"),
    (MF, "mf waiters not counted", "    mx.waiters++;\n", "\n"),
    (MF, "mf waiters never uncounted", "    mx.waiters--;\n", "\n"),
    (MF, "mf slow unlock does not wake", "        if (wake) mx.cv.notify_one();\n        return true;\n    }",
     "        (void)wake;\n        return true;\n    }"),
    (MF, "mf cross-thread unlock frees at once", "            if (left > 0) return false;\n            mx.mw.count.store(0",
     "            mx.mw.count.store(0"),
    (MF, "mf set does not wake", "    mx.cv.notify_all();\n}", "}"),
    (MF, "mf spin copy not set on a fast claim", "        else mx.fast.set_owner(self, core);\n        return true;\n    }\n    return false;",
     "        return true;\n    }\n    return false;"),
    # (yoshi-heap-1231) YEXP_MUTEX_LEAN
    (MF, "lean copy not set on a fast claim", "        if (Lean) mx.fast.set_owner_relaxed(self, core);\n        else mx.fast.set_owner(self, core);\n        return true;\n    }\n    return false;",
     "        if (!Lean) mx.fast.set_owner(self, core);\n        return true;\n    }\n    return false;"),
    (MF, "lean copy not set on a trylock", "            if (Lean) mx.fast.set_owner_relaxed(self, core);\n            else mx.fast.set_owner(self, core);",
     "            if (!Lean) mx.fast.set_owner(self, core);"),
    (MF, "lean claim sets a null copy", "        if (Lean) mx.fast.set_owner_relaxed(self, core);\n        else mx.fast.set_owner(self, core);\n        return true;\n    }\n    return false;",
     "        if (Lean) mx.fast.set_owner_relaxed(nullptr, core);\n        else mx.fast.set_owner(self, core);\n        return true;\n    }\n    return false;"),
    (MF, "lean unlock keeps the spin copy", "            mw_clear_copy<Lean>(mx, self);\n            return true;  // nobody waits",
     "            if (!Lean) mw_clear_copy<Lean>(mx, self);\n            return true;  // nobody waits"),
    (MF, "lean unlock clears another owner's copy", "    const void* exp = self;\n    mx.fast.owner.compare_exchange_strong(exp, nullptr, Lean",
     "    const void* exp = Lean ? mx.fast.owner.load() : self;\n    mx.fast.owner.compare_exchange_strong(exp, nullptr, Lean"),
    (MS, "lean copy owner_core not set", "        owner_core.store(o ? core : ~0u, std::memory_order_relaxed);\n        owner.store(o, std::memory_order_relaxed);",
     "        owner.store(o, std::memory_order_relaxed);"),
    (YW, "yw add does not count", "    void add(uint32_t addr) { n[bucket(addr)].fetch_add(1, std::memory_order_relaxed); }",
     "    void add(uint32_t addr) { (void)addr; }"),
    (YW, "yw remove does not uncount", "    void remove(uint32_t addr) { n[bucket(addr)].fetch_sub(1, std::memory_order_relaxed); }",
     "    void remove(uint32_t addr) { (void)addr; }"),
    (YW, "yw add to the next bucket", "    void add(uint32_t addr) { n[bucket(addr)].fetch_add(",
     "    void add(uint32_t addr) { n[(bucket(addr) + 1) % kBuckets].fetch_add("),
    (YW, "yw bucket = low bits", "return (addr * 0x9E3779B1u) >> 26;", "return (addr >> 2) & (kBuckets - 1);"),
    (YW, "yw maybe never", "return n[bucket(addr)].load(std::memory_order_relaxed) != 0;", "return false && n[bucket(addr)].load(std::memory_order_relaxed) != 0;"),
    (YW, "yw maybe always", "return n[bucket(addr)].load(std::memory_order_relaxed) != 0;", "return true || n[bucket(addr)].load(std::memory_order_relaxed) != 0;"),
    (YW, "yw notify without a freed mutex", "    if (!freed || parked == 0) return false;", "    if (parked == 0) return false;"),
    (YW, "yw notify without parked threads", "    if (!freed || parked == 0) return false;", "    if (!freed) return false;"),
    (YW, "yw old rule looks at the filter", "    return !lean || w.maybe(addr);", "    return w.maybe(addr);"),
    (YW, "yw lean without the word mutex", "return want_lean && mutex_fast;", "return want_lean;"),
    (YW, "yw begin does not count", "{ if (w && lean) f.add(w); }", "{ (void)f; (void)lean; (void)w; }"),
    (YW, "yw end does not uncount", "{ if (w && lean) f.remove(w); }", "{ (void)f; (void)lean; (void)w; }"),
    (YW, "yw begin counts w = 0", "{ if (w && lean) f.add(w); }", "{ if (lean) f.add(w); }"),
    (YW, "yw begin ignores lean", "{ if (w && lean) f.add(w); }", "{ if (w) f.add(w); }"),
    (YW, "yw lean ignores the filter", "    return !lean || w.maybe(addr);", "    return true;"),
    (MF, "mf unlock keeps the spin copy", "    mx.fast.owner.compare_exchange_strong(exp, nullptr,", "    (void)exp; if (0) mx.fast.owner.compare_exchange_strong(exp, nullptr,"),
    (MF, "mf set wakes one", "    mx.cv.notify_all();\n}", "    mx.cv.notify_one();\n}"),
    (MF, "mf handed resets the count", "    if (handed) return;\n", "\n"),
    (MF, "mf trylock takes an owned word", "        if (cur != 0) return false;\n", "\n"),
    (MF, "mf unlock CAS relaxed", "compare_exchange_strong(cur, 0, std::memory_order_release", "compare_exchange_strong(cur, 0, std::memory_order_relaxed"),
    (MF, "mf fast claim relaxed", "    if (cur == 0 && mx.mw.word.compare_exchange_strong(cur, mw_self(self), std::memory_order_acquire",
     "    if (cur == 0 && mx.mw.word.compare_exchange_strong(cur, mw_self(self), std::memory_order_relaxed"),
    (MF, "mf slow claim keeps the old count", "    if (handed) return;\n    mx.mw.count.store(1, std::memory_order_relaxed);", "    if (handed) return;"),
    (MF, "mf slow unlock leaves the word", "                mx.mw.word.store(0, std::memory_order_release);\n            wake = mx.waiters != 0;\n        }\n        mw_clear_copy",
     "                (void)0;\n            wake = mx.waiters != 0;\n        }\n        mw_clear_copy"),
    (RDV, "arrival copy relaxed", "f.arrived.store(cores.arrived, std::memory_order_release);\n    const bool notify",
     "f.arrived.store(cores.arrived, std::memory_order_relaxed);\n    const bool notify"),
    (RDV, "arrival not copied", "f.arrived.store(cores.arrived, std::memory_order_release);\n    const bool notify",
     "const bool notify"),
    (RDV, "notify only without parked", "const bool notify = f.parked != 0;", "const bool notify = f.parked == 0;"),
    (RDV, "never notify", "if (notify) cv.notify_all();", "(void)notify;"),
    (RDV, "parked not counted", "        f.parked++;\n", "\n"),
    (RDV, "parked not uncounted", "        f.parked--;\n", "\n"),
    (RDV, "spin blind", "            if (f.complete(mask)) {\n                ctr.spin_hit", "            if (false) {\n                ctr.spin_hit"),
    (RDV, "spin budget ignored", "h.now_ns() - t0 >= spin_ns", "true"),
    (RDV, "wake returns without re-check", "        if (f.complete(mask)) return;  // no second lock", "        return;  // no second lock"),
    (RDV, "rdv_set skips the copy", "    f.arrived.store(cores.arrived, std::memory_order_release);\n}",
     "}"),
    (RDV, "complete ignores the core mask", "const uint32_t m = mask & RendezvousCores::kCoreMask;", "const uint32_t m = mask;"),
    (RDV, "gate never skips", "        if (s == 0) return true;", "        return true;"),
    (RDV, "gate probe every 8th", "return (s & 15) == 0;", "return (s & 7) == 0;"),
    (RDV, "hit keeps the gate closed", "if (hit) skip.store(0, std::memory_order_relaxed);", "if (hit) {}"),
    (RDV, "miss leaves the gate open", "else if (skip.load(std::memory_order_relaxed) == 0) skip.store(1, std::memory_order_relaxed);", ""),
    (RDV, "miss not counted", "ctr.spin_miss.fetch_add(1, std::memory_order_relaxed);", ""),
    (RDV, "park not counted", "ctr.park.fetch_add(1, std::memory_order_relaxed);", ""),
    (RDV, "deferred wakes not delivered before the spin", "        h.before_spin();", "        (void)0;"),
    (RDV, "spins although done at arrival", "    if (done) return;\n", "\n"),
    (MP, "quiet notifies without waiters", "const bool notify = dirty_ && s_.waiters != 0;", "const bool notify = dirty_;"),
    (MP, "quiet never notifies", "if (notify) s_.notify();", "(void)notify;"),
    (MP, "quiet notifies under the lock per change", "if (s_.quiet) dirty_ = true;", "if (false) dirty_ = true;"),
    (MP, "waiter not counted", "explicit Waiter(Sync& s) : s_(s) { s_.waiters++; }", "explicit Waiter(Sync& s) : s_(s) {}"),
    (MP, "waiter never uncounted", "~Waiter() { s_.waiters--; }", "~Waiter() {}"),
    (MP, "locked change silent", "if (!s.quiet || s.waiters != 0) s.notify();", "if (!s.quiet) s.notify();"),
    (MP, "plain change silent", "        else s_.notify();", "        else {}"),
    (MP, "guard leaves the lock held", "        s_.m.unlock();\n", "\n"),
    (ST, "gone kept", "        if (gone(list[i])) continue;", ""),
    (ST, "order lost", "        if (k != i) list[k] = list[i];\n        k++;", "        if (k != i) list[k] = list[n - 1 - (i - k)];\n        k++;"),
    (ST, "drop after 4", "constexpr uint32_t kDropAfter = 3;", "constexpr uint32_t kDropAfter = 4;"),
    (ST, "success keeps the streak", "    void ok() { n = 0; }", "    void ok() {}"),
    # (base/p8) sampler rules
    (ST, "filter empty list selects none", "if (!list || !*list) return true;", "if (!list) return true;"),
    (ST, "filter exact names only", "if (n && strncmp(tag, p, n) == 0) return true;", "if (n && strncmp(tag, p, n) == 0 && !tag[n]) return true;"),
    (ST, "filter first entry only", "        if (!e) return false;\n        p = e + 1;", "        return false;"),
    (ST, "filter empty entry matches", "if (n && strncmp(tag, p, n) == 0) return true;", "if (strncmp(tag, p, n) == 0) return true;"),
    (ST, "hitch pace ignored", "return t > pace ? t : pace;", "return t;"),
    (ST, "hitch pace x1", "* kVblankNs * 3 / 2;", "* kVblankNs;"),
    (ST, "hitch pace wins always", "return t > pace ? t : pace;", "return pace ? pace : t;"),
    (ST, "interval 5 ms at 8", "return threads > 8 ?", "return threads >= 8 ?"),
    # (base/p7) YEXP_MUTEX_SPIN_US
    (MS, "spins on a free mutex", "if (!spin_ns || !o || o == self) return false;", "if (!spin_ns || o == self) return false;"),
    (MS, "spins on its own mutex", "if (!spin_ns || !o || o == self) return false;", "if (!spin_ns || !o) return false;"),
    (MS, "spins without budget", "if (!spin_ns || !o || o == self) return false;", "if (!o || o == self) return false;"),
    (MS, "gate never skips", "    if (!f.may_spin()) {", "    if (false) {"),
    (MS, "skip not counted", "        ctr.spin_skip.fetch_add(1, std::memory_order_relaxed);\n", "\n"),
    (MS, "probe every 8th", "return (s & 15) == 0;", "return (s & 7) == 0;"),
    (MS, "hit keeps the gate shut", "if (hit) skip.store(0, std::memory_order_relaxed);", "if (hit) {}"),
    (MS, "miss leaves the gate open", "else if (skip.load(std::memory_order_relaxed) == 0) skip.store(1, std::memory_order_relaxed);", "else {}"),
    (MS, "spin blind", "if (!f.owner.load(std::memory_order_acquire)) {", "if (false) {"),
    (MS, "spin budget ignored", "if ((i & 31) == 0 && h.now_ns() - t0 >= spin_ns) break;", "if (i > 4) break;"),
    (MS, "hit not counted", "ctr.spin_hit.fetch_add(1, std::memory_order_relaxed);", ""),
    (MS, "miss not counted", "ctr.spin_miss.fetch_add(1, std::memory_order_relaxed);", ""),
    (MS, "no deferred wakes", "    h.before_spin();\n", "\n"),
    (MS, "owner copy not stored", "        owner.store(o, std::memory_order_release);\n    }", "        (void)o;\n    }"),
]
EQUIVALENT = [
    # (yoshi-heap-1231) YEXP_MUTEX_LEAN: the memory order of the spin copy (a hint, never read for data) changes cost only
    (MF, "lean copy clear with release (cost only)", "Lean ? std::memory_order_relaxed : std::memory_order_release,",
     "std::memory_order_release,"),
    (MF, "lean lock ignores Lean in mw_lock (cost only)", "    if (mw_lock_fast<Lean>(mx, self, core)) return;", "    if (mw_lock_fast<!Lean>(mx, self, core)) return;"),
    (MS, "lean copy store with release (cost only)", "        owner_core.store(o ? core : ~0u, std::memory_order_relaxed);\n        owner.store(o, std::memory_order_relaxed);",
     "        owner_core.store(o ? core : ~0u, std::memory_order_relaxed);\n        owner.store(o, std::memory_order_release);"),
    # (yoshispikes2) the unlock of a free mutex writing count / word: the same in one thread; differs only when a fast
    # claim races it (review 12-30), which the single-threaded comparison cannot order
    (MF, "mf free unlock writes", "        if (w == 0) {  // free", "        if (false) {  // free"),
    (RDV, "lock spin hook unused (cost only)", "    h.lock(m);\n    std::unique_lock<std::mutex> lk(m, std::adopt_lock);\n    cores.arrive",
     "    m.lock();\n    std::unique_lock<std::mutex> lk(m, std::adopt_lock);\n    cores.arrive"),
    (MP, "no try-lock spin (cost only)", "    if (s.quiet) {\n        for", "    if (false) {\n        for"),
]


def compile_and_run(src_dir, test, san, scale):
    d = tempfile.mkdtemp(prefix="rdvmut_")
    try:
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w", "-fsanitize=" + san,
                            "-I" + src_dir, os.path.join(ROOT, "runtime/tools", test + ".cpp"), "-o", exe],
                           capture_output=True, text=True)
        if c.returncode:
            return "compile error"
        env = dict(os.environ, TSAN_OPTIONS="halt_on_error=1")
        try:
            r = subprocess.run([exe, scale], capture_output=True, text=True, timeout=60, env=env)
        except subprocess.TimeoutExpired:
            return "hang"
        return "fail" if r.returncode else "pass"
    finally:
        shutil.rmtree(d, ignore_errors=True)


def mutant(header, old, new, sans):
    d = tempfile.mkdtemp(prefix="rdvsrc_")
    try:
        for rel in (RDV, MP, ST, MS, MF, YW):
            os.makedirs(os.path.join(d, os.path.dirname(rel)), exist_ok=True)
            shutil.copy(os.path.join(ROOT, "runtime/src", rel), os.path.join(d, rel))
        p = os.path.join(d, header)
        text = open(p).read()
        if text.count(old) != 1:
            return "pattern %d times" % text.count(old)
        open(p, "w").write(text.replace(old, new))
        # (yoshi-heap-1231) mutex_spin.h is also mutex_fast.h's spin copy (set_owner_relaxed: YEXP_MUTEX_LEAN)
        tests = [TESTS[header]] + (["mutex_fast_test"] if header == MS else [])
        for test in tests:
            for san in sans:
                res = compile_and_run(d, test, san, "1")
                if res != "pass":
                    return "killed (%s, %s, %s)" % (res, san.split(",")[0], test)
        return "SURVIVED"
    finally:
        shutil.rmtree(d, ignore_errors=True)


def main():
    flt = sys.argv[1] if len(sys.argv) > 1 else ""
    killed = total = 0
    for header, name, old, new in MUTATIONS:
        if flt not in name:
            continue
        sans = ["address,undefined"] + (["thread"] if header != ST else [])
        res = mutant(header, old, new, sans)
        total += 1
        killed += res.startswith("killed")
        print("%-45s %s" % (name, res), flush=True)
    for header, name, old, new in EQUIVALENT:
        if flt not in name:
            continue
        res = mutant(header, old, new, ["address,undefined"])
        print("%-45s %s (equivalent: expected to survive)" % (name, res), flush=True)
    print("mutate_rdvfast: %d/%d killed" % (killed, total))
    return 0 if killed == total else 1


if __name__ == "__main__":
    sys.exit(main())
