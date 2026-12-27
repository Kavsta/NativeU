#pragma once

// nxinput: what the GAME received from the pad HLE (VPADRead / KPADRead), for hardware logs: the Switch boot log
// prints these per 300 swaps next to the shim's HID counts, so one play run shows whether a press reached the game.
// Relaxed atomics, written on the guest thread, read by the log thread.

#include <atomic>
#include <cstdint>

namespace nwii::runtime::pad_stats {

struct Counters {
    std::atomic<uint64_t> vpad_reads{0};       // VPADRead channel 0 calls that returned a sample
    std::atomic<uint64_t> vpad_held_reads{0};  // ... whose hold word had a button bit
    std::atomic<uint64_t> vpad_trigger{0};     // ... whose trigger word (new presses) was non-zero
    std::atomic<uint32_t> vpad_held_or{0};     // OR of every hold word since the last snapshot
    std::atomic<uint64_t> kpad_reads{0};       // KPADRead / KPADReadEx calls (any channel)
    std::atomic<uint32_t> swap{0};
    std::atomic<uint32_t> vpad_last_held{0};   // nxpadref: hold word of the latest VPADRead (on-screen overlay)             // swap count at the last VPADRead (fake HID swap clock)
};

inline Counters& counters() {
    static Counters c;
    return c;
}

inline void on_vpad(uint32_t held, uint32_t trigger) {
    Counters& c = counters();
    c.vpad_reads.fetch_add(1, std::memory_order_relaxed);
    if (held != 0) c.vpad_held_reads.fetch_add(1, std::memory_order_relaxed);
    if (trigger != 0) c.vpad_trigger.fetch_add(1, std::memory_order_relaxed);
    c.vpad_held_or.fetch_or(held, std::memory_order_relaxed);
    c.vpad_last_held.store(held, std::memory_order_relaxed);
}

// nxinput: test hook for the Switch fake HID route (NWIIU_NX_FAKE_HID segments): every game file open.
using FileEventHook = void (*)(const char* path);
inline std::atomic<FileEventHook>& file_event_hook() {
    static std::atomic<FileEventHook> hook{nullptr};
    return hook;
}

inline void set_swap(uint32_t swap) { counters().swap.store(swap, std::memory_order_relaxed); }

inline void on_kpad() { counters().kpad_reads.fetch_add(1, std::memory_order_relaxed); }

}  // namespace nwii::runtime::pad_stats
