#pragma once
// nximport (2026-12-23) NWIIU_LEAF_IMPORT=1 (default off): gate-free "leaf" imports.
//
// With parallel guest cores (NWIIU_GUEST_CORES=2|3) every HLE call runs inside the one HLE gate (HostThreads::big,
// a spin-then-sleep lock; 10 us sleeps on the Switch when contended). Some imports never touch state the gate
// protects: they read the calling thread's own registers or thread-local runtime state, return a constant, or move
// guest bytes through GuestMemory's thread-safe paths (the same paths recompiled guest code uses with no gate at all).
// For those the lean import path (NWIIU_LEAN_IMPORT + NWIIU_GX2_LEAN import cache) calls the handler without
// entering the gate. Everything else about the call is unchanged: same handler, same action handling, same slice
// ends (an import costs no guest instructions either way), so the scheduler preempts at exactly the same points.
//
// Classes (reviewed per function; the handler bodies are in cafe_coreinit.cpp / cafe_runtime.cpp):
//   gate_free  can never block or reschedule AND touches no gate-protected state. Skips the gate.
//   gated      can never block or reschedule, but touches shared HLE state (scheduler ticks, GX2 display-list
//              table, AX voice table, thread objects other threads mutate, interrupt state). Keeps the gate; listed
//              so the table documents the review and tests can hold the line.
//   none       anything else (may block, reschedule, wake threads, call back into the guest): untouched.
//
// Not gate-free on purpose:
//   OSGetTime / OSGetSystemTime / OSGetTick  read CafeCoreinit::ticks_, advanced by the scheduler under the gate.
//   memcpy / memmove / OSBlockMove            call Gx2Runtime::on_guest_copy (recorded display-list table).
//   GX2Set*                                   write the GX2 recorder / bind state.
//   AXSetVoice* / AXGetVoice*                 read or write the host AX voice table the mixer reads.
//   OSIsThreadSuspended                       reads a thread object other cores suspend / resume (and WP-B parks it).
//   OSDisable/Enable/RestoreInterrupts        shared per-core interrupt state.
// A guest redirect or a missing-import stub registered for a classified symbol is still safe without the gate (it
// touches no HLE state) and its action (e.g. reschedule) is honoured as before.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime::leafimport {

enum class Kind : uint8_t { none = 0, gate_free = 1, gated = 2 };

inline Kind classify(std::string_view module, std::string_view symbol) {
    if (module == "coreinit") {
        static constexpr std::string_view kGateFree[] = {
            // calling thread / core identity: Machine::current_ / current_core_ are thread_local
            "OSGetCoreId", "OSGetCoreCount", "OSGetMainCoreId", "OSIsMainCore", "OSGetCurrentThread",
            // the calling thread's own OSThread words (guest memory)
            "OSGetThreadSpecific", "OSSetThreadSpecific", "OSGetStackPointer",
            // constants
            "OSGetSystemInfo", "OSIsDebuggerPresent", "OSIsDebuggerInitialized", "OSGetSecurityLevel",
            "__gh_errno_ptr",
            // fences / no-ops
            "OSMemoryBarrier", "OSCoherencyBarrier", "OSEnforceInorderIO",
            // pure arithmetic
            "OSIsAddressRangeDCValid",
            // cache maintenance: validate_range only (WatchQuiet is thread_local)
            "DCFlushRange", "DCFlushRangeNoSync", "DCStoreRange", "DCStoreRangeNoSync", "DCInvalidateRange",
            // guest stores only (GuestMemory fill / write paths; page touch is atomic)
            "DCZeroRange", "memset", "OSBlockSet", "__gh_set_errno",
        };
        static constexpr std::string_view kGated[] = {
            "OSGetTime", "OSGetSystemTime", "OSGetTick", "memcpy", "memmove", "OSBlockMove",
            "OSIsThreadSuspended", "OSIsThreadTerminated", "OSDisableInterrupts", "OSEnableInterrupts",
            "OSRestoreInterrupts", "OSIsInterruptEnabled",
        };
        for (const auto s : kGateFree)
            if (s == symbol) return Kind::gate_free;
        for (const auto s : kGated)
            if (s == symbol) return Kind::gated;
        return Kind::none;
    }
    if (module == "gx2") {
        // Per-draw state setters: record into the display list / bind state, never wait (display_command_handler).
        if (symbol.starts_with("GX2Set") &&
            (symbol.ends_with("UniformReg") || symbol.ends_with("UniformBlock") || symbol.ends_with("Texture") ||
             symbol.ends_with("Sampler") || symbol.ends_with("Control") || symbol == "GX2SetAlphaTest"))
            return Kind::gated;
        return Kind::none;
    }
    if (module == "snd_core" || module == "sndcore2") {
        if (symbol.starts_with("AXSetVoice") || symbol.starts_with("AXGetVoice")) return Kind::gated;
        return Kind::none;
    }
    return Kind::none;
}

// -1 = follow NWIIU_LEAF_IMPORT, 0 = off, 1 = on (tests).
inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
inline bool enabled() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_LEAF_IMPORT");
        return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
    }();
    return on;
}

}  // namespace nwii::runtime::leafimport
