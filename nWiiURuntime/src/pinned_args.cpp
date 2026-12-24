// pinregs (2026-12-22): out-of-line half of runtime/pinned_args.h.
#include "runtime/pinned_args.h"
#include "runtime/fault_table.h"

namespace nwii::runtime::pin {
std::atomic<GuestMemory*> g_memory{nullptr};
bool g_table_pinned = false;  // nxcode: see indirect_target

#define NWII_PIN_COLD [[gnu::cold, gnu::noinline]]
NWII_PIN_COLD uint8_t slow_read8(uint32_t address, uint32_t pc) {
    return memory_object().read8(address, pc);
}
NWII_PIN_COLD uint16_t slow_read16(uint32_t address, uint32_t pc) {
    return memory_object().read16(address, pc);
}
NWII_PIN_COLD uint32_t slow_read32(uint32_t address, uint32_t pc) {
    return memory_object().read32(address, pc);
}
NWII_PIN_COLD uint64_t slow_read64(uint32_t address, uint32_t pc) {
    return memory_object().read64(address, pc);
}
NWII_PIN_COLD void slow_write8(uint32_t address, uint8_t value, uint32_t pc) {
    memory_object().write8(address, value, pc);
}
NWII_PIN_COLD void slow_write16(uint32_t address, uint16_t value, uint32_t pc) {
    memory_object().write16(address, value, pc);
}
NWII_PIN_COLD void slow_write32(uint32_t address, uint32_t value, uint32_t pc) {
    memory_object().write32(address, value, pc);
}
NWII_PIN_COLD void slow_write64(uint32_t address, uint64_t value, uint32_t pc) {
    memory_object().write64(address, value, pc);
}

void enter(BlockPointer block, runtime::CPUContext& cpu, GuestMemory& memory) {
    ::nwii::runtime::fault::ensure(memory);  // nxfault: a fault-codegen image needs its table + coherence first (one compare)
    g_memory.store(&memory, std::memory_order_relaxed);
    uint8_t* const attr = memory.pinned_attr();
    block(cpu, attr, attr + GuestMemory::kPinnedAttrBytes, entry_budget(cpu),
          load_gpr(cpu, 0), load_gpr(cpu, 1), load_gpr(cpu, 2),
          load_gpr(cpu, 3), load_gpr(cpu, 4));
}
} // namespace nwii::runtime::pin
