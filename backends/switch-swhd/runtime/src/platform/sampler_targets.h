// SPDX-License-Identifier: MPL-2.0
// (yoshi-exp) thread_sampler_switch.cpp's list of registered threads without the exited ones. A thread that exited
// stayed registered: every round paused a dead handle, failed and retried 50 times (HW 12-29: 8 exited threads of 22,
// "6912 failed", 26 rounds a second instead of 200). Now an exiting thread unregisters itself (removed at once when
// no run is going, else marked gone: a run reads the list it saw at its start and skips gone entries), and a timed
// run ("profile <s>", YEXP_PROF_*) drops an entry after kDropAfter failed samples in a row (a thread that exited
// without unregistering; the session-long hitch mode only skips gone entries). Pure logic here so
// runtime/tools/sampler_targets_test.cpp checks it on the host.
// (base/p8) Also the sampler's pure rules: the thread filter (YEXP_PROF_THREADS / YEXP_HITCH_THREADS), the hitch threshold
// against the game's pace, the timed run's interval.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>

namespace thread_sampler {

constexpr uint32_t kDropAfter = 3;  // failed samples in a row before a run stops sampling an entry

// drop the entries `gone(e)` says, keeping the others' order; returns the new count
template <class T, class Gone>
int compact_targets(T* list, int n, Gone gone) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (gone(list[i])) continue;
        if (k != i) list[k] = list[i];
        k++;
    }
    return k;
}

// per entry during a run: consecutive failures; true once the entry is to be skipped for the rest of the run
struct FailStreak {
    uint32_t n = 0;
    bool fail() { return ++n >= kDropAfter; }
    void ok() { n = 0; }
};

// (base/p8) a thread filter: a comma list of tag prefixes ("game,render,{SYS Thread Def"); null or empty = every thread
inline bool tag_selected(const char* tag, const char* list) {
    if (!list || !*list) return true;
    if (!tag) return false;
    for (const char* p = list;;) {
        const char* e = strchr(p, ',');
        const size_t n = e ? size_t(e - p) : strlen(p);
        if (n && strncmp(tag, p, n) == 0) return true;
        if (!e) return false;
        p = e + 1;
    }
}

// (base/p8) hitch mode: a frame counts as slow above max(threshold, 1.5 x the game's pace) - the swap interval in vblanks
// (59.94 Hz) the game asked for; 0 = not known (the threshold alone). A 30 fps map (34-36 ms frames) is not a hitch at 34.
constexpr uint64_t kVblankNs = 16'683'333;
inline uint64_t hitch_threshold_ns(uint32_t thresholdMs, uint32_t interval) {
    const uint64_t t = uint64_t(thresholdMs) * 1'000'000ull, pace = uint64_t(interval) * kVblankNs * 3 / 2;
    return t > pace ? t : pace;
}

// (base/p8) the timed run's sleep between rounds: 1 ms for up to 8 threads (a filtered run), 5 ms for more (every guest
// thread: the pauses then cost too much)
inline uint64_t round_interval_ns(int threads) { return threads > 8 ? 5'000'000ull : 1'000'000ull; }

}  // namespace thread_sampler
