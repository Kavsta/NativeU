#include "runtime/rdv_ring.h"
#include "runtime/thread_cpu.h"
#include "runtime/mac_thread_rt.h"
#include "runtime/nx_count.h"
#include "runtime/thread_dump_request.h"
#include "runtime/thread_role.h"
#include "runtime/frame_timeline.h"
// Host-thread execution mode for the Cafe scheduler (NWIIU_HOST_THREADS).
//
// The Wii U has three PowerPC cores. The cooperative scheduler in machine.cpp
// interleaves every guest OSThread on the calling host thread; this mode runs
// the three Cafe cores on host threads instead, so guest threads on different
// cores execute recompiled code in parallel.
//
// Model (see the PR description):
// - One host worker per Cafe core (or per group of cores when fewer host
//   threads are requested). A worker picks the best ready guest thread whose
//   affinity includes its core, runs one quantum without any lock, then
//   requeues it, exactly like one iteration of the cooperative loop.
// - One "big lock" guards the scheduler and every HLE handler (Executor's
//   HleGate). Guest code runs unlocked; Cafe OS state (sync objects, heaps,
//   FS, GX2) is touched by one host thread at a time, so the HLE layer needs
//   no per-object locking. Blocking HLE calls keep their cooperative shape:
//   the handler marks the thread waiting and returns reschedule.
// - Guest atomics: stwcx. is a host CAS on the big-endian word
//   (GuestMemory::compare_exchange32); isync is an acquire fence.
// - The host main thread runs no guest code. It services renderer events
//   (SDL must stay on the main thread): GX2 notify() funnels each event to it
//   and waits. Machine::run() returns at the instruction budget after pausing
//   all workers at a slice boundary, so outside run() no guest code executes,
//   as in cooperative mode.
// - Time: ticks still advance by retired guest instructions (summed over
//   cores, as in cooperative mode). When no core has work, time jumps to the
//   earliest sleeper; nothing runnable and no sleeper is a deadlock stop.

#if defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif
#include "runtime/machine.h"
#include "runtime/env_cache.h"
#include "runtime/hle_time_profile.h"
#include "runtime/guest_cores.h"
#include "runtime/frame_cost.h"
#include "runtime/gate_cost.h"
#include "runtime/gate_handoff.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/host_notify.h"
#include "runtime/idle_spin.h"
#include "runtime/cap_census.h"
#include "runtime/mp_census.h"
#include "runtime/mp_ungated.h"  // yoshigate
#include "runtime/feat_registry.h"
#include "runtime/round_skip.h"  // yoshirounds
#include "runtime/guest_cores_policy.h"
#include "runtime/lean_import.h"
#include "runtime/sched_phase.h"
#include "runtime/cb_ungated.h"
#include "runtime/audio_pace.h"  // nxaudiodirect: point_worker, adapt_stats
#include "runtime/slice_inline.h"
#include "runtime/slice_probe.h"
#include "runtime/timed_park.h"
#include "runtime/park_word.h"
#include "runtime/swap_pacer.h"
#include <cstdlib>
#include <string>
#include <string_view>
#include "runtime/spike_sample.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include "runtime/frame_phases.h"  // nxcore2free
#include <thread>
#include <vector>

namespace nwii::runtime {

namespace {
bool hle_wait_parking_enabled() {
    static const bool enabled =
        NWII_CACHED_GETENV("NWIIU_HLE_PARK") != nullptr;
    return enabled;
}

} // namespace

// multicore2 NWIIU_GATE_COST=1 (diagnostic, default off): HLE gate wait / hold time per Cafe core, printed as one
// GATE-COST line every ~2 s (ms per frame = per swap in that window). Slot = the Cafe core of the worker (0..2),
// 3 = any other host thread (the SDL main thread at the run boundary). "main" = the wait of the guest main thread
// alone (inside its own slices). Clock reads only when the word is set.
namespace gatecost {
namespace {
bool word(const char* name) {
    const char* e = std::getenv(name);
    return e != nullptr && e[0] != '\0' && !(e[0] == '0' && e[1] == '\0');
}
}  // namespace
bool census_on() {
    static const bool v = word("NWIIU_NX_LOCK_CENSUS");
    return v;
}
bool on() {
    static const bool v = word("NWIIU_GATE_COST") || census_on();
    return v;
}
thread_local uint32_t t_thread = 0;
thread_local uint32_t t_import_pc = 0;
namespace {
std::atomic<uint32_t> g_holder_thread{0}, g_holder_pc{0};
std::mutex g_holder_mu;
std::array<HolderCount, kHolderSlots> g_holders{};
std::atomic<ExtraHook> g_extra{nullptr};
// fable-L4 census v2: written by the gate holder on release and read by the census line (printed under the gate).
HoldTable g_hold_table;
thread_local uint32_t t_acquired_thread = 0, t_acquired_pc = 0;
}  // namespace
void set_extra_hook(ExtraHook hook) { g_extra.store(hook, std::memory_order_release); }
ExtraHook extra_hook() { return g_extra.load(std::memory_order_acquire); }
void note_contended_start() {
    if (!census_on() || !t_main) return;
    totals().main_contended.fetch_add(1, std::memory_order_relaxed);
    const uint32_t th = g_holder_thread.load(std::memory_order_relaxed);
    const uint32_t pc = g_holder_pc.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> g(g_holder_mu);
    add_holder(g_holders, th, pc);
}
void note_slept(uint64_t sleeps, uint64_t ns) {
    auto& t = totals();
    t.all_sleeps.fetch_add(sleeps, std::memory_order_relaxed);
    t.all_sleep_ns.fetch_add(ns, std::memory_order_relaxed);
    if (t_main) {
        t.main_sleeps.fetch_add(sleeps, std::memory_order_relaxed);
        t.main_sleep_ns.fetch_add(ns, std::memory_order_relaxed);
    }
}
void note_gx2_own() {
    totals().gx2own[t_slot < kSlots ? t_slot : 3].fetch_add(1, std::memory_order_relaxed);
    totals().gx2own_cum.fetch_add(1, std::memory_order_relaxed);
}
void note_gx2_rec() {
    totals().gx2rec[t_slot < kSlots ? t_slot : 3].fetch_add(1, std::memory_order_relaxed);
    totals().gx2rec_cum.fetch_add(1, std::memory_order_relaxed);
}
std::string take_census_line(uint64_t frames, const char* (*name)(void* ctx, uint32_t pc), void* ctx) {
    auto& t = totals();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    char buf[200];
    std::snprintf(buf, sizeof buf, " main_sleeps=%.1f main_sleep_ms=%.3f sleeps=%.1f sleep_ms=%.3f main_cont=%.1f",
                  t.main_sleeps.exchange(0) / f, t.main_sleep_ns.exchange(0) / 1e6 / f, t.all_sleeps.exchange(0) / f,
                  t.all_sleep_ns.exchange(0) / 1e6 / f, t.main_contended.exchange(0) / f);
    std::string out = buf;
    HolderCount top[kHolderTop]{};
    uint64_t total = 0;
    size_t n = 0;
    {
        std::lock_guard<std::mutex> g(g_holder_mu);
        for (const auto& e : g_holders) total += e.n;
        n = top_holders(g_holders, top, kHolderTop);
        g_holders = {};
    }
    out += " holders=";
    for (size_t i = 0; i < n; ++i) {
        const char* sym = top[i].pc == 0 ? "sched" : (name != nullptr ? name(ctx, top[i].pc) : nullptr);
        if (sym != nullptr)
            std::snprintf(buf, sizeof buf, "%s%08X:%s:%.0f%%", i ? "," : "", top[i].thread, sym,
                          total ? 100.0 * top[i].n / total : 0.0);
        else
            std::snprintf(buf, sizeof buf, "%s%08X:%08X:%.0f%%", i ? "," : "", top[i].thread, top[i].pc,
                          total ? 100.0 * top[i].n / total : 0.0);
        out += buf;
    }
    if (n == 0) out += "-";
    // fable-L4 census v2: scheduler holds per slot, hold time per (thread, import), gated gx2 imports.
    static constexpr const char* kSlotName[kSlots] = {"c0", "c1", "c2", "o0"};
    out += " sched=";
    for (uint32_t s = 0; s < kSlots; ++s) {
        std::snprintf(buf, sizeof buf, "%s%s:%.3f/%.1f", s ? "," : "", kSlotName[s],
                      t.sched_hold_ns[s].exchange(0) / 1e6 / f, t.sched_acq[s].exchange(0) / f);
        out += buf;
    }
    HoldEntry hold[kHolderTop]{};
    const size_t held = g_hold_table.top(hold, kHolderTop);
    const uint64_t hold_total = g_hold_table.total_ns();
    g_hold_table.clear();
    out += " hold_top=";
    for (size_t i = 0; i < held; ++i) {
        const char* sym = hold[i].pc == 0 ? "sched" : (name != nullptr ? name(ctx, hold[i].pc) : nullptr);
        if (sym != nullptr)
            std::snprintf(buf, sizeof buf, "%s%08X:%s:%.3f/%.1f", i ? "," : "", hold[i].thread, sym,
                          hold[i].ns / 1e6 / f, hold[i].n / f);
        else
            std::snprintf(buf, sizeof buf, "%s%08X:%08X:%.3f/%.1f", i ? "," : "", hold[i].thread, hold[i].pc,
                          hold[i].ns / 1e6 / f, hold[i].n / f);
        out += buf;
    }
    if (held == 0) out += "-";
    std::snprintf(buf, sizeof buf, " hold_ms=%.3f", hold_total / 1e6 / f);
    out += buf;
    std::string gx2;
    for (uint32_t s = 0; s < kSlots; ++s) {
        uint64_t imm[3], rec[3], any = 0;
        for (uint32_t k = 0; k < 3; ++k) {
            imm[k] = t.gx2_gated[s][k].exchange(0);
            rec[k] = t.gx2_gated_rec[s][k].exchange(0);
            any += imm[k] + rec[k];
        }
        if (any == 0) continue;
        std::snprintf(buf, sizeof buf, "%s%s:own%.1f+%.1f,draw%.1f+%.1f,other%.1f+%.1f", gx2.empty() ? "" : ";",
                      kSlotName[s], imm[0] / f, rec[0] / f, imm[1] / f, rec[1] / f, imm[2] / f, rec[2] / f);
        gx2 += buf;
    }
    if (!gx2.empty()) out += " gx2gated=" + gx2;
    // fableF2 REC: record-tier calls (no lock), per slot; printed when any was counted.
    std::string rec;
    for (uint32_t s = 0; s < kSlots; ++s) {
        const uint64_t n = t.gx2rec[s].exchange(0);
        if (n == 0) continue;
        std::snprintf(buf, sizeof buf, "%s%s:%.1f", rec.empty() ? "" : ",", kSlotName[s], n / f);
        rec += buf;
    }
    if (!rec.empty()) out += " gx2rec=" + rec;
    out += recarena::census(f);  // nxrecalloc (empty when off)
    return out;
}
void note_gx2_gated(uint32_t kind_index, bool recording) {
    auto& t = totals();
    const uint32_t s = t_slot < kSlots ? t_slot : 3;
    (recording ? t.gx2_gated_rec : t.gx2_gated)[s][kind_index < 3 ? kind_index : 2].fetch_add(
        1, std::memory_order_relaxed);
}
Totals& totals() {
    static Totals t;
    return t;
}
thread_local uint32_t t_slot = 3;
thread_local bool t_main = false;
namespace {
thread_local uint64_t t_acquired_ns = 0;
uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace
void note_acquired(uint64_t wait_ns, bool contended) {
    auto& t = totals();
    const uint32_t s = t_slot < kSlots ? t_slot : 3;
    t.acq[s].fetch_add(1, std::memory_order_relaxed);
    if (contended) {
        t.contended[s].fetch_add(1, std::memory_order_relaxed);
        t.wait_ns[s].fetch_add(wait_ns, std::memory_order_relaxed);
        if (t_main) {
            t.main_wait_ns.fetch_add(wait_ns, std::memory_order_relaxed);
            t.main_wait_cum.fetch_add(wait_ns, std::memory_order_relaxed);
        }
    }
    t_acquired_ns = now_ns();
    if (census_on()) {
        g_holder_thread.store(t_thread, std::memory_order_relaxed);
        g_holder_pc.store(t_import_pc, std::memory_order_relaxed);
        // leave() clears t_import_pc before the gate is released: keep what this hold is for.
        t_acquired_thread = t_thread;
        t_acquired_pc = t_import_pc;
    }
}
void note_released() {
    if (t_acquired_ns == 0) return;
    const uint32_t s = t_slot < kSlots ? t_slot : 3;
    const uint64_t held = now_ns() - t_acquired_ns;
    totals().hold_ns[s].fetch_add(held, std::memory_order_relaxed);
    totals().hold_cum[s].fetch_add(held, std::memory_order_relaxed);
    t_acquired_ns = 0;
    if (census_on()) {
        // Still inside the gate (the callers release after this), so the plain table needs no lock of its own.
        g_hold_table.add(t_acquired_thread, t_acquired_pc, held);
        if (t_acquired_pc == 0) {
            totals().sched_hold_ns[s].fetch_add(held, std::memory_order_relaxed);
            totals().sched_acq[s].fetch_add(1, std::memory_order_relaxed);
        }
    }
}
void note_leaf() {
    totals().leaf[t_slot < kSlots ? t_slot : 3].fetch_add(1, std::memory_order_relaxed);
}
std::string take_line(uint64_t frames) {
    auto& t = totals();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string out;
    char buf[160];
    for (uint32_t s = 0; s < kSlots; ++s) {
        const uint64_t w = t.wait_ns[s].exchange(0), h = t.hold_ns[s].exchange(0);
        const uint64_t a = t.acq[s].exchange(0), c = t.contended[s].exchange(0);
        const uint64_t l = t.leaf[s].exchange(0), g = t.gx2own[s].exchange(0);
        std::snprintf(buf, sizeof buf, " %s%u=wait:%.3f,hold:%.3f,acq:%.1f,cont:%.1f,leaf:%.1f", s < 3 ? "c" : "o",
                      s < 3 ? s : 0, w / 1e6 / f, h / 1e6 / f, a / f, c / f, l / f);
        out += buf;
        buf[0] = '\0';
        if (g != 0) std::snprintf(buf, sizeof buf, ",gx2own:%.1f", g / f);
        out += buf;
    }
    std::snprintf(buf, sizeof buf, " main_wait=%.3f idle=%.1f", t.main_wait_ns.exchange(0) / 1e6 / f,
                  t.idle_rounds.exchange(0) / f);
    out += buf;
    return out;
}
}  // namespace gatecost

namespace {
// nxgate NWIIU_GATE_HANDOFF=1: spin <= NWIIU_GATE_SPIN_US, then block on a condvar (gate_handoff.h) instead of the
// 2000-turn spin + 10 us sleep loop. Default off = the loop below, byte-for-byte the old behaviour.
bool gate_handoff_enabled() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_GATE_HANDOFF");
        return v != nullptr && v[0] == '1' && v[1] == '\0';
    }();
    return on;
}

// Short critical sections (scheduler pick, one HLE call) handed between three
// busy host threads: spin briefly, then either yield (default) or park on the
// atomic while an HLE owner is active. Satisfies Lockable for
// condition_variable_any.
class SpinThenBlockMutex {
public:
    SpinThenBlockMutex() : handoff_on_(gate_handoff_enabled()) {
        if (handoff_on_) handoff_.set_config(gatehandoff::config_from_env());
    }
    void lock() {
        if (gatecost::on()) {
            lock_measured();
            return;
        }
        lock_plain();
    }
    void lock_measured() {
        if (try_lock_raw()) {
            hle_time_profile::acquired();
            gatecost::note_acquired(0, false);
            return;
        }
        const auto t0 = std::chrono::steady_clock::now();
        gatecost::note_contended_start();  // nxgate census: who holds the gate when this thread starts to wait
        lock_plain();
        gatecost::note_acquired(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now() - t0).count()),
                                true);
    }
    void lock_plain() {
        if (handoff_on_) {
            const uint64_t t0 = gatecost::census_on() ? gatehandoff::mono_ns() : 0;
            if (handoff_.lock() && t0 != 0) gatecost::note_slept(1, gatehandoff::mono_ns() - t0);
            hle_time_profile::acquired();
            return;
        }
        const waitsite::TagScope ws_tag(waitsite::kGate);  // yoshiwaits: NWIIU_NX_WAIT_SITES
        waitsite::SpinTimer ws_spin(thrcensus::t_role, waitsite::kGate);
        for (int spin = 0; spin < 2000; ++spin) {
            if (!locked_.load(std::memory_order_relaxed) &&
                !locked_.exchange(true, std::memory_order_acquire)) {
                if (spin != 0) cnt::add(cnt::k_spin_gate, static_cast<uint64_t>(spin));  // nxcnt
                hle_time_profile::acquired();
                return;
            }
#if defined(__aarch64__)
            asm volatile("yield");
#endif
        }
        cnt::add(cnt::k_spin_gate, 2000);  // nxcnt
        ws_spin.stop();
        const bool census = gatecost::census_on();
        uint64_t sleeps = 0;
        const uint64_t t0 = census ? gatehandoff::mono_ns() : 0;
        const thrcensus::Scope blocked(thrcensus::kGate);  // nxsync28: the sleeping half of the gate without hand-off
        while (locked_.exchange(true, std::memory_order_acquire)) {
            if (hle_wait_parking_enabled()) {
                locked_.wait(true, std::memory_order_relaxed);
            } else {
#if defined(NWIIU_PLATFORM_SWITCH)
                // nxbest3: a Horizon yield only runs threads of the same priority on this core; the owner may be
                // a lower-priority thread here, so sleep 10 us (the "-nx" ports' bounded-spin rule).
                std::this_thread::sleep_for(std::chrono::microseconds(10));
#else
                std::this_thread::yield();
#endif
            }
            ++sleeps;
        }
        if (census && sleeps != 0) gatecost::note_slept(sleeps, gatehandoff::mono_ns() - t0);
        hle_time_profile::acquired();
    }
    bool try_lock() {
        const bool acquired = try_lock_raw();
        if (acquired) hle_time_profile::acquired();
        if (acquired && gatecost::on()) gatecost::note_acquired(0, false);
        return acquired;
    }
    void unlock() {
        hle_time_profile::released();
        if (gatecost::on()) gatecost::note_released();
        if (handoff_on_) {
            handoff_.unlock();
            return;
        }
        locked_.store(false, std::memory_order_release);
        if (hle_wait_parking_enabled()) locked_.notify_one();
    }
    gatehandoff::Stats* handoff_stats() { return handoff_on_ ? &handoff_.stats() : nullptr; }

private:
    bool try_lock_raw() {
        if (handoff_on_) return handoff_.try_lock();
        return !locked_.load(std::memory_order_relaxed) && !locked_.exchange(true, std::memory_order_acquire);
    }
    const bool handoff_on_;
    std::atomic<bool> locked_{};
    gatehandoff::HandoffLock handoff_;
};

// nxgate NWIIU_GX2_GATE=own (gx2_gate.h): the GX2 lock. Re-entrant per thread through t_gx2_depth.
gatehandoff::HandoffLock& gx2_lock_object() {
    static gatehandoff::HandoffLock l(gatehandoff::config_from_env());
    static const bool tagged = (l.set_cause(thrcensus::kGx2), true);  // nxsync28
    (void)tagged;
    return l;
}
thread_local uint32_t t_gx2_depth = 0;
std::atomic<bool> g_gx2_active{false};  // word on AND the gate is in use (set by run_host_threads)
std::atomic<bool> g_gx2_draw{false};    // NWIIU_GX2_GATE=draw AND the live render thread (kOwnDraw -> own)
// fableF2 NWIIU_GX2_REC: 0 = off, 1 = record tier on, 2 = on + check (set by run_host_threads with g_gx2_active).
std::atomic<int> g_gx2_rec{0};
std::atomic<uint64_t> g_rec_fallback{0}, g_rec_unwrapped{0}, g_rec_slot_foreign{0};
// check mode: the host thread that first recorded into each Cafe core's slot without a lock (0 = none yet).
std::array<std::atomic<uint64_t>, 3> g_rec_slot_thread{};
std::atomic<uint64_t> g_rec_thread_ids{0};
thread_local uint64_t t_rec_thread_id = 0;
// fableF2 NWIIU_GX2_SEG: 0 = off, 1 = on, 2 = check (set by run_host_threads; needs the draw tier).
std::atomic<int> g_gx2_seg{0};
std::atomic<uint32_t> g_last_gated_thread{0}, g_last_gated_pc{0};
// nxgx2cap NWIIU_NX_GX2_OFFGATE (gx2_gate.h): set by run_host_threads with g_gx2_active.
std::atomic<bool> g_gx2_offgate{false};
std::atomic<uint64_t> g_offgate_takes{0}, g_offgate_trades{0}, g_offgate_pm4{0};
uint64_t g_offgate_line[3] = {};  // census line: totals at the last line (census writer only)
void gx2_lock() {
    if (t_gx2_depth++ == 0) gx2_lock_object().lock();
}
void gx2_unlock() {
    if (--t_gx2_depth == 0) gx2_lock_object().unlock();
}
} // namespace

namespace gx2gate {
thread_local uint8_t t_kind = 0;
thread_local uint32_t t_pc = 0;
void lock_for_copy() { gx2_lock(); }
void unlock_for_copy() { gx2_unlock(); }
CopyGuard::CopyGuard() : taken(g_gx2_active.load(std::memory_order_relaxed)) {
    if (taken) gx2_lock();
}
CopyGuard::~CopyGuard() {
    if (taken) gx2_unlock();
}
namespace {
bool (*g_escalate)(void*) = nullptr;
std::atomic<void*> g_escalate_host{nullptr};
}  // namespace
bool (*g_escalate_rec)(void*) = nullptr;
struct SegOps {
    bool (*can)(void*);
    int (*need_big)(void*, const SegHook*);
    void (*drop_big)(void*);
    bool (*yield)(void*, const SegHook*);
};
SegOps g_seg_ops{};
int seg_active() { return g_gx2_seg.load(std::memory_order_relaxed); }
bool seg_can() {
    if (g_gx2_seg.load(std::memory_order_relaxed) == 0) return false;
    void* host = g_escalate_host.load(std::memory_order_acquire);
    return host != nullptr && g_seg_ops.can(host);
}
int seg_need_big(const SegHook* hook) {
    void* host = g_escalate_host.load(std::memory_order_acquire);
    return host != nullptr && g_seg_ops.need_big != nullptr ? g_seg_ops.need_big(host, hook) : -1;
}
void seg_drop_big() {
    void* host = g_escalate_host.load(std::memory_order_acquire);
    if (host != nullptr && g_seg_ops.drop_big != nullptr) g_seg_ops.drop_big(host);
}
bool seg_yield(const SegHook* hook) {
    void* host = g_escalate_host.load(std::memory_order_acquire);
    return host != nullptr && g_seg_ops.yield != nullptr && g_seg_ops.yield(host, hook);
}
uint32_t seg_last_gated_thread() { return g_last_gated_thread.load(std::memory_order_relaxed); }
uint32_t seg_last_gated_pc() { return g_last_gated_pc.load(std::memory_order_relaxed); }
thread_local uint8_t t_rec = 0;
uint64_t rec_fallbacks() { return g_rec_fallback.load(std::memory_order_relaxed); }
bool offgate_active() { return g_gx2_offgate.load(std::memory_order_relaxed); }
uint64_t offgate_takes() { return g_offgate_takes.load(std::memory_order_relaxed); }
uint64_t offgate_trades() { return g_offgate_trades.load(std::memory_order_relaxed); }
uint64_t offgate_pm4() { return g_offgate_pm4.load(std::memory_order_relaxed); }
void note_offgate_trade() { g_offgate_trades.fetch_add(1, std::memory_order_relaxed); }
void note_offgate_pm4() { g_offgate_pm4.fetch_add(1, std::memory_order_relaxed); }
uint64_t rec_unwrapped() { return g_rec_unwrapped.load(std::memory_order_relaxed); }
uint64_t rec_slot_foreign() { return g_rec_slot_foreign.load(std::memory_order_relaxed); }
bool escalate_rec_to_big() {
    void* host = g_escalate_host.load(std::memory_order_acquire);
    return host != nullptr && g_escalate_rec != nullptr && g_escalate_rec(host);
}
bool escalate_to_big() {
    if (escalation_disabled_for_test().load(std::memory_order_relaxed)) return false;
    void* host = g_escalate_host.load(std::memory_order_acquire);
    return host != nullptr && g_escalate(host);
}
}  // namespace gx2gate

struct Machine::HostThreads final : HleGate {
    explicit HostThreads(Machine& owner) : machine(owner) {}

    // nxgate: the executor stores the import's gx2gate kind + pc in thread-locals right before enter().
    // Taken: 1 = big gate, 2 = GX2 lock only (owner thread, own-kind setter), 3 = big gate + GX2 lock.
    // fableF2 REC: 4 = no lock (record tier: a recordable gx2 import while the caller's own Cafe core records a
    // display list; the handler only appends to that core's list, gx2_gate.h).
    void enter() override {
        capcensus::note_enter();  // NWIIU_NX_CAP_CENSUS (word off: one flag test)
        const uint8_t cached = gx2gate::t_kind;
        const uint8_t kind = cached & gx2gate::kKindMask;
        gx2gate::t_kind = gx2gate::kNone;
        gatecost::t_import_pc = gx2gate::t_pc;
        uint8_t took = 1;
        if (kind != gx2gate::kNone && g_gx2_active.load(std::memory_order_relaxed)) {
            if ((cached & gx2gate::kRecordable) != 0 && t_depth == 0 &&
                g_gx2_rec.load(std::memory_order_relaxed) != 0 && core_recording()) {
                took = 4;
                gx2gate::t_rec = 1;
                if (gatecost::on()) gatecost::note_gx2_rec();
                if (g_gx2_rec.load(std::memory_order_relaxed) == 2) rec_check_slot();
                t_took[0] = took;
                ++t_depth;
                return;
            }
            const bool own_kind =
                kind == gx2gate::kOwn || (kind == gx2gate::kOwnDraw && g_gx2_draw.load(std::memory_order_relaxed));
            if (own_kind && owner_ok()) {
                took = 2;
                gx2_lock();
                if (gatecost::on()) gatecost::note_gx2_own();
            } else if (kind == gx2gate::kOffgate && t_depth == 0 &&
                       g_gx2_offgate.load(std::memory_order_relaxed)) {
                // nxgx2cap: End / Copy of any thread on the GX2 lock alone; the handler trades up
                // (escalate) for the parts that need the big gate.
                took = 2;
                gx2_lock();
                g_offgate_takes.fetch_add(1, std::memory_order_relaxed);
            } else {
                took = 3;
                big.lock();
                gx2_lock();
                if (g_gx2_seg.load(std::memory_order_relaxed) == 2) {
                    g_last_gated_thread.store(Machine::current_ != nullptr ? Machine::current_->address : 0,
                                              std::memory_order_relaxed);
                    g_last_gated_pc.store(gx2gate::t_pc, std::memory_order_relaxed);
                }
            }
        } else {
            big.lock();
        }
        // fable-L4 census v2: gx2 imports under the big gate, split by "this core records a display list".
        if (kind != gx2gate::kNone && took != 2 && gatecost::census_on()) note_gx2_gated_census(kind);
        if (t_depth < kDepth) t_took[t_depth] = took;
        ++t_depth;
    }
    void leave() override {
        gatecost::t_import_pc = 0;
        --t_depth;
        const uint8_t took = t_depth < kDepth ? t_took[t_depth] : 1;
        if (took == 4) {
            if (gx2gate::t_rec == 1) rec_note_unwrapped();
            gx2gate::t_rec = 0;
            return;
        }
        if (t_depth == 0) t_seg_big = false;
        if (took != 1) gx2_unlock();
        if (took != 2) big.unlock();
    }
    // fableF2 SEG (gx2_gate.h): segmented replay on the owner thread. Only at depth 1 with the GX2 lock held once,
    // so a window (GX2 lock released, big gate, GX2 lock) never holds anything while it waits: lock order holds.
    static thread_local bool t_seg_big;  // the big gate is held because SEG took it
    bool seg_can_here() const {
        return t_depth == 1 && t_gx2_depth == 1 && (t_took[0] == 2 || (t_took[0] == 3 && t_seg_big));
    }
    int seg_need_big(const gx2gate::SegHook* hook) {
        if (t_depth != 1) return -1;
        uint8_t& took = t_took[0];
        if (took == 1 || took == 3) return 0;
        if (took != 2 || t_gx2_depth != 1) return -1;
        if (gx2gate::seg_big_disabled_for_test().load(std::memory_order_relaxed)) return 0;
        if (big.try_lock()) {
            took = 3;
            t_seg_big = true;
            return 1;
        }
        if (hook != nullptr) hook->before(hook->ctx);
        gx2_unlock();
        big.lock();
        gx2_lock();
        took = 3;
        t_seg_big = true;
        if (hook != nullptr) hook->after(hook->ctx);
        return 2;
    }
    void seg_drop_big() {
        if (t_depth != 1 || t_took[0] != 3 || !t_seg_big) return;
        big.unlock();
        t_took[0] = 2;
        t_seg_big = false;
    }
    bool seg_yield(const gx2gate::SegHook* hook) {
        if (t_depth != 1 || t_took[0] != 2 || t_gx2_depth != 1) return false;
        auto& l = gx2_lock_object();
        if (l.blocked_waiters() == 0) return false;
        if (hook != nullptr) hook->before(hook->ctx);
        const bool window = l.yield_to_waiter();
        if (hook != nullptr) hook->after(hook->ctx);
        return window;
    }
    // fableF2 REC: reading the own slot's `active` needs no lock: only the host thread serving this Cafe core
    // writes it (Begin/End; the worker -> core map is static), and RecorderSlots keeps whole-state copies off it.
    bool core_recording() const {
        if (Machine::current_ == nullptr || Machine::current_core_ >= 3) return false;
        return machine.cafe_runtime_.gx2().state().display_lists[Machine::current_core_].active;
    }
    // =check: each Cafe core's slot is recorded without a lock by one host thread only.
    static void rec_check_slot() {
        if (gx2gate::t_rec == 0) return;
        if (t_rec_thread_id == 0) t_rec_thread_id = g_rec_thread_ids.fetch_add(1, std::memory_order_relaxed) + 1;
        auto& slot = g_rec_slot_thread[Machine::current_core_];
        uint64_t expected = 0;
        if (slot.compare_exchange_strong(expected, t_rec_thread_id, std::memory_order_relaxed) ||
            expected == t_rec_thread_id)
            return;
        if (g_rec_slot_foreign.fetch_add(1, std::memory_order_relaxed) < 8)
            std::fprintf(stderr, "gx2rec-check: core %u slot recorded by host thread %llu (first was %llu) pc %08X\n",
                         Machine::current_core_, static_cast<unsigned long long>(t_rec_thread_id),
                         static_cast<unsigned long long>(expected), gx2gate::t_pc);
    }
    static void rec_note_unwrapped() {
        const uint64_t n = g_rec_unwrapped.fetch_add(1, std::memory_order_relaxed);
        if (n < 8 && g_gx2_rec.load(std::memory_order_relaxed) == 2)
            std::fprintf(stderr, "gx2rec-check: record tier without the record wrapper pc %08X (#%llu)\n",
                         gatecost::t_import_pc, static_cast<unsigned long long>(n + 1));
    }
    // fableF2 gx2gate::escalate_rec_to_big: the record tier (no lock) -> big gate + GX2 lock. Only at depth 1,
    // where the thread holds nothing (enter() takes the record tier only at depth 0), so lock order holds.
    bool escalate_rec() {
        if (t_depth != 1 || t_took[0] != 4) return false;
        big.lock();
        gx2_lock();
        t_took[0] = 3;
        gx2gate::t_rec = 0;
        const uint64_t n = g_rec_fallback.fetch_add(1, std::memory_order_relaxed);
        if (n < 8 && g_gx2_rec.load(std::memory_order_relaxed) == 2)
            std::fprintf(stderr, "gx2rec-check: rec_fallback (no active list in the record tier) pc %08X (#%llu)\n",
                         gatecost::t_import_pc, static_cast<unsigned long long>(n + 1));
        return true;
    }
    // nxL3 gx2gate::escalate_to_big: innermost enter() took only the GX2 lock -> big gate + GX2 lock.
    bool escalate() {
        if (t_depth == 0 || t_depth > kDepth || t_took[t_depth - 1] != 2 || t_gx2_depth != 1) return false;
        gx2_unlock();
        big.lock();
        gx2_lock();
        t_took[t_depth - 1] = 3;
        return true;
    }
    void note_gx2_gated_census(uint8_t kind) {
        bool recording = false;
        if (Machine::current_ != nullptr && Machine::current_core_ < 3)
            recording = machine.cafe_runtime_.gx2().state().display_lists[Machine::current_core_].active;
        gatecost::note_gx2_gated(kind == gx2gate::kOwn ? 0u : kind == gx2gate::kOwnDraw ? 1u : 2u, recording);
    }
    // First guest thread with an own-kind call owns the GX2 fast path; others are logged once and gated.
    bool owner_ok() {
        const Machine::Thread* t = Machine::current_;
        const uint32_t me = t != nullptr ? t->address : 0;
        if (me == 0) return false;
        uint32_t expected = 0;
        if (gx2_owner.compare_exchange_strong(expected, me, std::memory_order_relaxed)) {
            std::fprintf(stderr, "nxgate: GX2 own-gate owner thread %08X (first setter pc %08X)\n", me,
                         gx2gate::t_pc);
            return true;
        }
        if (expected == me) return true;
        if (!gx2_foreign_logged.exchange(true, std::memory_order_relaxed))
            std::fprintf(stderr,
                         "nxgate: GX2 setter from a second thread %08X (owner %08X, pc %08X): that thread takes the "
                         "big gate + GX2 lock\n",
                         me, expected, gx2gate::t_pc);
        return false;
    }
    std::atomic<uint32_t> gx2_owner{0};
    std::atomic<bool> gx2_foreign_logged{false};
    static constexpr uint32_t kDepth = 4;
    static thread_local uint8_t t_took[kDepth];
    static thread_local uint32_t t_depth;

    // Runs `work` on the host main thread and waits for it.
    void run_on_main(const std::function<void()>& work) {
        if (std::this_thread::get_id() == main_id) {
            work();
            return;
        }
        // The event runs on behalf of the requesting guest thread (which
        // holds the big lock and waits), so it sees that thread as current.
        Request request{&work, Machine::current_, Machine::current_core_,
                        Machine::slice_start_instruction_count_};
        std::unique_lock control(ctl);
        requests.push_back(&request);
        notify_main();
        done_cv.wait(control, [&] { return request.done; });
    }

    // wake the main thread, which waits either on ctl_cv or (async
    // render) inside the renderer's ring service.
    void notify_main() {
        ctl_cv.notify_all();
        machine.cafe_runtime_.gx2().main_wake();
    }
    // Main-thread wait. Async render: keep consuming the render ring while
    // waiting (with `control` released), re-checking the predicate between
    // render commands.
    template <class Pred>
    void wait_main(std::unique_lock<std::mutex>& control, Pred pred) {
        auto& gx2 = machine.cafe_runtime_.gx2();
        if (!gx2.async_render()) {
            ctl_cv.wait(control, [&] {
                service(control);
                return pred();
            });
            return;
        }
        for (;;) {
            service(control);
            if (pred()) {
                return;
            }
            control.unlock();
            nwii::runtime::spikesample::on_render_service();
        gx2.main_service(2000);
            control.lock();
        }
    }

    // Main thread: run queued renderer work. Called with `control` held.
    void service(std::unique_lock<std::mutex>& control) {
        while (!requests.empty()) {
            Request* request = requests.front();
            requests.pop_front();
            control.unlock();
            Machine::current_ = request->thread;
            Machine::current_core_ = request->core;
            Machine::slice_start_instruction_count_ = request->slice_start;
            (*request->work)();
            Machine::current_ = nullptr;
            control.lock();
            request->done = true;
            done_cv.notify_all();
        }
    }

    struct Request {
        const std::function<void()>* work;
        Machine::Thread* thread;
        uint32_t core;
        uint64_t slice_start;
        bool done{};
    };

    Machine& machine;
    // Scheduler + all HLE state.
    SpinThenBlockMutex big;
    std::condition_variable_any sched_cv;
    uint32_t idle{}; // workers waiting in sched_cv / worker_cv (guarded by big)
    // multicore2: one wait per worker, so a wake-up reaches only the workers that can run the ready thread
    // (host_notify.h). worker_cores = bit c set when the worker serves Cafe core c. Guarded by big.
    std::array<std::condition_variable_any, 3> worker_cv;
    std::array<bool, 3> worker_idle{};
    std::array<uint8_t, 3> worker_cores{};
    std::array<bool, 3> signalled{};  // nxwakeprecise: a wake was sent since this worker's park (guarded by big)
    bool notify_all_word = [] {
        const char* v = std::getenv("NWIIU_GUEST_CORES_NOTIFY");
        return v != nullptr && std::string_view(v) == "all";
    }();
    void wake_all() {
        // nxround2: a spinning idle worker (NWIIU_NX_IDLE_SPIN) waits on its kick counter, not on its cv.
        for (auto& k : idle_shared.kick) k.fetch_add(1, std::memory_order_release);
        if (parkword::on())  // nxtimedpark ParkWord: parked workers sleep on their kick word
            for (auto& k : idle_shared.kick) parkword::wake(k, 0);
        sched_cv.notify_all();
        for (auto& cv : worker_cv) cv.notify_all();
    }
    // Wake idle worker w. nxtimedpark NWIIU_NX_PARK_WORD (park_word.h): bump its kick word and wake that word (one
    // svc on the Switch) instead of its condition variable. Under the gate.
    void signal_worker(uint32_t w, bool all) {
        if (parkword::on()) {
            idle_shared.kick[w].fetch_add(1, std::memory_order_release);
            parkword::wake(idle_shared.kick[w], 1);
            return;
        }
        if (all) worker_cv[w].notify_all();
        else worker_cv[w].notify_one();
    }
    idlespin::Shared idle_shared;  // nxround2 (idle_spin.h)
    // nxb3probe (census only, guarded by big): Cafe core of each running slice; open stealable interval per worker.
    std::array<uint32_t, 3> running_core{};
    std::array<uint64_t, 3> steal_since{};
    bool steal_now(uint32_t w) {
        uint32_t running = 0;
        for (uint32_t i = 0; i < active.size(); ++i)
            if (active[i] != nullptr) running |= 1u << running_core[i];
        const uint32_t own = worker_cores[w];
        const uint64_t tick = machine.clock_tie_ != nullptr && machine.clock_tie_->started()
                                  ? machine.clock_tie_->target_ticks()
                                  : machine.coreinit_.ticks();
        const bool due = std::any_of(machine.threads_.begin(), machine.threads_.end(), [&](const Thread& t) {
            return t.state == ThreadState::waiting && t.sleeping && (t.affinity & own) != 0 &&
                   t.wake_tick <= tick + idlespin::kStealQuantumTicks;
        });
        return idlespin::stealable(own, running, !machine.pending_callbacks_.empty(), due, [&](uint32_t core) {
            return machine.pick_for_core(core, nullptr, true, nullptr, nullptr) != nullptr;
        });
    }
    // nxmpcensus: a worker with two Cafe cores runs one while a thread of the other is ready (both_us).
    void both_update() {
        const uint64_t now = mpcensus::now_ns();
        for (uint32_t w = 0; w < active.size(); ++w) {
            const uint32_t own = worker_cores[w];
            bool open = false;
            if (active[w] != nullptr && (own & (own - 1)) != 0)
                for (uint32_t core = 0; core < 3 && !open; ++core)
                    open = core != running_core[w] && (own & (1u << core)) != 0 &&
                           machine.pick_for_core(core, nullptr, true, nullptr, nullptr) != nullptr;
            mpcensus::both(w, open, now);
        }
    }
    // Re-evaluate every idle worker (after an enqueue, a dispatch or a slice end).
    void steal_update() {
        if (mpcensus::on()) both_update();
        if (idle == 0 || !gatecost::census_on()) return;
        const uint64_t now = idlespin::now_ns();
        for (uint32_t w = 0; w < worker_idle.size(); ++w)
            if (worker_idle[w])
                idlespin::steal_note(steal_since[w], steal_now(w), now, idlespin::counters().w[w].steal_ns);
    }
    std::vector<std::thread> workers;
    std::thread::id main_id;
    uint32_t busy{}; // workers inside an unlocked slice (guarded by big)
    // A guest wakeup may make a thread ready before its previous run_slice
    // has returned. Ownership is by object, not recyclable guest address.
    std::array<const Thread*, 3> active{}; // guarded by big

    // Run control, renderer funnel (guarded by ctl).
    std::mutex ctl;
    std::condition_variable ctl_cv;  // to main: request/budget/terminal/park
    std::condition_variable park_cv; // to workers: resume/shutdown
    std::condition_variable done_cv; // to requesters: work done
    std::deque<Request*> requests;
    bool paused{true};
    bool shutdown{};
    uint32_t parked{};
    uint64_t run_start{};
    uint64_t budget{};
    bool budget_reached{};
    std::optional<ExecutionStop> terminal;
    // nxsched NWIIU_NX_SCHED=hostthreads: lock-free mirror of the four stop fields + the budget window. Every writer
    // calls publish_gate() under ctl right after its change (always, the word only gates the readers).
    schedshape::RunGate gate;
    void publish_gate() { gate.publish(shutdown, paused, budget_reached, terminal.has_value()); }

    std::atomic<uint64_t> executed{};
    uint64_t quantum{kSchedulerQuantum};
};
thread_local uint8_t Machine::HostThreads::t_took[Machine::HostThreads::kDepth] = {};
thread_local uint32_t Machine::HostThreads::t_depth = 0;
thread_local bool Machine::HostThreads::t_seg_big = false;

void Machine::HostThreadsDeleter::operator()(HostThreads* host) const {
    delete host;
}

bool Machine::host_threads_parked() const {
    if (host_ == nullptr) return true;
    std::lock_guard control(host_->ctl);
    return host_->paused && host_->parked == host_->workers.size() && host_->requests.empty();
}

void Machine::sleep_host_until(int64_t deadline_ns) {
    const auto deadline = std::chrono::steady_clock::time_point(
        std::chrono::nanoseconds(deadline_ns));
    // revB: a handler that holds the GX2 lock (NWIIU_GX2_GATE: an own-kind call took ONLY the GX2 lock, a gated
    // gx2 call took big gate + GX2 lock) sleeps with what it holds: releasing the big gate here would unlock a gate
    // the own-kind call never took, and the relock would take big after GX2 (reverse lock order -> deadlock with
    // any big-then-GX2 taker, e.g. on_guest_copy).
    if (host_ == nullptr || current_ == nullptr || t_gx2_depth != 0) {
        std::this_thread::sleep_until(deadline);
        return;
    }
    // Keep this guest context running on its core; release only the global HLE
    // gate. Reacquire it before the handler touches any shared runtime state.
    struct Relock {
        SpinThenBlockMutex& mutex;
        ~Relock() { mutex.lock(); }
    } relock{host_->big};
    host_->big.unlock();
    std::this_thread::sleep_until(deadline);
}

// ---- cooperative scheduler off the main thread ------------------
thread_local bool Machine::coop_guest_thread_ = false;

struct Machine::CoopAsync {
    std::thread thread;
    std::mutex m;
    std::condition_variable cv;
    bool job{};
    bool done{};
    bool shutdown{};
    uint64_t budget{};
    uint64_t quantum{};
    ExecutionStop result;
    std::exception_ptr error;
    std::atomic<uint64_t> guest_ns{0};  // nxspeed: time inside run() on the guest thread
};

uint64_t Machine::coop_guest_ns() const {
    return coop_async_ ? coop_async_->guest_ns.load(std::memory_order_relaxed) : 0;
}

void Machine::CoopAsyncDeleter::operator()(CoopAsync* coop) const {
    delete coop;
}

// The cooperative scheduler (Machine::run, unchanged and deterministic) runs
// on one dedicated guest host thread; the calling (SDL main) thread consumes
// the render ring until that budget slice is done. Between run() calls the
// guest thread is idle, so pump_events()/VPAD stay race-free as before.
ExecutionStop Machine::run_coop_async(uint64_t global_instruction_budget,
                                      uint64_t quantum) {
    auto& gx2 = cafe_runtime_.gx2();
    if (coop_async_ == nullptr) {
        coop_async_.reset(new CoopAsync);
        auto* coop = coop_async_.get();
        // macbest NWIIU_MAC_THREAD_RT (mac_thread_rt.h): hook installed before the guest thread announces its role.
        const macrt::Mode mac_rt = macrt::install_from_env();
        coop->thread = std::thread([this, coop] {
            coop_guest_thread_ = true;
            // nxspeed: the guest runs on the guest core, the caller (render ring consumer) stays where it is
            ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::guest);
            thrcensus::init_from_env();  // nxsync28
            thrcensus::set_role(thrcensus::kMain);
#if defined(__APPLE__)
            // csrender: with a live-read render thread the guest thread is
            // the frame's critical path; keep it on the performance cores.
            if (cafe_runtime_.gx2().render_live()) {
                pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
            }
#endif
            std::unique_lock lock(coop->m);
            for (;;) {
                coop->cv.wait(lock,
                              [&] { return coop->job || coop->shutdown; });
                if (coop->shutdown) {
                    return;
                }
                coop->job = false;
                const uint64_t budget = coop->budget;
                const uint64_t slice = coop->quantum;
                lock.unlock();
                ExecutionStop result;
                std::exception_ptr error;
                const auto guest_t0 = std::chrono::steady_clock::now();
                try {
                    result = run(budget, slice);
                } catch (...) {
                    error = std::current_exception();
                }
                coop->guest_ns.fetch_add(static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now() - guest_t0).count()),
                    std::memory_order_relaxed);
                lock.lock();
                coop->result = std::move(result);
                coop->error = error;
                coop->done = true;
                cafe_runtime_.gx2().main_wake();
            }
        });
        std::fprintf(stderr, "ASYNC-RENDER: cooperative scheduler on a "
                             "guest host thread, main thread renders\n");
        if (mac_rt != macrt::Mode::off) {  // macbest: the caller is the render-ring consumer
            threadrole::apply(threadrole::Role::render);
            std::fprintf(stderr, "MAC-THREAD-RT mode=%s period_ms=%.2f comp_pct=%u (guest + render)\n",
                         macrt::name(mac_rt), macrt::config().period_ms, macrt::config().comp_pct);
        }
    }
    auto& coop = *coop_async_;
    {
        std::lock_guard lock(coop.m);
        coop.budget = global_instruction_budget;
        coop.quantum = quantum;
        coop.done = false;
        coop.job = true;
    }
    coop.cv.notify_all();
    for (;;) {
        {
            std::lock_guard lock(coop.m);
            if (coop.done) {
                break;
            }
        }
        nwii::runtime::spikesample::on_render_service();
        gx2.main_service(2000);
    }
    std::lock_guard lock(coop.m);
    if (coop.error) {
        std::rethrow_exception(coop.error);
    }
    return coop.result;
}

Machine::~Machine() {
    exit_fast_disarm();  // nxmpexit
    if (coop_async_ != nullptr) {
        {
            std::lock_guard lock(coop_async_->m);
            coop_async_->shutdown = true;
        }
        coop_async_->cv.notify_all();
        coop_async_->thread.join();
    }
    if (host_ == nullptr) {
        return;
    }
    {
        std::lock_guard control(host_->ctl);
        host_->shutdown = true;
        host_->publish_gate();
    }
    host_->park_cv.notify_all();
    host_->wake_all();
    for (auto& worker : host_->workers) {
        worker.join();
    }
    executor_.set_hle_gate(nullptr);
    cafe_runtime_.gx2().set_event_dispatch({});
}

thread_local uint8_t hostnotify::t_cores = hostnotify::kAll;
thread_local uint8_t hostnotify::t_own_cores = 0;

void Machine::offgate_kick_workers() {
    if (host_) host_->wake_all();
}

void Machine::notify_host_threads() {
    // Only wake idle workers; requeueing the thread a worker just ran needs
    // no wake-up (that worker picks again itself).
    const uint8_t cores = hostnotify::t_cores;
    hostnotify::t_cores = hostnotify::kAll;
    const uint8_t own = hostnotify::t_own_cores;  // nxwakeprecise: set by a slice-left caller
    hostnotify::t_own_cores = 0;
    host_->steal_update();  // nxb3probe
    if (host_->idle == 0 || requeue_self_) return;
    const bool census = gatecost::census_on();
    auto& sig = idlespin::counters().sig;
    // nxround2: an idle worker that spins (NWIIU_NX_IDLE_SPIN) gets a kick instead of a cv signal (idle_spin.h).
    const auto wake_idle = [&](uint32_t w, bool all) {
        host_->signalled[w] = true;
        if (!idlespin::wake_one(host_->idle_shared, w, census)) return;
        host_->signal_worker(w, all);
        if (census) sig.fetch_add(1, std::memory_order_relaxed);
    };
    const int precise = host_->notify_all_word ? 0 : hostnotify::precise();
    if (precise != 0 && own != 0) {
        // nxwakeprecise (host_notify.h): this worker left the thread ready and picks again itself.
        const bool pending = !pending_callbacks_.empty();
        uint8_t ready = 0;
        if (pending)
            for (const auto& t : threads_)
                if (t.state == ThreadState::ready) ready |= hostnotify::cores_of(t.affinity, t.pinned_core);
        const auto r = hostnotify::precise_mask(cores, own, pending, host_->worker_cores.data(),
                                                host_->worker_idle.data(), host_thread_count_, ready);
        auto& pc = hostnotify::precise_counters();
        if (r.wake == 0) pc.skip.fetch_add(1, std::memory_order_relaxed);
        if (r.one) pc.one.fetch_add(1, std::memory_order_relaxed);
        for (uint32_t w = 0; w < host_thread_count_; ++w)
            if ((r.wake >> w) & 1u) {
                schedphase::count(schedphase::kNotifyOne);
                wake_idle(w, false);
            }
        return;
    }
    if (host_->notify_all_word || cores == hostnotify::kAll) {
        schedphase::count(schedphase::kWakeAll);
        if (idlespin::wake_lean() || precise != 0) {  // nxwakeprecise: sched_cv has no waiter
            // NWIIU_NX_WAKE_LEAN: only idle workers wait on their cv; sched_cv has no waiter.
            for (uint32_t w = 0; w < host_thread_count_ && w < host_->worker_cv.size(); ++w) {
                if (host_->worker_idle[w]) wake_idle(w, true);
                else if (census) idlespin::counters().skip.fetch_add(1, std::memory_order_relaxed);
            }
            if (census) idlespin::counters().skip.fetch_add(1 + host_->worker_cv.size() - host_thread_count_,
                                                           std::memory_order_relaxed);
            return;
        }
        if (idlespin::spin_us() == 0) {
            host_->wake_all();  // today's four signals
            if (census) sig.fetch_add(1 + host_->worker_cv.size(), std::memory_order_relaxed);
            return;
        }
        host_->sched_cv.notify_all();
        if (census) sig.fetch_add(1, std::memory_order_relaxed);
        for (uint32_t w = 0; w < host_->worker_cv.size(); ++w) {
            if (w < host_thread_count_ && host_->worker_idle[w]) {
                wake_idle(w, true);
            } else {
                host_->signal_worker(w, true);
                if (census) sig.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return;
    }
    // multicore2: only the idle workers that serve one of the thread's cores.
    const uint32_t wake = hostnotify::workers_to_wake(host_->worker_cores.data(), host_->worker_idle.data(),
                                                      host_thread_count_, cores);
    for (uint32_t w = 0; w < host_thread_count_; ++w)
        if ((wake >> w) & 1u) {
            schedphase::count(schedphase::kNotifyOne);
            wake_idle(w, false);
        }
}

bool Machine::yield_would_switch() const {
    if (current_ == nullptr) {
        return true;
    }
    const uint32_t core = current_core_;
    return std::any_of(threads_.begin(), threads_.end(),
                       [&](const Thread& candidate) {
                           return candidate.state == ThreadState::ready &&
                                  (candidate.affinity & (1u << core)) != 0 &&
                                  candidate.priority <= current_->priority;
                       }) ||
           !pending_callbacks_.empty();
}

// ---- nxslice (runtime/slice_inline.h) ----------------------------------------------------------------------------
// The scheduler round of host_worker, in place, for the current thread that a handler just made ready again. Same
// steps in the same order as the round after a reschedule: book the slice (guest clock, run budget), stop for
// pause / budget / terminal, service a thread-dump request, wake sleepers, fire alarms, pick in this worker's core
// rotation. The thread goes on only when that pick is itself, on this core, with no callback begun.
bool Machine::round_prelude() {
    Thread& self = *current_;
    auto& host = *host_;
    const uint64_t now_count = self.cpu.instruction_count;
    const uint64_t delta = now_count - slice_start_instruction_count_;
    coreinit_.advance_ticks(delta);
    slice_start_instruction_count_ = now_count;
    const uint64_t total = host.executed.fetch_add(delta) + delta;
    if (schedshape::on() && host.gate.within(total) && host.gate.running()) {
        schedshape::bump(schedshape::counters().inline_fast);  // nxsched: nothing to set, nothing stops the run
    } else {
        if (schedshape::on()) schedshape::bump(schedshape::counters().inline_lock);
        std::lock_guard control(host.ctl);  // lock order gate -> ctl, as in host_worker
        if (!host.budget_reached && total - host.run_start >= host.budget) {
            host.budget_reached = true;
            host.publish_gate();
            host.notify_main();
        }
        if (host.shutdown || host.paused || host.budget_reached || host.terminal.has_value()) return false;
    }
    service_thread_dump_request(*this);
    wake_elapsed_sleepers();
    fire_due_alarms();
    return true;
}

bool Machine::continue_inline(uint32_t kind) {
    if (host_ == nullptr || current_ == nullptr || t_worker_cores_ == nullptr || t_worker_next_core_ == nullptr)
        return false;
    Thread& self = *current_;
    auto& counters = sliceinline::counters();
    if (self.state != ThreadState::ready) return false;
    if (!round_prelude()) {
        counters.refused.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    const auto& cores = *t_worker_cores_;
    size_t& next_core = *t_worker_next_core_;
    Thread* picked = nullptr;
    uint32_t picked_core = 0;
    bool borrow = false, starved = false;
    for (size_t tried = 0; tried < cores.size() && picked == nullptr; ++tried) {
        const uint32_t core = cores[(next_core + tried) % cores.size()];
        picked = pick_for_core(core, &self, true, &borrow, &starved);
        if (picked != nullptr) picked_core = core;
    }
    const bool go = sliceinline::ignore_pick_for_test().load(std::memory_order_relaxed) ||
                    (picked == &self && picked_core == current_core_ && !borrow);
    if (!go) {
        counters.refused.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // Commit what the round's pick + dispatch would have done.
    if (starved) ++starve_guard_grants_;
    next_core = (next_core + 1) % cores.size();
    self.state = ThreadState::running;
    coreinit_.set_thread_state(self.address, abi::kThreadRunning);
    timeline::dispatched(this, self.address);
    last_active_thread_ = self.address;
    counters.inlined[kind].fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool Machine::inline_after_return() {
    const int level = sliceinline::level();
    if (level == 0 || host_ == nullptr) return false;
    if (!t_last_return_sync_ && level < 2) return false;
    return continue_inline(t_last_return_sync_ ? sliceinline::kSync : sliceinline::kCallback);
}

// nxsyncdirect (slice_inline.h): a sync step is a call inside the thread's own code on the console. Go on unless a
// queued callback waits for a context or a ready thread of higher priority may take this Cafe core (pick_for_core's
// eligibility rules). Under the gate, current thread running.
bool Machine::sync_direct_ok() {
    auto& counters = sliceinline::counters();
    if (host_ == nullptr || current_ == nullptr || t_worker_cores_ == nullptr ||
        current_->state != ThreadState::running)
        return false;
    bool ok = pending_callbacks_.empty();
    if (ok && !sliceinline::direct_ignore_priority_for_test().load(std::memory_order_relaxed)) {
        const int rf = roundfast::word();
        const uint32_t core = current_core_;
        const int32_t priority = current_->priority;
        ok = !higher_ready_may_take(core, priority, rf == 1);
        if (rf == 2 && higher_ready_may_take(core, priority, true) == ok)
            roundfast::note_mismatch("sync_direct", core, ok ? 0 : 1, ok ? 1 : 0);
    }
    if (!ok) {
        counters.direct_fallback.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    counters.direct.fetch_add(1, std::memory_order_relaxed);
    sliceprobe::t_exit_noted = false;  // the slice does not end here: no stale OSExitThread cause for a later end
    if (exitfast::on()) note_direct_verdict();  // nxmpexit: cache (core gen, core) for the ungated MP task end
    return true;
}

// sync_direct_ok's test: a ready thread of strictly higher priority (lower number) may take this Cafe core (pick_for_core's
// eligibility rules). fast = over the ready hint (nxround), else over threads_.
bool Machine::higher_ready_may_take(uint32_t core, int32_t priority, bool fast) {
    const auto may = [&](const Thread& candidate) {
        if (candidate.state != ThreadState::ready || candidate.priority >= priority ||
            (candidate.affinity & (1u << core)) == 0 ||
            (candidate.pinned_core < 3 && candidate.pinned_core != core))
            return false;
        if (host_ != nullptr) {  // round_fast_test calls this without host workers
            const auto& owners = host_->active;
            if (std::find(owners.begin(), owners.end(), &candidate) != owners.end()) return false;
        }
        const uint32_t pinned_address = pinned_threads_[core];
        if (pinned_address != 0 && pinned_address != candidate.address) {
            const auto& pinned = thread(pinned_address);
            if (pinned.state != ThreadState::waiting && pinned.state != ThreadState::suspended &&
                pinned.state != ThreadState::moribund)
                return false;
        }
        return true;
    };
    if (fast) {
        compact_ready_hint();
        for (const Thread* t : ready_hint_)
            if (may(*t)) return true;
        return false;
    }
    for (const auto& candidate : threads_)
        if (may(candidate)) return true;
    return false;
}

bool Machine::take_sync_direct() {
    const bool v = t_sync_direct_;
    t_sync_direct_ = false;
    return v;
}

HleAction Machine::resume_or_reschedule() {
    if (sliceinline::direct() != 0 && sync_direct_ok()) return HleAction::resume;  // nxsyncdirect
    if (sliceinline::level() == 0 || host_ == nullptr || current_ == nullptr ||
        current_->state != ThreadState::running)
        return HleAction::reschedule;
    // The worker would requeue the running thread at the slice end (no wake-up for its own requeue).
    requeue_self_ = true;
    enqueue(*current_);
    requeue_self_ = false;
    if (continue_inline(sliceinline::kSync)) return HleAction::resume;
    // Refused: back to running, the worker requeues it at the slice end exactly as without the word.
    current_->state = ThreadState::running;
    coreinit_.set_thread_state(current_->address, abi::kThreadRunning);
    return HleAction::reschedule;
}

bool Machine::inline_after_rendezvous_release() {
    if (sliceinline::level() < 2 || host_ == nullptr || current_ == nullptr ||
        current_->state != ThreadState::running)
        return false;
    requeue_self_ = true;
    enqueue(*current_);
    requeue_self_ = false;
    if (continue_inline(sliceinline::kRendezvous)) return true;
    current_->state = ThreadState::running;
    coreinit_.set_thread_state(current_->address, abi::kThreadRunning);
    return false;
}

bool Machine::rendezvous_spin(uint32_t missing_cores) {
    const uint32_t spin_us = sliceinline::spin_us();
    if (spin_us == 0 || host_ == nullptr || current_ == nullptr) return false;
    auto& host = *host_;
    auto& counters = sliceinline::counters();
    // Holding only the big gate, once (no GX2 lock, no nesting): releasing it here is what sleep_host_until does.
    if (t_gx2_depth != 0 || HostThreads::t_depth != 1 || HostThreads::t_took[0] != 1) {
        counters.spin_skip.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // Spin only while every missing core is served by another worker that is inside a slice: otherwise the
    // arrival needs this worker (or an idle one that must first be woken) and spinning only delays it.
    for (uint32_t core = 0; core < 3; ++core) {
        if ((missing_cores & (1u << core)) == 0) continue;
        bool busy = false;
        for (uint32_t w = 0; w < host_thread_count_ && w < host.worker_cores.size(); ++w)
            if (w != t_worker_index_ && (host.worker_cores[w] & (1u << core)) != 0 && host.active[w] != nullptr)
                busy = true;
        if (!busy) {
            counters.spin_skip.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }
    Thread& self = *current_;
    const uint64_t seq = sliceinline::release_seq().load(std::memory_order_acquire);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(spin_us);
    host.big.unlock();
    bool moved = false;
    const bool racy = sliceinline::spin_state_unlocked_for_test().load(std::memory_order_relaxed);
    uint32_t i = 0;
    for (;; ++i) {
        if (racy && self.state == ThreadState::ready) {  // negative control only: unsynchronised read
            moved = true;
            break;
        }
        if (sliceinline::release_seq().load(std::memory_order_acquire) != seq) {
            moved = true;
            break;
        }
        if ((i & 31u) == 31u && std::chrono::steady_clock::now() >= deadline) break;
#if defined(__aarch64__)
        asm volatile("yield");
#elif defined(__x86_64__)
        __builtin_ia32_pause();
#endif
    }
    cnt::add(cnt::k_spin_rdv, i);  // nxcnt
    host.big.lock();
    // Another waiter's release may have moved the sequence: only our own state counts (read under the gate).
    if (!moved || self.state != ThreadState::ready) {
        // Not released yet (or released after the last poll and now ready): today's path, the round decides.
        counters.spin_timeout.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    counters.spin_ok.fetch_add(1, std::memory_order_relaxed);
    return continue_inline(sliceinline::kRendezvous);
}

// nxrdvdirect (slice_inline.h): the round that would follow this OSWaitRendezvous slice end, done here under the
// gate, and the worker handed straight to its pick. The current thread is waiting (incomplete rendezvous) or
// running with pc = lr (it released the rendezvous); it may also be ready already if a spin let the gate go and the
// release came meanwhile.
HleAction Machine::rendezvous_direct(HleAction fallback) {
    if (rdvring::on() && current_ != nullptr)
        rdvring::note(rdvring::tag("RDIN"), current_->address, current_core_, static_cast<uint32_t>(current_->state),
                      current_->cpu.pc, HostThreads::t_depth, t_gx2_depth);
    const HleAction a = rendezvous_direct_impl(fallback);
    if (rdvring::on() && current_ != nullptr)  // yoshirdv diag: the outcome (current_ = the picked thread on a hand-off)
        rdvring::note(rdvring::tag("RDEC"), current_->address, current_core_, static_cast<uint32_t>(a),
                      static_cast<uint32_t>(current_->state), current_->cpu.pc, current_->cpu.gpr[3]);
    return a;
}

HleAction Machine::rendezvous_direct_impl(HleAction fallback) {
    auto& counters = sliceinline::counters();
    if (host_ == nullptr || current_ == nullptr || t_worker_cores_ == nullptr || t_worker_next_core_ == nullptr ||
        t_worker_index_ >= host_->active.size() || host_->active[t_worker_index_] != current_)
        return fallback;
    Thread& self = *current_;
    if (!t_handoff_ok_) {
        counters.rdv_refused.fetch_add(1, std::memory_order_relaxed);
        return fallback;
    }
    // yoshirdv: no other worker may serve a core this thread can run on. After a hand-off it is no longer in
    // active[worker] while this worker still unwinds its import (writes to its context off the gate); another worker
    // could pick it meanwhile (released by a peer / requeued below). Word off, active[worker] keeps it.
    if (sliceinline::handoff_shared(hostnotify::cores_of(self.affinity, self.pinned_core), host_->worker_cores,
                                    host_thread_count_, t_worker_index_)) {
        counters.rdv_shared.fetch_add(1, std::memory_order_relaxed);
        counters.rdv_refused.fetch_add(1, std::memory_order_relaxed);
        return fallback;
    }
    // The releaser: requeued as the worker would requeue it at the slice end (no wake-up for its own requeue).
    const bool requeued = self.state == ThreadState::running;
    if (requeued) {
        requeue_self_ = true;
        enqueue(self);
        requeue_self_ = false;
    }
    const auto refuse = [&] {
        if (requeued) {  // back to running: the worker requeues it at the slice end exactly as without the word
            self.state = ThreadState::running;
            coreinit_.set_thread_state(self.address, abi::kThreadRunning);
        }
        counters.rdv_refused.fetch_add(1, std::memory_order_relaxed);
        return fallback;
    };
    if (!round_prelude()) return refuse();
    // The round's pick (dry: begins no callback, counts no grant) with the round's inputs: this worker's rotation,
    // and `self` available (the round clears active[worker] before it picks).
    const auto& cores = *t_worker_cores_;
    size_t& next_core = *t_worker_next_core_;
    const size_t start = sliceinline::rdv_ignore_rotation_for_test().load(std::memory_order_relaxed) ? 0 : next_core;
    Thread* picked = nullptr;
    uint32_t picked_core = 0;
    bool borrow = false, starved = false;
    for (size_t tried = 0; tried < cores.size() && picked == nullptr; ++tried) {
        const uint32_t core = cores[(start + tried) % cores.size()];
        picked = pick_for_core(core, &self, true, &borrow, &starved);
        if (picked != nullptr) picked_core = core;
    }
    // Nothing ready (the round idles / sleeps / reports a deadlock) or a callback would begin (begin_callback and its
    // NWIIU_CB_UNGATED job stay with the round): today's path.
    if (picked == nullptr || borrow) return refuse();
    // Commit what the round's pick + dispatch would have done.
    if (starved) ++starve_guard_grants_;
    next_core = (next_core + 1) % cores.size();
    if (picked == &self && picked_core == current_core_) {
        // The releaser itself, on its core: it goes on in this slice (as SYNC_CB_INLINE=2's continue_inline).
        self.state = ThreadState::running;
        coreinit_.set_thread_state(self.address, abi::kThreadRunning);
        timeline::dispatched(this, self.address);
        last_active_thread_ = self.address;
        counters.rdv_resume.fetch_add(1, std::memory_order_relaxed);
        return HleAction::resume;
    }
    // Already ready (a spin let the gate go and the release came meanwhile): the worker would wake idle workers for
    // it after the slice, as for any thread left ready.
    if (!requeued && self.state == ThreadState::ready) {
        if (hostnotify::precise() != 0) {  // nxwakeprecise
            hostnotify::t_cores = hostnotify::cores_of(self.affinity, self.pinned_core);
            hostnotify::t_own_cores = host_->worker_cores[t_worker_index_];
        }
        notify_host_threads();
    }
    // Hand-off: the picked thread becomes this worker's current thread now; the worker runs its slice when this
    // one unwinds, without the gate and without a round (host_worker). host.busy is unchanged (one thread per
    // worker before and after).
    publish_os_context(self);  // asa-gcctx: self stops at its import here (its return values follow off the gate)
    current_ = picked;
    current_core_ = picked_core;
    picked->state = ThreadState::running;
    coreinit_.set_thread_state(picked->address, abi::kThreadRunning);
    timeline::dispatched(this, picked->address);
    last_active_thread_ = picked->address;
    slice_start_instruction_count_ = picked->cpu.instruction_count;
    host_->active[t_worker_index_] = picked;
    host_->running_core[t_worker_index_] = picked_core;
    host_->steal_update();  // nxb3probe
    t_handoff_ = picked;
    t_handoff_from_ = &self;  // yoshirdv late check: self must not run on once the handler returns
    t_handoff_count_ = self.cpu.instruction_count;
    counters.rdv_handoff.fetch_add(1, std::memory_order_relaxed);
    return HleAction::reschedule;
}

Machine::Thread* Machine::select_for_core(uint32_t core) {
    return pick_for_core(core, nullptr, false, nullptr, nullptr);
}

Machine::Thread* Machine::pick_for_core(uint32_t core, const Thread* self, bool dry, bool* borrow,
                                        bool* starved_out) {
    // nxround NWIIU_NX_ROUND_FAST (round_fast.h): 0 = the scan over threads_, 1 = over the ready hint, verify = both
    // (the hint pick dry first, then today's pick with its side effects; today's result is used).
    // Schedule an AX callback once, outside the dry verification pass. A
    // returning callback may still own its context until run_slice unwinds.
    if (!dry && ax_worker_ && !pending_callbacks_.empty() && !callback_saved_context_ &&
        pending_callbacks_.front().ax_frame_core < 3) {
        auto& worker = thread(abi::kAxFrameThread);
        if (worker.state == ThreadState::suspended &&
            (!host_ || std::find(host_->active.begin(), host_->active.end(), &worker) == host_->active.end())) {
            worker.affinity = static_cast<uint8_t>(1u << pending_callbacks_.front().ax_frame_core);
            abi::write_u8(image_.memory, worker.address, abi::kOsThreadAttrOffset, worker.affinity, 0);
            begin_callback(worker);
            enqueue(worker);
        }
    }
    const int rf = roundfast::word();
    bool borrowed = false, starved = false;
    Thread* picked = nullptr;
    if (rf == 0) {
        picked = pick_impl<false>(core, self, dry, borrowed, starved);
    } else if (rf == 1) {
        roundfast::counters().picks.fetch_add(1, std::memory_order_relaxed);
        picked = pick_impl<true>(core, self, dry, borrowed, starved);
    } else {
        roundfast::counters().picks.fetch_add(1, std::memory_order_relaxed);
        bool fast_borrowed = false, fast_starved = false;
        Thread* const fast = pick_impl<true>(core, self, true, fast_borrowed, fast_starved);
        picked = pick_impl<false>(core, self, dry, borrowed, starved);
        if (fast != picked || fast_borrowed != borrowed || fast_starved != starved)
            roundfast::note_mismatch(fast_borrowed != borrowed ? "borrow" : fast_starved != starved ? "starve" : "pick",
                                     core, picked != nullptr ? picked->address : 0,
                                     fast != nullptr ? fast->address : 0);
    }
    if (borrowed && dry && borrow != nullptr) *borrow = true;
    if (starved && starved_out != nullptr) *starved_out = true;
    return picked;
}

template <bool kFast>
Machine::Thread* Machine::pick_impl(uint32_t core, const Thread* self, bool dry, bool& borrowed, bool& starved_flag) {
    const auto core_available = [this](const Thread& candidate,
                                       uint32_t slot) {
        const uint32_t pinned_address = pinned_threads_[slot];
        if (pinned_address == 0 || pinned_address == candidate.address) {
            return true;
        }
        const auto& pinned = thread(pinned_address);
        return pinned.state == ThreadState::waiting ||
               pinned.state == ThreadState::suspended ||
               pinned.state == ThreadState::moribund;
    };
    const auto available = [this, self](const Thread& candidate) {
        if (&candidate == self) return true;  // nxslice dry pick: the round would have cleared active[worker]
        if (host_ == nullptr) return true;    // round_fast_test drives the pick without host workers
        const auto& owners = host_->active;
        return std::find(owners.begin(), owners.end(), &candidate) == owners.end();
    };
    // nxround: the pinned-core verdict does not depend on the candidate except for the pinned thread itself.
    // Evaluated on first use, as the old per-candidate test would have been (thread() of the pinned address).
    const uint32_t pinned_here = pinned_threads_[core];
    int core_free = pinned_here == 0 ? 1 : -1;
    const auto core_ok = [&](const Thread& candidate) {
        if constexpr (kFast) {
            if (candidate.address == pinned_here) return true;
            if (core_free < 0) {
                const auto& pinned = thread(pinned_here);
                core_free = pinned.state == ThreadState::waiting || pinned.state == ThreadState::suspended ||
                            pinned.state == ThreadState::moribund;
            }
            return core_free == 1;
        } else {
            return core_available(candidate, core);
        }
    };
    const int fault = kFast ? roundfast::fault_for_test().load(std::memory_order_relaxed) : 0;
    // (key, order): the old scan kept the first deque entry among equal keys.
    const auto before = [fault](uint32_t a_order, uint32_t b_order) {
        return fault == 1 ? a_order > b_order : a_order < b_order;
    };
    if constexpr (kFast) compact_ready_hint();
    const auto for_each_candidate = [this](auto&& f) {
        if constexpr (kFast) {
            for (Thread* t : ready_hint_) f(*t);
        } else {
            for (auto& t : threads_) f(t);
        }
    };
    const auto best = [&](uint32_t excluded) {
        Thread* selected = nullptr;
        for_each_candidate([&](Thread& candidate) {
            if (candidate.state != ThreadState::ready ||
                (candidate.affinity & (1u << core)) == 0 ||
                (candidate.pinned_core < 3 && candidate.pinned_core != core) ||
                candidate.address == excluded || !available(candidate) ||
                !core_ok(candidate)) {
                return;
            }
            if (selected == nullptr ||
                candidate.priority < selected->priority ||
                (candidate.priority == selected->priority &&
                 (candidate.enqueue_sequence < selected->enqueue_sequence ||
                  (kFast && candidate.enqueue_sequence == selected->enqueue_sequence &&
                   before(candidate.order, selected->order))))) {
                selected = &candidate;
            }
        });
        return selected;
    };
    // Diagnostic control: a borrowed audio/decoder callback otherwise inherits
    // an arbitrary app thread's priority. Test callback starvation without
    // changing the priorities or fairness of ordinary guest threads.
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_RUN_TO_RETURN") != nullptr &&
        callback_saved_context_) {
        auto& callback_thread = thread(callback_thread_address_);
        if (callback_thread.state == ThreadState::ready && available(callback_thread) &&
            (callback_thread.affinity & (1u << core)) != 0 &&
            (callback_thread.pinned_core >= 3 ||
             callback_thread.pinned_core == core) &&
            core_available(callback_thread, core)) {
            return &callback_thread;
        }
    }
    // Same callback rule as the cooperative loop: a queued guest callback
    // borrows a ready thread once its owner cannot run.
    if (!pending_callbacks_.empty() && !callback_saved_context_) {
        const uint32_t owner = pending_callbacks_.front().owner_thread;
        const bool owner_blocked =
            owner == 0 || !has_thread(owner) ||
            (thread(owner).state != ThreadState::ready &&
             thread(owner).state != ThreadState::running);
        if (owner_blocked && pending_callbacks_.front().ax_frame_core >= 3) {
            if (Thread* borrowed_thread = best(owner)) {
                borrowed = true;
                if (dry) return borrowed_thread;
                begin_callback(*borrowed_thread);
                return borrowed_thread;
            }
        }
    }
    Thread* selected = best(0);
    // nxbootmc: NWIIU_STARVE_GUARD_MS also with parallel cores (same rule as the cooperative select_ready): a
    // lower-priority thread ready on this core for <ms> of guest time while higher-priority work kept the core gets
    // one quantum, oldest first. Without it a priority-15 yield loop on Cafe core 1 starved the priority-16 main
    // thread for good (Switch boot, Ryujinx HW-speed rig: no present after swap 54).
    if (selected != nullptr && starve_guard_ticks_ != 0) {
        const uint64_t now = current_time_ticks();
        Thread* starved = nullptr;
        for_each_candidate([&](Thread& candidate) {
            if (candidate.state != ThreadState::ready || (candidate.affinity & (1u << core)) == 0 ||
                (candidate.pinned_core < 3 && candidate.pinned_core != core) || !available(candidate) ||
                !core_ok(candidate) || candidate.priority <= selected->priority ||
                now < candidate.ready_tick || now - candidate.ready_tick < starve_guard_ticks_) {
                return;
            }
            if (starved == nullptr || candidate.ready_tick < starved->ready_tick ||
                (kFast && candidate.ready_tick == starved->ready_tick && before(candidate.order, starved->order)))
                starved = &candidate;
        });
        if (starved != nullptr) {
            if (!dry) ++starve_guard_grants_;
            starved_flag = true;
            selected = starved;
        }
    }
    return selected;
}

// ---- yoshirounds NWIIU_NX_ROUND_SKIP (runtime/round_skip.h) ------------------------------------------------------
Machine::SkipSnap Machine::skip_snapshot(const Thread& t, uint32_t core) {
    SkipSnap snap;
    snap.core = core;
    if (core >= 3 || !pending_callbacks_.empty() || callback_saved_context_) return snap;
    if (pinned_threads_[core] != 0 && pinned_threads_[core] != t.address) return snap;
    for (const auto& c : threads_) {
        // pick_for_core's eligibility (affinity bit, pinned core); any such ready thread may win after the requeue
        // (priority, FIFO among equals, the starve guard), so the round must run.
        if (&c == &t || c.state != ThreadState::ready || (c.affinity & (1u << core)) == 0 ||
            (c.pinned_core < 3 && c.pinned_core != core))
            continue;
        return snap;
    }
    snap.gen = skip_gen_[core].load(std::memory_order_acquire);
    snap.alarm_gen = coreinit_.alarm_gen();
    snap.tied = clock_tie_ != nullptr && clock_tie_->started();
    uint64_t deadline = sleep_floor_;
    if (CafeCoreinit::alarm_fire_enabled() && coreinit_.armed_alarm_count() != 0)
        deadline = std::min(deadline, coreinit_.alarm_check_tick());
    snap.deadline = deadline;
    snap.valid = true;
    return snap;
}

bool Machine::skip_round(const SkipSnap& snap, uint64_t delta) {
    auto& host = *host_;
    if (thread_dump_mailbox().pending() || timedpark::drain_pending().load(std::memory_order_acquire)) {
        roundskip::count(roundskip::kRefMail);
        return false;
    }
    if (skip_gen_[snap.core].load(std::memory_order_acquire) != snap.gen) {
        roundskip::count(roundskip::kRefGen);
        return false;
    }
    if (coreinit_.alarm_gen() != snap.alarm_gen) {
        roundskip::count(roundskip::kRefAlarm);
        return false;
    }
    // The round's clock after this slice (the round books the slice before wake_elapsed_sleepers / fire_due_alarms).
    const uint64_t now = snap.tied ? clock_tie_->target_ticks() : coreinit_.ticks() + delta;
    if (now >= snap.deadline && roundskip::fault_for_test().load(std::memory_order_relaxed) != 2) {
        roundskip::count(roundskip::kRefDue);
        return false;
    }
    {
        std::lock_guard control(host.ctl);  // the round's own run-control checks (ctl_bot, ctl_top)
        if (host.shutdown || host.paused || host.budget_reached || host.terminal.has_value() ||
            host.executed.load() + delta - host.run_start >= host.budget) {
            roundskip::count(roundskip::kRefCtl);
            return false;
        }
        host.executed.fetch_add(delta);
    }
    coreinit_.advance_ticks(delta);  // atomic add while the word is on (cafe_coreinit.h)
    roundskip::count(roundskip::kSkip);
    feat::use(feat::round_skips);  // featlog evidence
    return true;
}

bool Machine::skip_verdict_gated(const SkipSnap& snap, uint64_t delta) {
    auto& host = *host_;
    if (thread_dump_mailbox().pending() || timedpark::drain_pending().load(std::memory_order_acquire)) return false;
    if (skip_gen_[snap.core].load(std::memory_order_acquire) != snap.gen || coreinit_.alarm_gen() != snap.alarm_gen)
        return false;
    const uint64_t now = snap.tied ? clock_tie_->target_ticks() : coreinit_.ticks() + delta;
    t_skip_now_ = now;  // the checked round's sleepers / alarms use this instant (machine.h)
    if (now >= snap.deadline && roundskip::fault_for_test().load(std::memory_order_relaxed) != 2) return false;
    std::lock_guard control(host.ctl);
    return !(host.shutdown || host.paused || host.budget_reached || host.terminal.has_value() ||
             host.executed.load() + delta - host.run_start >= host.budget);
}

void Machine::host_worker(uint32_t worker) {
    auto& host = *host_;
    const uint32_t workers = host_thread_count_;
    std::vector<uint32_t> cores;
    // Core 1 first: it hosts the main thread and is the one most often busy.
    for (const uint32_t core : {1u, 0u, 2u}) {
        if (core % workers == worker % workers) {
            cores.push_back(core);
        }
    }
    size_t next_core = 0;
    // nxslice: continue_inline mirrors this worker's round (core list + rotation) from inside a handler.
    t_worker_cores_ = &cores;
    t_worker_next_core_ = &next_core;
    t_worker_index_ = worker;
    rdvring::t_worker = worker;  // yoshirdv diag
    {
        uint8_t mask = 0;
        for (const uint32_t core : cores) mask |= static_cast<uint8_t>(1u << core);
        std::lock_guard<SpinThenBlockMutex> init(host.big);
        host.worker_cores[worker] = mask;
    }
    const bool audio_point_worker = audiopace::point_worker(host.worker_cores[worker]);  // nxaudiodirect
    // multicore: host placement. Switch: the guest-core hook pins this worker to application core n (Cafe core n
    // -> host core n, the MK8D layout). Mac/other: no pinning, QoS user-interactive (the P cores, like the coop
    // guest thread with the live render thread).
    guestcores::apply_core(cores.front());
    {   // nxsync28: census role of this worker; the gate spin word applies to the Cafe core 1 worker only
        bool serves_main = false;
        for (const uint32_t core : cores) serves_main |= core == 1;
        thrcensus::set_role(serves_main ? thrcensus::kMain : thrcensus::kCafe0);
        gatehandoff::t_gate_spin_ns = serves_main ? gatehandoff::gate_spin_main_us() * 1000u : 0;
        framephases::t_main_worker() = serves_main;  // nxcore2free NWIIU_NX_FRAME_PHASES
        if (serves_main && framephases::on()) framephases::tracker().reset(framephases::now_ns());
    }
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    {   // maccores: NWIIU_MAC_THREAD_RT also reaches the Cafe core 1 worker (the coop guest thread's job here)
        bool serves_main = false;
        for (const uint32_t core : cores) serves_main |= core == 1;
        if (macrt::worker_gets_guest_policy(macrt::install_from_env(), serves_main))
            macrt::apply_self(macrt::config(), threadrole::Role::guest);
    }
#endif
    const bool frame_cost = framecost::on();
    const bool trace = NWII_CACHED_GETENV("NWIIU_HOST_THREADS_TRACE") != nullptr;
    const bool profile = NWII_CACHED_GETENV("NWIIU_THREAD_SLICE_PROFILE") != nullptr;
    // nxrdvdirect: a hand-off skips the round's per-slice timers / traces, so they refuse it.
    t_handoff_ok_ = !frame_cost && !trace && !profile;
    t_handoff_ = nullptr;
    // yoshirounds NWIIU_NX_ROUND_SKIP: single-core workers that are not the audio-point worker, no slice timers /
    // census that books per slice, no run-to-return callback control. NWIIU_THREAD_CORE: enqueue re-applies a rule
    // to the requeued thread, so only address rules are allowed and a thread one of them names is never skipped.
    const int skip_mode = roundskip::word();
    const auto skip_rules = guestcores::parse_thread_core_rules(std::getenv("NWIIU_THREAD_CORE"));
    const bool skip_rules_addr = std::all_of(skip_rules.begin(), skip_rules.end(), [](const auto& r) {
        return r.kind == guestcores::ThreadCoreRule::address;
    });
    const bool skip_worker = skip_mode != 0 && cores.size() == 1 && !audio_point_worker && t_handoff_ok_ &&
                             !mpcensus::on() && skip_rules_addr &&
                             NWII_CACHED_GETENV("NWIIU_CALLBACK_RUN_TO_RETURN") == nullptr;
    SkipSnap skip_snap;
    bool skip_check = false;  // verify: a quantum end to check under the gate
    uint64_t skip_delta = 0;
    bool skip_expect = false;  // verify: this round should re-pick the same thread on the same core, nothing else
    const Thread* skip_thread = nullptr;
    uint32_t skip_core = 0;
    uint64_t skip_seq = 0, skip_grants = 0;
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> slice_profile;
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> slice_elapsed;
    auto profile_time = std::chrono::steady_clock::now();

    gatecost::t_slot = cores.front();
    const bool gate_cost = gatecost::on();
    const bool shape = schedshape::on();  // nxsched NWIIU_NX_SCHED=hostthreads (sched_shape.h)
    // fableF1 NWIIU_SCHED_PHASE: round-phase timer (sched_phase.h). Every gate acquisition below is followed by
    // begin(); the marks then split the hold.
    schedphase::arm(cores.front());
    cbungated::t_worker = true;  // nxcbgate: begin_callback may leave AX stage work for this worker
    const auto lock_ctl = [&host](std::unique_lock<std::mutex>& control) {
        if (schedphase::t_armed) {
            if (control.try_lock()) return;
            schedphase::count(schedphase::kCtlMiss);
        }
        control.lock();
    };
    const Thread* requeued = nullptr;  // fableF1 repick: this worker's last requeue
    // nxtimedpark NWIIU_NX_TIMED_PARK=deadline|sleep (timed_park.h): wall ns from now to the earliest thing due on
    // `cores` (sleepers), plus the next guest alarm and, on the audio worker, the next DIRECT audio point. kNone = none
    // or the clock is not tied to wall time. Under the gate.
    // `sleeper_ns` (optional) gets the sleepers' part alone (kNone = no sleeper on `cores`).
    const auto tp_due_ns = [this, audio_point_worker](uint8_t cores, uint64_t cap_ns,
                                                      uint64_t* sleeper_ns = nullptr) -> uint64_t {
        if (sleeper_ns != nullptr) *sleeper_ns = timedpark::kNone;
        if (clock_tie_ == nullptr || !clock_tie_->started()) return timedpark::kNone;
        const uint64_t now_tick = clock_tie_->target_ticks();
        const double tpn = clock_tie_->ticks_per_ns();
        const uint64_t due = timedpark::next_due(
            [this](auto&& fn) {
                for (const auto& t : threads_)
                    fn(t.state == ThreadState::waiting && t.sleeping, t.wake_tick,
                       hostnotify::cores_of(t.affinity, t.pinned_core));
            },
            cores);
        uint64_t alarm = timedpark::kNone;
        if (CafeCoreinit::alarm_fire_enabled() && coreinit_.armed_alarm_count() != 0)
            if (const auto a = coreinit_.next_alarm_tick()) alarm = *a;
        const uint64_t sleeper = timedpark::ns_until(now_tick, due, tpn, cap_ns);
        if (sleeper_ns != nullptr && due != timedpark::kNone) *sleeper_ns = sleeper;
        uint64_t ns = timedpark::min3(sleeper, timedpark::ns_until(now_tick, alarm, tpn, cap_ns), cap_ns);
        if (audio_point_worker) {
            if (const uint64_t a = cafe_runtime_.audio_point_due_ns(); a != 0) {
                const uint64_t now = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
                ns = std::min(ns, a > now ? a - now : 0);
            }
        }
        return ns;
    };
    // Shortest deadline park: a point already due that the round did not take (audio point skipped while a
    // callback's context is saved) must not turn the park into a spin.
    constexpr uint64_t kTpMinParkNs = 20'000;
    std::unique_lock lock(host.big);
    schedphase::begin();
    while (true) {
        thrcensus::beat();  // nxsync28
        if (timedpark::take_drain()) {
            coreinit_.mpq_drain();  // nxtimedpark mpq: wakes an ungated completion handed over
            skip_expect = false;    // yoshirounds verify: an external change between the verdict and this round
            t_skip_now_set_ = false;
        }
        bool pause = false;
        if (shape && host.gate.running()) {
            schedshape::bump(schedshape::counters().top_fast);  // nxsched: run control from the mirror, no ctl mutex
        } else {
            if (shape) schedshape::bump(schedshape::counters().top_lock);
            std::unique_lock control(host.ctl, std::defer_lock);
            lock_ctl(control);
            if (host.shutdown) {
                return;
            }
            // No new slice once the budget is spent or the run has stopped:
            // run() is about to pause, and cooperative mode stops exactly here.
            pause = host.paused || host.budget_reached ||
                    host.terminal.has_value();
        }
        schedphase::mark(schedphase::kCtlTop);
        if (pause) {
            skip_expect = false;  // yoshirounds verify: a pause raced the verdict (run control, no gate)
            t_skip_now_set_ = false;
            schedphase::count(schedphase::kEndPause);
            lock.unlock();
            {
                std::unique_lock control(host.ctl);
                ++host.parked;
                host.notify_main();
                const thrcensus::Scope census(thrcensus::kIdle);
                host.park_cv.wait(control, [&] {
                    return (!host.paused && !host.budget_reached &&
                            !host.terminal.has_value()) ||
                           host.shutdown;
                });
                --host.parked;
            }
            lock.lock();
            schedphase::begin();
            continue;
        }

        service_thread_dump_request(*this);  // nxreview: under the HLE gate (runtime/thread_dump_request.h)
        wake_elapsed_sleepers();
        schedphase::mark(schedphase::kSleepers);
        // Same interrupt boundary as the cooperative loop. The HLE gate
        // serialises taking alarms and pushing the associated callbacks.
        fire_due_alarms();
        schedphase::mark(schedphase::kAlarms);
        // nxaudio4 NWIIU_AUDIO_DIRECT: AX service point (interrupt boundary). nxaudiodirect: only on the worker that
        // serves Cafe core 0 (the Cafe 0+2 worker; main's worker blocks in host calls), and never while a callback's
        // saved context is live (the next round takes it; swaps are points too).
        if (audio_point_worker && cafe_runtime_.audio_point_installed()) {
            if (!callback_saved_context_) cafe_runtime_.audio_point();
            else audiopace::adapt_stats().skipped_cb.fetch_add(1, std::memory_order_relaxed);
        }
        Thread* selected = nullptr;
        for (size_t tried = 0; tried < cores.size() && selected == nullptr;
             ++tried) {
            const uint32_t core = cores[(next_core + tried) % cores.size()];
            selected = select_for_core(core);
            if (selected != nullptr) {
                current_core_ = core;
            }
        }
        next_core = (next_core + 1) % cores.size();
        schedphase::mark(schedphase::kPick);
        t_skip_now_set_ = false;
        if (skip_expect) {  // yoshirounds verify: the round a verdict said could be skipped
            skip_expect = false;
            roundskip::count(roundskip::kVerify);
            const uint32_t sa = skip_thread != nullptr ? skip_thread->address : 0;
            const uint32_t pa = selected != nullptr ? selected->address : 0;
            if (selected != skip_thread || current_core_ != skip_core)
                roundskip::note_mismatch("pick", sa, pa, skip_core, current_core_);
            else if (enqueue_sequence_ != skip_seq + 1)
                roundskip::note_mismatch("enqueue", sa, pa, skip_core, current_core_);
            else if (starve_guard_grants_ != skip_grants)
                roundskip::note_mismatch("starve", sa, pa, skip_core, current_core_);
            else if (!pending_callbacks_.empty() || callback_saved_context_)
                roundskip::note_mismatch("callback", sa, pa, skip_core, current_core_);
        }
        if (schedphase::t_armed) {
            if (selected != nullptr) {
                schedphase::count(schedphase::kPicks);
                schedphase::count(schedphase::kReadySum, static_cast<uint64_t>(std::count_if(
                    threads_.begin(), threads_.end(), [](const Thread& t) { return t.state == ThreadState::ready; })));
                schedphase::count(schedphase::kThreadsSum, threads_.size());
                if (selected == requeued) schedphase::count(schedphase::kRepick);
            }
            requeued = nullptr;
        }

        if (selected == nullptr) {
            uint64_t tp_sleep_ns = 0;  // nxtimedpark sleep: park length instead of the gated sleep (0 = old path)
            timedpark::SleeperKind tp_sleeper = timedpark::kSleeperOther;  // nxcore2free: whose deadline that park is
            if (host.busy == 0) {
                const bool any_ready = std::any_of(
                    threads_.begin(), threads_.end(), [](const Thread& t) {
                        return t.state == ThreadState::ready;
                    });
                // A pending callback needs a runnable context to borrow.
                // Keeping a sleeping owner parked here prevented progress.
                // nxtimedpark sleep: park to the deadline with the gate released instead of sleeping under it.
                if (!any_ready && timedpark::sleep()) {
                    const uint64_t cap = uint64_t{1000} * 1'000'000;  // a 1 s guest sleep still parks in steps
                    uint64_t sleeper_ns = timedpark::kNone;
                    const uint64_t ns = tp_due_ns(hostnotify::kAll, cap, &sleeper_ns);
                    // No sleeper (alarms only / nothing): the old path and its deadlock stop decide. A sleeper already
                    // due: the old path enqueues it at once (no sleep). Else park; an alarm / audio point that is due
                    // but was not taken still parks the minimum (no spin).
                    if (sleeper_ns != timedpark::kNone && sleeper_ns != 0) {
                        tp_sleep_ns = std::max(ns, kTpMinParkNs);
                        // nxcore2free: the earliest sleeper of all cores (the one the park waits for) -> vsync / flip /
                        // other split of sleep_off on the tpark: line. Ties: the first thread in the list.
                        const Thread* first = nullptr;
                        for (const auto& t : threads_)
                            if (t.state == ThreadState::waiting && t.sleeping &&
                                (first == nullptr || t.wake_tick < first->wake_tick))
                                first = &t;
                        if (first != nullptr) tp_sleeper = timedpark::classify_sleeper(first->address, first->wake_tick);
                    }
                }
                if (!any_ready && tp_sleep_ns == 0) {
                    const int64_t held0 =
                        timedpark::word() != 0 && clock_tie_ != nullptr ? clock_tie_->idle_sleep_ns() : 0;
                    if (wake_earliest_sleeper()) {
                        if (timedpark::word() != 0 && clock_tie_ != nullptr)
                            timedpark::counters().gate_held_sleep_ns.fetch_add(
                                static_cast<uint64_t>(clock_tie_->idle_sleep_ns() - held0),
                                std::memory_order_relaxed);
                        schedphase::mark(schedphase::kIdleRound);
                        schedphase::count(schedphase::kEndIdle);
                        continue;
                    }
                    auto stop = scheduler_stop(
                        StopCategory::deadlock, "Cafe scheduler deadlock",
                        host.executed.load() - host.run_start);
                    std::lock_guard control(host.ctl);
                    if (!host.terminal) {
                        host.terminal = std::move(stop);
                    }
                    host.paused = true;
                    host.publish_gate();
                    host.notify_main();
                    schedphase::mark(schedphase::kIdleRound);
                    schedphase::count(schedphase::kEndIdle);
                    continue;
                }
            }
            ++host.idle;
            host.worker_idle[worker] = true;
            if (gate_cost) gatecost::totals().idle_rounds.fetch_add(1, std::memory_order_relaxed);
            schedphase::mark(schedphase::kIdleRound);
            schedphase::count(schedphase::kEndIdle);
            {
                // nxround2 (idle_spin.h): NWIIU_NX_IDLE_SPIN spins on the kick counter before the park; the census
                // books parks, kicks, timeouts, the wake-to-gate latency and the idle length.
                auto& sh = host.idle_shared;
                const bool census = gatecost::census_on();
                const bool mp_park = mpcensus::on() && (host.worker_cores[worker] & 2u) != 0;  // nxmpcensus
                const bool fp_park = framephases::on() && framephases::t_main_worker();  // nxcore2free
                if (fp_park) {
                    // What the guest main thread is doing while its worker parks.
                    framephases::Park pk = framephases::Park::ready;
                    const uint32_t main = main_thread_address();
                    for (const auto& t : threads_) {
                        if (t.address != main) continue;
                        if (t.state == ThreadState::waiting) {
                            if (t.sleeping && timedpark::classify_sleeper(t.address, t.wake_tick) ==
                                                  timedpark::kSleeperVsync)
                                pk = framephases::Park::vsync;
                            else if (const auto it = image_.imports.find(t.cpu.pc); it != image_.imports.end())
                                pk = framephases::park_of(it->second.symbol);
                            else
                                pk = framephases::Park::other;
                        }
                        break;
                    }
                    framephases::tracker().park_begin(pk, framephases::now_ns());
                }
                if (mp_park) {
                    const uint32_t main = main_thread_address();
                    const bool waiting = std::any_of(threads_.begin(), threads_.end(), [main](const Thread& t) {
                        return t.address == main && t.state == ThreadState::waiting;
                    });
                    mpcensus::park_begin(worker, main, waiting, mpcensus::now_ns());
                }
                const uint64_t park_t0 = census ? idlespin::now_ns() : 0;
                if (census) idlespin::counters().w[worker].park.fetch_add(1, std::memory_order_relaxed);
                if (census && host.steal_now(worker)) {  // nxb3probe
                    idlespin::counters().w[worker].steal_ok.fetch_add(1, std::memory_order_relaxed);
                    host.steal_since[worker] = park_t0;
                }
                host.signalled[worker] = false;  // nxwakeprecise
                bool kicked = false;
                const uint32_t spin = idlespin::budget_us((host.worker_cores[worker] & 2u) != 0, guestcores::t_host_core());
                if (spin != 0) {
                    sh.spinning[worker].store(true, std::memory_order_relaxed);
                    const uint32_t k0 = sh.kick[worker].load(std::memory_order_relaxed);
                    lock.unlock();
                    idlespin::spin_for_kick(sh, worker, k0, uint64_t{spin} * 1000u);
                    lock.lock();
                    sh.spinning[worker].store(false, std::memory_order_relaxed);
                    // Compared under the gate: a kick sent after the spin's last look is seen here.
                    kicked = sh.kick[worker].load(std::memory_order_acquire) != k0;
                    if (census)
                        (kicked ? idlespin::counters().w[worker].spin_hit : idlespin::counters().w[worker].spin_miss)
                            .fetch_add(1, std::memory_order_relaxed);
                }
                bool timed_out = false;
                if (!kicked) {
                    if (census) idlespin::counters().wait.fetch_add(1, std::memory_order_relaxed);
                    const thrcensus::Scope blocked(thrcensus::kIdle);  // nxsync28
                    if (tp_sleep_ns == 0 && !timedpark::deadline() && !parkword::on()) {  // words off: today's park
                        timed_out = host.worker_cv[worker].wait_for(
                                        lock, std::chrono::milliseconds(idlespin::idle_wait_ms())) ==
                                    std::cv_status::timeout;
                    } else {
                        // nxtimedpark: sleep = the whole-machine deadline; deadline = min(2 ms, own deadline).
                        const uint64_t cap = uint64_t{idlespin::idle_wait_ms()} * 1'000'000;
                        uint64_t ns = tp_sleep_ns != 0 ? tp_sleep_ns : cap;
                        bool cut = false;
                        if (tp_sleep_ns == 0 && timedpark::deadline()) {
                            const uint64_t due = tp_due_ns(host.worker_cores[worker], cap);
                            if (due != timedpark::kNone && due < cap) {
                                ns = std::max(due, kTpMinParkNs);
                                cut = true;
                            }
                        }
                        const auto t0 = std::chrono::steady_clock::now();
                        if (parkword::on()) {  // ParkWord: sleep on the kick word (read under the gate)
                            auto& k = host.idle_shared.kick[worker];
                            const uint32_t k0 = k.load(std::memory_order_acquire);
                            lock.unlock();
                            (void)parkword::wait(k, k0, ns);
                            lock.lock();
                            timed_out = k.load(std::memory_order_acquire) == k0;
                        } else {
                            timed_out = host.worker_cv[worker].wait_for(lock, std::chrono::nanoseconds(ns)) ==
                                        std::cv_status::timeout;
                        }
                        auto& tc = timedpark::counters();
                        if (tp_sleep_ns != 0) {
                            tc.sleep_off.fetch_add(1, std::memory_order_relaxed);
                            const auto slept = static_cast<uint64_t>(
                                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0)
                                    .count());
                            tc.sleep_off_ns.fetch_add(slept, std::memory_order_relaxed);
                            if (tp_sleeper == timedpark::kSleeperVsync)  // nxcore2free
                                tc.vsync_sleep_ns.fetch_add(slept, std::memory_order_relaxed);
                            else if (tp_sleeper == timedpark::kSleeperFlip)
                                tc.flip_sleep_ns.fetch_add(slept, std::memory_order_relaxed);
                        } else if (cut) {
                            tc.dl_park.fetch_add(1, std::memory_order_relaxed);
                            if (timed_out) {
                                const int64_t late =
                                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        std::chrono::steady_clock::now() - t0)
                                        .count() -
                                    static_cast<int64_t>(ns);
                                tc.dl_timeouts.fetch_add(1, std::memory_order_relaxed);
                                tc.dl_late_ns.fetch_add(late > 0 ? static_cast<uint64_t>(late) : 0,
                                                        std::memory_order_relaxed);
                            }
                        }
                    }
                }
                // nxwakeprecise verify: a timeout that finds work on an own core that nobody signalled.
                if (timed_out && !host.signalled[worker] && hostnotify::precise() == 2) {
                    for (const uint32_t core : cores) {
                        bool borrow = false;
                        if (pick_for_core(core, nullptr, true, &borrow, nullptr) != nullptr && !borrow) {
                            if (hostnotify::precise_counters().late.fetch_add(1, std::memory_order_relaxed) < 8)
                                std::fprintf(stderr, "nxwakeprecise: late_wake worker=%u core=%u\n", worker, core);
                            break;
                        }
                    }
                }
                if (mp_park) mpcensus::park_end(worker, mpcensus::now_ns());
                if (fp_park) framephases::tracker().park_end(framephases::now_ns());
                if (census) idlespin::note_woken(sh, worker, park_t0, timed_out);
                if (census)  // nxb3probe: close the open interval
                    idlespin::steal_note(host.steal_since[worker], false, idlespin::now_ns(),
                                         idlespin::counters().w[worker].steal_ns);
            }
            schedphase::begin();
            host.worker_idle[worker] = false;
            --host.idle;
            continue;
        }

        current_ = selected;
        selected->state = ThreadState::running;
        coreinit_.set_thread_state(selected->address, abi::kThreadRunning);
        timeline::dispatched(this, selected->address);
        last_active_thread_ = selected->address;
        const uint64_t before = selected->cpu.instruction_count;
        slice_start_instruction_count_ = before;
        uint64_t endpoint =
            before > std::numeric_limits<uint64_t>::max() - host.quantum
                ? std::numeric_limits<uint64_t>::max()
                : before + host.quantum;
        if (trace) {
            static uint64_t traced = 0;
            if (traced++ < 200) {
                std::fprintf(stderr,
                             "HOSTSCHED worker=%u core=%u thread=%08X pc=%08X "
                             "priority=%d\n",
                             worker, current_core_, selected->address,
                             selected->cpu.pc, selected->priority);
            }
        }
        host.active[worker] = selected;
        host.running_core[worker] = current_core_;
        ++host.busy;
        if (skip_worker) {  // yoshirounds: what a quantum-end round of this thread would see (round_skip.h)
            skip_snap = guestcores::match_thread_core(skip_rules, selected->address, 0, nullptr) < 0
                            ? skip_snapshot(*selected, current_core_)
                            : SkipSnap{};
            roundskip::count(skip_snap.valid ? roundskip::kSnap : roundskip::kNoSnap);
        }
        if (mpcensus::on()) mpcensus::slice_begin(worker, selected->address, mpcensus::now_ns());
        if (framephases::on() && framephases::t_main_worker()) {  // nxcore2free
            framephases::t_running_main() = selected->address == main_thread_address();
            framephases::tracker().slice_begin(framephases::t_running_main(), framephases::now_ns());
        }
        host.steal_update();  // nxb3probe
        const uint32_t entry_pc = selected->cpu.pc;
        const auto slice_start = profile ? std::chrono::steady_clock::now()
                                         : std::chrono::steady_clock::time_point{};
        const uint32_t slice_core = current_core_;
        const uint64_t cost_t0 = frame_cost ? framecost::now_ns() : 0;
        gatecost::t_main = selected->address == main_thread_address();
        gatecost::t_thread = selected->address;
        schedphase::mark(schedphase::kDispatch);
        schedphase::count(schedphase::kEndSlice);
        sliceprobe::t_exit_noted = false;
        sliceprobe::t_end_import = 0;
        lock.unlock();
        ExecutionSlice slice;
      slice_again:  // nxrdvdirect: a hand-off armed by the OSWaitRendezvous handler comes back here
        if (cbungated::t_job.kind != 0) {
            // nxcbgate NWIIU_CB_UNGATED: the AX stage work begin_callback left, without the gate (AX lock only),
            // before the borrowed thread runs a single instruction of the callback (runtime/cb_ungated.h).
            const cbungated::Job job = cbungated::t_job;
            cbungated::t_job = {};
            const uint64_t job_t0 = schedphase::t_armed ? schedphase::g_clock() : 0;
            bool done = false;
            try {
                done = job.kind == 1
                    ? cafe_runtime_.begin_audio_callback_at(static_cast<CafeRuntime::AudioCallbackStage>(job.stage),
                                                            job.data, job.generation)
                    : cafe_runtime_.prepare_audio_frame_at(job.data, job.generation);
            } catch (...) {
                lock.lock();  // as on the gated path, the exception leaves the worker with the gate held
                throw;
            }
            cbungated::g_jobs.fetch_add(1, std::memory_order_relaxed);
            if (!done) {
                cbungated::g_stale.fetch_add(1, std::memory_order_relaxed);
                if (schedphase::t_slot < cbungated::kSlots)
                    cbungated::g_slots[schedphase::t_slot].stale.fetch_add(1, std::memory_order_relaxed);
            }
            if (job_t0 != 0) cbungated::add(schedphase::t_slot, cbungated::kJob, schedphase::g_clock() - job_t0);
        }
        slice = executor_.run_slice(selected->cpu, endpoint, selected->address);
        if (t_handoff_ != nullptr) {
            // nxrdvdirect (Machine::rendezvous_direct): under the gate the handler booked this slice, ran the round's
            // steps and pick, and made the picked thread current (running, active[worker], slice start). Its slice
            // follows with a fresh quantum, as from the round; the gate is not taken here.
            // yoshirdv late check (slice_inline.h): the thread that handed over must have stopped at its import.
            if (t_handoff_from_ != nullptr && t_handoff_from_->cpu.instruction_count != t_handoff_count_) {
                const uint64_t n = sliceinline::counters().rdv_late.fetch_add(1, std::memory_order_relaxed);
                if (n < 8)
                    std::fprintf(stderr, "nxrdvdirect: LATE thread=%08X ran %llu instructions after the hand-off "
                                         "(pc=%08X) to %08X\n",
                                 t_handoff_from_->address,
                                 static_cast<unsigned long long>(t_handoff_from_->cpu.instruction_count -
                                                                 t_handoff_count_),
                                 t_handoff_from_->cpu.pc, t_handoff_->address);
            }
            t_handoff_from_ = nullptr;
            selected = t_handoff_;
            t_handoff_ = nullptr;
            if (rdvring::on())  // yoshirdv diag
                rdvring::note(rdvring::tag("HRUN"), selected->address, current_core_, selected->cpu.pc,
                              selected->cpu.gpr[3], static_cast<uint32_t>(slice.category));
            skip_snap.valid = false;  // yoshirounds: another thread, no snapshot of it
            const uint64_t start = selected->cpu.instruction_count;
            endpoint = start > std::numeric_limits<uint64_t>::max() - host.quantum ? std::numeric_limits<uint64_t>::max()
                                                                                   : start + host.quantum;
            gatecost::t_main = selected->address == main_thread_address();
            gatecost::t_thread = selected->address;
            sliceprobe::t_exit_noted = false;
            sliceprobe::t_end_import = 0;
            goto slice_again;
        }
        if (skip_snap.valid) {  // yoshirounds NWIIU_NX_ROUND_SKIP (round_skip.h)
            skip_snap.valid = false;
            if (slice.category == SliceCategory::quantum && cbungated::t_job.kind == 0) {
                roundskip::count(roundskip::kBudget);
                const uint64_t start = selected->cpu.instruction_count;
                const uint64_t delta = start - slice_start_instruction_count_;
                if (skip_mode == 1) {
                    if (skip_round(skip_snap, delta)) {
                        // As the round's dispatch: same thread, same core, a fresh quantum; the snapshot holds.
                        skip_snap.valid = true;
                        slice_start_instruction_count_ = start;
                        endpoint = start > std::numeric_limits<uint64_t>::max() - host.quantum
                                       ? std::numeric_limits<uint64_t>::max()
                                       : start + host.quantum;
                        sliceprobe::t_exit_noted = false;
                        sliceprobe::t_end_import = 0;
                        thrcensus::beat();
                        goto slice_again;
                    }
                } else {
                    skip_check = true;
                    skip_delta = delta;
                }
            }
        }
        gatecost::t_main = false;
        gatecost::t_thread = 0;
        const auto slice_end = profile ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point{};
        const uint64_t cost_ns = cost_t0 != 0 ? framecost::now_ns() - cost_t0 : 0;
        lock.lock();
        schedphase::begin();
        if (skip_check) {  // yoshirounds verify: the verdict under the gate, checked at this round's pick
            skip_check = false;
            skip_expect = skip_verdict_gated(skip_snap, skip_delta);
            t_skip_now_set_ = skip_expect;
            skip_thread = selected;
            skip_core = slice_core;
            skip_seq = enqueue_sequence_;
            skip_grants = starve_guard_grants_;
        }
        if (sliceprobe::on()) {
            using sliceprobe::Cause;
            sliceprobe::note_slice_end(slice.category == SliceCategory::terminal     ? Cause::terminal
                                       : slice.category == SliceCategory::reschedule ? Cause::import
                                                                                     : Cause::budget,
                                       slice.category == SliceCategory::reschedule ? sliceprobe::t_end_import : 0);
        }
        // multicore: per-Cafe-core / per-thread slice time (FRAME-COST c0..c2, thr=) as in the cooperative loop;
        // under the gate because the per-thread table is not atomic. With parallel cores c0+c1+c2 may exceed
        // the frame's wall time.
        if (cost_t0 != 0) framecost::add_slice(slice_core, selected->address, cost_ns);
        --host.busy;
        host.active[worker] = nullptr;
        if (mpcensus::on()) mpcensus::slice_end(worker, mpcensus::now_ns());
        if (framephases::on() && framephases::t_main_worker()) {  // nxcore2free
            framephases::t_running_main() = false;
            framephases::tracker().slice_end(framephases::now_ns());
        }
        host.steal_update();  // nxb3probe
        if (selected->state == ThreadState::ready) {
            if (hostnotify::precise() != 0) {  // nxwakeprecise: wake only workers that can take it over
                hostnotify::t_cores = hostnotify::cores_of(selected->affinity, selected->pinned_core);
                hostnotify::t_own_cores = host.worker_cores[worker];
            }
            notify_host_threads();
        }

        // nxslice: an inline continuation (continue_inline) already booked the instructions before it and moved
        // slice_start_instruction_count_ (= `before` otherwise).
        const uint64_t delta = selected->cpu.instruction_count - slice_start_instruction_count_;
        if (profile) {
            slice_profile[{selected->address, entry_pc}] += delta;
            slice_elapsed[{selected->address, entry_pc}] +=
                std::chrono::duration_cast<std::chrono::microseconds>(
                    slice_end - slice_start).count();
            const auto now = std::chrono::steady_clock::now();
            if (now - profile_time >= std::chrono::seconds(2)) {
                std::vector<std::pair<uint64_t, std::pair<uint32_t, uint32_t>>> hot;
                for (const auto& [entry, instructions] : slice_profile) {
                    hot.push_back({instructions, entry});
                }
                std::sort(hot.begin(), hot.end(), std::greater<>{});
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now.time_since_epoch()).count();
                std::fprintf(stderr, "THREAD-SLICE worker=%u wall_ms=%llu",
                             worker, static_cast<unsigned long long>(ms));
                for (size_t i = 0; i < std::min<size_t>(6, hot.size()); ++i) {
                    std::fprintf(stderr, " thread=%08X pc=%08X insns=%llu",
                                 hot[i].second.first, hot[i].second.second,
                                 static_cast<unsigned long long>(hot[i].first));
                }
                std::fprintf(stderr, "\n");
                hot.clear();
                for (const auto& [entry, elapsed] : slice_elapsed) {
                    hot.push_back({elapsed, entry});
                }
                std::sort(hot.begin(), hot.end(), std::greater<>{});
                std::fprintf(stderr, "THREAD-SLICE-TIME worker=%u wall_ms=%llu",
                             worker, static_cast<unsigned long long>(ms));
                for (size_t i = 0; i < std::min<size_t>(6, hot.size()); ++i) {
                    std::fprintf(stderr, " thread=%08X pc=%08X elapsed_us=%llu",
                                 hot[i].second.first, hot[i].second.second,
                                 static_cast<unsigned long long>(hot[i].first));
                }
                std::fprintf(stderr, "\n");
                slice_profile.clear();
                slice_elapsed.clear();
                profile_time = now;
            }
        }
        coreinit_.advance_ticks(delta);
        const uint64_t total = host.executed.fetch_add(delta) + delta;
        schedphase::mark(schedphase::kPost);
        if (timedpark::word() != 0) {  // nxtimedpark: one "tpark:" line per 300 swaps (under the gate)
            static uint64_t tp_swap = 0;
            const uint64_t swap = cafe_runtime_.gx2().state().swap_count;
            if (swap < tp_swap) tp_swap = swap;  // another machine in this process
            if (swap - tp_swap >= timedpark::kSwapWindow) {
                std::fprintf(stderr, "tpark: swap=%llu frames=%llu%s\n", static_cast<unsigned long long>(swap),
                             static_cast<unsigned long long>(swap - tp_swap),
                             timedpark::take_line(swap - tp_swap).c_str());
                tp_swap = swap;
            }
        }
        if (framephases::on() && framephases::t_main_worker()) {  // nxcore2free: one "phases:" line per 300 swaps
            static uint64_t fp_swap = 0, fp_t0 = 0;
            const uint64_t swap = cafe_runtime_.gx2().state().swap_count;
            const uint64_t now = framephases::now_ns();
            if (swap < fp_swap || fp_t0 == 0) {
                fp_swap = swap;
                fp_t0 = now;
            }
            if (swap - fp_swap >= framephases::kSwapWindow) {
                std::fprintf(stderr, "%s\n",
                             framephases::take_line(framephases::tracker(), framephases::overlap(), swap, swap - fp_swap,
                                                    now - fp_t0, now)
                                 .c_str());
                fp_swap = swap;
                fp_t0 = now;
            }
        }
        if (roundskip::on() && !gatecost::census_on()) {  // yoshirounds: one "rskip:" line per 300 swaps
            static uint64_t rs_swap = 0;
            const uint64_t swap = cafe_runtime_.gx2().state().swap_count;
            if (swap < rs_swap) rs_swap = swap;  // another machine in this process
            if (swap - rs_swap >= 300) {
                std::fprintf(stderr, "rskip: swap=%llu frames=%llu%s\n", static_cast<unsigned long long>(swap),
                             static_cast<unsigned long long>(swap - rs_swap), roundskip::take_line(swap - rs_swap).c_str());
                rs_swap = swap;
            }
        }
        if (sliceinline::rdv_direct() == 2 && !gatecost::census_on()) {  // yoshirdv verify: one "rdvd:" line / 300 swaps
            static uint64_t rd_swap = 0;
            const uint64_t swap = cafe_runtime_.gx2().state().swap_count;
            if (swap < rd_swap) rd_swap = swap;  // another machine in this process
            if (swap - rd_swap >= 300) {
                std::fprintf(stderr, "rdvd: swap=%llu frames=%llu%s\n", static_cast<unsigned long long>(swap),
                             static_cast<unsigned long long>(swap - rd_swap),
                             sliceinline::take_rdv_line(swap - rd_swap).c_str());
                rd_swap = swap;
            }
        }
        if (mpcensus::on()) {  // nxmpcensus: one "mp:" line per 300 swaps (under the gate)
            static uint64_t mp_swap = 0;
            const uint64_t swap = cafe_runtime_.gx2().state().swap_count;
            if (swap < mp_swap) mp_swap = swap;  // another machine in this process
            if (swap - mp_swap >= mpcensus::kSwapWindow) {
                std::fprintf(stderr, "mp: swap=%llu frames=%llu%s\n", static_cast<unsigned long long>(swap),
                             static_cast<unsigned long long>(swap - mp_swap),
                             mpcensus::take_line(swap - mp_swap).c_str());
                mp_swap = swap;
            }
        }
        if (gate_cost) {
            // Under the gate: one GATE-COST line about every 2 s, per frame of that window.
            static auto last = std::chrono::steady_clock::now();
            static uint64_t last_swap = cafe_runtime_.gx2().state().swap_count;
            const auto now = std::chrono::steady_clock::now();
            if (now - last >= std::chrono::seconds(2)) {
                const uint64_t swap = cafe_runtime_.gx2().state().swap_count;
                const uint64_t frames = swap > last_swap ? swap - last_swap : 0;
                std::fprintf(stderr, "GATE-COST swap=%llu frames=%llu%s\n", static_cast<unsigned long long>(swap),
                             static_cast<unsigned long long>(frames), gatecost::take_line(frames).c_str());
                if (gatecost::census_on()) {
                    // nxgate census (NWIIU_NX_LOCK_CENSUS=1): sleeps, who held the gate when main found it taken,
                    // hand-off / GX2-lock counters, + the platform's malloc-lock census.
                    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
                    // fableF1: the census sched hold of this window, read before take_census_line resets it (no
                    // writer meanwhile: this thread holds the gate).
                    std::array<uint64_t, schedphase::kSlots> sched_ns{};
                    for (uint32_t s = 0; s < schedphase::kSlots; ++s)
                        sched_ns[s] = gatecost::totals().sched_hold_ns[s].load(std::memory_order_relaxed);
                    std::string line = gatecost::take_census_line(
                        frames,
                        [](void* ctx, uint32_t pc) -> const char* {
                            const auto& imports = static_cast<Machine*>(ctx)->image_.imports;
                            const auto it = imports.find(pc);
                            return it == imports.end() ? nullptr : it->second.symbol.c_str();
                        },
                        this);
                    char buf[200];
                    if (auto* hs = host.big.handoff_stats()) {
                        std::snprintf(buf, sizeof buf, " ho_blocked=%.1f ho_block_ms=%.3f ho_handoff=%.2f ho_lost=%llu",
                                      hs->blocked.exchange(0) / f, hs->block_ns.exchange(0) / 1e6 / f,
                                      hs->handoffs.exchange(0) / f,
                                      static_cast<unsigned long long>(hs->lost.load()));
                        line += buf;
                        // fable-L4: barging seen by the woken head waiter, and what the wake spin caught.
                        std::snprintf(buf, sizeof buf, " ho_rewait=%.1f ho_wake_spun=%.1f",
                                      hs->rewaits.exchange(0) / f, hs->wake_spun.exchange(0) / f);
                        line += buf;
                    }
                    if (g_gx2_active.load(std::memory_order_relaxed)) {
                        auto& gs = gx2_lock_object().stats();
                        std::snprintf(buf, sizeof buf, " gx2_blocked=%.1f gx2_block_ms=%.3f gx2_spun=%.1f",
                                      gs.blocked.exchange(0) / f, gs.block_ns.exchange(0) / 1e6 / f,
                                      gs.spun.exchange(0) / f);
                        line += buf;
                        if (g_gx2_rec.load(std::memory_order_relaxed) != 0) {
                            std::snprintf(buf, sizeof buf, " rec_fallback=%llu rec_unwrapped=%llu rec_foreign=%llu",
                                          static_cast<unsigned long long>(g_rec_fallback.load()),
                                          static_cast<unsigned long long>(g_rec_unwrapped.load()),
                                          static_cast<unsigned long long>(g_rec_slot_foreign.load()));
                            line += buf;
                        }
                        if (g_gx2_offgate.load(std::memory_order_relaxed)) {
                            const uint64_t now[3] = {g_offgate_takes.load(), g_offgate_trades.load(),
                                                     g_offgate_pm4.load()};
                            std::snprintf(buf, sizeof buf, " offgate=take:%.1f,trade:%.1f,pm4:%.1f",
                                          (now[0] - g_offgate_line[0]) / f, (now[1] - g_offgate_line[1]) / f,
                                          (now[2] - g_offgate_line[2]) / f);
                            for (int i = 0; i < 3; ++i) g_offgate_line[i] = now[i];
                            line += buf;
                        }
                    }
                    if (auto hook = gatecost::extra_hook()) line += hook(frames);
                    line += schedphase::take_line(frames, sched_ns);
                    line += cbungated::take_line(frames, schedphase::enabled());  // nxcbgate
                    if (sliceinline::level() != 0 || sliceinline::spin_us() != 0)
                        line += sliceinline::take_line(frames);  // nxslice
                    if (sliceinline::direct() != 0) line += sliceinline::take_direct_line(frames);  // nxsyncdirect
                    if (sliceinline::rdv_direct() != 0) line += sliceinline::take_rdv_line(frames);  // nxrdvdirect
                    if (roundfast::word() != 0) line += roundfast::take_line(frames);               // nxround
                    if (schedshape::on()) line += schedshape::take_line(frames);                     // nxsched
                    if (mpungated::on()) line += mpungated::take_line(frames);                       // yoshigate
                    if (roundskip::on()) line += roundskip::take_line(frames);                       // yoshirounds
                    line += idlespin::take_line(frames, host_thread_count_);                          // nxround2
                    line += sliceprobe::take_line(
                        frames,
                        [](void* ctx, uint32_t pc) -> const char* {
                            const auto& imports = static_cast<Machine*>(ctx)->image_.imports;
                            const auto it = imports.find(pc);
                            return it == imports.end() ? nullptr : it->second.symbol.c_str();
                        },
                        this);
                    std::fprintf(stderr, "nxgate: swap=%llu frames=%llu%s\n", static_cast<unsigned long long>(swap),
                                 static_cast<unsigned long long>(frames), line.c_str());
                }
                last = now;
                last_swap = swap;
            }
        }

        if (NWII_CACHED_GETENV("NWIIU_GAMEPLAY_THREAD_TRACE") != nullptr) {
            static auto last_snapshot = std::chrono::steady_clock::now();
            static uint32_t snapshots{};
            const auto now = std::chrono::steady_clock::now();
            if (now - last_snapshot >= std::chrono::seconds(2) && snapshots < 240) {
                last_snapshot = now;
                ++snapshots;
                std::cerr << "GAMEPLAY-THREADS swap="
                          << cafe_runtime_.gx2().state().swap_count
                          << " current=0x" << std::hex << selected->address
                          << std::dec << " wall_ms="
                          << std::chrono::duration_cast<std::chrono::milliseconds>(
                                 now.time_since_epoch()).count() << '\n';
                dump_threads(std::cerr);
            }
        }
        schedphase::mark(schedphase::kPrint);

        if (slice.category == SliceCategory::terminal) {
            if (slice.terminal->category == StopCategory::guest_exit) {
                finish_thread(*selected);
            } else if (selected->state == ThreadState::running) {
                // Keep the faulting thread off the cores; the run is over.
                selected->state = ThreadState::suspended;
            }
            current_ = nullptr;
            std::lock_guard control(host.ctl);
            if (!host.terminal) {
                slice.terminal->instruction_count = total - host.run_start;
                host.terminal = std::move(*slice.terminal);
            }
            host.paused = true;
            host.publish_gate();
            host.notify_main();
            schedphase::mark(schedphase::kRequeue);
            continue;
        }
        publish_os_context(*selected);  // asa-gcctx: the slice is over, the thread stops running on this worker
        if (selected->state == ThreadState::running) {
            requeue_self_ = true;
            enqueue(*selected);
            requeue_self_ = false;
            requeued = selected;
        }
        current_ = nullptr;
        schedphase::mark(schedphase::kRequeue);

        if (shape && host.gate.within(total)) {
            schedshape::bump(schedshape::counters().bot_fast);  // nxsched: inside the budget, nothing to set
        } else {
            if (shape) schedshape::bump(schedshape::counters().bot_lock);
            std::unique_lock control(host.ctl, std::defer_lock);
            lock_ctl(control);
            if (!host.budget_reached && total - host.run_start >= host.budget) {
                host.budget_reached = true;
                host.publish_gate();
                host.notify_main();
            }
        }
        schedphase::mark(schedphase::kCtlBot);
    }
}

ExecutionStop Machine::run_host_threads(uint64_t global_instruction_budget,
                                        uint64_t quantum) {
    if (global_instruction_budget == 0) {
        return scheduler_stop(StopCategory::instruction_budget,
                              "global instruction budget exhausted", 0);
    }
    thrcensus::init_from_env();  // nxsync28: before the workers start
    if (host_ == nullptr) {
        // maccores: NWIIU_MAC_THREAD_RT with parallel guest cores: this thread consumes the render ring (wait_main),
        // as the caller of run_coop_async does; the Cafe core 1 worker takes the guest policy in host_worker.
        if (const macrt::Mode mac_rt = macrt::install_from_env(); mac_rt != macrt::Mode::off) {
            threadrole::apply(threadrole::Role::render);
            std::fprintf(stderr, "MAC-THREAD-RT mode=%s period_ms=%.2f comp_pct=%u (Cafe core 1 worker + render)\n",
                         macrt::name(mac_rt), macrt::config().period_ms, macrt::config().comp_pct);
        }
        host_.reset(new HostThreads(*this));
        host_->main_id = std::this_thread::get_id();
        executor_.set_hle_gate(host_.get());
        gx2gate::g_escalate = [](void* h) { return static_cast<HostThreads*>(h)->escalate(); };
        gx2gate::g_escalate_rec = [](void* h) { return static_cast<HostThreads*>(h)->escalate_rec(); };
        gx2gate::g_seg_ops = {
            [](void* h) { return static_cast<HostThreads*>(h)->seg_can_here(); },
            [](void* h, const gx2gate::SegHook* k) { return static_cast<HostThreads*>(h)->seg_need_big(k); },
            [](void* h) { static_cast<HostThreads*>(h)->seg_drop_big(); },
            [](void* h, const gx2gate::SegHook* k) { return static_cast<HostThreads*>(h)->seg_yield(k); }};
        gx2gate::g_escalate_host.store(host_.get(), std::memory_order_release);
        // nxgate: one boot line for the gate words (off = nothing changes).
        {
            const bool want_gx2 = gx2gate::word_on();
            const bool cache = gx2lean::on(gx2lean::kImport);
            g_gx2_active.store(want_gx2 && cache, std::memory_order_relaxed);
            const bool live = cafe_runtime_.gx2().render_live();
            g_gx2_draw.store(want_gx2 && cache && gx2gate::word_level() >= 2 && live, std::memory_order_relaxed);
            // fableF2 REC: needs the GX2 gate (own or draw) with the import cache (the kRecordable bit).
            const int want_rec = gx2gate::rec_word();
            g_gx2_rec.store(want_gx2 && cache ? want_rec : 0, std::memory_order_relaxed);
            for (auto& slot : g_rec_slot_thread) slot.store(0, std::memory_order_relaxed);  // new host threads
            // nxrecalloc NWIIU_NX_GX2_REC_ARENA: per-core payload arenas, only with the record tier active.
            if (const int want_arena = recarena::word(); want_arena != 0) {
                const bool ok = g_gx2_rec.load(std::memory_order_relaxed) != 0;
                recarena::activate(ok ? want_arena : 0);
                std::fprintf(stderr, "nxrecarena: rec_arena=%s cap_kb=%zu%s\n",
                             !ok ? "0" : want_arena == 2 ? "check" : "1", recarena::cap_bytes() / 1024,
                             ok ? "" : " (refused: needs NWIIU_GX2_REC active)");
            } else {
                recarena::activate(0);
            }
            // fableF2 SEG: needs the draw tier active (live render thread).
            // nxgx2cap OFFGATE: needs the GX2 gate (own or draw) with the import cache.
            const bool want_offgate = gx2gate::offgate_word();
            g_gx2_offgate.store(want_offgate && want_gx2 && cache, std::memory_order_relaxed);
            if (want_offgate)
                std::fprintf(stderr, "nxgx2offgate: offgate=%d%s\n", g_gx2_offgate.load() ? 1 : 0,
                             g_gx2_offgate.load() ? ""
                                                  : " (refused: needs NWIIU_GX2_GATE=own|draw and the "
                                                    "NWIIU_GX2_LEAN import cache)");
            const int want_seg = gx2gate::seg_word();
            g_gx2_seg.store(g_gx2_draw.load() ? want_seg : 0, std::memory_order_relaxed);
            if (want_seg != 0 && !g_gx2_draw.load())
                std::fprintf(stderr, "nxgate: NWIIU_GX2_SEG refused: needs NWIIU_GX2_GATE=draw active (gx2_gate=draw)\n");
            if (want_rec != 0 && !(want_gx2 && cache))
                std::fprintf(stderr, "nxgate: NWIIU_GX2_REC refused: needs NWIIU_GX2_GATE=own|draw and the "
                                     "NWIIU_GX2_LEAN import cache\n");
            if (want_gx2 || gate_handoff_enabled() || gatecost::census_on()) {
                const auto c = gatehandoff::config_from_env();
                std::fprintf(stderr,
                             "nxgate: handoff=%s spin_us=%u starve_us=%u safety_ms=%u wake_spin_us=%u gx2_gate=%s%s "
                             "seg=%s rec=%s census=%s\n",
                             gate_handoff_enabled() ? "on" : "off", c.spin_ns / 1000, c.starve_ns / 1000,
                             c.safety_ms, c.wake_spin_ns / 1000,
                             !(want_gx2 && cache) ? "off"
                             : g_gx2_draw.load() ? "draw"
                             : gx2gate::word_level() >= 2 ? "own (draw tier refused: no live render thread)"
                                                          : "own",
                             want_gx2 && !cache ? " (refused: needs the NWIIU_GX2_LEAN import cache)" : "",
                             g_gx2_seg.load() == 2 ? "check" : g_gx2_seg.load() == 1 ? "1" : "0",
                             g_gx2_rec.load() == 2 ? "check" : g_gx2_rec.load() == 1 ? "1" : "0",
                             gatecost::census_on() ? "on" : "off");
            }
        }
        if (sliceinline::level() != 0 || sliceinline::spin_us() != 0)
            std::fprintf(stderr, "nxslice: sync_cb_inline=%d rendezvous_spin_us=%u\n", sliceinline::level(),
                         sliceinline::spin_us());
        if (sliceinline::direct() != 0) std::fprintf(stderr, "nxsyncdirect: sync_direct=1\n");
        if (sliceinline::rdv_direct() != 0)  // yoshirdv: + the pending stop (slice_inline.h)
            std::fprintf(stderr, "nxrdvdirect: rdv_direct=%s pending_stop=1\n",
                         sliceinline::rdv_direct() == 2 ? "verify" : "1");
        else if (sliceinline::pending_stop())
            std::fprintf(stderr, "nxrdvdirect: rdv_direct=0 pending_stop=1\n");
        if (ctxkeep::mode() != ctxkeep::kOff) std::fprintf(stderr, "nxctx: host_keep=%s\n", ctxkeep::mode_name());
        if (schedshape::on())
            std::fprintf(stderr, "nxsched: mode=hostthreads stage=1 (run control lock-free, round_fast=%d)\n",
                         roundfast::word());
        if (roundfast::word() != 0)
            std::fprintf(stderr, "nxroundfast: round_fast=%s\n", roundfast::word() == 2 ? "verify" : "1");
        if (roundskip::on())  // yoshirounds (round_skip.h)
            std::fprintf(stderr, "nxroundskip: round_skip=%s%s\n", roundskip::word() == 2 ? "verify" : "1",
                         mpcensus::on() ? " (inactive: NWIIU_NX_MP_CENSUS books every slice)"
                         : framecost::on() || NWII_CACHED_GETENV("NWIIU_HOST_THREADS_TRACE") != nullptr ||
                                 NWII_CACHED_GETENV("NWIIU_THREAD_SLICE_PROFILE") != nullptr
                             ? " (inactive: slice timers / trace on)"
                             : "");
        if (thrcensus::cpu_on() || thrcensus::block_on() || gatehandoff::gate_spin_main_us() != 0)
            std::fprintf(stderr, "nxsync28: thread_cpu=%d block_census=%d gate_spin_main_us=%u%s\n",
                         thrcensus::cpu_on() ? 1 : 0, thrcensus::block_on() ? 1 : 0, gatehandoff::gate_spin_main_us(),
                         gatehandoff::gate_spin_main_us() != 0 && !gate_handoff_enabled()
                             ? " (spin refused: needs NWIIU_GATE_HANDOFF=1)"
                             : "");
        if (idlespin::spin_us() != 0 || idlespin::wake_lean() || idlespin::w0_us() != 0)
            std::fprintf(stderr, "nxround2: idle_spin_us=%u spin_all=%d wake_lean=%d idle_spin_w0_us=%u w0_cores=0x%x\n",
                         idlespin::spin_us(), idlespin::spin_all() ? 1 : 0, idlespin::wake_lean() ? 1 : 0,
                         idlespin::w0_us(), idlespin::w0().cores);
        if (std::getenv("NWIIU_NX_IDLE_SPIN_W0") != nullptr &&
            idlespin::w0_refused(std::getenv("NWIIU_NX_RESOLVE_AHEAD")))
            std::fprintf(stderr, "nxmpcensus: NWIIU_NX_IDLE_SPIN_W0 refused (NWIIU_NX_RESOLVE_AHEAD=1)\n");
        if (mpcensus::on()) std::fprintf(stderr, "nxmpcensus: mp_census=1\n");
        if (framephases::on()) std::fprintf(stderr, "nxcore2free: frame_phases=1 (phases: line per 300 swaps)\n");
        if (mpungated::on())  // yoshigate (mp_ungated.h): the fast handlers ride the lean import path
            std::fprintf(stderr, "nxmpungated: mp_ungated=1 lean_import=%d gx2_lean_import=%d%s\n",
                         lean_import_enabled() ? 1 : 0, gx2lean::on(gx2lean::kImport) ? 1 : 0,
                         lean_import_enabled() && gx2lean::on(gx2lean::kImport)
                             ? ""
                             : " (inactive: needs NWIIU_LEAN_IMPORT=1 + NWIIU_GX2_LEAN=import)");
        if (parkword::on())  // nxtimedpark item 3
            std::fprintf(stderr, "nxparkword: park_word=1 backend=%s\n", parkword::name(parkword::backend()));
        if (timedpark::word() != 0)  // nxtimedpark
            std::fprintf(stderr, "nxtimedpark: timed_park=%s\n", timedpark::describe(timedpark::word()).c_str());
        if (hostnotify::precise() != 0)
            std::fprintf(stderr, "nxwakeprecise: %s\n", hostnotify::precise() == 2 ? "verify" : "on");
        cafe_runtime_.gx2().set_event_dispatch(
            [host = host_.get()](const std::function<void()>& work) {
                host->run_on_main(work);
            });
        host_->workers.reserve(host_thread_count_);
        for (uint32_t worker = 0; worker < host_thread_count_; ++worker) {
            host_->workers.emplace_back([this, worker] {
                host_worker(worker);
            });
        }
        std::fprintf(stderr,
                     "HOSTTHREADS on: %u host threads for 3 Cafe cores\n",
                     host_thread_count_);
    }
    auto& host = *host_;

    std::unique_lock control(host.ctl);
    // Workers are parked (initially, and after every run() return).
    host.wait_main(control,
                   [&] { return host.parked == host.workers.size(); });
    host.quantum = quantum;
    host.run_start = host.executed.load();
    host.budget = global_instruction_budget;
    host.budget_reached = false;
    host.terminal.reset();
    host.paused = false;
    host.gate.arm(host.run_start, host.budget);
    host.publish_gate();
    host.park_cv.notify_all();

    host.wait_main(control, [&] {
        return host.budget_reached || host.terminal.has_value();
    });
    host.paused = true;
    host.publish_gate();
    control.unlock();
    host.wake_all();
    control.lock();
    host.wait_main(control,
                   [&] { return host.parked == host.workers.size(); });
    const uint64_t executed = host.executed.load() - host.run_start;
    if (host.terminal) {
        auto stop = std::move(*host.terminal);
        host.terminal.reset();
        host.publish_gate();
        return stop;
    }
    control.unlock();
    std::lock_guard<SpinThenBlockMutex> lock(host.big);
    return scheduler_stop(StopCategory::instruction_budget,
                          "global instruction budget exhausted", executed);
}

} // namespace nwii::runtime
