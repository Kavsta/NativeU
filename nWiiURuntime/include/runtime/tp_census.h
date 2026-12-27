#pragma once

// nxswhd49 (2026-12-26, swhd row 10): NWIIU_NX_TP_CENSUS=1 counts `thread_local` reads per thread role.
//
// devkitA64 builds with -mtp=soft, so every C++ thread_local access is a call: `bl __aarch64_read_tp`. The Switch
// link wraps that symbol (platform/switch/src/nx_tp_wrap.cpp, -Wl,--wrap=__aarch64_read_tp). With the word off the
// wrapper is one global load + branch, then the real libnx routine. With the word on, a thread that announced its
// census role (thrcensus::set_role) owns a Block through a libnx user TLS slot (fast_tls.h); the wrapper adds 1 to
// Block::calls (plain add: one writer per thread, roles with several threads share a block and may lose a count)
// and every 64th call hands its return address to sample(), which keeps a small open-addressed LR histogram.
//
// Report (render thread, every 300 swaps, with the "thr:" line): calls per frame per role plus the top return
// addresses of main, render and cafe0 as signed offsets from nwii_tpc_sample (symbol = nm address of
// nwii_tpc_sample + offset on the matching ELF). Counts are calls, not time: they are the same on Ryujinx and HW.
//
// Pure C++ (no libnx): the host tests drive add()/sample()/line() with synthetic return addresses.

#include "runtime/fast_tls.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::runtime::tpcensus {

inline constexpr uint32_t kRoles = 6;       // = thrcensus kRoles (none, main, render, cafe0, audio, pool)
inline constexpr uint32_t kSampleMask = 63;  // one return address in 64 calls
inline constexpr uint32_t kSlots = 256;      // LR histogram per role (open addressing, overflow counted)

struct Block {
    uint64_t calls;       // offset 0: the wrapper's plain counter (asm relies on it)
    uint64_t overflow;    // samples that found no free histogram slot
    uint64_t lr[kSlots];  // 0 = free
    uint32_t n[kSlots];
};

inline std::array<Block, kRoles>& blocks() {
    static std::array<Block, kRoles> b{};
    return b;
}

#if defined(__SWITCH__)
// Byte offset of this census's TLS slot from tpidrro_el0 (0 = census off). Read by the wrapper (nx_tp_wrap.cpp).
extern "C" uint64_t nwii_tpc_off;
extern "C" void nwii_tpc_sample(Block* b, uint64_t lr);  // the wrapper's 1-in-64 path
#endif
inline int g_slot = -1;

// The wrapper's every-64th-call path calls sample() through nx_tp_wrap.cpp (general registers only, no TLS).
inline void sample(Block* b, uint64_t lr) {
    uint32_t h = static_cast<uint32_t>((lr >> 2) * 0x9E3779B1u) & (kSlots - 1);
    for (uint32_t probe = 0; probe < 8; ++probe, h = (h + 1) & (kSlots - 1)) {
        if (b->lr[h] == lr) {
            ++b->n[h];
            return;
        }
        if (b->lr[h] == 0) {
            b->lr[h] = lr;
            b->n[h] = 1;
            return;
        }
    }
    ++b->overflow;
}

// The wrapper's counting step in C (host tests; the Switch wrapper does the same in asm).
inline void add(Block* b, uint64_t lr) {
    const uint64_t c = ++b->calls;
    if ((c & kSampleMask) == 0) sample(b, lr);
}

inline bool flag_from(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// Boot (before the guest threads start): allocate the slot and arm the wrapper. False = off or no slot.
inline bool enable(bool on) {
    if (!on || g_slot >= 0) return g_slot >= 0;
    const int s = fasttls::alloc();
    if (s < 0) return false;
    g_slot = s;
#if defined(__SWITCH__)
    __atomic_store_n(&nwii_tpc_off, uint64_t(fasttls::kSlotsOffset + 8u * uint32_t(s)), __ATOMIC_RELEASE);
#endif
    return true;
}
inline bool on() { return g_slot >= 0; }

// The calling thread counts into its role's block from now on (thrcensus::set_role).
inline void attach(uint32_t role) {
    if (g_slot < 0 || role >= kRoles) return;
    fasttls::set(g_slot, &blocks()[role]);
}
// Block of the calling thread (host tests: what the wrapper would count into).
inline Block* current() { return g_slot < 0 ? nullptr : static_cast<Block*>(fasttls::get(g_slot)); }

struct Snapshot {
    std::array<uint64_t, kRoles> calls{};
};
inline Snapshot snapshot() {
    Snapshot s;
    for (uint32_t r = 0; r < kRoles; ++r) s.calls[r] = __atomic_load_n(&blocks()[r].calls, __ATOMIC_RELAXED);
    return s;
}

// Top `k` sampled return addresses of a role as "+off:n" (off = lr - base, hex), heaviest first; clears the
// histogram (writers race with the clear: a sample may be lost or land in a cleared slot, stats only).
inline std::string top(uint32_t role, uint64_t base, uint32_t k) {
    Block& b = blocks()[role];
    std::string out;
    bool used[kSlots] = {};
    for (uint32_t i = 0; i < k; ++i) {
        uint32_t best = kSlots;
        for (uint32_t j = 0; j < kSlots; ++j)
            if (!used[j] && b.lr[j] != 0 && (best == kSlots || b.n[j] > b.n[best])) best = j;
        if (best == kSlots) break;
        used[best] = true;
        char buf[48];
        const bool neg = b.lr[best] < base;
        std::snprintf(buf, sizeof buf, "%s%c%llx:%u", out.empty() ? "" : ",", neg ? '-' : '+',
                      static_cast<unsigned long long>(neg ? base - b.lr[best] : b.lr[best] - base), b.n[best]);
        out += buf;
    }
    for (uint32_t j = 0; j < kSlots; ++j) {
        b.lr[j] = 0;
        b.n[j] = 0;
    }
    return out.empty() ? "-" : out;
}

// "nxtp: swap=N main=calls/f render=.. cafe0=.. audio=.. pool=.. other=.. ovf=n top_main=.. top_render=.."
inline std::string line(uint64_t swap, uint64_t frames, const Snapshot& now, const Snapshot& prev, uint64_t base) {
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    const auto pf = [&](uint32_t r) { return static_cast<double>(now.calls[r] - prev.calls[r]) / f; };
    uint64_t ovf = 0;
    for (const auto& b : blocks()) ovf += b.overflow;
    char buf[256];
    std::snprintf(buf, sizeof buf, "nxtp: swap=%llu main=%.0f render=%.0f cafe0=%.0f audio=%.0f pool=%.0f other=%.0f ovf=%llu",
                  static_cast<unsigned long long>(swap), pf(1), pf(2), pf(3), pf(4), pf(5), pf(0),
                  static_cast<unsigned long long>(ovf));
    std::string out = buf;
    out += " top_main=" + top(1, base, 8);
    out += " top_render=" + top(2, base, 6);
    out += " top_cafe0=" + top(3, base, 4);
    return out;
}

}  // namespace nwii::runtime::tpcensus
