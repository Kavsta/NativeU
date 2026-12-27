#pragma once
// nxsync28 (fable28-sync): per-role thread accounting, two words, both default off.
//   NWIIU_NX_THREAD_CPU=1    one "thr:" line per 300 swaps: CPU ms/f per role (thread_cpu.h reads the clock).
//   NWIIU_NX_BLOCK_CENSUS=1  one "blk:" line per 300 swaps: per role, count and wall us per frame of every
//                            blocking call by cause (this header).
// Roles: main = the host worker that serves Cafe core 1 (guest main thread), cafe0 = the other guest worker(s),
// render, audio (output pump / AX offload), pool (background threads). A thread's role is set where it already
// announces itself (threadrole::apply) or, for the guest workers, in Machine::host_worker.
// Header only, no platform includes: thread_role.h pulls it in.
#include <array>
#include "runtime/fast_clock.h"  // nxcapdiet
#include "runtime/tp_census.h"   // nxswhd49: NWIIU_NX_TP_CENSUS role blocks
#include "runtime/wait_sites.h"  // yoshiwaits: every Scope tags its waits (NWIIU_NX_WAIT_SITES)
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::thrcensus {

enum Role : uint8_t { kNone = 0, kMain, kRender, kCafe0, kAudio, kPool, kRoles };
static_assert(kRoles == tpcensus::kRoles, "nxswhd49: tp census blocks mirror the census roles");
enum Cause : uint8_t { kMalloc = 0, kGate, kIdle, kGx2, kRing, kFence, kOther, kCauses };
static_assert(waitsite::kMalloc == kMalloc + 1 && waitsite::kOther == kOther + 1 && waitsite::kRoles == kRoles,
              "yoshiwaits: wait-site tags mirror the census causes and roles");

inline const char* role_name(uint32_t r) {
    static constexpr const char* n[kRoles] = {"unk", "main", "render", "cafe0", "audio", "pool"};
    return r < kRoles ? n[r] : "?";
}
inline const char* cause_name(uint32_t c) {
    static constexpr const char* n[kCauses] = {"malloc", "gate", "idle", "gx2", "ring", "fence", "other"};
    return c < kCauses ? n[c] : "?";
}

inline bool flag_from(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// Plain flags (no lazy getenv): the Switch lock wrappers read them before libnx is fully up.
inline std::atomic<bool> g_cpu_on{false};
inline std::atomic<bool> g_block_on{false};
inline bool cpu_on() { return g_cpu_on.load(std::memory_order_relaxed); }
inline bool block_on() { return g_block_on.load(std::memory_order_relaxed); }
inline void init_from_env() {
    g_cpu_on.store(flag_from(std::getenv("NWIIU_NX_THREAD_CPU")), std::memory_order_relaxed);
    g_block_on.store(flag_from(std::getenv("NWIIU_NX_BLOCK_CENSUS")), std::memory_order_relaxed);
}

inline thread_local uint8_t t_role = kNone;
inline void set_role(Role r) {
    t_role = r;
    tpcensus::attach(r);  // nxswhd49: no-op unless NWIIU_NX_TP_CENSUS=1
}

// Cumulative (monotonic): every reader keeps its own previous snapshot.
inline std::array<std::atomic<uint64_t>, kRoles> g_cpu_ns{};
struct Cell {
    std::atomic<uint64_t> n{}, ns{};
};
inline std::array<std::array<Cell, kCauses>, kRoles> g_cells{};

struct Snapshot {
    std::array<uint64_t, kRoles> cpu_ns{};
    std::array<std::array<uint64_t, kCauses>, kRoles> n{}, ns{};
};
inline Snapshot snapshot() {
    Snapshot s;
    for (uint32_t r = 0; r < kRoles; ++r) {
        s.cpu_ns[r] = g_cpu_ns[r].load(std::memory_order_relaxed);
        for (uint32_t c = 0; c < kCauses; ++c) {
            s.n[r][c] = g_cells[r][c].n.load(std::memory_order_relaxed);
            s.ns[r][c] = g_cells[r][c].ns.load(std::memory_order_relaxed);
        }
    }
    return s;
}

inline uint64_t wall_ns() {
    return fastclock::mono_ns();  // nxcapdiet NWIIU_NX_FAST_CLOCK (steady_clock when off)
}

// One blocking call. A scope inside another one is ignored (the outer cause owns the time: a std::mutex taken
// inside a gate or malloc wait), except a gate / GX2 wait inside an idle park (the park's re-take of the gate):
// that time is booked under gate / gx2 and taken off the park. min_ns: shorter calls are not counted
// (an uncontended malloc lock is not a wait).
class Scope {
public:
    explicit Scope(Cause cause, uint64_t min_ns = 0)
        : tag_(static_cast<uint8_t>(cause + 1)), cause_(cause), min_ns_(min_ns) {
        if (!block_on()) return;
        Scope* outer = current();
        if (outer != nullptr && !(outer->cause_ == kIdle && (cause == kGate || cause == kGx2))) return;
        outer_ = outer;
        current() = this;
        active_ = true;
        t0_ = wall_ns();
    }
    ~Scope() {
        if (!active_) return;
        const uint64_t total = wall_ns() - t0_;
        current() = outer_;
        if (total < min_ns_) return;
        if (outer_ != nullptr) outer_->child_ns_ += total;
        Cell& cell = g_cells[t_role < kRoles ? t_role : 0][cause_];
        cell.n.fetch_add(1, std::memory_order_relaxed);
        cell.ns.fetch_add(total > child_ns_ ? total - child_ns_ : 0, std::memory_order_relaxed);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    static Scope*& current() {
        static thread_local Scope* s = nullptr;
        return s;
    }
    waitsite::TagScope tag_;  // yoshiwaits: independent of block_on (no-op with NWIIU_NX_WAIT_SITES off)
    Cause cause_;
    uint64_t min_ns_;
    uint64_t t0_ = 0, child_ns_ = 0;
    Scope* outer_ = nullptr;
    bool active_ = false;
};

// "thr: swap=N wall_ms/f=.. main=.. render=.. cafe0=.. audio=.. pool=.." (CPU ms per frame).
inline std::string thr_line(uint64_t swap, uint64_t frames, uint64_t wall, const Snapshot& now, const Snapshot& prev) {
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    const auto ms = [&](uint32_t r) { return static_cast<double>(now.cpu_ns[r] - prev.cpu_ns[r]) / f / 1e6; };
    char buf[240];
    std::snprintf(buf, sizeof buf,
                  "thr: swap=%llu wall_ms/f=%.2f main=%.2f render=%.2f cafe0=%.2f audio=%.2f pool=%.2f",
                  static_cast<unsigned long long>(swap), static_cast<double>(wall) / f / 1e6, ms(kMain), ms(kRender),
                  ms(kCafe0), ms(kAudio), ms(kPool));
    return buf;
}

// "blk: swap=N main=malloc:n/us,gate:n/us,... cafe0=... render=..." (count and wall us per frame). main, cafe0 and
// render are always printed; audio, pool and unk only when they waited.
inline std::string blk_line(uint64_t swap, uint64_t frames, const Snapshot& now, const Snapshot& prev) {
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string out = "blk: swap=" + std::to_string(swap);
    for (const Role r : {kMain, kCafe0, kRender, kAudio, kPool, kNone}) {
        uint64_t total = 0;
        for (uint32_t c = 0; c < kCauses; ++c) total += now.n[r][c] - prev.n[r][c];
        if (total == 0 && r != kMain && r != kCafe0 && r != kRender) continue;
        out += ' ';
        out += role_name(r);
        out += '=';
        for (uint32_t c = 0; c < kCauses; ++c) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%s%s:%.1f/%.0f", c ? "," : "", cause_name(c),
                          static_cast<double>(now.n[r][c] - prev.n[r][c]) / f,
                          static_cast<double>(now.ns[r][c] - prev.ns[r][c]) / f / 1e3);
            out += buf;
        }
    }
    return out;
}

}  // namespace nwii::runtime::thrcensus
