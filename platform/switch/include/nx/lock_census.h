// nxgate (2026-12-23) NWIIU_NX_LOCK_CENSUS=1: malloc-lock census, pure logic (no libnx; unit tested on the host).
// The Switch side (src/nx_lock_census.cpp) wraps newlib's __malloc_lock (-Wl,--wrap=__malloc_lock): every malloc,
// free, realloc and memalign takes that one recursive lock. Per thread role it counts calls, "contended" calls
// (the lock call took longer than kContendedTicks: an uncontended recursive lock is well under 1 us), and the time
// spent in contended calls. operator new also records its caller (return address) per role in CallerTable, so the
// top allocation sites per frame can be symbolised offline (offsets from __start__, nxsym / addr2line on the .elf).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::nx::lockcensus {

enum Role : uint8_t { kOther = 0, kGuest = 1, kCafe = 2, kRender = 3, kPool = 4, kAudio = 5, kLoader = 6, kRoles = 7 };
inline const char* role_name(uint8_t r) {
    static constexpr const char* names[kRoles] = {"other", "guest", "cafe", "render", "pool", "audio", "loader"};
    return r < kRoles ? names[r] : "?";
}

// 19.2 MHz system counter: 2 us.
inline constexpr uint64_t kContendedTicks = 38;
inline constexpr double kTicksPerMs = 19200.0;

struct RoleCounters {
    std::atomic<uint64_t> calls{}, contended{}, contended_ticks{}, news{};
};

// Lock-free caller histogram: open addressing on (role << 56 | caller). Insert = CAS of an empty key; count =
// atomic add. A full table counts into `overflow`. take_top() reads and clears the counts (keys stay, so the
// steady-state path is one probe + one atomic add).
template <size_t N>
class CallerTable {
    static_assert((N & (N - 1)) == 0, "N must be a power of two");

public:
    void add(uintptr_t caller, uint8_t role) {
        const uint64_t key = (uint64_t{role} << 56) | (static_cast<uint64_t>(caller) & 0x00FFFFFFFFFFFFFFull);
        if (key == 0) return;
        size_t i = static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 40) & (N - 1);
        for (size_t n = 0; n < 16; ++n, i = (i + 1) & (N - 1)) {
            uint64_t k = keys_[i].load(std::memory_order_relaxed);
            if (k == 0) {
                uint64_t expected = 0;
                if (keys_[i].compare_exchange_strong(expected, key, std::memory_order_relaxed)) k = key;
                else k = expected;
            }
            if (k == key) {
                counts_[i].fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
        overflow_.fetch_add(1, std::memory_order_relaxed);
    }
    struct Entry {
        uintptr_t caller;
        uint8_t role;
        uint64_t n;
    };
    // Top k by count since the last call (counts cleared), descending.
    size_t take_top(Entry* out, size_t k) {
        size_t filled = 0;
        for (size_t i = 0; i < N; ++i) {
            const uint64_t n = counts_[i].exchange(0, std::memory_order_relaxed);
            if (n == 0) continue;
            const uint64_t key = keys_[i].load(std::memory_order_relaxed);
            const Entry e{static_cast<uintptr_t>(key & 0x00FFFFFFFFFFFFFFull), static_cast<uint8_t>(key >> 56), n};
            size_t at = filled < k ? filled : k;
            while (at > 0 && out[at - 1].n < e.n) {
                if (at < k) out[at] = out[at - 1];
                --at;
            }
            if (at < k) {
                out[at] = e;
                if (filled < k) ++filled;
            }
        }
        return filled;
    }
    uint64_t take_overflow() { return overflow_.exchange(0, std::memory_order_relaxed); }

private:
    std::array<std::atomic<uint64_t>, N> keys_{};
    std::array<std::atomic<uint64_t>, N> counts_{};
    std::atomic<uint64_t> overflow_{};
};

// " malloc=<role>:<calls/f>/<contended/f>/<ms/f>,... new_top=+<off>:<role>:<n/f>,..." (roles with no calls omitted).
template <size_t N>
std::string format_line(std::array<RoleCounters, kRoles>& roles, CallerTable<N>& callers, uint64_t frames,
                        uintptr_t base, size_t top_k = 10) {
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string out = " malloc=";
    char buf[96];
    bool any = false;
    for (uint8_t r = 0; r < kRoles; ++r) {
        const uint64_t c = roles[r].calls.exchange(0), k = roles[r].contended.exchange(0);
        const uint64_t t = roles[r].contended_ticks.exchange(0), nw = roles[r].news.exchange(0);
        if (c == 0 && nw == 0) continue;
        std::snprintf(buf, sizeof buf, "%s%s:%.0f/%.1f/%.3f/new%.0f", any ? "," : "", role_name(r), c / f, k / f,
                      t / kTicksPerMs / f, nw / f);
        out += buf;
        any = true;
    }
    if (!any) out += "-";
    typename CallerTable<N>::Entry top[16]{};
    const size_t n = callers.take_top(top, top_k < 16 ? top_k : 16);
    out += " new_top=";
    for (size_t i = 0; i < n; ++i) {
        const uintptr_t off = top[i].caller - base;
        std::snprintf(buf, sizeof buf, "%s+0x%llx:%s:%.1f", i ? "," : "", static_cast<unsigned long long>(off),
                      role_name(top[i].role), top[i].n / f);
        out += buf;
    }
    if (n == 0) out += "-";
    if (const uint64_t o = callers.take_overflow()) {
        std::snprintf(buf, sizeof buf, " new_overflow=%llu", static_cast<unsigned long long>(o));
        out += buf;
    }
    return out;
}

}  // namespace nwii::nx::lockcensus
