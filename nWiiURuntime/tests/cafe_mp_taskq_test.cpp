// coreinit MP task queue HLE (Cemu semantics), synthetic guest images only.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdint>
#include <string_view>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionStop;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kCode = 0x02001000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kImportBase = 0xC0001000;

constexpr std::array<std::string_view, 15> kImports{
    "MPInitTask",    "MPInitTaskQ",   "MPEnqueTask",       "MPStartTaskQ",
    "MPGetTaskQInfo", "MPRunTasksFromTaskQ", "MPWaitTaskQ", "MPResetTaskQ",
    "MPTermTaskQ",   "MPWaitTaskQWithTimeout", "MPDequeTask", "MPDequeTasks",
    "MPGetTaskInfo", "MPStopTaskQ", "MPRunTask"};

uint32_t import(std::string_view name) {
    for (size_t i = 0; i < kImports.size(); ++i) {
        if (kImports[i] == name) {
            return kImportBase + static_cast<uint32_t>(i) * 4;
        }
    }
    test::require(false, "import in table");
    return 0;
}

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    // kReturn: a run of nops the thread falls into after the HLE returns.
    std::array<uint8_t, 0x100> nops{};
    for (size_t i = 0; i < nops.size(); i += 4) {
        nops[i] = 0x60;
    }
    nops[nops.size() - 4] = 0x48;  // b . : park the thread at the end
    image.memory.map(kReturn, nops.size(), {true, false, true},
                     {nops.data(), nops.size()});
    // task(data, size): return data + size.  add r3,r3,r4 ; blr
    const uint8_t task[8] = {0x7C, 0x63, 0x22, 0x14, 0x4E, 0x80, 0x00, 0x20};
    image.memory.map(kCode, 0x100, {true, false, true}, {task, sizeof(task)});
    image.memory.map(kData, 0x1000, {true, true, false});
    // Synchronous guest callbacks open a frame below the caller's stack.
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    for (size_t i = 0; i < kImports.size(); ++i) {
        image.imports.emplace(
            kImportBase + static_cast<uint32_t>(i) * 4,
            nwii::runtime::ImportTarget{"coreinit", std::string(kImports[i])});
    }
    return image;
}

ExecutionStop call(Machine& machine, std::string_view name,
                   std::array<uint32_t, 4> args = {}, uint64_t budget = 1) {
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = import(name);
    cpu.lr = kReturn;
    for (size_t i = 0; i < args.size(); ++i) {
        cpu.gpr[i + 3] = args[i];
    }
    return machine.run(budget, budget);
}

bool in_return(uint32_t pc) { return pc >= kReturn && pc < kReturn + 0x100; }

constexpr uint32_t kQueue = kData;               // 0x50
constexpr uint32_t kTaskArray = kData + 0x100;   // 8 pointers
constexpr uint32_t kTasks = kData + 0x200;       // 0x2C each
constexpr uint32_t kInfo = kData + 0x400;
constexpr uint32_t kOut = kData + 0x500;
uint32_t task_at(uint32_t i) { return kTasks + i * 0x30; }

void test_queue_runs_tasks_and_resets() {
    auto image = make_image();
    Machine machine(image);
    auto& cpu = machine.main_context();
    auto& mem = image.memory;

    call(machine, "MPInitTaskQ", {kQueue, kTaskArray, 8});
    test::require(mem.read32(kQueue + 0x04, 0) == 1 && mem.read32(kQueue + 0x3C, 0) == 8,
                  "MPInitTaskQ: state INIT and capacity");
    for (uint32_t i = 0; i < 3; ++i) {
        call(machine, "MPInitTask", {task_at(i), kCode, 100 * (i + 1), i + 1});
        test::require(mem.read32(task_at(i) + 0x08, 0) == 1 &&
                          mem.read32(task_at(i) + 0x00, 0) == task_at(i),
                      "MPInitTask: state INIT, thisptr");
        call(machine, "MPEnqueTask", {kQueue, task_at(i)});
        test::require(cpu.gpr[3] == 1, "MPEnqueTask accepts an INIT task");
    }
    call(machine, "MPEnqueTask", {kQueue, task_at(0)});
    test::require(cpu.gpr[3] == 0, "MPEnqueTask refuses a task that is not INIT");
    call(machine, "MPGetTaskQInfo", {kQueue, kInfo});
    test::require(mem.read32(kInfo + 0x00, 0) == 1 && mem.read32(kInfo + 0x04, 0) == 3 &&
                      mem.read32(kInfo + 0x08, 0) == 3 && mem.read32(kInfo + 0x0C, 0) == 0,
                  "MPGetTaskQInfo after enqueue");
    call(machine, "MPRunTasksFromTaskQ", {kQueue, 2});
    test::require(cpu.gpr[3] == 0 && mem.read32(task_at(0) + 0x08, 0) == 2,
                  "MPRunTasksFromTaskQ runs nothing before MPStartTaskQ");
    call(machine, "MPStartTaskQ", {kQueue});
    test::require(cpu.gpr[3] == 1 && mem.read32(kQueue + 0x04, 0) == 2, "MPStartTaskQ");

    const auto stop = call(machine, "MPRunTasksFromTaskQ", {kQueue, 2}, 200);
    if (stop.category == StopCategory::guest_fault ||
        stop.category == StopCategory::missing_hle) {
        std::fprintf(stderr, "stop %d %s pc=%08X fault=%08X\n",
                     static_cast<int>(stop.category), stop.reason.c_str(),
                     stop.pc, stop.fault_address);
    }
    test::require(stop.category != StopCategory::guest_fault &&
                      stop.category != StopCategory::missing_hle,
                  "MPRunTasksFromTaskQ runs without faults");
    for (uint32_t i = 0; i < 3; ++i) {
        test::require(mem.read32(task_at(i) + 0x18, 0) == 100 * (i + 1) + i + 1 &&
                          mem.read32(task_at(i) + 0x08, 0) == 8,
                      "each task ran once with (data, size) and is DONE");
    }
    test::require(cpu.gpr[3] == 1 && in_return(cpu.pc),
                  "MPRunTasksFromTaskQ returns TRUE to its caller");
    test::require(mem.read32(kQueue + 0x04, 0) == 0x10 && mem.read32(kQueue + 0x18, 0) == 3 &&
                      mem.read32(kQueue + 0x10, 0) == 0 && mem.read32(kQueue + 0x0C, 0) == 0,
                  "queue DONE with done=3 run=0 ready=0");

    call(machine, "MPWaitTaskQ", {kQueue, 0x10});
    test::require(cpu.gpr[3] == 1 && in_return(cpu.pc), "MPWaitTaskQ(DONE) returns at once");
    call(machine, "MPGetTaskInfo", {task_at(1), kInfo});
    test::require(mem.read32(kInfo, 0) == 8 && mem.read32(kInfo + 4, 0) == 202,
                  "MPGetTaskInfo state and result");

    call(machine, "MPResetTaskQ", {kQueue});
    test::require(cpu.gpr[3] == 1 && mem.read32(kQueue + 0x04, 0) == 1 &&
                      mem.read32(kQueue + 0x0C, 0) == 3 &&
                      mem.read32(task_at(2) + 0x08, 0) == 2 &&
                      mem.read32(task_at(2) + 0x18, 0) == 0,
                  "MPResetTaskQ: INIT, tasks READY, results cleared");
    call(machine, "MPStartTaskQ", {kQueue});
    call(machine, "MPRunTasksFromTaskQ", {kQueue, 1}, 200);
    test::require(mem.read32(task_at(2) + 0x18, 0) == 303 &&
                      mem.read32(kQueue + 0x04, 0) == 0x10,
                  "reset queue runs again (granularity 1)");
    call(machine, "MPTermTaskQ", {kQueue});
    test::require(cpu.gpr[3] == 1, "MPTermTaskQ");
}

void test_deque_and_timeout() {
    auto image = make_image();
    Machine machine(image);
    auto& cpu = machine.main_context();
    auto& mem = image.memory;
    call(machine, "MPInitTaskQ", {kQueue, kTaskArray, 2});
    for (uint32_t i = 0; i < 3; ++i) {
        call(machine, "MPInitTask", {task_at(i), kCode, i, 0});
        call(machine, "MPEnqueTask", {kQueue, task_at(i)});
        test::require(cpu.gpr[3] == (i < 2 ? 1u : 0u), "capacity bounds MPEnqueTask");
    }
    call(machine, "MPDequeTask", {kQueue});
    test::require(cpu.gpr[3] == 0, "MPDequeTask needs the run state");
    call(machine, "MPWaitTaskQWithTimeout", {kQueue, 0x10, 0, 0});
    test::require(cpu.gpr[3] == 0 && in_return(cpu.pc),
                  "MPWaitTaskQWithTimeout(0) on an unfinished queue times out");
    call(machine, "MPWaitTaskQ", {kQueue, 0x1});
    test::require(cpu.gpr[3] == 1, "MPWaitTaskQ(INIT bit unknown) never blocks on 0 wait bits");
    call(machine, "MPStartTaskQ", {kQueue});
    call(machine, "MPDequeTask", {kQueue});
    test::require(cpu.gpr[3] == task_at(0), "MPDequeTask returns the first task");
    call(machine, "MPDequeTasks", {kQueue, kOut, 0x7FFFFFFFu});
    test::require(cpu.gpr[3] == 1 && mem.read32(kOut, 0) == task_at(1),
                  "MPDequeTasks clamps INT_MAX to the remaining task");
    call(machine, "MPStopTaskQ", {kQueue});
    test::require(cpu.gpr[3] == 1 && mem.read32(kQueue + 4, 0) == 8,
                  "MPStopTaskQ with nothing running stops");

    call(machine, "MPResetTaskQ", {kQueue});
    call(machine, "MPStartTaskQ", {kQueue});
    call(machine, "MPDequeTask", {kQueue});
    call(machine, "MPRunTasksFromTaskQ", {kQueue, 0xFFFFFFFFu}, 100);
    test::require(cpu.gpr[3] == 1 && mem.read32(task_at(0) + 8, 0) == 2 &&
                      mem.read32(task_at(1) + 8, 0) == 8 && mem.read32(kQueue + 0x18, 0) == 1,
                  "maximum granularity does not reclaim a previously dequeued task");
    call(machine, "MPRunTask", {task_at(0)}, 40);
    test::require(in_return(cpu.pc) && !cpu.gpr[3] && mem.read32(task_at(0) + 8, 0) == 8 &&
                  mem.read32(kQueue + 4, 0) == 0x10 && !mem.read32(kQueue + 0x0C, 0) &&
                  !mem.read32(kQueue + 0x10, 0) && mem.read32(kQueue + 0x18, 0) == 2,
                  "dequeued task returns false and completes the queue");
    call(machine, "MPInitTask", {task_at(2), kCode, 12, 15});
    call(machine, "MPRunTask", {task_at(2)}, 40);
    test::require(cpu.gpr[3] == 1 && mem.read32(task_at(2) + 0x18, 0) == 27,
                  "standalone task keeps the raw result and reports success");
    call(machine, "MPRunTask", {task_at(2)});
    test::require(cpu.gpr[3] == 0, "completed task cannot be run twice");
}

void test_long_timeout() {
    namespace abi = nwii::runtime::abi;
    auto image = make_image();
    Machine machine(image);
    call(machine, "MPInitTaskQ", {kQueue, kTaskArray, 2});
    // The first duration whose product with the timebase wraps uint64_t.
    // Run a lower-priority peer for one instruction once the caller sleeps.
    constexpr uint64_t ns = UINT64_MAX / (abi::kBusClockSpeed / 4) + 1;
    nwii::runtime::CPUContext peer;
    peer.pc = kReturn;
    const auto worker = machine.add_thread(peer, 17);
    machine.set_thread_affinity(worker, 1);
    machine.set_thread_affinity(machine.main_thread_address(), 1);
    call(machine, "MPWaitTaskQWithTimeout",
         {kQueue, 0x10, static_cast<uint32_t>(ns >> 32), static_cast<uint32_t>(ns)});
    test::require(machine.main_context().pc == import("MPWaitTaskQWithTimeout") &&
                      machine.context(worker).pc == kReturn + 4,
                  "a long timeout still sleeps instead of expiring immediately");
}
} // namespace

int main() {
    test_queue_runs_tasks_and_resets();
    test_deque_and_timeout();
    test_long_timeout();
    return 0;
}
