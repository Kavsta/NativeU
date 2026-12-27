#pragma once
// nxcount: always-on, nearly free executor counters for the bench CSV (platform/switch nx/bench.h).
//  - dispatch arrivals by cause (how the guest pc reached a native block / import): blr (pc == lr), bctr (pc == ctr),
//    direct (anything else: b/bl/bc into another block or shard), import, plus the dispatcher's own exits:
//    slice_end (budget reached), nofit (next block does not fit the slice: the interpreter slice tail), other.
//    A cause is a proxy: pc == lr is a blr return, pc == ctr is bctr/bctrl; a direct branch to an address equal to
//    lr/ctr would be counted there (rare).
//  - guest instructions per guest thread (key = guest thread address), published once per slice.
// Hot path: increments of a thread_local array; one relaxed fetch_add per cause per slice (CountFlush).
#include "runtime/fast_tls.h"  // nxswhd49
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace nwii::runtime::execcount {

enum Exit : unsigned { kBlr, kBctr, kDirect, kImport, kSliceEnd, kNoFit, kOther, kExitCount };

inline const char* exit_name(unsigned e) {
    static const char* const n[] = {"blr", "bctr", "direct", "import", "slice_end", "nofit", "other"};
    return e < kExitCount ? n[e] : "?";
}

// Cause of an arrival at a native block (call before dispatching it).
inline Exit classify_arrival(uint32_t pc, uint32_t lr, uint32_t ctr) {
    if (pc == lr) return kBlr;
    if (pc == ctr) return kBctr;
    return kDirect;
}

struct Local {
    std::array<uint64_t, kExitCount> exits{};
    // nxctxkeep: lean-loop arrivals with room in the slice but a published endpoint already passed (chaining off).
    uint64_t stale{};
    // nxswhd49 NWIIU_NX_SLICE_BATCH: slice totals not yet published (flush_slice_batched).
    uint32_t slices{};
    uint32_t pend_thread{};
    uint64_t pend_instr{}, pend_interp{}, pend_disp{}, pend_fall{};
    std::atomic<uint64_t>* disp_sink{};
    std::atomic<uint64_t>* fall_sink{};
};

// nxswhd49 (swhd row 10) NWIIU_NX_FAST_TLS2=1: local() through a libnx user TLS slot (fast_tls.h: mrs + load, no
// `bl __aarch64_read_tp`; HW census: run_slice's CountFlush + lean_dispatch ~5k calls/f on main). -1 = thread_local.
inline std::atomic<int>& fast_slot() {
    static std::atomic<int> s{-1};
    return s;
}
inline bool enable_fast_slot() {
    if (fast_slot().load(std::memory_order_relaxed) >= 0) return true;
    const int s = fasttls::alloc();
    if (s < 0) return false;
    fast_slot().store(s, std::memory_order_relaxed);
    return true;
}
inline Local& local_tls() {
    static thread_local Local l;
    return l;
}
[[gnu::noinline]] inline Local& claim_fast(int s) {
    Local* l = &local_tls();  // one TLS read per thread; the address is stable for the thread's life
    fasttls::set(s, l);
    return *l;
}
[[gnu::always_inline]] inline Local& local() {
    const int s = fast_slot().load(std::memory_order_relaxed);
    if (s >= 0) {
        if (void* p = fasttls::get(s)) return *static_cast<Local*>(p);
        return claim_fast(s);
    }
    return local_tls();
}

// Per-guest-thread instruction totals. Fixed open table, lock free; anonymous and overflow counts have dedicated buckets.
class ThreadInstr {
public:
    static constexpr size_t kSlots = 24;
    void add(uint32_t thread, uint64_t n) {
        if (n == 0) return;
        if (thread == 0) {
            anonymous_.fetch_add(n, std::memory_order_relaxed);
            return;
        }
        for (size_t i = 0; i < kSlots; ++i) {
            uint32_t cur = key_[i].load(std::memory_order_relaxed);
            if (cur == 0) {
                uint32_t expect = 0;
                if (!key_[i].compare_exchange_strong(expect, thread, std::memory_order_relaxed)) cur = expect;
                else cur = thread;
            }
            if (cur == thread) {
                ins_[i].fetch_add(n, std::memory_order_relaxed);
                cum_[i].fetch_add(n, std::memory_order_relaxed);
                return;
            }
        }
        overflow_.fetch_add(n, std::memory_order_relaxed);
    }
    // Instructions of one thread since start (take() does not reset this; nxbench reads it at scene boundaries).
    uint64_t total(uint32_t thread) const {
        for (size_t i = 0; i < kSlots; ++i)
            if (key_[i].load(std::memory_order_relaxed) == thread) return cum_[i].load(std::memory_order_relaxed);
        return 0;
    }
    // Totals since the last take(), largest first (thread, instructions); resets.
    std::vector<std::pair<uint32_t, uint64_t>> take() {
        std::vector<std::pair<uint32_t, uint64_t>> v;
        for (size_t i = 0; i < kSlots; ++i) {
            const uint64_t n = ins_[i].exchange(0, std::memory_order_relaxed);
            if (n != 0) v.emplace_back(key_[i].load(std::memory_order_relaxed), n);
        }
        if (auto n = anonymous_.exchange(0, std::memory_order_relaxed)) v.emplace_back(0, n);
        // 0xffffffff is not an aligned OSThread address.
        if (auto n = overflow_.exchange(0, std::memory_order_relaxed)) v.emplace_back(UINT32_MAX, n);
        for (size_t a = 1; a < v.size(); ++a)
            for (size_t b = a; b > 0 && v[b].second > v[b - 1].second; --b) std::swap(v[b], v[b - 1]);
        return v;
    }

private:
    std::atomic<uint64_t> anonymous_{}, overflow_{};
    std::array<std::atomic<uint32_t>, kSlots> key_{};
    std::array<std::atomic<uint64_t>, kSlots> ins_{}, cum_{};
};

struct Global {
    std::array<std::atomic<uint64_t>, kExitCount> exits{};
    std::atomic<uint64_t> interp_steps{};
    std::atomic<uint64_t> stale{};  // nxctxkeep
    ThreadInstr threads;
};
inline Global& global() {
    static Global g;
    return g;
}

inline void flush_local(Local& l, uint32_t thread, uint64_t instructions, uint64_t interp_steps) {
    Global& g = global();
    for (unsigned i = 0; i < kExitCount; ++i) {
        if (l.exits[i] != 0) {
            g.exits[i].fetch_add(l.exits[i], std::memory_order_relaxed);
            l.exits[i] = 0;
        }
    }
    if (l.stale != 0) {
        g.stale.fetch_add(l.stale, std::memory_order_relaxed);
        l.stale = 0;
    }
    if (interp_steps != 0) g.interp_steps.fetch_add(interp_steps, std::memory_order_relaxed);
    g.threads.add(thread, instructions);
}
// Publishes this thread's slice-local counts.
inline void flush_slice(uint32_t thread, uint64_t instructions, uint64_t interp_steps) {
    flush_local(local(), thread, instructions, interp_steps);
}

// nxswhd49 (swhd row 10: "one shared counter = 10 % of main") NWIIU_NX_SLICE_BATCH=1: every run_slice end did up to
// ~12 relaxed RMWs on cache lines all guest workers share (Executor dispatch / fallback, 7 exit causes, stale,
// interp, the per-guest-thread instruction table). With the word the slice adds into plain per-thread fields and
// publishes once every kBatchSlices slices or when the guest thread changes (instructions are keyed by thread).
// Readers (bench CSV, beat lines) then lag by at most kBatchSlices slices of one worker. Off = flush_slice.
inline constexpr uint32_t kBatchSlices = 64;
inline std::atomic<bool>& batch_on() {
    static std::atomic<bool> on{false};
    return on;
}
struct BatchStats {
    std::atomic<uint64_t> publishes{};
};
inline BatchStats& batch_stats() {
    static BatchStats b;
    return b;
}
inline void publish_pending(Local& l) {
    if (l.disp_sink != nullptr && l.pend_disp != 0) l.disp_sink->fetch_add(l.pend_disp, std::memory_order_relaxed);
    if (l.fall_sink != nullptr && l.pend_fall != 0) l.fall_sink->fetch_add(l.pend_fall, std::memory_order_relaxed);
    flush_local(l, l.pend_thread, l.pend_instr, l.pend_interp);
    l.pend_disp = l.pend_fall = l.pend_instr = l.pend_interp = 0;
    l.slices = 0;
    batch_stats().publishes.fetch_add(1, std::memory_order_relaxed);
}
inline void flush_slice_batched(std::atomic<uint64_t>& disp_sink, std::atomic<uint64_t>& fall_sink, uint64_t dispatches,
                                uint64_t fallbacks, uint32_t thread, uint64_t instructions, uint64_t interp_steps) {
    Local& l = local();
    if ((l.slices != 0 && thread != l.pend_thread) || (l.disp_sink != nullptr && l.disp_sink != &disp_sink))
        publish_pending(l);
    l.disp_sink = &disp_sink;
    l.fall_sink = &fall_sink;
    l.pend_thread = thread;
    l.pend_disp += dispatches;
    l.pend_fall += fallbacks;
    l.pend_instr += instructions;
    l.pend_interp += interp_steps;
    if (++l.slices >= kBatchSlices) publish_pending(l);
}

}  // namespace nwii::runtime::execcount
