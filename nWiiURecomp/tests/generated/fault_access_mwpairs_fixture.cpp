// case 0: lwz
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400000: 0x80740008
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(8), 0x02400000);
    // 0x02400004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400004);
    // 0x02400008: 0x48000019
    cpu.pc = 0x02400008;
    nwii::runtime::pin::ppc::b(cpu, 0x02400020, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_0_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400000: 0x80740008
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(8), 0x02400000);
    // 0x02400004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400004);
    // 0x02400008: 0x48000019
    cpu.pc = 0x02400008;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400020, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_0_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400000};
    (void)memory;
    try {
    // 0x02400000: 0x80740008
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(8), 0x02400000);
    // 0x02400004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400004);
    // 0x02400008: 0x48000019
    cpu.pc = 0x02400008;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400020, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_0_p, cpu, memory);
}
// case 1: lwzu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400040: 0x84740008
    cpu.pc = 0x02400040;
    nwii::runtime::pin::ppc::lwzu(cpu, memory, 3, 20, 8);
    // 0x02400044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400044);
    // 0x02400048: 0x48000019
    cpu.pc = 0x02400048;
    nwii::runtime::pin::ppc::b(cpu, 0x02400060, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_1_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400040: 0x84740008
    cpu.pc = 0x02400040;
    nwii::runtime::pin::fault::ppc::lwzu(cpu, memory, 3, 20, 8);
    // 0x02400044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400044);
    // 0x02400048: 0x48000019
    cpu.pc = 0x02400048;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400060, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_1_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400040};
    (void)memory;
    try {
    // 0x02400040: 0x84740008
    cpu.pc = 0x02400040;
    nwii::runtime::pin::leaf::ppc::lwzu(cpu, memory, 3, 20, 8);
    // 0x02400044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400044);
    // 0x02400048: 0x48000019
    cpu.pc = 0x02400048;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400060, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_1_p, cpu, memory);
}
// case 2: lbz
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400080: 0x88740003
    cpu.pc = 0x02400080;
    nwii::runtime::pin::ppc::lbz(cpu, memory, 3, 20, 3);
    // 0x02400084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400084);
    // 0x02400088: 0x48000019
    cpu.pc = 0x02400088;
    nwii::runtime::pin::ppc::b(cpu, 0x024000A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_2_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400080: 0x88740003
    cpu.pc = 0x02400080;
    nwii::runtime::pin::fault::ppc::lbz(cpu, memory, 3, 20, 3);
    // 0x02400084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400084);
    // 0x02400088: 0x48000019
    cpu.pc = 0x02400088;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024000A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_2_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400080};
    (void)memory;
    try {
    // 0x02400080: 0x88740003
    cpu.pc = 0x02400080;
    nwii::runtime::pin::leaf::ppc::lbz(cpu, memory, 3, 20, 3);
    // 0x02400084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400084);
    // 0x02400088: 0x48000019
    cpu.pc = 0x02400088;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024000A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_2_p, cpu, memory);
}
// case 3: lbzu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024000C0: 0x8C740005
    cpu.pc = 0x024000C0;
    nwii::runtime::pin::ppc::lbzu(cpu, memory, 3, 20, 5);
    // 0x024000C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024000C4);
    // 0x024000C8: 0x48000019
    cpu.pc = 0x024000C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024000E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_3_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024000C0: 0x8C740005
    cpu.pc = 0x024000C0;
    nwii::runtime::pin::fault::ppc::lbzu(cpu, memory, 3, 20, 5);
    // 0x024000C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024000C4);
    // 0x024000C8: 0x48000019
    cpu.pc = 0x024000C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024000E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_3_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024000C0};
    (void)memory;
    try {
    // 0x024000C0: 0x8C740005
    cpu.pc = 0x024000C0;
    nwii::runtime::pin::leaf::ppc::lbzu(cpu, memory, 3, 20, 5);
    // 0x024000C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024000C4);
    // 0x024000C8: 0x48000019
    cpu.pc = 0x024000C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024000E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_3_p, cpu, memory);
}
// case 4: stw
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400100: 0x90740008
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(8), cpu.gpr[3], 0x02400100);
    // 0x02400104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400104);
    // 0x02400108: 0x48000019
    cpu.pc = 0x02400108;
    nwii::runtime::pin::ppc::b(cpu, 0x02400120, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_4_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400100: 0x90740008
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(8), cpu.gpr[3], 0x02400100);
    // 0x02400104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400104);
    // 0x02400108: 0x48000019
    cpu.pc = 0x02400108;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400120, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_4_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400100};
    (void)memory;
    try {
    // 0x02400100: 0x90740008
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(8), cpu.gpr[3], 0x02400100);
    // 0x02400104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400104);
    // 0x02400108: 0x48000019
    cpu.pc = 0x02400108;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400120, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_4_p, cpu, memory);
}
// case 5: stwu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400140: 0x9474FFF8
    cpu.pc = 0x02400140;
    nwii::runtime::pin::ppc::stwu(cpu, memory, 3, 20, -8);
    // 0x02400144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400144);
    // 0x02400148: 0x48000019
    cpu.pc = 0x02400148;
    nwii::runtime::pin::ppc::b(cpu, 0x02400160, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_5_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400140: 0x9474FFF8
    cpu.pc = 0x02400140;
    nwii::runtime::pin::fault::ppc::stwu(cpu, memory, 3, 20, -8);
    // 0x02400144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400144);
    // 0x02400148: 0x48000019
    cpu.pc = 0x02400148;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400160, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_5_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400140};
    (void)memory;
    try {
    // 0x02400140: 0x9474FFF8
    cpu.pc = 0x02400140;
    nwii::runtime::pin::leaf::ppc::stwu(cpu, memory, 3, 20, -8);
    // 0x02400144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400144);
    // 0x02400148: 0x48000019
    cpu.pc = 0x02400148;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400160, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_5_p, cpu, memory);
}
// case 6: stb
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400180: 0x98740007
    cpu.pc = 0x02400180;
    nwii::runtime::pin::ppc::stb(cpu, memory, 3, 20, 7);
    // 0x02400184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400184);
    // 0x02400188: 0x48000019
    cpu.pc = 0x02400188;
    nwii::runtime::pin::ppc::b(cpu, 0x024001A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_6_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400180: 0x98740007
    cpu.pc = 0x02400180;
    nwii::runtime::pin::fault::ppc::stb(cpu, memory, 3, 20, 7);
    // 0x02400184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400184);
    // 0x02400188: 0x48000019
    cpu.pc = 0x02400188;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024001A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_6_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400180};
    (void)memory;
    try {
    // 0x02400180: 0x98740007
    cpu.pc = 0x02400180;
    nwii::runtime::pin::leaf::ppc::stb(cpu, memory, 3, 20, 7);
    // 0x02400184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400184);
    // 0x02400188: 0x48000019
    cpu.pc = 0x02400188;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024001A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_6_p, cpu, memory);
}
// case 7: stbu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024001C0: 0x9C740009
    cpu.pc = 0x024001C0;
    nwii::runtime::pin::ppc::stbu(cpu, memory, 3, 20, 9);
    // 0x024001C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001C4);
    // 0x024001C8: 0x48000019
    cpu.pc = 0x024001C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024001E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_7_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024001C0: 0x9C740009
    cpu.pc = 0x024001C0;
    nwii::runtime::pin::fault::ppc::stbu(cpu, memory, 3, 20, 9);
    // 0x024001C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001C4);
    // 0x024001C8: 0x48000019
    cpu.pc = 0x024001C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024001E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_7_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024001C0};
    (void)memory;
    try {
    // 0x024001C0: 0x9C740009
    cpu.pc = 0x024001C0;
    nwii::runtime::pin::leaf::ppc::stbu(cpu, memory, 3, 20, 9);
    // 0x024001C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001C4);
    // 0x024001C8: 0x48000019
    cpu.pc = 0x024001C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024001E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_7_p, cpu, memory);
}
// case 8: lhz
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400200: 0xA0740002
    cpu.pc = 0x02400200;
    nwii::runtime::pin::ppc::lhz(cpu, memory, 3, 20, 2);
    // 0x02400204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400204);
    // 0x02400208: 0x48000019
    cpu.pc = 0x02400208;
    nwii::runtime::pin::ppc::b(cpu, 0x02400220, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_8_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400200: 0xA0740002
    cpu.pc = 0x02400200;
    nwii::runtime::pin::fault::ppc::lhz(cpu, memory, 3, 20, 2);
    // 0x02400204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400204);
    // 0x02400208: 0x48000019
    cpu.pc = 0x02400208;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400220, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_8_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400200};
    (void)memory;
    try {
    // 0x02400200: 0xA0740002
    cpu.pc = 0x02400200;
    nwii::runtime::pin::leaf::ppc::lhz(cpu, memory, 3, 20, 2);
    // 0x02400204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400204);
    // 0x02400208: 0x48000019
    cpu.pc = 0x02400208;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400220, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_8_p, cpu, memory);
}
// case 9: lhzu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400240: 0xA4740006
    cpu.pc = 0x02400240;
    nwii::runtime::pin::ppc::lhzu(cpu, memory, 3, 20, 6);
    // 0x02400244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400244);
    // 0x02400248: 0x48000019
    cpu.pc = 0x02400248;
    nwii::runtime::pin::ppc::b(cpu, 0x02400260, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_9_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400240: 0xA4740006
    cpu.pc = 0x02400240;
    nwii::runtime::pin::fault::ppc::lhzu(cpu, memory, 3, 20, 6);
    // 0x02400244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400244);
    // 0x02400248: 0x48000019
    cpu.pc = 0x02400248;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400260, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_9_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400240};
    (void)memory;
    try {
    // 0x02400240: 0xA4740006
    cpu.pc = 0x02400240;
    nwii::runtime::pin::leaf::ppc::lhzu(cpu, memory, 3, 20, 6);
    // 0x02400244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400244);
    // 0x02400248: 0x48000019
    cpu.pc = 0x02400248;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400260, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_9_p, cpu, memory);
}
// case 10: lha
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400280: 0xA874000A
    cpu.pc = 0x02400280;
    nwii::runtime::pin::ppc::lha(cpu, memory, 3, 20, 10);
    // 0x02400284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400284);
    // 0x02400288: 0x48000019
    cpu.pc = 0x02400288;
    nwii::runtime::pin::ppc::b(cpu, 0x024002A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_10_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400280: 0xA874000A
    cpu.pc = 0x02400280;
    nwii::runtime::pin::fault::ppc::lha(cpu, memory, 3, 20, 10);
    // 0x02400284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400284);
    // 0x02400288: 0x48000019
    cpu.pc = 0x02400288;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024002A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_10_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400280};
    (void)memory;
    try {
    // 0x02400280: 0xA874000A
    cpu.pc = 0x02400280;
    nwii::runtime::pin::leaf::ppc::lha(cpu, memory, 3, 20, 10);
    // 0x02400284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400284);
    // 0x02400288: 0x48000019
    cpu.pc = 0x02400288;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024002A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_10_p, cpu, memory);
}
// case 11: lhau
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024002C0: 0xAC74000E
    cpu.pc = 0x024002C0;
    nwii::runtime::pin::ppc::lhau(cpu, memory, 3, 20, 14);
    // 0x024002C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002C4);
    // 0x024002C8: 0x48000019
    cpu.pc = 0x024002C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024002E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_11_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024002C0: 0xAC74000E
    cpu.pc = 0x024002C0;
    nwii::runtime::pin::fault::ppc::lhau(cpu, memory, 3, 20, 14);
    // 0x024002C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002C4);
    // 0x024002C8: 0x48000019
    cpu.pc = 0x024002C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024002E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_11_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024002C0};
    (void)memory;
    try {
    // 0x024002C0: 0xAC74000E
    cpu.pc = 0x024002C0;
    nwii::runtime::pin::leaf::ppc::lhau(cpu, memory, 3, 20, 14);
    // 0x024002C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002C4);
    // 0x024002C8: 0x48000019
    cpu.pc = 0x024002C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024002E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_11_p, cpu, memory);
}
// case 12: sth
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400300: 0xB0740012
    cpu.pc = 0x02400300;
    nwii::runtime::pin::ppc::sth(cpu, memory, 3, 20, 18);
    // 0x02400304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400304);
    // 0x02400308: 0x48000019
    cpu.pc = 0x02400308;
    nwii::runtime::pin::ppc::b(cpu, 0x02400320, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_12_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400300: 0xB0740012
    cpu.pc = 0x02400300;
    nwii::runtime::pin::fault::ppc::sth(cpu, memory, 3, 20, 18);
    // 0x02400304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400304);
    // 0x02400308: 0x48000019
    cpu.pc = 0x02400308;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400320, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_12_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400300};
    (void)memory;
    try {
    // 0x02400300: 0xB0740012
    cpu.pc = 0x02400300;
    nwii::runtime::pin::leaf::ppc::sth(cpu, memory, 3, 20, 18);
    // 0x02400304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400304);
    // 0x02400308: 0x48000019
    cpu.pc = 0x02400308;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400320, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_12_p, cpu, memory);
}
// case 13: sthu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400340: 0xB4740016
    cpu.pc = 0x02400340;
    nwii::runtime::pin::ppc::sthu(cpu, memory, 3, 20, 22);
    // 0x02400344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400344);
    // 0x02400348: 0x48000019
    cpu.pc = 0x02400348;
    nwii::runtime::pin::ppc::b(cpu, 0x02400360, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_13_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400340: 0xB4740016
    cpu.pc = 0x02400340;
    nwii::runtime::pin::fault::ppc::sthu(cpu, memory, 3, 20, 22);
    // 0x02400344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400344);
    // 0x02400348: 0x48000019
    cpu.pc = 0x02400348;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400360, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_13_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400340};
    (void)memory;
    try {
    // 0x02400340: 0xB4740016
    cpu.pc = 0x02400340;
    nwii::runtime::pin::leaf::ppc::sthu(cpu, memory, 3, 20, 22);
    // 0x02400344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400344);
    // 0x02400348: 0x48000019
    cpu.pc = 0x02400348;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400360, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_13_p, cpu, memory);
}
// case 14: lmw
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400380: 0xBB940010
    cpu.pc = 0x02400380;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[28] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[29] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400384);
    // 0x02400388: 0x48000019
    cpu.pc = 0x02400388;
    nwii::runtime::pin::ppc::b(cpu, 0x024003A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_14_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400380: 0xBB940010
    cpu.pc = 0x02400380;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[28] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[29] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400384);
    // 0x02400388: 0x48000019
    cpu.pc = 0x02400388;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024003A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_14_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400380};
    (void)memory;
    try {
    // 0x02400380: 0xBB940010
    cpu.pc = 0x02400380;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[28] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[29] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400384);
    // 0x02400388: 0x48000019
    cpu.pc = 0x02400388;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024003A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_14_p, cpu, memory);
}
// case 15: stmw
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_15_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024003C0: 0xBF740020
    cpu.pc = 0x024003C0;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(32);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x024003C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024003C4);
    // 0x024003C8: 0x48000019
    cpu.pc = 0x024003C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024003E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_15_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_15_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024003C0: 0xBF740020
    cpu.pc = 0x024003C0;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(32);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x024003C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024003C4);
    // 0x024003C8: 0x48000019
    cpu.pc = 0x024003C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024003E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_15_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_15_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024003C0};
    (void)memory;
    try {
    // 0x024003C0: 0xBF740020
    cpu.pc = 0x024003C0;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(32);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x024003C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024003C4);
    // 0x024003C8: 0x48000019
    cpu.pc = 0x024003C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024003E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_15_p, cpu, memory);
}
// case 16: lfs
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_16_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400400: 0xC0340004
    cpu.pc = 0x02400400;
    nwii::runtime::pin::ppc::lfs(cpu, memory, 1, 20, 4);
    // 0x02400404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400404);
    // 0x02400408: 0x48000019
    cpu.pc = 0x02400408;
    nwii::runtime::pin::ppc::b(cpu, 0x02400420, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_16_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_16_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400400: 0xC0340004
    cpu.pc = 0x02400400;
    nwii::runtime::pin::fault::ppc::lfs(cpu, memory, 1, 20, 4);
    // 0x02400404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400404);
    // 0x02400408: 0x48000019
    cpu.pc = 0x02400408;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400420, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_16_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_16_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400400};
    (void)memory;
    try {
    // 0x02400400: 0xC0340004
    cpu.pc = 0x02400400;
    nwii::runtime::pin::leaf::ppc::lfs(cpu, memory, 1, 20, 4);
    // 0x02400404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400404);
    // 0x02400408: 0x48000019
    cpu.pc = 0x02400408;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400420, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_16_p, cpu, memory);
}
// case 17: lfsu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_17_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400440: 0xC4340008
    cpu.pc = 0x02400440;
    nwii::runtime::pin::ppc::lfsu(cpu, memory, 1, 20, 8);
    // 0x02400444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400444);
    // 0x02400448: 0x48000019
    cpu.pc = 0x02400448;
    nwii::runtime::pin::ppc::b(cpu, 0x02400460, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_17(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_17_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_17_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400440: 0xC4340008
    cpu.pc = 0x02400440;
    nwii::runtime::pin::fault::ppc::lfsu(cpu, memory, 1, 20, 8);
    // 0x02400444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400444);
    // 0x02400448: 0x48000019
    cpu.pc = 0x02400448;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400460, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_17(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_17_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_17_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400440};
    (void)memory;
    try {
    // 0x02400440: 0xC4340008
    cpu.pc = 0x02400440;
    nwii::runtime::pin::leaf::ppc::lfsu(cpu, memory, 1, 20, 8);
    // 0x02400444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400444);
    // 0x02400448: 0x48000019
    cpu.pc = 0x02400448;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400460, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_17(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_17_p, cpu, memory);
}
// case 18: lfd
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_18_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400480: 0xC8340010
    cpu.pc = 0x02400480;
    nwii::runtime::pin::ppc::lfd(cpu, memory, 1, 20, 16);
    // 0x02400484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400484);
    // 0x02400488: 0x48000019
    cpu.pc = 0x02400488;
    nwii::runtime::pin::ppc::b(cpu, 0x024004A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_18(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_18_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_18_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400480: 0xC8340010
    cpu.pc = 0x02400480;
    nwii::runtime::pin::fault::ppc::lfd(cpu, memory, 1, 20, 16);
    // 0x02400484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400484);
    // 0x02400488: 0x48000019
    cpu.pc = 0x02400488;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024004A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_18(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_18_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_18_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400480};
    (void)memory;
    try {
    // 0x02400480: 0xC8340010
    cpu.pc = 0x02400480;
    nwii::runtime::pin::leaf::ppc::lfd(cpu, memory, 1, 20, 16);
    // 0x02400484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400484);
    // 0x02400488: 0x48000019
    cpu.pc = 0x02400488;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024004A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_18(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_18_p, cpu, memory);
}
// case 19: lfdu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_19_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024004C0: 0xCC340018
    cpu.pc = 0x024004C0;
    nwii::runtime::pin::ppc::lfdu(cpu, memory, 1, 20, 24);
    // 0x024004C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024004C4);
    // 0x024004C8: 0x48000019
    cpu.pc = 0x024004C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024004E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_19(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_19_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_19_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024004C0: 0xCC340018
    cpu.pc = 0x024004C0;
    nwii::runtime::pin::fault::ppc::lfdu(cpu, memory, 1, 20, 24);
    // 0x024004C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024004C4);
    // 0x024004C8: 0x48000019
    cpu.pc = 0x024004C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024004E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_19(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_19_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_19_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024004C0};
    (void)memory;
    try {
    // 0x024004C0: 0xCC340018
    cpu.pc = 0x024004C0;
    nwii::runtime::pin::leaf::ppc::lfdu(cpu, memory, 1, 20, 24);
    // 0x024004C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024004C4);
    // 0x024004C8: 0x48000019
    cpu.pc = 0x024004C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024004E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_19(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_19_p, cpu, memory);
}
// case 20: stfs
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_20_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400500: 0xD0540004
    cpu.pc = 0x02400500;
    nwii::runtime::pin::ppc::stfs(cpu, memory, 2, 20, 4);
    // 0x02400504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400504);
    // 0x02400508: 0x48000019
    cpu.pc = 0x02400508;
    nwii::runtime::pin::ppc::b(cpu, 0x02400520, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_20(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_20_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_20_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400500: 0xD0540004
    cpu.pc = 0x02400500;
    nwii::runtime::pin::fault::ppc::stfs(cpu, memory, 2, 20, 4);
    // 0x02400504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400504);
    // 0x02400508: 0x48000019
    cpu.pc = 0x02400508;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400520, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_20(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_20_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_20_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400500};
    (void)memory;
    try {
    // 0x02400500: 0xD0540004
    cpu.pc = 0x02400500;
    nwii::runtime::pin::leaf::ppc::stfs(cpu, memory, 2, 20, 4);
    // 0x02400504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400504);
    // 0x02400508: 0x48000019
    cpu.pc = 0x02400508;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400520, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_20(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_20_p, cpu, memory);
}
// case 21: stfsu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_21_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400540: 0xD454000C
    cpu.pc = 0x02400540;
    nwii::runtime::pin::ppc::stfsu(cpu, memory, 2, 20, 12);
    // 0x02400544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400544);
    // 0x02400548: 0x48000019
    cpu.pc = 0x02400548;
    nwii::runtime::pin::ppc::b(cpu, 0x02400560, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_21(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_21_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_21_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400540: 0xD454000C
    cpu.pc = 0x02400540;
    nwii::runtime::pin::fault::ppc::stfsu(cpu, memory, 2, 20, 12);
    // 0x02400544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400544);
    // 0x02400548: 0x48000019
    cpu.pc = 0x02400548;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400560, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_21(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_21_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_21_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400540};
    (void)memory;
    try {
    // 0x02400540: 0xD454000C
    cpu.pc = 0x02400540;
    nwii::runtime::pin::leaf::ppc::stfsu(cpu, memory, 2, 20, 12);
    // 0x02400544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400544);
    // 0x02400548: 0x48000019
    cpu.pc = 0x02400548;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400560, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_21(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_21_p, cpu, memory);
}
// case 22: stfd
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_22_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400580: 0xD8540010
    cpu.pc = 0x02400580;
    nwii::runtime::pin::ppc::stfd(cpu, memory, 2, 20, 16);
    // 0x02400584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400584);
    // 0x02400588: 0x48000019
    cpu.pc = 0x02400588;
    nwii::runtime::pin::ppc::b(cpu, 0x024005A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_22(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_22_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_22_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400580: 0xD8540010
    cpu.pc = 0x02400580;
    nwii::runtime::pin::fault::ppc::stfd(cpu, memory, 2, 20, 16);
    // 0x02400584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400584);
    // 0x02400588: 0x48000019
    cpu.pc = 0x02400588;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024005A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_22(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_22_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_22_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400580};
    (void)memory;
    try {
    // 0x02400580: 0xD8540010
    cpu.pc = 0x02400580;
    nwii::runtime::pin::leaf::ppc::stfd(cpu, memory, 2, 20, 16);
    // 0x02400584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400584);
    // 0x02400588: 0x48000019
    cpu.pc = 0x02400588;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024005A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_22(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_22_p, cpu, memory);
}
// case 23: stfdu
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_23_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024005C0: 0xDC540020
    cpu.pc = 0x024005C0;
    nwii::runtime::pin::ppc::stfdu(cpu, memory, 2, 20, 32);
    // 0x024005C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005C4);
    // 0x024005C8: 0x48000019
    cpu.pc = 0x024005C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024005E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_23(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_23_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_23_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024005C0: 0xDC540020
    cpu.pc = 0x024005C0;
    nwii::runtime::pin::fault::ppc::stfdu(cpu, memory, 2, 20, 32);
    // 0x024005C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005C4);
    // 0x024005C8: 0x48000019
    cpu.pc = 0x024005C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024005E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_23(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_23_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_23_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024005C0};
    (void)memory;
    try {
    // 0x024005C0: 0xDC540020
    cpu.pc = 0x024005C0;
    nwii::runtime::pin::leaf::ppc::stfdu(cpu, memory, 2, 20, 32);
    // 0x024005C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005C4);
    // 0x024005C8: 0x48000019
    cpu.pc = 0x024005C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024005E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_23(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_23_p, cpu, memory);
}
// case 24: lwz(unaligned)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_24_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400600: 0x80740003
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(3), 0x02400600);
    // 0x02400604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400604);
    // 0x02400608: 0x48000019
    cpu.pc = 0x02400608;
    nwii::runtime::pin::ppc::b(cpu, 0x02400620, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_24(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_24_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_24_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400600: 0x80740003
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(3), 0x02400600);
    // 0x02400604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400604);
    // 0x02400608: 0x48000019
    cpu.pc = 0x02400608;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400620, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_24(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_24_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_24_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400600};
    (void)memory;
    try {
    // 0x02400600: 0x80740003
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(3), 0x02400600);
    // 0x02400604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400604);
    // 0x02400608: 0x48000019
    cpu.pc = 0x02400608;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400620, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_24(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_24_p, cpu, memory);
}
// case 25: stw(page end)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_25_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400640: 0x90740BFC
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(3068), cpu.gpr[3], 0x02400640);
    // 0x02400644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400644);
    // 0x02400648: 0x48000019
    cpu.pc = 0x02400648;
    nwii::runtime::pin::ppc::b(cpu, 0x02400660, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_25(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_25_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_25_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400640: 0x90740BFC
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(3068), cpu.gpr[3], 0x02400640);
    // 0x02400644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400644);
    // 0x02400648: 0x48000019
    cpu.pc = 0x02400648;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400660, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_25(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_25_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_25_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400640};
    (void)memory;
    try {
    // 0x02400640: 0x90740BFC
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(3068), cpu.gpr[3], 0x02400640);
    // 0x02400644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400644);
    // 0x02400648: 0x48000019
    cpu.pc = 0x02400648;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400660, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_25(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_25_p, cpu, memory);
}
// case 26: lwzx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_26_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400680: 0x7C74A82E
    cpu.pc = 0x02400680;
    nwii::runtime::pin::ppc::lwzx(cpu, memory, 3, 20, 21);
    // 0x02400684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400684);
    // 0x02400688: 0x48000019
    cpu.pc = 0x02400688;
    nwii::runtime::pin::ppc::b(cpu, 0x024006A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_26(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_26_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_26_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400680: 0x7C74A82E
    cpu.pc = 0x02400680;
    nwii::runtime::pin::fault::ppc::lwzx(cpu, memory, 3, 20, 21);
    // 0x02400684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400684);
    // 0x02400688: 0x48000019
    cpu.pc = 0x02400688;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024006A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_26(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_26_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_26_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400680};
    (void)memory;
    try {
    // 0x02400680: 0x7C74A82E
    cpu.pc = 0x02400680;
    nwii::runtime::pin::leaf::ppc::lwzx(cpu, memory, 3, 20, 21);
    // 0x02400684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400684);
    // 0x02400688: 0x48000019
    cpu.pc = 0x02400688;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024006A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_26(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_26_p, cpu, memory);
}
// case 27: lwzux
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_27_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024006C0: 0x7C74A86E
    cpu.pc = 0x024006C0;
    nwii::runtime::pin::ppc::lwzux(cpu, memory, 3, 20, 21);
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000019
    cpu.pc = 0x024006C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024006E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_27(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_27_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_27_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024006C0: 0x7C74A86E
    cpu.pc = 0x024006C0;
    nwii::runtime::pin::fault::ppc::lwzux(cpu, memory, 3, 20, 21);
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000019
    cpu.pc = 0x024006C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024006E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_27(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_27_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_27_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024006C0};
    (void)memory;
    try {
    // 0x024006C0: 0x7C74A86E
    cpu.pc = 0x024006C0;
    nwii::runtime::pin::leaf::ppc::lwzux(cpu, memory, 3, 20, 21);
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000019
    cpu.pc = 0x024006C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024006E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_27(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_27_p, cpu, memory);
}
// case 28: lwbrx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_28_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400700: 0x7C74AC2C
    cpu.pc = 0x02400700;
    nwii::runtime::pin::ppc::lwbrx(cpu, memory, 3, 20, 21);
    // 0x02400704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400704);
    // 0x02400708: 0x48000019
    cpu.pc = 0x02400708;
    nwii::runtime::pin::ppc::b(cpu, 0x02400720, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_28(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_28_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_28_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400700: 0x7C74AC2C
    cpu.pc = 0x02400700;
    nwii::runtime::pin::fault::ppc::lwbrx(cpu, memory, 3, 20, 21);
    // 0x02400704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400704);
    // 0x02400708: 0x48000019
    cpu.pc = 0x02400708;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400720, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_28(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_28_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_28_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400700};
    (void)memory;
    try {
    // 0x02400700: 0x7C74AC2C
    cpu.pc = 0x02400700;
    nwii::runtime::pin::leaf::ppc::lwbrx(cpu, memory, 3, 20, 21);
    // 0x02400704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400704);
    // 0x02400708: 0x48000019
    cpu.pc = 0x02400708;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400720, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_28(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_28_p, cpu, memory);
}
// case 29: lbzx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_29_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400740: 0x7C74A8AE
    cpu.pc = 0x02400740;
    nwii::runtime::pin::ppc::lbzx(cpu, memory, 3, 20, 21);
    // 0x02400744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400744);
    // 0x02400748: 0x48000019
    cpu.pc = 0x02400748;
    nwii::runtime::pin::ppc::b(cpu, 0x02400760, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_29(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_29_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_29_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400740: 0x7C74A8AE
    cpu.pc = 0x02400740;
    nwii::runtime::pin::fault::ppc::lbzx(cpu, memory, 3, 20, 21);
    // 0x02400744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400744);
    // 0x02400748: 0x48000019
    cpu.pc = 0x02400748;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400760, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_29(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_29_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_29_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400740};
    (void)memory;
    try {
    // 0x02400740: 0x7C74A8AE
    cpu.pc = 0x02400740;
    nwii::runtime::pin::leaf::ppc::lbzx(cpu, memory, 3, 20, 21);
    // 0x02400744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400744);
    // 0x02400748: 0x48000019
    cpu.pc = 0x02400748;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400760, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_29(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_29_p, cpu, memory);
}
// case 30: lhzx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_30_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400780: 0x7C74AA2E
    cpu.pc = 0x02400780;
    nwii::runtime::pin::ppc::lhzx(cpu, memory, 3, 20, 21);
    // 0x02400784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400784);
    // 0x02400788: 0x48000019
    cpu.pc = 0x02400788;
    nwii::runtime::pin::ppc::b(cpu, 0x024007A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_30(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_30_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_30_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400780: 0x7C74AA2E
    cpu.pc = 0x02400780;
    nwii::runtime::pin::fault::ppc::lhzx(cpu, memory, 3, 20, 21);
    // 0x02400784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400784);
    // 0x02400788: 0x48000019
    cpu.pc = 0x02400788;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024007A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_30(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_30_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_30_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400780};
    (void)memory;
    try {
    // 0x02400780: 0x7C74AA2E
    cpu.pc = 0x02400780;
    nwii::runtime::pin::leaf::ppc::lhzx(cpu, memory, 3, 20, 21);
    // 0x02400784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400784);
    // 0x02400788: 0x48000019
    cpu.pc = 0x02400788;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024007A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_30(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_30_p, cpu, memory);
}
// case 31: lhax
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_31_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024007C0: 0x7C74AAAE
    cpu.pc = 0x024007C0;
    nwii::runtime::pin::ppc::lhax(cpu, memory, 3, 20, 21);
    // 0x024007C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024007C4);
    // 0x024007C8: 0x48000019
    cpu.pc = 0x024007C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024007E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_31(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_31_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_31_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024007C0: 0x7C74AAAE
    cpu.pc = 0x024007C0;
    nwii::runtime::pin::fault::ppc::lhax(cpu, memory, 3, 20, 21);
    // 0x024007C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024007C4);
    // 0x024007C8: 0x48000019
    cpu.pc = 0x024007C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024007E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_31(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_31_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_31_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024007C0};
    (void)memory;
    try {
    // 0x024007C0: 0x7C74AAAE
    cpu.pc = 0x024007C0;
    nwii::runtime::pin::leaf::ppc::lhax(cpu, memory, 3, 20, 21);
    // 0x024007C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024007C4);
    // 0x024007C8: 0x48000019
    cpu.pc = 0x024007C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024007E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_31(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_31_p, cpu, memory);
}
// case 32: stwx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_32_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400800: 0x7C74A92E
    cpu.pc = 0x02400800;
    nwii::runtime::pin::ppc::stwx(cpu, memory, 3, 20, 21);
    // 0x02400804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400804);
    // 0x02400808: 0x48000019
    cpu.pc = 0x02400808;
    nwii::runtime::pin::ppc::b(cpu, 0x02400820, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_32(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_32_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_32_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400800: 0x7C74A92E
    cpu.pc = 0x02400800;
    nwii::runtime::pin::fault::ppc::stwx(cpu, memory, 3, 20, 21);
    // 0x02400804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400804);
    // 0x02400808: 0x48000019
    cpu.pc = 0x02400808;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400820, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_32(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_32_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_32_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400800};
    (void)memory;
    try {
    // 0x02400800: 0x7C74A92E
    cpu.pc = 0x02400800;
    nwii::runtime::pin::leaf::ppc::stwx(cpu, memory, 3, 20, 21);
    // 0x02400804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400804);
    // 0x02400808: 0x48000019
    cpu.pc = 0x02400808;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400820, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_32(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_32_p, cpu, memory);
}
// case 33: stwux
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_33_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400840: 0x7C74A96E
    cpu.pc = 0x02400840;
    nwii::runtime::pin::ppc::stwux(cpu, memory, 3, 20, 21);
    // 0x02400844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400844);
    // 0x02400848: 0x48000019
    cpu.pc = 0x02400848;
    nwii::runtime::pin::ppc::b(cpu, 0x02400860, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_33(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_33_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_33_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400840: 0x7C74A96E
    cpu.pc = 0x02400840;
    nwii::runtime::pin::fault::ppc::stwux(cpu, memory, 3, 20, 21);
    // 0x02400844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400844);
    // 0x02400848: 0x48000019
    cpu.pc = 0x02400848;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400860, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_33(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_33_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_33_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400840};
    (void)memory;
    try {
    // 0x02400840: 0x7C74A96E
    cpu.pc = 0x02400840;
    nwii::runtime::pin::leaf::ppc::stwux(cpu, memory, 3, 20, 21);
    // 0x02400844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400844);
    // 0x02400848: 0x48000019
    cpu.pc = 0x02400848;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400860, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_33(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_33_p, cpu, memory);
}
// case 34: stwbrx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_34_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400880: 0x7C74AD2C
    cpu.pc = 0x02400880;
    nwii::runtime::pin::ppc::stwbrx(cpu, memory, 3, 20, 21);
    // 0x02400884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400884);
    // 0x02400888: 0x48000019
    cpu.pc = 0x02400888;
    nwii::runtime::pin::ppc::b(cpu, 0x024008A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_34(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_34_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_34_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400880: 0x7C74AD2C
    cpu.pc = 0x02400880;
    nwii::runtime::pin::fault::ppc::stwbrx(cpu, memory, 3, 20, 21);
    // 0x02400884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400884);
    // 0x02400888: 0x48000019
    cpu.pc = 0x02400888;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024008A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_34(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_34_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_34_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400880};
    (void)memory;
    try {
    // 0x02400880: 0x7C74AD2C
    cpu.pc = 0x02400880;
    nwii::runtime::pin::leaf::ppc::stwbrx(cpu, memory, 3, 20, 21);
    // 0x02400884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400884);
    // 0x02400888: 0x48000019
    cpu.pc = 0x02400888;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024008A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_34(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_34_p, cpu, memory);
}
// case 35: stbx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_35_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024008C0: 0x7C74A9AE
    cpu.pc = 0x024008C0;
    nwii::runtime::pin::ppc::stbx(cpu, memory, 3, 20, 21);
    // 0x024008C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024008C4);
    // 0x024008C8: 0x48000019
    cpu.pc = 0x024008C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024008E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_35(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_35_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_35_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024008C0: 0x7C74A9AE
    cpu.pc = 0x024008C0;
    nwii::runtime::pin::fault::ppc::stbx(cpu, memory, 3, 20, 21);
    // 0x024008C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024008C4);
    // 0x024008C8: 0x48000019
    cpu.pc = 0x024008C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024008E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_35(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_35_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_35_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024008C0};
    (void)memory;
    try {
    // 0x024008C0: 0x7C74A9AE
    cpu.pc = 0x024008C0;
    nwii::runtime::pin::leaf::ppc::stbx(cpu, memory, 3, 20, 21);
    // 0x024008C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024008C4);
    // 0x024008C8: 0x48000019
    cpu.pc = 0x024008C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024008E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_35(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_35_p, cpu, memory);
}
// case 36: sthx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_36_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400900: 0x7C74AB2E
    cpu.pc = 0x02400900;
    nwii::runtime::pin::ppc::sthx(cpu, memory, 3, 20, 21);
    // 0x02400904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400904);
    // 0x02400908: 0x48000019
    cpu.pc = 0x02400908;
    nwii::runtime::pin::ppc::b(cpu, 0x02400920, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_36(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_36_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_36_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400900: 0x7C74AB2E
    cpu.pc = 0x02400900;
    nwii::runtime::pin::fault::ppc::sthx(cpu, memory, 3, 20, 21);
    // 0x02400904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400904);
    // 0x02400908: 0x48000019
    cpu.pc = 0x02400908;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400920, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_36(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_36_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_36_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400900};
    (void)memory;
    try {
    // 0x02400900: 0x7C74AB2E
    cpu.pc = 0x02400900;
    nwii::runtime::pin::leaf::ppc::sthx(cpu, memory, 3, 20, 21);
    // 0x02400904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400904);
    // 0x02400908: 0x48000019
    cpu.pc = 0x02400908;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400920, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_36(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_36_p, cpu, memory);
}
// case 37: stfiwx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_37_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400940: 0x7C54AFAE
    cpu.pc = 0x02400940;
    nwii::runtime::pin::ppc::stfiwx(cpu, memory, 2, 20, 21);
    // 0x02400944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400944);
    // 0x02400948: 0x48000019
    cpu.pc = 0x02400948;
    nwii::runtime::pin::ppc::b(cpu, 0x02400960, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_37(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_37_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_37_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400940: 0x7C54AFAE
    cpu.pc = 0x02400940;
    nwii::runtime::pin::fault::ppc::stfiwx(cpu, memory, 2, 20, 21);
    // 0x02400944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400944);
    // 0x02400948: 0x48000019
    cpu.pc = 0x02400948;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400960, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_37(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_37_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_37_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400940};
    (void)memory;
    try {
    // 0x02400940: 0x7C54AFAE
    cpu.pc = 0x02400940;
    nwii::runtime::pin::leaf::ppc::stfiwx(cpu, memory, 2, 20, 21);
    // 0x02400944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400944);
    // 0x02400948: 0x48000019
    cpu.pc = 0x02400948;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400960, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_37(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_37_p, cpu, memory);
}
// case 38: stfsx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_38_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400980: 0x7C54AD2E
    cpu.pc = 0x02400980;
    nwii::runtime::pin::ppc::stfsx(cpu, memory, 2, 20, 21);
    // 0x02400984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400984);
    // 0x02400988: 0x48000019
    cpu.pc = 0x02400988;
    nwii::runtime::pin::ppc::b(cpu, 0x024009A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_38(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_38_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_38_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400980: 0x7C54AD2E
    cpu.pc = 0x02400980;
    nwii::runtime::pin::fault::ppc::stfsx(cpu, memory, 2, 20, 21);
    // 0x02400984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400984);
    // 0x02400988: 0x48000019
    cpu.pc = 0x02400988;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024009A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_38(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_38_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_38_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400980};
    (void)memory;
    try {
    // 0x02400980: 0x7C54AD2E
    cpu.pc = 0x02400980;
    nwii::runtime::pin::leaf::ppc::stfsx(cpu, memory, 2, 20, 21);
    // 0x02400984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400984);
    // 0x02400988: 0x48000019
    cpu.pc = 0x02400988;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024009A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_38(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_38_p, cpu, memory);
}
// case 39: lfsx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_39_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024009C0: 0x7C34AC2E
    cpu.pc = 0x024009C0;
    nwii::runtime::pin::ppc::lfsx(cpu, memory, 1, 20, 21);
    // 0x024009C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024009C4);
    // 0x024009C8: 0x48000019
    cpu.pc = 0x024009C8;
    nwii::runtime::pin::ppc::b(cpu, 0x024009E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_39(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_39_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_39_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024009C0: 0x7C34AC2E
    cpu.pc = 0x024009C0;
    nwii::runtime::pin::fault::ppc::lfsx(cpu, memory, 1, 20, 21);
    // 0x024009C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024009C4);
    // 0x024009C8: 0x48000019
    cpu.pc = 0x024009C8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x024009E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_39(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_39_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_39_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x024009C0};
    (void)memory;
    try {
    // 0x024009C0: 0x7C34AC2E
    cpu.pc = 0x024009C0;
    nwii::runtime::pin::leaf::ppc::lfsx(cpu, memory, 1, 20, 21);
    // 0x024009C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024009C4);
    // 0x024009C8: 0x48000019
    cpu.pc = 0x024009C8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x024009E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_39(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_39_p, cpu, memory);
}
// case 40: lfdx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_40_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400A00: 0x7C34ACAE
    cpu.pc = 0x02400A00;
    nwii::runtime::pin::ppc::lfdx(cpu, memory, 1, 20, 21);
    // 0x02400A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A04);
    // 0x02400A08: 0x48000019
    cpu.pc = 0x02400A08;
    nwii::runtime::pin::ppc::b(cpu, 0x02400A20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_40(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_40_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_40_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400A00: 0x7C34ACAE
    cpu.pc = 0x02400A00;
    nwii::runtime::pin::fault::ppc::lfdx(cpu, memory, 1, 20, 21);
    // 0x02400A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A04);
    // 0x02400A08: 0x48000019
    cpu.pc = 0x02400A08;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400A20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_40(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_40_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_40_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400A00};
    (void)memory;
    try {
    // 0x02400A00: 0x7C34ACAE
    cpu.pc = 0x02400A00;
    nwii::runtime::pin::leaf::ppc::lfdx(cpu, memory, 1, 20, 21);
    // 0x02400A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A04);
    // 0x02400A08: 0x48000019
    cpu.pc = 0x02400A08;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400A20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_40(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_40_p, cpu, memory);
}
// case 41: stfdx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_41_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400A40: 0x7C54ADAE
    cpu.pc = 0x02400A40;
    nwii::runtime::pin::ppc::stfdx(cpu, memory, 2, 20, 21);
    // 0x02400A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A44);
    // 0x02400A48: 0x48000019
    cpu.pc = 0x02400A48;
    nwii::runtime::pin::ppc::b(cpu, 0x02400A60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_41(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_41_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_41_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400A40: 0x7C54ADAE
    cpu.pc = 0x02400A40;
    nwii::runtime::pin::fault::ppc::stfdx(cpu, memory, 2, 20, 21);
    // 0x02400A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A44);
    // 0x02400A48: 0x48000019
    cpu.pc = 0x02400A48;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400A60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_41(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_41_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_41_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400A40};
    (void)memory;
    try {
    // 0x02400A40: 0x7C54ADAE
    cpu.pc = 0x02400A40;
    nwii::runtime::pin::leaf::ppc::stfdx(cpu, memory, 2, 20, 21);
    // 0x02400A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A44);
    // 0x02400A48: 0x48000019
    cpu.pc = 0x02400A48;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400A60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_41(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_41_p, cpu, memory);
}
// case 42: dcbz
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_42_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400A80: 0x7C14AFEC
    cpu.pc = 0x02400A80;
    nwii::runtime::pin::ppc::dcbz(cpu, memory, 20, 21);
    // 0x02400A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A84);
    // 0x02400A88: 0x48000019
    cpu.pc = 0x02400A88;
    nwii::runtime::pin::ppc::b(cpu, 0x02400AA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_42(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_42_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_42_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400A80: 0x7C14AFEC
    cpu.pc = 0x02400A80;
    nwii::runtime::pin::fault::ppc::dcbz(cpu, memory, 20, 21);
    // 0x02400A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A84);
    // 0x02400A88: 0x48000019
    cpu.pc = 0x02400A88;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400AA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_42(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_42_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_42_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400A80};
    (void)memory;
    try {
    // 0x02400A80: 0x7C14AFEC
    cpu.pc = 0x02400A80;
    nwii::runtime::pin::leaf::ppc::dcbz(cpu, memory, 20, 21);
    // 0x02400A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A84);
    // 0x02400A88: 0x48000019
    cpu.pc = 0x02400A88;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400AA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_42(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_42_p, cpu, memory);
}
// case 43: lwarx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_43_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400AC0: 0x7C74A828
    cpu.pc = 0x02400AC0;
    nwii::runtime::pin::ppc::lwarx(cpu, memory, 3, 20, 21);
    // 0x02400AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400AC4);
    // 0x02400AC8: 0x48000019
    cpu.pc = 0x02400AC8;
    nwii::runtime::pin::ppc::b(cpu, 0x02400AE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_43(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_43_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_43_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400AC0: 0x7C74A828
    cpu.pc = 0x02400AC0;
    nwii::runtime::pin::fault::ppc::lwarx(cpu, memory, 3, 20, 21);
    // 0x02400AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400AC4);
    // 0x02400AC8: 0x48000019
    cpu.pc = 0x02400AC8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400AE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_43(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_43_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_43_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400AC0};
    (void)memory;
    try {
    // 0x02400AC0: 0x7C74A828
    cpu.pc = 0x02400AC0;
    nwii::runtime::pin::leaf::ppc::lwarx(cpu, memory, 3, 20, 21);
    // 0x02400AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400AC4);
    // 0x02400AC8: 0x48000019
    cpu.pc = 0x02400AC8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400AE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_43(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_43_p, cpu, memory);
}
// case 44: stwcx.
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_44_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400B00: 0x7C74A92D
    cpu.pc = 0x02400B00;
    nwii::runtime::pin::ppc::stwcx(cpu, memory, 3, 20, 21);
    // 0x02400B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B04);
    // 0x02400B08: 0x48000019
    cpu.pc = 0x02400B08;
    nwii::runtime::pin::ppc::b(cpu, 0x02400B20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_44(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_44_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_44_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400B00: 0x7C74A92D
    cpu.pc = 0x02400B00;
    nwii::runtime::pin::fault::ppc::stwcx(cpu, memory, 3, 20, 21);
    // 0x02400B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B04);
    // 0x02400B08: 0x48000019
    cpu.pc = 0x02400B08;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400B20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_44(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_44_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_44_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400B00};
    (void)memory;
    try {
    // 0x02400B00: 0x7C74A92D
    cpu.pc = 0x02400B00;
    nwii::runtime::pin::leaf::ppc::stwcx(cpu, memory, 3, 20, 21);
    // 0x02400B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B04);
    // 0x02400B08: 0x48000019
    cpu.pc = 0x02400B08;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400B20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_44(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_44_p, cpu, memory);
}
// case 45: lswi
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_45_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    try {
    // 0x02400B40: 0x7CB43CAA
    cpu.pc = 0x02400B40;
    nwii::runtime::ppc::lswi(cpu, memory, 5, 20, 7);
    // 0x02400B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B44);
    // 0x02400B48: 0x48000019
    cpu.pc = 0x02400B48;
    nwii::runtime::ppc::b(cpu, 0x02400B60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    }
    cpu.instruction_count += 3;
}

extern "C" void fa_pin_45(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_45_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_45_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    try {
    // 0x02400B40: 0x7CB43CAA
    cpu.pc = 0x02400B40;
    nwii::runtime::ppc::lswi(cpu, memory, 5, 20, 7);
    // 0x02400B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B44);
    // 0x02400B48: 0x48000019
    cpu.pc = 0x02400B48;
    nwii::runtime::ppc::b(cpu, 0x02400B60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    }
    cpu.instruction_count += 3;
}

extern "C" void fa_fault_45(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_45_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_45_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    try {
    // 0x02400B40: 0x7CB43CAA
    cpu.pc = 0x02400B40;
    nwii::runtime::ppc::lswi(cpu, memory, 5, 20, 7);
    // 0x02400B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B44);
    // 0x02400B48: 0x48000019
    cpu.pc = 0x02400B48;
    nwii::runtime::ppc::b(cpu, 0x02400B60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    }
    cpu.instruction_count += 3;
}

extern "C" void fa_leaf_45(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_45_p, cpu, memory);
}
// case 46: psq_l
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_46_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    try {
    // 0x02400B80: 0xE0340008
    cpu.pc = 0x02400B80;
    nwii::runtime::ppc::psq_l(cpu, memory, 1, 20, false, 0, 8);
    // 0x02400B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B84);
    // 0x02400B88: 0x48000019
    cpu.pc = 0x02400B88;
    nwii::runtime::ppc::b(cpu, 0x02400BA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    }
    cpu.instruction_count += 3;
}

extern "C" void fa_pin_46(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_46_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_46_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    try {
    // 0x02400B80: 0xE0340008
    cpu.pc = 0x02400B80;
    nwii::runtime::ppc::psq_l(cpu, memory, 1, 20, false, 0, 8);
    // 0x02400B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B84);
    // 0x02400B88: 0x48000019
    cpu.pc = 0x02400B88;
    nwii::runtime::ppc::b(cpu, 0x02400BA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    }
    cpu.instruction_count += 3;
}

extern "C" void fa_fault_46(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_46_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_46_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    try {
    // 0x02400B80: 0xE0340008
    cpu.pc = 0x02400B80;
    nwii::runtime::ppc::psq_l(cpu, memory, 1, 20, false, 0, 8);
    // 0x02400B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B84);
    // 0x02400B88: 0x48000019
    cpu.pc = 0x02400B88;
    nwii::runtime::ppc::b(cpu, 0x02400BA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    }
    cpu.instruction_count += 3;
}

extern "C" void fa_leaf_46(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_46_p, cpu, memory);
}
// case 47: lhbrx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_47_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400BC0: 0x7C74AE2C
    cpu.gpr[3] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(cpu.gpr[20] + cpu.gpr[21], 0x02400BC0)));
    // 0x02400BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400BC4);
    // 0x02400BC8: 0x48000019
    cpu.pc = 0x02400BC8;
    nwii::runtime::pin::ppc::b(cpu, 0x02400BE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_47(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_47_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_47_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400BC0: 0x7C74AE2C
    cpu.gpr[3] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(cpu.gpr[20] + cpu.gpr[21], 0x02400BC0)));
    // 0x02400BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400BC4);
    // 0x02400BC8: 0x48000019
    cpu.pc = 0x02400BC8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400BE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_47(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_47_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_47_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400BC0};
    (void)memory;
    try {
    // 0x02400BC0: 0x7C74AE2C
    cpu.gpr[3] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(cpu.gpr[20] + cpu.gpr[21], 0x02400BC0)));
    // 0x02400BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400BC4);
    // 0x02400BC8: 0x48000019
    cpu.pc = 0x02400BC8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400BE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_47(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_47_p, cpu, memory);
}
// case 48: sthbrx
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_48_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400C00: 0x7C74AF2C
    memory.write16(cpu.gpr[20] + cpu.gpr[21], static_cast<uint16_t>(__builtin_bswap16(static_cast<uint16_t>(cpu.gpr[3]))), 0x02400C00);
    // 0x02400C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C04);
    // 0x02400C08: 0x48000019
    cpu.pc = 0x02400C08;
    nwii::runtime::pin::ppc::b(cpu, 0x02400C20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_48(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_48_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_48_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400C00: 0x7C74AF2C
    memory.write16(cpu.gpr[20] + cpu.gpr[21], static_cast<uint16_t>(__builtin_bswap16(static_cast<uint16_t>(cpu.gpr[3]))), 0x02400C00);
    // 0x02400C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C04);
    // 0x02400C08: 0x48000019
    cpu.pc = 0x02400C08;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400C20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_48(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_48_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_48_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400C00};
    (void)memory;
    try {
    // 0x02400C00: 0x7C74AF2C
    memory.write16(cpu.gpr[20] + cpu.gpr[21], static_cast<uint16_t>(__builtin_bswap16(static_cast<uint16_t>(cpu.gpr[3]))), 0x02400C00);
    // 0x02400C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C04);
    // 0x02400C08: 0x48000019
    cpu.pc = 0x02400C08;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400C20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_48(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_48_p, cpu, memory);
}
// case 49: stmw(pair across granule start)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_49_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400C40: 0xBFD4FBFC
    cpu.pc = 0x02400C40;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1028);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[30]), static_cast<uint32_t>(cpu.gpr[31]), cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C44);
    // 0x02400C48: 0x48000019
    cpu.pc = 0x02400C48;
    nwii::runtime::pin::ppc::b(cpu, 0x02400C60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_49(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_49_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_49_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400C40: 0xBFD4FBFC
    cpu.pc = 0x02400C40;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1028);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[30]), static_cast<uint32_t>(cpu.gpr[31]), cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C44);
    // 0x02400C48: 0x48000019
    cpu.pc = 0x02400C48;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400C60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_49(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_49_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_49_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400C40};
    (void)memory;
    try {
    // 0x02400C40: 0xBFD4FBFC
    cpu.pc = 0x02400C40;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1028);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[30]), static_cast<uint32_t>(cpu.gpr[31]), cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C44);
    // 0x02400C48: 0x48000019
    cpu.pc = 0x02400C48;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400C60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_49(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_49_p, cpu, memory);
}
// case 50: lmw(pair across granule start)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_50_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400C80: 0xBBD4FBFC
    cpu.pc = 0x02400C80;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1028);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C84);
    // 0x02400C88: 0x48000019
    cpu.pc = 0x02400C88;
    nwii::runtime::pin::ppc::b(cpu, 0x02400CA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_50(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_50_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_50_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400C80: 0xBBD4FBFC
    cpu.pc = 0x02400C80;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1028);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C84);
    // 0x02400C88: 0x48000019
    cpu.pc = 0x02400C88;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400CA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_50(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_50_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_50_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400C80};
    (void)memory;
    try {
    // 0x02400C80: 0xBBD4FBFC
    cpu.pc = 0x02400C80;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1028);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C84);
    // 0x02400C88: 0x48000019
    cpu.pc = 0x02400C88;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400CA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_50(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_50_p, cpu, memory);
}
// case 51: stmw(pairs + tail across granule start)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_51_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400CC0: 0xBF74FBF4
    cpu.pc = 0x02400CC0;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1036);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400CC4);
    // 0x02400CC8: 0x48000019
    cpu.pc = 0x02400CC8;
    nwii::runtime::pin::ppc::b(cpu, 0x02400CE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_51(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_51_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_51_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400CC0: 0xBF74FBF4
    cpu.pc = 0x02400CC0;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1036);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400CC4);
    // 0x02400CC8: 0x48000019
    cpu.pc = 0x02400CC8;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400CE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_51(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_51_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_51_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400CC0};
    (void)memory;
    try {
    // 0x02400CC0: 0xBF74FBF4
    cpu.pc = 0x02400CC0;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1036);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400CC4);
    // 0x02400CC8: 0x48000019
    cpu.pc = 0x02400CC8;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400CE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_51(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_51_p, cpu, memory);
}
// case 52: lmw(pairs + tail across granule start)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_52_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400D00: 0xBB74FBF4
    cpu.pc = 0x02400D00;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1036);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[27] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[28] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[29] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[30] = static_cast<uint32_t>(nwii_w); }
        cpu.gpr[31] = memory.read32(nwii_ea + 16u, cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D04);
    // 0x02400D08: 0x48000019
    cpu.pc = 0x02400D08;
    nwii::runtime::pin::ppc::b(cpu, 0x02400D20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_52(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_52_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_52_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400D00: 0xBB74FBF4
    cpu.pc = 0x02400D00;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1036);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[27] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[28] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[29] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[30] = static_cast<uint32_t>(nwii_w); }
        cpu.gpr[31] = memory.read32(nwii_ea + 16u, cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D04);
    // 0x02400D08: 0x48000019
    cpu.pc = 0x02400D08;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400D20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_52(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_52_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_52_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400D00};
    (void)memory;
    try {
    // 0x02400D00: 0xBB74FBF4
    cpu.pc = 0x02400D00;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(-1036);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[27] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[28] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[29] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[30] = static_cast<uint32_t>(nwii_w); }
        cpu.gpr[31] = memory.read32(nwii_ea + 16u, cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D04);
    // 0x02400D08: 0x48000019
    cpu.pc = 0x02400D08;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400D20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_52(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_52_p, cpu, memory);
}
// case 53: lmw(pairs, 6 words)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_53_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400D40: 0xBB540040
    cpu.pc = 0x02400D40;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(64);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[26] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[27] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[28] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[29] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 16u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D44);
    // 0x02400D48: 0x48000019
    cpu.pc = 0x02400D48;
    nwii::runtime::pin::ppc::b(cpu, 0x02400D60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_53(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_53_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_53_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400D40: 0xBB540040
    cpu.pc = 0x02400D40;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(64);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[26] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[27] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[28] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[29] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 16u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D44);
    // 0x02400D48: 0x48000019
    cpu.pc = 0x02400D48;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400D60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_53(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_53_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_53_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400D40};
    (void)memory;
    try {
    // 0x02400D40: 0xBB540040
    cpu.pc = 0x02400D40;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(64);
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 0u, cpu.pc); cpu.gpr[26] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[27] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 8u, cpu.pc); cpu.gpr[28] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[29] = static_cast<uint32_t>(nwii_w); }
        { const uint64_t nwii_w = nwii::runtime::pin::load2(memory, nwii_ea + 16u, cpu.pc); cpu.gpr[30] = static_cast<uint32_t>(nwii_w >> 32); cpu.gpr[31] = static_cast<uint32_t>(nwii_w); }
    }
    cpu.pc += 4;
    // 0x02400D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D44);
    // 0x02400D48: 0x48000019
    cpu.pc = 0x02400D48;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400D60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_53(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_53_p, cpu, memory);
}
// case 54: stmw(pairs, 7 words)
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_pin_54_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400D80: 0xBF340040
    cpu.pc = 0x02400D80;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(64);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[25]), static_cast<uint32_t>(cpu.gpr[26]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 16u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 24u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D84);
    // 0x02400D88: 0x48000019
    cpu.pc = 0x02400D88;
    nwii::runtime::pin::ppc::b(cpu, 0x02400DA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_pin_54(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_pin_54_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_fault_54_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::fault::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400D80: 0xBF340040
    cpu.pc = 0x02400D80;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(64);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[25]), static_cast<uint32_t>(cpu.gpr[26]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 16u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 24u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D84);
    // 0x02400D88: 0x48000019
    cpu.pc = 0x02400D88;
    nwii::runtime::pin::fault::ppc::b(cpu, 0x02400DA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_fault_54(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_fault_54_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fa_leaf_54_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400D80};
    (void)memory;
    try {
    // 0x02400D80: 0xBF340040
    cpu.pc = 0x02400D80;
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(64);
        nwii::runtime::pin::store2(memory, nwii_ea + 0u, static_cast<uint32_t>(cpu.gpr[25]), static_cast<uint32_t>(cpu.gpr[26]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 8u, static_cast<uint32_t>(cpu.gpr[27]), static_cast<uint32_t>(cpu.gpr[28]), cpu.pc);
        nwii::runtime::pin::store2(memory, nwii_ea + 16u, static_cast<uint32_t>(cpu.gpr[29]), static_cast<uint32_t>(cpu.gpr[30]), cpu.pc);
        memory.write32(nwii_ea + 24u, cpu.gpr[31], cpu.pc);
    }
    cpu.pc += 4;
    // 0x02400D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D84);
    // 0x02400D88: 0x48000019
    cpu.pc = 0x02400D88;
    nwii::runtime::pin::leaf::ppc::b(cpu, 0x02400DA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void fa_leaf_54(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fa_leaf_54_p, cpu, memory);
}

using FaultBlock = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);
extern const FaultBlock fault_table[][3] = {
    {&fa_pin_0, &fa_fault_0, &fa_leaf_0},
    {&fa_pin_1, &fa_fault_1, &fa_leaf_1},
    {&fa_pin_2, &fa_fault_2, &fa_leaf_2},
    {&fa_pin_3, &fa_fault_3, &fa_leaf_3},
    {&fa_pin_4, &fa_fault_4, &fa_leaf_4},
    {&fa_pin_5, &fa_fault_5, &fa_leaf_5},
    {&fa_pin_6, &fa_fault_6, &fa_leaf_6},
    {&fa_pin_7, &fa_fault_7, &fa_leaf_7},
    {&fa_pin_8, &fa_fault_8, &fa_leaf_8},
    {&fa_pin_9, &fa_fault_9, &fa_leaf_9},
    {&fa_pin_10, &fa_fault_10, &fa_leaf_10},
    {&fa_pin_11, &fa_fault_11, &fa_leaf_11},
    {&fa_pin_12, &fa_fault_12, &fa_leaf_12},
    {&fa_pin_13, &fa_fault_13, &fa_leaf_13},
    {&fa_pin_14, &fa_fault_14, &fa_leaf_14},
    {&fa_pin_15, &fa_fault_15, &fa_leaf_15},
    {&fa_pin_16, &fa_fault_16, &fa_leaf_16},
    {&fa_pin_17, &fa_fault_17, &fa_leaf_17},
    {&fa_pin_18, &fa_fault_18, &fa_leaf_18},
    {&fa_pin_19, &fa_fault_19, &fa_leaf_19},
    {&fa_pin_20, &fa_fault_20, &fa_leaf_20},
    {&fa_pin_21, &fa_fault_21, &fa_leaf_21},
    {&fa_pin_22, &fa_fault_22, &fa_leaf_22},
    {&fa_pin_23, &fa_fault_23, &fa_leaf_23},
    {&fa_pin_24, &fa_fault_24, &fa_leaf_24},
    {&fa_pin_25, &fa_fault_25, &fa_leaf_25},
    {&fa_pin_26, &fa_fault_26, &fa_leaf_26},
    {&fa_pin_27, &fa_fault_27, &fa_leaf_27},
    {&fa_pin_28, &fa_fault_28, &fa_leaf_28},
    {&fa_pin_29, &fa_fault_29, &fa_leaf_29},
    {&fa_pin_30, &fa_fault_30, &fa_leaf_30},
    {&fa_pin_31, &fa_fault_31, &fa_leaf_31},
    {&fa_pin_32, &fa_fault_32, &fa_leaf_32},
    {&fa_pin_33, &fa_fault_33, &fa_leaf_33},
    {&fa_pin_34, &fa_fault_34, &fa_leaf_34},
    {&fa_pin_35, &fa_fault_35, &fa_leaf_35},
    {&fa_pin_36, &fa_fault_36, &fa_leaf_36},
    {&fa_pin_37, &fa_fault_37, &fa_leaf_37},
    {&fa_pin_38, &fa_fault_38, &fa_leaf_38},
    {&fa_pin_39, &fa_fault_39, &fa_leaf_39},
    {&fa_pin_40, &fa_fault_40, &fa_leaf_40},
    {&fa_pin_41, &fa_fault_41, &fa_leaf_41},
    {&fa_pin_42, &fa_fault_42, &fa_leaf_42},
    {&fa_pin_43, &fa_fault_43, &fa_leaf_43},
    {&fa_pin_44, &fa_fault_44, &fa_leaf_44},
    {&fa_pin_45, &fa_fault_45, &fa_leaf_45},
    {&fa_pin_46, &fa_fault_46, &fa_leaf_46},
    {&fa_pin_47, &fa_fault_47, &fa_leaf_47},
    {&fa_pin_48, &fa_fault_48, &fa_leaf_48},
    {&fa_pin_49, &fa_fault_49, &fa_leaf_49},
    {&fa_pin_50, &fa_fault_50, &fa_leaf_50},
    {&fa_pin_51, &fa_fault_51, &fa_leaf_51},
    {&fa_pin_52, &fa_fault_52, &fa_leaf_52},
    {&fa_pin_53, &fa_fault_53, &fa_leaf_53},
    {&fa_pin_54, &fa_fault_54, &fa_leaf_54},
};
extern const unsigned fault_table_size = 55;
