#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/execution_image.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <string>

using namespace nwii::runtime;

namespace {
constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kCallback = 0x02000200;
constexpr uint32_t kData = 0x0F000000;
constexpr uint32_t kImportBase = 0xC0001000;
constexpr std::array<std::string_view, 7> kTaskImports{
    "MPDequeTask", "MPEnqueTask", "MPInitTask", "MPInitTaskQ",
    "MPRunTask", "MPStartTaskQ", "MPWaitTaskQWithTimeout"};

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    std::array<uint8_t, 0x100> return_code{};
    for (size_t offset = 0; offset < return_code.size(); offset += 4) {
        return_code[offset] = 0x60;
    }
    image.memory.map(kReturn, return_code.size(), {true, false, true},
                     return_code);
    const std::array<uint8_t, 8> callback_code{
        0x38, 0x60, 0x12, 0x34, 0x4E, 0x80, 0x00, 0x20};
    image.memory.map(kCallback, callback_code.size(), {true, false, true},
                     callback_code);
    image.memory.map(kData, 0x400, {true, true, false});
    image.memory.map(image.stack_base,
                     image.stack_top - image.stack_base,
                     {true, true, false});
    for (size_t index = 0; index < kTaskImports.size(); ++index) {
        image.imports.emplace(
            kImportBase + static_cast<uint32_t>(index) * 4,
            ImportTarget{"coreinit", std::string{kTaskImports[index]}});
    }
    return image;
}

uint32_t import_address(std::string_view symbol) {
    for (size_t index = 0; index < kTaskImports.size(); ++index) {
        if (kTaskImports[index] == symbol) {
            return kImportBase + static_cast<uint32_t>(index) * 4;
        }
    }
    return 0;
}

ExecutionStop invoke(Machine& machine, std::string_view symbol,
                     std::array<uint32_t, 8> args = {},
                     uint64_t budget = 1, uint64_t quantum = 1) {
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = import_address(symbol);
    cpu.lr = kReturn;
    for (size_t index = 0; index < args.size(); ++index) {
        cpu.gpr[index + 3] = args[index];
    }
    return machine.run(budget, quantum);
}

void test_mp_task_queue_callback_and_timeout() {
    auto image = make_image();
    Machine machine(image);
    constexpr uint32_t queue = kData;
    constexpr uint32_t entries = kData + 0x80;
    constexpr uint32_t task = kData + 0x100;

    const auto init_queue = invoke(machine, "MPInitTaskQ",
                                   {queue, entries, 1});
    test::require(init_queue.category != StopCategory::missing_hle,
                  "MPInitTaskQ is registered");
    test::require(image.memory.read32(queue, 0) == queue &&
                      image.memory.read32(queue + 4, 0) == 1 &&
                      image.memory.read32(queue + 0x38, 0) == entries &&
                      image.memory.read32(queue + 0x3C, 0) == 1 &&
                      image.memory.read32(queue + 0x44, 0) == queue + 0x40 &&
                      image.memory.read32(queue + 0x4C, 0) == 1,
                  "MPInitTaskQ mirrors its guest ABI and spinlock");

    invoke(machine, "MPInitTask", {task, kCallback, 0xDEADBEEF, 64});
    test::require(image.memory.read32(task, 0) == task &&
                      image.memory.read32(task + 8, 0) == 1 &&
                      image.memory.read32(task + 0x0C, 0) == kCallback &&
                      image.memory.read32(task + 0x10, 0) == 0xDEADBEEF &&
                      image.memory.read32(task + 0x14, 0) == 64 &&
                      image.memory.read32(task + 0x1C, 0) == 3,
                  "MPInitTask initializes task fields");

    invoke(machine, "MPEnqueTask", {queue, task});
    test::require(machine.main_context().gpr[3] == 1 &&
                      image.memory.read32(entries, 0) == task &&
                      image.memory.read32(task + 4, 0) == queue &&
                      image.memory.read32(task + 8, 0) == 2 &&
                      image.memory.read32(queue + 8, 0) == 1 &&
                      image.memory.read32(queue + 0x0C, 0) == 1,
                  "MPEnqueTask stores a ready task and updates counters");

    invoke(machine, "MPStartTaskQ", {queue});
    test::require(machine.main_context().gpr[3] == 1 &&
                      image.memory.read32(queue + 4, 0) == 2,
                  "MPStartTaskQ transitions the queue to RUN");

    invoke(machine, "MPDequeTask", {queue});
    test::require(machine.main_context().gpr[3] == task &&
                      image.memory.read32(queue + 0x24, 0) == 1,
                  "MPDequeTask advances the guest queue index");

    const auto run = invoke(machine, "MPRunTask", {task}, 3, 3);
    test::require(run.category == StopCategory::instruction_budget &&
                      image.memory.read32(task + 8, 0) == 8 &&
                      image.memory.read32(task + 0x18, 0) == 0x1234 &&
                      image.memory.read32(task + 0x1C, 0) == 1 &&
                      image.memory.read32(queue + 4, 0) == 16 &&
                      image.memory.read32(queue + 0x0C, 0) == 0 &&
                      image.memory.read32(queue + 0x10, 0) == 0 &&
                      image.memory.read32(queue + 0x18, 0) == 1,
                  "MPRunTask invokes a live guest callback and completes the task");

    invoke(machine, "MPWaitTaskQWithTimeout", {queue, 16, 0, 100});
    test::require(machine.main_context().gpr[3] == 1,
                  "MPWaitTaskQWithTimeout succeeds for DONE");

    invoke(machine, "MPInitTaskQ", {queue, entries, 1});
    invoke(machine, "MPStartTaskQ", {queue});
    const auto timeout = invoke(machine, "MPWaitTaskQWithTimeout",
                                {queue, 16, 0, 100}, 16, 1);
    test::require(timeout.category == StopCategory::instruction_budget &&
                      machine.main_context().gpr[3] == 0 &&
                      image.memory.read32(queue + 4, 0) == 2,
                  "timed queue wait schedules and returns false at deadline");
}

void test_three_core_completion_and_callback_results() {
    auto image = make_image();
    // li r3,0 / blr and li r3,1 / blr
    constexpr std::array<uint8_t, 16> callbacks{
        0x38,0x60,0,0, 0x4e,0x80,0,0x20, 0x38,0x60,0,1, 0x4e,0x80,0,0x20};
    image.memory.map(kCallback + 8, callbacks.size(), {true, false, true}, callbacks);
    Machine machine(image);
    constexpr uint32_t queue = kData, entries = kData + 0x80;
    constexpr uint32_t fn[] = {kCallback + 8, kCallback + 16, kCallback};
    constexpr uint32_t results[] = {0, 1, 0x1234};
    invoke(machine, "MPInitTaskQ", {queue, entries, 3});
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t task = kData + 0x100 + i * 0x40;
        invoke(machine, "MPInitTask", {task, fn[i], 0, 0});
        invoke(machine, "MPEnqueTask", {queue, task});
    }
    invoke(machine, "MPStartTaskQ", {queue});
    for (uint32_t i = 0; i < 3; ++i) {
        machine.set_thread_affinity(machine.main_thread_address(), 1u << i);
        invoke(machine, "MPDequeTask", {queue});
        const auto task = machine.main_context().gpr[3];
        const auto stop = invoke(machine, "MPRunTask", {task}, 3, 3);
        test::require(stop.category == StopCategory::instruction_budget &&
                          machine.main_context().gpr[3] == (results[i] != 0) &&
                          image.memory.read32(task + 0x18, 0) == results[i] &&
                          image.memory.read32(task + 0x1c, 0) == i &&
                          image.memory.read32(queue + 0x14 + 4 * i, 0) == 1 &&
                          image.memory.read32(queue + 4, 0) == (i == 2 ? 16u : 2u),
                      "each core receives credit and only the final task ends the queue");
    }
}
} // namespace

int main() {
    test_mp_task_queue_callback_and_timeout();
    test_three_core_completion_and_callback_results();
    return 0;
}
