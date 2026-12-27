// coreinit MP task queues (MPInitTaskQ, MPEnqueTask, MPRunTasksFromTaskQ,
// ...): the CPU job API some titles use to spread work over worker threads.
// Semantics follow Cemu (coreinit_MPQueue.cpp): one global lock instead of
// the per-queue spinlock, counters in slot 1 of the per-core arrays, a task
// function called as func(data, size) with its result stored in the task.
// Task functions run on the calling guest thread through the machine's
// synchronous callback path; MPRunTasksFromTaskQ chains them one by one.
// No title-specific behaviour; only adds handlers for symbols nothing else
// registers.
#include "runtime/cafe_coreinit.h"
#include "runtime/cafe_runtime.h"
#include "runtime/machine.h"
#include "runtime/exit_fast.h"
#include "runtime/feat_registry.h"
#include "runtime/mp_ungated.h"
#include "runtime/mp_census.h"
#include "runtime/slice_inline.h"
#include "runtime/timed_park.h"
#include "runtime/rdv_ring.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include "runtime/frame_phases.h"  // nxcore2free
#include <vector>

namespace nwii::runtime {
namespace {
// MPTask (0x2C bytes).
constexpr uint32_t kTaskThis = 0x00;
constexpr uint32_t kTaskQueue = 0x04;
constexpr uint32_t kTaskState = 0x08;
constexpr uint32_t kTaskFunc = 0x0C;
constexpr uint32_t kTaskData = 0x10;
constexpr uint32_t kTaskSize = 0x14;
constexpr uint32_t kTaskResult = 0x18;
constexpr uint32_t kTaskCore = 0x1C;
constexpr uint32_t kTaskRuntime = 0x20;  // s64
constexpr uint32_t kTaskUserData = 0x28;
constexpr uint32_t kTaskBytes = 0x2C;
// MPTaskQ (0x50 bytes).
constexpr uint32_t kQThis = 0x00;
constexpr uint32_t kQState = 0x04;
constexpr uint32_t kQCount = 0x08;
constexpr uint32_t kQReady = 0x0C;
constexpr uint32_t kQRun = 0x10;
constexpr uint32_t kQDone = 0x14;   // u32[3]
constexpr uint32_t kQNext = 0x20;   // s32[3]
constexpr uint32_t kQEnd = 0x2C;    // s32[3]
constexpr uint32_t kQTasks = 0x38;
constexpr uint32_t kQCapacity = 0x3C;
constexpr uint32_t kQSpinlock = 0x40;
constexpr uint32_t kQBytes = 0x50;
// Cemu keeps every counter in core slot 1.
constexpr uint32_t kSlot = 4;
constexpr uint32_t kCoreCount = 3;

constexpr uint32_t kTaskInit = 1u << 0;
constexpr uint32_t kTaskReady = 1u << 1;
constexpr uint32_t kTaskRun = 1u << 2;
constexpr uint32_t kTaskDone = 1u << 3;

constexpr uint32_t kQInit = 1u << 0;
constexpr uint32_t kQRunState = 1u << 1;
constexpr uint32_t kQStopping = 1u << 2;
constexpr uint32_t kQStop = 1u << 3;
constexpr uint32_t kQDoneState = 1u << 4;

// Cemu sleeps a waiting thread 0.05 ms between polls of the queue state.
constexpr uint64_t kTicksPerSecond = abi::kBusClockSpeed / 4;
constexpr uint64_t kWaitPollTicks = kTicksPerSecond / 20000;
// nxtimedpark mpq: the safety re-poll of a blocked wait (2 ms).
constexpr uint64_t kRepollTicks = kTicksPerSecond * timedpark::kRepollUs / 1'000'000;

// Clamp the amount before adding it to the cursor. A caller can ask for
// all remaining work even when another worker has claimed a prefix.
constexpr uint32_t batch_end(uint32_t next, uint32_t end, uint32_t limit) {
    return next < end ? next + std::min(end - next, limit) : next;
}

constexpr uint64_t timeout_ticks(int64_t ns) {
    if (ns <= 0) return 0;
    constexpr uint64_t billion = 1'000'000'000;
    const auto duration = static_cast<uint64_t>(ns);
    return (duration / billion) * kTicksPerSecond +
           (duration % billion) * kTicksPerSecond / billion;
}

bool wait_satisfied(uint32_t state, uint32_t wait) {
    // Cemu MPWaitTaskQ: any requested state bit that is set ends the wait.
    return (wait & kQRunState && state & kQRunState) ||
           (wait & kQStop && state & kQStop) ||
           (wait & kQDoneState && state & kQDoneState) ||
           (wait & (kQRunState | kQStop | kQDoneState)) == 0;
}

// nxtimedpark NWIIU_NX_TIMED_PARK=mpq (timed_park.h): MPWaitTaskQ blocks on the queue. yoshirdv: no longer refused
// with RDV_DIRECT (the freeze was the dispatcher continuation, slice_inline.h).
bool mpq_event() { return timedpark::mpq(); }
// yoshigate NWIIU_NX_MP_UNGATED (mp_ungated.h): a gate-free fast handler (true = completed, false = declined untouched).
struct MpFast {
    std::function<bool(CPUContext&, GuestMemory&)> fn;
};
bool mp_fast_thunk(void* context, CPUContext& cpu, GuestMemory& memory) {
    return static_cast<MpFast*>(context)->fn(cpu, memory);
}
struct MpqWaiter {
    uint32_t thread{};
    uint32_t q{};
    uint32_t mask{};
    bool woken{};
};
} // namespace

void CafeCoreinit::register_mp_handlers(CafeRuntime& runtime) {
    auto r32 = [this](uint32_t base, uint32_t offset, uint32_t pc) {
        return abi::read_u32(memory_, base, offset, pc);
    };
    auto w32 = [this](uint32_t base, uint32_t offset, uint32_t value,
                      uint32_t pc) {
        abi::write_u32(memory_, base, offset, value, pc);
    };
    auto now = [this]() -> uint64_t {
        return machine_ != nullptr ? machine_->current_time_ticks() : 0;
    };
    auto core = [this]() -> uint32_t {
        return machine_ != nullptr ? machine_->current_core_id() : 1;
    };
    // nxmpexit NWIIU_NX_EXIT_FAST (exit_fast.h): MP task ends may complete without the big gate, so every MP handler
    // and the task completion also hold this queue lock (lock order: gate -> mp). Word off: never taken.
    // yoshigate NWIIU_NX_MP_UNGATED (mp_ungated.h): the MP fast handlers run holding only this lock, so it is taken with
    // either word.
    const bool mp_locked = exitfast::on() || mpungated::on();
    auto mp = std::make_shared<std::mutex>();
    auto mp_guard = [mp, mp_locked](bool completion) {
        std::unique_lock<std::mutex> lock(*mp, std::defer_lock);
        if (mp_locked && !(completion && exitfast::no_mp_lock_for_test().load(std::memory_order_relaxed)))
            lock.lock();
        return lock;
    };
    // yoshirdv diag NWIIU_NX_RDV_RING (rdv_ring.h): one ring event per MP import (args, result, queue words after).
    auto ring_mp = [this](const char* symbol, uint32_t r3, uint32_t r4, uint32_t out, uint32_t how) {
        const size_t n = std::strlen(symbol);
        const char t[5] = {symbol[2], symbol[3], symbol[4], symbol[n - 1], 0};
        uint32_t st = 0, ef = 0, rf = 0;
        const bool queue = symbol[n - 1] == 'Q' || std::strncmp(symbol, "MPDeque", 7) == 0 ||
                           std::strncmp(symbol, "MPWaitTaskQ", 11) == 0;
        if (queue && r3 != 0) {
            try {
                st = abi::read_u32(memory_, r3, kQState, 0);
                ef = abi::read_u32(memory_, r3, kQCount, 0) | abi::read_u32(memory_, r3, kQDone + kSlot, 0) << 16;
                rf = abi::read_u32(memory_, r3, kQRun, 0) | abi::read_u32(memory_, r3, kQNext + kSlot, 0) << 10 |
                     abi::read_u32(memory_, r3, kQEnd + kSlot, 0) << 20;
            } catch (...) {
            }
        }
        rdvring::note(rdvring::tag(t), machine_ != nullptr ? machine_->current_thread_address() : 0,
                      machine_ != nullptr ? machine_->current_core_id() : 9, r3, r4, out, st | how << 16, ef, rf);
    };
    // Repeated polls (a reschedule of the same thread on the same object) are kept once.
    auto ring_last = std::make_shared<std::array<std::atomic<uint64_t>, 64>>();
    auto ring_wrap = [this, ring_mp, ring_last](const char* symbol, HleHandler handler) -> HleHandler {
        if (!rdvring::on()) return handler;
        return [this, ring_mp, ring_last, symbol, handler = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
            const uint32_t r3 = cpu.gpr[3], r4 = cpu.gpr[4];
            const uint32_t thread = machine_ != nullptr ? machine_->current_thread_address() : 0;
            if (machine_ != nullptr && machine_->thread_of_cpu(&cpu) != thread)  // cpu of another thread than current_
                rdvring::note(rdvring::tag("XCPU"), thread, machine_->current_core_id(), machine_->thread_of_cpu(&cpu),
                              cpu.pc, cpu.lr, r3);
            const HleAction a = handler(cpu, memory);
            auto& last = (*ring_last)[(thread * 2654435761u) >> 26];  // 6-bit multiplicative hash
            const uint64_t key = uint64_t{thread} << 32 | r3;
            if (a == HleAction::reschedule) {
                if (last.exchange(key, std::memory_order_relaxed) == key) return a;
            } else {
                last.store(0, std::memory_order_relaxed);
            }
            ring_mp(symbol, r3, r4, cpu.gpr[3],
                    0x100u | static_cast<uint32_t>(a) |
                        (machine_ != nullptr && machine_->thread_of_cpu(&cpu) != thread ? 0x8000u : 0u));
            return a;
        };
    };
    auto reg = [&runtime, mp_guard, mp_locked, ring_wrap](const char* module, const char* symbol, HleHandler handler) {
        handler = ring_wrap(symbol, std::move(handler));
        if (!mp_locked) {  // words off: the handler as registered before
            runtime.register_handler(module, symbol, std::move(handler));
            return;
        }
        runtime.register_handler(module, symbol,
                                 [mp_guard, handler = std::move(handler)](CPUContext& cpu, GuestMemory& memory) {
                                     const auto lock = mp_guard(false);
                                     return handler(cpu, memory);
                                 });
    };
    // yoshigate NWIIU_NX_MP_UNGATED: bind a gate-free fast handler next to module::symbol (lean import path only). `fn` runs
    // holding the MP lock; it returns false without touching anything when the call needs the gated handler.
    auto fasts = std::make_shared<std::vector<std::unique_ptr<MpFast>>>();
    mp_fast_keepalive_ = fasts;
    auto fast = [&runtime, mp, fasts, ring_mp](const char* symbol, std::function<bool(CPUContext&, GuestMemory&)> fn) {
        if (!mpungated::on()) return;
        auto f = std::make_unique<MpFast>();
        f->fn = [mp, fn = std::move(fn), ring_mp, symbol](CPUContext& cpu, GuestMemory& memory) {
            std::unique_lock<std::mutex> lock(*mp, std::defer_lock);
            if (!mpungated::no_mp_lock_for_test().load(std::memory_order_relaxed)) lock.lock();
            const uint32_t r3 = cpu.gpr[3], r4 = cpu.gpr[4];
            const bool done = fn(cpu, memory);
            if (done && rdvring::on()) ring_mp(symbol, r3, r4, cpu.gpr[3], 0x200u);
            auto& c = mpungated::counters();
            if (done) {
                c.ungated.fetch_add(1, std::memory_order_relaxed);
                feat::use(feat::mp_ungated_calls);  // featlog evidence
            } else {
                c.declined.fetch_add(1, std::memory_order_relaxed);
            }
            return done;
        };
        runtime.register_fast_handler("coreinit", symbol, {&mp_fast_thunk, f.get()});
        fasts->push_back(std::move(f));
    };
    // The handler itself, for imports whose every path only reads / writes MP objects and returns through lr.
    // `when` (optional) is checked first and must read nothing: false = decline.
    auto reg_fast = [reg, fast](const char* symbol, HleHandler handler, std::function<bool()> when = {}) {
        fast(symbol, [handler, when](CPUContext& cpu, GuestMemory& memory) {
            if (when && !when()) return false;
            handler(cpu, memory);
            return true;
        });
        reg("coreinit", symbol, std::move(handler));
    };

    // nxtimedpark mpq: blocked MPWaitTaskQ waiters (under the gate, + the MP lock when EXIT_FAST is on).
    auto mpq_waiters = std::make_shared<std::vector<MpqWaiter>>();
    // After a kQState write: wake the blocked waiters of q whose mask the new state meets. Entries of threads that no
    // longer wait on q (woken by the re-poll time-out, not yet back in the handler) are dropped: the handler then
    // sees no entry and simply re-checks. Never from an ungated completion (it cannot enqueue; the Dekker pair in
    // timed_park.h keeps blocked waiters and ungated completions apart).
    auto mpq_notify = [this, mpq_waiters](uint32_t q, uint32_t state) {
        if (timedpark::t_offgate() || mpq_waiters->empty() || machine_ == nullptr ||
            timedpark::no_wake_for_test().load(std::memory_order_relaxed))
            return;
        auto& list = *mpq_waiters;
        for (size_t i = 0; i < list.size();) {
            auto& e = list[i];
            if (e.q != q || e.woken) {
                ++i;
                continue;
            }
            if (!machine_->is_waiting_on(e.thread, q)) {
                timedpark::waiters().fetch_sub(1, std::memory_order_seq_cst);
                e = list.back();
                list.pop_back();
                continue;
            }
            if (timedpark::wait_met(state, e.mask)) {
                e.woken = true;
                timedpark::counters().mpq_wake.fetch_add(1, std::memory_order_relaxed);
                machine_->wake_thread(e.thread);
            }
            ++i;
        }
    };
    // Handler entry of a (possibly) returning waiter: drop its entry. Returns 1 = it was woken by a state change,
    // 0 = it came back without a wake (re-poll time-out / alarm), -1 = it had no entry.
    auto mpq_take = [mpq_waiters](uint32_t thread) -> int {
        auto& list = *mpq_waiters;
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].thread == thread) {
                const int woken = list[i].woken ? 1 : 0;
                list[i] = list.back();
                list.pop_back();
                timedpark::waiters().fetch_sub(1, std::memory_order_seq_cst);
                return woken;
            }
        return -1;
    };
    // Block the current thread on q for at most `max_ticks` (the 2 ms re-poll or the caller's deadline). Falls back to
    // the 0.05 ms poll while an ungated completion is in flight (timed_park.h).
    auto mpq_block = [this, mpq_waiters, r32](uint32_t q, uint32_t mask, uint64_t max_ticks) {
        const uint32_t thread = machine_->current_thread_address();
        mpq_waiters->push_back({thread, q, mask, false});
        timedpark::waiters().fetch_add(1, std::memory_order_seq_cst);
        timedpark::waiter_fence();
        if (timedpark::wait_met(r32(q, kQState, 0), mask)) {  // an ungated completion got in first (timed_park.h)
            mpq_waiters->pop_back();
            timedpark::waiters().fetch_sub(1, std::memory_order_seq_cst);
            timedpark::counters().mpq_recheck.fetch_add(1, std::memory_order_relaxed);
            return;  // reschedule: the handler runs again and returns
        }
        timedpark::counters().mpq_wait.fetch_add(1, std::memory_order_relaxed);
        machine_->sleep_current_on(q, max_ticks);
    };

    // Gate side of the ungated-completion hand-off (Machine::host_worker after take_drain(), gate -> mp): wake every registered
    // waiter whose state is now met; drop the entries of threads that no longer wait.
    mpq_drain_ = [this, mpq_waiters, r32, mp_guard] {
        if (machine_ == nullptr || timedpark::no_drain_for_test().load(std::memory_order_relaxed)) return;
        const auto lock = mp_guard(false);  // the ungated completions write kQState under this lock
        auto& list = *mpq_waiters;
        for (size_t i = 0; i < list.size();) {
            auto& e = list[i];
            if (e.woken) {
                ++i;
                continue;
            }
            if (!machine_->is_waiting_on(e.thread, e.q)) {
                timedpark::waiters().fetch_sub(1, std::memory_order_seq_cst);
                e = list.back();
                list.pop_back();
                continue;
            }
            if (timedpark::wait_met(r32(e.q, kQState, 0), e.mask)) {
                e.woken = true;
                timedpark::counters().mpq_drain.fetch_add(1, std::memory_order_relaxed);
                machine_->wake_thread(e.thread);
            }
            ++i;
        }
    };

    reg_fast(
        "MPInitTask",
        [this, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t task = cpu.gpr[3];
            validate_range(task, kTaskBytes, cpu.pc, MemoryAccess::write);
            w32(task, kTaskThis, task, cpu.pc);
            w32(task, kTaskQueue, 0, cpu.pc);
            w32(task, kTaskCore, kCoreCount, cpu.pc);
            w32(task, kTaskFunc, cpu.gpr[4], cpu.pc);
            w32(task, kTaskData, cpu.gpr[5], cpu.pc);
            w32(task, kTaskSize, cpu.gpr[6], cpu.pc);
            w32(task, kTaskResult, 0, cpu.pc);
            w32(task, kTaskState, kTaskInit, cpu.pc);
            w32(task, kTaskUserData, 0, cpu.pc);
            w32(task, kTaskRuntime, 0, cpu.pc);
            w32(task, kTaskRuntime + 4, 0, cpu.pc);
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPTermTask", [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPGetTaskInfo",
        [this, r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t task = cpu.gpr[3];
            const uint32_t info = cpu.gpr[4];
            validate_range(info, 0x14, cpu.pc, MemoryAccess::write);
            w32(info, 0x00, r32(task, kTaskState, cpu.pc), cpu.pc);
            w32(info, 0x04, r32(task, kTaskResult, cpu.pc), cpu.pc);
            w32(info, 0x08, r32(task, kTaskCore, cpu.pc), cpu.pc);
            w32(info, 0x0C, r32(task, kTaskRuntime, cpu.pc), cpu.pc);
            w32(info, 0x10, r32(task, kTaskRuntime + 4, cpu.pc), cpu.pc);
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPGetTaskUserData",
        [r32](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = r32(cpu.gpr[3], kTaskUserData, cpu.pc);
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPSetTaskUserData",
        [w32](CPUContext& cpu, GuestMemory&) {
            w32(cpu.gpr[3], kTaskUserData, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });

    reg_fast(
        "MPInitTaskQ",
        [this, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            validate_range(q, kQBytes, cpu.pc, MemoryAccess::write);
            w32(q, kQThis, q, cpu.pc);
            for (uint32_t offset = kQSpinlock; offset < kQBytes; offset += 4) {
                w32(q, offset, 0, cpu.pc);
            }
            w32(q, kQState, kQInit, cpu.pc);
            w32(q, kQReady, 0, cpu.pc);
            w32(q, kQCount, 0, cpu.pc);
            w32(q, kQRun, 0, cpu.pc);
            for (uint32_t i = 0; i < kCoreCount; ++i) {
                w32(q, kQDone + i * 4, 0, cpu.pc);
                w32(q, kQNext + i * 4, 0, cpu.pc);
                w32(q, kQEnd + i * 4, 0, cpu.pc);
            }
            w32(q, kQTasks, cpu.gpr[4], cpu.pc);
            w32(q, kQCapacity, cpu.gpr[5], cpu.pc);
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPEnqueTask",
        [r32, w32, mpq_notify](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            const uint32_t task = cpu.gpr[4];
            cpu.gpr[3] = 0;
            if (r32(task, kTaskState, cpu.pc) != kTaskInit) {
                return HleAction::return_to_lr;
            }
            const uint32_t state = r32(q, kQState, cpu.pc);
            const uint32_t end = r32(q, kQEnd + kSlot, cpu.pc);
            const bool accepting =
                state == kQInit || state == kQRunState ||
                state == kQStopping || state == kQStop ||
                state == kQDoneState;
            if (end >= r32(q, kQCapacity, cpu.pc) || !accepting) {
                return HleAction::return_to_lr;
            }
            if (mpcensus::on() && (state == kQRunState || state == kQDoneState) && r32(q, kQReady, cpu.pc) == 0 &&
                r32(q, kQRun, cpu.pc) == 0)
                mpcensus::fork_start(q, mpcensus::now_ns());
            w32(task, kTaskQueue, q, cpu.pc);
            w32(task, kTaskState, kTaskReady, cpu.pc);
            w32(q, kQThis, q, cpu.pc);
            w32(q, kQEnd + kSlot, end + 1, cpu.pc);
            w32(q, kQCount, r32(q, kQCount, cpu.pc) + 1, cpu.pc);
            w32(q, kQReady, r32(q, kQReady, cpu.pc) + 1, cpu.pc);
            w32(r32(q, kQTasks, cpu.pc), end * 4, task, cpu.pc);
            if (state == kQDoneState) {
                w32(q, kQState, kQRunState, cpu.pc);
                mpq_notify(q, kQRunState);  // nxtimedpark
            }
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        },
        [] { return !mpq_event(); });  // mpq: the state change may have to wake a blocked waiter (gated)
    reg_fast(
        "MPStartTaskQ",
        [r32, w32, mpq_notify](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            const uint32_t state = r32(q, kQState, cpu.pc);
            const bool start = state == kQInit || state == kQStop;
            if (start) {
                w32(q, kQState, kQRunState, cpu.pc);
                if (mpcensus::on() && r32(q, kQReady, cpu.pc) != 0) mpcensus::fork_start(q, mpcensus::now_ns());
                mpq_notify(q, kQRunState);  // nxtimedpark
            }
            cpu.gpr[3] = start ? 1 : 0;
            return HleAction::return_to_lr;
        },
        [] { return !mpq_event(); });  // mpq: the state change may have to wake a blocked waiter (gated)
    reg_fast(
        "MPStopTaskQ",
        [r32, w32, mpq_notify](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            cpu.gpr[3] = 0;
            if (r32(q, kQState, cpu.pc) == kQRunState) {
                const uint32_t next = r32(q, kQRun, cpu.pc) == 0 ? kQStop : kQStopping;
                w32(q, kQState, next, cpu.pc);
                mpq_notify(q, next);  // nxtimedpark
                cpu.gpr[3] = 1;
            }
            return HleAction::return_to_lr;
        },
        [] { return !mpq_event(); });  // mpq: the state change may have to wake a blocked waiter (gated)
    reg(
        "coreinit", "MPTermTaskQ",
        [this, r32, w32, mpq_notify](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            if (r32(q, kQState, cpu.pc) == kQRunState) {
                w32(q, kQState, kQStop, cpu.pc);
                mpq_notify(q, kQStop);  // nxtimedpark
            }
            // Cemu yields until running tasks finish; re-enter after a short
            // sleep so other threads can complete them.
            if (r32(q, kQRun, cpu.pc) != 0 && machine_ != nullptr) {
                machine_->sleep_current(kWaitPollTicks);
                return HleAction::reschedule;
            }
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    // yoshigate: no task running (else the sleep-poll above, gated). Reads state then run, as the handler (same fault).
    fast("MPTermTaskQ", [this, r32, w32](CPUContext& cpu, GuestMemory&) {
        if (mpq_event() || machine_ == nullptr) return false;  // mpq: the stop may have to wake a waiter
        const uint32_t q = cpu.gpr[3];
        const uint32_t state = r32(q, kQState, cpu.pc);
        if (r32(q, kQRun, cpu.pc) != 0) return false;
        if (state == kQRunState) w32(q, kQState, kQStop, cpu.pc);  // mpq_notify: no waiter can exist without mpq
        cpu.gpr[3] = 1;
        return true;
    });
    reg_fast(
        "MPGetTaskQInfo",
        [this, r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            const uint32_t info = cpu.gpr[4];
            validate_range(info, 0x14, cpu.pc, MemoryAccess::write);
            w32(info, 0x00, r32(q, kQState, cpu.pc), cpu.pc);
            w32(info, 0x04, r32(q, kQCount, cpu.pc), cpu.pc);
            w32(info, 0x08, r32(q, kQReady, cpu.pc), cpu.pc);
            w32(info, 0x0C, r32(q, kQRun, cpu.pc), cpu.pc);
            w32(info, 0x10, r32(q, kQDone + kSlot, cpu.pc), cpu.pc);
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPResetTaskQ",
        [r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            const uint32_t state = r32(q, kQState, cpu.pc);
            cpu.gpr[3] = 0;
            if (state != kQDoneState && state != kQStop) {
                return HleAction::return_to_lr;
            }
            const uint32_t end = r32(q, kQEnd + kSlot, cpu.pc);
            w32(q, kQState, kQInit, cpu.pc);
            w32(q, kQRun, 0, cpu.pc);
            w32(q, kQCount, end, cpu.pc);
            w32(q, kQReady, end, cpu.pc);
            for (uint32_t i = 0; i < kCoreCount; ++i) {
                w32(q, kQDone + i * 4, 0, cpu.pc);
                w32(q, kQNext + i * 4, 0, cpu.pc);
            }
            const uint32_t tasks = r32(q, kQTasks, cpu.pc);
            for (uint32_t i = 0; i < end; ++i) {
                const uint32_t task = r32(tasks, i * 4, cpu.pc);
                w32(task, kTaskResult, 0, cpu.pc);
                w32(task, kTaskCore, kCoreCount, cpu.pc);
                w32(task, kTaskRuntime, 0, cpu.pc);
                w32(task, kTaskRuntime + 4, 0, cpu.pc);
                w32(task, kTaskState, kTaskReady, cpu.pc);
            }
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPDequeTask",
        [r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            cpu.gpr[3] = 0;
            const uint32_t next = r32(q, kQNext + kSlot, cpu.pc);
            if (r32(q, kQState, cpu.pc) == kQRunState &&
                next != r32(q, kQEnd + kSlot, cpu.pc)) {
                cpu.gpr[3] = r32(r32(q, kQTasks, cpu.pc), next * 4, cpu.pc);
                w32(q, kQNext + kSlot, next + 1, cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    reg_fast(
        "MPDequeTasks",
        [r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            const uint32_t out = cpu.gpr[4];
            const int32_t max = static_cast<int32_t>(cpu.gpr[5]);
            cpu.gpr[3] = 0;
            if (r32(q, kQState, cpu.pc) != kQRunState || max <= 0) {
                return HleAction::return_to_lr;
            }
            const uint32_t next = r32(q, kQNext + kSlot, cpu.pc);
            const uint32_t end = r32(q, kQEnd + kSlot, cpu.pc);
            const uint32_t stop = batch_end(next, end, static_cast<uint32_t>(max));
            const uint32_t tasks = r32(q, kQTasks, cpu.pc);
            for (uint32_t i = next; i < stop; ++i) {
                w32(out, (i - next) * 4, r32(tasks, i * 4, cpu.pc), cpu.pc);
            }
            w32(q, kQNext + kSlot, stop, cpu.pc);
            cpu.gpr[3] = stop - next;
            return HleAction::return_to_lr;
        });

    // MPWaitTaskQ(q, states) / MPWaitTaskQWithTimeout(q, states, ns64):
    // poll; while unsatisfied the thread sleeps 0.05 ms and re-enters the
    // import (the PC stays on it), as Cemu does to avoid soft locks.
    reg(
        "coreinit", "MPWaitTaskQ",
        [this, r32, mpq_take, mpq_block](CPUContext& cpu, GuestMemory&) {
            const bool event = machine_ != nullptr && mpq_event();
            const bool met = wait_satisfied(r32(cpu.gpr[3], kQState, cpu.pc), cpu.gpr[4]);
            if (event) {  // nxtimedpark mpq
                const int back = mpq_take(machine_->current_thread_address());
                if (back == 0) {
                    timedpark::counters().mpq_repoll.fetch_add(1, std::memory_order_relaxed);
                    if (met) timedpark::counters().mpq_late.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (met || machine_ == nullptr) {
                cpu.gpr[3] = 1;
                return HleAction::return_to_lr;
            }
            if (event) mpq_block(cpu.gpr[3], cpu.gpr[4], kRepollTicks);
            else machine_->sleep_current(kWaitPollTicks);
            return HleAction::reschedule;
        });
    // yoshigate: an already satisfied wait (the poll's first look). Not met / mpq: gated (sleep or block).
    fast("MPWaitTaskQ", [this, r32](CPUContext& cpu, GuestMemory&) {
        if (machine_ == nullptr || mpq_event()) return false;
        if (!wait_satisfied(r32(cpu.gpr[3], kQState, cpu.pc), cpu.gpr[4])) return false;
        cpu.gpr[3] = 1;
        return true;
    });
    auto deadlines = std::make_shared<std::map<uint32_t, uint64_t>>();
    reg(
        "coreinit", "MPWaitTaskQWithTimeout",
        [this, r32, now, deadlines, mpq_take, mpq_block](CPUContext& cpu, GuestMemory&) {
            const uint32_t thread =
                machine_ != nullptr ? machine_->current_thread_address() : 0;
            const bool met = wait_satisfied(r32(cpu.gpr[3], kQState, cpu.pc), cpu.gpr[4]);
            const bool event = machine_ != nullptr && mpq_event();
            int back = -1;
            if (event) back = mpq_take(thread);  // nxtimedpark mpq
            if (met || machine_ == nullptr) {
                if (back == 0) {
                    timedpark::counters().mpq_repoll.fetch_add(1, std::memory_order_relaxed);
                    timedpark::counters().mpq_late.fetch_add(1, std::memory_order_relaxed);
                }
                deadlines->erase(thread);
                cpu.gpr[3] = 1;
                return HleAction::return_to_lr;
            }
            const int64_t ns = static_cast<int64_t>(
                (uint64_t{cpu.gpr[5]} << 32) | cpu.gpr[6]);
            const uint64_t ticks = timeout_ticks(ns);
            const auto [it, inserted] = deadlines->try_emplace(thread, now() + ticks);
            const uint64_t t = now();
            if (t >= it->second) {
                deadlines->erase(it);
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            if (event) {
                if (back == 0) timedpark::counters().mpq_repoll.fetch_add(1, std::memory_order_relaxed);
                mpq_block(cpu.gpr[3], cpu.gpr[4], std::min(kRepollTicks, it->second - t));
            } else {
                machine_->sleep_current(kWaitPollTicks);
            }
            return HleAction::reschedule;
        });
    // yoshigate: an already satisfied wait (same reads as the handler: thread, then the queue state).
    fast("MPWaitTaskQWithTimeout", [this, r32, deadlines](CPUContext& cpu, GuestMemory&) {
        if (machine_ == nullptr || mpq_event()) return false;
        const uint32_t thread = machine_->current_thread_address();
        if (!wait_satisfied(r32(cpu.gpr[3], kQState, cpu.pc), cpu.gpr[4])) return false;
        deadlines->erase(thread);  // under the MP lock, as every deadlines access with the word on
        cpu.gpr[3] = 1;
        return true;
    });

    // MPRunTasksFromTaskQ(q, granularity): claim up to `granularity` tasks,
    // run them on this thread, repeat until the queue has no unclaimed task
    // or leaves the run state. Returns TRUE if the queue is done or this call
    // ran at least one task (Cemu).
    struct RunJob {
        uint32_t q{};
        uint32_t granularity{};
        uint32_t index{};
        uint32_t stop{};
        uint32_t count{};
        uint32_t last{};
        uint64_t start{};
        uint64_t census_ns{};  // nxmpcensus: host time the task body started (0 = census off)
        uint32_t census_core{};
    };
    auto finish_batch = [r32, w32, mpq_notify](const RunJob& job, uint32_t pc) {
        const uint32_t q = job.q;
        const uint32_t run = r32(q, kQRun, pc) - job.count;
        const uint32_t done = r32(q, kQDone + kSlot, pc) + job.count;
        w32(q, kQRun, run, pc);
        w32(q, kQDone + kSlot, done, pc);
        if (rdvring::on())
            rdvring::note(rdvring::tag("FINB"), 0, 0, q, job.count, run, done, r32(q, kQCount, pc), r32(q, kQState, pc));
        if (r32(q, kQState, pc) == kQStopping && run == 0) {
            w32(q, kQState, kQStop, pc);
            mpq_notify(q, kQStop);  // nxtimedpark
        }
        if (r32(q, kQCount, pc) == done) {
            w32(q, kQState, kQDoneState, pc);
            mpq_notify(q, kQDoneState);  // nxtimedpark
        }
    };
    // A single dequeued task already owns its queue slot. Do not claim
    // another entry or advance the queue cursor when invoking its callback.
    runtime.register_handler(
        "coreinit", "MPRunTask",
        [this, r32, w32, now, core, finish_batch](CPUContext& cpu, GuestMemory&) {
            const uint32_t task = cpu.gpr[3];
            validate_range(task, kTaskBytes, cpu.pc, MemoryAccess::write);
            const auto state = r32(task, kTaskState, cpu.pc);
            if (state != kTaskReady && state != kTaskInit) {
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            if (!machine_) fault("MP task requires the Cafe scheduler", cpu.pc, 4, cpu.pc);
            RunJob job{};
            job.q = r32(task, kTaskQueue, cpu.pc);
            job.count = 1;
            const auto fn = r32(task, kTaskFunc, cpu.pc);
            const auto data = r32(task, kTaskData, cpu.pc);
            const auto size = r32(task, kTaskSize, cpu.pc);
            if (job.q) {
                const auto ready = r32(job.q, kQReady, cpu.pc);
                if (!ready) {
                    cpu.gpr[3] = 0;
                    return HleAction::return_to_lr;
                }
                w32(job.q, kQReady, ready - 1, cpu.pc);
                w32(job.q, kQRun, r32(job.q, kQRun, cpu.pc) + 1, cpu.pc);
            }
            w32(task, kTaskState, kTaskRun, cpu.pc);
            w32(task, kTaskCore, core(), cpu.pc);
            job.start = now();
            cpu.pc = cpu.lr;
            machine_->call_module_entry(cpu, fn, data, size,
                [w32, now, job, task, finish_batch](CPUContext& caller, uint32_t result) {
                    const auto elapsed = now() - job.start;
                    w32(task, kTaskResult, result, caller.pc);
                    w32(task, kTaskRuntime, static_cast<uint32_t>(elapsed >> 32), caller.pc);
                    w32(task, kTaskRuntime + 4, static_cast<uint32_t>(elapsed), caller.pc);
                    w32(task, kTaskState, kTaskDone, caller.pc);
                    if (job.q) finish_batch(job, caller.pc);
                    caller.gpr[3] = result != 0;
                });
            return HleAction::reschedule;
        });
    // Claims the next batch; false (and r3 set) when the call is over.
    auto claim = [r32, w32, core](RunJob& job, CPUContext& cpu) {
        const uint32_t q = job.q;
        const uint32_t state = r32(q, kQState, cpu.pc);
        if (state != kQRunState) {
            cpu.gpr[3] = (state & kQDoneState) != 0 ? 1 : 0;
            return false;
        }
        const uint32_t next = r32(q, kQNext + kSlot, cpu.pc);
        const uint32_t end = r32(q, kQEnd + kSlot, cpu.pc);
        if (next >= end) {
            cpu.gpr[3] = job.last != 0 ? 1 : 0;
            return false;
        }
        if (mpcensus::on()) mpcensus::claim(q, core(), mpcensus::now_ns());
        const uint32_t stop = batch_end(next, end, std::max(job.granularity, 1u));
        if (rdvring::on()) rdvring::note(rdvring::tag("CLAM"), 0, core(), q, next, stop, end, state);
        job.index = next;
        job.stop = stop;
        job.count = stop - next;
        w32(q, kQNext + kSlot, stop, cpu.pc);
        w32(q, kQReady, r32(q, kQReady, cpu.pc) - job.count, cpu.pc);
        w32(q, kQRun, r32(q, kQRun, cpu.pc) + job.count, cpu.pc);
        return true;
    };
    auto step = std::make_shared<std::function<void(CPUContext&, std::shared_ptr<RunJob>)>>();
    *step = [this, r32, w32, now, core, claim, finish_batch, mp_guard,
             weak = std::weak_ptr(step)](CPUContext& cpu, std::shared_ptr<RunJob> job) {
        auto self = weak.lock();
        for (;;) {
            if (job->index < job->stop) {
                const uint32_t task =
                    r32(r32(job->q, kQTasks, cpu.pc), job->index * 4, cpu.pc);
                job->last = r32(task, kTaskThis, cpu.pc);
                if (rdvring::on())
                    rdvring::note(rdvring::tag("TSTA"), machine_->current_thread_address(), core(), job->q, task,
                                  job->index, job->stop, r32(task, kTaskState, cpu.pc));
                w32(task, kTaskState, kTaskRun, cpu.pc);
                w32(task, kTaskCore, core(), cpu.pc);
                job->start = now();
                job->census_core = mpcensus::on() ? core() : 0;
                job->census_ns = mpcensus::on() ? mpcensus::now_ns() : 0;
                // nxcore2free NWIIU_NX_FRAME_PHASES: an MP task body on the main worker is open until its return.
                const bool fp_task = framephases::on() && framephases::t_main_worker() && framephases::t_running_main();
                if (fp_task) framephases::tracker().set_task(true, framephases::now_ns());
                machine_->call_module_entry(
                    cpu, r32(task, kTaskFunc, cpu.pc), r32(task, kTaskData, cpu.pc),
                    r32(task, kTaskSize, cpu.pc),
                    [this, w32, now, job, task, self, mp_guard, fp_task](CPUContext& caller, uint32_t result) {
                        const auto lock = mp_guard(true);  // nxmpexit: also runs without the gate
                        w32(task, kTaskResult, result, caller.pc);
                        w32(task, kTaskState, kTaskDone, caller.pc);
                        if (rdvring::on())
                            rdvring::note(rdvring::tag("TDON"), machine_->current_thread_address(),
                                          machine_->current_core_id(), job->q, task, result, timedpark::t_offgate());
                        if (job->census_ns != 0)
                            mpcensus::task_done(job->census_core, job->census_ns, mpcensus::now_ns());
                        if (fp_task && framephases::t_main_worker())
                            framephases::tracker().set_task(false, framephases::now_ns());
                        const uint64_t elapsed = now() - job->start;
                        w32(task, kTaskRuntime, static_cast<uint32_t>(elapsed >> 32), caller.pc);
                        w32(task, kTaskRuntime + 4, static_cast<uint32_t>(elapsed), caller.pc);
                        ++job->index;
                        (*self)(caller, job);
                    });
                machine_->mark_sync_fast();  // nxmpexit: this task's end may complete without the gate
                return;
            }
            if (job->count != 0) {
                finish_batch(*job, cpu.pc);
                job->count = 0;
            }
            if (!claim(*job, cpu)) {
                return;  // r3 holds the result; caller.pc is the return address
            }
        }
    };
    reg(
        "coreinit", "MPRunTasksFromTaskQ",
        [this, claim, step](CPUContext& cpu, GuestMemory&) {
            auto job = std::make_shared<RunJob>();
            job->q = cpu.gpr[3];
            job->granularity = cpu.gpr[4];
            if (!claim(*job, cpu)) {
                return HleAction::return_to_lr;
            }
            if (machine_ == nullptr) {
                fault("MP task queue requires the Cafe scheduler", cpu.pc, 4, cpu.pc);
            }
            cpu.pc = cpu.lr;
            (*step)(cpu, job);
            return machine_->resume_or_reschedule();  // nxslice (word off: reschedule)
        });
    // yoshigate: nothing to claim (claim's reads, in its order, for a fresh job: last = 0). A claimable task starts a
    // synchronous guest callback: gated.
    fast("MPRunTasksFromTaskQ", [this, r32](CPUContext& cpu, GuestMemory&) {
        if (machine_ == nullptr) return false;
        const uint32_t q = cpu.gpr[3];
        const uint32_t state = r32(q, kQState, cpu.pc);
        if (state != kQRunState) {
            cpu.gpr[3] = (state & kQDoneState) != 0 ? 1 : 0;
            return true;
        }
        const uint32_t next = r32(q, kQNext + kSlot, cpu.pc);
        const uint32_t end = r32(q, kQEnd + kSlot, cpu.pc);
        if (next != end) return false;
        cpu.gpr[3] = 0;
        return true;
    });
    // The step closure only holds a weak reference to itself; keep it alive.
    mp_step_keepalive_ = step;
}
} // namespace nwii::runtime
