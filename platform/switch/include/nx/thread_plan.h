#pragma once
// nxbest3 (2026-12-22): Horizon thread priorities per host-thread role, plus the boot table. Pure (no libnx), unit
// tested in tests/nx_thread_plan_test.cpp; applied by the role hook in nx_platform.cpp.
//
// Horizon time-slices only priority 0x3B (59); every other priority is cooperative: a ready thread runs until it
// blocks or a higher priority one wakes on its core. The Xenon "-nx" ports (ds2/Marathon) and MK8 Deluxe agree on
// the shape, they differ only in the number chosen for the main game thread:
//   ports: guest threads 0x3B (several guest threads share cores and need the time slice), main raised to 0x3A after
//          the first swap so no stray 0x3B thread time-slices with it; render 0x2C; audio 0x2B.
//   MK8D:  main 44 (0x2C) alone on core 0, workers 1<<i, audio a step above the main thread.
// NativeU runs every guest thread on ONE host thread (cooperative scheduler), alone on core 0 (workers are masked
// off it). It needs no time slice, so after the first swap it goes to 0x2C like MK8D's main thread: above every
// 0x3B worker that could ever land on core 0 (loader pools during the start hold), equal to render, which is pinned
// to core 1. Before the first swap it stays 0x3B so the startup loader pools (mask 0x7) share core 0 fairly.
//   guest  0x3B -> NWIIU_NX_GUEST_PRIO (default 0x2C) after the first swap
//   render 0x2C (core 1)
//   worker 0x3B (cores 1-2: time-sliced among themselves, preempted by render/audio)
//   loader worker + 1 (0x3C, startup hold only)
//   audio  0x2B (core 2, hard pinned: never preempted by workers, never on the guest core)
// NWIIU_NX_PRIO=0 leaves every priority as created (the nxslow behaviour; core masks still apply).

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nwii::nx::threadplan {

enum class Kind : uint8_t { guest = 0, render = 1, worker = 2, loader = 3, audio = 4, profiler = 5, resolve = 6 };

inline const char* kind_name(Kind k) {
    switch (k) {
    case Kind::guest: return "guest";
    case Kind::render: return "render";
    case Kind::worker: return "worker";
    case Kind::loader: return "loader";
    case Kind::audio: return "audio";
    case Kind::profiler: return "profiler";
    case Kind::resolve: return "resolve";
    }
    return "?";
}

inline constexpr int kGuestBoot = 0x3B;
inline constexpr int kGuestPlay = 0x2C;
inline constexpr int kRender = 0x2C;
inline constexpr int kWorker = 0x3B;
inline constexpr int kLoader = 0x3C;
inline constexpr int kAudio = 0x2B;
inline constexpr int kProfiler = 0x1E;
// nxresolve1: the resolve helper (NWIIU_NX_RESOLVE_AHEAD) on the worker core, below everything else there so it
// runs only while that core would idle: 0x3C (under the time-sliced 0x3B workers) by default, also with
// NWIIU_NX_PRIO=0 (its creation priority would preempt the Cafe worker); c2prio (Cafe worker cooperative 0x30)
// lifts it to 0x31, one step below.
inline constexpr int kResolve = 0x3C;
inline constexpr int kResolveC2 = 0x31;

// Priority to apply when a thread announces `kind`; -1 = leave it. `prio_env` = NWIIU_NX_PRIO.
inline bool priorities_on(const char* prio_env) { return prio_env == nullptr || prio_env[0] != '0'; }

inline int role_priority(Kind kind, bool on) {
    if (!on) return kind == Kind::loader ? kLoader : kind == Kind::resolve ? kResolve : -1;  // nxslow kept the loader step
    switch (kind) {
    case Kind::guest: return kGuestBoot;
    case Kind::render: return kRender;
    case Kind::worker: return kWorker;
    case Kind::loader: return kLoader;
    case Kind::audio: return kAudio;
    case Kind::profiler: return kProfiler;
    case Kind::resolve: return kResolve;
    }
    return -1;
}

// NWIIU_NX_GUEST_PRIO: the guest's priority after the first swap. Default 0x2C; "0"/"off" = stay at 0x3B; a number
// (decimal or 0x..) in 0x1C..0x3F otherwise; anything else = default.
inline int guest_play_priority(const char* env, bool on) {
    if (!on) return -1;
    if (env == nullptr || env[0] == '\0') return kGuestPlay;
    if ((env[0] == '0' && env[1] == '\0') || (env[0] == 'o' && env[1] == 'f')) return -1;
    char* end = nullptr;
    const long v = std::strtol(env, &end, 0);
    if (end == env || *end != '\0' || v < 0x1C || v > 0x3F) return kGuestPlay;
    return static_cast<int>(v);
}

// Boot table: one row per thread that announced a role (the latest values win).
struct Row {
    uint64_t tid{};
    Kind kind{};
    int core{};
    uint32_t mask{};
    int prio{};
    uint32_t rc{};
};

template <size_t N> struct Table {
    Row rows[N]{};
    size_t count{};
    void put(const Row& r) {
        for (size_t i = 0; i < count; ++i) {
            if (rows[i].tid == r.tid) {
                rows[i] = r;
                return;
            }
        }
        if (count < N) rows[count++] = r;
    }
    // Writes one line per row through `line(const char*)`; returns the number of rows.
    template <typename Fn> size_t format(Fn&& line) const {
        char text[160];
        for (size_t i = 0; i < count; ++i) {
            const Row& r = rows[i];
            std::snprintf(text, sizeof text, "nxbest3: thread tid=%llu role=%s core=%d mask=0x%x prio=0x%X rc=0x%x",
                          static_cast<unsigned long long>(r.tid), kind_name(r.kind), r.core, r.mask, r.prio, r.rc);
            line(text);
        }
        return count;
    }
};

// ---- nxcore3 (2026-12-23): placement plans (NWIIU_NX_PLAN), default off ("default" = the code above, unchanged).
//   default  today's placement.
//   c3bg     only when core 3 is usable (probe): pool workers, loaders (mask 0..3 while the guest does not run), the
//            profiler and the audio pump (0x2B) go to core 3; core 2 is left to the Cafe 0+2 worker.
//   c2prio   no core 3 needed: the Cafe 0+2 host worker (every Cafe core worker but the main one) at 0x30, above the
//            0x3B pools. Cooperative: a worker that never blocks starves the pools, so it needs the park words
//            (NWIIU_YIELD_PARK_EVENT or NWIIU_SUSPEND_WAIT); refused (and logged) without them.
enum class Plan : uint8_t { standard = 0, c3bg = 1, c2prio = 2 };
inline constexpr int kCafeWorkerCoop = 0x30;
inline constexpr int kCore3 = 3;

inline const char* plan_name(Plan p) {
    switch (p) {
    case Plan::standard: return "default";
    case Plan::c3bg: return "c3bg";
    case Plan::c2prio: return "c2prio";
    }
    return "?";
}

// NWIIU_NX_PLAN text -> plan. unset/empty/"default"/"0" = default (known); a name = that plan; anything else =
// default with known=false (logged by the caller).
struct PlanParse { Plan plan; bool known; };
inline PlanParse parse_plan(const char* v) {
    if (v == nullptr || v[0] == '\0' || std::strcmp(v, "default") == 0 || std::strcmp(v, "0") == 0) return {Plan::standard, true};
    if (std::strcmp(v, "c3bg") == 0) return {Plan::c3bg, true};
    if (std::strcmp(v, "c2prio") == 0) return {Plan::c2prio, true};
    return {Plan::standard, false};
}

inline bool flag_on(const char* v) { return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0'); }

// Park words (nxpark) on: NWIIU_YIELD_PARK_EVENT or NWIIU_SUSPEND_WAIT.
inline bool park_words_on(const char* yield_park_event, const char* suspend_wait) {
    return flag_on(yield_park_event) || flag_on(suspend_wait);
}

// Probe result: process core mask (svcGetInfo InfoType_CoreMask) and whether core 3 was accepted by
// svcSetThreadCoreMask on the calling thread.
struct CoreProbe {
    uint64_t allowed{};
    bool core3_set_ok{};
    bool core3_usable() const { return (allowed & (1ull << kCore3)) != 0 && core3_set_ok; }
};

struct PlanChoice {
    Plan requested{Plan::standard};
    Plan applied{Plan::standard};
    const char* why{"default"};  // why requested != applied (or "ok")
};

inline PlanChoice resolve_plan(PlanParse req, const CoreProbe& probe, bool park_on) {
    PlanChoice c;
    c.requested = req.plan;
    if (!req.known) { c.why = "unknown plan name"; return c; }
    switch (req.plan) {
    case Plan::standard: c.why = "ok"; return c;
    case Plan::c3bg:
        if (!probe.core3_usable()) { c.why = "core 3 not available (mask/probe)"; return c; }
        c.applied = Plan::c3bg; c.why = "ok"; return c;
    case Plan::c2prio:
        if (!park_on) { c.why = "needs NWIIU_YIELD_PARK_EVENT or NWIIU_SUSPEND_WAIT"; return c; }
        c.applied = Plan::c2prio; c.why = "ok"; return c;
    }
    return c;
}

// Placement of one host thread: core (ideal), affinity mask, priority override (-1 = keep the role priority).
struct Place { int core; uint32_t mask; int prio; };

// `base` = what the standard code would pick for `kind`. cafe_worker = a Cafe core worker other than the main one.
inline Place place(Plan applied, Kind kind, bool cafe_worker, Place base) {
    if (applied == Plan::c2prio) {
        if (cafe_worker && kind == Kind::worker) base.prio = kCafeWorkerCoop;
        if (kind == Kind::resolve) base.prio = kResolveC2;
        return base;
    }
    if (applied == Plan::c3bg) {
        switch (kind) {
        case Kind::worker:
            if (!cafe_worker) base = {kCore3, 1u << kCore3, base.prio};
            break;
        case Kind::loader: base = {kCore3, 0xFu, base.prio}; break;  // loaders: all four while the guest is not running
        case Kind::audio: base = {kCore3, 1u << kCore3, kAudio}; break;
        case Kind::profiler: base = {kCore3, 1u << kCore3, base.prio}; break;
        default: break;
        }
    }
    return base;
}

// "nxcore: ..." boot lines (pure formatting so the tests pin them).
inline void format_probe(const CoreProbe& p, uint64_t prio_mask, int set_rc, char* out, size_t n) {
    std::snprintf(out, n, "nxcore: allowed cores=0x%llx prio=0x%llx try core3 rc=0x%x -> core3 %s",
                  static_cast<unsigned long long>(p.allowed), static_cast<unsigned long long>(prio_mask), set_rc,
                  p.core3_usable() ? "usable" : "unavailable");
}
inline void format_choice(const PlanChoice& c, bool park_on, char* out, size_t n) {
    std::snprintf(out, n, "nxcore: plan=%s requested=%s park=%s (%s)", plan_name(c.applied), plan_name(c.requested),
                  park_on ? "on" : "off", c.why);
}

}  // namespace nwii::nx::threadplan
