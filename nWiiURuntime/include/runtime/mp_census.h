#pragma once
// nxmpcensus (fablehalf brief A): NWIIU_NX_MP_CENSUS=1 (default off; counters only). One line per 300 swaps:
//   mp: swap= frames= forks/f= tasks/f= t1=<tasks>/<us> t0= t2= late0_us= late2_us= both_us=
//       join=<kind>:<n>/<us>@<object>,... wait=<kind>:<n>/<us>@<object>,... run=<thread>:<us>,...
// tK = MP tasks run on Cafe core K per frame and the wall us inside their bodies. A fork = an MP task queue that had
// no unclaimed or running task gets work while runnable. lateK = mean us from fork start to core K's first claim.
// both_us = us/f a host worker with two Cafe cores ran one of them while a thread of the other was ready.
// join = what the guest main thread was blocked on when the worker serving Cafe core 1 was idle >= 250 us (object =
// the call's r3, the one with the most time in that kind). run = the guest threads the other workers ran meanwhile.
// wait = the same over EVERY park, however short: MPWaitTaskQ is a 0.05 ms sleep-poll loop, so a long task-queue wait
// is many short parks that join= never sees.
// Word off: callers skip on on(), nothing is read or written. Times are passed in (tests use synthetic ones).
// Kept out of machine.h (header closure of the generated shards).
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nwii::runtime::mpcensus {

inline bool& on_ref() {
    static bool v = [] {
        const char* e = std::getenv("NWIIU_NX_MP_CENSUS");
        return e != nullptr && e[0] == '1' && e[1] == '\0';
    }();
    return v;
}
inline bool on() { return on_ref(); }

// Test hook (negative control): 1 = claims record no lateness, 2 = every block is booked as "other".
inline int& fault_for_test() {
    static int f = 0;
    return f;
}

inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

enum Kind : uint32_t { kNone, kRdv, kTaskQ, kJoin, kMsg, kEvent, kSleep, kMutex, kCond, kSema, kGx2, kOther, kKinds };
inline constexpr const char* kKindName[kKinds] = {"none", "rdv",   "MPWaitTaskQ", "join", "msg", "event",
                                                  "sleep", "mutex", "cond",       "sema", "gx2", "other"};
inline constexpr uint64_t kLongParkNs = 250'000;
inline constexpr uint64_t kSwapWindow = 300;
inline constexpr uint32_t kWorkers = 3, kCores = 3;

// The blocking import a thread is in -> wait kind.
inline Kind kind_of(std::string_view s) {
    const auto has = [s](std::string_view p) { return s.find(p) != std::string_view::npos; };
    if (has("Rendezvous")) return kRdv;
    if (has("MPWaitTaskQ") || has("MPTermTaskQ")) return kTaskQ;
    if (has("JoinThread")) return kJoin;
    if (has("Message")) return kMsg;
    if (has("Event")) return kEvent;
    if (has("Sleep")) return kSleep;
    if (has("Mutex")) return kMutex;
    if (has("Cond")) return kCond;
    if (has("Semaphore")) return kSema;
    if (s.substr(0, 3) == "GX2") return kGx2;
    return kOther;
}

struct Totals {
    uint64_t forks{};
    std::array<uint64_t, kCores> tasks{}, task_ns{}, late_ns{}, late_n{};
    uint64_t both_ns{};
    std::array<uint64_t, kKinds> join_n{}, join_ns{};
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> join_obj;  // (kind, object) -> ns
    std::array<uint64_t, kKinds> wait_n{}, wait_ns{};            // every park
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> wait_obj;
    std::map<uint32_t, uint64_t> run_ns;                         // guest thread -> ns during long main parks
};

struct State {
    std::mutex m;  // census only: MP task ends may run off the big gate (NWIIU_NX_EXIT_FAST)
    Totals t;
    struct Fork {
        uint64_t start{};
        uint32_t claimed{};
    };
    std::map<uint32_t, Fork> forks;  // by queue address
    struct Block {
        uint32_t kind{kNone}, object{};
    };
    std::map<uint32_t, Block> blocks;  // by guest thread: the last block / sleep
    struct Slice {
        uint32_t thread{};
        uint64_t start{};  // 0 = not running a slice
    };
    std::array<Slice, kWorkers> slice{};
    std::array<uint64_t, kWorkers> both_since{};
    // The main worker's open park.
    int park_worker = -1;
    uint64_t park_t0{};
    Block park_block;
    std::map<uint32_t, uint64_t> park_run;
};
inline State& state() {
    static State s;
    return s;
}

inline Totals snapshot() {
    auto& s = state();
    std::lock_guard g(s.m);
    return s.t;
}
inline void reset_for_test() {
    auto& s = state();
    std::lock_guard g(s.m);
    s.t = {};
    s.forks.clear();
    s.blocks.clear();
    s.slice = {};
    s.both_since = {};
    s.park_worker = -1;
    s.park_run.clear();
}

inline void fork_start(uint32_t queue, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    ++s.t.forks;
    s.forks[queue] = {now, 0};
}
inline void claim(uint32_t queue, uint32_t core, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    const auto it = s.forks.find(queue);
    if (it == s.forks.end() || core >= kCores || (it->second.claimed & (1u << core)) != 0) return;
    it->second.claimed |= 1u << core;
    if (fault_for_test() == 1) return;
    s.t.late_ns[core] += now > it->second.start ? now - it->second.start : 0;
    ++s.t.late_n[core];
}
inline void task_done(uint32_t core, uint64_t start, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    if (core >= kCores) return;
    ++s.t.tasks[core];
    s.t.task_ns[core] += now > start ? now - start : 0;
}

inline void note_block(uint32_t thread, Kind kind, uint32_t object) {
    auto& s = state();
    std::lock_guard g(s.m);
    if (fault_for_test() == 2) kind = kOther;
    s.blocks[thread] = {kind, kind == kSleep ? 0u : object};
}

inline void slice_begin(uint32_t worker, uint32_t thread, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    if (worker < kWorkers) s.slice[worker] = {thread, now};
}
inline void slice_end(uint32_t worker, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    if (worker >= kWorkers || s.slice[worker].start == 0) return;
    if (s.park_worker >= 0 && static_cast<uint32_t>(s.park_worker) != worker) {
        const uint64_t from = std::max(s.slice[worker].start, s.park_t0);
        if (now > from) s.park_run[s.slice[worker].thread] += now - from;
    }
    s.slice[worker] = {};
}

// The worker serving Cafe core 1 goes idle / is back. main_waiting = the guest main thread is blocked or asleep.
inline void park_begin(uint32_t worker, uint32_t main_thread, bool main_waiting, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    s.park_worker = static_cast<int>(worker);
    s.park_t0 = now;
    s.park_block = {};
    if (main_waiting) {
        const auto it = s.blocks.find(main_thread);
        s.park_block = it != s.blocks.end() ? it->second : State::Block{kOther, 0};
    }
    s.park_run.clear();
}
inline void park_end(uint32_t worker, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    if (s.park_worker != static_cast<int>(worker)) return;
    s.park_worker = -1;
    const uint64_t dur = now > s.park_t0 ? now - s.park_t0 : 0;
    const auto k = s.park_block.kind;
    ++s.t.wait_n[k];
    s.t.wait_ns[k] += dur;
    s.t.wait_obj[{k, s.park_block.object}] += dur;
    if (dur >= kLongParkNs) {
        ++s.t.join_n[k];
        s.t.join_ns[k] += dur;
        s.t.join_obj[{k, s.park_block.object}] += dur;
        for (uint32_t w = 0; w < kWorkers; ++w) {  // slices still running
            if (w == worker || s.slice[w].start == 0) continue;
            const uint64_t from = std::max(s.slice[w].start, s.park_t0);
            if (now > from) s.park_run[s.slice[w].thread] += now - from;
        }
        for (const auto& [thread, ns] : s.park_run) s.t.run_ns[thread] += ns;
    }
    s.park_run.clear();
}

// Open / close worker w's "runs one core while a thread of its other core is ready" interval.
inline void both(uint32_t worker, bool open, uint64_t now) {
    auto& s = state();
    std::lock_guard g(s.m);
    if (worker >= kWorkers) return;
    auto& since = s.both_since[worker];
    if (open) {
        if (since == 0) since = now;
    } else if (since != 0) {
        if (now > since) s.t.both_ns += now - since;
        since = 0;
    }
}

// " <name>=<kind>:<n/f>/<us/f>@<object>,..." by time, largest first.
inline std::string kinds_field(const char* name, const std::array<uint64_t, kKinds>& n,
                               const std::array<uint64_t, kKinds>& ns,
                               const std::map<std::pair<uint32_t, uint32_t>, uint64_t>& objects, double f) {
    std::string out = std::string(" ") + name + "=";
    std::vector<std::pair<uint64_t, uint32_t>> kinds;
    for (uint32_t k = 0; k < kKinds; ++k)
        if (n[k] != 0) kinds.push_back({ns[k], k});
    std::sort(kinds.rbegin(), kinds.rend());
    char b[96];
    for (size_t i = 0; i < kinds.size(); ++i) {
        const uint32_t k = kinds[i].second;
        uint32_t object = 0;
        uint64_t best = 0;
        for (const auto& [key, v] : objects)
            if (key.first == k && v > best) {
                best = v;
                object = key.second;
            }
        std::snprintf(b, sizeof b, "%s%s:%.2f/%.0f@%08X", i ? "," : "", kKindName[k], n[k] / f, ns[k] / 1e3 / f, object);
        out += b;
    }
    if (kinds.empty()) out += "-";
    return out;
}

// The window's line (" mp: ..." fields) and a reset of the counters.
inline std::string take_line(uint64_t frames) {
    Totals t;
    {
        auto& s = state();
        std::lock_guard g(s.m);
        std::swap(t, s.t);
    }
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    char b[160];
    std::snprintf(b, sizeof b, " forks/f=%.1f tasks/f=%.1f", t.forks / f, (t.tasks[0] + t.tasks[1] + t.tasks[2]) / f);
    std::string out = b;
    for (const uint32_t c : {1u, 0u, 2u}) {
        std::snprintf(b, sizeof b, " t%u=%.1f/%.0f", c, t.tasks[c] / f, t.task_ns[c] / 1e3 / f);
        out += b;
    }
    for (const uint32_t c : {0u, 2u}) {
        std::snprintf(b, sizeof b, " late%u_us=%.1f", c,
                      t.late_n[c] != 0 ? t.late_ns[c] / 1e3 / static_cast<double>(t.late_n[c]) : 0.0);
        out += b;
    }
    std::snprintf(b, sizeof b, " both_us=%.0f", t.both_ns / 1e3 / f);
    out += b;
    out += kinds_field("join", t.join_n, t.join_ns, t.join_obj, f);
    out += kinds_field("wait", t.wait_n, t.wait_ns, t.wait_obj, f);
    out += " run=";
    std::vector<std::pair<uint64_t, uint32_t>> run;
    for (const auto& [thread, ns] : t.run_ns) run.push_back({ns, thread});
    std::sort(run.rbegin(), run.rend());
    for (size_t i = 0; i < run.size() && i < 4; ++i) {
        std::snprintf(b, sizeof b, "%s%08X:%.0f", i ? "," : "", run[i].second, run[i].first / 1e3 / f);
        out += b;
    }
    if (run.empty()) out += "-";
    return out;
}

}  // namespace nwii::runtime::mpcensus
