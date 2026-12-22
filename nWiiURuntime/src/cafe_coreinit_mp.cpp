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

#include <algorithm>
#include <functional>
#include <map>
#include <memory>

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

    runtime.register_handler(
        "coreinit", "MPInitTask",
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
    runtime.register_handler(
        "coreinit", "MPTermTask", [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "MPGetTaskInfo",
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
    runtime.register_handler(
        "coreinit", "MPGetTaskUserData",
        [r32](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = r32(cpu.gpr[3], kTaskUserData, cpu.pc);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "MPSetTaskUserData",
        [w32](CPUContext& cpu, GuestMemory&) {
            w32(cpu.gpr[3], kTaskUserData, cpu.gpr[4], cpu.pc);
            return HleAction::return_to_lr;
        });

    runtime.register_handler(
        "coreinit", "MPInitTaskQ",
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
    runtime.register_handler(
        "coreinit", "MPEnqueTask",
        [r32, w32](CPUContext& cpu, GuestMemory&) {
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
            w32(task, kTaskQueue, q, cpu.pc);
            w32(task, kTaskState, kTaskReady, cpu.pc);
            w32(q, kQThis, q, cpu.pc);
            w32(q, kQEnd + kSlot, end + 1, cpu.pc);
            w32(q, kQCount, r32(q, kQCount, cpu.pc) + 1, cpu.pc);
            w32(q, kQReady, r32(q, kQReady, cpu.pc) + 1, cpu.pc);
            w32(r32(q, kQTasks, cpu.pc), end * 4, task, cpu.pc);
            if (state == kQDoneState) {
                w32(q, kQState, kQRunState, cpu.pc);
            }
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "MPStartTaskQ",
        [r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            const uint32_t state = r32(q, kQState, cpu.pc);
            const bool start = state == kQInit || state == kQStop;
            if (start) {
                w32(q, kQState, kQRunState, cpu.pc);
            }
            cpu.gpr[3] = start ? 1 : 0;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "MPStopTaskQ",
        [r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            cpu.gpr[3] = 0;
            if (r32(q, kQState, cpu.pc) == kQRunState) {
                w32(q, kQState,
                    r32(q, kQRun, cpu.pc) == 0 ? kQStop : kQStopping, cpu.pc);
                cpu.gpr[3] = 1;
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "MPTermTaskQ",
        [this, r32, w32](CPUContext& cpu, GuestMemory&) {
            const uint32_t q = cpu.gpr[3];
            if (r32(q, kQState, cpu.pc) == kQRunState) {
                w32(q, kQState, kQStop, cpu.pc);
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
    runtime.register_handler(
        "coreinit", "MPGetTaskQInfo",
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
    runtime.register_handler(
        "coreinit", "MPResetTaskQ",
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
    runtime.register_handler(
        "coreinit", "MPDequeTask",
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
    runtime.register_handler(
        "coreinit", "MPDequeTasks",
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
    runtime.register_handler(
        "coreinit", "MPWaitTaskQ",
        [this, r32](CPUContext& cpu, GuestMemory&) {
            if (wait_satisfied(r32(cpu.gpr[3], kQState, cpu.pc), cpu.gpr[4]) ||
                machine_ == nullptr) {
                cpu.gpr[3] = 1;
                return HleAction::return_to_lr;
            }
            machine_->sleep_current(kWaitPollTicks);
            return HleAction::reschedule;
        });
    auto deadlines = std::make_shared<std::map<uint32_t, uint64_t>>();
    runtime.register_handler(
        "coreinit", "MPWaitTaskQWithTimeout",
        [this, r32, now, deadlines](CPUContext& cpu, GuestMemory&) {
            const uint32_t thread =
                machine_ != nullptr ? machine_->current_thread_address() : 0;
            if (wait_satisfied(r32(cpu.gpr[3], kQState, cpu.pc), cpu.gpr[4]) ||
                machine_ == nullptr) {
                deadlines->erase(thread);
                cpu.gpr[3] = 1;
                return HleAction::return_to_lr;
            }
            const int64_t ns = static_cast<int64_t>(
                (uint64_t{cpu.gpr[5]} << 32) | cpu.gpr[6]);
            const uint64_t ticks = timeout_ticks(ns);
            const auto [it, inserted] = deadlines->try_emplace(thread, now() + ticks);
            if (now() >= it->second) {
                deadlines->erase(it);
                cpu.gpr[3] = 0;
                return HleAction::return_to_lr;
            }
            machine_->sleep_current(kWaitPollTicks);
            return HleAction::reschedule;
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
    };
    auto finish_batch = [r32, w32](const RunJob& job, uint32_t pc) {
        const uint32_t q = job.q;
        const uint32_t run = r32(q, kQRun, pc) - job.count;
        const uint32_t done = r32(q, kQDone + kSlot, pc) + job.count;
        w32(q, kQRun, run, pc);
        w32(q, kQDone + kSlot, done, pc);
        if (r32(q, kQState, pc) == kQStopping && run == 0) {
            w32(q, kQState, kQStop, pc);
        }
        if (r32(q, kQCount, pc) == done) {
            w32(q, kQState, kQDoneState, pc);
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
    auto claim = [r32, w32](RunJob& job, CPUContext& cpu) {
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
        const uint32_t stop = batch_end(next, end, std::max(job.granularity, 1u));
        job.index = next;
        job.stop = stop;
        job.count = stop - next;
        w32(q, kQNext + kSlot, stop, cpu.pc);
        w32(q, kQReady, r32(q, kQReady, cpu.pc) - job.count, cpu.pc);
        w32(q, kQRun, r32(q, kQRun, cpu.pc) + job.count, cpu.pc);
        return true;
    };
    auto step = std::make_shared<std::function<void(CPUContext&, std::shared_ptr<RunJob>)>>();
    *step = [this, r32, w32, now, core, claim, finish_batch,
             weak = std::weak_ptr(step)](CPUContext& cpu, std::shared_ptr<RunJob> job) {
        auto self = weak.lock();
        for (;;) {
            if (job->index < job->stop) {
                const uint32_t task =
                    r32(r32(job->q, kQTasks, cpu.pc), job->index * 4, cpu.pc);
                job->last = r32(task, kTaskThis, cpu.pc);
                w32(task, kTaskState, kTaskRun, cpu.pc);
                w32(task, kTaskCore, core(), cpu.pc);
                job->start = now();
                machine_->call_module_entry(
                    cpu, r32(task, kTaskFunc, cpu.pc), r32(task, kTaskData, cpu.pc),
                    r32(task, kTaskSize, cpu.pc),
                    [this, w32, now, job, task, self](CPUContext& caller, uint32_t result) {
                        w32(task, kTaskResult, result, caller.pc);
                        w32(task, kTaskState, kTaskDone, caller.pc);
                        const uint64_t elapsed = now() - job->start;
                        w32(task, kTaskRuntime, static_cast<uint32_t>(elapsed >> 32), caller.pc);
                        w32(task, kTaskRuntime + 4, static_cast<uint32_t>(elapsed), caller.pc);
                        ++job->index;
                        (*self)(caller, job);
                    });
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
    runtime.register_handler(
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
            return HleAction::reschedule;
        });
    // The step closure only holds a weak reference to itself; keep it alive.
    mp_step_keepalive_ = step;
}
} // namespace nwii::runtime
