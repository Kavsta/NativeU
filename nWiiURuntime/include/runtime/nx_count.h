#pragma once
// nxcnt (nxm13, research fablemeasure §3): counts of operations whose cost on the A57 the rig cannot show.
// Always compiled, no timers, no word: an increment is one plain per-thread add (single writer per block; relaxed
// atomics only so the reporting thread may read). Reported as one "nxcnt:" line per bench window, values per frame.
// fault_mark_passes / touch_page / validate_slow stay in fault_census.h ("nxfaultc:"), not repeated here.
// Header only: used by the runtime, the Switch shim and the linker wraps (platform/switch/src/nx_count_wrap.cpp).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "runtime/fast_tls.h"

// clang-format off
#define NWII_CNT_LIST(X)                                                                                  \
    /* memory marking */                                                                                  \
    X(vrange_slow) X(cot_true) X(commit_guest) X(commit_b) X(mark_pages) X(attr_atomic)                   \
    /* atomics */                                                                                         \
    X(cas32) X(cas32_fail) X(cas_retry)                                                                   \
    /* kernel (Switch: linker wraps) */                                                                   \
    X(cv_signal_waiter) X(cv_signal_none) X(cv_wait) X(mtx_lock) X(mtx_contended) X(sleep_calls)          \
    X(sleep_ns) X(thread_create) X(thread_exit) X(waitsync)                                               \
    /* spin iterations: time-coupled, never "work" */                                                     \
    X(spin_gate) X(spin_handoff) X(spin_rdv) X(spin_idle) X(spin_relax)                                   \
    /* HLE copies: calls and bytes per function, size classes, under the big gate */                      \
    X(memcpy_n) X(memcpy_b) X(memmove_n) X(memmove_b) X(blockmove_n) X(blockmove_b) X(blockset_n)         \
    X(blockset_b) X(memset_n) X(memset_b) X(dczero_n) X(dczero_b)                                         \
    X(cp_le64) X(cp_le1k) X(cp_le64k) X(cp_gt64k) X(cp_gated_n) X(cp_gated_b)                             \
    /* allocation */                                                                                      \
    X(galloc) X(gfree) X(malloc_n) X(malloc_b) X(free_n) X(arena_refill)                                  \
    /* render CPU */                                                                                      \
    X(pipe_bind) X(pipe_create) X(tex_up_n) X(tex_up_b) X(cmdchunk_b) X(snap_b) X(replay_lists)           \
    X(replay_b) X(replay_cmds)
// clang-format on

namespace nwii::runtime::cnt {

enum Id : unsigned {
#define NWII_CNT_ENUM(n) k_##n,
    NWII_CNT_LIST(NWII_CNT_ENUM)
#undef NWII_CNT_ENUM
    kCount
};

inline const char* name(unsigned id) {
    static constexpr const char* n[] = {
#define NWII_CNT_NAME(x) #x,
        NWII_CNT_LIST(NWII_CNT_NAME)
#undef NWII_CNT_NAME
    };
    return id < kCount ? n[id] : "?";
}

struct alignas(64) Block {
    std::atomic<uint64_t> v[kCount];
};
// One block per host thread, never freed or reset (no allocation: malloc itself is counted). Threads beyond the
// pool share the last block with fetch_add.
inline constexpr unsigned kBlocks = 64;
inline Block g_blocks[kBlocks];
inline std::atomic<unsigned> g_claimed{0};
inline thread_local Block* t_block = nullptr;

inline Block* claim() {
    const unsigned i = g_claimed.fetch_add(1, std::memory_order_relaxed);
    return t_block = &g_blocks[i < kBlocks - 1 ? i : kBlocks - 1];
}

// nxmainrt (runtime/fast_tls.h): the block pointer also in a libnx user TLS slot, read inline (no
// __aarch64_read_tp call: cnt::add runs in __wrap_malloc / __wrap_free / __wrap_mutexLock, thousands of times per
// frame on main). -1 = the thread_local path only (default; hosts until a test enables it).
inline std::atomic<int> g_fast_slot{-1};
// First add on a thread with the slot on: its existing block (counts before the switch stay in it) or a new one.
[[gnu::noinline]] inline Block* claim_fast(int slot) {
    Block* b = t_block != nullptr ? t_block : claim();
    fasttls::set(slot, b);
    return b;
}
// Enable once, from the thread that sets up the wraps (nx_main count_wraps_enable). Idempotent; false = no slot.
inline bool enable_fast_slot() {
    if (g_fast_slot.load(std::memory_order_relaxed) >= 0) return true;
    const int s = fasttls::alloc();
    if (s < 0) return false;
    g_fast_slot.store(s, std::memory_order_relaxed);
    return true;
}
[[gnu::always_inline]] inline Block* block() {
    const int slot = g_fast_slot.load(std::memory_order_relaxed);
    if (slot >= 0) {
        if (Block* b = static_cast<Block*>(fasttls::get(slot))) return b;
        return claim_fast(slot);
    }
    Block* b = t_block;
    return b != nullptr ? b : claim();
}

inline void add(Id id, uint64_t n = 1) {
    Block* b = block();
    if (b == &g_blocks[kBlocks - 1]) {
        b->v[id].fetch_add(n, std::memory_order_relaxed);
        return;
    }
    b->v[id].store(b->v[id].load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}

enum class Copy : uint8_t { memcpy_, memmove_, blockmove, blockset, memset_, dczero };

// One HLE copy / fill call. gated = it holds the big gate (false on the NWIIU_NX_MEM_UNGATED path).
inline void note_copy(Copy which, uint64_t bytes, bool gated) {
    const auto n = static_cast<Id>(k_memcpy_n + 2 * static_cast<unsigned>(which));
    add(n);
    add(static_cast<Id>(n + 1), bytes);
    add(bytes <= 64 ? k_cp_le64 : bytes <= 1024 ? k_cp_le1k : bytes <= 65536 ? k_cp_le64k : k_cp_gt64k);
    if (gated) {
        add(k_cp_gated_n);
        add(k_cp_gated_b, bytes);
    }
}

// Guest heap HLE functions (coreinit MEMAllocFrom* / MEMFreeTo*): kCount = not one.
inline Id heap_id(std::string_view module, std::string_view symbol) {
    if (module != "coreinit") return kCount;
    if (symbol.starts_with("MEMAllocFrom")) return k_galloc;
    if (symbol.starts_with("MEMFreeTo")) return k_gfree;
    return kCount;
}

struct Snapshot {
    std::array<uint64_t, kCount> v{};
};
inline Snapshot snapshot() {
    Snapshot s;
    for (const Block& b : g_blocks)
        for (unsigned i = 0; i < kCount; ++i) s.v[i] += b.v[i].load(std::memory_order_relaxed);
    return s;
}

// "name=value ..." for every counter (zeros too: stable columns), per frame since `last` (updated to now).
inline std::string take_line(Snapshot& last, const Snapshot& now, uint64_t frames) {
    const double f = frames ? static_cast<double>(frames) : 1.0;
    std::string out;
    out.reserve(kCount * 20);
    char b[64];
    for (unsigned i = 0; i < kCount; ++i) {
        std::snprintf(b, sizeof b, "%s%s=%.1f", i ? " " : "", name(i), static_cast<double>(now.v[i] - last.v[i]) / f);
        out += b;
    }
    last = now;
    return out;
}
inline std::string take_line(Snapshot& last, uint64_t frames) { return take_line(last, snapshot(), frames); }

}  // namespace nwii::runtime::cnt
