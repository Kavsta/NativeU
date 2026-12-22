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

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime::threadrole {

enum class Role : uint8_t { guest = 0, render = 1, worker = 2 };
inline constexpr size_t kRoles = 3;

using Hook = void (*)(Role);
inline std::atomic<Hook> g_hook{nullptr};

inline void set_hook(Hook hook) { g_hook.store(hook, std::memory_order_release); }

// Announce the calling thread's role (cheap when no hook is installed).
inline void apply(Role role) {
    if (Hook hook = g_hook.load(std::memory_order_acquire)) hook(role);
}

inline const char* name(Role role) {
    switch (role) {
    case Role::guest: return "guest";
    case Role::render: return "render";
    case Role::worker: return "worker";
    }
    return "?";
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

}  // namespace nwii::runtime::threadrole
