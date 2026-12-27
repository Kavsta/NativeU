#pragma once
// nxcbgate (2026-12-24): the host work of a borrowed callback, off the big HLE gate.
//
// hw44: the parallel scheduler's `cb` phase (Machine::begin_callback inside select_for_core) held the big gate
// 6.0 / 6.8 ms/f (hub / level), with 13-27 ms/f spikes on c0. Almost all of it is the AX host work of the stage
// callbacks: the bus mix (begin), the final-mix finish (final), the offload bookkeeping (aux).
//
// Word NWIIU_CB_UNGATED (default off = today's code):
//   audio  the AX stage work (begin / aux / final) of a borrowed callback runs after the worker drops the gate,
//          before the borrowed thread's slice, under CafeRuntime's AX lock instead of the gate.
//   all    audio + the legacy prepare path (a plain callback whose argument is the TV final-mix buffer:
//          mix + finish). Non-audio callbacks (alarms, frame / app callbacks, interrupts) have no host work beyond
//          the pop + register set-up, which mutates scheduler state and stays under the gate in every mode.
//
// Why the order the guest sees does not change:
//   * The pop, the generation / registration check, the borrow (saved context, stack frame, pc / lr / r3..r6) stay
//     under the gate in begin_callback, unchanged. Only the call into CafeRuntime moves.
//   * The job runs on the worker that borrowed the thread, after `lock.unlock()` and before run_slice: the guest
//     code of that callback (and the return thunk that lets the next callback begin) starts only after the job is
//     done (program order). The next AX stage cannot begin while this callback's context is borrowed
//     (select_for_core needs !callback_saved_context_), so stage work stays strictly serial: begin -> aux -> final
//     -> capture (end_audio_callback, still under the gate, after the return).
//   * Other workers may run gated code meanwhile. Every gated path that reads or writes the AX host state the job
//     uses (voices, aux / final-mix registrations, return volumes, upsample stages, offload state, generation)
//     is an AX import (snd_core / sndcore2 / snd_user / snduser2): register_handler wraps those in the AX lock.
//     Lock order: gate -> AX lock; the job takes only the AX lock and never the gate while holding it.
//   * Guest memory the job writes (voice offset / state words, AX planes): guest code on the other cores already
//     ran unlocked against the gated mix, so no new kind of race; the guest reads planes only in its own aux /
//     final-mix callbacks, which run after the job (above).
//   * AXInit / AXQuit between the pick and the job: the job re-checks the AX generation under the AX lock and drops
//     the stage work if it moved (counted `stale`), as begin_callback drops a callback of an old generation.
//   * Savestate / run boundaries: the worker is busy (host.busy) until its slice ends, and parks only at the top of
//     a round, so no job is in flight at a park.
//
// Kind counter (NWIIU_SCHED_PHASE=1 + NWIIU_NX_LOCK_CENSUS=1, i.e. schedphase armed): the time of begin_callback
// per callback kind, under the gate, and the ungated job time, per Cafe core slot, on the nxgate: line as
//   " cb_kind=c0:begin:<ms/f>/<n/f>,aux:..,final:..,axframe:..,other:..,job:..,stale:<n/f>;c1:.."
// Kept out of machine.h (header closure of the generated shards).

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::runtime::cbungated {

enum class Mode : uint8_t { off = 0, audio = 1, all = 2 };

inline Mode mode_from(const char* word) {
    if (word == nullptr) return Mode::off;
    if (std::strcmp(word, "audio") == 0 || std::strcmp(word, "1") == 0) return Mode::audio;
    if (std::strcmp(word, "all") == 0 || std::strcmp(word, "2") == 0) return Mode::all;
    return Mode::off;
}
// Read on first use (platform env defaults are set in main()). Tests may assign it before a Machine is built.
inline Mode& mode() {
    static Mode m = mode_from(std::getenv("NWIIU_CB_UNGATED"));
    return m;
}
inline const char* mode_name(Mode m) { return m == Mode::all ? "all" : m == Mode::audio ? "audio" : "off"; }

// Set by Machine::host_worker for its thread: only the parallel scheduler defers (the cooperative loop has no
// second core to free the gate for).
inline thread_local bool t_worker = false;

// The stage work begin_callback left for its worker. kind: 1 = AX stage (stage / data), 2 = legacy prepare (data).
struct Job {
    uint8_t kind{};
    uint8_t stage{};
    uint32_t data{};
    uint64_t generation{};
};
inline thread_local Job t_job{};
// Test negative control only (CafeRuntime::set_ax_lock_skip_in_job_for_test): the AX lock is skipped on this thread.
inline thread_local bool t_skip_lock = false;

// ---- kind counter ----
enum Kind : uint32_t { kBegin, kAux, kFinal, kAxFrame, kOther, kJob, kKinds };
inline constexpr const char* kKindName[kKinds] = {"begin", "aux", "final", "axframe", "other", "job"};
inline constexpr uint32_t kSlots = 3;
struct Slot {
    std::array<std::atomic<uint64_t>, kKinds> ns{}, n{};
    std::atomic<uint64_t> stale{};
};
inline std::array<Slot, kSlots> g_slots{};
// Totals for tests and the boot line (always counted: one relaxed add per job).
inline std::atomic<uint64_t> g_jobs{0}, g_stale{0};

inline void add(uint32_t slot, Kind kind, uint64_t ns) {
    if (slot >= kSlots) return;
    g_slots[slot].ns[kind].fetch_add(ns, std::memory_order_relaxed);
    g_slots[slot].n[kind].fetch_add(1, std::memory_order_relaxed);
}

// " cb_kind=..." for `frames` frames; resets the accumulators. `on` = the counter is armed (else empty).
inline std::string take_line(uint64_t frames, bool on) {
    if (!on) return {};
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string line = " cb_kind=";
    char buf[96];
    for (uint32_t s = 0; s < kSlots; ++s) {
        auto& slot = g_slots[s];
        std::snprintf(buf, sizeof buf, "%sc%u:", s ? ";" : "", s);
        line += buf;
        for (uint32_t k = 0; k < kKinds; ++k) {
            const uint64_t ns = slot.ns[k].exchange(0), n = slot.n[k].exchange(0);
            std::snprintf(buf, sizeof buf, "%s:%.3f/%.1f,", kKindName[k], ns / 1e6 / f, n / f);
            line += buf;
        }
        std::snprintf(buf, sizeof buf, "stale:%.1f", slot.stale.exchange(0) / f);
        line += buf;
    }
    return line;
}

}  // namespace nwii::runtime::cbungated
