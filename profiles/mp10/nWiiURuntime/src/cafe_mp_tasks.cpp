#include "runtime/submission_profile.h"
#include "runtime/cafe_mp_tasks.h"

#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/machine.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace nwii::runtime {
namespace {
constexpr uint32_t kTaskSize = 0x2C;
constexpr uint32_t kTaskQueueSize = 0x50;
constexpr uint32_t kTaskFunctionOffset = 0x0C;
constexpr uint32_t kTaskQueuePointerOffset = 0x04;
constexpr uint32_t kTaskStateOffset = 0x08;
constexpr uint32_t kTaskFunctionResultOffset = 0x18;
constexpr uint32_t kTaskCoreIndexOffset = 0x1C;
constexpr uint32_t kTaskRuntimeOffset = 0x20;
constexpr uint32_t kTaskUserDataOffset = 0x28;

constexpr uint32_t kQueueStateOffset = 0x04;
constexpr uint32_t kQueueTaskCountOffset = 0x08;
constexpr uint32_t kQueueReadyCountOffset = 0x0C;
constexpr uint32_t kQueueRunCountOffset = 0x10;
constexpr uint32_t kQueueDoneCountOffset = 0x14;
constexpr uint32_t kQueueNextIndexOffset = 0x20;
constexpr uint32_t kQueueEndIndexOffset = 0x2C;
constexpr uint32_t kQueueStorageOffset = 0x38;
constexpr uint32_t kQueueCapacityOffset = 0x3C;
constexpr uint32_t kQueueSpinLockOffset = 0x40;

constexpr uint32_t kTaskInit = 1;
constexpr uint32_t kTaskReady = 2;
constexpr uint32_t kTaskRun = 4;
constexpr uint32_t kTaskDone = 8;

constexpr uint32_t kQueueInit = 1;
constexpr uint32_t kQueueRun = 2;
constexpr uint32_t kQueueStopping = 4;
constexpr uint32_t kQueueStop = 8;
constexpr uint32_t kQueueDone = 16;

constexpr uint64_t kTimerClock = abi::kBusClockSpeed / 4;

uint64_t ns_to_timer_ticks(uint64_t nanoseconds) {
    // Match EspressoTime::ConvertNsToTimerTicks, including its integer
    // truncation. The split multiplication avoids overflowing for a guest
    // timeout with a large unsigned value.
    constexpr uint64_t scaled_clock = kTimerClock / 31250;
    if (nanoseconds > std::numeric_limits<uint64_t>::max() / scaled_clock) {
        return std::numeric_limits<uint64_t>::max() / 32000;
    }
    return scaled_clock * nanoseconds / 32000;
}

uint64_t add_saturated(uint64_t left, uint64_t right) {
    if (right > std::numeric_limits<uint64_t>::max() - left) {
        return std::numeric_limits<uint64_t>::max();
    }
    return left + right;
}

void write_u64(GuestMemory& memory, uint32_t address, uint64_t value,
               uint32_t pc) {
    memory.write64(address, value, pc);
}

void validate_guest_range(GuestMemory& memory, uint32_t address,
                          uint32_t size, uint32_t pc, MemoryAccess access) {
    if (address == 0 || static_cast<uint64_t>(address) + size >
                            std::numeric_limits<uint32_t>::max()) {
        throw GuestFault("invalid MP task object", address, size, pc, access);
    }
    memory.validate_range(address, size, pc, access);
}

void write_bool(CPUContext& cpu, bool result) {
    cpu.gpr[3] = result ? 1u : 0u;
}

struct WaitRecord {
    uint32_t queue{};
    uint32_t requested_mask{};
    uint32_t pending_mask{};
    uint64_t deadline{};
};

class CafeMpTasks {
public:
    CafeMpTasks(ExecutionImage& image, Machine& machine)
        : memory_(image.memory), machine_(machine) {}

    void register_handlers(CafeRuntime& runtime,
                           const std::shared_ptr<CafeMpTasks>& self) {
        runtime.register_handler(
            "coreinit", "MPInitTask",
            [self](CPUContext& cpu, GuestMemory&) {
                self->init_task(cpu);
                return HleAction::return_to_lr;
            });
        runtime.register_handler(
            "coreinit", "MPInitTaskQ",
            [self](CPUContext& cpu, GuestMemory&) {
                self->init_task_queue(cpu);
                return HleAction::return_to_lr;
            });
        runtime.register_handler(
            "coreinit", "MPEnqueTask",
            [self](CPUContext& cpu, GuestMemory&) {
                self->enqueue_task(cpu);
                return HleAction::return_to_lr;
            });
        runtime.register_handler(
            "coreinit", "MPStartTaskQ",
            [self](CPUContext& cpu, GuestMemory&) {
                self->start_task_queue(cpu);
                return HleAction::return_to_lr;
            });
        runtime.register_handler(
            "coreinit", "MPDequeTask",
            [self](CPUContext& cpu, GuestMemory&) {
                self->dequeue_task(cpu);
                return HleAction::return_to_lr;
            });
        runtime.register_handler(
            "coreinit", "MPRunTask",
            [self](CPUContext& cpu, GuestMemory&) {
                return self->run_task(cpu, self);
            });
        runtime.register_handler(
            "coreinit", "MPWaitTaskQWithTimeout",
            [self](CPUContext& cpu, GuestMemory&) {
                return self->wait_task_queue(cpu);
            });
    }

private:
    void init_task(CPUContext& cpu) {
        const uint32_t task = cpu.gpr[3];
        validate_guest_range(memory_, task, kTaskSize, cpu.pc,
                             MemoryAccess::write);
        memory_.write32(task, task, cpu.pc);
        memory_.write32(task + kTaskCoreIndexOffset, 3, cpu.pc);
        memory_.write32(task + kTaskFunctionOffset, cpu.gpr[4], cpu.pc);
        memory_.write32(task + kTaskFunctionOffset + 4, cpu.gpr[5], cpu.pc);
        memory_.write32(task + kTaskFunctionOffset + 8, cpu.gpr[6], cpu.pc);
        memory_.write32(task + kTaskStateOffset, kTaskInit, cpu.pc);
        memory_.write32(task + kTaskUserDataOffset, 0, cpu.pc);
        write_u64(memory_, task + kTaskRuntimeOffset, 0, cpu.pc);
    }

    void init_task_queue(CPUContext& cpu) {
        const uint32_t queue = cpu.gpr[3];
        const uint32_t entries = cpu.gpr[4];
        const uint32_t capacity = cpu.gpr[5];
        const uint64_t entry_bytes = static_cast<uint64_t>(capacity) * 4;
        if (entry_bytes > std::numeric_limits<uint32_t>::max() ||
            (capacity != 0 && entries == 0)) {
            throw GuestFault("invalid MP task queue storage", entries,
                             static_cast<uint32_t>(std::min<uint64_t>(
                                 entry_bytes,
                                 std::numeric_limits<uint32_t>::max())),
                             cpu.pc, MemoryAccess::write);
        }
        validate_guest_range(memory_, queue, kTaskQueueSize, cpu.pc,
                             MemoryAccess::write);
        if (capacity != 0) {
            if (static_cast<uint64_t>(entries) + entry_bytes >
                std::numeric_limits<uint32_t>::max()) {
                throw GuestFault("invalid MP task queue storage", entries,
                                 static_cast<uint32_t>(entry_bytes), cpu.pc,
                                 MemoryAccess::write);
            }
            memory_.validate_range(entries, static_cast<uint32_t>(entry_bytes),
                                   cpu.pc, MemoryAccess::write);
        }

        std::scoped_lock lock(mutex_);
        memory_.write32(queue, queue, cpu.pc);
        memory_.write32(queue + kQueueStateOffset, kQueueInit, cpu.pc);
        memory_.write32(queue + kQueueTaskCountOffset, 0, cpu.pc);
        memory_.write32(queue + kQueueReadyCountOffset, 0, cpu.pc);
        memory_.write32(queue + kQueueRunCountOffset, 0, cpu.pc);
        for (uint32_t core = 0; core < 3; ++core) {
            memory_.write32(queue + kQueueDoneCountOffset + core * 4, 0,
                            cpu.pc);
            memory_.write32(queue + kQueueNextIndexOffset + core * 4, 0,
                            cpu.pc);
            memory_.write32(queue + kQueueEndIndexOffset + core * 4, 0,
                            cpu.pc);
        }
        memory_.write32(queue + kQueueStorageOffset, entries, cpu.pc);
        memory_.write32(queue + kQueueCapacityOffset, capacity, cpu.pc);
        const uint32_t spinlock = queue + kQueueSpinLockOffset;
        memory_.write32(spinlock, 0, cpu.pc);
        memory_.write32(spinlock + 4, spinlock, cpu.pc);
        memory_.write32(spinlock + 8, 0, cpu.pc);
        memory_.write32(spinlock + 12, 1, cpu.pc);
        std::erase_if(waits_, [queue](const auto& item) {
            return item.second.queue == queue;
        });
    }

    void enqueue_task(CPUContext& cpu) {
        const uint32_t queue = cpu.gpr[3];
        const uint32_t task = cpu.gpr[4];
        validate_guest_range(memory_, queue, kTaskQueueSize, cpu.pc,
                             MemoryAccess::write);
        validate_guest_range(memory_, task, kTaskSize, cpu.pc,
                             MemoryAccess::write);

        bool accepted = false;
        {
            std::scoped_lock lock(mutex_);
            if (memory_.read32(task + kTaskStateOffset, cpu.pc) != kTaskInit) {
                write_bool(cpu, false);
                return;
            }
            const uint32_t state = memory_.read32(queue + kQueueStateOffset,
                                                  cpu.pc);
            const uint32_t capacity = memory_.read32(
                queue + kQueueCapacityOffset, cpu.pc);
            const uint32_t end = memory_.read32(
                queue + kQueueEndIndexOffset + 4, cpu.pc);
            const uint32_t entries = memory_.read32(
                queue + kQueueStorageOffset, cpu.pc);
            if (end < capacity &&
                (state == kQueueInit || state == kQueueRun ||
                 state == kQueueStopping || state == kQueueStop ||
                 state == kQueueDone)) {
                if (entries == 0) {
                    throw GuestFault("invalid MP task queue storage", queue,
                                     kTaskQueueSize, cpu.pc,
                                     MemoryAccess::write);
                }
                memory_.validate_range(entries + end * 4, 4, cpu.pc,
                                       MemoryAccess::write);
                memory_.write32(task + kTaskQueuePointerOffset, queue, cpu.pc);
                memory_.write32(task + kTaskStateOffset, kTaskReady, cpu.pc);
                memory_.write32(queue, queue, cpu.pc);
                memory_.write32(queue + kQueueEndIndexOffset + 4, end + 1,
                                cpu.pc);
                memory_.write32(queue + kQueueTaskCountOffset,
                                memory_.read32(queue + kQueueTaskCountOffset,
                                               cpu.pc) + 1,
                                cpu.pc);
                memory_.write32(queue + kQueueReadyCountOffset,
                                memory_.read32(queue + kQueueReadyCountOffset,
                                               cpu.pc) + 1,
                                cpu.pc);
                memory_.write32(entries + end * 4, task, cpu.pc);
                if (state == kQueueDone) {
                    memory_.write32(queue + kQueueStateOffset, kQueueRun,
                                    cpu.pc);
                }
                accepted = true;
            }
        }
        write_bool(cpu, accepted);
        if (accepted) {
            machine_.wake_waiters(queue);
        }
    }

    void start_task_queue(CPUContext& cpu) {
        const uint32_t queue = cpu.gpr[3];
        validate_guest_range(memory_, queue, kTaskQueueSize, cpu.pc,
                             MemoryAccess::write);
        bool started = false;
        {
            std::scoped_lock lock(mutex_);
            const uint32_t state = memory_.read32(queue + kQueueStateOffset,
                                                  cpu.pc);
            if (state == kQueueInit || state == kQueueStop) {
                memory_.write32(queue + kQueueStateOffset, kQueueRun, cpu.pc);
                started = true;
            }
        }
        write_bool(cpu, started);
        if (started) {
            machine_.wake_waiters(queue);
        }
    }

    void dequeue_task(CPUContext& cpu) {
        const uint32_t queue = cpu.gpr[3];
        validate_guest_range(memory_, queue, kTaskQueueSize, cpu.pc,
                             MemoryAccess::read);
        std::scoped_lock lock(mutex_);
        const uint32_t state = memory_.read32(queue + kQueueStateOffset,
                                              cpu.pc);
        if (state != kQueueRun) {
            cpu.gpr[3] = 0;
            return;
        }
        const uint32_t next = memory_.read32(
            queue + kQueueNextIndexOffset + 4, cpu.pc);
        const uint32_t end = memory_.read32(
            queue + kQueueEndIndexOffset + 4, cpu.pc);
        if (next == end) {
            cpu.gpr[3] = 0;
            return;
        }
        const uint32_t entries = memory_.read32(
            queue + kQueueStorageOffset, cpu.pc);
        if (entries == 0) {
            throw GuestFault("invalid MP task queue storage", queue,
                             kTaskQueueSize, cpu.pc, MemoryAccess::read);
        }
        const uint64_t address = static_cast<uint64_t>(entries) + next * 4;
        if (address + 4 > std::numeric_limits<uint32_t>::max()) {
            throw GuestFault("invalid MP task queue storage", entries, 4,
                             cpu.pc, MemoryAccess::read);
        }
        memory_.validate_range(static_cast<uint32_t>(address), 4, cpu.pc,
                               MemoryAccess::read);
        cpu.gpr[3] = memory_.read32(static_cast<uint32_t>(address), cpu.pc);
        memory_.write32(queue + kQueueNextIndexOffset + 4, next + 1, cpu.pc);
    }

    HleAction run_task(CPUContext& cpu,
                       const std::shared_ptr<CafeMpTasks>& self) {
        const uint32_t task = cpu.gpr[3];
        validate_guest_range(memory_, task, kTaskSize, cpu.pc,
                             MemoryAccess::write);
        uint32_t queue = 0;
        uint32_t function = 0;
        uint32_t data = 0;
        uint32_t size = 0;
        // Charge completion to the core that ran the task even when a
        // callback yields and resumes on a different logical processor.
        const uint32_t core = machine_.current_core_id();
        uint64_t start_time = 0;
        {
            std::scoped_lock lock(mutex_);
            if (memory_.read32(task + kTaskStateOffset, cpu.pc) != kTaskReady) {
                write_bool(cpu, false);
                return HleAction::return_to_lr;
            }
            queue = memory_.read32(task + kTaskQueuePointerOffset, cpu.pc);
            validate_guest_range(memory_, queue, kTaskQueueSize, cpu.pc,
                                 MemoryAccess::write);
            const uint32_t queue_state = memory_.read32(
                queue + kQueueStateOffset, cpu.pc);
            if (queue_state == kQueueStopping || queue_state == kQueueStop) {
                write_bool(cpu, false);
                return HleAction::return_to_lr;
            }
            const uint32_t ready = memory_.read32(
                queue + kQueueReadyCountOffset, cpu.pc);
            const uint32_t running = memory_.read32(
                queue + kQueueRunCountOffset, cpu.pc);
            if (ready == 0 || running == std::numeric_limits<uint32_t>::max()) {
                throw GuestFault("invalid MP task queue counters", queue,
                                 kTaskQueueSize, cpu.pc,
                                 MemoryAccess::write);
            }
            memory_.write32(queue + kQueueReadyCountOffset, ready - 1,
                            cpu.pc);
            memory_.write32(queue + kQueueRunCountOffset, running + 1,
                            cpu.pc);
            function = memory_.read32(task + kTaskFunctionOffset, cpu.pc);
            data = memory_.read32(task + kTaskFunctionOffset + 4, cpu.pc);
            size = memory_.read32(task + kTaskFunctionOffset + 8, cpu.pc);
            if (function == 0 || (function & 3u) != 0) {
                throw GuestFault("invalid MP task callback", function, 4,
                                 cpu.pc, MemoryAccess::execute);
            }
            start_time = machine_.current_time_ticks();
            memory_.write32(task + kTaskStateOffset, kTaskRun, cpu.pc);
            memory_.write32(task + kTaskCoreIndexOffset,
                            core, cpu.pc);
        }

        // Inclusive callback interval. A guest yield may include scheduler work.
        const auto profile_start = submission_profile::enabled
            ? submission_profile::Stamp::start() : submission_profile::Stamp{};
        const std::array<uint32_t, 2> arguments{data, size};
        return machine_.invoke_guest_callback(
            cpu, function, arguments,
            [self, task, queue, start_time, core, profile_start](CPUContext& caller,
                                            GuestMemory& memory,
                                            const CPUContext& callback_result) {
                if (submission_profile::enabled)
                    profile_start.record(submission_profile::Callback);
                const uint32_t pc = caller.pc;
                {
                    std::scoped_lock lock(self->mutex_);
                    const uint32_t task_state = memory.read32(
                        task + kTaskStateOffset, pc);
                    const uint32_t queue_state = memory.read32(
                        queue + kQueueStateOffset, pc);
                    const uint32_t running = memory.read32(
                        queue + kQueueRunCountOffset, pc);
                    uint64_t total_done = 0;
                    uint32_t done = 0;
                    for (uint32_t slot = 0; slot < 3; ++slot) {
                        const uint32_t value = memory.read32(
                            queue + kQueueDoneCountOffset + slot * 4, pc);
                        total_done += value;
                        if (slot == core) done = value;
                    }
                    const uint32_t count = memory.read32(
                        queue + kQueueTaskCountOffset, pc);
                    if (task_state != kTaskRun || running == 0 ||
                        total_done >= count) {
                        throw GuestFault("invalid MP task completion", task,
                                         kTaskSize, pc, MemoryAccess::write);
                    }
                    memory.write32(task + kTaskFunctionResultOffset,
                                   callback_result.gpr[3], pc);
                    memory.write32(task + kTaskStateOffset, kTaskDone, pc);
                    const uint64_t end_time =
                        self->machine_.current_time_ticks();
                    write_u64(memory, task + kTaskRuntimeOffset,
                              end_time >= start_time ? end_time - start_time : 0,
                              pc);
                    memory.write32(queue + kQueueRunCountOffset, running - 1,
                                   pc);
                    memory.write32(queue + kQueueDoneCountOffset + core * 4, done + 1,
                                   pc);
                    if (queue_state == kQueueStopping && running == 1) {
                        memory.write32(queue + kQueueStateOffset, kQueueStop,
                                       pc);
                    }
                    if (count == total_done + 1) {
                        memory.write32(queue + kQueueStateOffset, kQueueDone,
                                       pc);
                    }
                }
                write_bool(caller, callback_result.gpr[3] != 0);
                self->machine_.wake_waiters(queue);
                return HleAction::return_to_lr;
            });
    }

    HleAction wait_task_queue(CPUContext& cpu) {
        const uint32_t queue = cpu.gpr[3];
        const uint32_t requested = cpu.gpr[4];
        const uint64_t timeout_ns =
            (static_cast<uint64_t>(cpu.gpr[5]) << 32) | cpu.gpr[6];
        validate_guest_range(memory_, queue, kTaskQueueSize, cpu.pc,
                             MemoryAccess::read);
        const uint32_t thread = machine_.current_thread_address();
        std::scoped_lock lock(mutex_);
        auto record = waits_.find(thread);
        if (record == waits_.end() || record->second.queue != queue ||
            record->second.requested_mask != requested) {
            const uint64_t now = machine_.current_time_ticks();
            record = waits_
                         .insert_or_assign(
                             thread,
                             WaitRecord{queue, requested,
                                        requested & (kQueueRun | kQueueStop |
                                                     kQueueDone),
                                        add_saturated(
                                            now,
                                            ns_to_timer_ticks(timeout_ns))})
                         .first;
        }

        auto& wait = record->second;
        const uint32_t state = memory_.read32(queue + kQueueStateOffset,
                                              cpu.pc);
        // Preserve Cemu's ordering when several state bits were requested:
        // RUN and STOP satisfy their own stage before DONE is considered.
        if ((wait.pending_mask & kQueueRun) != 0 &&
            (state & kQueueRun) != 0) {
            wait.pending_mask &= ~(kQueueRun | kQueueDone);
        }
        if ((wait.pending_mask & kQueueStop) != 0 &&
            (state & kQueueStop) != 0) {
            wait.pending_mask &= ~(kQueueStop | kQueueDone);
        }
        if ((wait.pending_mask & kQueueDone) != 0 &&
            (state & kQueueDone) != 0) {
            wait.pending_mask = 0;
        }
        if (wait.pending_mask == 0) {
            waits_.erase(record);
            write_bool(cpu, true);
            return HleAction::return_to_lr;
        }

        const uint64_t now = machine_.current_time_ticks();
        if (now >= wait.deadline) {
            waits_.erase(record);
            write_bool(cpu, false);
            return HleAction::return_to_lr;
        }
        machine_.sleep_current_on(queue, wait.deadline - now);
        return HleAction::reschedule;
    }

    GuestMemory& memory_;
    Machine& machine_;
    std::mutex mutex_;
    std::map<uint32_t, WaitRecord> waits_;
};
} // namespace

void register_cafe_mp_tasks(CafeRuntime& runtime, ExecutionImage& image,
                            Machine& machine) {
    const auto tasks = std::make_shared<CafeMpTasks>(image, machine);
    tasks->register_handlers(runtime, tasks);
}
} // namespace nwii::runtime
