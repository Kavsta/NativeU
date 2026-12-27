#pragma once
// yoshiwaits (2026-12-26): NWIIU_NX_WAIT_SITES=1 (default off), per-call-site wait counters.
//
// Why: on the Switch the Yoshi main thread parks ~21 ms/f, render 61 % and cafe0 67 % of their samples; every frame
// has 160-200 cv waits and 400-640 contended mutex acquisitions (nxslow yoshimain). The sampler sees the syscall
// (svcWaitProcessWideKeyAtomic, svcArbitrateLock), not WHICH wait it is or WHO ended it. This census answers both.
//
// What is a site: key = (thread role, tag, kind, pc). role = thrcensus role (main / render / cafe0 / audio / pool).
// tag = which runtime wait the thread is inside (TagScope; every thrcensus::Scope sets the matching tag, plus the
// resolve baton): a wait with tag kNone is not one of our tagged runtime waits (libstdc++ / libnx / shim code, the
// GPU fence, ...). kind = cv (svcWaitProcessWideKeyAtomic), mutex (contended libnx mutexLock = svcArbitrateLock),
// arb (svcWaitForAddress, park_word.h), sync (svcWaitSynchronization), sleep (svcSleepThread), spin (CPU spent in
// our spin-then-park loops before or instead of a park). pc = the caller of the wrapped libnx call (Switch linker
// wraps, nx_count_wrap.cpp); pc1 = one frame further up when the frame chain is usable (first seen, a hint only).
//
// Time split, per site and per role: spin_us = CPU burned spinning (our loops: gate / GX2 hand-off lock spin, big
// gate spin, idle-worker kick spin, render ring relax spins); park_us = wall time inside the kernel wait (off CPU);
// sys/f = number of kernel waits (each one costs a syscall, a scheduler pass and usually an IPI to wake).
// Wake matrix: per frame, which role's signal / unlock ended a wait of which role (cv: by the condvar address, mutex:
// by the mutex address; last signaller of the same object wins, approximate on purpose); tmo = waits that ended by
// timeout; unk = ended with no signal seen on that object (spurious, or signalled through an unwrapped path).
//
// Beat line (nx_main bench window): nxwait: top=<role>/<tag>/<kind>@+<pc-base>:n=<calls/f>,us=<us/f>[,c=+<pc1>];...
//   park_us=<role>:<us/f>,... spin_us=<role>:.. sys=<role>:<n/f>,.. ours_us=<us/f tagged park+spin> other_us=<us/f>
//   tags=<role>:<tag>=<park>/<spin>,.. wake=<a>><b>:<n/f>,.. tmo=<role>:<n/f> unk=.. drop=<n>
// Word off: every hook is one relaxed load and a branch. Fixed table, no allocation on the note path (the wrapped
// malloc lock calls into here).
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "runtime/fast_clock.h"

namespace nwii::runtime::waitsite {

// Tags 1..7 = thrcensus causes + 1 (thr_census.h Cause order), then our extra runtime waits.
enum Tag : uint8_t { kNone = 0, kMalloc, kGate, kIdle, kGx2, kRing, kFence, kOther, kBaton, kTags };
enum Kind : uint8_t { kCv = 0, kMutex, kArb, kSync, kSleep, kSpin, kKinds };
inline constexpr unsigned kRoles = 6;  // thrcensus::kRoles
inline constexpr unsigned kSlots = 1024;

inline const char* tag_name(unsigned t) {
    static constexpr const char* n[kTags] = {"-", "malloc", "gate", "idle", "gx2", "ring", "fence", "other", "baton"};
    return t < kTags ? n[t] : "?";
}
inline const char* kind_name(unsigned k) {
    static constexpr const char* n[kKinds] = {"cv", "mutex", "arb", "sync", "sleep", "spin"};
    return k < kKinds ? n[k] : "?";
}
inline const char* role_name(unsigned r) {
    static constexpr const char* n[kRoles] = {"unk", "main", "render", "cafe0", "audio", "pool"};
    return r < kRoles ? n[r] : "?";
}

inline std::atomic<bool> g_on{false};
inline bool on() { return g_on.load(std::memory_order_relaxed); }
inline void set_on(bool v) { g_on.store(v, std::memory_order_relaxed); }
inline void init_from_env() {
    const char* v = std::getenv("NWIIU_NX_WAIT_SITES");
    set_on(v != nullptr && v[0] == '1' && v[1] == '\0');
}

inline thread_local uint8_t t_tag = kNone;
inline uint8_t current_tag() { return t_tag; }

// Innermost tag wins (the gate re-take inside an idle park is a gate wait). No-op while the word is off.
class TagScope {
public:
    explicit TagScope(uint8_t tag) {
        if (!on()) return;
        prev_ = t_tag;
        t_tag = tag;
        set_ = true;
    }
    ~TagScope() {
        if (set_) t_tag = prev_;
    }
    TagScope(const TagScope&) = delete;
    TagScope& operator=(const TagScope&) = delete;

private:
    uint8_t prev_ = kNone;
    bool set_ = false;
};

// ---- key layout: bit 63 = used, role 3 bits (56..58), tag 4 bits (51..54), kind 3 bits (48..50), pc 48 bits
inline uint64_t make_key(uint8_t role, uint8_t tag, uint8_t kind, uintptr_t pc) {
    return (uint64_t{1} << 63) | (uint64_t{role & 7u} << 56) | (uint64_t{tag & 15u} << 51) |
           (uint64_t{kind & 7u} << 48) | (static_cast<uint64_t>(pc) & 0xFFFFFFFFFFFFull);
}
inline uint8_t key_role(uint64_t k) { return static_cast<uint8_t>((k >> 56) & 7u); }
inline uint8_t key_tag(uint64_t k) { return static_cast<uint8_t>((k >> 51) & 15u); }
inline uint8_t key_kind(uint64_t k) { return static_cast<uint8_t>((k >> 48) & 7u); }
inline uint64_t key_pc(uint64_t k) { return k & 0xFFFFFFFFFFFFull; }

struct Slot {
    std::atomic<uint64_t> key{0}, n{0}, ns{0}, pc1{0};
};
inline Slot g_slots[kSlots];
inline std::atomic<uint64_t> g_dropped{0};

// Wake attribution: last signaller role (+1) per hashed object address.
inline constexpr unsigned kObj = 512;
inline std::atomic<uint8_t> g_waker[kObj];
inline std::atomic<uint64_t> g_wake[kRoles][kRoles];
inline std::atomic<uint64_t> g_timeouts[kRoles];
inline std::atomic<uint64_t> g_unknown[kRoles];

inline uint64_t mix(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    return x;
}
inline unsigned obj_index(const void* o) {
    return static_cast<unsigned>(mix(reinterpret_cast<uintptr_t>(o)) & (kObj - 1));
}

inline void reset_for_test() {
    for (auto& s : g_slots) {
        s.key.store(0);
        s.n.store(0);
        s.ns.store(0);
        s.pc1.store(0);
    }
    g_dropped.store(0);
    for (auto& w : g_waker) w.store(0);
    for (auto& r : g_wake)
        for (auto& c : r) c.store(0);
    for (auto& t : g_timeouts) t.store(0);
    for (auto& u : g_unknown) u.store(0);
    t_tag = kNone;
}

inline void add_key(uint64_t key, uint64_t ns, uintptr_t pc1) {
    const unsigned h = static_cast<unsigned>(mix(key) & (kSlots - 1));
    for (unsigned i = 0; i < 32; ++i) {
        Slot& s = g_slots[(h + i) & (kSlots - 1)];
        uint64_t k = s.key.load(std::memory_order_acquire);
        if (k == 0) {
            uint64_t expected = 0;
            if (s.key.compare_exchange_strong(expected, key, std::memory_order_acq_rel)) {
                k = key;
                if (pc1 != 0) s.pc1.store(pc1, std::memory_order_relaxed);
            } else {
                k = expected;
            }
        }
        if (k == key) {
            s.n.fetch_add(1, std::memory_order_relaxed);
            s.ns.fetch_add(ns, std::memory_order_relaxed);
            return;
        }
    }
    g_dropped.fetch_add(1, std::memory_order_relaxed);
}

// One wait of `kind` that took `ns` (wall). pc = caller of the wrapped call, pc1 = one frame up (0 = unknown).
inline void note(Kind kind, uint8_t role, uint64_t ns, uintptr_t pc, uintptr_t pc1 = 0) {
    if (!on()) return;
    add_key(make_key(role < kRoles ? role : 0, t_tag, kind, pc), ns, pc1);
}
// CPU spent spinning in one of our spin-then-park loops (site = the current tag; pc 0).
inline void note_spin(uint8_t role, uint64_t ns) {
    if (!on() || ns == 0) return;
    add_key(make_key(role < kRoles ? role : 0, t_tag, kSpin, 0), ns, 0);
}
// Times one spin loop (CPU, not a park) when the word is on; stop() before the loop's park, else the destructor.
class SpinTimer {
public:
    SpinTimer(uint8_t role, uint8_t tag) : t0_(on() ? fastclock::ticks() : 0), role_(role), tag_(tag) {}
    void stop() {
        if (t0_ == 0) return;
        const uint64_t ns = fastclock::tick_ns(fastclock::ticks() - t0_);
        t0_ = 0;
        const uint8_t prev = t_tag;
        if (prev == kNone) t_tag = tag_;  // an enclosing tag (gate inside idle, ...) keeps the site
        note_spin(role_, ns);
        t_tag = prev;
    }
    ~SpinTimer() { stop(); }
    SpinTimer(const SpinTimer&) = delete;
    SpinTimer& operator=(const SpinTimer&) = delete;

private:
    uint64_t t0_;
    uint8_t role_, tag_;
};

// A signal / unlock that hands `obj` to a waiter.
inline void note_signal(uint8_t role, const void* obj) {
    if (!on()) return;
    g_waker[obj_index(obj)].store(static_cast<uint8_t>((role < kRoles ? role : 0) + 1), std::memory_order_relaxed);
}
// A wait on `obj` ended (timed_out = by its timeout).
inline void note_woken(uint8_t role, const void* obj, bool timed_out) {
    if (!on()) return;
    const unsigned r = role < kRoles ? role : 0;
    if (timed_out) {
        g_timeouts[r].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint8_t w = g_waker[obj_index(obj)].load(std::memory_order_relaxed);
    if (w == 0) {
        g_unknown[r].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_wake[w - 1][r].fetch_add(1, std::memory_order_relaxed);
}

// ---- reporting (bench window thread)
struct Entry {
    uint64_t key{}, n{}, ns{}, pc1{};
};
struct Snapshot {
    std::vector<Entry> entries;
    uint64_t wake[kRoles][kRoles]{};
    uint64_t timeouts[kRoles]{}, unknown[kRoles]{};
    uint64_t dropped{};
};
inline Snapshot snapshot() {
    Snapshot s;
    for (const Slot& sl : g_slots) {
        const uint64_t k = sl.key.load(std::memory_order_acquire);
        if (k == 0) continue;
        s.entries.push_back({k, sl.n.load(std::memory_order_relaxed), sl.ns.load(std::memory_order_relaxed),
                             sl.pc1.load(std::memory_order_relaxed)});
    }
    for (unsigned a = 0; a < kRoles; ++a) {
        for (unsigned b = 0; b < kRoles; ++b) s.wake[a][b] = g_wake[a][b].load(std::memory_order_relaxed);
        s.timeouts[a] = g_timeouts[a].load(std::memory_order_relaxed);
        s.unknown[a] = g_unknown[a].load(std::memory_order_relaxed);
    }
    s.dropped = g_dropped.load(std::memory_order_relaxed);
    return s;
}

// cur - prev per entry (entries never disappear; prev may lack new keys).
inline std::vector<Entry> delta(const Snapshot& prev, const Snapshot& cur) {
    std::vector<Entry> out;
    out.reserve(cur.entries.size());
    for (const Entry& e : cur.entries) {
        Entry d = e;
        for (const Entry& p : prev.entries)
            if (p.key == e.key) {
                d.n -= p.n;
                d.ns -= p.ns;
                break;
            }
        if (d.n != 0 || d.ns != 0) out.push_back(d);
    }
    return out;
}

struct Totals {
    uint64_t spin_ns[kRoles]{}, park_ns[kRoles]{}, sys_calls[kRoles]{};
    uint64_t tag_spin_ns[kRoles][kTags]{}, tag_park_ns[kRoles][kTags]{};
    uint64_t ours_ns{}, other_ns{};
};
inline Totals totals_of(const std::vector<Entry>& d) {
    Totals t;
    for (const Entry& e : d) {
        const unsigned r = key_role(e.key) < kRoles ? key_role(e.key) : 0;
        const unsigned tag = key_tag(e.key) < kTags ? key_tag(e.key) : 0;
        if (key_kind(e.key) == kSpin) {
            t.spin_ns[r] += e.ns;
            t.tag_spin_ns[r][tag] += e.ns;
        } else {
            t.park_ns[r] += e.ns;
            t.tag_park_ns[r][tag] += e.ns;
            t.sys_calls[r] += e.n;
        }
        (tag != kNone ? t.ours_ns : t.other_ns) += e.ns;
    }
    return t;
}
inline Totals totals(const Snapshot& prev, const Snapshot& cur) { return totals_of(delta(prev, cur)); }

// One beat line body (without the "nxwait: " prefix), per frame since `last` (updated to now). base = image base
// subtracted from pcs (0 = raw). top_n sites by total time.
inline std::string take_line(Snapshot& last, uint64_t frames, uintptr_t base, unsigned top_n) {
    Snapshot cur = snapshot();
    std::vector<Entry> d = delta(last, cur);
    const double f = frames ? static_cast<double>(frames) : 1.0;
    std::sort(d.begin(), d.end(), [](const Entry& a, const Entry& b) { return a.ns > b.ns; });
    std::string out = "top=";
    char b[160];
    const auto rel = [base](uint64_t pc) -> unsigned long long {
        return static_cast<unsigned long long>(pc >= base ? pc - base : pc);
    };
    if (d.empty()) out += "-";
    for (unsigned i = 0; i < d.size() && i < top_n; ++i) {
        const Entry& e = d[i];
        std::snprintf(b, sizeof b, "%s%s/%s/%s@+0x%llx:n=%.1f,us=%.1f", i ? ";" : "", role_name(key_role(e.key)),
                      tag_name(key_tag(e.key)), kind_name(key_kind(e.key)), rel(key_pc(e.key)), e.n / f,
                      e.ns / 1000.0 / f);
        out += b;
        if (e.pc1 != 0) {
            std::snprintf(b, sizeof b, ",c=+0x%llx", rel(e.pc1));
            out += b;
        }
    }
    const Totals t = totals_of(d);
    const auto per_role = [&](const char* name, const uint64_t* v, double scale) {
        out += ' ';
        out += name;
        out += '=';
        bool any = false;
        for (unsigned r = 0; r < kRoles; ++r) {
            if (v[r] == 0) continue;
            std::snprintf(b, sizeof b, "%s%s:%.1f", any ? "," : "", role_name(r), v[r] / scale / f);
            out += b;
            any = true;
        }
        if (!any) out += '-';
    };
    per_role("park_us", t.park_ns, 1000.0);
    per_role("spin_us", t.spin_ns, 1000.0);
    per_role("sys", t.sys_calls, 1.0);
    std::snprintf(b, sizeof b, " ours_us=%.1f other_us=%.1f tags=", t.ours_ns / 1000.0 / f,
                  t.other_ns / 1000.0 / f);
    out += b;
    bool any = false;
    for (unsigned r = 0; r < kRoles; ++r)
        for (unsigned tag = 1; tag < kTags; ++tag) {
            if (t.tag_park_ns[r][tag] == 0 && t.tag_spin_ns[r][tag] == 0) continue;
            std::snprintf(b, sizeof b, "%s%s:%s=%.0f/%.0f", any ? "," : "", role_name(r), tag_name(tag),
                          t.tag_park_ns[r][tag] / 1000.0 / f, t.tag_spin_ns[r][tag] / 1000.0 / f);
            out += b;
            any = true;
        }
    if (!any) out += '-';
    out += " wake=";
    any = false;
    for (unsigned a = 0; a < kRoles; ++a)
        for (unsigned c = 0; c < kRoles; ++c) {
            const uint64_t n = cur.wake[a][c] - last.wake[a][c];
            if (n == 0) continue;
            std::snprintf(b, sizeof b, "%s%s>%s:%.1f", any ? "," : "", role_name(a), role_name(c), n / f);
            out += b;
            any = true;
        }
    if (!any) out += '-';
    uint64_t tmo[kRoles], unk[kRoles];
    for (unsigned r = 0; r < kRoles; ++r) {
        tmo[r] = cur.timeouts[r] - last.timeouts[r];
        unk[r] = cur.unknown[r] - last.unknown[r];
    }
    per_role("tmo", tmo, 1.0);
    per_role("unk", unk, 1.0);
    std::snprintf(b, sizeof b, " drop=%llu", static_cast<unsigned long long>(cur.dropped));
    out += b;
    last = std::move(cur);
    return out;
}

}  // namespace nwii::runtime::waitsite
