// nxaudio (2026-12-23): host time spent in the AX mix path (CafeRuntime::prepare_audio_frame = decode / bus mix /
// final-mix upsample, and capture_audio_frame = the host copy into the output queue), always on (two clock reads per
// AX frame). The Switch beat logs it as ms per swap, so a console run reports what sound costs on the guest thread.
// The guest's own AX callbacks are guest instructions (bench Minstr), not counted here.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace nwii::runtime::audiocost {

struct Totals {
    uint64_t ns{};
    uint64_t calls{};
};

inline std::atomic<uint64_t>& ns_counter() {
    static std::atomic<uint64_t> v{0};
    return v;
}
inline std::atomic<uint64_t>& call_counter() {
    static std::atomic<uint64_t> v{0};
    return v;
}
inline void add(uint64_t ns) {
    ns_counter().fetch_add(ns, std::memory_order_relaxed);
    call_counter().fetch_add(1, std::memory_order_relaxed);
}
inline Totals read() { return {ns_counter().load(std::memory_order_relaxed), call_counter().load(std::memory_order_relaxed)}; }

// Times one mix-path call (RAII).
class Scope {
public:
    Scope() : t0_(std::chrono::steady_clock::now()) {}
    ~Scope() {
        add(static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0_).count()));
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    std::chrono::steady_clock::time_point t0_;
};

// Per-swap figures between two reads (pure; tests/audio_cost_test.cpp).
struct Rate {
    double ms_per_swap{};
    double calls_per_swap{};
    double us_per_call{};
};
inline Rate rate(Totals before, Totals after, uint64_t swaps) {
    Rate r;
    const uint64_t ns = after.ns >= before.ns ? after.ns - before.ns : 0;
    const uint64_t calls = after.calls >= before.calls ? after.calls - before.calls : 0;
    if (swaps != 0) {
        r.ms_per_swap = static_cast<double>(ns) / 1e6 / static_cast<double>(swaps);
        r.calls_per_swap = static_cast<double>(calls) / static_cast<double>(swaps);
    }
    if (calls != 0) r.us_per_call = static_cast<double>(ns) / 1e3 / static_cast<double>(calls);
    return r;
}

}  // namespace nwii::runtime::audiocost
