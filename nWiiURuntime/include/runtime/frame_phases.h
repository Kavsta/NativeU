#pragma once
// nxcore2free (fablecores Brief 1 item 4): NWIIU_NX_FRAME_PHASES=1 (default off; counters only, no behaviour change).
// Where the wall time of the host worker that serves Cafe core 1 (the guest main thread) goes, per frame, and how much
// of the render thread's idle time falls inside main's fork phases (the number fablecores row 3 "c3coop" rests on).
//
// One writer: the main worker sets its base state at slice begin / slice end / park begin / park end, and the HLE
// handlers it runs set a scope (GX2DirectCallDisplayList, DrawDone + swap + vsync wait) and the MP task flag. Every
// change books the time since the previous change to the bucket that was in effect:
//   running main  -> dl | dd_swap (HLE scope) > task (an MP task body on Cafe core 1 is open) > guest (the rest)
//   running other -> other_thr (the main worker runs a thread that is not the main thread)
//   parked        -> vsync (main sleeps in the paced-vsync sleeper, timed_park.h marks) | fork_rdv | fork_taskq |
//                    fork_join (main blocked in OSWaitRendezvous / MPWaitTaskQ / OSJoinThread) | wait_other (main
//                    blocked on anything else) | idle_ready (main is ready or running elsewhere)
//   between       -> sched (scheduler rounds, gate, everything outside a slice or a park)
// Fork phase = task | fork_rdv | fork_taskq | fork_join. The render thread reports its consumer park (RingQueue
// wait_work) and an overlap clock books the wall time where both are true (render_idle_fork) next to the render idle
// total (render_idle).
// Line (one per 300 swaps, printed by the main worker):
//   phases: swap= frames= wall_ms/f= task= fork_rdv= fork_taskq= fork_join= wait_other= vsync= dl= dd_swap= guest=
//           other_thr= sched= idle_ready= render_idle= render_idle_fork=
// All values ms per frame. Times are passed in (tests drive a synthetic schedule).
// Kept out of machine.h (header closure of the generated shards).
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace nwii::runtime::framephases {

inline bool& on_ref() {
    static bool v = [] {
        const char* e = std::getenv("NWIIU_NX_FRAME_PHASES");
        return e != nullptr && e[0] == '1' && e[1] == '\0';
    }();
    return v;
}
inline bool on() { return on_ref(); }

inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

enum Bucket : uint32_t {
    kTask, kForkRdv, kForkTaskQ, kForkJoin, kWaitOther, kVsync, kDl, kDdSwap, kGuest, kOtherThr, kSched, kIdleReady,
    kBuckets
};
inline constexpr const char* kName[kBuckets] = {"task",   "fork_rdv", "fork_taskq", "fork_join", "wait_other",
                                                "vsync",  "dl",       "dd_swap",    "guest",     "other_thr",
                                                "sched",  "idle_ready"};
inline bool is_fork(Bucket b) { return b == kTask || b == kForkRdv || b == kForkTaskQ || b == kForkJoin; }

enum class Base : uint8_t { sched, main, other, park };
enum class Hle : uint8_t { none, dl, dd_swap };
// What the main thread is doing while the main worker parks.
enum class Park : uint8_t { ready, vsync, rdv, taskq, join, other };

// The blocking import the main thread sits on -> park kind (mp_census.h kind_of names).
inline Park park_of(std::string_view symbol) {
    const auto has = [symbol](std::string_view p) { return symbol.find(p) != std::string_view::npos; };
    if (has("Rendezvous")) return Park::rdv;
    if (has("MPWaitTaskQ") || has("MPTermTaskQ")) return Park::taskq;
    if (has("JoinThread")) return Park::join;
    return Park::other;
}

// Wall-time overlap of two flags set from two threads (main fork phase, render idle). Tiny spin lock: a few dozen
// transitions per frame per side.
class Overlap {
public:
    void set_a(bool v, uint64_t now) { set(0, v, now); }
    void set_b(bool v, uint64_t now) { set(1, v, now); }
    uint64_t both_ns() const { return both_.load(std::memory_order_relaxed); }
    uint64_t b_ns() const { return b_total_.load(std::memory_order_relaxed); }
    void reset() {
        lock();
        flag_[0] = flag_[1] = false;
        since_ = b_since_ = 0;
        both_.store(0, std::memory_order_relaxed);
        b_total_.store(0, std::memory_order_relaxed);
        unlock();
    }

private:
    void lock() {
        while (lock_.test_and_set(std::memory_order_acquire)) {
        }
    }
    void unlock() { lock_.clear(std::memory_order_release); }
    void set(int i, bool v, uint64_t now) {
        lock();
        if (flag_[i] != v) {
            if (flag_[0] && flag_[1] && now > since_) both_.fetch_add(now - since_, std::memory_order_relaxed);
            if (i == 1) {
                if (!v && b_since_ != 0 && now > b_since_) b_total_.fetch_add(now - b_since_, std::memory_order_relaxed);
                b_since_ = v ? now : 0;
            }
            flag_[i] = v;
            since_ = now;
        }
        unlock();
    }
    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    bool flag_[2]{};
    uint64_t since_{}, b_since_{};
    std::atomic<uint64_t> both_{}, b_total_{};
};

class Tracker {
public:
    Bucket bucket() const {
        switch (base_) {
        case Base::main:
            return hle_ == Hle::dl ? kDl : hle_ == Hle::dd_swap ? kDdSwap : task_ ? kTask : kGuest;
        case Base::other: return kOtherThr;
        case Base::park:
            switch (park_) {
            case Park::vsync: return kVsync;
            case Park::rdv: return kForkRdv;
            case Park::taskq: return kForkTaskQ;
            case Park::join: return kForkJoin;
            case Park::other: return kWaitOther;
            case Park::ready: return kIdleReady;
            }
            return kIdleReady;
        case Base::sched: return kSched;
        }
        return kSched;
    }
    void slice_begin(bool main_thread, uint64_t now) { change(now, [&] { base_ = main_thread ? Base::main : Base::other; }); }
    void slice_end(uint64_t now) { change(now, [&] { base_ = Base::sched; }); }
    void park_begin(Park p, uint64_t now) {
        change(now, [&] {
            base_ = Base::park;
            park_ = p;
        });
    }
    void park_end(uint64_t now) { change(now, [&] { base_ = Base::sched; }); }
    void set_task(bool open, uint64_t now) { change(now, [&] { task_ = open; }); }
    // Returns the previous scope (nested HLE calls restore it).
    Hle set_hle(Hle h, uint64_t now) {
        const Hle old = hle_;
        change(now, [&] { hle_ = h; });
        return old;
    }
    uint64_t take(Bucket b) { return acc_[b].exchange(0, std::memory_order_relaxed); }
    uint64_t peek(Bucket b) const { return acc_[b].load(std::memory_order_relaxed); }
    // Book the open interval up to `now` (window end) without changing state.
    void flush(uint64_t now) { change(now, [] {}); }
    void reset(uint64_t now) {
        for (auto& a : acc_) a.store(0, std::memory_order_relaxed);
        base_ = Base::sched;
        hle_ = Hle::none;
        task_ = false;
        park_ = Park::ready;
        since_ = now;
    }
    Overlap* overlap = nullptr;  // main fork phase = flag a

private:
    template <class F> void change(uint64_t now, F&& f) {
        const Bucket before = bucket();
        if (since_ != 0 && now > since_) acc_[before].fetch_add(now - since_, std::memory_order_relaxed);
        since_ = now;
        f();
        if (overlap != nullptr) {
            const bool fork = is_fork(bucket());
            if (fork != is_fork(before) || !started_) overlap->set_a(fork, now);
        }
        started_ = true;
    }
    std::array<std::atomic<uint64_t>, kBuckets> acc_{};
    Base base_ = Base::sched;
    Hle hle_ = Hle::none;
    Park park_ = Park::ready;
    bool task_ = false, started_ = false;
    uint64_t since_ = 0;
};

// ---- process-wide instance (the main worker is the only writer of the tracker) ----
inline Overlap& overlap() {
    static Overlap o;
    return o;
}
inline Tracker& tracker() {
    static Tracker t;
    static const bool wired = (t.overlap = &overlap(), true);
    (void)wired;
    return t;
}
// True on the host worker that serves Cafe core 1 (set by host_worker).
inline bool& t_main_worker() {
    static thread_local bool v = false;
    return v;
}
// True while that worker runs the guest main thread (HLE scopes count only then).
inline bool& t_running_main() {
    static thread_local bool v = false;
    return v;
}

// HLE scope on the main worker: GX2DirectCallDisplayList (dl) and DrawDone / swap / vsync wait (dd_swap).
class HleScope {
public:
    explicit HleScope(Hle h) : armed_(on() && t_main_worker() && t_running_main()) {
        if (armed_) old_ = tracker().set_hle(h, now_ns());
    }
    ~HleScope() {
        if (armed_) tracker().set_hle(old_, now_ns());
    }
    HleScope(const HleScope&) = delete;
    HleScope& operator=(const HleScope&) = delete;

private:
    bool armed_;
    Hle old_ = Hle::none;
};
// Render consumer park (render_thread.h wait_work).
class RenderIdle {
public:
    RenderIdle() : armed_(on()) {
        if (armed_) overlap().set_b(true, now_ns());
    }
    ~RenderIdle() {
        if (armed_) overlap().set_b(false, now_ns());
    }
    RenderIdle(const RenderIdle&) = delete;
    RenderIdle& operator=(const RenderIdle&) = delete;

private:
    bool armed_;
};

inline constexpr uint64_t kSwapWindow = 300;

// Window line; resets the accumulators. wall = the window's wall time.
inline std::string take_line(Tracker& t, Overlap& o, uint64_t swap, uint64_t frames, uint64_t wall_ns, uint64_t now) {
    t.flush(now);
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string out;
    char buf[96];
    std::snprintf(buf, sizeof buf, "phases: swap=%llu frames=%llu wall_ms/f=%.2f", static_cast<unsigned long long>(swap),
                  static_cast<unsigned long long>(frames), wall_ns / 1e6 / f);
    out += buf;
    for (uint32_t b = 0; b < kBuckets; ++b) {
        std::snprintf(buf, sizeof buf, " %s=%.2f", kName[b], t.take(static_cast<Bucket>(b)) / 1e6 / f);
        out += buf;
    }
    static uint64_t both0 = 0, idle0 = 0;
    const uint64_t both = o.both_ns(), idle = o.b_ns();
    if (both < both0 || idle < idle0) both0 = idle0 = 0;  // reset by a test
    std::snprintf(buf, sizeof buf, " render_idle=%.2f render_idle_fork=%.2f", (idle - idle0) / 1e6 / f,
                  (both - both0) / 1e6 / f);
    both0 = both;
    idle0 = idle;
    out += buf;
    return out;
}

}  // namespace nwii::runtime::framephases
