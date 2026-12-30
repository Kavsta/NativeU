// SPDX-License-Identifier: MPL-2.0
// (heapidx) Run-time side of the gf_heap_* native rows (tools/recomp/nativelib.py): the words, one index per heap
// (yexp_heapidx.h), a lock, the statistics and the exit line. No libnx and no runtime.h: the equivalence check
// (tools/recomp/check_heapidx.py) links this file with the game's translation.
//
// Words (read at the first call of a row, i.e. after the env file):
//   YEXP_HEAPIDX=1         use the index (default off: the rows call the game's own code, kept as f_X_game)
//   YEXP_HEAPIDX_STATS=1   count frees / allocs, the game's walk steps (from the index positions), list lengths, and
//                          the worst 16 ms window: "[heapidx] ..." at the exit
//   YEXP_HEAPIDX_VERIFY=1  after every indexed operation compare the whole array with the guest list (slow; a
//                          difference is counted and the array rebuilt); with _ALLOC=1 also every indexed alloc's
//                          block with the game's walk over the guest list before it is used
//   YEXP_HEAPIDX_ALLOC=1   (yoshispikes2, needs YEXP_HEAPIDX=1; default off) the alloc's first-fit walk from the index
//                          (heapidx::alloc_op); off: the game's alloc code, then the index update as before
// The native free takes the lock only around host work (no guest code runs under it: a guest thread may yield its
// emulated core at any function entry).
#include "yexp_heapidx.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace {

constexpr int kMaxHeaps = 64;
heapidx::Index g_tab[kMaxHeaps];
int g_max_heaps = kMaxHeaps;
int g_last = -1;
std::mutex g_lock;
bool g_stats, g_verify, g_alloc;
uint64_t g_no_slot, g_verify_bad, g_alloc_verify_bad;
// worst window: steps (free + alloc walk) and operations inside one 16 ms window
uint64_t g_win_start_us, g_win_steps, g_win_ops, g_worst_steps, g_worst_ops;

// a short spin on try_lock, then the kernel (threads.cpp lock_spin): guest threads run at different host priorities, a pure
// spin of a higher-priority waiter on the holder's core could keep the holder from running (review 12-29); a rebuild holds
// the lock for a whole list walk
struct Guard {
    Guard() {
        for (int i = 0; i < 128; i++) {
            if (g_lock.try_lock()) return;
#if defined(__aarch64__)
            __asm__ __volatile__("yield");
#endif
        }
        g_lock.lock();
    }
    ~Guard() { g_lock.unlock(); }
};

heapidx::Index* slot(uint32_t heap, bool create) {
    if (g_last >= 0 && g_tab[g_last].heap == heap && g_tab[g_last].state != heapidx::kUnused) return &g_tab[g_last];
    int free_i = -1;
    for (int i = 0; i < g_max_heaps; i++) {
        if (g_tab[i].state == heapidx::kUnused) { if (free_i < 0) free_i = i; continue; }
        if (g_tab[i].heap == heap) { g_last = i; return &g_tab[i]; }
    }
    if (!create) return nullptr;
    if (free_i < 0) { g_no_slot++; return nullptr; }
    heapidx::Index& ix = g_tab[free_i];
    ix.heap = heap;
    ix.state = heapidx::kStale;  // built from the list at this first free
    ix.n = 0;
    ix.retry = 0;
    ix.st = heapidx::Stats{};
    g_last = free_i;
    return &ix;
}

void window(uint64_t steps) {
    const uint64_t now = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - g_win_start_us > 16000) {
        g_win_start_us = now;
        g_win_steps = g_win_ops = 0;
    }
    g_win_steps += steps;
    g_win_ops++;
    if (g_win_steps > g_worst_steps) { g_worst_steps = g_win_steps; g_worst_ops = g_win_ops; }
}

void verify(heapidx::Index* ix) {
    if (ix && ix->state == heapidx::kValid && !heapidx::same_as_list(*ix)) {
        g_verify_bad++;
        ix->state = heapidx::kStale;
    }
}

}  // namespace

extern "C" {
volatile unsigned char yexp_hx_state;  // 0 undecided, 1 on, 2 off

int yexp_hx_decide(void) {
    if (!yexp_hx_state) {
        const char* on = getenv("YEXP_HEAPIDX");
#if defined(YEXP_RELEASE) && YEXP_RELEASE
        // (best1230 release gate) the two diagnostic words (yexp_debug.h kDiagWords) are not read in a player build
        const char* st = nullptr;
        const char* vf = nullptr;
#else
        const char* st = getenv("YEXP_HEAPIDX_STATS");
        const char* vf = getenv("YEXP_HEAPIDX_VERIFY");
#endif
        const char* al = getenv("YEXP_HEAPIDX_ALLOC");
        g_stats = st && st[0] == '1' && !st[1];
        g_verify = vf && vf[0] == '1' && !vf[1];
        g_alloc = al && al[0] == '1' && !al[1];
        __atomic_store_n(&yexp_hx_state, (on && on[0] == '1' && !on[1]) ? 1 : 2, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&yexp_hx_state, __ATOMIC_ACQUIRE) == 1;
}

// the equivalence check and the host test: set the words directly (max_heaps <= 64: a smaller table)
void yexp_hx_test_set(int on, int verify_, int stats, int max_heaps) {
    Guard g;
    for (int i = 0; i < kMaxHeaps; i++) {
        heapidx::release(g_tab[i]);
        g_tab[i] = heapidx::Index{};
    }
    g_last = -1;
    g_max_heaps = max_heaps > 0 && max_heaps <= kMaxHeaps ? max_heaps : kMaxHeaps;
    g_stats = stats;
    g_verify = verify_;
    g_no_slot = g_verify_bad = g_alloc_verify_bad = 0;
    g_alloc = false;
    g_win_start_us = g_win_steps = g_win_ops = g_worst_steps = g_worst_ops = 0;
    yexp_hx_state = on ? 1 : 2;
}

void yexp_hx_free(Cpu* c) {
    Guard g;
    heapidx::Index* ix = slot(c->r[3], true);
    const uint32_t steps = heapidx::free_op(c, ix);
    if (ix) {
        ix->st.frees++;
        ix->st.free_steps += steps;
        if (steps > ix->st.free_max) ix->st.free_max = steps;
    }
    if (g_verify) verify(ix);
    if (g_stats) window(steps);
}

// (yoshispikes2) the equivalence check and the host test: YEXP_HEAPIDX_ALLOC (after yexp_hx_test_set, which turns it off)
void yexp_hx_test_alloc(int on) { g_alloc = on != 0; }

// (yoshispikes2) the alloc row's first step: 1 = done from the index (guest memory and r3 are the game's), 0 = the row
// runs the game's code (then yexp_hx_after_alloc). Off unless YEXP_HEAPIDX_ALLOC=1; a heap is indexed from its first free.
int yexp_hx_alloc(Cpu* c) {
    if (!g_alloc) return 0;
    const uint32_t heap = c->r[3];
    uint32_t zero_at = 0, zero_len = 0;
    {
        Guard g;
        heapidx::Index* ix = slot(heap, false);
        if (!ix) return 0;
        if (ix->state == heapidx::kStale) heapidx::rebuild(*ix);
        if (ix->state != heapidx::kValid) return 0;
        if (!heapidx::heap_same(*ix, 0)) {
            ix->state = heapidx::kStale;
            ix->st.alloc_lost++;
            return 0;
        }
        if (g_verify) {  // the game's walk over the guest list must take the block the array gives
            uint32_t pad = 0;
            const uint32_t i = heapidx::first_fit(*ix, (c->r[4] + 3) & ~3u, c->r[5], pad);
            if (heapidx::walk_fit(c->r[3], (c->r[4] + 3) & ~3u, c->r[5]) != (i < ix->n ? ix->v[i] : 0)) {
                g_alloc_verify_bad++;
                ix->state = heapidx::kStale;
                return 0;
            }
        }
        uint32_t steps = 0;
        if (!heapidx::alloc_op(c, *ix, steps, zero_at, zero_len)) {
            ix->state = heapidx::kStale;
            ix->st.alloc_lost++;
            return 0;
        }
        ix->st.allocs++;
        ix->st.alloc_native++;
        ix->st.alloc_steps += steps;
        if (steps > ix->st.alloc_max) ix->st.alloc_max = steps;
        if (g_verify) verify(ix);
        if (g_stats) window(steps);
    }
    heapidx::alloc_finish(heap, zero_at, zero_len);  // the zero fill outside the lock (review 12-30)
    return 1;
}

void yexp_hx_after_alloc(uint32_t heap, uint32_t p) {
    Guard g;
    heapidx::Index* ix = slot(heap, false);
    if (!ix) return;  // not indexed yet: built at its first free
    const uint32_t steps = heapidx::after_alloc(*ix, p);
    ix->st.allocs++;
    if (g_alloc) ix->st.alloc_game++;
    ix->st.alloc_steps += steps;
    if (steps > ix->st.alloc_max) ix->st.alloc_max = steps;
    if (g_verify) verify(ix);
    if (g_stats) window(steps);
}

// init / clear of a heap: its list is new, the array is rebuilt at the next free
void yexp_hx_drop(uint32_t heap) {
    Guard g;
    heapidx::Index* ix = slot(heap, false);
    if (ix && ix->state != heapidx::kUnused) {
        ix->state = heapidx::kStale;
        ix->st.drops++;
    }
    // (the slot stays: heaps are re-initialised at the same address; 64 slots, then the walk, exact either way)
}

// totals for the tests: [frees, walks (fallbacks), misses, rebuilds, alloc_lost, verify_bad, no_slot, rebases]
void yexp_hx_test_totals(uint64_t* out) {
    Guard g;
    for (int k = 0; k < 8; k++) out[k] = 0;
    for (int i = 0; i < kMaxHeaps; i++) {
        const heapidx::Stats& s = g_tab[i].st;
        out[0] += s.frees; out[1] += s.walks; out[2] += s.misses; out[3] += s.rebuilds; out[4] += s.alloc_lost; out[7] += s.rebases;
    }
    out[5] = g_verify_bad + g_alloc_verify_bad;
    out[6] = g_no_slot;
}

// (yoshispikes2) [allocs done from the index, allocs left to the game's code while the alloc word was on, alloc
// verify differences]
void yexp_hx_test_alloc_totals(uint64_t* out) {
    Guard g;
    out[0] = out[1] = 0;
    for (int i = 0; i < kMaxHeaps; i++) { out[0] += g_tab[i].st.alloc_native; out[1] += g_tab[i].st.alloc_game; }
    out[2] = g_alloc_verify_bad;
}

// the exit line(s) (yexp_nativelib.cpp logs them): one line per heap with frees, the heaviest first (up to 6)
int yexp_hx_report(char* buf, int size) {
    if (size <= 0) return 0;
    buf[0] = 0;
    if (yexp_hx_state != 1) return snprintf(buf, size_t(size), "[heapidx] off (YEXP_HEAPIDX=1 turns it on)");
    Guard g;
    int order[kMaxHeaps], k = 0;
    for (int i = 0; i < kMaxHeaps; i++) if (g_tab[i].state != heapidx::kUnused) order[k++] = i;
    std::sort(order, order + k, [](int a, int b) { return g_tab[a].st.free_steps > g_tab[b].st.free_steps; });
    int n = snprintf(buf, size_t(size), "[heapidx] on, %d heaps, alloc index %s, verify %s (%llu differences, %llu alloc), "
                     "no slot %llu, worst 16 ms window: %llu walk steps in %llu ops%s", k, g_alloc ? "on" : "off",
                     g_verify ? "on" : "off", (unsigned long long)g_verify_bad, (unsigned long long)g_alloc_verify_bad,
                     (unsigned long long)g_no_slot,
                     (unsigned long long)g_worst_steps, (unsigned long long)g_worst_ops, g_stats ? "" : " (stats off)");
    for (int j = 0; j < k && j < 6 && n < size - 1; j++) {
        const heapidx::Index& ix = g_tab[order[j]];
        const heapidx::Stats& s = ix.st;
        n += snprintf(buf + n, size_t(size - n),
                      "\n[heapidx] heap %08X: frees %llu (walk steps avg %.1f max %u), allocs %llu (steps avg %.1f max %u), "
                      "list now %u max %u, rebuilds %llu (%llu nodes), misses %llu, walks %llu, alloc lost %llu, drops %llu, "
                      "count resets followed %llu, allocs from the index %llu / game %llu",
                      ix.heap, (unsigned long long)s.frees, s.frees ? double(s.free_steps) / double(s.frees) : 0.0,
                      s.free_max, (unsigned long long)s.allocs, s.allocs ? double(s.alloc_steps) / double(s.allocs) : 0.0,
                      s.alloc_max, ix.n, s.len_max, (unsigned long long)s.rebuilds, (unsigned long long)s.rebuild_nodes,
                      (unsigned long long)s.misses, (unsigned long long)s.walks, (unsigned long long)s.alloc_lost,
                      (unsigned long long)s.drops, (unsigned long long)s.rebases,
                      (unsigned long long)s.alloc_native, (unsigned long long)s.alloc_game);
    }
    return n;
}
}
