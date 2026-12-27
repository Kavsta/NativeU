#pragma once
// nxspeed (2026-12-22): host thread roles. A platform with fixed cores (Switch: the application owns cores 0-2
// and every libnx/pthread thread starts on the process's default core 0) installs a hook that pins the calling
// thread when it announces its role. Without a hook (Mac, Linux) apply() does nothing.
//
//   guest   the thread that runs recompiled guest code (Machine::run, or the coop guest thread with
//           NWIIU_RENDER_THREAD=1)
//   render  the thread that consumes the render ring and records GPU work (the caller of Machine::run while
//           the coop guest thread runs the guest)
//   worker  background pools: async shader/pipeline builds, texture preload, prewarm, logging, pad polling
//
// Pure C++ (no platform headers): the Switch hook lives in platform/switch/src/nx_platform.cpp, the mapping
// role -> core in parse_cores() below (unit tested, tests/thread_role_test.cpp).

#include "runtime/thr_census.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <thread>

namespace nwii::runtime::threadrole {

//   loader  (nxslow) load-time pools while the guest does not run yet (startup shader prewarm with the hold
//           card): every application core, the guest's included. A loader thread that outlives the hold
//           re-announces itself as worker. Pinned like a worker (ideal core = the worker core), wider mask.
//   audio   (nxbest3) the host audio output pump: the worker core only, above the workers (Switch 0x2B).
//   resolve (nxresolve1) the NWIIU_NX_RESOLVE_AHEAD helper: stage 1 of queued draws ahead of the render thread. The
//           worker core only, below the Cafe worker (Switch 0x31), so it takes idle time only.
//   shader  (plantfix) the async shader/pipeline build pool (shader_async.h). A worker, except that
//           NWIIU_NX_SHADER_CORE=<cores> (e.g. "1") limits its core mask: off the core the audio pump and the Cafe
//           worker share (HW best37 plant: audio max gap 280 ms while 53 live builds ran on core 2). Unset = worker.
enum class Role : uint8_t { guest = 0, render = 1, worker = 2, loader = 3, audio = 4, resolve = 5, shader = 6 };
inline constexpr size_t kRoles = 3;  // roles with their own core in NWIIU_NX_CORES (loader uses the worker's)

using Hook = void (*)(Role);
inline std::atomic<Hook> g_hook{nullptr};

inline void set_hook(Hook hook) { g_hook.store(hook, std::memory_order_release); }

// Announce the calling thread's role (cheap when no hook is installed).
inline void apply(Role role) {
    switch (role) {  // nxsync28: census role; guest workers set theirs in Machine::host_worker
    case Role::render: thrcensus::set_role(thrcensus::kRender); break;
    case Role::audio: thrcensus::set_role(thrcensus::kAudio); break;
    case Role::worker:
    case Role::shader:
    case Role::loader: thrcensus::set_role(thrcensus::kPool); break;
    case Role::guest:
    case Role::resolve: break;
    }
    if (Hook hook = g_hook.load(std::memory_order_acquire)) hook(role);
}

inline const char* name(Role role) {
    switch (role) {
    case Role::guest: return "guest";
    case Role::render: return "render";
    case Role::worker: return "worker";
    case Role::loader: return "loader";
    case Role::audio: return "audio";
    case Role::resolve: return "resolve";
    case Role::shader: return "shader";
    }
    return "?";
}

// plantfix NWIIU_NX_SHADER_CORE: comma list of host cores (0..2) for the shader pool -> core mask without the
// guest's core. 0 = unset, malformed, out of range or nothing left: the pool keeps the worker mask.
inline uint32_t shader_core_mask(const char* env, int guest_core) {
    if (env == nullptr || env[0] == '\0') return 0;
    uint32_t mask = 0;
    const std::string_view text{env};
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] < '0' || text[i] > '2') return 0;
        mask |= 1u << (text[i] - '0');
        ++i;
        if (i < text.size()) {
            if (text[i] != ',') return 0;
            ++i;
            if (i == text.size()) return 0;
        }
    }
    if (guest_core >= 0 && guest_core < 32) mask &= ~(1u << guest_core);
    return mask;
}

// NWIIU_NX_CORES: "G,R,W" core numbers for guest, render, worker (each 0..max_core). Default "0,1,2".
// "off" / "none" / "" -> no pinning (returns false). A malformed or out-of-range value also returns false
// (an unknown value must not change scheduling silently in a half-applied way).
struct Cores {
    std::array<int, kRoles> core{0, 1, 2};
};

inline bool parse_cores(const char* value, int max_core, Cores& out) {
    Cores c;
    if (value == nullptr) {
        out = c;
        return true;  // default mapping
    }
    const std::string_view text{value};
    if (text.empty() || text == "off" || text == "none") return false;
    size_t role = 0, i = 0;
    while (role < kRoles) {
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
        int v = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            v = v * 10 + (text[i] - '0');
            if (v > 64) return false;
            ++i;
        }
        if (v > max_core) return false;
        c.core[role++] = v;
        if (role < kRoles) {
            if (i >= text.size() || text[i] != ',') return false;
            ++i;
        }
    }
    if (i != text.size()) return false;
    out = c;
    return true;
}

// nxslow: host core count for default pool sizes. std::thread::hardware_concurrency() is 0 on the Switch
// (devkitA64's libstdc++ has no CPU count), which made every "auto"/default pool single-threaded there.
// NWIIU_HOST_CORES=n (1..64) wins; then the library's count; then the platform's (3 application cores on the
// Switch, else 1). Pure function + a thin wrapper.
inline unsigned host_cores_from(const char* env, unsigned hw, unsigned platform_default) {
    if (env != nullptr && env[0] != '\0') {
        const long n = std::strtol(env, nullptr, 10);
        if (n >= 1 && n <= 64) return static_cast<unsigned>(n);
    }
    if (hw != 0) return hw;
    return platform_default != 0 ? platform_default : 1u;
}
inline unsigned host_cores() {
#if defined(NWIIU_PLATFORM_SWITCH)
    constexpr unsigned kPlatform = 3;
#else
    constexpr unsigned kPlatform = 1;
#endif
    return host_cores_from(std::getenv("NWIIU_HOST_CORES"), std::thread::hardware_concurrency(), kPlatform);
}

}  // namespace nwii::runtime::threadrole
