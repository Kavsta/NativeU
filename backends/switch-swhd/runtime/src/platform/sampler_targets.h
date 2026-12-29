// (yoshi-exp) thread_sampler_switch.cpp's list of registered threads without the exited ones. A thread that exited
// stayed registered: every round paused a dead handle, failed and retried 50 times (HW 12-29: 8 exited threads of 22,
// "6912 failed", 26 rounds a second instead of 200). Now an exiting thread unregisters itself (removed at once when
// no run is going, else marked gone: a run reads the list it saw at its start and skips gone entries), and a timed
// run ("profile <s>", YEXP_PROF_*) drops an entry after kDropAfter failed samples in a row (a thread that exited
// without unregistering; the session-long hitch mode only skips gone entries). Pure logic here so
// runtime/tools/sampler_targets_test.cpp checks it on the host.
#pragma once
#include <atomic>
#include <cstdint>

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

}  // namespace thread_sampler
