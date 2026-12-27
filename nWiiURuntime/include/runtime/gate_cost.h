#pragma once
// multicore2 (2026-12-23) NWIIU_GATE_COST=1 (diagnostic, default off): how long the host workers of the parallel
// scheduler (NWIIU_GUEST_CORES=2|3) wait for and hold the one HLE gate (machine_host_threads.cpp). Slots 0..2 = the
// Cafe core of the worker, 3 = any other host thread. main_wait = the wait of the guest main thread inside its own
// slices; idle_rounds = scheduler rounds in which a worker found nothing to run and went idle.
// Kept out of machine.h / executor.h on purpose: those are in the header closure of the generated shards.

#include <array>
#include <atomic>
#include <cstdint>
#include <string>

namespace nwii::runtime::gatecost {

inline constexpr uint32_t kSlots = 4;

struct Totals {
    std::array<std::atomic<uint64_t>, kSlots> wait_ns{};
    std::array<std::atomic<uint64_t>, kSlots> hold_ns{};
    std::array<std::atomic<uint64_t>, kSlots> acq{};
    std::array<std::atomic<uint64_t>, kSlots> contended{};
    std::atomic<uint64_t> main_wait_ns{};
    std::atomic<uint64_t> idle_rounds{};
    // nximport: HLE calls that skipped the gate (NWIIU_LEAF_IMPORT gate-free leaf imports), per slot.
    std::array<std::atomic<uint64_t>, kSlots> leaf{};
    // nxgate: HLE calls that took only the GX2 lock (NWIIU_GX2_GATE=own), per slot.
    std::array<std::atomic<uint64_t>, kSlots> gx2own{};
    // Never reset (take_line clears gx2own about every 2 s of wall time): tests count GX2-only acquisitions here.
    std::atomic<uint64_t> gx2own_cum{};
    // nxgate census: sleep turns (10 us sleeps, or condvar blocks with NWIIU_GATE_HANDOFF) and time from the first
    // sleep to the acquisition, main thread and all threads.
    std::atomic<uint64_t> main_sleeps{}, main_sleep_ns{}, all_sleeps{}, all_sleep_ns{}, main_contended{};
    // fable-L4 census v2: gate holds of the scheduler itself (no import: pick, sleepers, alarms, requeue), per slot.
    std::array<std::atomic<uint64_t>, kSlots> sched_hold_ns{}, sched_acq{};
    // fable-L4 census v2: gx2 imports that took the big gate, per slot: [0] own-kind (a reviewed setter that was
    // gated because the caller is not the owner or the tier is off), [1] draw-kind, [2] any other gx2 import;
    // *_rec = made while the caller's Cafe core records a display list (the call is only appended to that list).
    std::array<std::array<std::atomic<uint64_t>, 3>, kSlots> gx2_gated{}, gx2_gated_rec{};
    // fableF2 REC (NWIIU_GX2_REC): recordable gx2 imports that took no lock (the caller's core records), per slot;
    // gx2rec_cum is never reset (tests).
    std::array<std::atomic<uint64_t>, kSlots> gx2rec{};
    std::atomic<uint64_t> gx2rec_cum{};
    // nxbench: hold time per slot and main wait that take_line never resets (deltas over a benchmark window).
    std::array<std::atomic<uint64_t>, kSlots> hold_cum{};
    std::atomic<uint64_t> main_wait_cum{};
};

// nxgate census: one holder sample each time the guest main thread finds the gate taken. Holder = guest thread of
// the holding worker (0 = no guest thread: SDL main thread / run boundary) + the import it entered for (0 = the
// scheduler itself: pick, alarms, requeue).
struct HolderCount {
    uint32_t thread{}, pc{};
    uint64_t n{};
};
// fable-L4: 48 -> 192 slots. hw40 lost 20 % of the samples to the overflow bucket: two more guest threads make
// GX2 calls, and (thread, import) pairs passed 48.
inline constexpr size_t kHolderSlots = 192;
inline constexpr size_t kHolderTop = 12;  // entries printed in holders= and hold_top=
// Adds one sample to `table` (fixed size, linear probe; the last slot absorbs overflow as thread=pc=FFFFFFFF).
inline void add_holder(std::array<HolderCount, kHolderSlots>& table, uint32_t thread, uint32_t pc) {
    for (auto& e : table) {
        if (e.n != 0 && e.thread == thread && e.pc == pc) {
            ++e.n;
            return;
        }
        if (e.n == 0) {
            e = {thread, pc, 1};
            return;
        }
    }
    auto& last = table.back();
    if (last.thread != 0xFFFFFFFFu) last = {0xFFFFFFFFu, 0xFFFFFFFFu, last.n};
    ++last.n;
}
// Top `k` entries by count, descending (stable for equal counts).
inline size_t top_holders(const std::array<HolderCount, kHolderSlots>& table, HolderCount* out, size_t k) {
    size_t filled = 0;
    for (const auto& e : table) {
        if (e.n == 0) continue;
        size_t at = filled < k ? filled : k;
        while (at > 0 && out[at - 1].n < e.n) {
            if (at < k) out[at] = out[at - 1];
            --at;
        }
        if (at < k) {
            out[at] = e;
            if (filled < k) ++filled;
        }
    }
    return filled;
}

// fable-L4 census v2: gate hold TIME per (guest thread, import). The holder samples above only say who held the
// gate when the main thread arrived; this table says where every thread's hold time goes. Hashed, bounded probe;
// what does not fit is summed in `overflow`. Not thread safe: the caller holds the gate (the release path does).
struct HoldEntry {
    uint32_t thread{}, pc{};
    uint64_t ns{}, n{};
};
inline constexpr size_t kHoldSlots = 256;  // power of two
inline constexpr size_t kHoldProbe = 12;
struct HoldTable {
    std::array<HoldEntry, kHoldSlots> slots{};
    HoldEntry overflow{0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0};
    void add(uint32_t thread, uint32_t pc, uint64_t ns) {
        size_t at = (thread * 0x9E3779B1u ^ pc * 0x85EBCA77u) >> 24;
        for (size_t probe = 0; probe < kHoldProbe; ++probe, at = (at + 1) & (kHoldSlots - 1)) {
            auto& e = slots[at];
            if (e.n == 0) e = {thread, pc, 0, 0};
            if (e.thread == thread && e.pc == pc) {
                e.ns += ns;
                ++e.n;
                return;
            }
        }
        overflow.ns += ns;
        ++overflow.n;
    }
    uint64_t total_ns() const {
        uint64_t t = overflow.ns;
        for (const auto& e : slots) t += e.ns;
        return t;
    }
    // Top `k` by time, descending; the overflow bucket competes like any entry.
    size_t top(HoldEntry* out, size_t k) const {
        size_t filled = 0;
        const auto offer = [&](const HoldEntry& e) {
            if (e.n == 0) return;
            size_t at = filled < k ? filled : k;
            while (at > 0 && out[at - 1].ns < e.ns) {
                if (at < k) out[at] = out[at - 1];
                --at;
            }
            if (at < k) {
                out[at] = e;
                if (filled < k) ++filled;
            }
        };
        for (const auto& e : slots) offer(e);
        offer(overflow);
        return filled;
    }
    void clear() { *this = HoldTable{}; }
};

bool on();          // NWIIU_GATE_COST=1 or NWIIU_NX_LOCK_CENSUS=1
bool census_on();   // nxgate NWIIU_NX_LOCK_CENSUS=1: + sleeps, holders seen by the main thread, nxgate: line
Totals& totals();
// The calling host thread's slot / "running the guest main thread" flag (set by the worker per slice).
extern thread_local uint32_t t_slot;
extern thread_local bool t_main;
extern thread_local uint32_t t_thread;     // guest thread of this worker's current slice (0 = none)
extern thread_local uint32_t t_import_pc;  // import pc while inside HleGate::enter/leave (0 = scheduler)
void note_contended_start();               // census: sample the holder if this is the main thread
void note_slept(uint64_t sleeps, uint64_t ns);
void note_gx2_own();
void note_gx2_rec();  // fableF2 REC: one record-tier call (no lock) on this thread's slot
void note_acquired(uint64_t wait_ns, bool contended);
void note_released();
void note_leaf();  // nximport: one gate-free leaf import on this thread's slot
// fable-L4 census v2: one gx2 import that took the big gate. kind_index 0 = own-kind, 1 = draw-kind, 2 = other.
void note_gx2_gated(uint32_t kind_index, bool recording);
// " c0=wait:<ms>,hold:<ms>,acq:<n>,cont:<n>,leaf:<n> ... main_wait=<ms> idle=<n>" per frame over `frames`; resets the totals.
std::string take_line(uint64_t frames);
// nxgate census line body: " main_sleeps=<n/f> main_sleep_ms=<ms/f> sleeps=.. sleep_ms=.. main_cont=<n/f> holders=..."
// fable-L4 census v2 appends " sched=c0:<ms/f>/<acq/f>,c1:..,c2:..,o0:.." (gate holds without an import),
// " hold_top=<thread>:<import>:<ms/f>/<n/f>,.." (hold time per thread + import, all threads, top 12),
// " hold_ms=<ms/f>" (all holds) and, when any was counted, " gx2gated=c<slot>:own<imm>+<rec>,draw<imm>+<rec>,
// other<imm>+<rec>;.." (gx2 imports under the big gate per frame; rec = while that core records a display list).
// `name` maps an import pc to its symbol (nullptr -> hex). Resets the census counters.
std::string take_census_line(uint64_t frames, const char* (*name)(void* ctx, uint32_t pc), void* ctx);
// Extra census text from the platform (Switch: malloc lock census), appended to the nxgate: line.
using ExtraHook = std::string (*)(uint64_t frames);
void set_extra_hook(ExtraHook hook);
ExtraHook extra_hook();

}  // namespace nwii::runtime::gatecost
