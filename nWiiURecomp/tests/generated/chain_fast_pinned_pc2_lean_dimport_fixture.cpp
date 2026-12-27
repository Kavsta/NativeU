#include "runtime/shard_abi.h"
#include "runtime/patch_guard.h"

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void recomp_02000030_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void recomp_02000000_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000000: 0x38630001
    cpu.gpr[3] = cpu.gpr[3] + static_cast<uint32_t>(1);
    // 0x02000004: 0x4800002D
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02000004}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02000030, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000000);
        throw;
    } catch (...) {
        cpu.pc = 0x02000000;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000000);
        throw;
    }
    cpu.account(2);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000030 && nwii::runtime::pin::chain_lean(cpu.budget, 0x02000030, 2)) {
            NWII_MUSTTAIL return recomp_02000030_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void recomp_02000000(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000000_p, cpu, memory);
}

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void recomp_02000000_p(NWII_PIN_TYPES);
extern "C" NWII_PIN_CC void recomp_02000014_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void recomp_02000008_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000008: 0x38840002
    cpu.gpr[4] = cpu.gpr[4] + static_cast<uint32_t>(2);
    // 0x0200000C: 0x2C030006
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x0200000C}; nwii::runtime::pin::ppc::nopc::cmpi(nwii_v, 0, 3, 6); }
    // 0x02000010: 0x4180FFF0
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02000010}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x02000000, 12, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000008);
        throw;
    } catch (...) {
        cpu.pc = 0x02000008;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000008);
        throw;
    }
    cpu.account(3);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000000 && nwii::runtime::pin::chain_lean(cpu.budget, 0x02000000, 2)) {
            NWII_MUSTTAIL return recomp_02000000_p(NWII_PIN_PASS);
        }
        if (nwii_next == 0x02000014 && nwii::runtime::pin::chain_lean(cpu.budget, 0x02000014, 1)) {
            NWII_MUSTTAIL return recomp_02000014_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void recomp_02000008(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000008_p, cpu, memory);
}

extern "C" void dispatch_recompiled_blocks_0000(nwii::runtime::CPUContext& cpu, nwii::runtime::GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case 0x02000000:
            if (nwii::runtime::range_has_patch(0x02000000, 2)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000000, 0x02000000) != 0x38630001) return;
            if (2 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000000(cpu, memory);
            break;
        case 0x02000008:
            if (nwii::runtime::range_has_patch(0x02000008, 3)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000008, 0x02000008) != 0x38840002) return;
            if (3 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000008(cpu, memory);
            break;
        default:
            return;
        }
    }
}

void register_recompiled_blocks_0000(nwii::runtime::Executor& nwii_executor) {
    const nwii::runtime::ShardRegistrar executor{nwii_executor};
    executor.register_native(0x02000000, 2, &dispatch_recompiled_blocks_0000, &recomp_02000000, &recomp_02000000_p);
    executor.register_native(0x02000008, 3, &dispatch_recompiled_blocks_0000, &recomp_02000008, &recomp_02000008_p);
}
#include "runtime/shard_abi.h"
#include "runtime/patch_guard.h"

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
#endif

extern "C" NWII_PIN_CC void recomp_02000014_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000014: 0x480000ED
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02000014}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02000100, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000014);
        throw;
    } catch (...) {
        cpu.pc = 0x02000014;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000014);
        throw;
    }
    cpu.account(1);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000100 && cpu.budget >= 2) {
            cpu.pc = 0x02000100;
            NWII_MUSTTAIL return nwii::runtime::pin::import_entry(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(1);
}

extern "C" void recomp_02000014(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000014_p, cpu, memory);
}

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void recomp_02000018_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000018: 0x38A50005
    cpu.gpr[5] = cpu.gpr[5] + static_cast<uint32_t>(5);
    // 0x0200001C: 0x48000008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x0200001C}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02000024, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000018);
        throw;
    } catch (...) {
        cpu.pc = 0x02000018;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000018);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void recomp_02000018(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000018_p, cpu, memory);
}

extern "C" void dispatch_recompiled_blocks_0001(nwii::runtime::CPUContext& cpu, nwii::runtime::GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case 0x02000014:
            if (nwii::runtime::range_has_patch(0x02000014, 1)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000014, 0x02000014) != 0x480000ED) return;
            if (1 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000014(cpu, memory);
            break;
        case 0x02000018:
            if (nwii::runtime::range_has_patch(0x02000018, 2)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000018, 0x02000018) != 0x38A50005) return;
            if (2 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000018(cpu, memory);
            break;
        default:
            return;
        }
    }
}

void register_recompiled_blocks_0001(nwii::runtime::Executor& nwii_executor) {
    const nwii::runtime::ShardRegistrar executor{nwii_executor};
    executor.register_native(0x02000014, 1, &dispatch_recompiled_blocks_0001, &recomp_02000014, &recomp_02000014_p);
    executor.register_native(0x02000018, 2, &dispatch_recompiled_blocks_0001, &recomp_02000018, &recomp_02000018_p);
}
#include "runtime/shard_abi.h"
#include "runtime/patch_guard.h"

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void recomp_02000020_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000020: 0x60000000
    cpu.gpr[0] = cpu.gpr[0] | 0;
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000020);
        throw;
    } catch (...) {
        cpu.pc = 0x02000020;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000020);
        throw;
    }
    cpu.account(1);
    nwii_next = 0x02000024;
    cpu.pc = nwii_next;
    cpu.flush_exit(1);
}

extern "C" void recomp_02000020(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000020_p, cpu, memory);
}

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void recomp_02000040_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void recomp_02000024_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000024: 0x80E80000
    cpu.gpr[7] = memory.read32(cpu.gpr[8] + static_cast<uint32_t>(0), 0x02000024);
    // 0x02000028: 0x48000018
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02000028}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02000040, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000024);
        throw;
    } catch (...) {
        cpu.pc = 0x02000024;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000024);
        throw;
    }
    cpu.account(2);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000040 && nwii::runtime::pin::chain_lean(cpu.budget, 0x02000040, 2)) {
            NWII_MUSTTAIL return recomp_02000040_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void recomp_02000024(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000024_p, cpu, memory);
}

extern "C" void dispatch_recompiled_blocks_0002(nwii::runtime::CPUContext& cpu, nwii::runtime::GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case 0x02000020:
            if (nwii::runtime::range_has_patch(0x02000020, 1)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000020, 0x02000020) != 0x60000000) return;
            if (1 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000020(cpu, memory);
            break;
        case 0x02000024:
            if (nwii::runtime::range_has_patch(0x02000024, 2)) return;
            if (cpu.native_executor != nullptr &&
                nwii::runtime::shard_is_patched(*cpu.native_executor, 0x02000024)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000024, 0x02000024) != 0x80E80000) return;
            if (2 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000024(cpu, memory);
            break;
        default:
            return;
        }
    }
}

void register_recompiled_blocks_0002(nwii::runtime::Executor& nwii_executor) {
    const nwii::runtime::ShardRegistrar executor{nwii_executor};
    executor.register_native(0x02000020, 1, &dispatch_recompiled_blocks_0002, &recomp_02000020, &recomp_02000020_p);
    executor.register_native(0x02000024, 2, &dispatch_recompiled_blocks_0002, &recomp_02000024, &recomp_02000024_p);
}
#include "runtime/shard_abi.h"
#include "runtime/patch_guard.h"

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void recomp_02000030_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void recomp_0200002C_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x0200002C: 0x60000000
    cpu.gpr[0] = cpu.gpr[0] | 0;
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x0200002C);
        throw;
    } catch (...) {
        cpu.pc = 0x0200002C;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x0200002C);
        throw;
    }
    cpu.account(1);
    nwii_next = 0x02000030;
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000030 && nwii::runtime::pin::chain_lean(cpu.budget, 0x02000030, 2)) {
            NWII_MUSTTAIL return recomp_02000030_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(1);
}

extern "C" void recomp_0200002C(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_0200002C_p, cpu, memory);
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

extern "C" NWII_PIN_CC void recomp_02000030_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000030: 0x38C60003
    cpu.gpr[6] = cpu.gpr[6] + static_cast<uint32_t>(3);
    // 0x02000034: 0x4E800020
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02000034}; nwii::runtime::pin::ppc::nopc::bclr(nwii_v, 0x14, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000030);
        throw;
    } catch (...) {
        cpu.pc = 0x02000030;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000030);
        throw;
    }
    cpu.account(2);
#if NWII_CAN_CHAIN
    {
        cpu.pc = nwii_next;
        if (const auto next = nwii::runtime::pin::indirect_lean(cpu.real, cpu.budget))
            NWII_MUSTTAIL return next(NWII_PIN_PASS);
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void recomp_02000030(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000030_p, cpu, memory);
}

extern "C" void dispatch_recompiled_blocks_0003(nwii::runtime::CPUContext& cpu, nwii::runtime::GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case 0x0200002C:
            if (nwii::runtime::range_has_patch(0x0200002C, 1)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x0200002C, 0x0200002C) != 0x60000000) return;
            if (1 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_0200002C(cpu, memory);
            break;
        case 0x02000030:
            if (nwii::runtime::range_has_patch(0x02000030, 2)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000030, 0x02000030) != 0x38C60003) return;
            if (2 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000030(cpu, memory);
            break;
        default:
            return;
        }
    }
}

void register_recompiled_blocks_0003(nwii::runtime::Executor& nwii_executor) {
    const nwii::runtime::ShardRegistrar executor{nwii_executor};
    executor.register_native(0x0200002C, 1, &dispatch_recompiled_blocks_0003, &recomp_0200002C, &recomp_0200002C_p);
    executor.register_native(0x02000030, 2, &dispatch_recompiled_blocks_0003, &recomp_02000030, &recomp_02000030_p);
}
#include "runtime/shard_abi.h"
#include "runtime/patch_guard.h"

#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void recomp_02000040_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void recomp_02000038_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000038: 0x60000000
    cpu.gpr[0] = cpu.gpr[0] | 0;
    // 0x0200003C: 0x60000000
    cpu.gpr[0] = cpu.gpr[0] | 0;
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000038);
        throw;
    } catch (...) {
        cpu.pc = 0x02000038;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000038);
        throw;
    }
    cpu.account(2);
    nwii_next = 0x02000040;
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000040 && nwii::runtime::pin::chain_lean(cpu.budget, 0x02000040, 2)) {
            NWII_MUSTTAIL return recomp_02000040_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void recomp_02000038(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000038_p, cpu, memory);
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

extern "C" NWII_PIN_CC void recomp_02000040_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02000040: 0x39290002
    cpu.gpr[9] = cpu.gpr[9] + static_cast<uint32_t>(2);
    // 0x02000044: 0x480000C1
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02000044}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02000104, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02000040);
        throw;
    } catch (...) {
        cpu.pc = 0x02000040;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02000040);
        throw;
    }
    cpu.account(2);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02000104 && cpu.budget >= 2) {
            cpu.pc = 0x02000104;
            NWII_MUSTTAIL return nwii::runtime::pin::import_entry(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void recomp_02000040(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&recomp_02000040_p, cpu, memory);
}

extern "C" void dispatch_recompiled_blocks_0004(nwii::runtime::CPUContext& cpu, nwii::runtime::GuestMemory& memory) {
    while (cpu.instruction_count < cpu.native_instruction_endpoint) {
        switch (cpu.pc) {
        case 0x02000038:
            if (nwii::runtime::range_has_patch(0x02000038, 2)) return;
            // ponytail: one host read per block; add a code-patch generation callback if profiling warrants it.
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000038, 0x02000038) != 0x60000000) return;
            if (2 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000038(cpu, memory);
            break;
        case 0x02000040:
            if (nwii::runtime::range_has_patch(0x02000040, 2)) return;
            if (cpu.native_executor == nullptr &&
                memory.read32(0x02000040, 0x02000040) != 0x39290002) return;
            if (2 > cpu.native_instruction_endpoint - cpu.instruction_count) return;
            recomp_02000040(cpu, memory);
            break;
        default:
            return;
        }
    }
}

void register_recompiled_blocks_0004(nwii::runtime::Executor& nwii_executor) {
    const nwii::runtime::ShardRegistrar executor{nwii_executor};
    executor.register_native(0x02000038, 2, &dispatch_recompiled_blocks_0004, &recomp_02000038, &recomp_02000038_p);
    executor.register_native(0x02000040, 2, &dispatch_recompiled_blocks_0004, &recomp_02000040, &recomp_02000040_p);
}
