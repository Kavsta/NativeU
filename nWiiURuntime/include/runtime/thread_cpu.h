#pragma once
// nxsync28 NWIIU_NX_THREAD_CPU=1: each thread publishes its own CPU time under its role (thr_census.h). No
// cross-thread read: beat() runs on the thread being measured, at its swap command or loop beat. Rate limited
// (20 ms) so it can sit in a scheduler round; force = read now.
#include "runtime/render_resolve_profile.h"  // resolveprof::thread_cpu_ns
#include "runtime/thr_census.h"

namespace nwii::runtime::thrcensus {

inline constexpr uint64_t kBeatMinNs = 20'000'000;

// A thread's first beat books its whole CPU time so far (short-lived pool threads beat once, at their end).
inline void beat(bool force = false) {
    if (!cpu_on() || t_role == kNone) return;
    static thread_local uint64_t last_cpu = 0, last_wall = 0;
    const uint64_t wall = wall_ns();
    if (!force && wall - last_wall < kBeatMinNs) return;
    last_wall = wall;
    const uint64_t cpu = resolveprof::thread_cpu_ns();
    if (cpu > last_cpu) {
        g_cpu_ns[t_role < kRoles ? t_role : 0].fetch_add(cpu - last_cpu, std::memory_order_relaxed);
        last_cpu = cpu;
    }
}

}  // namespace nwii::runtime::thrcensus
