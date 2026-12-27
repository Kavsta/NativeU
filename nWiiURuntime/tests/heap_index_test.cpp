// lock60c: NWIIU_HLE_LEAF_INDEX shadow free-list index (runtime/heap_index.h) is exact. A synthetic
// expanded heap in guest memory (header: size +4, prev +8, next +0xC, 0x10 bytes; heap head word +0x14)
// is driven by random allocations (first fit, split or unlink of the found node, alignment re-entries)
// and frees (address walk, then insert / merge with the next and the previous node, as the guest's free
// does), plus heap re-init, clear and insertion into an empty list without any walk. Every walk is
// answered by the index and by the plain native walk (leaf::run, itself checked against the guest code in
// leaf_hooks_test) with random instruction budgets (partial stops resume like the guest); every field must
// match. A free-node header changed outside the heap functions is caught by the comparison (verify mode).
#undef NDEBUG
#include "runtime/heap_index.h"
#include "runtime/leaf_hooks.h"
#include "runtime/memory.h"
#include "test_support.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {
namespace leaf = nwii::runtime::leaf;
namespace hx = nwii::runtime::leaf::heapidx;
using nwii::runtime::CPUContext;
using nwii::runtime::GuestMemory;

constexpr uint32_t kHeapObj = 0x10000000;
constexpr uint32_t kArena = 0x10010000;
constexpr uint32_t kArenaSize = 0x00200000;
constexpr uint32_t kFitHook = 0x02BBFD30, kAddrHook = 0x02BC00A0;

struct Sim {
    GuestMemory& m;
    uint32_t heap;
    hx::Registry& reg;
    leaf::Params fit, addr;
    std::mt19937& rng;
    std::map<uint32_t, uint32_t> used;  // block -> size
    uint64_t checks = 0, partials = 0, mismatches = 0, longest = 0;

    uint32_t head() { return m.read32(heap + 0x14, 0); }
    void set_head(uint32_t v) { m.write32(heap + 0x14, v, 0); }
    uint32_t size(uint32_t n) { return m.read32(n + 4, 0); }
    uint32_t next(uint32_t n) { return m.read32(n + 0xC, 0); }
    uint32_t prev(uint32_t n) { return m.read32(n + 8, 0); }
    void hdr(uint32_t n, uint32_t sz, uint32_t pv, uint32_t nx) {
        m.write32(n + 4, sz, 0);
        m.write32(n + 8, pv, 0);
        m.write32(n + 0xC, nx, 0);
    }
    uint64_t limit() {
        const uint32_t r = rng() % 8;
        if (r == 0) return 1 + rng() % 40;  // small budgets: partial stops
        return uint64_t{1} << 40;
    }
    // One hook call on the index and on the plain walk; returns the walk outcome (applied by the caller).
    leaf::Outcome call(const leaf::Params& p, uint32_t hook, CPUContext& cpu) {
        const uint64_t lim = limit();
        const leaf::Outcome w = leaf::run(p, cpu, m, hook, lim);
        const auto ix = reg.run(p, cpu, m, hook, lim, heap, 0x14);
        ++checks;
        test::require(w.ok, "walk ok");
        if (!ix || !hx::same(*ix, w)) {
            ++mismatches;
        }
        if (w.partial) ++partials;
        longest = std::max<uint64_t>(longest, w.count / 6);
        reg.note_result(heap, w.gpr[p.node]);
        for (uint32_t mk = w.gpr_mask; mk != 0; mk &= mk - 1) {
            const int i = __builtin_ctz(mk);
            cpu.gpr[i] = w.gpr[i];
        }
        cpu.cr[0] = w.cr0;
        cpu.pc = w.pc;
        return w;
    }
    // first fit from the head, with alignment re-entries; split or unlink like 02BBFCF4
    void alloc() {
        if (head() == 0) return;  // the guest skips the loop on an empty list
        CPUContext cpu{};
        cpu.xer = (rng() % 4 == 0) ? 0x80000000u : 0;
        const uint32_t req = (16 + rng() % 600) & ~3u;
        cpu.gpr[27] = head();
        cpu.gpr[29] = req;
        cpu.gpr[28] = heap;
        cpu.pc = kFitHook;
        for (int guard = 0; guard < 100000; ++guard) {
            const leaf::Outcome w = call(fit, kFitHook, cpu);
            if (w.pc == kFitHook) continue;  // budget stop: the next slice resumes at the hook
            if (w.pc == fit.exit_b) return;  // not found
            const uint32_t f = cpu.gpr[27];
            if (rng() % 5 == 0) {            // alignment check fails: FEAC, re-enter at next
                const uint32_t nx = next(f);
                if (nx == 0) return;
                cpu.gpr[27] = nx;
                continue;
            }
            const uint32_t fs = size(f), pv = prev(f), nx = next(f);
            const uint32_t rest = fs - req;
            if (rest >= 0x14) {  // split: the free remainder takes f's place
                const uint32_t r = f + 0x10 + req;
                hdr(r, rest - 0x10, pv, nx);
                if (pv) m.write32(pv + 0xC, r, 0); else set_head(r);
                if (nx) m.write32(nx + 8, r, 0);
                used[f] = req;
            } else {  // unlink
                if (pv) m.write32(pv + 0xC, nx, 0); else set_head(nx);
                if (nx) m.write32(nx + 8, pv, 0);
                used[f] = fs;
            }
            m.write32(f + 4, used[f], 0);
            return;
        }
        test::require(false, "alloc loop guard");
    }
    // address walk then insert / merge like 02BC0024
    void free_one() {
        if (used.empty()) return;
        auto it = used.begin();
        std::advance(it, rng() % used.size());
        const uint32_t b = it->first, bs = it->second;
        used.erase(it);
        hdr(b, bs, 0, 0);
        const auto adjacent = [&](uint32_t a, uint32_t c) { return a + 0x10 + size(a) == c; };
        if (head() == 0) {  // empty list: head = b, no walk
            set_head(b);
            return;
        }
        CPUContext cpu{};
        cpu.gpr[7] = head();
        cpu.gpr[29] = b;
        cpu.gpr[30] = heap;
        cpu.pc = kAddrHook;
        leaf::Outcome w;
        for (;;) {
            w = call(addr, kAddrHook, cpu);
            if (w.pc != kAddrHook) break;
        }
        const uint32_t r7 = cpu.gpr[7];
        if (w.pc == addr.exit_a) {  // below r7
            if (adjacent(b, r7)) {   // b absorbs r7 and takes its place
                const uint32_t pv = prev(r7), nx = next(r7);
                hdr(b, size(b) + size(r7) + 0x10, pv, nx);
                if (pv) m.write32(pv + 0xC, b, 0); else set_head(b);
                if (nx) m.write32(nx + 8, b, 0);
            } else {                 // insert before r7
                const uint32_t pv = prev(r7);
                if (pv) m.write32(pv + 0xC, b, 0); else set_head(b);
                m.write32(b + 8, pv, 0);
                m.write32(r7 + 8, b, 0);
                m.write32(b + 0xC, r7, 0);
            }
            const uint32_t pv = prev(b);
            if (pv && adjacent(pv, b)) {  // the previous node absorbs b
                m.write32(pv + 4, size(pv) + size(b) + 0x10, 0);
                const uint32_t nx = next(b);
                if (nx) m.write32(nx + 8, pv, 0);
                m.write32(pv + 0xC, nx, 0);
            }
        } else {  // end: after the last node r7
            if (adjacent(r7, b)) {
                m.write32(r7 + 4, size(r7) + size(b) + 0x10, 0);
            } else {
                m.write32(r7 + 0xC, b, 0);
                m.write32(b + 8, r7, 0);
            }
        }
    }
    void init_heap(uint32_t at, uint32_t total) {
        used.clear();
        hdr(at, total - 0x10, 0, 0);
        set_head(at);
    }
};

leaf::Params fit_params() {
    return leaf::parse("ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=02BBFD3C,end=02BBFEB8,heap=r28,head=0x14)");
}
leaf::Params addr_params() {
    return leaf::parse("ExpHeapAddrLoop(node=r7,blk=r29,tmp=r0,below=02BC00A8,end=02BC0110,heap=r30,head=0x14)");
}

}  // namespace

int main() {
    // parsing: heap/head optional, together, distinct register
    test::require(!leaf::parse("ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=02BBFD3C,end=02BBFEB8)").indexable(),
                  "no heap= : not indexable");
    test::require(fit_params().indexable() && fit_params().heap == 28 && fit_params().head_off == 0x14, "heap= parsed");
    test::require_throws([] { leaf::parse("ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=02BBFD3C,end=02BBFEB8,heap=r28)"); },
                         "heap= and head=", "heap without head");
    test::require_throws([] { leaf::parse("ExpHeapFitLoop(node=r27,req=r29,tmp=r0,found=02BBFD3C,end=02BBFEB8,heap=r27,head=0x14)"); },
                         "must differ", "heap register clash");
    {  // NWIIU_HLE_LEAF_HEAP: heap register + head offset for rows baked without them
        auto q = leaf::parse("ExpHeapAddrLoop(node=r7,blk=r29,tmp=r0,below=02BC00A8,end=02BC0110)");
        test::require(!leaf::apply_heap_override(nullptr, 0x02BC00A0, q) && !q.indexable(), "no list");
        test::require(!leaf::apply_heap_override("02BBFD30=r28@0x14", 0x02BC00A0, q) && !q.indexable(),
                      "other address");
        test::require(leaf::apply_heap_override("02BBFD30=r28@0x14,02BC00A0=r30@0x14", 0x02BC00A0, q) &&
                          q.indexable() && q.heap == 30 && q.head_off == 0x14,
                      "matching address");
        test::require_throws([&] { leaf::apply_heap_override("02BC00A0=r7@0x14", 0x02BC00A0, q); }, "must differ",
                             "clash with node");
        test::require_throws([&] { leaf::apply_heap_override("02BC00A0:r30", 0x02BC00A0, q); }, "ADDR=rN@0xOFF",
                             "malformed");
        auto s = leaf::parse("StrlenLoop(cur=r12,tmp=r0,exit=02C44A18)");
        test::require(!leaf::apply_heap_override("02C44A0C=r30@0x14", 0x02C44A0C, s), "not for strlen rows");
    }
    test::require(hx::parse_mode(nullptr) == 0 && hx::parse_mode("0") == 0 && hx::parse_mode("1") == 1 &&
                      hx::parse_mode("verify") == 2,
                  "mode parse");

    GuestMemory m;
    m.map(kHeapObj, 0x10000, {true, true, false});
    m.map(kArena, kArenaSize, {true, true, false});
    const leaf::Params fit = fit_params(), addr = addr_params();

    uint64_t total_checks = 0, total_partials = 0;
    for (uint32_t seed = 1; seed <= 6; ++seed) {
        std::mt19937 rng(seed);
        hx::Registry reg;
        // two heaps in one arena half each
        Sim a{m, kHeapObj, reg, fit, addr, rng}, b{m, kHeapObj + 0x100, reg, fit, addr, rng};
        a.init_heap(kArena, kArenaSize / 2);
        b.init_heap(kArena + kArenaSize / 2, kArenaSize / 2);
        for (int step = 0; step < 8000; ++step) {
            Sim& s = (rng() % 3 == 0) ? b : a;
            const uint32_t r = rng() % 100;
            const uint32_t alloc_share = step < 3000 ? 75 : 52;  // fragment first, then churn
            if (r < alloc_share) s.alloc();
            else if (r < 99) s.free_one();
            else if (rng() % 60 == 0) {  // heap re-init / clear without any walk
                if (rng() % 2) s.init_heap(s.heap == kHeapObj ? kArena : kArena + kArenaSize / 2, kArenaSize / 2);
                else { s.used.clear(); s.set_head(0); }
            }
        }
        test::require(a.mismatches == 0 && b.mismatches == 0,
                      "seed " + std::to_string(seed) + ": index == walk on every call (" +
                          std::to_string(a.mismatches + b.mismatches) + " mismatches)");
        const hx::Stats st = reg.stats();
        test::require(st.repairs > 0 && st.rebuilds > 0 && st.rebuilds * 20 < st.queries,
                      "seed " + std::to_string(seed) + ": repairs keep the index (queries=" + std::to_string(st.queries) +
                          " rebuilds=" + std::to_string(st.rebuilds) + ")");
        std::printf("seed %u: calls=%llu partial=%llu queries=%llu rebuilds=%llu repairs=%llu repair_nodes=%llu skipped=%llu used=%zu+%zu longest=%llu\n",
                    seed, static_cast<unsigned long long>(a.checks + b.checks),
                    static_cast<unsigned long long>(a.partials + b.partials),
                    static_cast<unsigned long long>(st.queries), static_cast<unsigned long long>(st.rebuilds),
                    static_cast<unsigned long long>(st.repairs), static_cast<unsigned long long>(st.repair_nodes),
                    static_cast<unsigned long long>(st.skipped_nodes), a.used.size(), b.used.size(),
                    static_cast<unsigned long long>(std::max(a.longest, b.longest)));
        test::require(std::max(a.longest, b.longest) > 2 * hx::FreeList::kBucket, "lists span several buckets");
        total_checks += a.checks + b.checks;
        total_partials += a.partials + b.partials;
    }
    test::require(total_checks > 20000 && total_partials > 100, "coverage: calls and budget stops (" +
                  std::to_string(total_checks) + ", " + std::to_string(total_partials) + ")");

    {  // long fragmented list: the index skips whole buckets; also a header written behind its back
        std::mt19937 rng(99);
        hx::Registry reg;
        Sim s{m, kHeapObj, reg, fit, addr, rng};
        // 3000 free nodes of 32 bytes spaced by used gaps, one large node at the end
        uint32_t at = kArena, pv = 0;
        s.set_head(at);
        for (int i = 0; i < 3000; ++i) {
            const uint32_t nx = at + 0x30 + 0x40;
            s.hdr(at, 0x20, pv, i == 2999 ? 0 : nx);
            pv = at;
            at = nx;
        }
        CPUContext cpu{};
        cpu.gpr[27] = s.head();
        cpu.gpr[29] = 0x100;
        cpu.gpr[28] = kHeapObj;
        const auto ix0 = reg.run(fit, cpu, m, kFitHook, uint64_t{1} << 40, kHeapObj, 0x14);
        const auto w0 = leaf::run(fit, cpu, m, kFitHook, uint64_t{1} << 40);
        test::require(ix0 && hx::same(*ix0, w0) && w0.pc == fit.exit_b && w0.count == 6 * 3000, "long list: end");
        for (const uint64_t lim : {1ull, 5ull, 6ull, 7ull, 383ull, 384ull, 385ull, 6000ull, 17999ull}) {
            const auto ix = reg.run(fit, cpu, m, kFitHook, lim, kHeapObj, 0x14);
            const auto w = leaf::run(fit, cpu, m, kFitHook, lim);
            test::require(ix && hx::same(*ix, w), "long list budget " + std::to_string(lim));
        }
        // node 2000 grows (as if merged) without a walk naming it: the index is stale -> caught
        m.write32(kArena + 2000 * 0x70 + 4, 0x200, 0);
        const auto ix = reg.run(fit, cpu, m, kFitHook, uint64_t{1} << 40, kHeapObj, 0x14);
        const auto w = leaf::run(fit, cpu, m, kFitHook, uint64_t{1} << 40);
        test::require(w.pc == fit.exit_a && w.gpr[27] == kArena + 2000 * 0x70, "walk finds the changed node");
        test::require(!ix || !hx::same(*ix, w), "verify catches a header changed outside the heap functions");
        reg.invalidate_all();
        const auto ix2 = reg.run(fit, cpu, m, kFitHook, uint64_t{1} << 40, kHeapObj, 0x14);
        test::require(ix2 && hx::same(*ix2, w), "after invalidation the rebuilt index agrees");
        // unordered chain: no index (plain walk)
        m.write32(kArena + 10 * 0x70 + 0xC, kArena, 0);  // node 10 -> node 0: a cycle
        reg.invalidate_all();
        test::require(!reg.run(fit, cpu, m, kFitHook, uint64_t{1} << 40, kHeapObj, 0x14), "cyclic list declines");
    }
    std::printf("heap_index_test ok\n");
    return 0;
}
