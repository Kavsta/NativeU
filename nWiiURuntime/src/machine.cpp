#include "runtime/rdv_ring.h"
#include "runtime/savestate.h"
#include "runtime/code_patch.h"
#include "runtime/frame_timeline.h"
#include "runtime/swhd_cpu.h"
#include "runtime/machine.h"
#include "runtime/os_context_publish.h"
#include "runtime/companion_blocks.h"
#include "runtime/audio_pace.h"  // nxaudiodirect: adapt_stats (skipped_cb)
#include "runtime/slice_inline.h"
#include "runtime/slice_probe.h"
#include "runtime/guest_cores_policy.h"
#include "runtime/host_notify.h"
#include "runtime/guest_cores.h"
#include "runtime/cafe_turn_budget.h"
#include "runtime/cafe_cores.h"
#include "runtime/frame_cost.h"
#include "runtime/idle_census.h"
#include "runtime/idle_skip.h"
#include "runtime/env_cache.h"
#include "runtime/nx_malloc_mode.h"
#include "runtime/sched_phase.h"
#include "runtime/cb_ungated.h"
#include "runtime/startup_trace.h"
#include "runtime/thread_dump_request.h"
#include "runtime/mp_census.h"
#include <map>

#include <algorithm>
#include <unordered_map>
#include <string_view>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <atomic>
#include <cstring>
#include <chrono>
#include <iostream>
#include <sstream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace nwii::runtime {

thread_local Machine::Thread* Machine::current_ = nullptr;
thread_local uint64_t Machine::slice_start_instruction_count_ = 0;
thread_local uint32_t Machine::current_core_ = 0;
thread_local bool Machine::t_skip_now_set_ = false;  // yoshirounds verify
thread_local uint64_t Machine::t_skip_now_ = 0;
thread_local bool Machine::requeue_self_ = false;
thread_local const std::vector<uint32_t>* Machine::t_worker_cores_ = nullptr;  // nxslice
thread_local size_t* Machine::t_worker_next_core_ = nullptr;
thread_local uint32_t Machine::t_worker_index_ = 0;
thread_local bool Machine::t_last_return_sync_ = false;
thread_local bool Machine::t_sync_direct_ = false;
thread_local Machine::Thread* Machine::t_handoff_ = nullptr;  // nxrdvdirect
thread_local bool Machine::t_handoff_ok_ = false;
thread_local const Machine::Thread* Machine::t_handoff_from_ = nullptr;  // yoshirdv
thread_local uint64_t Machine::t_handoff_count_ = 0;

namespace {

bool callback_trace_enabled(uint32_t function) {
    static const char* const filter =
        NWII_CACHED_GETENV("NWIIU_CALLBACK_TRACE");
    if (filter == nullptr) {
        return false;
    }
    if ((filter[0] == '1' && filter[1] == '\0') ||
        std::strcmp(filter, "all") == 0) {
        return true;
    }
    char* end = nullptr;
    const unsigned long address = std::strtoul(filter, &end, 16);
    return end != filter && *end == '\0' && address == function;
}

// nxmpcensus: the wait kind = the import the thread is in (pc stays on it while the handler blocks); object = r3.
template <class Image, class Thread>
void census_block(const Image& image, const Thread& blocked) {
    const auto it = image.imports.find(blocked.cpu.pc);
    mpcensus::note_block(blocked.address,
                         it == image.imports.end() ? mpcensus::kOther : mpcensus::kind_of(it->second.symbol),
                         blocked.cpu.gpr[3]);
}
}  // namespace

Machine::Machine(ExecutionImage& image, std::filesystem::path title_root,
                 std::optional<std::filesystem::path> save_root,
                 std::optional<std::filesystem::path> shared_font,
                 const std::map<uint32_t, std::string>& hle_hooks)
    : image_(image), coreinit_(image, std::move(shared_font)),
      filesystem_(image, std::move(title_root), std::move(save_root)),
      olv_(image), nfp_(image, &coreinit_), zlib_(image), cafe_runtime_(image), executor_(image), native_hooks_(image.memory) {
    if (const auto& root = filesystem_.save_root()) {
        // The renderer reads the resume room from the save the game boots (tiered prewarm, `auto`).
        setenv("NWIIU_SAVE_ROOT", root->c_str(), 1);
    }
    current_ = nullptr;
    slice_start_instruction_count_ = 0;
    current_core_ = 0;
    os_context_publish_ = oscontext::enabled_from_env();  // asa-gcctx
    // multicore: NWIIU_GUEST_CORES=1 (default, cooperative reference) | 2 | 3 host threads for the Cafe cores;
    // the legacy NWIIU_HOST_THREADS (1 = 3 threads, 2/3, 0) only when GUEST_CORES is unset (guest_cores.h).
    // maccores NWIIU_WORKER_THREAD (guest_cores_policy.h, default off): that guest thread on its own host worker;
    // fills NWIIU_GUEST_CORES=2 (if unset) and a NWIIU_THREAD_CORE rule before either word is read.
    if (const char* wt = std::getenv("NWIIU_WORKER_THREAD"); wt != nullptr && wt[0] != '\0') {
        const auto w = guestcores::worker_thread_words(wt);
        if (!w.ok) {
            std::fprintf(stderr, "maccores: NWIIU_WORKER_THREAD=%s malformed: ignored\n", wt);
        } else {
            setenv("NWIIU_GUEST_CORES", "2", 0);
            const std::string tc = guestcores::merge_thread_core(std::getenv("NWIIU_THREAD_CORE"), w.thread_core);
            setenv("NWIIU_THREAD_CORE", tc.c_str(), 1);
            std::fprintf(stderr, "maccores: worker thread %s -> GUEST_CORES=%s THREAD_CORE=%s\n", wt,
                         std::getenv("NWIIU_GUEST_CORES"), tc.c_str());
        }
    }
    host_thread_count_ = guestcores::host_threads_from(NWII_CACHED_GETENV("NWIIU_GUEST_CORES"),
                                                       NWII_CACHED_GETENV("NWIIU_HOST_THREADS"));
    if (guestcores::from_guest_cores_word(NWII_CACHED_GETENV("NWIIU_GUEST_CORES"))) {
        // The serial fast paths in the shard headers (integer regions, counted copies) read the legacy word on
        // their first use, which is after this point. multicore2: with parallel cores they stay on (word 0) unless
        // a page watch can be installed or NWIIU_GUEST_CORES_FAST=0 (guest_cores_policy.h); overrides a profile's =0.
        const bool fast = guestcores::serial_fast_paths_ok(std::getenv("NWIIU_GUEST_CORES_FAST"),
                                                           std::getenv("NWIIU_SO_GUEST_SYNC"),
                                                           std::getenv("NWIIU_SO_AUDIT"));
        const unsigned word = guestcores::shard_host_threads_word(host_thread_count_, fast);
        setenv("NWIIU_HOST_THREADS", std::to_string(word).c_str(), 1);
        if (host_thread_count_ != 0) {
            std::fprintf(stderr, "GUEST-CORES %u host threads, shard fast paths %s\n", host_thread_count_,
                         word == 0 ? "on" : "off");
        }
    }
    // NWIIU_STARVE_GUARD_MS=<ms> (default off): see select_ready. Read per
    // Machine (not cached) so tests can construct machines with and without.
    if (const char* guard = std::getenv("NWIIU_STARVE_GUARD_MS"); guard != nullptr) {
        const unsigned long ms = std::strtoul(guard, nullptr, 10);
        starve_guard_ticks_ = static_cast<uint64_t>(ms) * (abi::kBusClockSpeed / 4) / 1000;
    }
    coreinit_.attach_machine(*this);
    cafe_runtime_.attach_machine(*this);
    coreinit_.register_handlers(cafe_runtime_, filesystem_.locale());
    filesystem_.register_handlers(cafe_runtime_);
    olv_.register_handlers(cafe_runtime_);
    nfp_.register_handlers(cafe_runtime_);
    zlib_.register_handlers(cafe_runtime_);
    misc_.register_handlers(cafe_runtime_);
    filesystem_.set_async_post(
        [this](uint32_t queue, uint32_t message, uint32_t pc) {
            const bool posted = coreinit_.post_message(queue, message, pc);
            coreinit_.park_event(0);  // nxpark: FS async completion
            return posted;
        });
    filesystem_.set_async_callback(
        [this](uint32_t function, uint32_t client, uint32_t block,
               uint32_t status, uint32_t context) {
            queue_callback_args4(function, client, block, status, context);
        });
    std::map<uint32_t, uint32_t> guest_imports;
    if (const char* cafe_libs = std::getenv("NWIIU_CAFE_LIBS");
        cafe_libs != nullptr && *cafe_libs != '\0') {
        guest_imports = coreinit_.mount_cafe_libs(
            resolve_cafe_libs(cafe_libs, filesystem_.content_root()));
    }
    cafe_runtime_.register_imports(executor_, guest_imports);
    for (const auto& [address, name] : hle_hooks) {
        // Throws "unknown HLE hook" for a name the runtime does not know; an
        // opt-in hook whose gate is off installs nothing.
        for (const auto& [at, thunk] : native_hooks_.patches(address, name)) {
            executor_.register_patch(at, thunk);
        }
    }
    // map60: NWIIU_CODE_PATCH_<NAME> rows enabled by NWIIU_<NAME>=1 (runtime/code_patch.h);
    // nothing without them. Before any guest thread runs.
    code_patch::install_from_env(image_.memory);
    // nxtaskwait: TaskWait / TaskSignal rows hand idle workers and signals to
    // a per-row HLE trampoline (Cafe waits need the scheduler and its gate).
    for (const TaskRow& row : native_hooks_.task_rows()) {
        if (!image_.imports.emplace(row.trampoline, ImportTarget{"nwiiu", row.signal ? "TaskSignal" : "TaskWait"}).second)
            throw std::runtime_error("TaskWait trampoline address collision");
        executor_.register_hle(row.trampoline, [this, row](CPUContext& cpu, GuestMemory&) {
            return row.signal ? coreinit_.task_signal(cpu, row) : coreinit_.task_wait_park(cpu, row);
        });
        // yoshi-bob: the same row at a SWHD module site (a wait row enters only while idle, as task_wait_hook)
        swhd::register_task_site(row.hook, row.trampoline,
                                 row.signal ? std::function<bool(const CPUContext&)>{}
                                            : [this, row](const CPUContext& c) {
                                                  return taskwait::check(row.wait, c, image_.memory) ==
                                                         taskwait::State::idle;
                                              });
    }

    // asa-unityperf NWIIU_COMPANION_NATIVE: recompiled blocks of the modules mounted above
    // (runtime/companion_blocks.h). After every import, hook and code patch is in place.
    if (companion_enabled() && !companion_catalog().empty()) {
        const auto installed = install_companion_blocks(executor_, image_, companion_catalog(),
                                                        companion_verify());
        std::fprintf(stderr, "COMPANION-NATIVE offered=%zu installed=%zu changed=%zu blocked=%zu verify=%d\n",
                     installed.offered, installed.installed, installed.changed, installed.blocked,
                     companion_lockstep() ? 2 : companion_verify() ? 1 : 0);
        if (companion_lockstep()) {
            // Diagnostic: every block entry is compared with the interpreter (single guest core only:
            // another core's stores between the two executions would read as differences).
            set_companion_lockstep(&executor_);
            if (const char* cores = std::getenv("NWIIU_GUEST_CORES"); cores == nullptr || std::string_view(cores) != "1") {
                std::fprintf(stderr, "COMPANION-LOCKSTEP needs NWIIU_GUEST_CORES=1: differences reported with more "
                                     "guest cores are not reliable\n");
            }
            std::atexit([] {
                const auto counts = companion_lockstep_counts();
                std::fprintf(stderr, "COMPANION-LOCKSTEP blocks=%llu distinct=%llu mismatches=%llu bails=%llu left=%llu unbounded=%llu\n",
                             static_cast<unsigned long long>(counts.blocks),
                             static_cast<unsigned long long>(counts.distinct),
                             static_cast<unsigned long long>(counts.mismatches),
                             static_cast<unsigned long long>(counts.bails),
                             static_cast<unsigned long long>(counts.left),
                             static_cast<unsigned long long>(counts.unbounded));
            });
        }
    }

    CPUContext main;
    initialize_cpu(image_, main);
    if (image_.preinit_user) {
        // Run on the main thread, within normal instruction budgets. The
        // loader passes pointers to three replaceable arena handles. Reserve
        // their slots in Cafe system memory immediately after OSSystemInfo.
        constexpr uint32_t slots = abi::kOsSystemInfo + abi::kOsSystemInfoSize;
        constexpr uint32_t done = slots + 12;
        image_.memory.write32(slots, coreinit_.base_heap(0), 0);
        image_.memory.write32(slots + 4, coreinit_.base_heap(8), 0);
        image_.memory.write32(slots + 8, coreinit_.base_heap(1), 0);
        if (!image_.imports.emplace(done, ImportTarget{"loader", "preinit_return"}).second)
            throw std::runtime_error("RPX preinit return address collision");
        executor_.register_hle(done, [this, entry = main, pending = true]
            (CPUContext& cpu, GuestMemory& memory) mutable {
                if (!pending || &cpu != &main_context())
                    throw std::runtime_error("unexpected RPX preinit return");
                pending = false;
                coreinit_.install_base_heaps(memory.read32(slots, cpu.pc),
                    memory.read32(slots + 4, cpu.pc), memory.read32(slots + 8, cpu.pc));
                const auto count = cpu.instruction_count;
                cpu = entry;
                cpu.instruction_count = count;
                return HleAction::reschedule;
            });
        main.pc = image_.preinit_user;
        main.lr = done;
        main.gpr[3] = slots;
        main.gpr[4] = slots + 4;
        main.gpr[5] = slots + 8;
    }
    threads_.push_back(
        // Cafe starts the RPX entry point on core 1. Letting the main thread
        // migrate to core 0 or 2 breaks core-mask rendezvous: guest code uses
        // the logical core ID as its rendezvous slot.
        {main, coreinit_.main_thread_address(), 16, ThreadState::ready,
         kCafeMainAffinity, 0, enqueue_sequence_++});
    live_threads_.emplace(threads_.back().address, &threads_.back());
    track_new_thread();  // nxround
    coreinit_.initialize_thread(coreinit_.main_thread_address(), 1, 16,
                                image_.stack_top, image_.stack_base);
    abi::write_u8(image_.memory, coreinit_.main_thread_address(),
                  abi::kOsThreadAttrOffset, kCafeMainAffinity, 0);

    const auto add_default_thread = [&](uint32_t address, uint8_t core,
                                        uint32_t stack_bottom,
                                        uint32_t stack_top) {
        for (uint32_t offset = 0; offset < abi::kOsThreadSize; ++offset) {
            image_.memory.write8(address + offset, 0, 0);
        }
        coreinit_.initialize_thread(address, 0x8000, 16, stack_top,
                                    stack_bottom);
        // Match the guest-visible affinity to the suspended scheduler slot.
        const auto affinity = static_cast<uint8_t>(1u << core);
        abi::write_u8(image_.memory, address, abi::kOsThreadAttrOffset,
                      affinity, 0);
        coreinit_.set_thread_state(address, 0);
        CPUContext context;
        initialize_cpu(image_, context);
        context.pc = 0;
        context.lr = 0;
        context.gpr[1] = (stack_top & ~uint32_t{7}) - 8;
        context.gpr[2] = main.gpr[2];
        context.gpr[13] = main.gpr[13];
        add_suspended_thread(address, std::move(context), 16, affinity);
    };
    add_default_thread(abi::kDefaultThreadCore0, 0,
                       abi::kDefaultThreadCore0StackBottom,
                       abi::kDefaultThreadCore0StackTop);
    add_default_thread(abi::kDefaultThreadCore2, 2,
                       abi::kDefaultThreadCore2StackBottom,
                       abi::kDefaultThreadCore2StackTop);
    // AX frame callbacks must not re-enter the arbitrary interrupted thread's
    // TLS, mutex ownership or stack. Reserve a distinct dormant OS context.
    const auto* ax = std::getenv("NWIIU_AX_WORKER");
    if (host_thread_count_ && ax && std::string_view(ax) == "1") {
        image_.memory.map(abi::kAxFrameThread, abi::kAxFrameStackTop - abi::kAxFrameThread,
                          {true, true, false});
        add_default_thread(abi::kAxFrameThread, kCafeMainCore,
                           abi::kAxFrameStackBottom, abi::kAxFrameStackTop);
        ax_worker_ = true;
    }
}

CPUContext& Machine::main_context() { return threads_.front().cpu; }

uint32_t Machine::main_thread_address() const {
    return coreinit_.main_thread_address();
}

uint32_t Machine::add_thread(CPUContext context, int32_t priority) {
    if (priority < 0 || priority > 31) {
        throw std::invalid_argument("thread priority must be 0..31");
    }
    // One extra thread slot (kSecondThread). The two suspended default threads
    // added by the constructor no longer count against it.
    if (has_thread(abi::kSecondThread)) {
        throw std::runtime_error("Cafe runtime thread metadata exhausted");
    }
    const uint32_t address = abi::kSecondThread;
    threads_.push_back({std::move(context), address, priority,
                        ThreadState::ready, 7, 0, enqueue_sequence_++});
    live_threads_.emplace(threads_.back().address, &threads_.back());
    track_new_thread();  // nxround
    sched_enqueued(threads_.back());  // nxmpexit: ready without enqueue()
    coreinit_.initialize_thread(address, 2, priority,
                                threads_.back().cpu.gpr[1], 0);
    return address;
}
void Machine::add_suspended_thread(uint32_t address, CPUContext context,
                                   int32_t priority, uint8_t affinity) {
    if (priority < 0 || priority > 31) {
        throw std::invalid_argument("thread priority must be 0..31");
    }
    if (affinity == 0 || (affinity & ~uint8_t{7}) != 0) {
        throw std::invalid_argument("thread affinity must select a Cafe core");
    }
    sliceprobe::note_thread_created(address, context.pc);  // nxprobes (before `context` is moved)
    if (has_thread(address)) {
        throw std::invalid_argument("duplicate Cafe thread");
    }
    threads_.push_back({std::move(context), address, priority,
                        ThreadState::suspended, affinity, 0, 0});
    live_threads_.emplace(threads_.back().address, &threads_.back());
    track_new_thread();  // nxround
}

bool Machine::has_thread(uint32_t address) const {
    return live_threads_.contains(address);
}
void Machine::set_thread_affinity(uint32_t thread_address, uint8_t affinity) {
    thread(thread_address).affinity = affinity & 7;
    sched_changed();  // nxmpexit
}
void Machine::resume_thread(uint32_t thread_address) {
    auto& resumed = thread(thread_address);
    if (resumed.state == ThreadState::suspended) {
        enqueue(resumed);
    }
}

bool Machine::revive_thread(uint32_t thread_address) {
    if (!has_thread(thread_address)) {
        return false;
    }
    auto& target = thread(thread_address);
    if (target.state != ThreadState::moribund || current_ == &target) {
        return false;
    }
    target.state = ThreadState::suspended;
    target.sleeping = false;
    target.wait_object = 0;
    target.thin_lock_n = 0;  // nxmutex: the old incarnation's lock log (a new thread object starts empty)
    return true;
}

bool Machine::runnable_elsewhere(uint32_t thread_address) const {
    if (!has_thread(thread_address)) {
        return false;
    }
    const Thread& target = *live_threads_.at(thread_address);
    return target.state == ThreadState::ready && !target.sleeping &&
           target.wait_object == 0 && current_ != &target;
}

bool Machine::suspend_thread(uint32_t thread_address) {
    auto& target = thread(thread_address);
    if (target.state != ThreadState::ready &&
        target.state != ThreadState::running) {
        return false;
    }
    target.state = ThreadState::suspended;
    sched_pinned_changed(target);  // nxmpexit
    if (roundskip::on()) skip_bump(7);  // yoshirounds: may be a running thread of another worker
    return true;
}

void Machine::set_thread_priority(uint32_t thread_address, int32_t priority) {
    thread(thread_address).priority = priority;
    sched_changed();  // nxmpexit
}

void Machine::terminate_thread(uint32_t thread_address) {
    auto& target = thread(thread_address);
    if (target.state == ThreadState::moribund) {
        return;
    }
    finish_thread(target);
    if (roundskip::on()) skip_bump(7);  // yoshirounds: may be a running thread of another worker
}

uint32_t Machine::set_thread_deallocator(uint32_t address, uint32_t callback) {
    auto& target = thread(address);
    return std::exchange(target.deallocator, callback);
}

void Machine::queue_deallocator(Thread& target) {
    // The callback may free the stack itself. Run it as an external callback
    // on a surviving thread and consume it once per thread generation.
    if (!target.deallocator) return;
    const auto bottom = image_.memory.read32(target.address + abi::kOsThreadStackEndOffset, 0);
    queue_callback_args(target.deallocator, target.address, bottom);
    target.deallocator = 0;
}

void Machine::finish_thread(Thread& target) {
    // A detached thread's storage may be recycled before the next create.
    // Remember the old generation's attribute before guest code can reuse it.
    target.detached_at_exit =
        (image_.memory.read8(target.address + abi::kOsThreadAttrOffset, 0) & 8u) != 0;
    target.state = ThreadState::moribund;
    swhd::thread_finished(target.address);  // macyoshi-swhdcpu: its fiber ends with it
    target.sleeping = false;
    target.wait_object = 0;
    sched_pinned_changed(target);  // nxmpexit
    coreinit_.set_thread_state(target.address, abi::kThreadMoribund);
    wake_waiters(target.address + abi::kOsThreadExitValueOffset);
    coreinit_.park_event(target.address);  // nxpark: a thread exit ends parked polls on it
    if (target.detached_at_exit) queue_deallocator(target);
}

bool Machine::retire_terminated_thread(uint32_t thread_address, bool detached_only) {
    if (!has_thread(thread_address)) {
        return false;
    }
    auto& terminated = thread(thread_address);
    if (NWII_CACHED_GETENV("NWIIU_THREAD_TRACE")) {
        std::fprintf(stderr, "THREAD-RETIRE addr=%08X detached=%d ended=%d wait=%08X "
                             "sleep=%d current=%d callback=%08X\n",
                     thread_address, terminated.detached_at_exit,
                     terminated.state == ThreadState::moribund, terminated.wait_object,
                     terminated.sleeping, current_ == &terminated, callback_thread_address_);
    }
    if ((detached_only && !terminated.detached_at_exit) ||
        terminated.state != ThreadState::moribund || terminated.wait_object != 0 ||
        terminated.sleeping ||
        current_ == &terminated || callback_thread_address_ == thread_address) {
        return false;
    }

    // Keep the old deque element alive: a host worker can still hold its
    // address after the exit HLE returned. Leaving it moribund makes that
    // worker skip requeueing it; a subsequent create appends a new generation.
    queue_deallocator(terminated);
    coreinit_.release_thread_tls(thread_address);
    live_threads_.erase(thread_address);
    terminated.wait_object = 0;
    terminated.wake_tick = 0;
    terminated.sleeping = false;
    terminated.pinned_core = 0xFF;
    for (auto& scheduled : scheduled_threads_) {
        if (scheduled == thread_address) {
            scheduled = 0;
        }
    }
    for (auto& pinned : pinned_threads_) {
        if (pinned == thread_address) {
            pinned = 0;
        }
    }
    if (cross_core_wake_ == thread_address) {
        cross_core_wake_ = 0;
    }
    std::erase_if(pending_callbacks_, [thread_address](const auto& callback) {
        return callback.owner_thread == thread_address;
    });
    if (host_ != nullptr) {
        notify_host_threads();
    }
    return true;
}

uint32_t Machine::active_thread_count() const {
    return static_cast<uint32_t>(std::count_if(
        threads_.begin(), threads_.end(), [](const Thread& candidate) {
            return candidate.state != ThreadState::moribund;
        }));
}




extern std::atomic<bool> nwii_ring_dump_req;
static std::atomic<bool> g_dump_threads_req{false};
// nxreview: another host thread asked for a dump (thread_dump_mailbox); runs where this thread owns the scheduler
// state (run loop top; host_worker under the HLE gate).
void service_thread_dump_request(const Machine& machine) {
    thread_dump_mailbox().service([&machine] {
        std::ostringstream os;
        machine.dump_threads(os);
        return os.str();
    });
}
void Machine::dump_threads(std::ostream& output) const {
    for (const auto& item : threads_) {
        // Other host cores may be updating a running CPU context. Scheduler
        // fields are gated; report registers only for stopped/current contexts.
        const bool registers_safe = item.state != ThreadState::running ||
                                    &item == current_;
        const auto reg = [&](uint32_t index) {
            return registers_safe ? item.cpu.gpr[index] : 0;
        };
        output << "THREAD address=0x" << std::hex << item.address
               << " pc=0x" << (registers_safe ? item.cpu.pc : 0)
               << " lr=0x" << (registers_safe ? item.cpu.lr : 0)
               << " registers_safe=" << registers_safe
               << " entry=0x"
               << image_.memory.read32(item.address + abi::kOsThreadEntryOffset,
                                       0)
               << " priority=" << std::dec << item.priority
               << " affinity=" << unsigned(item.affinity)
               << " state=" << static_cast<int>(item.state)
               << " wait=0x" << std::hex << item.wait_object
               << " sleeping=" << item.sleeping
               << " r3=0x" << reg(3) << " r29=0x" << reg(29)
               << " r30=0x" << reg(30) << " r31=0x" << reg(31) << '\n';
    }
    std::map<uint32_t, size_t> callbacks;
    for (const auto& callback : pending_callbacks_) ++callbacks[callback.function];
    output << "THREAD-CALLBACKS pending=" << std::dec << pending_callbacks_.size()
           << " active=0x" << std::hex
           << (active_callback_ ? active_callback_->function : 0)
           << " borrowed_thread=0x" << callback_thread_address_;
    for (const auto& [function, count] : callbacks)
        output << " function=0x" << std::hex << function << " count=" << std::dec << count;
    output << std::dec << '\n';
    static std::atomic<int> ring_dumps{0};  // yoshirdv diag: the ring once (the first dump of a stall)
    if (rdvring::on() && ring_dumps.fetch_add(1) == 0) rdvring::dump(output);
}

Machine::Thread& Machine::thread(uint32_t address) {
    const auto found = live_threads_.find(address);
    if (found == live_threads_.end()) {
        throw std::invalid_argument("unknown Cafe thread");
    }
    return *found->second;
}

const Machine::Thread& Machine::thread(uint32_t address) const {
    const auto found = live_threads_.find(address);
    if (found == live_threads_.end()) {
        throw std::invalid_argument("unknown Cafe thread");
    }
    return *found->second;
}

CPUContext& Machine::context(uint32_t thread_address) {
    return thread(thread_address).cpu;
}

const CPUContext& Machine::context(uint32_t thread_address) const {
    return thread(thread_address).cpu;
}

Machine::Thread* Machine::select_ready(uint32_t excluded_thread) {
    const auto schedule = [this](Thread& thread, uint32_t core) {
        if (NWII_CACHED_GETENV("NWIIU_SCHED_TRACE") != nullptr) {
            static uint64_t selection_count = 0;
            const uint64_t sequence = selection_count++;
            if (sequence < 120 || sequence % 2048 == 0) {
                std::fprintf(stderr,
                             "SCHED sequence=%llu thread=%08X pc=%08X "
                             "priority=%d affinity=%02X core=%u "
                             "pinned=%u\n",
                             static_cast<unsigned long long>(sequence),
                             thread.address, thread.cpu.pc, thread.priority,
                             thread.affinity, core, thread.pinned_core);
            }
        }
        current_core_ = core;
        scheduled_threads_[scheduler_slot_++] = thread.address;
        if (scheduler_slot_ == scheduled_threads_.size()) {
            scheduler_slot_ = 0;
            scheduled_threads_.fill(0);
        }
        return &thread;
    };

    const auto core_available = [this](const Thread& thread, uint32_t core) {
        const uint32_t pinned_address = pinned_threads_[core];
        if (pinned_address == 0 || pinned_address == thread.address) {
            return true;
        }
        const auto& pinned = this->thread(pinned_address);
        // A blocked pin owner cannot make progress until another thread gets
        // the core; the owner remains restricted to this core when awakened.
        return pinned.state == ThreadState::waiting ||
               pinned.state == ThreadState::suspended ||
               pinned.state == ThreadState::moribund;
    };
    if (cross_core_wake_ != 0 && cross_core_wake_ != excluded_thread) {
        auto& woken = thread(cross_core_wake_);
        if (woken.state == ThreadState::ready && woken.affinity != 0) {
            cross_core_wake_ = 0;
            if (woken.pinned_core < 3 &&
                core_available(woken, woken.pinned_core)) {
                return schedule(woken, woken.pinned_core);
            }
            for (uint32_t core = 0; core < 3; ++core) {
                if ((woken.affinity & (1u << core)) != 0 &&
                    core != current_core_ && core_available(woken, core)) {
                    return schedule(woken, core);
                }
            }
            if (core_available(woken, current_core_)) {
                return schedule(woken, current_core_);
            }
        }
        cross_core_wake_ = 0;
    }

    // nxover: one pass collects the ready threads (in threads_ order, so ties break exactly as before); the up to six
    // per-core tries and the starve guard then look at that short list instead of re-walking every Thread (each a
    // ~1 KiB CPUContext apart: one cache miss per thread per walk). macOS sample on the Yoshi motorbike had
    // select_ready at ~9 % of the guest thread. Every eligible() test starts with state == ready, so the result is
    // the same; nothing in the loop changes a thread's state.
    static thread_local std::vector<Thread*> ready;
    ready.clear();
    for (auto& candidate : threads_) {
        if (candidate.state == ThreadState::ready) ready.push_back(&candidate);
    }
    if (ready.empty()) {
        // every try would find nothing: advance the rotation exactly as six empty tries do
        for (uint32_t tried = 0; tried < 6; ++tried) {
            scheduled_threads_[scheduler_slot_++] = 0;
            if (scheduler_slot_ == scheduled_threads_.size()) {
                scheduler_slot_ = 0;
                scheduled_threads_.fill(0);
            }
        }
        return nullptr;
    }
    constexpr std::array<uint32_t, 3> core_order{1, 0, 2};
    for (uint32_t tried = 0; tried < 6; ++tried) {
        const uint32_t core = core_order[scheduler_slot_ % core_order.size()];
        const auto eligible = [&](const Thread& candidate) {
            return candidate.state == ThreadState::ready &&
                   (candidate.affinity & (1u << core)) != 0 &&
                   !(candidate.pinned_core < 3 && candidate.pinned_core != core) &&
                   core_available(candidate, core) &&
                   candidate.address != excluded_thread &&
                   std::find(scheduled_threads_.begin(), scheduled_threads_.end(),
                             candidate.address) == scheduled_threads_.end();
        };
        Thread* selected = nullptr;
        for (Thread* candidate_ptr : ready) {
            auto& candidate = *candidate_ptr;
            if (!eligible(candidate)) {
                continue;
            }
            if (selected == nullptr ||
                candidate.priority < selected->priority ||
                (candidate.priority == selected->priority &&
                 candidate.enqueue_sequence < selected->enqueue_sequence)) {
                selected = &candidate;
            }
        }
        // zelda-int NWIIU_STARVE_GUARD_MS=<ms> (default off): a lower-priority
        // thread that has been ready on this core for <ms> of guest time while
        // higher-priority work kept the core gets one quantum (the oldest such
        // thread first), then queues again. Cafe OS is strictly priority-
        // preemptive per core like this scheduler; a title's priority-16 render
        // loop gives its core away only while it waits for the next retrace,
        // which never happens when the host renders a frame slower than the
        // 30/60 Hz grid (interpreter preview, slow host): Twilight Princess HD
        // then starved its priority-17 save thread on core 1 forever and stalled
        // after the Controller Selection. Hardware-speed runs are unaffected
        // as long as the render loop blocks within <ms>.
        if (selected != nullptr && starve_guard_ticks_ != 0) {
            const uint64_t now = current_time_ticks();
            Thread* starved = nullptr;
            for (Thread* candidate_ptr : ready) {
            auto& candidate = *candidate_ptr;
                if (!eligible(candidate) || candidate.priority <= selected->priority ||
                    now < candidate.ready_tick ||
                    now - candidate.ready_tick < starve_guard_ticks_) {
                    continue;
                }
                if (starved == nullptr || candidate.ready_tick < starved->ready_tick) {
                    starved = &candidate;
                }
            }
            if (starved != nullptr) {
                if (starve_guard_grants_++ < 8) {
                    std::fprintf(stderr,
                                 "STARVE-GUARD thread=%08X priority=%d core=%u "
                                 "ready_ms=%.1f over=%08X priority=%d\n",
                                 starved->address, starved->priority, core,
                                 static_cast<double>(now - starved->ready_tick) * 1000.0 /
                                     (abi::kBusClockSpeed / 4),
                                 selected->address, selected->priority);
                }
                selected = starved;
            }
        }
        if (selected != nullptr) {
            return schedule(*selected, core);
        }
        scheduled_threads_[scheduler_slot_++] = 0;
        if (scheduler_slot_ == scheduled_threads_.size()) {
            scheduler_slot_ = 0;
            scheduled_threads_.fill(0);
        }
    }
    return nullptr;
}

// asa-gcctx: Cafe OS saves a thread's registers into its OSContext at every switch; guest code (Mono's GC) reads
// a stopped thread's registers and stack pointer from there.
void Machine::publish_os_context(const Thread& t) {
    if (!os_context_publish_ || t.state == ThreadState::moribund) return;
    // A queued callback borrowing this thread runs on its CPUContext; the thread's own registers wait in
    // callback_saved_context_ and its OSContext keeps what was published when it stopped (review asa-gcctx).
    if (active_callback_ && t.address == callback_thread_address_) return;
    // asa-mac-swhdcpu: a SWHD-tier thread publishes r1 = 0 (whole-stack GC scan, os_context_publish.h)
    oscontext::publish_thread(image_.memory, t.address, t.cpu, swhd::active());
}

void Machine::enqueue(Thread& candidate) {
    if (candidate.state == ThreadState::waiting) {
        trace_movie_thread(candidate, "wake");
    }
    // nxbootmc NWIIU_THREAD_CORE (guest_cores_policy.h): scheduler-side core override for named threads.
    // nximport: rules may also match the entry point or the thread name (entry=<hex>:<core>, name=<text>:<core>).
    static const auto thread_rules = [] {
        auto v = guestcores::parse_thread_core_rules(std::getenv("NWIIU_THREAD_CORE"));
        for (const auto& r : v) {
            if (r.kind == guestcores::ThreadCoreRule::name)
                std::fprintf(stderr, "THREAD-CORE name=%s -> Cafe core %u\n", r.text.c_str(), r.core);
            else
                std::fprintf(stderr, "THREAD-CORE %s%08X -> Cafe core %u\n",
                             r.kind == guestcores::ThreadCoreRule::entry ? "entry=" : "", r.value, r.core);
        }
        return v;
    }();
    if (!thread_rules.empty()) {
        static const bool guest_keys = std::any_of(thread_rules.begin(), thread_rules.end(), [](const auto& r) {
            return r.kind != guestcores::ThreadCoreRule::address;
        });
        int core = guestcores::match_thread_core(thread_rules, candidate.address, 0, nullptr);
        if (core < 0 && guest_keys) {
            // Entry and name pointer are read per enqueue (two guest words); the name text only when the pair
            // changed (a new thread at a recycled address, or OSSetThreadName after the first enqueue).
            struct Seen { uint32_t entry, name_ptr; int core; };
            static std::unordered_map<uint32_t, Seen> seen;
            uint32_t entry = 0, name_ptr = 0;
            try {
                entry = image_.memory.read32(candidate.address + abi::kOsThreadEntryOffset, 0);
                name_ptr = image_.memory.read32(candidate.address + abi::kOsThreadNameOffset, 0);
            } catch (const GuestFault&) {
            }
            auto it = seen.find(candidate.address);
            if (it == seen.end() || it->second.entry != entry || it->second.name_ptr != name_ptr) {
                char name[64] = {};
                try {
                    for (uint32_t i = 0; name_ptr != 0 && i + 1 < sizeof name; ++i) {
                        const auto c = static_cast<char>(image_.memory.read8(name_ptr + i, 0));
                        if (c == '\0') break;
                        name[i] = c;
                    }
                } catch (const GuestFault&) {
                }
                const int found = guestcores::match_thread_core(thread_rules, candidate.address, entry, name);
                if (found >= 0)
                    std::fprintf(stderr, "THREAD-CORE thread %08X entry=%08X name=%s -> Cafe core %d\n",
                                 candidate.address, entry, name[0] != '\0' ? name : "-", found);
                it = seen.insert_or_assign(candidate.address, Seen{entry, name_ptr, found}).first;
            }
            core = it->second.core;
        }
        if (core >= 0) {
            candidate.affinity = static_cast<uint8_t>(1u << core);
            candidate.pinned_core = 0xFF;
        }
    }
    candidate.state = ThreadState::ready;
    candidate.wait_object = 0;
    candidate.sleeping = false;
    candidate.enqueue_sequence = enqueue_sequence_++;
    note_ready(candidate);      // nxround
    sched_enqueued(candidate);  // nxmpexit
    // yoshirounds NWIIU_NX_ROUND_SKIP: a new candidate on these cores turns their quantum-end verdicts.
    if (roundskip::on() && roundskip::fault_for_test().load(std::memory_order_relaxed) != 1)
        skip_bump(hostnotify::cores_of(candidate.affinity, candidate.pinned_core));
    if (starve_guard_ticks_ != 0) {
        candidate.ready_tick = current_time_ticks();
    }
    coreinit_.set_thread_state(candidate.address, abi::kThreadReady);
    if (host_ != nullptr) {
        // multicore2: wake only the idle workers that can run it (a queued callback may borrow any thread).
        hostnotify::t_cores = pending_callbacks_.empty()
                                  ? hostnotify::cores_of(candidate.affinity, candidate.pinned_core)
                                  : hostnotify::kAll;
        notify_host_threads();
    }
}

void Machine::watch_movie_thread() {
    if (NWII_CACHED_GETENV("NWIIU_MOVIE_THREAD_TRACE") == nullptr ||
        current_ == nullptr || !watched_movie_threads_.insert(current_->address).second) {
        return;
    }
    std::string name;
    try {
        const uint32_t pointer = image_.memory.read32(
            current_->address + abi::kOsThreadNameOffset, current_->cpu.pc);
        if (pointer != 0) {
            for (uint32_t i = 0; i < 64; ++i) {
                const char c = static_cast<char>(image_.memory.read8(pointer + i, 0));
                if (c == 0) break;
                name.push_back(c);
            }
        }
    } catch (const GuestFault&) {
        name = "unreadable";
    }
    std::fprintf(stderr, "MOVIE-THREAD watch thread=%08X name=%s priority=%d affinity=%u\n",
                 current_->address, name.c_str(), current_->priority,
                 static_cast<unsigned>(current_->affinity));
    trace_movie_thread(*current_, "submit");
}

void Machine::trace_movie_thread(const Thread& candidate, const char* event) {
    if (!watched_movie_threads_.contains(candidate.address)) {
        return;
    }
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    // Color Splash-specific probes, derived from the guest audio wait loops.
    // Keep snapshots independent of the high-frequency sleep/wake trace limit.
    if (NWII_CACHED_GETENV("NWIIU_MOVIE_AUDIO_WAIT_TRACE") != nullptr &&
        &candidate == current_ && std::string_view(event) == "sleep" &&
        (candidate.cpu.lr == 0x02434984 || candidate.cpu.lr == 0x0243493C ||
         candidate.cpu.lr == 0x02434C78 || candidate.cpu.lr == 0x02434CC8)) {
        static std::map<uint32_t, int64_t> last_snapshot;
        static uint32_t snapshots{};
        auto& last = last_snapshot[candidate.address];
        if (now - last >= 100 && snapshots < 1000) {
            last = now;
            ++snapshots;
            try {
                const uint32_t object = candidate.cpu.gpr[31];
                const uint32_t pcm = image_.memory.read32(object + 0xB0, 0);
                const uint32_t write = image_.memory.read16(pcm + 0x54, 0);
                const uint32_t read = image_.memory.read16(pcm + 0x56, 0);
                uint32_t full = 0;
                for (uint32_t i = 0; i < 64; ++i)
                    full += image_.memory.read8(pcm + 0x5C + i * 8, 0) != 0;
                const uint32_t voice = image_.memory.read32(pcm + 0x2C, 0);
                std::fprintf(stderr,
                    "MOVIE-AUDIO-WAIT wall_ms=%llu thread=%08X lr=%08X "
                    "object=%08X flags=%02X,%02X,%02X,%02X,%02X,%02X "
                    "pcm=%08X write=%u read=%u full=%u sample=%u voice=%08X "
                    "offset=%u playing=%u\n",
                    static_cast<unsigned long long>(now), candidate.address,
                    candidate.cpu.lr, object,
                    image_.memory.read8(object + 0xB4, 0),
                    image_.memory.read8(object + 0xB5, 0),
                    image_.memory.read8(object + 0xB6, 0),
                    image_.memory.read8(object + 0xB7, 0),
                    image_.memory.read8(object + 0xB8, 0),
                    image_.memory.read8(object + 0xB9, 0), pcm, write, read, full,
                    image_.memory.read32(pcm + 0x50, 0), voice,
                    voice == 0 ? 0 : image_.memory.read32(voice + 0x40, 0),
                    voice == 0 ? 0 : image_.memory.read32(voice + 4, 0));
            } catch (const GuestFault&) {
                std::fprintf(stderr, "MOVIE-AUDIO-WAIT unreadable thread=%08X\n",
                             candidate.address);
            }
        }
    }
    if (movie_thread_trace_count_++ >= 10000) return;
    const uint32_t pc = &candidate == current_ || candidate.state != ThreadState::running
        ? candidate.cpu.pc : 0;
    std::fprintf(stderr,
                 "MOVIE-THREAD event=%s wall_ms=%llu thread=%08X pc=%08X lr=%08X "
                 "state=%u wait=%08X sleeping=%u wake_tick=%llu ticks=%llu\n",
                 event, static_cast<unsigned long long>(now), candidate.address,
                 pc, pc == 0 ? 0 : candidate.cpu.lr,
                 static_cast<unsigned>(candidate.state), candidate.wait_object,
                 candidate.sleeping ? 1u : 0u,
                 static_cast<unsigned long long>(candidate.wake_tick),
                 static_cast<unsigned long long>(coreinit_.ticks()));
}
void Machine::ensure_callback_return_address() {
    if (callback_return_address_ == 0) {
        const auto found = std::find_if(
            image_.imports.begin(), image_.imports.end(),
            [](const auto& item) {
                return item.second.module == "coreinit" &&
                       item.second.symbol == "OSExitThread";
            });
        if (found == image_.imports.end()) {
            throw std::logic_error("guest callback requires OSExitThread");
        }
        callback_return_address_ = found->first;
    }
}

void Machine::queue_callback(uint32_t function, uint32_t argument,
                             bool external) {
    if (function == 0) {
        return;
    }
    ensure_callback_return_address();
    const bool stats = NWII_CACHED_GETENV("NWIIU_CALLBACK_STATS") != nullptr;
    const uint64_t now = stats ? static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()) : 0;
    pending_callbacks_.push_back(
        {function, argument,
         external || current_ == nullptr ? 0 : current_->address, now});
    sched_changed();  // nxmpexit: a queued callback turns every SYNC_DIRECT verdict
    if (callback_trace_enabled(function)) {
        std::fprintf(stderr,
                     "CALLBACK-TRACE queued function=%08X argument=%08X "
                     "depth=%zu owner=%08X external=%d\n",
                     function, argument, pending_callbacks_.size(),
                     external || current_ == nullptr ? 0 : current_->address,
                     external ? 1 : 0);
    }
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_QUEUE_TRACE") != nullptr) {
        static size_t peak_depth = 0;
        const size_t depth = pending_callbacks_.size();
        if (depth > peak_depth) {
            peak_depth = depth;
            if (depth >= 4) {
                std::fprintf(stderr,
                             "CALLBACK-QUEUE peak=%zu function=%08X "
                             "owner=%08X external=%d\n",
                             depth, function,
                             external || current_ == nullptr
                                 ? 0
                                 : current_->address,
                             external ? 1 : 0);
            }
        }
    }
    if (stats) {
        static uint64_t last_report{};
        if (now - last_report >= 2'000'000'000ULL) {
            last_report = now;
            std::map<uint32_t, std::pair<size_t, uint64_t>> groups;
            for (const auto& pending : pending_callbacks_) {
                auto& group = groups[pending.function];
                ++group.first;
                group.second = std::max(group.second, now - pending.queued_ns);
            }
            std::fprintf(stderr,
                         "CALLBACK_STATS swap=%llu pending=%zu active=%08X",
                         static_cast<unsigned long long>(
                             cafe_runtime_.gx2().state().swap_count),
                         pending_callbacks_.size(),
                         active_callback_ ? active_callback_->function : 0);
            if (active_callback_ && has_thread(callback_thread_address_)) {
                const auto& borrowed = thread(callback_thread_address_);
                std::fprintf(stderr,
                             " thread=%08X state=%u priority=%d wait=%08X",
                             borrowed.address, static_cast<unsigned>(borrowed.state),
                             borrowed.priority, borrowed.wait_object);
            }
            for (const auto& [target, group] : groups) {
                std::fprintf(stderr,
                             " function=%08X count=%zu oldest_ms=%llu",
                             target, group.first,
                             static_cast<unsigned long long>(group.second / 1'000'000));
            }
            std::fprintf(stderr, "\n");
        }
    }
}

void Machine::queue_callback_args(uint32_t function, uint32_t r3, uint32_t r4) {
    if (function == 0) {
        return;
    }
    queue_callback(function, r3, true);
    pending_callbacks_.back().extra_arguments = {r4, 0};
    pending_callbacks_.back().extra_arguments_set = true;
}

void Machine::queue_callback_args4(uint32_t function, uint32_t r3, uint32_t r4,
                                   uint32_t r5, uint32_t r6) {
    if (function == 0) {
        return;
    }
    queue_callback(function, r3, true);
    auto& callback = pending_callbacks_.back();
    callback.extra_arguments = {r4, r5};
    callback.extra_arguments_set = true;
    callback.r6_argument = r6;
}

uint32_t Machine::pending_audio_frames() const {
    uint32_t n = 0;
    for (const auto& pending : pending_callbacks_)
        n += pending.audio_stage == CafeRuntime::AudioCallbackStage::begin &&
             pending.audio_generation == cafe_runtime_.audio_generation();
    return n;
}

uint8_t Machine::frame_registration_core() const {
    return current_ && ax_worker_ ? static_cast<uint8_t>(current_core_) : 3;
}

void Machine::queue_ax_frame(uint32_t function, uint8_t core) {
    if (!function) return;
    queue_callback(function, 0, true);
    if (ax_worker_ && core < 3) pending_callbacks_.back().ax_frame_core = core;
}

void Machine::queue_audio_callback(uint32_t function,
                                    std::array<uint32_t, 3> arguments,
                                    CafeRuntime::AudioCallbackStage stage) {
    ensure_callback_return_address();
    // The return thunk also supplies a scheduler boundary when no guest callback
    // is registered. Preparation/capture still have to run for that frame.
    queue_callback(function != 0 ? function : callback_return_address_,
                   arguments[0], true);
    auto& callback = pending_callbacks_.back();
    callback.extra_arguments = {arguments[1], arguments[2]};
    callback.audio_stage = stage;
    callback.audio_generation = cafe_runtime_.audio_generation();
}

void Machine::begin_synchronous_callback(CPUContext& cpu,
                                        const SynchronousCallbacks& batch) {
    restore_guest_context(cpu, batch.saved);  // nxreview24: keeps the count + this dispatch's host fields
    cpu.gpr[1] = (cpu.gpr[1] - 0x400u) & ~0xFu;
    image_.memory.write32(cpu.gpr[1], 0, cpu.pc);
    cpu.pc = batch.calls.front().first;
    cpu.lr = callback_return_address_;
    cpu.gpr[3] = batch.calls.front().second;
    if (batch.second_argument.has_value()) {
        cpu.gpr[4] = *batch.second_argument;
    }
}

bool Machine::call_guest_callbacks(
    CPUContext& cpu, std::vector<std::pair<uint32_t, uint32_t>> calls) {
    if (calls.empty()) {
        return false;
    }
    if (current_ == nullptr || &current_->cpu != &cpu) {
        throw std::logic_error(
            "synchronous callback requires the calling guest thread");
    }
    ensure_callback_return_address();
    for (const auto& [function, argument] : calls) {
        (void)argument;
        image_.memory.validate(function, 4, cpu.pc, MemoryAccess::execute);
    }
    SynchronousCallbacks batch{cpu, {calls.begin(), calls.end()}, {}, {}};
    batch.saved.pc = cpu.lr;
    auto& batches = current_sync_batches();  // nxmpexit (word off: synchronous_callbacks_[address])
    batches.push_back(std::move(batch));
    begin_synchronous_callback(cpu, batches.back());
    return true;
}

void Machine::call_module_entry(
    CPUContext& cpu, uint32_t function, uint32_t handle, uint32_t reason,
    std::function<void(CPUContext&, uint32_t)> complete) {
    call_guest_function(cpu, function, handle, reason, std::move(complete));
}

void Machine::call_guest_function(
    CPUContext& cpu, uint32_t function, uint32_t arg0, uint32_t arg1,
    std::function<void(CPUContext&, uint32_t)> complete, std::optional<uint32_t> arg2) {
    if (current_ == nullptr || &current_->cpu != &cpu) {
        throw std::logic_error("guest function requires the calling guest thread");
    }
    ensure_callback_return_address();
    image_.memory.validate(function, 4, cpu.pc, MemoryAccess::execute);
    SynchronousCallbacks batch{cpu, {{function, arg0}}, arg1, std::move(complete)};
    batch.saved.pc = cpu.lr;
    auto& callbacks = current_sync_batches();  // nxmpexit (word off: synchronous_callbacks_[address])
    callbacks.push_back(std::move(batch));
    begin_synchronous_callback(cpu, callbacks.back());
    if (arg2) cpu.gpr[5] = *arg2;
}

uint64_t Machine::cancel_pending_callbacks(uint32_t function) {
    if (function == 0) {
        return 0;
    }
    const size_t removed = std::erase_if(
        pending_callbacks_, [function](const PendingCallback& callback) {
            return callback.function == function;
        });
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_CANCEL_TRACE") != nullptr) {
        const bool active = active_callback_.has_value() &&
                            active_callback_->function == function;
        std::fprintf(stderr,
                     "CALLBACK cancel function=%08X removed=%zu remaining=%zu "
                     "active=%u\n",
                     function, removed, pending_callbacks_.size(),
                     active ? 1u : 0u);
    }
    return static_cast<uint64_t>(removed);
}

void Machine::begin_callback(Thread& candidate) {
    // fableF1: inside a host worker's pick, the callback set-up (AX mix) is its own phase. No-op otherwise.
    const schedphase::Nested phase(schedphase::kPick, schedphase::kCb);
    auto callback = pending_callbacks_.front();
    pending_callbacks_.pop_front();
    // nxcbgate kind counter (armed with the phase timer): begin_callback time per callback kind, under the gate.
    struct KindTimer {
        uint64_t t0;
        cbungated::Kind kind{cbungated::kOther};
        explicit KindTimer(bool on) : t0(on ? schedphase::g_clock() : 0) {}
        ~KindTimer() {
            if (t0 != 0) cbungated::add(schedphase::t_slot, kind, schedphase::g_clock() - t0);
        }
    } kind_timer(schedphase::t_armed);
    using Stage = CafeRuntime::AudioCallbackStage;
    kind_timer.kind = callback.audio_stage == Stage::begin   ? cbungated::kBegin
                      : callback.audio_stage == Stage::aux   ? cbungated::kAux
                      : callback.audio_stage == Stage::final ? cbungated::kFinal
                      : cafe_runtime_.is_audio_frame_callback(callback.function) ? cbungated::kAxFrame
                                                                                 : cbungated::kOther;
    // nxcbgate NWIIU_CB_UNGATED (runtime/cb_ungated.h): on a host worker, leave the AX stage work for the worker
    // to run after it drops the gate and before this thread's slice. Everything else here stays under the gate.
    const cbungated::Mode ungated = cbungated::t_worker && cafe_runtime_.ax_lock() ? cbungated::mode()
                                                                                    : cbungated::Mode::off;
    cbungated::t_job = {};
    if (callback.audio_stage != CafeRuntime::AudioCallbackStage::none) {
        if (callback.audio_generation != cafe_runtime_.audio_generation()) {
            return;
        }
        if (!cafe_runtime_.audio_callback_current(
                callback.audio_stage, callback.argument, callback.function,
                callback.extra_arguments[0])) {
            callback.function = callback_return_address_;
            callback.audio_callback_valid = false;
        }
        if (ungated != cbungated::Mode::off) {
            cbungated::t_job = {1, static_cast<uint8_t>(callback.audio_stage), callback.argument,
                                callback.audio_generation};
        } else {
            cafe_runtime_.begin_audio_callback(callback.audio_stage, callback.argument);
        }
    } else if (ungated == cbungated::Mode::all && CafeRuntime::prepare_audio_frame_works(callback.argument)) {
        cbungated::t_job = {2, 0, callback.argument, cafe_runtime_.audio_generation()};
    } else {
        cafe_runtime_.prepare_audio_frame(callback.argument);
    }
    if (callback_trace_enabled(callback.function)) {
        std::fprintf(stderr,
                     "CALLBACK begin function=%08X thread=%08X saved_pc=%08X "
                     "sp=%08X r3=%08X argument=%08X queue_depth=%zu\n",
                     callback.function, candidate.address, candidate.cpu.pc,
                     candidate.cpu.gpr[1], candidate.cpu.gpr[3],
                     callback.argument, pending_callbacks_.size());
    }
    callback_saved_context_ = candidate.cpu;
    const auto synchronous = synchronous_callbacks_.find(candidate.address);
    borrowed_sync_depth_ = synchronous == synchronous_callbacks_.end()
        ? 0 : synchronous->second.size();
    active_callback_ = callback;
    const bool profile = cafe_runtime_.audio_profile();
    if (profile && !callback_cost_enabled_) {
        callback_costs_.clear();
        callback_cost_reports_ = 0;
        callback_cost_report_ns_ = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    callback_cost_enabled_ = profile;
    // Bound both reporting and collection if an experiment is left enabled.
    // The elapsed interval includes guest scheduling; it is callback latency,
    // not exclusive CPU time.
    if (profile && callback_cost_reports_ < 32 &&
        callback.function < 0xC0000000 &&
        (callback_costs_.size() < 64 || callback_costs_.contains(callback.function))) {
        active_callback_->profile_start_instruction = candidate.cpu.instruction_count;
        active_callback_->profile_start_ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    callback_thread_address_ = candidate.address;
    borrowed_thread_.store(candidate.address, std::memory_order_release);  // nxmpexit
    // a callback borrows a guest thread at an arbitrary instruction,
    // possibly inside a function prologue (LR already stored in the caller
    // frame slot 4(r1), stwu not yet run). The callback prologue would
    // overwrite that slot, so the interrupted function later returned into the
    // exit stub (thread died, main hung waiting for it). Real hardware runs
    // callbacks on a separate context; give it a fresh frame below the
    // interrupted stack (gap), restored by return_from_callback.
    if (NWII_CACHED_GETENV("NWIIU_CALLBACK_SHARED_STACK") == nullptr) {
        const uint32_t sp = (candidate.cpu.gpr[1] - 0x400u) & ~0xFu;
        image_.memory.write32(sp, 0, candidate.cpu.pc);
        candidate.cpu.gpr[1] = sp;
    }
    candidate.cpu.pc = callback.function;
    candidate.cpu.lr = callback_return_address_;
    candidate.cpu.gpr[3] = callback.argument;
    if (callback.audio_stage != CafeRuntime::AudioCallbackStage::none ||
        callback.extra_arguments_set) {
        candidate.cpu.gpr[4] = callback.extra_arguments[0];
        candidate.cpu.gpr[5] = callback.extra_arguments[1];
    }
    if (callback.r6_argument) {
        candidate.cpu.gpr[6] = *callback.r6_argument;
    }
}

bool Machine::return_from_callback() {
    if (current_ == nullptr) {
        return false;
    }
    const auto synchronous = synchronous_callbacks_.find(current_->address);
    const bool borrowed = callback_saved_context_ &&
                          current_->address == callback_thread_address_;
    // nxmalloc: with NWIIU_NX_MALLOC=1 a thread's (empty) batch vector stays in the map, so test for a batch.
    t_last_return_sync_ = false;
    t_sync_direct_ = false;
    if (synchronous != synchronous_callbacks_.end() && !synchronous->second.empty() &&
        (!borrowed || synchronous->second.size() > borrowed_sync_depth_)) {
        t_last_return_sync_ = true;  // nxslice
        auto& batch = synchronous->second.back();
        if (batch.fast != 0) exitfast::counters().gated.fetch_add(1, std::memory_order_relaxed);  // nxmpexit
        if (sliceprobe::on() && !batch.calls.empty())
            sliceprobe::note_exit_callback(sliceprobe::Cause::sync, batch.calls.front().first);
        batch.calls.pop_front();
        if (!batch.calls.empty()) {
            begin_synchronous_callback(current_->cpu, batch);
        } else {
            const uint32_t result = current_->cpu.gpr[3];
            auto complete = std::move(batch.complete);
            restore_guest_context(current_->cpu, std::move(batch.saved));  // nxreview24
            synchronous->second.pop_back();
            if (synchronous->second.empty() && !nxmalloc::on() && !exitfast::on()) {
                // nxmalloc keeps the entry: no map node + vector allocation per default-heap hook / MP task.
                synchronous_callbacks_.erase(synchronous);
            }
            if (complete) {
                complete(current_->cpu, result);
            }
        }
        // nxsyncdirect: the next step / the caller goes on in this slice; no requeue, no wake-up, no round.
        if (sliceinline::direct() != 0 && sync_direct_ok()) {
            t_sync_direct_ = true;
            return true;
        }
        enqueue(*current_);
        return true;
    }
    if (current_ == nullptr || !callback_saved_context_ ||
        current_->address != callback_thread_address_) {
        return false;
    }
    if (sliceprobe::on()) {
        using Stage = CafeRuntime::AudioCallbackStage;
        const Stage stage = active_callback_->audio_stage;
        sliceprobe::note_exit_callback(stage == Stage::begin   ? sliceprobe::Cause::cb_begin
                                       : stage == Stage::aux   ? sliceprobe::Cause::cb_aux
                                       : stage == Stage::final ? sliceprobe::Cause::cb_final
                                                               : sliceprobe::Cause::cb_other,
                                       active_callback_->function);
    }
    if (callback_trace_enabled(active_callback_->function)) {
        std::fprintf(stderr,
                     "CALLBACK return function=%08X thread=%08X argument=%08X "
                     "callback_pc=%08X restore_pc=%08X sp=%08X r3=%08X\n",
                     active_callback_->function, current_->address,
                     active_callback_->argument, current_->cpu.pc,
                     callback_saved_context_->pc,
                     callback_saved_context_->gpr[1],
                     callback_saved_context_->gpr[3]);
    }
    if (active_callback_->profile_start_ns != 0) {
        const uint64_t now = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        auto& cost = callback_costs_[active_callback_->function];
        ++cost.calls;
        cost.instructions += current_->cpu.instruction_count - active_callback_->profile_start_instruction;
        cost.wall_ns += now - active_callback_->profile_start_ns;
        if (callback_cost_reports_ < 32 && now - callback_cost_report_ns_ >= 2'000'000'000) {
            for (const auto& [function, totals] : callback_costs_) {
                std::fprintf(stderr,
                    "AUDIO-CALL-COST function=%08X calls=%llu guest_insns=%llu wall_ms=%.3f\n",
                    function, static_cast<unsigned long long>(totals.calls),
                    static_cast<unsigned long long>(totals.instructions), totals.wall_ns / 1e6);
            }
            ++callback_cost_reports_;
            callback_cost_report_ns_ = now;
        }
    }
    if (active_callback_->audio_stage != CafeRuntime::AudioCallbackStage::none) {
        if (active_callback_->audio_generation == cafe_runtime_.audio_generation() &&
            (active_callback_->audio_stage != CafeRuntime::AudioCallbackStage::aux ||
             active_callback_->audio_callback_valid)) {
            cafe_runtime_.end_audio_callback(active_callback_->audio_stage,
                                              active_callback_->argument);
        }
    } else {
        cafe_runtime_.capture_audio_frame(active_callback_->argument);
    }
    // nxpark: an FS async completion callback (queue_callback_args4) has now run; what it published (request
    // state words, flags) may end a parked poll. Audio / alarm callbacks are not events (too frequent).
    const bool fs_completion = active_callback_->r6_argument.has_value();
    restore_guest_context(current_->cpu, std::move(*callback_saved_context_));  // nxreview24
    callback_saved_context_.reset();
    active_callback_.reset();
    callback_thread_address_ = 0;
    borrowed_thread_.store(0, std::memory_order_release);  // nxmpexit
    if (ax_worker_ && current_->address == abi::kAxFrameThread) {
        current_->state = ThreadState::suspended;
        coreinit_.set_thread_state(current_->address, 0);
    } else {
        enqueue(*current_);
    }
    if (fs_completion) coreinit_.park_event(0);
    return true;
}


ExecutionStop Machine::scheduler_stop(StopCategory category, const char* reason,
                                      uint64_t instruction_count) const {
    ExecutionStop stop;
    stop.category = category;
    stop.reason = reason;
    stop.instruction_count = instruction_count;
    if (!threads_.empty()) {
        const auto& cpu = last_active_thread_ == 0
                              ? threads_.front().cpu
                              : thread(last_active_thread_).cpu;
        if (NWII_CACHED_GETENV("NWIIU_STOP_CONTEXT") != nullptr) {
            static uint64_t next_report = 250'000'000;
            if (cpu.instruction_count >= next_report) {
                uint32_t ready_threads = 0;
                uint32_t waiting_threads = 0;
                for (const auto& candidate : threads_) {
                    ready_threads += candidate.state == ThreadState::ready;
                    waiting_threads +=
                        candidate.state == ThreadState::waiting;
                }
                const uint32_t wait_object = cpu.gpr[31];
                uint32_t nested_object = 0;
                uint8_t wait_flag = 0xFF;
                uint8_t nested_wait_flag = 0xFF;
                try {
                    wait_flag = image_.memory.read8(wait_object + 0x77,
                                                    cpu.pc);
                    nested_object = image_.memory.read32(wait_object,
                                                         cpu.pc);
                    if (nested_object != 0) {
                        nested_wait_flag = image_.memory.read8(
                            nested_object + 0x77, cpu.pc);
                    }
                } catch (const GuestFault&) {
                }
                std::fprintf(stderr,
                             "GUEST_PROGRESS thread=%08X pc=%08X lr=%08X "
                             "r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X "
                             "r8=%08X r9=%08X r10=%08X "
                             "priority=%d ready=%u waiting=%u "
                             "wait_object=%08X flag=%02X nested=%08X "
                             "nested_flag=%02X instructions=%llu\n",
                             last_active_thread_, cpu.pc, cpu.lr, cpu.gpr[3],
                             cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], cpu.gpr[7],
                             cpu.gpr[8], cpu.gpr[9], cpu.gpr[10],
                             thread(last_active_thread_).priority,
                             ready_threads, waiting_threads, wait_object,
                             wait_flag, nested_object, nested_wait_flag,
                             static_cast<unsigned long long>(
                                 cpu.instruction_count));
                const auto& gpu = cafe_runtime_.gx2().state();
                std::fprintf(
                    stderr,
                    "GUEST_GPU draws=%llu swaps=%u flips=%u vsync=%llu\n",
                    static_cast<unsigned long long>(gpu.draw_count),
                    gpu.swap_count, gpu.flip_count,
                    static_cast<unsigned long long>(gpu.vsync_wait_count));
                const auto& color = gpu.color_buffers[0];
                const auto& attribute = gpu.attribute_buffers[0];
                std::fprintf(
                    stderr,
                    "GUEST_GPU_STATE color=%u/%08X+%08X attribute=%u/"
                    "%08X+%08X/%u shaders=%08X,%08X,%08X "
                    "draw=%u/%u/%u scan_copy=%llu/%u/%08X\n",
                    color.valid, color.args[0], color.args[1],
                    attribute.valid, attribute.address, attribute.size,
                    attribute.stride, gpu.vertex_shader_address,
                    gpu.pixel_shader_address, gpu.fetch_shader_address,
                    gpu.last_draw.valid, gpu.last_draw.mode,
                    gpu.last_draw.count,
                    static_cast<unsigned long long>(gpu.scan_copy_count),
                    gpu.last_scan_copy.valid, gpu.last_scan_copy.args[0]);
                for (const auto& candidate : threads_) {
                    const uint32_t event_address =
                        candidate.wait_object != 0
                            ? candidate.wait_object
                            : candidate.cpu.gpr[3];
                    uint32_t event_value = 0xFFFFFFFF;
                    uint32_t event_mode = 0xFFFFFFFF;
                    if (event_address != 0 &&
                        (candidate.wait_object != 0 ||
                         candidate.cpu.pc == 0xC00047C0)) {
                        try {
                            event_value = image_.memory.read32(
                                event_address + 0x0C, candidate.cpu.pc);
                            event_mode = image_.memory.read32(
                                event_address + 0x20, candidate.cpu.pc);
                        } catch (const GuestFault&) {
                        }
                    }
                    std::fprintf(
                        stderr,
                        "GUEST_THREAD address=%08X priority=%d state=%u "
                        "pc=%08X lr=%08X r3=%08X r29=%08X r30=%08X "
                        "r31=%08X entry=%08X wait=%08X "
                        "event=%08X value=%08X mode=%08X affinity=%02X\n",
                        candidate.address, candidate.priority,
                        static_cast<unsigned>(candidate.state),
                        candidate.cpu.pc, candidate.cpu.lr,
                        candidate.cpu.gpr[3], candidate.cpu.gpr[29],
                        candidate.cpu.gpr[30], candidate.cpu.gpr[31],
                        image_.memory.read32(
                            candidate.address + abi::kOsThreadEntryOffset,
                            candidate.cpu.pc),
                        candidate.wait_object,
                        event_address, event_value, event_mode,
                        candidate.affinity);
                    if (candidate.cpu.pc >= 0x025E1F04 &&
                        candidate.cpu.pc <= 0x025E2130) {
                        uint32_t queue_head = 0;
                        uint8_t queue_flag = 0xFF;
                        try {
                            queue_head = image_.memory.read32(
                                candidate.cpu.gpr[31], candidate.cpu.pc);
                            if (queue_head != 0) {
                                queue_flag = image_.memory.read8(
                                    queue_head + 0x77, candidate.cpu.pc);
                            }
                        } catch (const GuestFault&) {
                        }
                        std::fprintf(
                            stderr,
                            "GUEST_SPIN_QUEUE thread=%08X object=%08X "
                            "head=%08X flag=%02X\n",
                            candidate.address, candidate.cpu.gpr[31],
                            queue_head, queue_flag);
                    }
                    if (candidate.cpu.lr == 0x02379AC0) {
                        uint32_t condition_object = 0;
                        uint8_t condition_ready = 0xFF;
                        uint8_t condition_pending = 0xFF;
                        uint32_t phase_a = 0xFFFFFFFF;
                        uint32_t phase_b = 0xFFFFFFFF;
                        try {
                            condition_object = image_.memory.read32(
                                candidate.cpu.gpr[29], candidate.cpu.pc);
                            if (condition_object != 0) {
                                condition_ready = image_.memory.read8(
                                    condition_object, candidate.cpu.pc);
                                condition_pending = image_.memory.read8(
                                    condition_object + 1, candidate.cpu.pc);
                            }
                            phase_a = image_.memory.read32(
                                candidate.cpu.gpr[30] + 0x80,
                                candidate.cpu.pc);
                            phase_b = image_.memory.read32(
                                candidate.cpu.gpr[30] + 0x84,
                                candidate.cpu.pc);
                        } catch (const GuestFault&) {
                        }
                        std::fprintf(
                            stderr,
                            "GUEST_WAIT_CONTEXT thread=%08X obj=%08X "
                            "flags=%02X/%02X phase=%08X/%08X\n",
                            candidate.address, condition_object,
                            condition_ready, condition_pending, phase_a,
                            phase_b);
                        std::fprintf(stderr,
                                     "GUEST_WAIT_WORDS thread=%08X",
                                     candidate.address);
                        for (uint32_t offset = 0; offset < 0x80;
                             offset += 4) {
                            uint32_t word = 0xFFFFFFFF;
                            try {
                                word = image_.memory.read32(
                                    condition_object + offset,
                                    candidate.cpu.pc);
                            } catch (const GuestFault&) {
                            }
                            std::fprintf(stderr, " %08X", word);
                        }
                        std::fprintf(stderr, "\n");
                    }
                }
                next_report += 250'000'000;
            }
        }
        stop.pc = cpu.pc;
        stop.lr = cpu.lr;
        stop.history_size = cpu.history_size;
        const size_t oldest =
            (cpu.history_cursor + cpu.pc_history.size() - cpu.history_size) %
            cpu.pc_history.size();
        for (size_t index = 0; index < cpu.history_size; ++index) {
            stop.history[index] =
                cpu.pc_history[(oldest + index) % cpu.pc_history.size()];
        }
    }
    executor_.snapshot_trace(stop, last_active_thread_);
    return stop;
}

ExecutionStop Machine::run(uint64_t global_instruction_budget,
                           uint64_t quantum) {
    if (quantum == 0) {
        throw std::invalid_argument("scheduler quantum must be positive");
    }
    // nustate: the run boundary is the save-state safe point (savestate.h).
    if (!coop_guest_thread_ && savestate::enabled()) {
        savestate::at_run_boundary(*this);
    }
    if (host_thread_count_ != 0) {
        return run_host_threads(global_instruction_budget, quantum);
    }
    if (!coop_guest_thread_ && cafe_runtime_.gx2().async_render()) {
        return run_coop_async(global_instruction_budget, quantum);
    }
    const char* carry = NWII_CACHED_GETENV("NWIIU_CORE_BUDGET");
    const bool share_budget = carry && std::string_view(carry) == "1";
    CafeTurnBudget turns;
    uint64_t executed = 0;
    const bool sync_trace = NWII_CACHED_GETENV("NWIIU_CS_SYNC_TRACE") != nullptr;
    constexpr std::array<uint32_t, 12> sync_watch_addresses{
        0x2C5A23C3u, 0x4DEA63E8u, 0x4DEA63E9u,
        0x4DEA6424u, 0x4DEA6448u, 0x4DEA6498u,
        0x1054CA5Cu, 0x1054CA80u, 0x1054CA84u, 0x1054CA88u,
        0x1054CA8Cu, 0x10130744u};
    constexpr std::array<uint8_t, 12> sync_watch_widths{
        1, 1, 1, 4, 4, 4, 4, 4, 4, 4, 4, 4};
    std::array<uint32_t, sync_watch_addresses.size()> previous_sync_values{};
    previous_sync_values.fill(std::numeric_limits<uint32_t>::max());
    if (global_instruction_budget == 0) {
        return scheduler_stop(StopCategory::instruction_budget,
                              "global instruction budget exhausted", 0);
    }

    static const bool sig_dump_on = [] {
        if (NWII_CACHED_GETENV("NWIIU_DISPATCH_RING") != nullptr)
            std::signal(SIGUSR2, [](int) { g_dump_threads_req.store(true); });
        return true; }();
    (void)sig_dump_on;
    while (executed < global_instruction_budget) {
        if (g_dump_threads_req.exchange(false)) { std::cerr << "THREADDUMP\n"; dump_threads(std::cerr); std::cerr << std::dec; }
        service_thread_dump_request(*this);  // nxreview: cross-thread dump requests (runtime/thread_dump_request.h)
        wake_elapsed_sleepers();
        fire_due_alarms();
        // nxaudio4 NWIIU_AUDIO_DIRECT: AX service point (interrupt boundary); nxaudiodirect: not while a callback's
        // saved context is live
        if (cafe_runtime_.audio_point_installed()) {
            if (!callback_saved_context_) cafe_runtime_.audio_point();
            else audiopace::adapt_stats().skipped_cb.fetch_add(1, std::memory_order_relaxed);
        }
        current_ = select_ready();
        if (current_ == nullptr) {
            if (wake_earliest_sleeper()) {
                continue;
            }
            return scheduler_stop(StopCategory::deadlock,
                                  "Cafe scheduler deadlock", executed);
        }
        if (!pending_callbacks_.empty() && !callback_saved_context_) {
            const uint32_t owner = pending_callbacks_.front().owner_thread;
            const bool owner_blocked =
                owner == 0 || !has_thread(owner) ||
                (thread(owner).state != ThreadState::ready &&
                 thread(owner).state != ThreadState::running);
            if (owner_blocked) {
                const auto displaced_core = current_core_;
                if (auto* callback_thread = select_ready(owner)) {
                    if (share_budget && current_ != callback_thread &&
                        current_->affinity == (1u << displaced_core) &&
                        !pinned_threads_[displaced_core]) {
                        turns.displaced(displaced_core, current_->address);
                    }
                    current_ = callback_thread;
                    begin_callback(*current_);
                }
            }
        }
        current_->state = ThreadState::running;
        coreinit_.set_thread_state(current_->address, abi::kThreadRunning);
        last_active_thread_ = current_->address;
        timeline::dispatched(this, current_->address);

        const uint64_t remaining = global_instruction_budget - executed;
        const auto core = current_core_;
        const bool eligible = share_budget && current_->affinity == (1u << core) &&
                           !pinned_threads_[core] && current_->address != callback_thread_address_;
        const uint64_t allowance = turns.allowance(
            core, current_->address, quantum, remaining, eligible);
        const uint64_t before = current_->cpu.instruction_count;
        slice_start_instruction_count_ = before;
        const uint64_t endpoint =
            before > std::numeric_limits<uint64_t>::max() - allowance
                ? std::numeric_limits<uint64_t>::max()
                : before + allowance;
        const auto profile_start = startup_trace::enabled()
            ? startup_trace::Clock::now() : startup_trace::Clock::time_point{};
        const uint32_t profile_pc = current_->cpu.pc;
        const uint64_t cost_t0 = framecost::on() ? framecost::now_ns() : 0;
        auto slice = executor_.run_slice(current_->cpu, endpoint,
                                         current_->address);
        if (cost_t0 != 0) {  // pmspike NWIIU_FRAME_COST: per-core / per-thread slice time
            framecost::add_slice(current_core_, current_->address,
                                 framecost::now_ns() - cost_t0);
        }
        if (startup_trace::enabled()) {
            static thread_local std::map<std::pair<uint32_t, uint32_t>, double> costs;
            static thread_local double last_report = 0;
            const double ms = std::chrono::duration<double, std::milli>(
                startup_trace::Clock::now() - profile_start).count();
            costs[{current_->address, profile_pc}] += ms;
            const double now = startup_trace::elapsed_ms();
            if (now - last_report >= 1000) {
                std::vector<std::pair<std::pair<uint32_t, uint32_t>, double>> ranked(costs.begin(), costs.end());
                std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                std::fprintf(stderr, "STARTUP-SLICES t_ms=%.3f window_ms=%.3f", now, now - last_report);
                for (size_t i = 0; i < std::min<size_t>(8, ranked.size()); ++i) {
                    std::fprintf(stderr, " thread=%08X pc=%08X ms=%.3f", ranked[i].first.first, ranked[i].first.second, ranked[i].second);
                }
                std::fputc('\n', stderr);
                dump_threads(std::cerr);
                costs.clear(); last_report = now;
            }
        }
        const uint64_t delta = current_->cpu.instruction_count - before;
        if (eligible && slice.category == SliceCategory::reschedule) {
            turns.rescheduled(core, current_->address, delta, quantum);
        }
        executed += delta;
        coreinit_.advance_ticks(delta);

        if (sync_trace) {
            static uint32_t last_sync_method_sample =
                std::numeric_limits<uint32_t>::max();
            const uint32_t sync_vtable_entry =
                image_.memory.read32(0x10130744u, current_->cpu.pc);
            if (sync_vtable_entry != 0) {
                const uint32_t dispatch_object = image_.memory.read32(
                    sync_vtable_entry + 4, current_->cpu.pc);
                if (dispatch_object != 0) {
                    const uint32_t method = image_.memory.read32(
                        dispatch_object + 20, current_->cpu.pc);
                    if (method != 0 && method != last_sync_method_sample) {
                        std::fprintf(stderr,
                                     "CS_SYNC_METHOD_SAMPLE thread=%08X pc=%08X "
                                     "vtable=%08X dispatch=%08X "
                                     "method=%08X\n",
                                     current_->address, current_->cpu.pc,
                                     sync_vtable_entry, dispatch_object,
                                     method);
                        last_sync_method_sample = method;
                    }
                }
            }
            for (size_t index = 0; index < sync_watch_addresses.size();
                 ++index) {
                const uint32_t address = sync_watch_addresses[index];
                uint32_t value = 0;
                try {
                    value = sync_watch_widths[index] == 1
                                ? image_.memory.read8(address, current_->cpu.pc)
                                : image_.memory.read32(address,
                                                       current_->cpu.pc);
                } catch (const GuestFault&) {
                    continue;
                }
                if (value != previous_sync_values[index]) {
                    std::fprintf(stderr,
                                 "CS_SYNC_STATE thread=%08X pc=%08X "
                                 "address=%08X width=%u value=%08X\n",
                                 current_->address, current_->cpu.pc, address,
                                 sync_watch_widths[index], value);
                    previous_sync_values[index] = value;
                }
            }
        }

        if (slice.category == SliceCategory::terminal) {
            if (slice.terminal->category == StopCategory::guest_exit) {
                finish_thread(*current_);
            }
            current_ = nullptr;
            slice.terminal->instruction_count = executed;
            return *slice.terminal;
        }
        publish_os_context(*current_);  // asa-gcctx: the slice is over, the thread stops running here
        if (current_->state == ThreadState::running) {
            enqueue(*current_);
        }
        // NWIIU_IDLE_SKIP=1 (default off). Guest worker threads that
        // poll a flag with OSYieldThread never block, so virtual time (one
        // tick per executed instruction) only advances by burning host CPU on
        // their spin loops while the game sleeps in GX2WaitForVsync / OSSleep.
        // When every runnable thread keeps ending tiny slices, nothing makes
        // progress: jump virtual time to the earliest sleeper instead.
        {
            static const bool idle_skip =
                NWII_CACHED_GETENV("NWIIU_IDLE_SKIP") != nullptr;
            if (idle_skip) {
                static uint32_t spin_streak = 0;
                if (slice.category == SliceCategory::reschedule && delta < 600) {
                    uint32_t live = 0;
                    for (const auto& t : threads_) {
                        if (t.state != ThreadState::waiting &&
                            t.state != ThreadState::moribund) {
                            ++live;
                        }
                    }
                    if (++spin_streak >= 4 * (live == 0 ? 1 : live)) {
                        spin_streak = 0;
                        Thread* earliest = nullptr;
                        for (auto& t : threads_) {
                            if (t.state == ThreadState::waiting && t.sleeping &&
                                (earliest == nullptr ||
                                 t.wake_tick < earliest->wake_tick)) {
                                earliest = &t;
                            }
                        }
                        const bool tied =
                            clock_tie_ != nullptr && clock_tie_->started();
                        const uint64_t now =
                            tied ? clock_tie_->target_ticks() : coreinit_.ticks();
                        // yoshistall: bound the jump while the clock is tied
                        // to wall time (runtime/idle_skip.h).
                        static const int64_t tied_us = idleskip::parse_tied_us(
                            NWII_CACHED_GETENV("NWIIU_IDLE_SKIP_TIED_US"));
                        const int64_t tied_cap =
                            tied_us < 0 ? -1
                                        : tied_us * static_cast<int64_t>(
                                                        abi::kBusClockSpeed / 4) /
                                              1'000'000;
                        // NWIIU_ALARM_FIRE spin-waits use the alarm tick.
                        const uint64_t target = idleskip::jump_target(
                            now, earliest != nullptr ? earliest->wake_tick : 0,
                            coreinit_.next_alarm_tick(), tied, tied_cap);
                        if (target != 0) {
                            idle_skip_jump_ = true;
                            advance_idle_to(target);
                            idle_skip_jump_ = false;
                        }
                    }
                } else {
                    spin_streak = 0;
                }
            }
        }
        current_ = nullptr;
        // nustate: a save waits for the next completed swap; end this run()
        // there so the state is taken at the following run boundary.
        if (savestate::armed() &&
            savestate::should_stop(cafe_runtime_.gx2().state().swap_count)) {
            break;
        }
    }

    return scheduler_stop(StopCategory::instruction_budget,
                          "global instruction budget exhausted", executed);
}

uint32_t Machine::thread_of_cpu(const CPUContext* cpu) const {
    for (const auto& t : threads_)
        if (&t.cpu == cpu) return t.address;
    return 0;
}

uint32_t Machine::current_thread_address() const {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    return current_->address;
}

uint32_t Machine::current_thread_address_or_zero() {
    return current_ == nullptr ? 0 : current_->address;
}

void Machine::note_thin_lock(uint32_t mutex) {
    if (current_ == nullptr) return;
    auto& t = *current_;
    for (uint8_t i = 0; i < t.thin_lock_n; ++i)
        if (t.thin_locks[i] == mutex) return;
    if (t.thin_lock_n < kThinLockLog) t.thin_locks[t.thin_lock_n++] = mutex;
}

uint32_t Machine::current_core_id() const {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    return current_core_;
}

void Machine::pin_current_core() {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    if ((current_->pinned_core < 3 &&
         current_->pinned_core != current_core_) ||
        (pinned_threads_[current_core_] != 0 &&
         pinned_threads_[current_core_] != current_->address)) {
        throw std::logic_error("Cafe core already pinned");
    }
    current_->pinned_core = static_cast<uint8_t>(current_core_);
    pinned_threads_[current_core_] = current_->address;
    sched_changed();  // nxmpexit
}

void Machine::unpin_current_core() {
    if (current_ == nullptr || current_->pinned_core != current_core_ ||
        pinned_threads_[current_core_] != current_->address) {
        throw std::logic_error("Cafe thread is not pinned to this core");
    }
    pinned_threads_[current_core_] = 0;
    current_->pinned_core = 0xFF;
    sched_changed();  // nxmpexit
}

int32_t Machine::current_thread_priority() const {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    return current_->priority;
}

uint64_t Machine::current_time_ticks() const {
    // With wall-clock pacing, guest time is the shared Wii U timebase. The
    // host workers' instruction deltas measure aggregate CPU work across
    // cores, so using them as clock ticks would make OS time run faster when
    // several guest cores are busy at once.
    if (clock_tie_ != nullptr && clock_tie_->started()) {
        return clock_tie_->target_ticks();
    }
    if (current_ == nullptr) {
        return coreinit_.ticks();
    }
    return coreinit_.ticks() +
           (current_->cpu.instruction_count -
            slice_start_instruction_count_);
}

void Machine::clamp_clock_to_wall() {
    if (clock_tie_ == nullptr || !clock_tie_->started()) {
        return;
    }
    const uint64_t now = current_time_ticks();
    const uint64_t target = clock_tie_->clamp_forward(now);
    if (target > now) {
        coreinit_.advance_ticks(target - now);
    }
}

void Machine::advance_idle_to(uint64_t target) {
    const bool wall_clock = clock_tie_ != nullptr && clock_tie_->started();
    const uint64_t now =
        wall_clock ? clock_tie_->target_ticks() : coreinit_.ticks();
    if (target <= now) {
        return;
    }
    if (clock_tie_ != nullptr) {
        static const bool census_on =
            idlecensus::enabled(NWII_CACHED_GETENV("NWIIU_IDLE_WAIT_CENSUS"));
        const auto t0 = census_on ? std::chrono::steady_clock::now()
                                  : std::chrono::steady_clock::time_point{};
        const uint64_t want_us = (target - now) * 4 / (abi::kBusClockSpeed / 1'000'000);
        target = clock_tie_->idle_to(now, target);
        if (census_on) {
            static idlecensus::Census census;
            static auto last = std::chrono::steady_clock::now();
            const auto t1 = std::chrono::steady_clock::now();
            const uint64_t ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            census.jump(ns);
            const Thread* earliest = nullptr;
            for (const auto& t : threads_) {
                if (t.state != ThreadState::waiting) continue;
                if (t.sleeping) {
                    if (earliest == nullptr || t.wake_tick < earliest->wake_tick) earliest = &t;
                } else {
                    census.add('b', t.address, t.wait_object, ns);
                }
            }
            // k:0@1 = host sleep charged to an IDLE_SKIP jump (threads were
            // still runnable), k:0@0 = every thread waiting.
            census.add('k', 0, idle_skip_jump_ ? 1u : 0u, ns);
            if (earliest != nullptr) {
                census.add('s', earliest->address, earliest->cpu.lr, ns);
                // w:THREAD@BUCKET, bucket = log2 of the remaining guest sleep in us.
                uint32_t bucket = 0;
                while (bucket < 31 && (uint64_t{1} << (bucket + 1)) <= want_us) ++bucket;
                census.add('w', earliest->address, bucket, ns);
            }
            if (t1 - last >= std::chrono::seconds(2)) {
                // One name line per guest thread (OSSetThreadName pointer).
                static std::map<uint32_t, bool> named;
                for (const auto& t : threads_) {
                    if (named[t.address]) continue;
                    named[t.address] = true;
                    char name[48] = {};
                    try {
                        const uint32_t p = image_.memory.read32(
                            t.address + abi::kOsThreadNameOffset, 0);
                        for (uint32_t i = 0; p != 0 && i + 1 < sizeof name; ++i) {
                            const auto c = static_cast<char>(image_.memory.read8(p + i, 0));
                            if (c == '\0') break;
                            name[i] = (c >= 32 && c < 127) ? c : '?';
                        }
                    } catch (...) {
                    }
                    std::fprintf(stderr, "IDLE-WAIT-THREAD %08X prio=%d entry=%08X name=%s\n",
                                 t.address, t.priority,
                                 image_.memory.read32(t.address + abi::kOsThreadEntryOffset, 0),
                                 name[0] != '\0' ? name : "-");
                }
                std::fprintf(stderr, "%s\n", census.report(14).c_str());
                census.clear();
                last = t1;
            }
        }
        // Wall time is the guest clock while pacing is active. Sleeping until
        // the deadline advances it; adding the delta to instruction-count
        // ticks would reintroduce multicore time drift.
        if (wall_clock) {
            return;
        }
    }
    coreinit_.advance_ticks(target - now);
}

void Machine::block_current(uint32_t wait_object) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    block_thread(current_->address, wait_object);
}

void Machine::sleep_current_on(uint32_t wait_object, uint64_t delta_ticks) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    current_->state = ThreadState::waiting;
    current_->wait_object = wait_object;
    current_->sleeping = true;
    if (mpcensus::on()) census_block(image_, *current_);  // nxmpcensus
    sched_pinned_changed(*current_);  // nxmpexit
    const uint64_t now = current_time_ticks();
    current_->wake_tick =
        delta_ticks > std::numeric_limits<uint64_t>::max() - now
            ? std::numeric_limits<uint64_t>::max()
            : now + delta_ticks;
    note_sleep(current_->wake_tick);  // nxround
    coreinit_.set_thread_state(current_->address, abi::kThreadWaiting);
    trace_movie_thread(*current_, "sleep-on");
}

bool Machine::is_waiting_on(uint32_t thread_address,
                            uint32_t wait_object) const {
    const auto found = live_threads_.find(thread_address);
    return found != live_threads_.end() &&
           found->second->state == ThreadState::waiting &&
           found->second->wait_object == wait_object;
}

void Machine::exit_current(int32_t value) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    sliceprobe::note_thread_exit(current_->address);
    image_.memory.write32(
        current_->address + abi::kOsThreadExitValueOffset,
        static_cast<uint32_t>(value), current_->cpu.pc);
    if (NWII_CACHED_GETENV("NWIIU_THREAD_TRACE") != nullptr)
        std::fprintf(stderr, "THREAD-EXIT addr=%08X entry=%08X lr=%08X val=%d\n", current_->address,
                     image_.memory.read32(current_->address + abi::kOsThreadEntryOffset, current_->cpu.pc),
                     current_->cpu.lr, value);
    if (const char* tt = NWII_CACHED_GETENV("NWIIU_THREAD_TRACE"); tt != nullptr && tt[0] == 50)
        nwii_ring_dump_req.store(true);
    finish_thread(*current_);
}

void Machine::block_thread(uint32_t thread_address, uint32_t wait_object) {
    auto& blocked = thread(thread_address);
    if (blocked.state == ThreadState::moribund) {
        throw std::invalid_argument("cannot block moribund Cafe thread");
    }
    blocked.state = ThreadState::waiting;
    blocked.wait_object = wait_object;
    if (mpcensus::on()) census_block(image_, blocked);  // nxmpcensus
    sched_pinned_changed(blocked);  // nxmpexit
    if (roundskip::on()) skip_bump(7);  // yoshirounds: may be a running thread of another worker
    coreinit_.set_thread_state(blocked.address, abi::kThreadWaiting);
    trace_movie_thread(blocked, "block");
}

void Machine::wake_thread(uint32_t thread_address) {
    auto& woken = thread(thread_address);
    if (woken.state != ThreadState::waiting) {
        throw std::invalid_argument("Cafe thread is not waiting");
    }
    const bool can_run_on_another_core =
        current_ != nullptr &&
        (woken.affinity &
         static_cast<uint8_t>(7u & ~(1u << current_core_id()))) != 0;
    enqueue(woken);
    if (can_run_on_another_core && cross_core_wake_ == 0) {
        cross_core_wake_ = thread_address;
    }
}

bool Machine::release_rendezvous(uint32_t address, uint32_t arrivals) {
    // Commit each satisfied wait before the guest can reinitialize this
    // barrier. Retrying the import on wake could join the next generation.
    bool released = false;
    for (auto& peer : threads_) {
        if (peer.state != ThreadState::waiting || peer.wait_object != address ||
            peer.sleeping || peer.cpu.gpr[3] != address) continue;
        const auto call = image_.imports.find(peer.cpu.pc);
        if (call == image_.imports.end() || call->second.module != "coreinit" ||
            call->second.symbol != "OSWaitRendezvous") continue;
        const auto mask = peer.cpu.gpr[4] & 7u;
        if ((arrivals & mask) != mask) continue;
        peer.cpu.gpr[3] = 1;
        peer.cpu.pc = peer.cpu.lr;
        wake_thread(peer.address);
        released = true;
    }
    // nxslice NWIIU_NX_RENDEZVOUS_SPIN: what a spinning (registered, blocked) waiter polls off the gate.
    if (released) sliceinline::release_seq().fetch_add(1, std::memory_order_release);
    return released;
}

void Machine::wake_waiters(uint32_t wait_object) {
    for (auto& candidate : threads_) {
        if (candidate.state == ThreadState::waiting &&
            candidate.wait_object == wait_object) {
            enqueue(candidate);
        }
    }
}

void Machine::sleep_current(uint64_t delta_ticks) {
    sleep_current_until(current_time_ticks() + delta_ticks);
}

void Machine::sleep_current_until(uint64_t wake_tick) {
    if (current_ == nullptr) {
        throw std::logic_error("no current Cafe thread");
    }
    current_->state = ThreadState::waiting;
    current_->wait_object = 0;
    current_->sleeping = true;
    current_->wake_tick = wake_tick;
    note_sleep(wake_tick);  // nxround
    if (mpcensus::on()) census_block(image_, *current_);  // nxmpcensus
    sched_pinned_changed(*current_);  // nxmpexit
    coreinit_.set_thread_state(current_->address, abi::kThreadWaiting);
    trace_movie_thread(*current_, "sleep");
}

void Machine::fire_due_alarms() {
    if (!CafeCoreinit::alarm_fire_enabled() ||
        coreinit_.armed_alarm_count() == 0) {
        return;
    }
    const uint64_t now = t_skip_now_set_ ? t_skip_now_  // yoshirounds verify
                         : clock_tie_ != nullptr && clock_tie_->started()
                             ? clock_tie_->target_ticks()
                             : coreinit_.ticks();
    for (const auto& due : coreinit_.take_due_alarms(now)) {
        // Cafe runs alarm callbacks in interrupt context; borrow a ready
        // thread like the other external callbacks (r3 = the alarm).
        queue_callback(due.callback, due.alarm, true);
    }
}

void Machine::wake_elapsed_sleepers() {
    // nxround NWIIU_NX_ROUND_FAST (round_fast.h): below sleep_floor_ no sleeper is due (no sleeper at all: no clock
    // read either). verify: the old scan's verdict is checked, and it always runs.
    const int rf = roundfast::word();
    if (rf == 1 && sleep_floor_ == std::numeric_limits<uint64_t>::max()) {
        roundfast::counters().sleep_skip.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint64_t now = t_skip_now_set_ ? t_skip_now_  // yoshirounds verify
                         : clock_tie_ != nullptr && clock_tie_->started()
                             ? clock_tie_->target_ticks()
                             : coreinit_.ticks();
    const bool skip = now < sleep_floor_;
    if (rf == 1 && skip) {
        roundfast::counters().sleep_skip.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (rf != 0) roundfast::counters().sleep_scan.fetch_add(1, std::memory_order_relaxed);
    uint64_t floor = std::numeric_limits<uint64_t>::max();
    for (auto& candidate : threads_) {
        if (candidate.state == ThreadState::waiting && candidate.sleeping) {
            if (candidate.wake_tick <= now) {
                if (rf == 2 && skip) roundfast::note_mismatch("sleeper", 0, candidate.address, 0);
                enqueue(candidate);
            } else if (candidate.wake_tick < floor) {
                floor = candidate.wake_tick;
            }
        }
    }
    sleep_floor_ = floor;
}

// ---- nxround (round_fast.h) ----
void Machine::compact_ready_hint() {
    size_t kept = 0;
    for (Thread* t : ready_hint_) {
        if (t->state == ThreadState::ready) {
            ready_hint_[kept++] = t;
        } else {
            t->in_ready_hint = false;
        }
    }
    ready_hint_.resize(kept);
}

void Machine::track_new_thread() {
    Thread& t = threads_.back();
    t.order = static_cast<uint32_t>(threads_.size() - 1);
    t.in_ready_hint = false;
    if (t.state == ThreadState::ready) note_ready(t);
    if (roundskip::on()) skip_bump(7);  // yoshirounds: a new thread (maybe ready without enqueue)
}

void Machine::reindex_threads() {
    ready_hint_.clear();
    uint32_t order = 0;
    for (auto& t : threads_) {
        t.order = order++;
        t.in_ready_hint = false;
        if (t.state == ThreadState::ready) note_ready(t);
    }
    sleep_floor_ = 0;  // the next sleeper pass scans and recomputes it
    if (roundskip::on()) skip_bump(7);  // yoshirounds: a load replaced the thread table
}

bool Machine::wake_earliest_sleeper() {
    Thread* earliest = nullptr;
    for (auto& candidate : threads_) {
        if (candidate.state == ThreadState::waiting && candidate.sleeping &&
            (earliest == nullptr ||
             candidate.wake_tick < earliest->wake_tick)) {
            earliest = &candidate;
        }
    }
    if (earliest == nullptr) {
        return false;
    }
    {
        const schedphase::Nested phase(schedphase::kIdleRound, schedphase::kIdleSleep);
        advance_idle_to(earliest->wake_tick);
    }
    enqueue(*earliest);
    return true;
}
} // namespace nwii::runtime
