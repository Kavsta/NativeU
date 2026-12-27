#pragma once
// nxcore3nsp (2026-12-26): NWIIU_NX_CORE3=<worker|audio|helper|cafe2|off>[,...] (default off). Which host threads go to
// the fourth CPU core when the process may use it. Pure (no libnx), unit tested in tests/nx_core3_test.cpp; applied
// in nx_platform.cpp (role_hook, guest_core_hook, live_set_word).
//
// Core 3 exists for us only when the process NPDM allows it: the installed forwarder NSP (highest_cpu_id 3, program
// id 0500A5C4E5330000) does, the hbloader title takeover does not (svcSetThreadCoreMask rc 0xe201, hw41..hw59).
// The always-on probe (nx_platform.cpp probe_cores_and_plan) decides; without core 3 every use falls back to the
// normal placement and the boot line says why:
//   nxcore3: avail=<0|1> rc=0x<probe rc> mask=0x<process core mask> want=<requested> use=<applied> (<why>)
// Uses:
//   worker  pool workers (not the Cafe workers, not the shader pool with its own NWIIU_NX_SHADER_CORE): core 3 only.
//           Boot only (pool threads come and go; no handle list): refused as a live word.
//   audio   the audio pump (0x2B) on core 3 (frees the worker core for the Cafe 0/2 worker). Live.
//   helper  the resolve helper (NWIIU_NX_RESOLVE_AHEAD) on core 3 at its normal priority. Live.
//   cafe2   every non-main Cafe host worker on core 3: with NWIIU_GUEST_CORES=2 (NWIIU_NX_WORKER_CORE) that is the
//           one worker serving Cafe cores 0+2, with GUEST_CORES=3 the Cafe 0 and Cafe 2 workers. Live.
// Applied after NWIIU_NX_PLAN (c3bg / c2prio) and before NWIIU_NX_SHADER_CORE.
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace nwii::nx::core3 {

enum Use : uint8_t { kWorker = 1, kAudio = 2, kHelper = 4, kCafe2 = 8 };
inline constexpr uint8_t kAll = kWorker | kAudio | kHelper | kCafe2;
inline constexpr uint8_t kLive = kAudio | kHelper | kCafe2;  // can move at run time (threads with a known handle)
inline constexpr int kCore = 3;
inline constexpr uint32_t kMask = 1u << kCore;

struct Parse {
    uint8_t uses{};
    bool ok{true};   // false: an unknown name (the known ones still count)
    char bad[24]{};  // first unknown name
};

// "", nullptr, "off", "0", "none" -> 0. Otherwise a comma list of names (spaces ignored); "all" = every use.
inline Parse parse(const char* v) {
    Parse p;
    if (v == nullptr) return p;
    const char* s = v;
    while (*s) {
        while (*s == ' ' || *s == ',') ++s;
        if (!*s) break;
        const char* e = s;
        while (*e && *e != ',' && *e != ' ') ++e;
        const size_t n = static_cast<size_t>(e - s);
        auto is = [&](const char* w) { return std::strlen(w) == n && std::strncmp(s, w, n) == 0; };
        if (is("off") || is("0") || is("none")) {
        } else if (is("worker")) p.uses |= kWorker;
        else if (is("audio")) p.uses |= kAudio;
        else if (is("helper")) p.uses |= kHelper;
        else if (is("cafe2")) p.uses |= kCafe2;
        else if (is("all")) p.uses |= kAll;
        else if (p.ok) {
            p.ok = false;
            std::snprintf(p.bad, sizeof p.bad, "%.*s", static_cast<int>(n < 20 ? n : 20), s);
        }
        s = e;
    }
    return p;
}

// Names of a use set, "off" when empty ("audio,cafe2").
inline void names(uint8_t uses, char* out, size_t n) {
    if (n == 0) return;
    out[0] = '\0';
    if (uses == 0) {
        std::snprintf(out, n, "off");
        return;
    }
    static constexpr struct { uint8_t bit; const char* name; } kNames[] = {
        {kWorker, "worker"}, {kAudio, "audio"}, {kHelper, "helper"}, {kCafe2, "cafe2"}};
    size_t len = 0;
    for (const auto& k : kNames) {
        if (!(uses & k.bit)) continue;
        const int w = std::snprintf(out + len, n - len, "%s%s", len ? "," : "", k.name);
        if (w < 0 || static_cast<size_t>(w) >= n - len) break;
        len += static_cast<size_t>(w);
    }
}

struct Choice {
    uint8_t requested{};
    uint8_t applied{};
    const char* why{"off"};
};

// core3_usable = the probe's answer (bit 3 in the process core mask AND svcSetThreadCoreMask(core 3) succeeded).
inline Choice resolve(const Parse& p, bool core3_usable) {
    Choice c;
    c.requested = p.uses;
    if (p.uses == 0) {
        c.why = p.ok ? "off" : "unknown name, off";
        return c;
    }
    if (!core3_usable) {
        c.why = "core 3 unavailable: normal placement";
        return c;
    }
    c.applied = p.uses;
    c.why = p.ok ? "ok" : "ok (unknown name ignored)";
    return c;
}

// Live change (debug server): only kLive uses may change at run time. `now` = applied set, `want` = parsed request.
// Returns the new applied set, or -1 with `why` set when refused.
inline int live_change(uint8_t now, const Parse& want, bool core3_usable, const char** why) {
    if (!want.ok) { *why = "unknown name"; return -1; }
    if (((want.uses ^ now) & kWorker) != 0) { *why = "worker is boot only"; return -1; }
    if (want.uses != 0 && (want.uses & ~kWorker) != 0 && !core3_usable) { *why = "core 3 unavailable"; return -1; }
    *why = "ok";
    return want.uses;
}

// Thread kinds the planner knows (mirrors threadplan::Kind without the include).
enum class Who : uint8_t { pool_worker, audio, helper, cafe_worker, other };

struct Where {
    int core;
    uint32_t mask;
};

// Placement after the core-3 word: `base` = what the normal code (and NWIIU_NX_PLAN) chose.
inline Where place(uint8_t applied, Who who, Where base) {
    switch (who) {
    case Who::pool_worker: return (applied & kWorker) ? Where{kCore, kMask} : base;
    case Who::audio: return (applied & kAudio) ? Where{kCore, kMask} : base;
    case Who::helper: return (applied & kHelper) ? Where{kCore, kMask} : base;
    case Who::cafe_worker: return (applied & kCafe2) ? Where{kCore, kMask} : base;
    case Who::other: return base;
    }
    return base;
}

inline void format_line(bool avail, int probe_rc, uint64_t process_mask, const Choice& c, char* out, size_t n) {
    char want[48], use[48];
    names(c.requested, want, sizeof want);
    names(c.applied, use, sizeof use);
    std::snprintf(out, n, "nxcore3: avail=%d rc=0x%x mask=0x%llx want=%s use=%s (%s)", avail ? 1 : 0, probe_rc,
                  static_cast<unsigned long long>(process_mask), want, use, c.why);
}

}  // namespace nwii::nx::core3
