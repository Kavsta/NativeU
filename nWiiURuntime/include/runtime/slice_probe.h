#pragma once
// nxprobes (2026-12-24): counter-only probes, default off. Armed with NWIIU_SCHED_PHASE=1 + NWIIU_NX_LOCK_CENSUS=1
// (sched_phase.h); printed at the end of the nxgate: line.
//   " slice_end=<cause>:<n/f>,.."  why each guest slice of the parallel scheduler ended (top 24 by count):
//        budget | terminal | <import> | OSExitThread/<kind>:<entry pc>
//        kind: sync (synchronous callback batch step: default-heap hook, MP task, module entry), cb_begin | cb_aux |
//        cb_final (AX stage callbacks), cb_other (AX frame / alarm / FS / interrupt callbacks), thread (real exit)
//   " thr=create:<entry pc>:<n/f>,..;exit:<entry pc>:<n/f>,.."  guest threads created / ended (top 8 each)
//   " copy=<import>:<calls/f>/<ms/f>ms,gcopy:<ms/f>,kb:<KB/f>,gated:<n/f>,free:<n/f>,sz:<=64|<=256|<=1K|>1K,
//     tbl:empty|miss|hit;.."  memcpy / memmove / OSBlockMove: handler time (= what the big gate is held for),
//     on_guest_copy share, whether the call ran inside the HLE gate, and what the recorded display-list table did
//     with it (empty table / no list touched / a list copied or dropped).
//   " mtx=fast:<n/f>,declined:<n/f>,claims:<n/f>,gated:<n/f>,pins:<n/f>"  nxmutex NWIIU_NX_MUTEX_THIN: thin mutex
//     imports run without the gate / that took it, gated claims of a thin word, publishes that kept the mutex
//     gated (waiters / hand-off / park wait), park pins. Only with the word on.
// Word off: every probe is one bool test on an import path. No state is read or written by the guest.

#include "runtime/exit_fast.h"
#include "runtime/mutex_thin.h"
#include "runtime/sched_phase.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace nwii::runtime::sliceprobe {

inline bool on() { return schedphase::enabled(); }

enum class Cause : uint8_t { budget, terminal, import, sync, cb_begin, cb_aux, cb_final, cb_other, thread };
inline const char* cause_name(Cause c) {
    static constexpr const char* kNames[] = {"budget", "terminal", "import", "sync", "cb_begin",
                                             "cb_aux", "cb_final", "cb_other", "thread"};
    return kNames[static_cast<uint8_t>(c)];
}

enum Copy : uint32_t { kMemcpy, kMemmove, kBlockMove, kCopies };
inline constexpr const char* kCopyName[kCopies] = {"memcpy", "memmove", "OSBlockMove"};
enum Table : uint8_t { kTableEmpty, kTableMiss, kTableHit };

// Per host thread: the import that is about to end this slice, and the OSExitThread kind noted by the handler.
inline thread_local uint32_t t_end_import = 0;
inline thread_local bool t_exit_noted = false;
inline thread_local Cause t_exit_cause = Cause::thread;
inline thread_local uint32_t t_exit_entry = 0;
inline thread_local Table t_table = kTableEmpty;

struct CopyStats {
    uint64_t calls{}, ns{}, gcopy_ns{}, bytes{}, gated{};
    std::array<uint64_t, 4> size{};
    std::array<uint64_t, 3> table{};
};
struct State {
    std::mutex mutex;
    std::map<std::pair<uint8_t, uint32_t>, uint64_t> ends;  // (cause, import pc / entry pc)
    std::map<uint32_t, uint64_t> created, exited;           // entry pc
    std::map<uint32_t, uint32_t> entry_of;                  // thread address -> entry pc
    std::array<CopyStats, kCopies> copy{};
};
inline State& state() {
    static State s;
    return s;
}

inline void note_thread_created(uint32_t thread, uint32_t entry) {
    if (!on()) return;
    std::lock_guard g(state().mutex);
    state().entry_of[thread] = entry;
    ++state().created[entry];
}
inline void note_exit_callback(Cause cause, uint32_t function) {
    if (!on()) return;
    t_exit_noted = true;
    t_exit_cause = cause;
    t_exit_entry = function;
}
inline void note_thread_exit(uint32_t thread) {
    if (!on()) return;
    uint32_t entry = 0;
    {
        std::lock_guard g(state().mutex);
        if (const auto it = state().entry_of.find(thread); it != state().entry_of.end()) entry = it->second;
        ++state().exited[entry];
    }
    note_exit_callback(Cause::thread, entry);
}

// The scheduler, after run_slice (under the HLE gate). `import_pc` = t_end_import for a reschedule, else 0.
inline void note_slice_end(Cause cause, uint32_t import_pc) {
    if (!on()) return;
    uint32_t id = import_pc;
    if (cause == Cause::import && t_exit_noted) {
        cause = t_exit_cause;
        id = t_exit_entry;
    }
    t_exit_noted = false;
    t_end_import = 0;
    std::lock_guard g(state().mutex);
    ++state().ends[{static_cast<uint8_t>(cause), id}];
}

inline void note_table(Table t) {
    if (on()) t_table = t;
}

// One memcpy / memmove / OSBlockMove handler call. Word off: nothing but the on() test.
class CopyScope {
public:
    CopyScope(Copy which, uint32_t bytes, bool gated, schedphase::Clock clock = nullptr)
        : which_(which), bytes_(bytes), gated_(gated), armed_(on()) {
        if (!armed_) return;
        clock_ = clock != nullptr ? clock : schedphase::g_clock;
        t_table = kTableEmpty;
        t0_ = clock_();
    }
    void before_guest_copy() {
        if (armed_) t1_ = clock_();
    }
    ~CopyScope() {
        if (!armed_) return;
        const uint64_t end = clock_();
        std::lock_guard g(state().mutex);
        auto& s = state().copy[which_];
        ++s.calls;
        s.ns += end - t0_;
        if (t1_ != 0) s.gcopy_ns += end - t1_;
        s.bytes += bytes_;
        s.gated += gated_ ? 1 : 0;
        ++s.size[bytes_ <= 64 ? 0 : bytes_ <= 256 ? 1 : bytes_ <= 1024 ? 2 : 3];
        ++s.table[t_table];
    }
    CopyScope(const CopyScope&) = delete;
    CopyScope& operator=(const CopyScope&) = delete;

private:
    Copy which_;
    uint32_t bytes_;
    bool gated_, armed_;
    schedphase::Clock clock_{};
    uint64_t t0_{}, t1_{};
};

// The three fields for `frames` frames; resets the counters (the thread entry map stays). Word off: empty.
// `name` maps an import pc to its symbol (nullptr -> hex).
inline std::string take_line(uint64_t frames, const char* (*name)(void*, uint32_t), void* ctx) {
    if (!on()) return {};
    constexpr size_t kTopEnds = 24, kTopThreads = 8;
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    auto& s = state();
    std::lock_guard g(s.mutex);
    char buf[320];
    const auto top = [](const auto& map, size_t k) {
        std::vector<std::pair<typename std::decay_t<decltype(map)>::key_type, uint64_t>> v(map.begin(), map.end());
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        if (v.size() > k) v.resize(k);
        return v;
    };
    std::string out = " slice_end=";
    uint64_t total = 0;
    for (const auto& [key, n] : s.ends) total += n;
    std::snprintf(buf, sizeof buf, "total:%.1f", total / f);
    out += buf;
    for (const auto& [key, n] : top(s.ends, kTopEnds)) {
        const auto cause = static_cast<Cause>(key.first);
        if (cause == Cause::budget || cause == Cause::terminal) {
            std::snprintf(buf, sizeof buf, ",%s:%.1f", cause_name(cause), n / f);
        } else if (cause == Cause::import) {
            const char* sym = name != nullptr ? name(ctx, key.second) : nullptr;
            if (sym != nullptr)
                std::snprintf(buf, sizeof buf, ",%s:%.1f", sym, n / f);
            else
                std::snprintf(buf, sizeof buf, ",%08X:%.1f", key.second, n / f);
        } else {
            std::snprintf(buf, sizeof buf, ",OSExitThread/%s:%08X:%.1f", cause_name(cause), key.second, n / f);
        }
        out += buf;
    }
    const auto threads = [&](const char* label, const std::map<uint32_t, uint64_t>& map) {
        out += label;
        uint64_t sum = 0;
        for (const auto& [entry, n] : map) sum += n;
        std::snprintf(buf, sizeof buf, "total:%.1f", sum / f);
        out += buf;
        for (const auto& [entry, n] : top(map, kTopThreads)) {
            std::snprintf(buf, sizeof buf, ",%08X:%.1f", entry, n / f);
            out += buf;
        }
    };
    threads(" thr=create:", s.created);
    threads(";exit:", s.exited);
    out += " copy=";
    for (uint32_t i = 0; i < kCopies; ++i) {
        const auto& c = s.copy[i];
        std::snprintf(buf, sizeof buf,
                      "%s%s:%.1f/%.3fms,gcopy:%.3f,kb:%.1f,gated:%.1f,free:%.1f,sz:%.1f|%.1f|%.1f|%.1f,"
                      "tbl:%.1f|%.1f|%.1f",
                      i ? ";" : "", kCopyName[i], c.calls / f, c.ns / 1e6 / f, c.gcopy_ns / 1e6 / f,
                      c.bytes / 1024.0 / f, c.gated / f, (c.calls - c.gated) / f, c.size[0] / f, c.size[1] / f,
                      c.size[2] / f, c.size[3] / f, c.table[0] / f, c.table[1] / f, c.table[2] / f);
        out += buf;
    }
    if (mutexthin::enabled()) {
        auto& m = mutexthin::stats();
        const auto take = [](std::atomic<uint64_t>& c) { return static_cast<double>(c.exchange(0, std::memory_order_relaxed)); };
        const double fast = take(m.fast), declined = take(m.declined), claims = take(m.claims),
                     gated = take(m.gated_publish), pins = take(m.pins);
        std::snprintf(buf, sizeof buf, " mtx=fast:%.1f,declined:%.1f,claims:%.1f,gated:%.1f,pins:%.1f", fast / f,
                      declined / f, claims / f, gated / f, pins / f);
        out += buf;
    }
    if (exitfast::on()) out += exitfast::take_line(frames);  // nxmpexit
    s.ends.clear();
    s.created.clear();
    s.exited.clear();
    s.copy = {};
    return out;
}

}  // namespace nwii::runtime::sliceprobe
