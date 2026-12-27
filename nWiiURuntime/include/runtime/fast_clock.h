#pragma once

// nxcapdiet: a raw tick clock for hot timing reads (fablecapture item 4).
//
// steady_clock::now() on the Switch is newlib's clock_gettime: a call chain that
// ends in the same counter read (cntpct_el0, 19.2 MHz, no IPC) plus a division;
// 2.45 % of the main thread at the play-stack level is clock reads. ticks() is
// that counter read alone; tick_ns() scales it (Switch: ticks * 625 / 12, exact
// for 19.2 MHz). Other AArch64 hosts read cntvct_el0 with the frequency from
// cntfrq_el0; anything else falls back to steady_clock.
//
// Used first by the NWIIU_NX_DL_FASTLANE=profile sampler; callers that switch
// their steady_clock reads over do it behind a word.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::fastclock {

#if defined(__aarch64__) && (defined(NWIIU_PLATFORM_SWITCH) || defined(__APPLE__) || defined(__linux__))
inline constexpr bool kRaw = true;
inline uint64_t ticks() {
    uint64_t v;
#if defined(NWIIU_PLATFORM_SWITCH)
    asm volatile("mrs %0, cntpct_el0" : "=r"(v));  // what libnx armGetSystemTick reads
#else
    asm volatile("mrs %0, cntvct_el0" : "=r"(v));  // EL0-readable on macOS / Linux
#endif
    return v;
}
inline uint64_t frequency() {
    uint64_t f;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f;
}
#else
inline constexpr bool kRaw = false;
inline uint64_t ticks() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}
inline uint64_t frequency() { return 1000000000ull; }
#endif

// Ticks at frequency f -> nanoseconds (exact at 19.2 MHz, 24 MHz and 1 GHz; others via 128-bit math).
inline uint64_t scale_ns(uint64_t t, uint64_t f) {
    if (f == 19200000ull) return t / 12 * 625 + t % 12 * 625 / 12;  // Switch
    if (f == 24000000ull) return t / 3 * 125 + t % 3 * 125 / 3;
    if (f == 1000000000ull || f == 0) return t;
    return static_cast<uint64_t>(static_cast<unsigned __int128>(t) * 1000000000ull / f);
}
inline uint64_t tick_ns(uint64_t t) {
    static const uint64_t f = frequency();
    return scale_ns(t, f);
}

inline uint64_t steady_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

// NWIIU_NX_FAST_CLOCK=1 (default off): the runtime's hot monotonic reads (gate hand-off, idle spin,
// sched_phase, thr_census) take the raw tick instead of steady_clock. The tick is put on steady_clock's
// base with one offset measured at the first read (on the Switch both read cntpct_el0, so the offset is
// ~0; macOS's steady_clock has another base). Deltas and deadlines between these reads are what the
// callers use; the offset keeps absolute values comparable with steady_clock too.
struct State {
    std::atomic<int> mode{-1};  // -1 = not read yet, 0 = off, 1 = on
    std::atomic<int> init{0};   // first reader publishes the offset, then the mode
    std::atomic<int64_t> offset{0};
};
inline State& state() {
    static State s;
    return s;
}
inline int64_t measure_offset() {
    return static_cast<int64_t>(steady_ns()) - static_cast<int64_t>(tick_ns(ticks()));
}
// tests (and the first reader): offset, then mode (one writer at a time; readers see the offset first)
inline void set_mode(bool on) {
    state().offset.store(measure_offset(), std::memory_order_relaxed);
    state().mode.store(on ? 1 : 0, std::memory_order_release);
}
inline bool on() {
    int m = state().mode.load(std::memory_order_acquire);
    if (m < 0) [[unlikely]] {
        if (state().init.exchange(1, std::memory_order_acq_rel) == 0) {
            const char* v = std::getenv("NWIIU_NX_FAST_CLOCK");
            set_mode(v != nullptr && std::strcmp(v, "1") == 0);
        }
        while ((m = state().mode.load(std::memory_order_acquire)) < 0) {
        }
    }
    return m == 1;
}
// "nxclk:" boot line value: fast - steady right now (|delta| < 1000 ns expected)
inline int64_t delta_ns() {
    const int64_t a = static_cast<int64_t>(steady_ns());
    const int64_t b = static_cast<int64_t>(tick_ns(ticks())) + state().offset.load(std::memory_order_relaxed);
    return b - a;
}
// steady_clock nanoseconds, or with the word the raw tick on the same base
inline uint64_t mono_ns() {
    if (on()) return static_cast<uint64_t>(static_cast<int64_t>(tick_ns(ticks())) +
                                           state().offset.load(std::memory_order_relaxed));
    return steady_ns();
}

}  // namespace nwii::runtime::fastclock
