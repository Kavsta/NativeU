#pragma once
// nxmpexit (2026-12-24): MP task ends without the big gate, word NWIIU_NX_EXIT_FAST=1 (default 0 = today's code).
//
// nxcensus20 (best20 rig, Yoshi level): ~350 synchronous callback steps per frame, almost all MP task ends: the
// task body returns through the OSExitThread stub (callback_return_address_) and MPRunTasksFromTaskQ's step marks the
// task done, claims the next task (granularity 1 at the Yoshi call site 02BE69A0) and starts it. Guest threads are
// not created or destroyed per task (nxprobes: created / exited 0/f); "OSExitThread" here is the sync-step return.
// With NWIIU_NX_SYNC_DIRECT=1 (cdce8da5) the step no longer costs a slice end / round, but every task end is still one
// big-gate take (gate waits on the rig: ~39 ms/f over ~4.2 k takes/f).
//
// With the word (needs NWIIU_NX_SYNC_DIRECT=1; without it the word changes nothing), the OSExitThread import at the
// sync-return address is handled before the gate (lean import loop and the full run_slice path) when:
//   * the calling thread's newest sync batch was started by the MP step (SynchronousCallbacks::fast) and holds this
//     one call, and the thread is not borrowed by an asynchronous callback (borrowed_thread_);
//   * SYNC_DIRECT's verdict is still the one the last gated check gave for this thread on this Cafe core: nothing that
//     can turn it happened since. Per Cafe core, Machine::core_gen_ is bumped under the gate by an enqueue of a thread
//     eligible on that core whose priority outranks the watched thread (the last one whose positive verdict was
//     cached there; caching for another thread bumps too), by every queued callback, and by the rare global changes
//     (priority / affinity / pin changes, a pinned thread blocking / suspended / ended). The thread caches (gen,
//     core) in each successful gated sync_direct_ok. Requeues of equal / lower-priority threads (most slice ends) and
//     ready -> running dispatches (round, hand-off) cannot turn the verdict and bump nothing.
// Then the step runs exactly as the gated handler would (batch pop, context restore, the MP completion: task result /
// state / runtime words, finish_batch / claim, next task start) holding only the MP queue lock, which every MP handler
// also takes (inside the gate when gated; lock order gate -> mp). A thread's sync batches are reached through a cached
// pointer into synchronous_callbacks_ (node addresses are stable; entries are never erased with the word on), so the
// map itself is only changed under the gate.
// Why the guest sees the same: the gated path's decision is the same function of the same state; reading the gen
// just before a concurrent bump is the interleaving where that bump came right after the task boundary, which the
// gate already allows (it is free between the import's leave and the next take). Join / OSIsThreadTerminated /
// deallocators / real thread exit are untouched (a real exit has no flagged batch, so it takes the gated handler).
// Counters (sliceprobe armed): " xfast=<n/f>,gated:<n/f>" on the nxgate line (gated = flagged MP steps that still
// came to the gated handler while the word is on).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime {
struct CPUContext;
}

namespace nwii::runtime::exitfast {

inline int word_from(const char* word) {
    if (word == nullptr || word[0] == '\0') return 0;
    return std::atoi(word) > 0 ? 1 : 0;
}
// Read on first use; tests may assign before a Machine is built.
inline int& word() {
    static int v = word_from(std::getenv("NWIIU_NX_EXIT_FAST"));
    return v;
}
inline bool on() { return word() != 0; }

// The sync-return address of the machine that armed the fast path (0 = none): one compare per import call.
inline std::atomic<uint32_t>& return_pc() {
    static std::atomic<uint32_t> v{0};
    return v;
}
inline std::atomic<void*>& active_machine() {
    static std::atomic<void*> v{nullptr};
    return v;
}

struct Counters {
    std::atomic<uint64_t> fast{}, gated{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline std::string take_line(uint64_t frames) {
    auto& c = counters();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    char buf[80];
    std::snprintf(buf, sizeof buf, " xfast=%.1f,gated:%.1f", c.fast.exchange(0) / f, c.gated.exchange(0) / f);
    return buf;
}

// Test hooks (negative controls).
//   ignore_gen: the cached verdict is used even after a scheduler change (a woken higher-priority thread no longer
//               preempts at the task end).
//   no_mp_lock: MP completions skip the MP queue lock (TSan must report the claim race).
inline std::atomic<bool>& ignore_gen_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
inline std::atomic<bool>& no_mp_lock_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

// Defined in machine_exit_fast.cpp. True = the sync step was taken without the gate; the caller goes on at cpu.pc
// (HleAction::resume). False = nothing changed; run the gated handler.
bool try_fast_slow(CPUContext& cpu);
inline bool try_fast(CPUContext& cpu, uint32_t pc) {
    const uint32_t r = return_pc().load(std::memory_order_relaxed);
    return r != 0 && r == pc && try_fast_slow(cpu);
}

}  // namespace nwii::runtime::exitfast
