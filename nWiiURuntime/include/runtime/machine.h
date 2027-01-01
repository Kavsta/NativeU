#pragma once

#include "runtime/ctx_host_keep.h"
#include "runtime/call_queue.h"
#include "runtime/cafe_coreinit.h"
#include "runtime/cafe_olv.h"
#include "runtime/cafe_nfp.h"
#include "runtime/cafe_zlib.h"
#include "runtime/cafe_misc.h"
#include "runtime/cafe_filesystem.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/exit_fast.h"
#include "runtime/native_hooks.h"
#include "runtime/round_fast.h"
#include "runtime/round_skip.h"
#include "runtime/state_archive.h"

#include <array>
#include <atomic>
#include <cstdint>
#include "runtime/swap_pacer.h"
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {
inline constexpr uint64_t kSchedulerQuantum = 10000;

class Machine {
public:
    // `hle_hooks` maps a guest address to the name of a native replacement
    // (see native_hooks.h). It defaults to the WWHD set so that call sites
    // predating game profiles behave unchanged; an unknown name throws here
    // rather than quietly never firing.
    explicit Machine(
        ExecutionImage& image, std::filesystem::path title_root = {},
        std::optional<std::filesystem::path> save_root = std::nullopt,
        std::optional<std::filesystem::path> shared_font = std::nullopt,
        const std::map<uint32_t, std::string>& hle_hooks =
            default_hle_hooks());
    ~Machine();
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    Machine(Machine&&) = delete;
    Machine& operator=(Machine&&) = delete;

    CPUContext& main_context();
    uint32_t main_thread_address() const;
    uint32_t add_thread(CPUContext context, int32_t priority);
    void add_suspended_thread(uint32_t address, CPUContext context,
                              int32_t priority, uint8_t affinity);
    bool has_thread(uint32_t address) const;
    void set_thread_affinity(uint32_t thread_address, uint8_t affinity);
    void resume_thread(uint32_t thread_address);
    // OSRunThread on a default thread whose previous run ended (Cemu: a
    // MORIBUND thread goes back to NONE): make it runnable again. Returns
    // false unless the thread is moribund and not being waited on.
    bool revive_thread(uint32_t thread_address);
    // True when the thread is runnable but not running: not waiting, not
    // asleep, not the current thread. Used where another core would already
    // have run it to its end on hardware.
    bool runnable_elsewhere(uint32_t thread_address) const;
    // tphd-hle: OSSuspendThread / OSSetThreadPriority / OSCancelThread /
    // OSCheckActiveThreads support. suspend_thread takes a ready or running
    // thread out of dispatch (resume_thread brings it back) and returns true;
    // a waiting or moribund thread is left alone (false).
    bool suspend_thread(uint32_t thread_address);
    void set_thread_priority(uint32_t thread_address, int32_t priority);
    // Ends any non-current thread now (state moribund); no-op if already so.
    void terminate_thread(uint32_t thread_address);
    uint32_t set_thread_deallocator(uint32_t address, uint32_t callback);
    bool retire_terminated_thread(uint32_t thread_address, bool detached_only = false);
    uint32_t active_thread_count() const;
    CPUContext& context(uint32_t thread_address);
    const CPUContext& context(uint32_t thread_address) const;

    // nxspeed: nanoseconds the coop guest thread spent inside run() (NWIIU_RENDER_THREAD=1); 0 when the
    // guest runs on the caller. With the live render thread the caller's wall time in run() is max(guest,
    // render); this is the guest's own share (bench rows on the Switch).
    uint64_t coop_guest_ns() const;
    ExecutionStop run(uint64_t global_instruction_budget,
                      uint64_t quantum);

    const CafeNfp& nfp() const { return nfp_; }
    const CafeMisc& misc() const { return misc_; }
    size_t zlib_open_streams() const { return zlib_.open_streams(); }
    CafeCoreinit& coreinit() { return coreinit_; }
    const CafeCoreinit& coreinit() const { return coreinit_; }
    CafeRuntime& cafe_runtime() { return cafe_runtime_; }
    const CafeRuntime& cafe_runtime() const { return cafe_runtime_; }
    Executor& executor() { return executor_; }

    uint32_t current_thread_address() const;
    uint32_t thread_of_cpu(const CPUContext* cpu) const;  // yoshirdv diag: the thread owning this context (0 = none)
    // nxmutex (mutex_thin.h): 0 when no guest thread runs on this host thread (no throw).
    static uint32_t current_thread_address_or_zero();
    // nxmutex: the current guest thread's log of mutexes it locked without the gate since the log was last
    // taken (YieldPark on_lock order; distinct, at most kThinLockLog). Only the host thread running the guest
    // thread touches it.
    static constexpr uint32_t kThinLockLog = 5;
    static void note_thin_lock(uint32_t mutex);
    // Tests: entries in a thread's thin lock log not yet taken.
    uint8_t thin_lock_count(uint32_t thread_address) const { return thread(thread_address).thin_lock_n; }
    // Calls f(mutex) for each logged entry in order, then clears the log.
    template <class F>
    static void take_thin_locks(F&& f) {
        if (current_ == nullptr || current_->thin_lock_n == 0) return;
        const uint8_t n = current_->thin_lock_n;
        current_->thin_lock_n = 0;
        for (uint8_t i = 0; i < n; ++i) f(current_->thin_locks[i]);
    }
    uint32_t current_core_id() const;
    void pin_current_core();
    void unpin_current_core();
    int32_t current_thread_priority() const;
    uint64_t current_time_ticks() const;
    // NWIIU_SWAP_PACE: tie guest time to host wall time (see GuestClockTie).
    void set_clock_tie(GuestClockTie* tie) { clock_tie_ = tie; }
    GuestClockTie* clock_tie() { return clock_tie_; }
    // Raise guest time to the wall target (no-op without a started tie).
    void clamp_clock_to_wall();
    // Idle jump of virtual time to `target`, capped by wall time when tied.
    void advance_idle_to(uint64_t target);
    void queue_callback(uint32_t function, uint32_t argument,
                        bool external = false);
    // External callback with two arguments (r3, r4), e.g. padscore connect
    // callbacks (channel, reason).
    void queue_callback_args(uint32_t function, uint32_t r3, uint32_t r4);
    // External callback with four arguments (r3..r6), e.g. FS*Async
    // completion callbacks (client, block, status, context).
    void queue_callback_args4(uint32_t function, uint32_t r3, uint32_t r4,
                              uint32_t r5, uint32_t r6);
    // nxaudio3: AX frames queued but not begun yet (pending begin-stage callbacks; O(pending), once per swap).
    uint32_t pending_audio_frames() const;
    uint8_t frame_registration_core() const;
    void queue_ax_frame(uint32_t function, uint8_t core);
    void queue_audio_callback(uint32_t function,
                              std::array<uint32_t, 3> arguments,
                              CafeRuntime::AudioCallbackStage stage);
    uint64_t cancel_pending_callbacks(uint32_t function);
    // Suspend the HLE return while callbacks run on its calling guest thread.
    bool call_guest_callbacks(CPUContext& cpu,
                             std::vector<std::pair<uint32_t, uint32_t>> calls);
    // Synchronous guest resource callbacks use r3-r5 and return a word in r3.
    void call_guest_function(CPUContext& cpu, uint32_t function, uint32_t arg0,
                             uint32_t arg1, std::function<void(CPUContext&, uint32_t)> complete,
                             std::optional<uint32_t> arg2 = std::nullopt);
    // Run a two-argument guest lifecycle callback and report its result to
    // the suspended HLE before returning to the caller.
    void call_module_entry(CPUContext& cpu, uint32_t function,
                           uint32_t handle, uint32_t reason,
                           std::function<void(CPUContext&, uint32_t)> complete);
    // nxmpexit NWIIU_NX_EXIT_FAST (exit_fast.h): flag the current thread's newest sync batch (just started by the MP
    // step) as completable without the big gate. No-op with the word off.
    void mark_sync_fast();
    // nxmpexit: the OSExitThread sync return without the gate (exit_fast.h). False = nothing changed.
    bool exit_fast(CPUContext& cpu);
    void watch_movie_thread();
    bool return_from_callback();
    void clear_active_callback() {
        pending_callbacks_.clear();
        scheduled_threads_.fill(0);
        scheduler_slot_ = 0;
        callback_saved_context_.reset();
        active_callback_.reset();
        callback_thread_address_ = 0;
        borrowed_thread_.store(0, std::memory_order_relaxed);  // nxmpexit
        synchronous_callbacks_.clear();
        for (auto& t : threads_) t.sync_batches = nullptr;  // nxmpexit: cached map entries are gone
        sched_changed();
    }
    void block_current(uint32_t wait_object);
    void sleep_current_on(uint32_t wait_object, uint64_t delta_ticks);
    bool is_waiting_on(uint32_t thread_address, uint32_t wait_object) const;
    void exit_current(int32_t value);
    void block_thread(uint32_t thread_address, uint32_t wait_object);
    void wake_thread(uint32_t thread_address);
    void wake_waiters(uint32_t wait_object);
    bool release_rendezvous(uint32_t address, uint32_t arrivals);
    void sleep_current(uint64_t delta_ticks);
    void sleep_current_until(uint64_t wake_tick);
    void dump_threads(std::ostream& output) const;
    // Host threads running Cafe cores (NWIIU_HOST_THREADS); 0 = cooperative.
    uint32_t host_thread_count() const { return host_thread_count_; }
    // Called from HLE with its gate held. Other Cafe cores may run while asleep.
    void sleep_host_until(int64_t deadline_ns);
    // Host-thread mode: would OSYieldThread hand this core to another thread?
    bool yield_would_switch() const;
    // NWIIU_STARVE_GUARD_MS: quanta handed to a starved lower-priority thread.
    uint64_t starve_guard_grants() const { return starve_guard_grants_; }
    // nxslice (runtime/slice_inline.h), NWIIU_NX_SYNC_CB_INLINE / NWIIU_NX_RENDEZVOUS_SPIN, default off. Called
    // from a handler with the gate held, for the current thread:
    //   inline_after_return  after return_from_callback() returned true (the thread is ready again): true = it goes
    //                        on in this slice (the handler returns HleAction::resume).
    //   resume_or_reschedule the thread is still running and its context was replaced (a sync callback started, pc
    //                        set): resume when the round would pick it again, else reschedule (today's action).
    //   rendezvous_spin      after block_current on a rendezvous: true = released meanwhile and goes on (resume).
    bool inline_after_return();
    HleAction resume_or_reschedule();
    // nxsyncdirect NWIIU_NX_SYNC_DIRECT (slice_inline.h): true once after return_from_callback() kept a sync step
    // running on this thread (no enqueue): the handler returns HleAction::resume. Clears the flag.
    bool take_sync_direct();
    bool inline_after_rendezvous_release();
    bool rendezvous_spin(uint32_t missing_cores);
    // nxrdvdirect NWIIU_NX_RDV_DIRECT (slice_inline.h): the OSWaitRendezvous handler's action once the current thread
    // is blocked (incomplete; after a refused spin) or released the rendezvous (pc = lr already set). Does the
    // round in place and hands this worker to the picked thread: resume (the releaser itself goes on), reschedule
    // with a hand-off armed (the worker runs the picked thread's slice next, no round), or `fallback` (refused).
    HleAction rendezvous_direct(HleAction fallback);
    HleAction rendezvous_direct_impl(HleAction fallback);  // yoshirdv

    // nustate (savestate.h): the whole guest machine (memory, threads,
    // scheduler, every HLE object) at a run boundary. state_refusal() names
    // what blocks a save right now (empty = safe); state_io() then writes or
    // reads; loading ends with the host-side fix-ups (thread index, clocks).
    std::optional<std::string> state_refusal() const;
    void state_io(state::Archive& ar);
    // nustate2 (NWIIU_STATE_STREAM): the "memory" section read straight from a byte source
    // (the decompression stream) into guest pages; state_io then gets an archive with
    // memory_streamed() set, holding the rest.
    void state_load_memory(const std::function<void(void*, size_t)>& read);
    // Hash of the executable guest mappings + entry point (savestate.h layout key).
    std::string guest_layout() const;

private:
    enum class ThreadState { suspended, ready, running, waiting, moribund };
    struct SynchronousCallbacks;

    struct Thread {
        CPUContext cpu;
        uint32_t address;
        int32_t priority;
        ThreadState state;
        uint8_t affinity;
        uint32_t wait_object{};
        uint64_t enqueue_sequence{};
        uint64_t wake_tick{};
        bool sleeping{};
        uint8_t pinned_core{0xFF};
        // NWIIU_STARVE_GUARD_MS: guest time at which the thread last became
        // ready (set by enqueue).
        uint64_t ready_tick{};
        bool detached_at_exit{};
        // nxmutex: host-only (not saved), see note_thin_lock.
        std::array<uint32_t, kThinLockLog> thin_locks{};
        uint8_t thin_lock_n{};
        // nxmpexit: host-only (not saved). The thread's synchronous_callbacks_ entry (set by the thread itself once it
        // exists; never erased with the word on), and SYNC_DIRECT's last positive gated verdict: core_gen_ + core.
        std::vector<SynchronousCallbacks>* sync_batches{};
        uint64_t xf_gen{~uint64_t{0}};
        uint32_t xf_core{0xFFFFFFFFu};
        // nxround (round_fast.h): host-only. Deque position (the old scan's tie-break) and membership of ready_hint_.
        uint32_t order{};
        bool in_ready_hint{};
        uint32_t deallocator{};
        void state_io(state::Archive& ar) {
            ar.fields_named("cpu, address, priority, state, affinity, wait_object, enqueue_sequence, "
                            "wake_tick, sleeping, pinned_core, ready_tick, detached_at_exit",
                            cpu, address, priority, state, affinity, wait_object, enqueue_sequence,
                            wake_tick, sleeping, pinned_core, ready_tick, detached_at_exit);
            if (ar.version() >= 6) ar.io(deallocator);
            else if (ar.loading()) deallocator = 0;
        }
    };
    void finish_thread(Thread& target);
    // asa-gcctx (os_context_publish.h): the thread that just ran -> its guest OSContext (NWIIU_OSCONTEXT, default on).
    void publish_os_context(const Thread& t);
    void queue_deallocator(Thread& target);
    struct PendingCallback {
        uint32_t function;
        uint32_t argument;
        uint32_t owner_thread;
        uint64_t queued_ns{};
        std::array<uint32_t, 2> extra_arguments{};
        bool extra_arguments_set{};  // queue_callback_args: r4 / r5 from extra_arguments
        std::optional<uint32_t> r6_argument;  // queue_callback_args4
        CafeRuntime::AudioCallbackStage audio_stage{CafeRuntime::AudioCallbackStage::none};
        uint64_t audio_generation{};
        bool audio_callback_valid{true};
        uint8_t ax_frame_core{3};  // 0..2 request the dedicated AX worker
        uint64_t profile_start_instruction{};
        uint64_t profile_start_ns{};
    };
    struct CallbackCost {
        uint64_t calls{}, instructions{}, wall_ns{};
    };
    std::map<uint32_t, CallbackCost> callback_costs_;
    uint64_t callback_cost_report_ns_{};
    uint32_t callback_cost_reports_{};
    bool callback_cost_enabled_{};
    struct SynchronousCallbacks {
        CPUContext saved;
        CallQueue calls;  // nxmalloc: inline for 1-2 calls (was a std::deque)
        std::optional<uint32_t> second_argument;
        std::function<void(CPUContext&, uint32_t)> complete;
        uint8_t fast{};  // nxmpexit: started by the MP step, completion safe without the gate (mark_sync_fast)
    };


    Thread& thread(uint32_t address);
    const Thread& thread(uint32_t address) const;
    Thread* select_ready(uint32_t excluded_thread = 0);
    void enqueue(Thread& thread);
    void begin_callback(Thread& thread);
    void ensure_callback_return_address();
    void trace_movie_thread(const Thread& thread, const char* event);
    void begin_synchronous_callback(CPUContext& cpu,
                                    const SynchronousCallbacks& batch);
public:
    // nxreview24: a saved guest context back into the live one (sync / async callback returns, the next call of a
    // sync batch, EXIT_FAST). Keeps the live instruction count and the live per-dispatch host fields the executor
    // published for THIS host worker (cpu.import_tls, NWIIU_NX_TLS_CACHE; cpu.import_direct, --direct-imports):
    // the snapshot's copies belong to the dispatch it was taken in, possibly on another worker, and the lean loop /
    // a direct import may go on in place after the restore. Both are null with those words off (no change).
    // nxctxkeep NWIIU_NX_CTX_HOST_KEEP (ctx_host_keep.h): the six chain fields of the live dispatch are kept too.
    static void restore_guest_context(CPUContext& live, CPUContext saved) {
        if (const int keep = ctxkeep::mode(); keep == ctxkeep::kKeep) {
            saved.native_instruction_endpoint = live.native_instruction_endpoint;
            saved.native_executor = live.native_executor;
            saved.chain_endpoint = live.chain_endpoint;
            saved.chain_pages = live.chain_pages;
            saved.chain_pinned = live.chain_pinned;
            saved.leaf_jmp = live.leaf_jmp;
        } else if (keep == ctxkeep::kVerify) {
            ctxkeep::counters().restores.fetch_add(1, std::memory_order_relaxed);
            if (saved.native_instruction_endpoint != live.native_instruction_endpoint)
                ctxkeep::counters().stale.fetch_add(1, std::memory_order_relaxed);
        }
        const uint64_t instructions = live.instruction_count;
        void* const tls = live.import_tls;
        Executor* const direct = live.import_direct;
        live = std::move(saved);
        live.instruction_count = instructions;
        live.import_tls = tls;
        live.import_direct = direct;
    }
private:
    void wake_elapsed_sleepers();
    void fire_due_alarms();  // NWIIU_ALARM_FIRE
    bool wake_earliest_sleeper();
    ExecutionStop scheduler_stop(StopCategory category, const char* reason,
                                 uint64_t instruction_count) const;

    // Host-thread mode (machine_host_threads.cpp).
    struct HostThreads;
    // multicore: true when no host worker can be inside a slice (not started, or all parked at the run
    // boundary): the save-state safe point of the parallel scheduler.
    bool host_threads_parked() const;
    struct HostThreadsDeleter {
        void operator()(HostThreads* host) const;
    };
    ExecutionStop run_host_threads(uint64_t global_instruction_budget,
                                   uint64_t quantum);
    void host_worker(uint32_t worker);
    Thread* select_for_core(uint32_t core);
    // nxslice: select_for_core's pick; dry = no side effects (no callback begun, no starve grant counted), with
    // `self` counted as available (it is this worker's active thread). *borrow = a callback would be begun.
    Thread* pick_for_core(uint32_t core, const Thread* self, bool dry, bool* borrow, bool* starved_out);
    // nxround (round_fast.h): the pick over threads_ (kFast false, today's code) or over the ready hint.
    template <bool kFast>
    Thread* pick_impl(uint32_t core, const Thread* self, bool dry, bool& borrowed, bool& starved);
    void note_ready(Thread& t) {
        if (t.in_ready_hint || roundfast::fault_for_test().load(std::memory_order_relaxed) == 2) return;
        t.in_ready_hint = true;
        ready_hint_.push_back(&t);
    }
    void compact_ready_hint();
    void track_new_thread();   // after threads_.push_back: order + hint
    void reindex_threads();    // after a load: order, hint, sleeper floor
    bool higher_ready_may_take(uint32_t core, int32_t priority, bool fast);
    void note_sleep(uint64_t wake_tick) {
        if (roundskip::on()) skip_bump(7);  // yoshirounds: a new deadline may come before a snapshot's
        if (wake_tick < sleep_floor_ && roundfast::fault_for_test().load(std::memory_order_relaxed) != 3)
            sleep_floor_ = wake_tick;
    }
    // nxslice: the scheduler round in place for the current thread (state ready); true = it is running again.
    bool continue_inline(uint32_t kind);
    // nxslice / nxrdvdirect: the round's steps before its pick, in place (slice delta to the guest clock and the run
    // budget, pause / budget / terminal check, thread-dump request, sleepers, alarms). false = the round must run.
    bool round_prelude();
    static thread_local Thread* t_handoff_;      // nxrdvdirect: the thread the worker runs next without a round
    static thread_local bool t_handoff_ok_;      // nxrdvdirect: this worker allows hand-offs (no slice timers)
    static thread_local const Thread* t_handoff_from_;  // yoshirdv: the thread that handed over (late check)
    static thread_local uint64_t t_handoff_count_;      // yoshirdv: its instruction count at the hand-off
    static thread_local const std::vector<uint32_t>* t_worker_cores_;  // this host worker's Cafe cores
    static thread_local size_t* t_worker_next_core_;                    // and its rotation (host_worker locals)
    static thread_local uint32_t t_worker_index_;
    static thread_local bool t_last_return_sync_;                       // return_from_callback took the sync path
    static thread_local bool t_sync_direct_;                            // nxsyncdirect: ... and kept it running
    // nxsyncdirect: the current thread (running, on a host worker) may go on past a sync step with no round.
    bool sync_direct_ok();
    void notify_host_threads();
    // nxtimedpark mpq: kick every host worker without the gate (an ungated MP completion saw a blocked waiter).
    void offgate_kick_workers();
    // cooperative scheduler on a dedicated guest host thread while
    // the main thread renders (only when the renderer enabled async mode).
    struct CoopAsync;
    struct CoopAsyncDeleter {
        void operator()(CoopAsync* coop) const;
    };
    ExecutionStop run_coop_async(uint64_t global_instruction_budget,
                                 uint64_t quantum);
    static thread_local bool coop_guest_thread_;

    ExecutionImage& image_;
    CafeCoreinit coreinit_;
    CafeFilesystem filesystem_;
    CafeOlv olv_;
    CafeNfp nfp_;
    CafeZlib zlib_;
    CafeMisc misc_;
    GuestClockTie* clock_tie_{};
    bool idle_skip_jump_{};  // census: advance_idle_to called from IDLE_SKIP
    CafeRuntime cafe_runtime_;
    Executor executor_;
    NativeHookSession native_hooks_;
    std::deque<Thread> threads_;
    // nxround (round_fast.h), under the gate: every thread that may be ready (superset), and a lower bound of the
    // sleeping waiters' wake ticks (UINT64_MAX = none sleeps).
    std::vector<Thread*> ready_hint_;
    uint64_t sleep_floor_{0};
    friend struct RoundFastTestAccess;  // round_fast_test
    // Appends preserve addresses. Scheduling still uses deque order.
    std::unordered_map<uint32_t, Thread*> live_threads_;
    // Per host thread: in host-thread mode each host core thread runs its
    // own current Cafe thread. Cooperative mode only uses the main thread's.
    static thread_local Thread* current_;
    static thread_local uint64_t slice_start_instruction_count_;
    static thread_local uint32_t current_core_;
    static thread_local bool requeue_self_;
    uint32_t last_active_thread_{};
    uint32_t cross_core_wake_{};
    std::array<uint32_t, 3> scheduled_threads_{};
    std::array<uint32_t, 3> pinned_threads_{};
    uint8_t scheduler_slot_{};
    uint64_t enqueue_sequence_{};
    std::deque<PendingCallback> pending_callbacks_;
    std::optional<CPUContext> callback_saved_context_;
    std::optional<PendingCallback> active_callback_;
    uint32_t callback_thread_address_{};
    uint32_t callback_return_address_{};
    std::map<uint32_t, std::vector<SynchronousCallbacks>> synchronous_callbacks_;
    size_t borrowed_sync_depth_{};
    // nxmpexit (exit_fast.h): bumped under the gate by every change that can turn a SYNC_DIRECT verdict; the borrowed
    // thread's address mirrored for the ungated check; the current thread's batch vector (cached in Thread).
    // Per Cafe core: core_gen_ bumped by an enqueue of a thread eligible there with a priority that outranks the
    // watched one (the last thread whose positive verdict was cached on that core), by queued callbacks and by rare
    // global changes (priority / affinity / pin, a pinned thread blocking / suspended / ended). Watch fields: gate.
    std::array<std::atomic<uint64_t>, 3> core_gen_{};
    std::array<uint32_t, 3> watch_thread_{};
    std::array<int32_t, 3> watch_prio_{};
    std::atomic<uint32_t> borrowed_thread_{0};
    void sched_changed() {
        if (roundskip::on()) skip_bump(7);  // yoshirounds
        if (!exitfast::on()) return;
        for (auto& g : core_gen_) g.fetch_add(1, std::memory_order_release);
    }
    void sched_enqueued(const Thread& t);
    // yoshirounds NWIIU_NX_ROUND_SKIP (round_skip.h): per Cafe core, bumped under the gate by every change that can
    // turn a quantum-end round's pick on that core; a worker skips the round only when its core's value (and the
    // alarm generation) are the ones its last dispatch saw.
    std::array<std::atomic<uint64_t>, 3> skip_gen_{};
    // verify: the round checked against a verdict uses the verdict's guest time for its sleepers / alarms (one
    // interleaving: the round ran at that instant), so a sleeper / alarm coming due in between is not a mismatch.
    static thread_local bool t_skip_now_set_;
    static thread_local uint64_t t_skip_now_;
    void skip_bump(uint8_t cores) {
        for (uint32_t c = 0; c < 3; ++c)
            if ((cores >> c) & 1u) skip_gen_[c].fetch_add(1, std::memory_order_release);
    }
    struct SkipSnap {
        bool valid{};
        bool tied{};
        uint32_t core{};
        uint64_t gen{}, alarm_gen{}, deadline{};
    };
    // Under the gate, at a dispatch of `t` on `core` by a single-core worker.
    SkipSnap skip_snapshot(const Thread& t, uint32_t core);
    // Off the gate at a quantum end: true = the round is skipped (the slice's instructions are booked).
    bool skip_round(const SkipSnap& snap, uint64_t delta);
    // Under the gate: the same verdict without booking anything (verify).
    bool skip_verdict_gated(const SkipSnap& snap, uint64_t delta);
    void sched_pinned_changed(const Thread& t) {
        if (t.pinned_core < 3) sched_changed();
    }
    std::vector<SynchronousCallbacks>& current_sync_batches();
    void note_direct_verdict();  // under the gate, after a positive sync_direct_ok
    void exit_fast_disarm();
    std::set<uint32_t> watched_movie_threads_;
    uint32_t movie_thread_trace_count_{};
    uint32_t host_thread_count_{};
    bool ax_worker_{};
    bool os_context_publish_{true};  // asa-gcctx NWIIU_OSCONTEXT, read per Machine
    // NWIIU_STARVE_GUARD_MS (0 = off): see select_ready.
    uint64_t starve_guard_ticks_{};
    uint64_t starve_guard_grants_{};
    std::unique_ptr<HostThreads, HostThreadsDeleter> host_;
    std::unique_ptr<CoopAsync, CoopAsyncDeleter> coop_async_;
};
} // namespace nwii::runtime
