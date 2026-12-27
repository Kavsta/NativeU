// pinregs (2026-12-22): out-of-line half of runtime/pinned_args.h.
#include "runtime/pinned_args.h"
#include "runtime/fault_table.h"
#include "runtime/executor.h"

#if defined(__clang__) || !defined(__GNUC__)
#include <setjmp.h>
#endif

namespace nwii::runtime::pin {
std::atomic<GuestMemory*> g_memory{nullptr};
bool g_table_pinned = false;  // nxcode: see indirect_target
bool g_leaf_entry = false;    // nxleafblk: see leaf_call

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

// nxleafblk: the armed entry. GCC: __builtin_setjmp (frame pointer, label, sp: three stores) in a function of its
// own (GCC does not inline a setjmp caller); the receiver is the bail path, after which the context already holds
// pc / instruction_count / native_bail of the bailed instruction and the pinned GPRs (nwii_leaf_bail). The block
// is a preserve_none function, so this function saves the callee-saved registers anyway; longjmp restores sp and
// the frame pointer, the epilogue the rest. Hosts without the GCC builtins (clang): _setjmp / _longjmp.
[[gnu::noinline]] void leaf_call(BlockPointer block, runtime::CPUContext& cpu, uint8_t* attr) {
#if defined(__GNUC__) && !defined(__clang__)
    void* buffer[5];
    if (__builtin_setjmp(buffer) == 0) {
        cpu.leaf_jmp = buffer;
#else
    jmp_buf buffer;
    if (_setjmp(buffer) == 0) {
        cpu.leaf_jmp = &buffer;
#endif
        try {
            block(cpu, attr, attr + GuestMemory::kPinnedAttrBytes, entry_budget(cpu),
                  load_gpr(cpu, 0), load_gpr(cpu, 1), load_gpr(cpu, 2),
                  load_gpr(cpu, 3), load_gpr(cpu, 4));
        } catch (...) {
            cpu.leaf_jmp = nullptr;  // GuestFault and friends from the block's own handlers
            throw;
        }
    }
    cpu.leaf_jmp = nullptr;
}

void enter(BlockPointer block, runtime::CPUContext& cpu, GuestMemory& memory) {
    ::nwii::runtime::fault::ensure(memory);  // nxfault: a fault-codegen image needs its table + coherence first (one compare)
    g_memory.store(&memory, std::memory_order_relaxed);
    uint8_t* const attr = memory.pinned_attr();
    if (g_leaf_entry) {
        leaf_call(block, cpu, attr);
        return;
    }
    block(cpu, attr, attr + GuestMemory::kPinnedAttrBytes, entry_budget(cpu),
          load_gpr(cpu, 0), load_gpr(cpu, 1), load_gpr(cpu, 2),
          load_gpr(cpu, 3), load_gpr(cpu, 4));
}
// nximport --direct-imports. The pinned arguments go back into the context
// first (spill = flush_exit for a chainable budget, the only kind the
// generated tail passes), so the import, a slice end, a fault report or a
// save state all see the state the lean loop has at this import.
NWII_PIN_CC void import_entry(NWII_PIN_PARAMS) {
    runtime::CPUContext& cpu = nwii_pin_cpu;
    spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    runtime::Executor* const executor = cpu.import_direct;
    if (executor == nullptr || nwii_pin_budget < 2) {
        if (executor != nullptr && runtime::Executor::exit_causes_on()) runtime::Executor::note_direct_miss();
        return;  // not armed, or the slice ends before the import: the executor decides
    }
    if (!executor->direct_import(cpu)) return;
#if NWII_CAN_CHAIN
    // The lean loop's next iteration: the block at lr, if it fits the slice
    // (entry_budget: kNoChain once the count reached the end) and no patch
    // bracket covers it; else back to the executor, which decides exactly.
    const int64_t budget = entry_budget(cpu);
    if (const auto next = indirect_lean(cpu, budget))
        NWII_MUSTTAIL return next(cpu, nwii_pin_attr, nwii_pin_base, budget, load_gpr(cpu, 0), load_gpr(cpu, 1),
                                  load_gpr(cpu, 2), load_gpr(cpu, 3), load_gpr(cpu, 4));
#endif
}
} // namespace nwii::runtime::pin
