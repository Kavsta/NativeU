#pragma once
// nxcount: always-on, nearly free executor counters for the bench CSV (platform/switch nx/bench.h).
//  - dispatch arrivals by cause (how the guest pc reached a native block / import): blr (pc == lr), bctr (pc == ctr),
//    direct (anything else: b/bl/bc into another block or shard), import, plus the dispatcher's own exits:
//    slice_end (budget reached), nofit (next block does not fit the slice: the interpreter slice tail), other.
//    A cause is a proxy: pc == lr is a blr return, pc == ctr is bctr/bctrl; a direct branch to an address equal to
//    lr/ctr would be counted there (rare).
//  - guest instructions per guest thread (key = guest thread address), published once per slice.
// Hot path: increments of a thread_local array; one relaxed fetch_add per cause per slice (CountFlush).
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
};
inline Local& local() {
    static thread_local Local l;
    return l;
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
                return;
            }
        }
        overflow_.fetch_add(n, std::memory_order_relaxed);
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
    std::array<std::atomic<uint64_t>, kSlots> ins_{};
};

struct Global {
    std::array<std::atomic<uint64_t>, kExitCount> exits{};
    std::atomic<uint64_t> interp_steps{};
    ThreadInstr threads;
};
inline Global& global() {
    static Global g;
    return g;
}

// Publishes this thread's slice-local counts.
inline void flush_slice(uint32_t thread, uint64_t instructions, uint64_t interp_steps) {
    Global& g = global();
    Local& l = local();
    for (unsigned i = 0; i < kExitCount; ++i) {
        if (l.exits[i] != 0) {
            g.exits[i].fetch_add(l.exits[i], std::memory_order_relaxed);
            l.exits[i] = 0;
        }
    }
    if (interp_steps != 0) g.interp_steps.fetch_add(interp_steps, std::memory_order_relaxed);
    g.threads.add(thread, instructions);
}

}  // namespace nwii::runtime::execcount
