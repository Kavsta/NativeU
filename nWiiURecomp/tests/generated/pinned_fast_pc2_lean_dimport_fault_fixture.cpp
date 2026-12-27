#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"

extern "C" void batch_fault_plain(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    // 0x02100000: 0x38630001
    ++cpu.instruction_count;
    cpu.gpr[3] = cpu.gpr[3] + static_cast<uint32_t>(1);
    cpu.pc += 4;
    // 0x02100004: 0x80940000
    ++cpu.instruction_count;
    cpu.gpr[4] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(0), cpu.pc);
    cpu.pc += 4;
    // 0x02100008: 0x38A50001
    ++cpu.instruction_count;
    cpu.gpr[5] = cpu.gpr[5] + static_cast<uint32_t>(1);
    cpu.pc += 4;
    // 0x0210000C: 0x80D50000
    ++cpu.instruction_count;
    cpu.gpr[6] = memory.read32(cpu.gpr[21] + static_cast<uint32_t>(0), cpu.pc);
    cpu.pc += 4;
    // 0x02100010: 0x90760004
    ++cpu.instruction_count;
    memory.write32(cpu.gpr[22] + static_cast<uint32_t>(4), cpu.gpr[3], cpu.pc);
    cpu.pc += 4;
    // 0x02100014: 0x38E70001
    ++cpu.instruction_count;
    cpu.gpr[7] = cpu.gpr[7] + static_cast<uint32_t>(1);
    cpu.pc += 4;
    // 0x02100018: 0x81170000
    ++cpu.instruction_count;
    cpu.gpr[8] = memory.read32(cpu.gpr[23] + static_cast<uint32_t>(0), cpu.pc);
    cpu.pc += 4;
    // 0x0210001C: 0x480000E5
    ++cpu.instruction_count;
    nwii::runtime::ppc::b(cpu, 0x02100100, true);
}

#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void batch_fault_batched(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02100000: 0x38630001
    cpu.gpr[3] = cpu.gpr[3] + static_cast<uint32_t>(1);
    // 0x02100004: 0x80940000
    cpu.gpr[4] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(0), 0x02100004);
    // 0x02100008: 0x38A50001
    cpu.gpr[5] = cpu.gpr[5] + static_cast<uint32_t>(1);
    // 0x0210000C: 0x80D50000
    cpu.gpr[6] = memory.read32(cpu.gpr[21] + static_cast<uint32_t>(0), 0x0210000C);
    // 0x02100010: 0x90760004
    memory.write32(cpu.gpr[22] + static_cast<uint32_t>(4), cpu.gpr[3], 0x02100010);
    // 0x02100014: 0x38E70001
    cpu.gpr[7] = cpu.gpr[7] + static_cast<uint32_t>(1);
    // 0x02100018: 0x81170000
    cpu.gpr[8] = memory.read32(cpu.gpr[23] + static_cast<uint32_t>(0), 0x02100018);
    // 0x0210001C: 0x480000E5
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x0210001C}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02100100, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02100000);
        throw;
    } catch (...) {
        cpu.pc = 0x02100000;
        nwii::runtime::batch_fault(cpu, 0x02100000);
        throw;
    }
    cpu.instruction_count += 8;
    cpu.pc = nwii_next;
}

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
#endif

extern "C" NWII_PIN_CC void batch_fault_pinned_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02100000: 0x38630001
    cpu.gpr[3] = cpu.gpr[3] + static_cast<uint32_t>(1);
    // 0x02100004: 0x80940000
    cpu.gpr[4] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(0), 0x02100004);
    // 0x02100008: 0x38A50001
    cpu.gpr[5] = cpu.gpr[5] + static_cast<uint32_t>(1);
    // 0x0210000C: 0x80D50000
    cpu.gpr[6] = memory.read32(cpu.gpr[21] + static_cast<uint32_t>(0), 0x0210000C);
    // 0x02100010: 0x90760004
    memory.write32(cpu.gpr[22] + static_cast<uint32_t>(4), cpu.gpr[3], 0x02100010);
    // 0x02100014: 0x38E70001
    cpu.gpr[7] = cpu.gpr[7] + static_cast<uint32_t>(1);
    // 0x02100018: 0x81170000
    cpu.gpr[8] = memory.read32(cpu.gpr[23] + static_cast<uint32_t>(0), 0x02100018);
    // 0x0210001C: 0x480000E5
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x0210001C}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02100100, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02100000);
        throw;
    } catch (...) {
        cpu.pc = 0x02100000;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02100000);
        throw;
    }
    cpu.account(8);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02100100 && cpu.budget >= 2) {
            cpu.pc = 0x02100100;
            NWII_MUSTTAIL return nwii::runtime::pin::import_entry(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void batch_fault_pinned(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&batch_fault_pinned_p, cpu, memory);
}

#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void multiword_plain(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02100200: 0xBFB40000
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02100200}; nwii::runtime::ppc::nopc::stmw(nwii_v, memory, 29, 20, 0); }
    // 0x02100204: 0x38630001
    cpu.gpr[3] = cpu.gpr[3] + static_cast<uint32_t>(1);
    // 0x02100208: 0xBB950000
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02100208}; nwii::runtime::ppc::nopc::lmw(nwii_v, memory, 28, 21, 0); }
    // 0x0210020C: 0x4BFFFEF5
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x0210020C}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02100100, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02100200);
        throw;
    } catch (...) {
        cpu.pc = 0x02100200;
        nwii::runtime::batch_fault(cpu, 0x02100200);
        throw;
    }
    cpu.instruction_count += 4;
    cpu.pc = nwii_next;
}

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
#endif

extern "C" NWII_PIN_CC void multiword_pinned_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02100200: 0xBFB40000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        memory.write32(nwii_ea + 0u, cpu.gpr[29], 0x02100200);
        memory.write32(nwii_ea + 4u, cpu.gpr[30], 0x02100200);
        memory.write32(nwii_ea + 8u, cpu.gpr[31], 0x02100200);
    }
    // 0x02100204: 0x38630001
    cpu.gpr[3] = cpu.gpr[3] + static_cast<uint32_t>(1);
    // 0x02100208: 0xBB950000
    {
        const uint32_t nwii_ea = cpu.gpr[21] + static_cast<uint32_t>(0);
        cpu.gpr[28] = memory.read32(nwii_ea + 0u, 0x02100208);
        cpu.gpr[29] = memory.read32(nwii_ea + 4u, 0x02100208);
        cpu.gpr[30] = memory.read32(nwii_ea + 8u, 0x02100208);
        cpu.gpr[31] = memory.read32(nwii_ea + 12u, 0x02100208);
    }
    // 0x0210020C: 0x4BFFFEF5
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x0210020C}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02100100, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02100200);
        throw;
    } catch (...) {
        cpu.pc = 0x02100200;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02100200);
        throw;
    }
    cpu.account(4);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02100100 && cpu.budget >= 2) {
            cpu.pc = 0x02100100;
            NWII_MUSTTAIL return nwii::runtime::pin::import_entry(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(4);
}

extern "C" void multiword_pinned(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&multiword_pinned_p, cpu, memory);
}
