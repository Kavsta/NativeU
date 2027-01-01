#pragma once
// macbest (2026-12-25) NWIIU_MAC_THREAD_RT (macOS only, default off): scheduling class of the two frame-critical
// host threads, installed through the thread-role hook (runtime/thread_role.h) so no call site changes.
//
//   off / unset  no change (the guest thread keeps QoS user-interactive with the live render thread; the SDL main
//                thread that consumes the render ring keeps whatever QoS the launch gave it)
//   qos          Role::render (SDL main / render-ring consumer) gets QOS_CLASS_USER_INTERACTIVE as well
//   rt / 1       Role::guest and Role::render get a Mach time-constraint policy: period = one frame at the
//                flip cap (NWIIU_FPS_CAP, default 60), computation = NWIIU_MAC_THREAD_RT_COMP percent of it
//                (default 50), constraint = the whole period, preemptible. The kernel demotes a thread that
//                overruns its computation for long, so this is a hint, not a lock.
//
// Why (macbest, Yoshi at the 60 cap on an M4 Pro): ~1 frame in 2000 takes 25-30 ms with the guest thread
// dominant (guest=23-27 ms) while the guest instruction count, HLE imports, FS reads, page faults and shader
// work of that window are flat (FRAME-COST-WIN gc=, hcw=, top FAULTS): the thread ran slower, not more.
// Pure C++ (parse + tick maths, unit tested on every host); the Mach calls compile only on Apple.

#include "runtime/mac_pcore.h"
#include "runtime/thread_role.h"

#include <cstdint>
#include <cstdlib>
#include <string_view>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace nwii::runtime::macrt {

enum class Mode : uint8_t { off = 0, qos = 1, rt = 2 };

struct Config {
    Mode mode = Mode::off;
    double period_ms = 1000.0 / 60.0;
    uint32_t comp_pct = 50;  // computation, percent of the period (5..95)
};

// word = NWIIU_MAC_THREAD_RT, cap = NWIIU_FPS_CAP (flips/s; <= 0 or unset -> 60), comp = NWIIU_MAC_THREAD_RT_COMP.
inline Config parse(const char* word, const char* cap, const char* comp) {
    Config c;
    if (word == nullptr) return c;
    const std::string_view w{word};
    if (w == "qos") c.mode = Mode::qos;
    else if (w == "rt" || w == "1") c.mode = Mode::rt;
    else return c;  // "0", "off", "" and unknown values: no change
    if (cap != nullptr) {
        const double f = std::strtod(cap, nullptr);
        if (f >= 10.0 && f <= 1000.0) c.period_ms = 1000.0 / f;
    }
    if (comp != nullptr) {
        const unsigned long p = std::strtoul(comp, nullptr, 10);
        if (p >= 5 && p <= 95) c.comp_pct = static_cast<uint32_t>(p);
    }
    return c;
}

struct Ticks {
    uint32_t period = 0, computation = 0, constraint = 0;
};

// Mach absolute-time ticks for a timebase numer/denom (ns = ticks * numer / denom).
inline Ticks ticks_for(const Config& c, uint32_t numer, uint32_t denom) {
    Ticks t;
    if (numer == 0 || denom == 0) return t;
    const double ns_per_tick = static_cast<double>(numer) / static_cast<double>(denom);
    const double period_ns = c.period_ms * 1e6;
    t.period = static_cast<uint32_t>(period_ns / ns_per_tick);
    t.computation = static_cast<uint32_t>(period_ns * c.comp_pct / 100.0 / ns_per_tick);
    t.constraint = t.period;
    return t;
}

// Which roles a mode touches.
inline bool applies(Mode m, threadrole::Role r) {
    if (m == Mode::rt) return r == threadrole::Role::guest || r == threadrole::Role::render;
    if (m == Mode::qos) return r == threadrole::Role::render;
    return false;
}

// maccores (2026-12-26): with parallel guest cores (NWIIU_GUEST_CORES=2|3) there is no coop guest thread; the
// host worker that serves Cafe core 1 (the guest main thread) is the frame's critical path and gets the guest
// policy, the other Cafe workers keep QoS user-interactive only. Same word, same Mach call; pure (unit tested).
inline bool worker_gets_guest_policy(Mode m, bool serves_cafe_core1) {
    return serves_cafe_core1 && applies(m, threadrole::Role::guest);
}

inline Config& config() {
    static Config c;
    return c;
}
inline threadrole::Hook& chained() {
    static threadrole::Hook h = nullptr;
    return h;
}

#if defined(__APPLE__)
// Time-constraint policy on the calling thread; true when the kernel accepted it.
inline bool apply_rt_self(const Config& c) {
    mach_timebase_info_data_t tb{};
    if (mach_timebase_info(&tb) != KERN_SUCCESS) return false;
    const Ticks t = ticks_for(c, tb.numer, tb.denom);
    thread_time_constraint_policy_data_t p{};
    p.period = t.period;
    p.computation = t.computation;
    p.constraint = t.constraint;
    p.preemptible = 1;
    const mach_port_t self = pthread_mach_thread_np(pthread_self());
    return thread_policy_set(self, THREAD_TIME_CONSTRAINT_POLICY, reinterpret_cast<thread_policy_t>(&p),
                             THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS;
}
inline bool apply_self(const Config& c, threadrole::Role r) {
    if (!applies(c.mode, r)) return false;
    if (c.mode == Mode::qos) return pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
    return apply_rt_self(c);
}
#else
inline bool apply_self(const Config&, threadrole::Role) { return false; }
#endif

inline void hook(threadrole::Role r) {
    if (threadrole::Hook prev = chained()) prev(r);
    apply_self(config(), r);
}

// Reads the words once and installs the hook (chaining any hook already there). Returns the mode.
// No-op (no hook) when off, and on every non-Apple platform.
inline Mode install_from_env() {
#if defined(__APPLE__)
    macpcore::install_from_env();  // macyoshi2p NWIIU_PCORE (QoS first; this hook chains it)
    static const Mode m = [] {
        config() = parse(std::getenv("NWIIU_MAC_THREAD_RT"), std::getenv("NWIIU_FPS_CAP"),
                         std::getenv("NWIIU_MAC_THREAD_RT_COMP"));
        if (config().mode != Mode::off) {
            chained() = threadrole::g_hook.load(std::memory_order_acquire);
            threadrole::set_hook(&hook);
        }
        return config().mode;
    }();
    return m;
#else
    return Mode::off;
#endif
}

inline const char* name(Mode m) { return m == Mode::rt ? "rt" : m == Mode::qos ? "qos" : "off"; }

}  // namespace nwii::runtime::macrt
