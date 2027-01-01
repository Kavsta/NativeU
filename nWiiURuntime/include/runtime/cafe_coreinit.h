#pragma once

#include "runtime/cafe_tls.h"
#include "runtime/cafe_vmem.h"

#include "runtime/state_archive.h"

#include "runtime/cafe_abi.h"
#include "runtime/dynamic_rpl.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/heap_chunks.h"
#include "runtime/legacy_si.h"
#include "runtime/mutex_thin.h"
#include "runtime/round_skip.h"
#include "runtime/task_wait.h"
#include "runtime/suspend_wait.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <optional>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {
class CafeRuntime;
struct CafeLocale;
class Machine;
struct TaskRow;

// asa: the providers for dynamic RPL data imports of system modules: the RPX's data-import slots
// (ExecutionImage::data_imports). Function imports of system modules stay HLE imports.
RplProviderMap system_data_providers(const ExecutionImage& image);
// NWIIU_CAFE_LIBS: an absolute directory as given; a relative one (a title profile row, e.g. "code")
// is taken from the title folder (the parent of content/).
std::filesystem::path resolve_cafe_libs(const std::filesystem::path& value,
                                        const std::filesystem::path& content_root);
// Links every *.rpl of `directory` (sorted by name, fixed layout from 0x04000000) against the
// program image, without touching guest memory: what mount_cafe_libs maps, and what the companion
// generator (nWiiUCompanion) predicts at build time. Deterministic for the same files and RPX.
std::vector<RplLinkedModule> link_cafe_libs(const std::filesystem::path& directory,
                                            const ExecutionImage& image);

class CafeCoreinit {
public:
    // pmcpu: incremental expanded-heap mirroring (default on;
    // NWIIU_HEAP_MIRROR_FULL=1 or this setter restores the full rewrite).
    static void set_incremental_mirror(bool on);
    // pmspeed3: NWIIU_HEAP_MIRROR_DELTA=1 rewrites only the block headers an
    // alloc/free/resize touched (default off); -1 follows the env var.
    static void set_delta_mirror(int mode);
    // heapscan NWIIU_HEAP_FAST=1 (default off): cheaper expanded-heap
    // alloc / free / resize with identical results (addresses, guest block
    // headers, free-list order); -1 follows the env var.
    static void set_heap_fast(int mode);
    // hitch2 NWIIU_HEAP_FREE_FAST: single-search free path (-1 follows the env var).
    static void set_heap_free_fast(int mode);
    // pm22 NWIIU_HEAP_MIRROR_DEFER (default off; needs NWIIU_HEAP_FAST and the
    // delta mirror): during a run of frees on one heap the free-block headers
    // are written once at the end of the run instead of after every free.
    // 1 = on; 2 = on + check (pending ranges must lie inside free blocks);
    // 3 = check + poison the pending free headers until the flush (diagnostic).
    // -1 follows the env var.
    static void set_heap_mirror_defer(int mode);
    struct DeferStats {
        uint64_t frees{};       // frees taken by the deferred path
        uint64_t flushes{};     // flushes that wrote a non-empty pending set
        uint64_t absorbed{};    // write-on-absorb header writes
        uint64_t violations{};  // check mode: pending range outside a free block
        uint64_t poisoned{};    // poison mode: headers poisoned until the flush
        uint64_t max_run{};     // longest run of deferred frees
    };
    static DeferStats heap_mirror_defer_stats();

    explicit CafeCoreinit(
        ExecutionImage& image,
        std::optional<std::filesystem::path> shared_font = std::nullopt);
    CafeCoreinit(const CafeCoreinit&) = delete;
    CafeCoreinit& operator=(const CafeCoreinit&) = delete;
    CafeCoreinit(CafeCoreinit&&) = delete;
    CafeCoreinit& operator=(CafeCoreinit&&) = delete;

    void attach_machine(Machine& machine);
    // Allocate from the default heap as coreinit-internal code does: through
    // the title's MEMAllocFromDefaultHeapEx replacement when it installed one
    // (a guest call; returns reschedule with pc = lr), else from the built-in
    // MEM2 heap (done runs at once; returns return_to_lr).
    HleAction allocate_default_heap(
        CPUContext& cpu, uint32_t size, int32_t alignment,
        std::function<void(CPUContext&, uint32_t)> done);
    // asa: a retired thread's TLS block is reused by the next new thread.
    void release_thread_tls(uint32_t thread) { tls_blocks_.release(thread); }
    // Save states do not carry the TLS blocks / virtual memory window yet.
    bool state_unsupported() const { return tls_blocks_.slots() != 0 || virt_memory_.in_use(); }
    // Returns guest function bindings by import slot for dispatch setup.
    std::map<uint32_t, uint32_t> mount_cafe_libs(const std::filesystem::path& directory);
    HleAction release_cafe_library(CPUContext& cpu);
    void register_handlers(CafeRuntime& runtime, CafeLocale locale);
    // tphd-hle: non-blocking OSSendMessage from the host (FS async results).
    // False when the queue is full. Faults on a queue that was never inited.
    bool post_message(uint32_t queue, uint32_t message, uint32_t pc);

    // nxpark (runtime/yield_park.h event mode, runtime/suspend_wait.h). A guest event that may end a parked
    // poll; `thread` != 0: that thread's suspend / run state may have changed (also wakes OSIsThreadSuspended
    // waiters on it). Called with the HLE gate held.
    void park_event(uint32_t thread);
    // Shutdown: wake every parked poller (yield park + suspend wait); nothing parks afterwards.
    void park_release_all();
    // OSIsThreadSuspended(target) answered `suspended` (already in r3): true = the caller was parked
    // (pc = lr, the HLE reschedules). Always false with NWIIU_SUSPEND_WAIT off.
    bool suspend_wait_poll(CPUContext& cpu, uint32_t target, bool suspended);
    // NWIIU_YIELD_PARK_EVENT or NWIIU_SUSPEND_WAIT set (read at handler registration).
    static bool park_events_wanted();
    // The process-wide NWIIU_SUSPEND_WAIT policy (null = off; read once per process, like NWIIU_YIELD_PARK).
    static SuspendWait* suspend_wait();

    void install_base_heaps(uint32_t mem1, uint32_t fg, uint32_t mem2) {
        mem1_base_ = mem1;
        fg_base_ = fg;
        mem2_base_ = mem2;
    }
    uint32_t base_heap(uint32_t type, uint32_t pc = 0) const;
    uint32_t create_expanded_heap(uint32_t base, uint32_t size,
                                  uint32_t flags, uint32_t pc);
    uint32_t destroy_expanded_heap(uint32_t handle, uint32_t pc);
    uint32_t create_frame_heap(uint32_t base, uint32_t size, uint32_t flags,
                               uint32_t pc);
    uint32_t destroy_frame_heap(uint32_t handle, uint32_t pc);
    uint32_t create_unit_heap(uint32_t base, uint32_t size,
                              uint32_t block_size, uint32_t alignment,
                              uint32_t flags, uint32_t pc);
    uint32_t destroy_unit_heap(uint32_t handle, uint32_t pc);
    uint32_t allocate_unit(uint32_t handle, uint32_t pc);
    void free_unit(uint32_t handle, uint32_t address, uint32_t pc);
    uint32_t unit_free_count(uint32_t handle, uint32_t pc) const;
uint32_t init_block_heap(uint32_t handle, uint32_t start, uint32_t end,
                         uint32_t tracking, uint32_t tracking_size,
                         uint32_t flags, uint32_t pc);
int32_t add_block_heap_tracking(uint32_t handle, uint32_t tracking,
                                uint32_t tracking_size, uint32_t pc);
uint32_t allocate_block(uint32_t handle, uint32_t size,
                        int32_t alignment, uint32_t pc);
void free_block(uint32_t handle, uint32_t address, uint32_t pc);
uint32_t block_allocatable(uint32_t handle, int32_t alignment,
                           uint32_t pc) const;
    uint32_t allocate_frame(uint32_t handle, uint32_t size,
                            int32_t alignment, uint32_t pc);
    uint32_t frame_allocatable(uint32_t handle, int32_t alignment,
                               uint32_t pc) const;
    uint32_t allocate_expanded(uint32_t handle, uint32_t size,
                               int32_t alignment, uint32_t pc);
    void free_expanded(uint32_t handle, uint32_t address, uint32_t pc);
    // MEMResizeForMBlockExpHeap; returns the resulting block size, 0 on failure.
    uint32_t resize_expanded(uint32_t handle, uint32_t address,
                             uint32_t new_size, uint32_t pc);
    uint32_t expanded_allocatable(uint32_t handle, int32_t alignment,
                                  uint32_t pc) const;
    uint32_t expanded_total_free(uint32_t handle, uint32_t pc) const;
    // pm22: writes every expanded heap's deferred free-block headers now
    // (no-op when nothing is pending). Heap entry points do this themselves.
    void flush_deferred_heap_mirrors(uint32_t pc);

    void init_mutex(uint32_t address, uint32_t pc);
    // nxtaskwait (runtime/task_wait.h): the trampoline HLEs of TaskWait /
    // TaskSignal rows. task_wait_park parks the current thread while the row's
    // idle words read 0 (re-checked after every wake); task_signal wakes the
    // row's key and hands the hooked block back to the guest code.
    HleAction task_wait_park(CPUContext& cpu, const TaskRow& row);
    HleAction task_signal(CPUContext& cpu, const TaskRow& row);
    // Wakes every parked worker (shutdown). They re-check and park again
    // unless their idle words changed.
    void task_wait_release_all();
    const taskwait::Registry::Stats& task_wait_stats() const { return task_wait_.stats(); }
void init_fast_mutex(uint32_t address, uint32_t name, uint32_t pc);
    void initialize_thread(uint32_t address, uint16_t id, int32_t priority,
                           uint32_t stack_start, uint32_t stack_end);
    void set_thread_state(uint32_t address, uint8_t state);

    // tphd NWIIU_ALARM_FIRE=1 (default off): OSSetAlarm / OSSetPeriodicAlarm
    // arm a host-side timer; the scheduler queues the callback (r3 = alarm)
    // once guest time reaches it. Off, alarms are stored but never fire (the
    // state Color Splash and WWHD were brought up with).
    static bool alarm_fire_enabled();
    struct DueAlarm {
        uint32_t callback;
        uint32_t alarm;
    };
    std::vector<DueAlarm> take_due_alarms(uint64_t now);
    std::optional<uint64_t> next_alarm_tick() const;
    size_t armed_alarm_count() const { return armed_alarms_.size(); }

    // zshaders2 NWIIU_EVENT_LENIENT=1 (default off, read per instance):
    // OSWaitEvent / OSWaitEventWithTimeout / OSSignalEvent(All) /
    // OSResetEvent on an event without the 'eVnT' tag (never initialised,
    // or its tag overwritten by the game) behave like Cemu, whose coreinit
    // only asserts the tag in debug builds: the value / mode words are read
    // from guest memory (mode other than 1 = manual reset), so a poll with
    // timeout 0 on a cleared event returns FALSE, a signal sets the value.
    // Off, such an event is a guest fault ("invalid event"), as before.
    bool event_lenient() const { return event_lenient_; }
    // tpnfp NWIIU_WAIT_TIMEOUT_ABI (default ON, read per instance; =0 restores
    // the old read): a 64-bit argument that follows one 32-bit argument is
    // passed in r5:r6 (EABI odd-register pair; r4 is skipped), so
    // OSWaitEventWithTimeout's OSTime and OSSwapAtomic64's value come from
    // r5:r6. The old read took r4:r5: callers leave r4 as scratch, so a
    // timeout-0 poll (the SDK's try-wait wrapper: r5 = r6 = 0) became a wait
    // of (r4 << 32) ticks whenever r4 was not 0.
    bool wait_timeout_abi() const { return pair_abi_; }
    // OSInitEvent(event, value, mode): the guest fields + fresh host waiter
    // bookkeeping (also used by nn_nfp's SetActivateEvent / SetDeactivateEvent).
    void init_event(uint32_t event, uint32_t value, uint32_t mode,
                    uint32_t pc);
    uint64_t lenient_event_uses() const { return lenient_event_uses_; }

    uint32_t main_thread_address() const { return abi::kMainThread; }
    // nxmpexit: relaxed atomic access (same code on arm64 / x86-64): the MP task completion reads the clock without
    // the gate (exit_fast.h); writers still advance it under the gate only.
    uint64_t ticks() const { return std::atomic_ref<uint64_t>(const_cast<uint64_t&>(ticks_)).load(std::memory_order_relaxed); }
    void advance_ticks(uint64_t delta) {
        if (roundskip::on()) {  // yoshirounds: a skipped round books its slice without the gate
            std::atomic_ref<uint64_t>(ticks_).fetch_add(delta, std::memory_order_relaxed);
            return;
        }
        std::atomic_ref<uint64_t>(ticks_).store(ticks() + delta, std::memory_order_relaxed);
    }
    // yoshirounds NWIIU_NX_ROUND_SKIP (round_skip.h): bumped by arm_alarm; the alarm check tick is a lower bound of
    // every armed alarm (take_due_alarms does nothing below it). Gate for the tick, any thread for the generation.
    uint64_t alarm_gen() const { return alarm_gen_.load(std::memory_order_acquire); }
    uint64_t alarm_check_tick() const { return alarm_check_tick_; }
    bool home_button_menu_enabled() const {
        return home_button_menu_enabled_;
    }

    friend struct CafeCoreinitTestAccess;

    // nxmutex NWIIU_NX_MUTEX_THIN (runtime/mutex_thin.h): the fast path of one thin import, no gate held.
    // True = handled (return through lr); false = nothing changed, call the gated handler.
    bool thin_fast(uint8_t kind, CPUContext& cpu);
    bool thin_enabled() const { return thin_ != nullptr; }
    // Tests: the thin word of a mutex (mutexthin::kSlow when it has none).
    uint64_t thin_word(uint32_t address) const;
    // Gate held: publishes every claimed mutex (end of each gated mutex handler).
    void thin_flush();

    // nustate (savestate.h): every coreinit object (heaps, sync objects,
    // alarms, OSTime base, dynload, exception callbacks).
    void state_io(state::Archive& ar);

private:
    struct FrameHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        uint32_t head;
        uint32_t tail;
        uint32_t flags;
    };

    struct FreeBlock {
        uint32_t address;
        uint32_t size;
    };

    struct ExpandedAllocation {
        uint32_t raw_address;
        uint32_t raw_size;
        uint32_t size;
        bool from_end;
    };

    // heapscan NWIIU_HEAP_FAST: the same free list (address order) and
    // allocation set (result address order) in chunked containers.
    struct UsedRec {
        uint32_t key;  // result address
        ExpandedAllocation a;
    };
    struct FreeTraits {
        static uint32_t key(const FreeBlock& b) { return b.address; }
        static uint32_t size(const FreeBlock& b) { return b.size; }
    };
    struct UsedTraits {
        static uint32_t key(const UsedRec& r) { return r.key; }
        static uint32_t size(const UsedRec&) { return 0; }
    };
    using FastFree = SortedChunks<FreeBlock, FreeTraits, true>;
    using FastUsed = SortedChunks<UsedRec, UsedTraits, false, 64>;
    struct FastLists {
        FastFree free;
        FastUsed used;
        NWII_STATE_FIELDS(free, used)
    };

    struct ExpandedHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        std::vector<FreeBlock> free;
        std::map<uint32_t, ExpandedAllocation> allocated;
        uint32_t flags;
        bool mirror_blocks;
        // Last block header written to guest memory per block address
        // (pmcpu: lets mirror_expanded skip unchanged blocks).
        struct MirrorRec {
            uint32_t attribs, data_size, prev, next;
            uint16_t tag;
            uint32_t generation;
            bool operator==(const MirrorRec& o) const {
                return attribs == o.attribs && data_size == o.data_size &&
                       prev == o.prev && next == o.next && tag == o.tag;
            }
        };
        mutable std::unordered_map<uint32_t, MirrorRec> mirror_shadow{};
        mutable uint32_t mirror_generation{0};
        // pmspeed3 delta mirror: block addresses whose header may have changed
        // since the last mirror, and whether a full mirror primed the shadow.
        mutable std::vector<uint32_t> mirror_dirty{};
        mutable bool mirror_primed{false};
        // heapscan: set when the heap was created with NWIIU_HEAP_FAST; then
        // `free` / `allocated` stay empty and these lists hold the state.
        std::shared_ptr<FastLists> fast{};
        // pm22 NWIIU_HEAP_MIRROR_DEFER, state of the current run of frees:
        // free-list header addresses whose guest header may be stale (the
        // reference's free-list dirty marks; not kept once the run switches
        // to `defer_walk`, where the flush walks the whole free list),
        // addresses that stopped being block starts (their shadow entry is
        // dropped at the flush), the swap the run started in, its length,
        // and the last list head/tail values written to the heap handle.
        mutable std::vector<uint32_t> defer_pending{};
        mutable std::vector<uint32_t> defer_dead{};
        mutable bool defer_walk{false};
        mutable uint32_t defer_swap{};
        mutable uint32_t defer_run{};
        mutable std::array<uint32_t, 4> lists_written{};
        mutable bool lists_valid{false};
        NWII_STATE_FIELDS(handle, start, end, free, allocated, flags, mirror_blocks,
                          mirror_shadow, mirror_generation, mirror_dirty, mirror_primed,
                          fast, defer_pending, defer_dead, defer_walk, defer_swap,
                          defer_run, lists_written, lists_valid)
    };
    struct UnitHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        uint32_t block_size;
        uint32_t free_head;
        uint32_t flags;
        std::map<uint32_t, bool> allocated;
        NWII_STATE_FIELDS(handle, start, end, block_size, free_head, flags, allocated)
    };
    struct BlockHeap {
        uint32_t handle;
        uint32_t start;
        uint32_t end;
        uint32_t flags;
    };
struct DynloadNotifyCallback {
    uint32_t callback;
    uint32_t user_context;
};
    struct MutexWaiter {
        uint32_t thread;
        int32_t priority;
        uint64_t sequence;
    };

    struct MutexState {
        uint32_t owner{};
        uint32_t recursion{};
        uint32_t granted{};
        std::vector<MutexWaiter> waiters;
        NWII_STATE_FIELDS(owner, recursion, granted, waiters)
    };
struct FastMutexState {
    uint32_t owner{};
    uint32_t recursion{};
    uint32_t granted{};
    std::vector<MutexWaiter> waiters;
    NWII_STATE_FIELDS(owner, recursion, granted, waiters)
};
    struct MessageQueueState {
        // ponytail: ring first/used/size live only in the guest-mirrored
        // OSMessageQueue fields; host state is the waiter bookkeeping.
        std::vector<MutexWaiter> send_waiters;
        std::vector<MutexWaiter> recv_waiters;
        NWII_STATE_FIELDS(send_waiters, recv_waiters)
    };

    // A repeated successful wait can be part of a tight producer/consumer
    // poll. A hint to end a cooperative slice never consumes a manual signal.
    struct ManualEventPoll {
        uint32_t thread{}, caller{};
        uint64_t last{};
        unsigned hits{};

        bool observe(uint32_t id, uint32_t lr, uint64_t now) {
            if (thread != id || caller != lr || now <= last || now - last > 128)
                hits = 0;
            thread = id;
            caller = lr;
            last = now;
            if (++hits < 8) return false;
            hits = 0;
            return true;
        }
    };

    struct EventState {
        std::vector<MutexWaiter> waiters;
        std::vector<uint32_t> granted;
        std::map<uint32_t, uint64_t> timed_wait_deadlines;
        ManualEventPoll poll{};
        NWII_STATE_FIELDS(waiters, granted, timed_wait_deadlines)
    };

    // heapscan: the public expanded-heap entry points wrap these with the
    // NWIIU_HEAP_OPLOG diagnostic (off: one cached pointer test).
    uint32_t create_expanded_heap_impl(uint32_t base, uint32_t size,
                                       uint32_t flags, uint32_t pc);
    uint32_t destroy_expanded_heap_impl(uint32_t handle, uint32_t pc);
    uint32_t allocate_expanded_impl(uint32_t handle, uint32_t size,
                                    int32_t alignment, uint32_t pc);
    void free_expanded_impl(uint32_t handle, uint32_t address, uint32_t pc);
    uint32_t resize_expanded_impl(uint32_t handle, uint32_t address,
                                  uint32_t new_size, uint32_t pc);
    uint32_t last_alloc_steps_{};
    uint32_t allocate_expanded_fast(ExpandedHeap& heap, uint32_t handle,
                                    uint32_t size, int32_t alignment,
                                    uint32_t magnitude, uint32_t header,
                                    uint32_t minimum_split, uint32_t pc);
    void free_expanded_fast(ExpandedHeap& heap, uint32_t address, uint32_t pc);
    uint32_t resize_expanded_fast(ExpandedHeap& heap, uint32_t address,
                                  uint32_t new_size, uint32_t pc);
    void mirror_expanded_fast(const ExpandedHeap& heap, uint32_t pc);
    void mirror_block_fast(const ExpandedHeap& heap, uint32_t block,
                           const ExpandedHeap::MirrorRec& rec, uint32_t pc);
    // pm22 NWIIU_HEAP_MIRROR_DEFER
    void free_expanded_defer(ExpandedHeap& heap, uint32_t address,
                             uint32_t pc, int mode);
    void flush_deferred_mirror(const ExpandedHeap& heap, uint32_t pc);
    void write_lists_fast(const ExpandedHeap& heap, uint32_t pc, bool cached);
    [[noreturn]] void fault(const char* reason, uint32_t address,
                            uint32_t width, uint32_t pc,
                            MemoryAccess access = MemoryAccess::read) const;
    static uint32_t alignment_magnitude(int32_t alignment, uint32_t pc,
                                        uint32_t address);
    static uint32_t align_up(uint32_t value, uint32_t alignment,
                             uint32_t pc, uint32_t address);
    static uint32_t align_down(uint32_t value, uint32_t alignment);
    void validate_range(uint32_t address, uint32_t size, uint32_t pc,
                        MemoryAccess access) const;
    bool& interrupt_state(uint32_t pc);
    FrameHeap& frame_heap(uint32_t handle, uint32_t pc);
    const FrameHeap& frame_heap(uint32_t handle, uint32_t pc) const;
    ExpandedHeap& expanded_heap(uint32_t handle, uint32_t pc);
    const ExpandedHeap& expanded_heap(uint32_t handle, uint32_t pc) const;
    MutexState& mutex(uint32_t address, uint32_t pc);
FastMutexState& fast_mutex(uint32_t address, uint32_t pc);  // caller holds fm_spin_
void init_fast_mutex_locked(uint32_t address, uint32_t name, uint32_t pc);
void mirror_fast_mutex(uint32_t address, const FastMutexState& state,
                       uint32_t pc);
HleAction lock_fast_mutex(uint32_t address, CPUContext& cpu);
HleAction unlock_fast_mutex(uint32_t address, CPUContext& cpu);
    void mirror_frame(const FrameHeap& heap);
    void mirror_expanded(const ExpandedHeap& heap, uint32_t pc);
    void mirror_block(const ExpandedHeap& heap, uint32_t block,
                      const ExpandedHeap::MirrorRec& rec, uint32_t pc);
    void mirror_mutex(uint32_t address, const MutexState& state, uint32_t pc);
    HleAction lock_mutex(uint32_t address, CPUContext& cpu);
    void yield_park_wake(uint32_t mutex_address);
    void task_wait_wake(uint32_t key, bool unlock);  // unlock of `key` / TaskSignal
    HleAction unlock_mutex(uint32_t address, CPUContext& cpu);
    HleAction try_lock_mutex(uint32_t address, CPUContext& cpu);
    uint32_t pointer_to_mutex(CPUContext& cpu, GuestMemory& memory) const;
    MessageQueueState& message_queue(uint32_t address, uint32_t pc);
    void mirror_thread_queue(uint32_t base, uint32_t head_offset,
                             const std::vector<MutexWaiter>& waiters,
                             uint32_t pc);
    HleAction send_message(CPUContext& cpu);
    HleAction receive_message(CPUContext& cpu);
    EventState& event(uint32_t address, uint32_t pc, uint32_t lr = 0);
    // 0 = manual, 1 = auto reset; any other value faults unless lenient
    // (then manual, as Cemu's `mode == AUTO ? ... : manual`).
    uint32_t event_mode(uint32_t address, uint32_t pc) const;
    HleAction wait_event(CPUContext& cpu);
    HleAction wait_event_with_timeout(CPUContext& cpu);
    // The 64-bit argument whose EABI pair starts at r<first> (odd), or the
    // legacy pair one register lower with NWIIU_WAIT_TIMEOUT_ABI=0.
    uint64_t pair_argument(const CPUContext& cpu, uint32_t first) const;
    uint64_t wait_timeout_argument(const CPUContext& cpu) const;
    HleAction signal_event(CPUContext& cpu, bool all);
    static bool waiter_before(const MutexWaiter& left,
                              const MutexWaiter& right);

    ExecutionImage& image_;
    GuestMemory& memory_;
    Machine* machine_{};
    // __tls_get_addr blocks of the RPX's TLS template (cafe_tls.h).
    TlsBlocks tls_blocks_{kTlsArea, kTlsAreaSize};
    // OSAllocVirtAddr / OSMapMemory window (cafe_vmem.h).
    VirtMemory virt_memory_;
    taskwait::Registry task_wait_;
    // pmstall NWIIU_HOT_IMPORT (hot_imports.h): fast_mutexes_ and task_wait_'s registry are guarded by this spin
    // (as well as the HLE gate), so OSFastMutex_Lock / _Unlock may run gate-free when uncontended.
    TinySpin fm_spin_;
    CafeRuntime* hot_runtime_ = nullptr;
public:
    // Gate-free fast paths (true = completed, false = declined, nothing touched). Tests call them directly.
    bool hot_fast_lock(CPUContext& cpu);
    bool hot_fast_unlock(CPUContext& cpu);
    bool hot_copy(CPUContext& cpu, GuestMemory& memory);
private:
    std::map<uint32_t, FrameHeap> frame_heaps_;
    uint32_t mem1_base_{abi::kMem1Heap};
    uint32_t fg_base_{abi::kFgHeap};
    uint32_t mem2_base_{image_.mem2_heap_base};
    std::map<uint32_t, ExpandedHeap> expanded_heaps_;
    std::map<uint32_t, UnitHeap> unit_heaps_;
std::map<uint32_t, BlockHeap> block_heaps_;
    std::map<uint32_t, MutexState> mutexes_;
    // nxmutex: thin words (null = word off); claimed = mutexes whose word has S set and whose MutexState is
    // the truth (published again by thin_flush).
    std::unique_ptr<mutexthin::Table> thin_;
    std::vector<uint32_t> thin_claimed_;
    struct ThinRegistration {
        CafeCoreinit* self{};
        ThinRegistration() = default;
        ThinRegistration(const ThinRegistration&) = delete;
        ThinRegistration& operator=(const ThinRegistration&) = delete;
        ~ThinRegistration() {
            if (self == nullptr) return;
            CafeCoreinit* expected = self;
            mutexthin::registry().active.compare_exchange_strong(expected, nullptr);
            mutexthin::registry().live.fetch_sub(1);
        }
    } thin_registration_;
    void thin_claim(uint32_t address, MutexState& state);
    void thin_publish(uint32_t address, std::atomic<uint64_t>& word, const MutexState& state);
    void thin_pin(uint32_t address);
    bool thin_pinned(uint32_t address) const;
    void thin_merge_park_log(uint32_t thread);
    void thin_save_sync();
    void thin_rebuild();
std::map<uint32_t, FastMutexState> fast_mutexes_;
    std::map<uint32_t, MessageQueueState> message_queues_;
    struct ArmedAlarm {
        uint64_t next{};
        uint64_t period{};
        uint32_t callback{};
    };
    std::map<uint32_t, ArmedAlarm> armed_alarms_;
    // Lower bound only. Cancelling or postponing an alarm can cause one
    // early scan. next_alarm_tick() still returns the exact idle deadline.
    uint64_t alarm_check_tick_{UINT64_MAX};
    std::atomic<uint64_t> alarm_gen_{0};  // yoshirounds (round_skip.h)
    // tphd-render NWIIU_SI_MODEL: legacy GameCube SI registers (interface 6)
    legacy_si::SiModel si_;
    void arm_alarm(uint32_t alarm, uint64_t next, uint64_t period,
                   uint32_t callback);
    std::vector<uint8_t> shared_font_;
    uint32_t dynload_alloc_{};
    uint32_t dynload_free_{};
    struct CafeLibrary {
        std::string name;
        uint32_t entry{};
        RplExports exports;
        uint32_t references{};
        bool calling_entry{};
        NWII_STATE_FIELDS(name, entry, exports, references, calling_entry)
    };
    std::map<uint32_t, CafeLibrary> cafe_libraries_;
    std::optional<HleAction> acquire_cafe_library(CPUContext& cpu);
    std::optional<HleAction> find_cafe_library_export(CPUContext& cpu);
std::vector<DynloadNotifyCallback> dynload_notify_callbacks_;
    uint32_t shared_font_address_{};
    bool overlay_arena_enabled_ = false;
    using ExceptionCallbacks = std::array<std::array<uint32_t, 3>, 15>;
    ExceptionCallbacks global_exception_callbacks_{};
    std::unordered_map<uint32_t, ExceptionCallbacks> thread_exception_callbacks_;
    uint16_t next_thread_id_{2};
    alignas(8) uint64_t ticks_{};
    std::map<uint32_t, EventState> events_;
    bool event_lenient_{};
    bool event_poll_yield_{};
    bool pair_abi_{true};
    uint64_t lenient_event_uses_{};
    // tphd-hle (cafe_coreinit_extra.cpp): semaphores, condition variables,
    // thread sleep queues, locked cache, calendar time and thread control.
    struct SemaphoreState {
        std::vector<MutexWaiter> waiters;
        NWII_STATE_FIELDS(waiters)
    };
    struct CondRelock {
        uint32_t mutex{};
        uint32_t recursion{};
        bool signaled{};
    };
    struct CondState {
        std::vector<MutexWaiter> waiters;
        std::map<uint32_t, CondRelock> relock;  // by waiting thread
        NWII_STATE_FIELDS(waiters, relock)
    };
    struct SleepQueueState {
        std::vector<uint32_t> sleepers;
        std::vector<uint32_t> woken;
        NWII_STATE_FIELDS(sleepers, woken)
    };
    void register_extra_handlers(CafeRuntime& runtime);
    // cafe_coreinit_mp.cpp: MP task queues (MPInitTaskQ, MPRunTasksFromTaskQ...).
    void register_mp_handlers(CafeRuntime& runtime);
    // nxtimedpark mpq (timed_park.h): gated wake of waiters an ungated completion could not wake.
    std::function<void()> mpq_drain_;

public:
    void mpq_drain() {
        if (mpq_drain_) mpq_drain_();
    }

private:
    std::shared_ptr<void> mp_step_keepalive_;
    // yoshigate NWIIU_NX_MP_UNGATED (mp_ungated.h): the MP fast handlers' closures (fast bindings hold raw pointers).
    std::shared_ptr<void> mp_fast_keepalive_;
    // Data-import slots of the default-heap function pointers
    // (MEMAllocFromDefaultHeapEx, MEMFreeToDefaultHeap). A title may replace
    // them with its own allocator; coreinit-internal allocations then go
    // through the replacement (Cemu _weak_MEMAllocFromDefaultHeapEx).
    uint32_t default_alloc_slot_{};
    uint32_t default_free_slot_{};
    std::set<uint32_t> ghs_guest_heap_mutexes_;
    // Returns the guest function installed in a default-heap slot, or 0
    // while the slot still points at the built-in HLE import.
    uint32_t default_heap_hook(uint32_t slot) const;
    void init_message_queue(uint32_t queue, uint32_t buffer, uint32_t count,
                            uint32_t name, uint32_t pc);
    HleAction wait_semaphore(CPUContext& cpu);
    HleAction signal_semaphore(CPUContext& cpu);
    HleAction wait_cond(CPUContext& cpu);
    HleAction signal_cond(CPUContext& cpu);
    HleAction sleep_thread(CPUContext& cpu);
    HleAction wakeup_thread(CPUContext& cpu);
    std::map<uint32_t, SemaphoreState> semaphores_;
    std::map<uint32_t, CondState> conds_;
    std::map<uint32_t, SleepQueueState> sleep_queues_;
    struct LockedCache {
        std::array<uint8_t, 32> units{};
        bool mapped{}, dma{};
    };
    std::array<LockedCache, 3> locked_cache_{};
    uint64_t wait_sequence_{};
    bool home_button_menu_enabled_{true};
    bool dim_enabled_{true};
    // ponytail: models the mask only; dispatch pending IRQs when devices emit
    // guest interrupts.
    std::array<bool, 3> interrupts_enabled_{true, true, true};
};
} // namespace nwii::runtime
