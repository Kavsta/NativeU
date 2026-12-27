#pragma once
// nxhandheldA (2026-12-24): one HID configuration per process. The profile picker (ctor101, before main) and the SDL
// pad shim (game) used to call padConfigureInput (hidInitializeNpad = ActivateNpad + supported id/style sets) each on
// their own, so a best27 launch configured the npads twice where best26 (handheld A fine) did it once; HW best27 lost
// handheld A (suspected cause, not proven on HW). Both now go through nx_hid_setup() (nx_profile_menu.cpp), which runs
// this gate. Pure (no libnx), host-tested in both orders (nx_profile_pick_test).
#include <atomic>
#include <thread>

namespace nwii::nx::hidsetup {

// A CAS gate, not std::call_once: the first caller runs in ctor101 (before main), and devkitA64's call_once goes
// through std::function + a gthread mutex; this needs nothing but atomics.
struct Once {
    std::atomic<int> state{0};  // 0 = not yet, 1 = configuring, 2 = done
    std::atomic<int> runs{0};   // how often the configure body ran (tests; always 0 or 1)
    template <class F>
    bool run(F&& configure) {
        int expect = 0;
        if (state.load(std::memory_order_acquire) == 2) return false;
        if (state.compare_exchange_strong(expect, 1, std::memory_order_acq_rel)) {
            configure();
            runs.fetch_add(1, std::memory_order_relaxed);
            state.store(2, std::memory_order_release);
            return true;  // only the caller that configured
        }
        while (state.load(std::memory_order_acquire) != 2) std::this_thread::yield();  // another thread is configuring
        return false;
    }
};

}  // namespace nwii::nx::hidsetup
