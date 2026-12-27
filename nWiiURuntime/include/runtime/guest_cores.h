#pragma once
// multicore (2026-12-22): how many host threads run the three Cafe cores.
//
//   NWIIU_GUEST_CORES=1   (default) cooperative scheduler: every guest thread on one host thread, deterministic
//                         (the reference / test mode).
//   NWIIU_GUEST_CORES=2|3 the host-thread scheduler (machine_host_threads.cpp): 2 or 3 host threads run the Cafe
//                         cores in parallel, affinity masks honoured, one HLE gate. Not deterministic. Combines with
//                         the live render thread (NWIIU_RENDER_THREAD=1) and save states.
//   NWIIU_HOST_THREADS    legacy word (0 = coop, 1 = 3 threads, 2/3 = that many); only read when NWIIU_GUEST_CORES is
//                         unset. Kept for old profiles/tests. Profiles may set NWIIU_HOST_THREADS=0, so the new word
//                         wins over it.
//
// Host core mapping per worker (apply_core): a platform hook (Switch: Cafe core n -> application core n) or, without
// a hook, nothing here (Mac: machine_host_threads.cpp asks for QoS user-interactive and lets the OS place it).
// Pure C++, unit tested (tests/guest_cores_test.cpp).

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::guestcores {

// Number of host threads for the Cafe cores; 0 = cooperative.
inline uint32_t host_threads_from(const char* guest_cores, const char* legacy_host_threads) {
    if (guest_cores != nullptr && guest_cores[0] != '\0') {
        char* end = nullptr;
        const long n = std::strtol(guest_cores, &end, 10);
        if (end != guest_cores && *end == '\0') {
            if (n <= 1) return 0;
            return n >= 3 ? 3u : 2u;
        }
        // malformed: fall through to the legacy word / default (never half-apply an unknown value)
    }
    if (legacy_host_threads != nullptr) {
        const unsigned long v = std::strtoul(legacy_host_threads, nullptr, 10);
        return v == 0 ? 0u : (v == 1 || v > 3 ? 3u : static_cast<uint32_t>(v));
    }
    return 0;
}

// True when the parallel scheduler came from NWIIU_GUEST_CORES (the validated combination with the live render
// thread); the legacy NWIIU_HOST_THREADS keeps its old "render thread ignored" rule.
inline bool from_guest_cores_word(const char* guest_cores) {
    if (guest_cores == nullptr || guest_cores[0] == '\0') return false;
    char* end = nullptr;
    std::strtol(guest_cores, &end, 10);
    return end != guest_cores && *end == '\0';
}

inline uint32_t host_threads() {
    static const uint32_t n =
        host_threads_from(std::getenv("NWIIU_GUEST_CORES"), std::getenv("NWIIU_HOST_THREADS"));
    return n;
}
inline bool parallel() { return host_threads() != 0; }

// Live render thread allowed with this scheduler choice?
inline bool render_thread_allowed() {
    return !parallel() || from_guest_cores_word(std::getenv("NWIIU_GUEST_CORES"));
}

// Host placement of the worker that runs Cafe core `core` (0..2). The Switch platform installs a hook.
using CoreHook = void (*)(uint32_t core);
inline std::atomic<CoreHook> g_core_hook{nullptr};
inline void set_core_hook(CoreHook hook) { g_core_hook.store(hook, std::memory_order_release); }
// nxcore2free: the host core this worker was pinned to (set by the platform hook; -1 = not pinned / unknown).
inline int& t_host_core() {
    static thread_local int v = -1;
    return v;
}
inline void apply_core(uint32_t core) {
    if (CoreHook hook = g_core_hook.load(std::memory_order_acquire)) hook(core);
}

// Fixed-core platforms (Switch, 3 application cores): host core for the worker of Cafe core `cafe_core`.
// NWIIU_NX_CAFE_CORES="a,b,c" (each 0..max_core) maps Cafe core 0/1/2 explicitly ("0,1,2" = core n -> core n, the
// MK8D layout). Default: Cafe core 1 (the main core, the critical path) -> the guest core; Cafe cores 0 and 2
// (light on the titles measured: c0+c2 ~1-4 ms/frame) -> the worker core, so the render core stays free.
// Returns -1 for an out-of-range / malformed map (caller does not pin).
inline int host_core_for(uint32_t cafe_core, const char* map, int guest_core, int worker_core, int max_core) {
    if (cafe_core > 2) return -1;
    if (map == nullptr || map[0] == '\0') return cafe_core == 1 ? guest_core : worker_core;
    int cores[3] = {-1, -1, -1};
    const char* p = map;
    for (int i = 0; i < 3; ++i) {
        if (*p < '0' || *p > '9') return -1;
        int v = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p - '0');
            if (v > 64) return -1;
            ++p;
        }
        if (v > max_core) return -1;
        cores[i] = v;
        if (i < 2) {
            if (*p != ',') return -1;
            ++p;
        }
    }
    if (*p != '\0') return -1;
    return cores[cafe_core];
}

}  // namespace nwii::runtime::guestcores
