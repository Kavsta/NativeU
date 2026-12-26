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
#include "runtime/sched_phase.h"
#include <cstdlib>
#include <string>
#include <string_view>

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
        if (t_main) t.main_wait_ns.fetch_add(wait_ns, std::memory_order_relaxed);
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
        for (int spin = 0; spin < 2000; ++spin) {
            if (!locked_.load(std::memory_order_relaxed) &&
                !locked_.exchange(true, std::memory_order_acquire)) {
                hle_time_profile::acquired();
                return;
            }
#if defined(__aarch64__)
            asm volatile("yield");
#endif
        }
        const bool census = gatecost::census_on();
        uint64_t sleeps = 0;
        const uint64_t t0 = census ? gatehandoff::mono_ns() : 0;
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
    bool notify_all_word = [] {
        const char* v = std::getenv("NWIIU_GUEST_CORES_NOTIFY");
        return v != nullptr && std::string_view(v) == "all";
    }();
    void wake_all() {
        sched_cv.notify_all();
        for (auto& cv : worker_cv) cv.notify_all();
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
        coop->thread = std::thread([this, coop] {
            coop_guest_thread_ = true;
            // nxspeed: the guest runs on the guest core, the caller (render ring consumer) stays where it is
            ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::guest);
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
        gx2.main_service(2000);
    }
    std::lock_guard lock(coop.m);
    if (coop.error) {
        std::rethrow_exception(coop.error);
    }
    return coop.result;
}

Machine::~Machine() {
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

void Machine::notify_host_threads() {
    // Only wake idle workers; requeueing the thread a worker just ran needs
    // no wake-up (that worker picks again itself).
    const uint8_t cores = hostnotify::t_cores;
    hostnotify::t_cores = hostnotify::kAll;
    if (host_->idle == 0 || requeue_self_) return;
    if (host_->notify_all_word || cores == hostnotify::kAll) {
        schedphase::count(schedphase::kWakeAll);
        host_->wake_all();
        return;
    }
    // multicore2: only the idle workers that serve one of the thread's cores.
    const uint32_t wake = hostnotify::workers_to_wake(host_->worker_cores.data(), host_->worker_idle.data(),
                                                      host_thread_count_, cores);
    for (uint32_t w = 0; w < host_thread_count_; ++w)
        if ((wake >> w) & 1u) {
            schedphase::count(schedphase::kNotifyOne);
            host_->worker_cv[w].notify_one();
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

Machine::Thread* Machine::select_for_core(uint32_t core) {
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
    const auto available = [this](const Thread& candidate) {
        const auto& owners = host_->active;
        return std::find(owners.begin(), owners.end(), &candidate) == owners.end();
    };
    const auto eligible = [&](const Thread& candidate) {
        return candidate.state == ThreadState::ready &&
               (candidate.affinity & (1u << core)) != 0 &&
               (candidate.pinned_core >= 3 || candidate.pinned_core == core) &&
               available(candidate) && core_available(candidate, core);
    };
    const auto best = [&](uint32_t excluded) {
        Thread* selected = nullptr;
        for (auto& candidate : threads_) {
            if (candidate.address == excluded || !eligible(candidate)) {
                continue;
            }
            if (selected == nullptr ||
                candidate.priority < selected->priority ||
                (candidate.priority == selected->priority &&
                 candidate.enqueue_sequence < selected->enqueue_sequence)) {
                selected = &candidate;
            }
        }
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
        const uint8_t ax_core = pending_callbacks_.front().ax_frame_core;
        if (ax_core < 3) {
            // Queue on the registration core. The regular scheduler handles
            // affinity, pinning, priority, sleeping and wakeup. A returning
            // callback may still own its context until run_slice unwinds.
            auto& worker = thread(abi::kAxFrameThread);
            if (worker.state == ThreadState::suspended && available(worker)) {
                worker.affinity = static_cast<uint8_t>(1u << ax_core);
                abi::write_u8(image_.memory, worker.address, abi::kOsThreadAttrOffset,
                              worker.affinity, 0);
                begin_callback(worker);
                enqueue(worker);
            }
        } else if (owner_blocked) {
            if (Thread* borrowed = best(owner)) {
                begin_callback(*borrowed);
                return borrowed;
            }
        }
    }
    auto* selected = best(0);
    // Match the cooperative guard only for ordinary picks. A borrowed
    // callback and an active context still have exclusive ownership.
    if (!selected || !starve_guard_ticks_) return selected;
    const auto now = current_time_ticks();
    Thread* oldest = nullptr;
    for (auto& candidate : threads_) {
        if (candidate.priority <= selected->priority || !eligible(candidate) ||
            now < candidate.ready_tick || now - candidate.ready_tick < starve_guard_ticks_)
            continue;
        if (!oldest || candidate.ready_tick < oldest->ready_tick) oldest = &candidate;
    }
    if (!oldest) return selected;
    ++starve_guard_grants_;
    return oldest;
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
    {
        uint8_t mask = 0;
        for (const uint32_t core : cores) mask |= static_cast<uint8_t>(1u << core);
        std::lock_guard<SpinThenBlockMutex> init(host.big);
        host.worker_cores[worker] = mask;
    }
    // multicore: host placement. Switch: the guest-core hook pins this worker to application core n (Cafe core n
    // -> host core n, the MK8D layout). Mac/other: no pinning, QoS user-interactive (the P cores, like the coop
    // guest thread with the live render thread).
    guestcores::apply_core(cores.front());
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    const bool frame_cost = framecost::on();
    const bool trace = NWII_CACHED_GETENV("NWIIU_HOST_THREADS_TRACE") != nullptr;
    const bool profile = NWII_CACHED_GETENV("NWIIU_THREAD_SLICE_PROFILE") != nullptr;
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> slice_profile;
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> slice_elapsed;
    auto profile_time = std::chrono::steady_clock::now();

    gatecost::t_slot = cores.front();
    const bool gate_cost = gatecost::on();
    // fableF1 NWIIU_SCHED_PHASE: round-phase timer (sched_phase.h). Every gate acquisition below is followed by
    // begin(); the marks then split the hold.
    schedphase::arm(cores.front());
    const auto lock_ctl = [&host](std::unique_lock<std::mutex>& control) {
        if (schedphase::t_armed) {
            if (control.try_lock()) return;
            schedphase::count(schedphase::kCtlMiss);
        }
        control.lock();
    };
    const Thread* requeued = nullptr;  // fableF1 repick: this worker's last requeue
    std::unique_lock lock(host.big);
    schedphase::begin();
    while (true) {
        bool pause = false;
        {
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
            schedphase::count(schedphase::kEndPause);
            lock.unlock();
            {
                std::unique_lock control(host.ctl);
                ++host.parked;
                host.notify_main();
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
            if (host.busy == 0) {
                const bool any_ready = std::any_of(
                    threads_.begin(), threads_.end(), [](const Thread& t) {
                        return t.state == ThreadState::ready;
                    });
                // A pending callback needs a runnable context to borrow.
                // Keeping a sleeping owner parked here prevented progress.
                if (!any_ready) {
                    if (wake_earliest_sleeper()) {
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
            host.worker_cv[worker].wait_for(lock, std::chrono::milliseconds(2));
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
        const uint64_t endpoint =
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
        ++host.busy;
        const uint32_t entry_pc = selected->cpu.pc;
        const auto slice_start = profile ? std::chrono::steady_clock::now()
                                         : std::chrono::steady_clock::time_point{};
        const uint32_t slice_core = current_core_;
        const uint64_t cost_t0 = frame_cost ? framecost::now_ns() : 0;
        gatecost::t_main = selected->address == main_thread_address();
        gatecost::t_thread = selected->address;
        schedphase::mark(schedphase::kDispatch);
        schedphase::count(schedphase::kEndSlice);
        lock.unlock();
        auto slice = executor_.run_slice(selected->cpu, endpoint,
                                         selected->address);
        gatecost::t_main = false;
        gatecost::t_thread = 0;
        const auto slice_end = profile ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point{};
        const uint64_t cost_ns = cost_t0 != 0 ? framecost::now_ns() - cost_t0 : 0;
        lock.lock();
        schedphase::begin();
        // multicore: per-Cafe-core / per-thread slice time (FRAME-COST c0..c2, thr=) as in the cooperative loop;
        // under the gate because the per-thread table is not atomic. With parallel cores c0+c1+c2 may exceed
        // the frame's wall time.
        if (cost_t0 != 0) framecost::add_slice(slice_core, selected->address, cost_ns);
        --host.busy;
        host.active[worker] = nullptr;
        if (selected->state == ThreadState::ready) notify_host_threads();

        const uint64_t delta = selected->cpu.instruction_count - before;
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
                    }
                    if (auto hook = gatecost::extra_hook()) line += hook(frames);
                    line += schedphase::take_line(frames, sched_ns);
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
            host.notify_main();
            schedphase::mark(schedphase::kRequeue);
            continue;
        }
        if (selected->state == ThreadState::running) {
            requeue_self_ = true;
            enqueue(*selected);
            requeue_self_ = false;
            requeued = selected;
        }
        current_ = nullptr;
        schedphase::mark(schedphase::kRequeue);

        std::unique_lock control(host.ctl, std::defer_lock);
        lock_ctl(control);
        if (!host.budget_reached && total - host.run_start >= host.budget) {
            host.budget_reached = true;
            host.notify_main();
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
    if (host_ == nullptr) {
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
            // fableF2 SEG: needs the draw tier active (live render thread).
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
    host.park_cv.notify_all();

    host.wait_main(control, [&] {
        return host.budget_reached || host.terminal.has_value();
    });
    host.paused = true;
    control.unlock();
    host.wake_all();
    control.lock();
    host.wait_main(control,
                   [&] { return host.parked == host.workers.size(); });
    const uint64_t executed = host.executed.load() - host.run_start;
    if (host.terminal) {
        auto stop = std::move(*host.terminal);
        host.terminal.reset();
        return stop;
    }
    control.unlock();
    std::lock_guard<SpinThenBlockMutex> lock(host.big);
    return scheduler_stop(StopCategory::instruction_budget,
                          "global instruction budget exhausted", executed);
}

} // namespace nwii::runtime
