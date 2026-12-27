#pragma once

// nxtaskwait (2026-12-23): blocking task-manager workers, a reusable rewrite.
//
// Many games run job workers that never block: `for (;;) { run_one_queued_job();
// OSYieldThread(); }`, where run_one_queued_job() locks the queue mutex, pops a
// job if there is one and unlocks it (Yoshi's Woolly World: thread entry
// 02C30E84, Paper Mario Color Splash: sys::task::Manager workers). On the
// console an idle core polls for free; here every empty poll is a lock, an
// unlock, a yield and the guest code between them, taken from the main thread
// (Yoshi map: ~456 such calls per frame). Cemu's Color Splash pack appends an
// OSSemaphore to the manager and waits on it before every poll (no shutdown
// signal, object size patched at four allocation sites).
//
// The rewrite here keeps the game's objects unchanged. A `TaskWait` row sits on
// the worker's idle path (a block start the loop passes on every round) and
// states, as guest-memory expressions, what "nothing to do" means:
//
//   "02C30E94" = "TaskWait(rewrite=taskmgr_wait,idle=[102FE850],key=102FE81C,expect=4BFA83F9)"
//
// The worker is parked (a Cafe wait, no host spin) while every `idle`
// expression reads 0, and woken when any other guest thread unlocks the mutex
// `key` (OSUnlockMutex / OSFastMutex_Unlock) - every producer pushes under that
// mutex - or a `TaskSignal` row with the same key runs (a shutdown request that
// sets a flag without the mutex), or `timeout_us` passes (safety net, default
// 0 = none). After a wake the predicate is evaluated again under the HLE gate,
// so a wake is only a hint: a spurious one costs one re-check, a missed one is
// impossible as long as the producer's write precedes its unlock / signal.
// When the predicate is false the guest code runs unchanged.
//
// Expressions: rN | HEX | [e] (32-bit load) | h[e] (16) | b[e] (8), and `+HEX`
// / `-HEX` offsets: `[[[r31]+14]]` = mem32(mem32(mem32(r31) + 0x14)).
// `idle` takes several expressions joined by `&` (all must read 0).
//
// Gate: NWIIU_REWRITES (comma list; "all" = every row) must name the row's
// `rewrite`; NWIIU_TASK_WAIT=0 forces every row off. `expect` (the guest word
// at the hook address) makes a row install nothing on another game version.

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::taskwait {

// Postfix program of one expression (parsed once at load time).
struct Expr {
    enum class Op : uint8_t { reg, constant, add, load8, load16, load32 };
    struct Step {
        Op op;
        uint32_t value;  // register number, constant, or addend (two's complement)
    };
    std::vector<Step> steps;
    std::string text;
};

struct WaitRow {
    std::string rewrite;
    std::vector<Expr> idle;  // all zero = nothing to do
    Expr key;                // wake key (normally the queue mutex address)
    uint64_t timeout_us = 0; // 0 = wait for a wake only
    bool has_expect = false;
    uint32_t expect = 0;
};

struct SignalRow {
    std::string rewrite;
    Expr key;
    bool has_expect = false;
    uint32_t expect = 0;
};

bool is_wait_hook(std::string_view spec);
bool is_signal_hook(std::string_view spec);
WaitRow parse_wait(std::string_view spec);      // throws std::runtime_error
SignalRow parse_signal(std::string_view spec);  // throws std::runtime_error
Expr parse_expr(std::string_view text);         // throws std::runtime_error

// Evaluates an expression; nullopt when a load faults.
std::optional<uint32_t> eval(const Expr& e, const CPUContext& cpu, GuestMemory& memory);

// idle: every idle expression read 0; busy: one read non-zero; fault: a load
// faulted (treated as busy: the guest code runs and reports its own fault).
enum class State { idle, busy, fault };
State check(const WaitRow& row, const CPUContext& cpu, GuestMemory& memory);

// NWIIU_REWRITES names `rewrite` (or "all"), and NWIIU_TASK_WAIT is not 0.
bool enabled(std::string_view rewrite);

// Wait object of a parked worker (never a guest address).
constexpr uint32_t kWaitObject = 0xFFFF5457u;
// Guest addresses of the per-row trampolines (Cafe system memory, unused by
// the OS emulation: the core 0 default thread starts at 0x01002000).
constexpr uint32_t kTrampolineBase = 0x01001F00u;
constexpr uint32_t kMaxRows = 64;

// Parked-thread bookkeeping (pure; the coreinit HLE does the Cafe wait/wake
// under its gate). A thread is parked on one key at a time.
class Registry {
public:
    struct Stats {
        uint64_t parks = 0, wakes = 0, unlock_wakes = 0, signals = 0, releases = 0,
                 timeouts = 0, rechecks = 0, busy = 0, late = 0;
    };
    void park(uint32_t thread, uint32_t key) {
        forget(thread);
        parked_.push_back({thread, key});
        ++stats_.parks;
    }
    void forget(uint32_t thread) {
        std::erase_if(parked_, [thread](const Entry& e) { return e.thread == thread; });
    }
    // Threads parked on `key`, removed from the registry, in park order.
    std::vector<uint32_t> wake(uint32_t key) {
        std::vector<uint32_t> out;
        if (parked_.empty()) return out;
        for (const Entry& e : parked_) {
            if (e.key == key) out.push_back(e.thread);
        }
        if (!out.empty()) {
            std::erase_if(parked_, [key](const Entry& e) { return e.key == key; });
            stats_.wakes += out.size();
        }
        return out;
    }
    // Every parked thread (shutdown).
    std::vector<uint32_t> wake_all() {
        std::vector<uint32_t> out;
        for (const Entry& e : parked_) out.push_back(e.thread);
        parked_.clear();
        stats_.releases += out.size();
        return out;
    }
    bool parked(uint32_t thread) const {
        return std::any_of(parked_.begin(), parked_.end(),
                           [thread](const Entry& e) { return e.thread == thread; });
    }
    size_t parked_count() const { return parked_.size(); }
    // nxmutex: some parked thread waits on an unlock of `key` (mutex_thin.h pins it to the gated path).
    // pmstall: the gate-free OSFastMutex unlock (hot_imports.h) declines then too.
    bool has_key(uint32_t key) const {
        return std::any_of(parked_.begin(), parked_.end(), [key](const Entry& e) { return e.key == key; });
    }
    Stats& stats() { return stats_; }
    const Stats& stats() const { return stats_; }

private:
    struct Entry {
        uint32_t thread, key;
    };
    std::vector<Entry> parked_;
    Stats stats_;
};

}  // namespace nwii::runtime::taskwait
