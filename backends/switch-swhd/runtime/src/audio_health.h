// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p9audio) licence TBD by USER. Host audio health: per-window counters of the output path and the words of the
// audio threads, header-only (no link dependency: audio_out.cpp, platform/audio_out_switch.cpp, hle/ax.cpp write it,
// yexp/yexp_stats.cpp reads it). Pure; host-tested by tools/swhdbase/test_audio_health.cpp.
//
// Why (yexpaudio 2026-12-29): the USER heard jittery audio on the Switch title and world map. The output path holds
// ~30 ms (ring WWHD_AUDIO_LATENCY_MS 20 + audout 4 x 128 frames = 10.7 ms), and the audout and AX frame threads ran at
// the render thread's Horizon priority (0x2C) on the same host cores: Horizon never preempts an equal priority, so a
// long render-thread stretch held them off. None of this was visible in a log; these counters show it per stats window.
//
// Words:
//   YEXP_AUDIO_PRIO=1 (default off): audout + AX frame threads at Horizon priority 0x2A, above the render thread
//     (0x2C), the game's own sound threads and update_ubo (0x2B, threads.cpp: guest prio <= 8 / boosted) and the other
//     guest threads (0x3A/0x3B): they preempt any of them as soon as they have work (both are light: ~0.2 ms a frame).
//     =<28..43> picks the priority (lower = more urgent); anything else = off.
// Reading the [yexp] audio line: the first window counts the boot prefill and silent loads as underruns; out_dry
// compares a refill gap with the full 4-buffer queue, so it is a lower bound (with YEXP_AUDOUT_DRAIN=0 and a queue
// that already lost depth it misses starvation): compare out_dry only between arms with the same drain setting.
//   YEXP_AUDOUT_DRAIN=0 (default ON, a bug fix): audout's wait returns ONE released buffer per signal (libnx asks for
//     one); after a late wake the other released buffers stayed released, so the device queue lost depth for good.
//     The refill loop now takes every released buffer. =0 keeps the old one-per-signal loop (A/B only).
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace audiohealth {

// raise `v` to at least `x` (relaxed; counters only)
inline void store_max(std::atomic<uint64_t>& v, uint64_t x) {
    uint64_t cur = v.load(std::memory_order_relaxed);
    while (x > cur && !v.compare_exchange_weak(cur, x, std::memory_order_relaxed)) {}
}
inline void store_min(std::atomic<uint64_t>& v, uint64_t x) {
    uint64_t cur = v.load(std::memory_order_relaxed);
    while (x < cur && !v.compare_exchange_weak(cur, x, std::memory_order_relaxed)) {}
}

constexpr uint64_t kNone = ~uint64_t(0);

struct Snapshot {
    uint64_t pulls = 0, underrun_events = 0, underrun_frames = 0, ring_min = kNone, ring_max = 0;
    uint64_t ax_frames = 0, ax_late_max_ns = 0, ax_late_over_3ms = 0, ax_overruns = 0, ax_overrun_max_ns = 0;
    uint64_t out_refills = 0, out_gap_max_ns = 0, out_dry = 0, out_drained = 0;
};

// One window of counters. Writers: the device pull (ring), the AX frame thread, the audout thread; reader: take().
struct Window {
    std::atomic<uint64_t> pulls{0}, underrun_events{0}, underrun_frames{0}, ring_min{kNone}, ring_max{0};
    std::atomic<uint64_t> ax_frames{0}, ax_late_max_ns{0}, ax_late_over_3ms{0}, ax_overruns{0}, ax_overrun_max_ns{0};
    std::atomic<uint64_t> out_refills{0}, out_gap_max_ns{0}, out_dry{0}, out_drained{0};

    // the device asked for `want` frames and the ring had `have` (before the pull)
    void pull(uint32_t have, uint32_t want) {
        pulls.fetch_add(1, std::memory_order_relaxed);
        store_min(ring_min, have);
        store_max(ring_max, have);
        if (have < want) {
            underrun_events.fetch_add(1, std::memory_order_relaxed);
            underrun_frames.fetch_add(want - have, std::memory_order_relaxed);
        }
    }
    // one AX frame. slept: its work ended before the due time, so `late_ns` is the wake latency (the thread was ready
    // and waited for a CPU: what YEXP_AUDIO_PRIO acts on); otherwise the frame overran its due time by `late_ns`
    // (frame work, the guest core wait, callbacks, a catch-up frame): counted apart
    void ax_frame(int64_t late_ns, bool slept) {
        ax_frames.fetch_add(1, std::memory_order_relaxed);
        if (!slept) {
            ax_overruns.fetch_add(1, std::memory_order_relaxed);
            if (late_ns > 0) store_max(ax_overrun_max_ns, uint64_t(late_ns));
            return;
        }
        if (late_ns <= 0) return;
        store_max(ax_late_max_ns, uint64_t(late_ns));
        if (late_ns > 3000000) ax_late_over_3ms.fetch_add(1, std::memory_order_relaxed);
    }
    // audout refilled after `gap_ns` since its previous refill; `queue_ns` = what the device holds when full;
    // `extra` = released buffers taken beyond the first (the drain)
    void out_refill(uint64_t gap_ns, uint64_t queue_ns, uint32_t extra) {
        out_refills.fetch_add(1, std::memory_order_relaxed);
        store_max(out_gap_max_ns, gap_ns);
        if (gap_ns > queue_ns) out_dry.fetch_add(1, std::memory_order_relaxed);
        if (extra) out_drained.fetch_add(extra, std::memory_order_relaxed);
    }
    Snapshot take() {
        Snapshot s;
        s.pulls = pulls.exchange(0, std::memory_order_relaxed);
        s.underrun_events = underrun_events.exchange(0, std::memory_order_relaxed);
        s.underrun_frames = underrun_frames.exchange(0, std::memory_order_relaxed);
        s.ring_min = ring_min.exchange(kNone, std::memory_order_relaxed);
        s.ring_max = ring_max.exchange(0, std::memory_order_relaxed);
        s.ax_frames = ax_frames.exchange(0, std::memory_order_relaxed);
        s.ax_late_max_ns = ax_late_max_ns.exchange(0, std::memory_order_relaxed);
        s.ax_late_over_3ms = ax_late_over_3ms.exchange(0, std::memory_order_relaxed);
        s.ax_overruns = ax_overruns.exchange(0, std::memory_order_relaxed);
        s.ax_overrun_max_ns = ax_overrun_max_ns.exchange(0, std::memory_order_relaxed);
        s.out_refills = out_refills.exchange(0, std::memory_order_relaxed);
        s.out_gap_max_ns = out_gap_max_ns.exchange(0, std::memory_order_relaxed);
        s.out_dry = out_dry.exchange(0, std::memory_order_relaxed);
        s.out_drained = out_drained.exchange(0, std::memory_order_relaxed);
        return s;
    }
};

inline Window& window() {
    static Window w;
    return w;
}

// One audout wake (platform/audio_out_switch.cpp): `first` = the buffer the wait returned; refill(b) fills and queues it;
// next_released(b) = libnx's GetReleasedAudioOutBuffer (one buffer per call; false when none). With `drain` every
// released buffer is refilled (at most `buffers`); without it only the first (the old loop). Returns the extra ones.
template <class B, class Refill, class Next>
uint32_t refill_released(B first, bool drain, uint32_t buffers, Refill refill, Next next_released) {
    uint32_t extra = 0;
    B b = first;
    for (;;) {
        refill(b);
        if (!drain || extra + 1 >= buffers) return extra;
        if (!next_released(b)) return extra;
        ++extra;
    }
}

// YEXP_AUDIO_PRIO: 0 = off, else the Horizon priority for the audio threads
inline int prio_word(const char* s) {
    if (!s || !*s) return 0;
    if (s[0] == '1' && !s[1]) return 0x2A;
    char* end = nullptr;
    const long v = std::strtol(s, &end, 0);
    if (!end || *end || end == s) return 0;
    return v >= 28 && v <= 43 ? int(v) : 0;
}
// YEXP_AUDOUT_DRAIN: on unless exactly "0"
inline bool drain_word(const char* s) { return !(s && s[0] == '0' && !s[1]); }
}  // namespace audiohealth
