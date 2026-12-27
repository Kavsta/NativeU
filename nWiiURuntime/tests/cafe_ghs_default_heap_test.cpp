// __ghs_mtx_init/__ghs_mtx_dst allocate through the default-heap function
// pointers (Cemu _weak_MEMAllocFromDefaultHeapEx): a title that installs its
// own allocator in those data-import slots gets its mutexes from it.
// GX2Init without a command buffer pool takes one from the same allocator
// (Cemu GX2Init_commandBufferPool). Synthetic guest images only.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionStop;
using nwii::runtime::Machine;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kCode = 0x02001000;
constexpr uint32_t kAlloc = kCode + 0x40;
constexpr uint32_t kFree = kCode + 0x80;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kGuestMutex = kData + 0x800;
constexpr uint32_t kFreed = kData + 0x900;
constexpr uint32_t kPointer = kData + 0x10;
constexpr uint32_t kInit = 0xC0001000;
constexpr uint32_t kDestroy = 0xC0001004;
constexpr uint32_t kGx2Init = 0xC0001008;
constexpr uint32_t kAttributes = kData + 0x100;
constexpr uint32_t kSlots = 0xC0002000;
constexpr uint32_t kAllocSlot = kSlots;
constexpr uint32_t kFreeSlot = kSlots + 4;

void put(std::array<uint8_t, 0x100>& code, size_t at, uint32_t word) {
    code[at] = static_cast<uint8_t>(word >> 24);
    code[at + 1] = static_cast<uint8_t>(word >> 16);
    code[at + 2] = static_cast<uint8_t>(word >> 8);
    code[at + 3] = static_cast<uint8_t>(word);
}

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    std::array<uint8_t, 0x100> nops{};
    for (size_t i = 0; i < nops.size(); i += 4) nops[i] = 0x60;
    nops[nops.size() - 4] = 0x48;  // b .
    image.memory.map(kReturn, nops.size(), {true, false, true},
                     {nops.data(), nops.size()});
    std::array<uint8_t, 0x100> code{};
    put(code, 0x40, 0x3C601000);  // alloc: lis r3,0x1000
    put(code, 0x44, 0x60630800);  //        ori r3,r3,0x800
    put(code, 0x48, 0x4E800020);  //        blr
    put(code, 0x80, 0x3C801000);  // free:  lis r4,0x1000
    put(code, 0x84, 0x90640900);  //        stw r3,0x900(r4)
    put(code, 0x88, 0x4E800020);  //        blr
    image.memory.map(kCode, code.size(), {true, false, true},
                     {code.data(), code.size()});
    image.memory.map(kData, 0x4000, {true, true, false});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    // Data-import slots start bound to themselves (execution_image.cpp).
    image.memory.map(kSlots, 0x10, {true, true, false});
    image.memory.write32(kAllocSlot, kAllocSlot, 0);
    image.memory.write32(kFreeSlot, kFreeSlot, 0);
    image.imports.emplace(kInit, nwii::runtime::ImportTarget{"coreinit", "__ghs_mtx_init"});
    image.imports.emplace(kDestroy, nwii::runtime::ImportTarget{"coreinit", "__ghs_mtx_dst"});
    image.imports.emplace(kGx2Init, nwii::runtime::ImportTarget{"gx2", "GX2Init"});
    image.imports.emplace(kAllocSlot,
                          nwii::runtime::ImportTarget{"coreinit", "MEMAllocFromDefaultHeapEx"});
    image.imports.emplace(kFreeSlot,
                          nwii::runtime::ImportTarget{"coreinit", "MEMFreeToDefaultHeap"});
    return image;
}

ExecutionStop call(Machine& machine, uint32_t import, uint32_t r3) {
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = import;
    cpu.lr = kReturn;
    cpu.gpr[3] = r3;
    return machine.run(64, 64);
}

bool in_return(uint32_t pc) { return pc >= kReturn && pc < kReturn + 0x100; }

void test_title_allocator_used() {
    auto image = make_image();
    Machine machine(image);
    image.memory.write32(kAllocSlot, kAlloc, 0);
    image.memory.write32(kFreeSlot, kFree, 0);
    call(machine, kInit, kPointer);
    test::require(in_return(machine.main_context().pc), "init returns to caller");
    test::require(image.memory.read32(kPointer, 0) == kGuestMutex,
                  "mutex comes from the title allocator");
    call(machine, kDestroy, kPointer);
    test::require(in_return(machine.main_context().pc), "dst returns to caller");
    test::require(image.memory.read32(kFreed, 0) == kGuestMutex,
                  "mutex freed through the title free hook");
    test::require(image.memory.read32(kPointer, 0) == 0, "pointer cleared");
}

void test_builtin_heap_without_hook() {
    auto image = make_image();
    Machine machine(image);
    call(machine, kInit, kPointer);
    const uint32_t mutex = image.memory.read32(kPointer, 0);
    test::require(mutex != 0 && mutex != kGuestMutex, "built-in heap used");
    call(machine, kDestroy, kPointer);
    test::require(image.memory.read32(kFreed, 0) == 0, "title free hook not called");
    test::require(image.memory.read32(kPointer, 0) == 0, "pointer cleared");
}
void test_gx2_init_pool_from_title_allocator() {
    auto image = make_image();
    Machine machine(image);
    image.memory.write32(kAllocSlot, kAlloc, 0);
    // GX2_INIT_CMD_BUF_POOL_SIZE = 0x2000, GX2_INIT_END
    image.memory.write32(kAttributes, 2, 0);
    image.memory.write32(kAttributes + 4, 0x2000, 0);
    image.memory.write32(kAttributes + 8, 0, 0);
    call(machine, kGx2Init, kAttributes);
    test::require(in_return(machine.main_context().pc), "GX2Init returns to caller");
    const auto& state = machine.cafe_runtime().gx2().state();
    test::require(state.initialized, "GX2Init initialized");
    test::require(state.command_buffer_base == kGuestMutex,
                  "GX2 pool comes from the title allocator");
    test::require(state.command_buffer_size + state.app_io_stack_size <= 0x2000,
                  "GX2 pool and AppIo stack fit the allocation");
}

void test_gx2_init_pool_from_builtin_heap() {
    auto image = make_image();
    Machine machine(image);
    image.memory.write32(kAttributes, 0, 0);  // empty list: 4 MB default pool
    call(machine, kGx2Init, kAttributes);
    const auto& state = machine.cafe_runtime().gx2().state();
    test::require(state.initialized && state.command_buffer_base != 0 &&
                      state.command_buffer_size + state.app_io_stack_size == 0x400000,
                  "GX2 default pool comes from the built-in heap");
}
}  // namespace

int main() {
    test_title_allocator_used();
    test_builtin_heap_without_hook();
    test_gx2_init_pool_from_title_allocator();
    test_gx2_init_pool_from_builtin_heap();
    return 0;
}
