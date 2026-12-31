// case 0: mulli
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400000: 0x1C64FB2E
    cpu.pc = 0x02400000;
    nwii::runtime::ppc::mulli(cpu, 3, 4, -1234);
    // 0x02400004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400004);
    // 0x02400008: 0x48000019
    cpu.pc = 0x02400008;
    nwii::runtime::ppc::b(cpu, 0x02400020, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400000);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400000);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400000: 0x1C64FB2E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400000}; nwii::runtime::ppc::nopc::mulli(nwii_v, 3, 4, -1234); }
    // 0x02400004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400004);
    // 0x02400008: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400008}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400020, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400000);
        throw;
    } catch (...) {
        cpu.pc = 0x02400000;
        nwii::runtime::batch_fault(cpu, 0x02400000);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400000: 0x1C64FB2E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400000}; nwii::runtime::pin::ppc::nopc::mulli(nwii_v, 3, 4, -1234); }
    // 0x02400004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400004);
    // 0x02400008: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400008}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400020, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    } catch (...) {
        cpu.pc = 0x02400000;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400000);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_0_p, cpu, memory);
}
// case 1: subfic
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400040: 0x2064004D
    cpu.pc = 0x02400040;
    nwii::runtime::ppc::subfic(cpu, 3, 4, 77);
    // 0x02400044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400044);
    // 0x02400048: 0x48000019
    cpu.pc = 0x02400048;
    nwii::runtime::ppc::b(cpu, 0x02400060, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400040);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400040);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400040: 0x2064004D
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400040}; nwii::runtime::ppc::nopc::subfic(nwii_v, 3, 4, 77); }
    // 0x02400044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400044);
    // 0x02400048: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400048}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400060, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400040);
        throw;
    } catch (...) {
        cpu.pc = 0x02400040;
        nwii::runtime::batch_fault(cpu, 0x02400040);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400040: 0x2064004D
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400040}; nwii::runtime::pin::ppc::nopc::subfic(nwii_v, 3, 4, 77); }
    // 0x02400044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400044);
    // 0x02400048: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400048}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400060, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    } catch (...) {
        cpu.pc = 0x02400040;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400040);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_1_p, cpu, memory);
}
// case 2: cmpli
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400080: 0x29848000
    cpu.pc = 0x02400080;
    nwii::runtime::ppc::cmpli(cpu, 3, 4, 32768);
    // 0x02400084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400084);
    // 0x02400088: 0x48000019
    cpu.pc = 0x02400088;
    nwii::runtime::ppc::b(cpu, 0x024000A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400080);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400080);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400080: 0x29848000
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400080}; nwii::runtime::ppc::nopc::cmpli(nwii_v, 3, 4, 32768); }
    // 0x02400084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400084);
    // 0x02400088: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400088}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024000A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400080);
        throw;
    } catch (...) {
        cpu.pc = 0x02400080;
        nwii::runtime::batch_fault(cpu, 0x02400080);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400080: 0x29848000
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400080}; nwii::runtime::pin::ppc::nopc::cmpli(nwii_v, 3, 4, 32768); }
    // 0x02400084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400084);
    // 0x02400088: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400088}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024000A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    } catch (...) {
        cpu.pc = 0x02400080;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400080);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_2_p, cpu, memory);
}
// case 3: cmpi
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024000C0: 0x2F04FFFB
    cpu.pc = 0x024000C0;
    nwii::runtime::ppc::cmpi(cpu, 6, 4, -5);
    // 0x024000C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024000C4);
    // 0x024000C8: 0x48000019
    cpu.pc = 0x024000C8;
    nwii::runtime::ppc::b(cpu, 0x024000E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024000C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024000C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024000C0: 0x2F04FFFB
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024000C0}; nwii::runtime::ppc::nopc::cmpi(nwii_v, 6, 4, -5); }
    // 0x024000C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024000C4);
    // 0x024000C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024000C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024000E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024000C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024000C0;
        nwii::runtime::batch_fault(cpu, 0x024000C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024000C0: 0x2F04FFFB
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000C0}; nwii::runtime::pin::ppc::nopc::cmpi(nwii_v, 6, 4, -5); }
    // 0x024000C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024000C4);
    // 0x024000C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024000E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024000C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_3_p, cpu, memory);
}
// case 4: addic
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400100: 0x3064FFFF
    cpu.pc = 0x02400100;
    nwii::runtime::ppc::addic(cpu, 3, 4, -1, false);
    // 0x02400104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400104);
    // 0x02400108: 0x48000019
    cpu.pc = 0x02400108;
    nwii::runtime::ppc::b(cpu, 0x02400120, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400100);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400100);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400100: 0x3064FFFF
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400100}; nwii::runtime::ppc::nopc::addic(nwii_v, 3, 4, -1, false); }
    // 0x02400104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400104);
    // 0x02400108: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400108}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400120, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400100);
        throw;
    } catch (...) {
        cpu.pc = 0x02400100;
        nwii::runtime::batch_fault(cpu, 0x02400100);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400100: 0x3064FFFF
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400100}; nwii::runtime::pin::ppc::nopc::addic(nwii_v, 3, 4, -1, false); }
    // 0x02400104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400104);
    // 0x02400108: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400108}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400120, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    } catch (...) {
        cpu.pc = 0x02400100;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400100);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_4_p, cpu, memory);
}
// case 5: addic.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400140: 0x34640001
    cpu.pc = 0x02400140;
    nwii::runtime::ppc::addic(cpu, 3, 4, 1, true);
    // 0x02400144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400144);
    // 0x02400148: 0x48000019
    cpu.pc = 0x02400148;
    nwii::runtime::ppc::b(cpu, 0x02400160, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400140);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400140);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400140: 0x34640001
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400140}; nwii::runtime::ppc::nopc::addic(nwii_v, 3, 4, 1, true); }
    // 0x02400144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400144);
    // 0x02400148: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400148}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400160, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400140);
        throw;
    } catch (...) {
        cpu.pc = 0x02400140;
        nwii::runtime::batch_fault(cpu, 0x02400140);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400140: 0x34640001
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400140}; nwii::runtime::pin::ppc::nopc::addic(nwii_v, 3, 4, 1, true); }
    // 0x02400144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400144);
    // 0x02400148: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400148}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400160, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    } catch (...) {
        cpu.pc = 0x02400140;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400140);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_5_p, cpu, memory);
}
// case 6: rlwinm
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400180: 0x548328F8
    cpu.pc = 0x02400180;
    nwii::runtime::ppc::rlwinm(cpu, 3, 4, 5, 3, 28, false);
    // 0x02400184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400184);
    // 0x02400188: 0x48000019
    cpu.pc = 0x02400188;
    nwii::runtime::ppc::b(cpu, 0x024001A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400180);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400180);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400180: 0x548328F8
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400180}; nwii::runtime::ppc::nopc::rlwinm(nwii_v, 3, 4, 5, 3, 28, false); }
    // 0x02400184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400184);
    // 0x02400188: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400188}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024001A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400180);
        throw;
    } catch (...) {
        cpu.pc = 0x02400180;
        nwii::runtime::batch_fault(cpu, 0x02400180);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400180: 0x548328F8
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400180}; nwii::runtime::pin::ppc::nopc::rlwinm(nwii_v, 3, 4, 5, 3, 28, false); }
    // 0x02400184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400184);
    // 0x02400188: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400188}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024001A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    } catch (...) {
        cpu.pc = 0x02400180;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400180);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_6_p, cpu, memory);
}
// case 7: rlwinm.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024001C0: 0x5483F83F
    cpu.pc = 0x024001C0;
    nwii::runtime::ppc::rlwinm(cpu, 3, 4, 31, 0, 31, true);
    // 0x024001C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001C4);
    // 0x024001C8: 0x48000019
    cpu.pc = 0x024001C8;
    nwii::runtime::ppc::b(cpu, 0x024001E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024001C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024001C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024001C0: 0x5483F83F
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024001C0}; nwii::runtime::ppc::nopc::rlwinm(nwii_v, 3, 4, 31, 0, 31, true); }
    // 0x024001C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001C4);
    // 0x024001C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024001C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024001E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024001C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024001C0;
        nwii::runtime::batch_fault(cpu, 0x024001C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024001C0: 0x5483F83F
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024001C0}; nwii::runtime::pin::ppc::nopc::rlwinm(nwii_v, 3, 4, 31, 0, 31, true); }
    // 0x024001C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001C4);
    // 0x024001C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024001C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024001E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024001C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024001C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_7_p, cpu, memory);
}
// case 8: rlwnm
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400200: 0x5C83283E
    cpu.pc = 0x02400200;
    nwii::runtime::ppc::rlwnm(cpu, 3, 4, 5, 0, 31, false);
    // 0x02400204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400204);
    // 0x02400208: 0x48000019
    cpu.pc = 0x02400208;
    nwii::runtime::ppc::b(cpu, 0x02400220, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400200);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400200);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400200: 0x5C83283E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400200}; nwii::runtime::ppc::nopc::rlwnm(nwii_v, 3, 4, 5, 0, 31, false); }
    // 0x02400204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400204);
    // 0x02400208: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400208}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400220, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400200);
        throw;
    } catch (...) {
        cpu.pc = 0x02400200;
        nwii::runtime::batch_fault(cpu, 0x02400200);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400200: 0x5C83283E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400200}; nwii::runtime::pin::ppc::nopc::rlwnm(nwii_v, 3, 4, 5, 0, 31, false); }
    // 0x02400204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400204);
    // 0x02400208: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400208}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400220, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    } catch (...) {
        cpu.pc = 0x02400200;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400200);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_8_p, cpu, memory);
}
// case 9: rlwimi
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400240: 0x5083442E
    cpu.pc = 0x02400240;
    nwii::runtime::ppc::rlwimi(cpu, 3, 4, 8, 16, 23, false);
    // 0x02400244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400244);
    // 0x02400248: 0x48000019
    cpu.pc = 0x02400248;
    nwii::runtime::ppc::b(cpu, 0x02400260, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400240);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400240);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400240: 0x5083442E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400240}; nwii::runtime::ppc::nopc::rlwimi(nwii_v, 3, 4, 8, 16, 23, false); }
    // 0x02400244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400244);
    // 0x02400248: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400248}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400260, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400240);
        throw;
    } catch (...) {
        cpu.pc = 0x02400240;
        nwii::runtime::batch_fault(cpu, 0x02400240);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400240: 0x5083442E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400240}; nwii::runtime::pin::ppc::nopc::rlwimi(nwii_v, 3, 4, 8, 16, 23, false); }
    // 0x02400244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400244);
    // 0x02400248: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400248}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400260, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    } catch (...) {
        cpu.pc = 0x02400240;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400240);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_9_p, cpu, memory);
}
// case 10: andi.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400280: 0x70830F0F
    cpu.pc = 0x02400280;
    nwii::runtime::ppc::andi_dot(cpu, 3, 4, 3855);
    // 0x02400284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400284);
    // 0x02400288: 0x48000019
    cpu.pc = 0x02400288;
    nwii::runtime::ppc::b(cpu, 0x024002A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400280);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400280);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400280: 0x70830F0F
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400280}; nwii::runtime::ppc::nopc::andi_dot(nwii_v, 3, 4, 3855); }
    // 0x02400284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400284);
    // 0x02400288: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400288}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024002A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400280);
        throw;
    } catch (...) {
        cpu.pc = 0x02400280;
        nwii::runtime::batch_fault(cpu, 0x02400280);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400280: 0x70830F0F
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400280}; nwii::runtime::pin::ppc::nopc::andi_dot(nwii_v, 3, 4, 3855); }
    // 0x02400284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400284);
    // 0x02400288: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400288}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024002A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    } catch (...) {
        cpu.pc = 0x02400280;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400280);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_10_p, cpu, memory);
}
// case 11: andis.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024002C0: 0x7483F00F
    cpu.pc = 0x024002C0;
    nwii::runtime::ppc::andi_dot(cpu, 3, 4, 4027514880);
    // 0x024002C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002C4);
    // 0x024002C8: 0x48000019
    cpu.pc = 0x024002C8;
    nwii::runtime::ppc::b(cpu, 0x024002E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024002C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024002C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024002C0: 0x7483F00F
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024002C0}; nwii::runtime::ppc::nopc::andi_dot(nwii_v, 3, 4, 4027514880); }
    // 0x024002C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002C4);
    // 0x024002C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024002C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024002E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024002C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024002C0;
        nwii::runtime::batch_fault(cpu, 0x024002C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024002C0: 0x7483F00F
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024002C0}; nwii::runtime::pin::ppc::nopc::andi_dot(nwii_v, 3, 4, 4027514880); }
    // 0x024002C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002C4);
    // 0x024002C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024002C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024002E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024002C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024002C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_11_p, cpu, memory);
}
// case 12: cmp
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400300: 0x7C842800
    cpu.pc = 0x02400300;
    nwii::runtime::ppc::cmp(cpu, 1, 4, 5);
    // 0x02400304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400304);
    // 0x02400308: 0x48000019
    cpu.pc = 0x02400308;
    nwii::runtime::ppc::b(cpu, 0x02400320, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400300);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400300);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400300: 0x7C842800
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400300}; nwii::runtime::ppc::nopc::cmp(nwii_v, 1, 4, 5); }
    // 0x02400304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400304);
    // 0x02400308: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400308}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400320, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400300);
        throw;
    } catch (...) {
        cpu.pc = 0x02400300;
        nwii::runtime::batch_fault(cpu, 0x02400300);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400300: 0x7C842800
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400300}; nwii::runtime::pin::ppc::nopc::cmp(nwii_v, 1, 4, 5); }
    // 0x02400304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400304);
    // 0x02400308: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400308}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400320, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    } catch (...) {
        cpu.pc = 0x02400300;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400300);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_12_p, cpu, memory);
}
// case 13: cmpl
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400340: 0x7F842840
    cpu.pc = 0x02400340;
    nwii::runtime::ppc::cmpl(cpu, 7, 4, 5);
    // 0x02400344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400344);
    // 0x02400348: 0x48000019
    cpu.pc = 0x02400348;
    nwii::runtime::ppc::b(cpu, 0x02400360, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400340);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400340);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400340: 0x7F842840
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400340}; nwii::runtime::ppc::nopc::cmpl(nwii_v, 7, 4, 5); }
    // 0x02400344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400344);
    // 0x02400348: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400348}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400360, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400340);
        throw;
    } catch (...) {
        cpu.pc = 0x02400340;
        nwii::runtime::batch_fault(cpu, 0x02400340);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400340: 0x7F842840
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400340}; nwii::runtime::pin::ppc::nopc::cmpl(nwii_v, 7, 4, 5); }
    // 0x02400344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400344);
    // 0x02400348: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400348}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400360, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    } catch (...) {
        cpu.pc = 0x02400340;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400340);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_13_p, cpu, memory);
}
// case 14: mfcr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400380: 0x7C600026
    cpu.pc = 0x02400380;
    nwii::runtime::ppc::mfcr(cpu, 3);
    // 0x02400384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400384);
    // 0x02400388: 0x48000019
    cpu.pc = 0x02400388;
    nwii::runtime::ppc::b(cpu, 0x024003A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400380);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400380);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400380: 0x7C600026
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400380}; nwii::runtime::ppc::nopc::mfcr(nwii_v, 3); }
    // 0x02400384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400384);
    // 0x02400388: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400388}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024003A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400380);
        throw;
    } catch (...) {
        cpu.pc = 0x02400380;
        nwii::runtime::batch_fault(cpu, 0x02400380);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400380: 0x7C600026
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400380}; nwii::runtime::pin::ppc::nopc::mfcr(nwii_v, 3); }
    // 0x02400384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400384);
    // 0x02400388: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400388}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024003A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    } catch (...) {
        cpu.pc = 0x02400380;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400380);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_14_p, cpu, memory);
}
// case 15: subf.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024003C0: 0x7C642851
    cpu.pc = 0x024003C0;
    nwii::runtime::ppc::subf(cpu, 3, 4, 5, true);
    // 0x024003C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024003C4);
    // 0x024003C8: 0x48000019
    cpu.pc = 0x024003C8;
    nwii::runtime::ppc::b(cpu, 0x024003E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024003C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024003C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024003C0: 0x7C642851
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024003C0}; nwii::runtime::ppc::nopc::subf(nwii_v, 3, 4, 5, true); }
    // 0x024003C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024003C4);
    // 0x024003C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024003C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024003E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024003C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024003C0;
        nwii::runtime::batch_fault(cpu, 0x024003C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_15_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024003C0: 0x7C642851
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024003C0}; nwii::runtime::pin::ppc::nopc::subf(nwii_v, 3, 4, 5, true); }
    // 0x024003C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024003C4);
    // 0x024003C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024003C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024003E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024003C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024003C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_15_p, cpu, memory);
}
// case 16: subfc
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400400: 0x7C642810
    cpu.pc = 0x02400400;
    nwii::runtime::ppc::subfc(cpu, 3, 4, 5, false);
    // 0x02400404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400404);
    // 0x02400408: 0x48000019
    cpu.pc = 0x02400408;
    nwii::runtime::ppc::b(cpu, 0x02400420, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400400);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400400);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400400: 0x7C642810
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400400}; nwii::runtime::ppc::nopc::subfc(nwii_v, 3, 4, 5, false); }
    // 0x02400404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400404);
    // 0x02400408: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400408}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400420, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400400);
        throw;
    } catch (...) {
        cpu.pc = 0x02400400;
        nwii::runtime::batch_fault(cpu, 0x02400400);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_16_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400400: 0x7C642810
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400400}; nwii::runtime::pin::ppc::nopc::subfc(nwii_v, 3, 4, 5, false); }
    // 0x02400404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400404);
    // 0x02400408: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400408}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400420, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    } catch (...) {
        cpu.pc = 0x02400400;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400400);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_16_p, cpu, memory);
}
// case 17: subfe
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_17(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400440: 0x7C642910
    cpu.pc = 0x02400440;
    nwii::runtime::ppc::subfe(cpu, 3, 4, 5, false);
    // 0x02400444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400444);
    // 0x02400448: 0x48000019
    cpu.pc = 0x02400448;
    nwii::runtime::ppc::b(cpu, 0x02400460, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400440);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400440);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_17(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400440: 0x7C642910
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400440}; nwii::runtime::ppc::nopc::subfe(nwii_v, 3, 4, 5, false); }
    // 0x02400444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400444);
    // 0x02400448: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400448}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400460, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400440);
        throw;
    } catch (...) {
        cpu.pc = 0x02400440;
        nwii::runtime::batch_fault(cpu, 0x02400440);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_17_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400440: 0x7C642910
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400440}; nwii::runtime::pin::ppc::nopc::subfe(nwii_v, 3, 4, 5, false); }
    // 0x02400444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400444);
    // 0x02400448: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400448}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400460, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    } catch (...) {
        cpu.pc = 0x02400440;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400440);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_17(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_17_p, cpu, memory);
}
// case 18: subfme
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_18(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400480: 0x7C6401D0
    cpu.pc = 0x02400480;
    nwii::runtime::ppc::subfme(cpu, 3, 4, false, false);
    // 0x02400484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400484);
    // 0x02400488: 0x48000019
    cpu.pc = 0x02400488;
    nwii::runtime::ppc::b(cpu, 0x024004A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400480);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400480);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_18(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400480: 0x7C6401D0
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400480}; nwii::runtime::ppc::nopc::subfme(nwii_v, 3, 4, false, false); }
    // 0x02400484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400484);
    // 0x02400488: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400488}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024004A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400480);
        throw;
    } catch (...) {
        cpu.pc = 0x02400480;
        nwii::runtime::batch_fault(cpu, 0x02400480);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_18_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400480: 0x7C6401D0
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400480}; nwii::runtime::pin::ppc::nopc::subfme(nwii_v, 3, 4, false, false); }
    // 0x02400484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400484);
    // 0x02400488: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400488}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024004A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    } catch (...) {
        cpu.pc = 0x02400480;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400480);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_18(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_18_p, cpu, memory);
}
// case 19: subfmeo
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_19(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024004C0: 0x7C6405D0
    cpu.pc = 0x024004C0;
    nwii::runtime::ppc::subfme(cpu, 3, 4, true, false);
    // 0x024004C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024004C4);
    // 0x024004C8: 0x48000019
    cpu.pc = 0x024004C8;
    nwii::runtime::ppc::b(cpu, 0x024004E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024004C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024004C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_19(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024004C0: 0x7C6405D0
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024004C0}; nwii::runtime::ppc::nopc::subfme(nwii_v, 3, 4, true, false); }
    // 0x024004C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024004C4);
    // 0x024004C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024004C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024004E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024004C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024004C0;
        nwii::runtime::batch_fault(cpu, 0x024004C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_19_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024004C0: 0x7C6405D0
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024004C0}; nwii::runtime::pin::ppc::nopc::subfme(nwii_v, 3, 4, true, false); }
    // 0x024004C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024004C4);
    // 0x024004C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024004C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024004E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024004C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024004C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_19(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_19_p, cpu, memory);
}
// case 20: subfze
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_20(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400500: 0x7C640190
    cpu.pc = 0x02400500;
    nwii::runtime::ppc::subfze(cpu, 3, 4, false, false);
    // 0x02400504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400504);
    // 0x02400508: 0x48000019
    cpu.pc = 0x02400508;
    nwii::runtime::ppc::b(cpu, 0x02400520, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400500);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400500);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_20(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400500: 0x7C640190
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400500}; nwii::runtime::ppc::nopc::subfze(nwii_v, 3, 4, false, false); }
    // 0x02400504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400504);
    // 0x02400508: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400508}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400520, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400500);
        throw;
    } catch (...) {
        cpu.pc = 0x02400500;
        nwii::runtime::batch_fault(cpu, 0x02400500);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_20_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400500: 0x7C640190
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400500}; nwii::runtime::pin::ppc::nopc::subfze(nwii_v, 3, 4, false, false); }
    // 0x02400504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400504);
    // 0x02400508: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400508}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400520, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    } catch (...) {
        cpu.pc = 0x02400500;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400500);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_20(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_20_p, cpu, memory);
}
// case 21: addze.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_21(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400540: 0x7C640195
    cpu.pc = 0x02400540;
    nwii::runtime::ppc::addze(cpu, 3, 4, false, true);
    // 0x02400544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400544);
    // 0x02400548: 0x48000019
    cpu.pc = 0x02400548;
    nwii::runtime::ppc::b(cpu, 0x02400560, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400540);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400540);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_21(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400540: 0x7C640195
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400540}; nwii::runtime::ppc::nopc::addze(nwii_v, 3, 4, false, true); }
    // 0x02400544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400544);
    // 0x02400548: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400548}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400560, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400540);
        throw;
    } catch (...) {
        cpu.pc = 0x02400540;
        nwii::runtime::batch_fault(cpu, 0x02400540);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_21_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400540: 0x7C640195
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400540}; nwii::runtime::pin::ppc::nopc::addze(nwii_v, 3, 4, false, true); }
    // 0x02400544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400544);
    // 0x02400548: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400548}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400560, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    } catch (...) {
        cpu.pc = 0x02400540;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400540);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_21(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_21_p, cpu, memory);
}
// case 22: addme
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_22(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400580: 0x7C6401D4
    cpu.pc = 0x02400580;
    nwii::runtime::ppc::addme(cpu, 3, 4, false, false);
    // 0x02400584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400584);
    // 0x02400588: 0x48000019
    cpu.pc = 0x02400588;
    nwii::runtime::ppc::b(cpu, 0x024005A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400580);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400580);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_22(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400580: 0x7C6401D4
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400580}; nwii::runtime::ppc::nopc::addme(nwii_v, 3, 4, false, false); }
    // 0x02400584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400584);
    // 0x02400588: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400588}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024005A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400580);
        throw;
    } catch (...) {
        cpu.pc = 0x02400580;
        nwii::runtime::batch_fault(cpu, 0x02400580);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_22_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400580: 0x7C6401D4
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400580}; nwii::runtime::pin::ppc::nopc::addme(nwii_v, 3, 4, false, false); }
    // 0x02400584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400584);
    // 0x02400588: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400588}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024005A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    } catch (...) {
        cpu.pc = 0x02400580;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400580);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_22(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_22_p, cpu, memory);
}
// case 23: adde
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_23(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024005C0: 0x7C642914
    cpu.pc = 0x024005C0;
    nwii::runtime::ppc::adde(cpu, 3, 4, 5, false, false);
    // 0x024005C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005C4);
    // 0x024005C8: 0x48000019
    cpu.pc = 0x024005C8;
    nwii::runtime::ppc::b(cpu, 0x024005E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024005C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024005C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_23(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024005C0: 0x7C642914
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024005C0}; nwii::runtime::ppc::nopc::adde(nwii_v, 3, 4, 5, false, false); }
    // 0x024005C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005C4);
    // 0x024005C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024005C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024005E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024005C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024005C0;
        nwii::runtime::batch_fault(cpu, 0x024005C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_23_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024005C0: 0x7C642914
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024005C0}; nwii::runtime::pin::ppc::nopc::adde(nwii_v, 3, 4, 5, false, false); }
    // 0x024005C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005C4);
    // 0x024005C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024005C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024005E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024005C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024005C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_23(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_23_p, cpu, memory);
}
// case 24: neg
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_24(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400600: 0x7C6400D0
    cpu.pc = 0x02400600;
    nwii::runtime::ppc::neg(cpu, 3, 4, false);
    // 0x02400604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400604);
    // 0x02400608: 0x48000019
    cpu.pc = 0x02400608;
    nwii::runtime::ppc::b(cpu, 0x02400620, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400600);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400600);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_24(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400600: 0x7C6400D0
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400600}; nwii::runtime::ppc::nopc::neg(nwii_v, 3, 4, false); }
    // 0x02400604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400604);
    // 0x02400608: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400608}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400620, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400600);
        throw;
    } catch (...) {
        cpu.pc = 0x02400600;
        nwii::runtime::batch_fault(cpu, 0x02400600);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_24_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400600: 0x7C6400D0
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400600}; nwii::runtime::pin::ppc::nopc::neg(nwii_v, 3, 4, false); }
    // 0x02400604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400604);
    // 0x02400608: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400608}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400620, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    } catch (...) {
        cpu.pc = 0x02400600;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400600);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_24(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_24_p, cpu, memory);
}
// case 25: cntlzw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_25(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400640: 0x7C830034
    cpu.pc = 0x02400640;
    nwii::runtime::ppc::cntlzw(cpu, 3, 4, false);
    // 0x02400644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400644);
    // 0x02400648: 0x48000019
    cpu.pc = 0x02400648;
    nwii::runtime::ppc::b(cpu, 0x02400660, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400640);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400640);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_25(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400640: 0x7C830034
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400640}; nwii::runtime::ppc::nopc::cntlzw(nwii_v, 3, 4, false); }
    // 0x02400644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400644);
    // 0x02400648: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400648}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400660, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400640);
        throw;
    } catch (...) {
        cpu.pc = 0x02400640;
        nwii::runtime::batch_fault(cpu, 0x02400640);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_25_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400640: 0x7C830034
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400640}; nwii::runtime::pin::ppc::nopc::cntlzw(nwii_v, 3, 4, false); }
    // 0x02400644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400644);
    // 0x02400648: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400648}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400660, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    } catch (...) {
        cpu.pc = 0x02400640;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400640);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_25(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_25_p, cpu, memory);
}
// case 26: and.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_26(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400680: 0x7C832839
    cpu.pc = 0x02400680;
    nwii::runtime::ppc::and_(cpu, 3, 4, 5, true);
    // 0x02400684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400684);
    // 0x02400688: 0x48000019
    cpu.pc = 0x02400688;
    nwii::runtime::ppc::b(cpu, 0x024006A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400680);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400680);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_26(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400680: 0x7C832839
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400680}; nwii::runtime::ppc::nopc::and_(nwii_v, 3, 4, 5, true); }
    // 0x02400684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400684);
    // 0x02400688: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400688}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024006A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400680);
        throw;
    } catch (...) {
        cpu.pc = 0x02400680;
        nwii::runtime::batch_fault(cpu, 0x02400680);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_26_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400680: 0x7C832839
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400680}; nwii::runtime::pin::ppc::nopc::and_(nwii_v, 3, 4, 5, true); }
    // 0x02400684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400684);
    // 0x02400688: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400688}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024006A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    } catch (...) {
        cpu.pc = 0x02400680;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400680);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_26(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_26_p, cpu, memory);
}
// case 27: andc
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_27(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024006C0: 0x7C832878
    cpu.pc = 0x024006C0;
    nwii::runtime::ppc::andc(cpu, 3, 4, 5, false);
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000019
    cpu.pc = 0x024006C8;
    nwii::runtime::ppc::b(cpu, 0x024006E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024006C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024006C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_27(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024006C0: 0x7C832878
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024006C0}; nwii::runtime::ppc::nopc::andc(nwii_v, 3, 4, 5, false); }
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024006C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024006E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024006C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024006C0;
        nwii::runtime::batch_fault(cpu, 0x024006C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_27_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024006C0: 0x7C832878
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024006C0}; nwii::runtime::pin::ppc::nopc::andc(nwii_v, 3, 4, 5, false); }
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024006C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024006E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024006C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024006C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_27(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_27_p, cpu, memory);
}
// case 28: nor
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_28(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400700: 0x7C8328F8
    cpu.pc = 0x02400700;
    nwii::runtime::ppc::nor_(cpu, 3, 4, 5, false);
    // 0x02400704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400704);
    // 0x02400708: 0x48000019
    cpu.pc = 0x02400708;
    nwii::runtime::ppc::b(cpu, 0x02400720, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400700);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400700);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_28(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400700: 0x7C8328F8
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400700}; nwii::runtime::ppc::nopc::nor_(nwii_v, 3, 4, 5, false); }
    // 0x02400704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400704);
    // 0x02400708: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400708}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400720, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400700);
        throw;
    } catch (...) {
        cpu.pc = 0x02400700;
        nwii::runtime::batch_fault(cpu, 0x02400700);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_28_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400700: 0x7C8328F8
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400700}; nwii::runtime::pin::ppc::nopc::nor_(nwii_v, 3, 4, 5, false); }
    // 0x02400704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400704);
    // 0x02400708: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400708}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400720, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    } catch (...) {
        cpu.pc = 0x02400700;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400700);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_28(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_28_p, cpu, memory);
}
// case 29: nand
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_29(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400740: 0x7C832BB8
    cpu.pc = 0x02400740;
    nwii::runtime::ppc::nand_(cpu, 3, 4, 5, false);
    // 0x02400744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400744);
    // 0x02400748: 0x48000019
    cpu.pc = 0x02400748;
    nwii::runtime::ppc::b(cpu, 0x02400760, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400740);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400740);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_29(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400740: 0x7C832BB8
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400740}; nwii::runtime::ppc::nopc::nand_(nwii_v, 3, 4, 5, false); }
    // 0x02400744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400744);
    // 0x02400748: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400748}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400760, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400740);
        throw;
    } catch (...) {
        cpu.pc = 0x02400740;
        nwii::runtime::batch_fault(cpu, 0x02400740);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_29_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400740: 0x7C832BB8
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400740}; nwii::runtime::pin::ppc::nopc::nand_(nwii_v, 3, 4, 5, false); }
    // 0x02400744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400744);
    // 0x02400748: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400748}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400760, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    } catch (...) {
        cpu.pc = 0x02400740;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400740);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_29(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_29_p, cpu, memory);
}
// case 30: eqv
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_30(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400780: 0x7C832A38
    cpu.pc = 0x02400780;
    nwii::runtime::ppc::eqv(cpu, 3, 4, 5, false);
    // 0x02400784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400784);
    // 0x02400788: 0x48000019
    cpu.pc = 0x02400788;
    nwii::runtime::ppc::b(cpu, 0x024007A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400780);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400780);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_30(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400780: 0x7C832A38
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400780}; nwii::runtime::ppc::nopc::eqv(nwii_v, 3, 4, 5, false); }
    // 0x02400784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400784);
    // 0x02400788: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400788}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024007A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400780);
        throw;
    } catch (...) {
        cpu.pc = 0x02400780;
        nwii::runtime::batch_fault(cpu, 0x02400780);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_30_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400780: 0x7C832A38
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400780}; nwii::runtime::pin::ppc::nopc::eqv(nwii_v, 3, 4, 5, false); }
    // 0x02400784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400784);
    // 0x02400788: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400788}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024007A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    } catch (...) {
        cpu.pc = 0x02400780;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400780);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_30(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_30_p, cpu, memory);
}
// case 31: mulhwu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_31(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024007C0: 0x7C642816
    cpu.pc = 0x024007C0;
    nwii::runtime::ppc::mulhwu(cpu, 3, 4, 5, false);
    // 0x024007C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024007C4);
    // 0x024007C8: 0x48000019
    cpu.pc = 0x024007C8;
    nwii::runtime::ppc::b(cpu, 0x024007E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024007C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024007C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_31(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024007C0: 0x7C642816
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024007C0}; nwii::runtime::ppc::nopc::mulhwu(nwii_v, 3, 4, 5, false); }
    // 0x024007C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024007C4);
    // 0x024007C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024007C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024007E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024007C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024007C0;
        nwii::runtime::batch_fault(cpu, 0x024007C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_31_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024007C0: 0x7C642816
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024007C0}; nwii::runtime::pin::ppc::nopc::mulhwu(nwii_v, 3, 4, 5, false); }
    // 0x024007C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024007C4);
    // 0x024007C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024007C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024007E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024007C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024007C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_31(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_31_p, cpu, memory);
}
// case 32: mulhw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_32(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400800: 0x7C642896
    cpu.pc = 0x02400800;
    nwii::runtime::ppc::mulhw(cpu, 3, 4, 5, false);
    // 0x02400804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400804);
    // 0x02400808: 0x48000019
    cpu.pc = 0x02400808;
    nwii::runtime::ppc::b(cpu, 0x02400820, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400800);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400800);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_32(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400800: 0x7C642896
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400800}; nwii::runtime::ppc::nopc::mulhw(nwii_v, 3, 4, 5, false); }
    // 0x02400804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400804);
    // 0x02400808: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400808}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400820, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400800);
        throw;
    } catch (...) {
        cpu.pc = 0x02400800;
        nwii::runtime::batch_fault(cpu, 0x02400800);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_32_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400800: 0x7C642896
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400800}; nwii::runtime::pin::ppc::nopc::mulhw(nwii_v, 3, 4, 5, false); }
    // 0x02400804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400804);
    // 0x02400808: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400808}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400820, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    } catch (...) {
        cpu.pc = 0x02400800;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400800);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_32(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_32_p, cpu, memory);
}
// case 33: divwu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_33(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400840: 0x7C642B96
    cpu.pc = 0x02400840;
    nwii::runtime::ppc::divwu(cpu, 3, 4, 5, false);
    // 0x02400844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400844);
    // 0x02400848: 0x48000019
    cpu.pc = 0x02400848;
    nwii::runtime::ppc::b(cpu, 0x02400860, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400840);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400840);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_33(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400840: 0x7C642B96
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400840}; nwii::runtime::ppc::nopc::divwu(nwii_v, 3, 4, 5, false); }
    // 0x02400844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400844);
    // 0x02400848: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400848}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400860, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400840);
        throw;
    } catch (...) {
        cpu.pc = 0x02400840;
        nwii::runtime::batch_fault(cpu, 0x02400840);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_33_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400840: 0x7C642B96
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400840}; nwii::runtime::pin::ppc::nopc::divwu(nwii_v, 3, 4, 5, false); }
    // 0x02400844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400844);
    // 0x02400848: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400848}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400860, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    } catch (...) {
        cpu.pc = 0x02400840;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400840);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_33(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_33_p, cpu, memory);
}
// case 34: divw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_34(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400880: 0x7C642BD6
    cpu.pc = 0x02400880;
    nwii::runtime::ppc::divw(cpu, 3, 4, 5, false, false);
    // 0x02400884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400884);
    // 0x02400888: 0x48000019
    cpu.pc = 0x02400888;
    nwii::runtime::ppc::b(cpu, 0x024008A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400880);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400880);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_34(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400880: 0x7C642BD6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400880}; nwii::runtime::ppc::nopc::divw(nwii_v, 3, 4, 5, false, false); }
    // 0x02400884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400884);
    // 0x02400888: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400888}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024008A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400880);
        throw;
    } catch (...) {
        cpu.pc = 0x02400880;
        nwii::runtime::batch_fault(cpu, 0x02400880);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_34_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400880: 0x7C642BD6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400880}; nwii::runtime::pin::ppc::nopc::divw(nwii_v, 3, 4, 5, false, false); }
    // 0x02400884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400884);
    // 0x02400888: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400888}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024008A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    } catch (...) {
        cpu.pc = 0x02400880;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400880);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_34(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_34_p, cpu, memory);
}
// case 35: divwo.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_35(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024008C0: 0x7C642FD7
    cpu.pc = 0x024008C0;
    nwii::runtime::ppc::divw(cpu, 3, 4, 5, true, true);
    // 0x024008C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024008C4);
    // 0x024008C8: 0x48000019
    cpu.pc = 0x024008C8;
    nwii::runtime::ppc::b(cpu, 0x024008E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024008C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024008C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_35(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024008C0: 0x7C642FD7
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024008C0}; nwii::runtime::ppc::nopc::divw(nwii_v, 3, 4, 5, true, true); }
    // 0x024008C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024008C4);
    // 0x024008C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024008C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024008E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024008C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024008C0;
        nwii::runtime::batch_fault(cpu, 0x024008C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_35_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024008C0: 0x7C642FD7
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024008C0}; nwii::runtime::pin::ppc::nopc::divw(nwii_v, 3, 4, 5, true, true); }
    // 0x024008C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024008C4);
    // 0x024008C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024008C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024008E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024008C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024008C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_35(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_35_p, cpu, memory);
}
// case 36: mullw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_36(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400900: 0x7C6429D6
    cpu.pc = 0x02400900;
    nwii::runtime::ppc::mullw(cpu, 3, 4, 5, false);
    // 0x02400904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400904);
    // 0x02400908: 0x48000019
    cpu.pc = 0x02400908;
    nwii::runtime::ppc::b(cpu, 0x02400920, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400900);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400900);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_36(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400900: 0x7C6429D6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400900}; nwii::runtime::ppc::nopc::mullw(nwii_v, 3, 4, 5, false); }
    // 0x02400904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400904);
    // 0x02400908: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400908}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400920, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400900);
        throw;
    } catch (...) {
        cpu.pc = 0x02400900;
        nwii::runtime::batch_fault(cpu, 0x02400900);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_36_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400900: 0x7C6429D6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400900}; nwii::runtime::pin::ppc::nopc::mullw(nwii_v, 3, 4, 5, false); }
    // 0x02400904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400904);
    // 0x02400908: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400908}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400920, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    } catch (...) {
        cpu.pc = 0x02400900;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400900);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_36(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_36_p, cpu, memory);
}
// case 37: add.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_37(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400940: 0x7C642A15
    cpu.pc = 0x02400940;
    nwii::runtime::ppc::add(cpu, 3, 4, 5, true);
    // 0x02400944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400944);
    // 0x02400948: 0x48000019
    cpu.pc = 0x02400948;
    nwii::runtime::ppc::b(cpu, 0x02400960, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400940);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400940);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_37(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400940: 0x7C642A15
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400940}; nwii::runtime::ppc::nopc::add(nwii_v, 3, 4, 5, true); }
    // 0x02400944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400944);
    // 0x02400948: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400948}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400960, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400940);
        throw;
    } catch (...) {
        cpu.pc = 0x02400940;
        nwii::runtime::batch_fault(cpu, 0x02400940);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_37_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400940: 0x7C642A15
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400940}; nwii::runtime::pin::ppc::nopc::add(nwii_v, 3, 4, 5, true); }
    // 0x02400944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400944);
    // 0x02400948: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400948}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400960, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    } catch (...) {
        cpu.pc = 0x02400940;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400940);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_37(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_37_p, cpu, memory);
}
// case 38: addc
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_38(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400980: 0x7C642814
    cpu.pc = 0x02400980;
    nwii::runtime::ppc::addc(cpu, 3, 4, 5, false);
    // 0x02400984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400984);
    // 0x02400988: 0x48000019
    cpu.pc = 0x02400988;
    nwii::runtime::ppc::b(cpu, 0x024009A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400980);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400980);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_38(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400980: 0x7C642814
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400980}; nwii::runtime::ppc::nopc::addc(nwii_v, 3, 4, 5, false); }
    // 0x02400984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400984);
    // 0x02400988: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400988}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024009A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400980);
        throw;
    } catch (...) {
        cpu.pc = 0x02400980;
        nwii::runtime::batch_fault(cpu, 0x02400980);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_38_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400980: 0x7C642814
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400980}; nwii::runtime::pin::ppc::nopc::addc(nwii_v, 3, 4, 5, false); }
    // 0x02400984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400984);
    // 0x02400988: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400988}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024009A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    } catch (...) {
        cpu.pc = 0x02400980;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400980);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_38(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_38_p, cpu, memory);
}
// case 39: slw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_39(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024009C0: 0x7C832830
    cpu.pc = 0x024009C0;
    nwii::runtime::ppc::slw(cpu, 3, 4, 5, false);
    // 0x024009C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024009C4);
    // 0x024009C8: 0x48000019
    cpu.pc = 0x024009C8;
    nwii::runtime::ppc::b(cpu, 0x024009E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024009C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024009C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_39(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024009C0: 0x7C832830
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024009C0}; nwii::runtime::ppc::nopc::slw(nwii_v, 3, 4, 5, false); }
    // 0x024009C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024009C4);
    // 0x024009C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024009C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024009E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024009C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024009C0;
        nwii::runtime::batch_fault(cpu, 0x024009C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_39_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024009C0: 0x7C832830
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024009C0}; nwii::runtime::pin::ppc::nopc::slw(nwii_v, 3, 4, 5, false); }
    // 0x024009C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024009C4);
    // 0x024009C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024009C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024009E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024009C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024009C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_39(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_39_p, cpu, memory);
}
// case 40: srw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_40(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400A00: 0x7C832C30
    cpu.pc = 0x02400A00;
    nwii::runtime::ppc::srw(cpu, 3, 4, 5, false);
    // 0x02400A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A04);
    // 0x02400A08: 0x48000019
    cpu.pc = 0x02400A08;
    nwii::runtime::ppc::b(cpu, 0x02400A20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400A00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400A00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_40(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400A00: 0x7C832C30
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400A00}; nwii::runtime::ppc::nopc::srw(nwii_v, 3, 4, 5, false); }
    // 0x02400A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A04);
    // 0x02400A08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400A08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400A20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400A00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400A00;
        nwii::runtime::batch_fault(cpu, 0x02400A00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_40_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400A00: 0x7C832C30
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400A00}; nwii::runtime::pin::ppc::nopc::srw(nwii_v, 3, 4, 5, false); }
    // 0x02400A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A04);
    // 0x02400A08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400A08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400A20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400A00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_40(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_40_p, cpu, memory);
}
// case 41: or.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_41(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400A40: 0x7C832B79
    cpu.pc = 0x02400A40;
    nwii::runtime::ppc::or_(cpu, 3, 4, 5, true);
    // 0x02400A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A44);
    // 0x02400A48: 0x48000019
    cpu.pc = 0x02400A48;
    nwii::runtime::ppc::b(cpu, 0x02400A60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400A40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400A40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_41(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400A40: 0x7C832B79
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400A40}; nwii::runtime::ppc::nopc::or_(nwii_v, 3, 4, 5, true); }
    // 0x02400A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A44);
    // 0x02400A48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400A48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400A60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400A40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400A40;
        nwii::runtime::batch_fault(cpu, 0x02400A40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_41_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400A40: 0x7C832B79
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400A40}; nwii::runtime::pin::ppc::nopc::or_(nwii_v, 3, 4, 5, true); }
    // 0x02400A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A44);
    // 0x02400A48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400A48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400A60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400A40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_41(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_41_p, cpu, memory);
}
// case 42: orc
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_42(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400A80: 0x7C832B38
    cpu.pc = 0x02400A80;
    nwii::runtime::ppc::orc(cpu, 3, 4, 5, false);
    // 0x02400A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A84);
    // 0x02400A88: 0x48000019
    cpu.pc = 0x02400A88;
    nwii::runtime::ppc::b(cpu, 0x02400AA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400A80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400A80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_42(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400A80: 0x7C832B38
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400A80}; nwii::runtime::ppc::nopc::orc(nwii_v, 3, 4, 5, false); }
    // 0x02400A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A84);
    // 0x02400A88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400A88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400AA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400A80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400A80;
        nwii::runtime::batch_fault(cpu, 0x02400A80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_42_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400A80: 0x7C832B38
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400A80}; nwii::runtime::pin::ppc::nopc::orc(nwii_v, 3, 4, 5, false); }
    // 0x02400A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400A84);
    // 0x02400A88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400A88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400AA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400A80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400A80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_42(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_42_p, cpu, memory);
}
// case 43: xor
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_43(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400AC0: 0x7C832A78
    cpu.pc = 0x02400AC0;
    nwii::runtime::ppc::xor_(cpu, 3, 4, 5, false);
    // 0x02400AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400AC4);
    // 0x02400AC8: 0x48000019
    cpu.pc = 0x02400AC8;
    nwii::runtime::ppc::b(cpu, 0x02400AE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400AC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400AC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_43(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400AC0: 0x7C832A78
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400AC0}; nwii::runtime::ppc::nopc::xor_(nwii_v, 3, 4, 5, false); }
    // 0x02400AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400AC4);
    // 0x02400AC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400AC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400AE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400AC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400AC0;
        nwii::runtime::batch_fault(cpu, 0x02400AC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_43_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400AC0: 0x7C832A78
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400AC0}; nwii::runtime::pin::ppc::nopc::xor_(nwii_v, 3, 4, 5, false); }
    // 0x02400AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400AC4);
    // 0x02400AC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400AC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400AE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400AC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400AC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_43(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_43_p, cpu, memory);
}
// case 44: srawi.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_44(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400B00: 0x7C833E71
    cpu.pc = 0x02400B00;
    nwii::runtime::ppc::srawi(cpu, 3, 4, 7, true);
    // 0x02400B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B04);
    // 0x02400B08: 0x48000019
    cpu.pc = 0x02400B08;
    nwii::runtime::ppc::b(cpu, 0x02400B20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400B00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_44(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400B00: 0x7C833E71
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400B00}; nwii::runtime::ppc::nopc::srawi(nwii_v, 3, 4, 7, true); }
    // 0x02400B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B04);
    // 0x02400B08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400B08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400B20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400B00;
        nwii::runtime::batch_fault(cpu, 0x02400B00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_44_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400B00: 0x7C833E71
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400B00}; nwii::runtime::pin::ppc::nopc::srawi(nwii_v, 3, 4, 7, true); }
    // 0x02400B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B04);
    // 0x02400B08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400B08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400B20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400B00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400B00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_44(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_44_p, cpu, memory);
}
// case 45: sraw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_45(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400B40: 0x7C832E30
    cpu.pc = 0x02400B40;
    nwii::runtime::ppc::sraw(cpu, 3, 4, 5, false);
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
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_45(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400B40: 0x7C832E30
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400B40}; nwii::runtime::ppc::nopc::sraw(nwii_v, 3, 4, 5, false); }
    // 0x02400B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B44);
    // 0x02400B48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400B48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400B60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400B40;
        nwii::runtime::batch_fault(cpu, 0x02400B40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_45_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400B40: 0x7C832E30
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400B40}; nwii::runtime::pin::ppc::nopc::sraw(nwii_v, 3, 4, 5, false); }
    // 0x02400B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B44);
    // 0x02400B48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400B48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400B60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400B40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400B40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400B40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_45(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_45_p, cpu, memory);
}
// case 46: extsb
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_46(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400B80: 0x7C830774
    cpu.pc = 0x02400B80;
    nwii::runtime::ppc::extsb(cpu, 3, 4, false);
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
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_46(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400B80: 0x7C830774
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400B80}; nwii::runtime::ppc::nopc::extsb(nwii_v, 3, 4, false); }
    // 0x02400B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B84);
    // 0x02400B88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400B88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400BA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400B80;
        nwii::runtime::batch_fault(cpu, 0x02400B80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_46_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400B80: 0x7C830774
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400B80}; nwii::runtime::pin::ppc::nopc::extsb(nwii_v, 3, 4, false); }
    // 0x02400B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400B84);
    // 0x02400B88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400B88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400BA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400B80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400B80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400B80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_46(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_46_p, cpu, memory);
}
// case 47: extsh.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_47(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400BC0: 0x7C830735
    cpu.pc = 0x02400BC0;
    nwii::runtime::ppc::extsh(cpu, 3, 4, true);
    // 0x02400BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400BC4);
    // 0x02400BC8: 0x48000019
    cpu.pc = 0x02400BC8;
    nwii::runtime::ppc::b(cpu, 0x02400BE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400BC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400BC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_47(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400BC0: 0x7C830735
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400BC0}; nwii::runtime::ppc::nopc::extsh(nwii_v, 3, 4, true); }
    // 0x02400BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400BC4);
    // 0x02400BC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400BC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400BE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400BC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400BC0;
        nwii::runtime::batch_fault(cpu, 0x02400BC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_47_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400BC0: 0x7C830735
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400BC0}; nwii::runtime::pin::ppc::nopc::extsh(nwii_v, 3, 4, true); }
    // 0x02400BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400BC4);
    // 0x02400BC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400BC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400BE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400BC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400BC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_47(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_47_p, cpu, memory);
}
// case 48: mflr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_48(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400C00: 0x7C6802A6
    cpu.pc = 0x02400C00;
    nwii::runtime::ppc::mfspr(cpu, 3, 8);
    // 0x02400C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C04);
    // 0x02400C08: 0x48000019
    cpu.pc = 0x02400C08;
    nwii::runtime::ppc::b(cpu, 0x02400C20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400C00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400C00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_48(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400C00: 0x7C6802A6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400C00}; nwii::runtime::ppc::nopc::mfspr(nwii_v, 3, 8); }
    // 0x02400C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C04);
    // 0x02400C08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400C08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400C20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400C00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400C00;
        nwii::runtime::batch_fault(cpu, 0x02400C00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_48_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400C00: 0x7C6802A6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400C00}; nwii::runtime::pin::ppc::nopc::mfspr(nwii_v, 3, 8); }
    // 0x02400C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C04);
    // 0x02400C08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400C08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400C20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400C00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_48(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_48_p, cpu, memory);
}
// case 49: mfctr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_49(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400C40: 0x7C6902A6
    cpu.pc = 0x02400C40;
    nwii::runtime::ppc::mfspr(cpu, 3, 9);
    // 0x02400C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C44);
    // 0x02400C48: 0x48000019
    cpu.pc = 0x02400C48;
    nwii::runtime::ppc::b(cpu, 0x02400C60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400C40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400C40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_49(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400C40: 0x7C6902A6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400C40}; nwii::runtime::ppc::nopc::mfspr(nwii_v, 3, 9); }
    // 0x02400C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C44);
    // 0x02400C48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400C48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400C60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400C40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400C40;
        nwii::runtime::batch_fault(cpu, 0x02400C40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_49_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400C40: 0x7C6902A6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400C40}; nwii::runtime::pin::ppc::nopc::mfspr(nwii_v, 3, 9); }
    // 0x02400C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C44);
    // 0x02400C48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400C48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400C60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400C40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_49(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_49_p, cpu, memory);
}
// case 50: mfgqr3
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_50(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400C80: 0x7C73E2A6
    cpu.pc = 0x02400C80;
    nwii::runtime::ppc::mfspr(cpu, 3, 915);
    // 0x02400C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C84);
    // 0x02400C88: 0x48000019
    cpu.pc = 0x02400C88;
    nwii::runtime::ppc::b(cpu, 0x02400CA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400C80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400C80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_50(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400C80: 0x7C73E2A6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400C80}; nwii::runtime::ppc::nopc::mfspr(nwii_v, 3, 915); }
    // 0x02400C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C84);
    // 0x02400C88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400C88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400CA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400C80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400C80;
        nwii::runtime::batch_fault(cpu, 0x02400C80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_50_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400C80: 0x7C73E2A6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400C80}; nwii::runtime::pin::ppc::nopc::mfspr(nwii_v, 3, 915); }
    // 0x02400C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400C84);
    // 0x02400C88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400C88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400CA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400C80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400C80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_50(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_50_p, cpu, memory);
}
// case 51: mtlr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_51(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400CC0: 0x7C8803A6
    cpu.pc = 0x02400CC0;
    nwii::runtime::ppc::mtspr(cpu, 4, 8);
    // 0x02400CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400CC4);
    // 0x02400CC8: 0x48000019
    cpu.pc = 0x02400CC8;
    nwii::runtime::ppc::b(cpu, 0x02400CE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400CC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400CC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_51(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400CC0: 0x7C8803A6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400CC0}; nwii::runtime::ppc::nopc::mtspr(nwii_v, 4, 8); }
    // 0x02400CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400CC4);
    // 0x02400CC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400CC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400CE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400CC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400CC0;
        nwii::runtime::batch_fault(cpu, 0x02400CC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_51_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400CC0: 0x7C8803A6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400CC0}; nwii::runtime::pin::ppc::nopc::mtspr(nwii_v, 4, 8); }
    // 0x02400CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400CC4);
    // 0x02400CC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400CC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400CE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400CC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400CC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_51(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_51_p, cpu, memory);
}
// case 52: mtctr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_52(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400D00: 0x7C8903A6
    cpu.pc = 0x02400D00;
    nwii::runtime::ppc::mtspr(cpu, 4, 9);
    // 0x02400D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D04);
    // 0x02400D08: 0x48000019
    cpu.pc = 0x02400D08;
    nwii::runtime::ppc::b(cpu, 0x02400D20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400D00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400D00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_52(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400D00: 0x7C8903A6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400D00}; nwii::runtime::ppc::nopc::mtspr(nwii_v, 4, 9); }
    // 0x02400D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D04);
    // 0x02400D08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400D08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400D20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400D00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400D00;
        nwii::runtime::batch_fault(cpu, 0x02400D00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_52_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400D00: 0x7C8903A6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400D00}; nwii::runtime::pin::ppc::nopc::mtspr(nwii_v, 4, 9); }
    // 0x02400D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D04);
    // 0x02400D08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400D08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400D20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400D00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_52(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_52_p, cpu, memory);
}
// case 53: mtugqr6
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_53(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400D40: 0x7C86E3A6
    cpu.pc = 0x02400D40;
    nwii::runtime::ppc::mtspr(cpu, 4, 902);
    // 0x02400D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D44);
    // 0x02400D48: 0x48000019
    cpu.pc = 0x02400D48;
    nwii::runtime::ppc::b(cpu, 0x02400D60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400D40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400D40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_53(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400D40: 0x7C86E3A6
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400D40}; nwii::runtime::ppc::nopc::mtspr(nwii_v, 4, 902); }
    // 0x02400D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D44);
    // 0x02400D48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400D48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400D60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400D40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400D40;
        nwii::runtime::batch_fault(cpu, 0x02400D40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_53_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400D40: 0x7C86E3A6
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400D40}; nwii::runtime::pin::ppc::nopc::mtspr(nwii_v, 4, 902); }
    // 0x02400D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D44);
    // 0x02400D48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400D48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400D60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400D40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_53(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_53_p, cpu, memory);
}
// case 54: crxor
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_54(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400D80: 0x4CC96982
    cpu.pc = 0x02400D80;
    nwii::runtime::ppc::crxor(cpu, 6, 9, 13);
    // 0x02400D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D84);
    // 0x02400D88: 0x48000019
    cpu.pc = 0x02400D88;
    nwii::runtime::ppc::b(cpu, 0x02400DA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400D80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400D80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_54(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400D80: 0x4CC96982
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400D80}; nwii::runtime::ppc::nopc::crxor(nwii_v, 6, 9, 13); }
    // 0x02400D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D84);
    // 0x02400D88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400D88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400DA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400D80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400D80;
        nwii::runtime::batch_fault(cpu, 0x02400D80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_54_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400D80: 0x4CC96982
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400D80}; nwii::runtime::pin::ppc::nopc::crxor(nwii_v, 6, 9, 13); }
    // 0x02400D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400D84);
    // 0x02400D88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400D88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400DA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400D80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400D80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_54(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_54_p, cpu, memory);
}
// case 55: creqv
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_55(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400DC0: 0x4C221A42
    cpu.pc = 0x02400DC0;
    nwii::runtime::ppc::creqv(cpu, 1, 2, 3);
    // 0x02400DC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400DC4);
    // 0x02400DC8: 0x48000019
    cpu.pc = 0x02400DC8;
    nwii::runtime::ppc::b(cpu, 0x02400DE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400DC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400DC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_55(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400DC0: 0x4C221A42
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400DC0}; nwii::runtime::ppc::nopc::creqv(nwii_v, 1, 2, 3); }
    // 0x02400DC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400DC4);
    // 0x02400DC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400DC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400DE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400DC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400DC0;
        nwii::runtime::batch_fault(cpu, 0x02400DC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_55_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400DC0: 0x4C221A42
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400DC0}; nwii::runtime::pin::ppc::nopc::creqv(nwii_v, 1, 2, 3); }
    // 0x02400DC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400DC4);
    // 0x02400DC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400DC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400DE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400DC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400DC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400DC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_55(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_55_p, cpu, memory);
}
// case 56: isync
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_56(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400E00: 0x4C00012C
    cpu.pc = 0x02400E00;
    nwii::runtime::ppc::isync(cpu);
    // 0x02400E04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E04);
    // 0x02400E08: 0x48000019
    cpu.pc = 0x02400E08;
    nwii::runtime::ppc::b(cpu, 0x02400E20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400E00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400E00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_56(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400E00: 0x4C00012C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400E00}; nwii::runtime::ppc::nopc::isync(nwii_v); }
    // 0x02400E04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E04);
    // 0x02400E08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400E08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400E20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400E00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400E00;
        nwii::runtime::batch_fault(cpu, 0x02400E00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_56_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400E00: 0x4C00012C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400E00}; nwii::runtime::pin::ppc::nopc::isync(nwii_v); }
    // 0x02400E04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E04);
    // 0x02400E08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400E08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400E20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400E00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400E00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400E00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_56(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_56_p, cpu, memory);
}
// case 57: dcbf
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_57(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400E40: 0x7C14A8AC
    cpu.pc = 0x02400E40;
    nwii::runtime::ppc::dcbf(cpu);
    // 0x02400E44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E44);
    // 0x02400E48: 0x48000019
    cpu.pc = 0x02400E48;
    nwii::runtime::ppc::b(cpu, 0x02400E60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400E40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400E40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_57(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400E40: 0x7C14A8AC
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400E40}; nwii::runtime::ppc::nopc::dcbf(nwii_v); }
    // 0x02400E44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E44);
    // 0x02400E48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400E48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400E60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400E40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400E40;
        nwii::runtime::batch_fault(cpu, 0x02400E40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_57_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400E40: 0x7C14A8AC
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400E40}; nwii::runtime::pin::ppc::nopc::dcbf(nwii_v); }
    // 0x02400E44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E44);
    // 0x02400E48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400E48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400E60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400E40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400E40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400E40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_57(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_57_p, cpu, memory);
}
// case 58: dcbst
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_58(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400E80: 0x7C14A86C
    cpu.pc = 0x02400E80;
    nwii::runtime::ppc::dcbst(cpu);
    // 0x02400E84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E84);
    // 0x02400E88: 0x48000019
    cpu.pc = 0x02400E88;
    nwii::runtime::ppc::b(cpu, 0x02400EA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400E80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400E80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_58(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400E80: 0x7C14A86C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400E80}; nwii::runtime::ppc::nopc::dcbst(nwii_v); }
    // 0x02400E84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E84);
    // 0x02400E88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400E88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400EA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400E80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400E80;
        nwii::runtime::batch_fault(cpu, 0x02400E80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_58_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400E80: 0x7C14A86C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400E80}; nwii::runtime::pin::ppc::nopc::dcbst(nwii_v); }
    // 0x02400E84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400E84);
    // 0x02400E88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400E88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400EA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400E80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400E80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400E80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_58(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_58_p, cpu, memory);
}
// case 59: lwz(inline)
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_59(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400EC0: 0x80740008
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(8), 0x02400EC0);
    // 0x02400EC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400EC4);
    // 0x02400EC8: 0x48000019
    cpu.pc = 0x02400EC8;
    nwii::runtime::ppc::b(cpu, 0x02400EE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400EC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400EC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_59(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400EC0: 0x80740008
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(8), 0x02400EC0);
    // 0x02400EC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400EC4);
    // 0x02400EC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400EC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400EE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400EC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400EC0;
        nwii::runtime::batch_fault(cpu, 0x02400EC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_59_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400EC0: 0x80740008
    cpu.gpr[3] = memory.read32(cpu.gpr[20] + static_cast<uint32_t>(8), 0x02400EC0);
    // 0x02400EC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400EC4);
    // 0x02400EC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400EC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400EE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400EC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400EC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400EC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_59(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_59_p, cpu, memory);
}
// case 60: stw(inline)
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_60(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400F00: 0x90740008
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(8), cpu.gpr[3], 0x02400F00);
    // 0x02400F04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F04);
    // 0x02400F08: 0x48000019
    cpu.pc = 0x02400F08;
    nwii::runtime::ppc::b(cpu, 0x02400F20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400F00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400F00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_60(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400F00: 0x90740008
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(8), cpu.gpr[3], 0x02400F00);
    // 0x02400F04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F04);
    // 0x02400F08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400F08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400F20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400F00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400F00;
        nwii::runtime::batch_fault(cpu, 0x02400F00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_60_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400F00: 0x90740008
    memory.write32(cpu.gpr[20] + static_cast<uint32_t>(8), cpu.gpr[3], 0x02400F00);
    // 0x02400F04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F04);
    // 0x02400F08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400F08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400F20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400F00);
        throw;
    } catch (...) {
        cpu.pc = 0x02400F00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400F00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_60(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_60_p, cpu, memory);
}
// case 61: lwzu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_61(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400F40: 0x84740008
    cpu.pc = 0x02400F40;
    nwii::runtime::ppc::lwzu(cpu, memory, 3, 20, 8);
    // 0x02400F44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F44);
    // 0x02400F48: 0x48000019
    cpu.pc = 0x02400F48;
    nwii::runtime::ppc::b(cpu, 0x02400F60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400F40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400F40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_61(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400F40: 0x84740008
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400F40}; nwii::runtime::ppc::nopc::lwzu(nwii_v, memory, 3, 20, 8); }
    // 0x02400F44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F44);
    // 0x02400F48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400F48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400F60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400F40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400F40;
        nwii::runtime::batch_fault(cpu, 0x02400F40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_61_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400F40: 0x84740008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400F40}; nwii::runtime::pin::ppc::nopc::lwzu(nwii_v, memory, 3, 20, 8); }
    // 0x02400F44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F44);
    // 0x02400F48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400F48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400F60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400F40);
        throw;
    } catch (...) {
        cpu.pc = 0x02400F40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400F40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_61(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_61_p, cpu, memory);
}
// case 62: lbz
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_62(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400F80: 0x88740003
    cpu.pc = 0x02400F80;
    nwii::runtime::ppc::lbz(cpu, memory, 3, 20, 3);
    // 0x02400F84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F84);
    // 0x02400F88: 0x48000019
    cpu.pc = 0x02400F88;
    nwii::runtime::ppc::b(cpu, 0x02400FA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400F80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400F80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_62(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400F80: 0x88740003
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400F80}; nwii::runtime::ppc::nopc::lbz(nwii_v, memory, 3, 20, 3); }
    // 0x02400F84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F84);
    // 0x02400F88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400F88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400FA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400F80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400F80;
        nwii::runtime::batch_fault(cpu, 0x02400F80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_62_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400F80: 0x88740003
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400F80}; nwii::runtime::pin::ppc::nopc::lbz(nwii_v, memory, 3, 20, 3); }
    // 0x02400F84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400F84);
    // 0x02400F88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400F88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400FA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400F80);
        throw;
    } catch (...) {
        cpu.pc = 0x02400F80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400F80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_62(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_62_p, cpu, memory);
}
// case 63: lbzu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_63(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02400FC0: 0x8C740005
    cpu.pc = 0x02400FC0;
    nwii::runtime::ppc::lbzu(cpu, memory, 3, 20, 5);
    // 0x02400FC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400FC4);
    // 0x02400FC8: 0x48000019
    cpu.pc = 0x02400FC8;
    nwii::runtime::ppc::b(cpu, 0x02400FE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400FC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02400FC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_63(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400FC0: 0x8C740005
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400FC0}; nwii::runtime::ppc::nopc::lbzu(nwii_v, memory, 3, 20, 5); }
    // 0x02400FC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400FC4);
    // 0x02400FC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02400FC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02400FE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02400FC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400FC0;
        nwii::runtime::batch_fault(cpu, 0x02400FC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_63_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400FC0: 0x8C740005
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400FC0}; nwii::runtime::pin::ppc::nopc::lbzu(nwii_v, memory, 3, 20, 5); }
    // 0x02400FC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400FC4);
    // 0x02400FC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400FC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02400FE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400FC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02400FC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400FC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_63(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_63_p, cpu, memory);
}
// case 64: stb
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_64(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401000: 0x98740007
    cpu.pc = 0x02401000;
    nwii::runtime::ppc::stb(cpu, memory, 3, 20, 7);
    // 0x02401004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401004);
    // 0x02401008: 0x48000019
    cpu.pc = 0x02401008;
    nwii::runtime::ppc::b(cpu, 0x02401020, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401000);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401000);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_64(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401000: 0x98740007
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401000}; nwii::runtime::ppc::nopc::stb(nwii_v, memory, 3, 20, 7); }
    // 0x02401004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401004);
    // 0x02401008: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401008}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401020, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401000);
        throw;
    } catch (...) {
        cpu.pc = 0x02401000;
        nwii::runtime::batch_fault(cpu, 0x02401000);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_64_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401000: 0x98740007
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401000}; nwii::runtime::pin::ppc::nopc::stb(nwii_v, memory, 3, 20, 7); }
    // 0x02401004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401004);
    // 0x02401008: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401008}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401020, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401000);
        throw;
    } catch (...) {
        cpu.pc = 0x02401000;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401000);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_64(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_64_p, cpu, memory);
}
// case 65: stbu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_65(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401040: 0x9C740009
    cpu.pc = 0x02401040;
    nwii::runtime::ppc::stbu(cpu, memory, 3, 20, 9);
    // 0x02401044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401044);
    // 0x02401048: 0x48000019
    cpu.pc = 0x02401048;
    nwii::runtime::ppc::b(cpu, 0x02401060, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401040);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401040);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_65(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401040: 0x9C740009
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401040}; nwii::runtime::ppc::nopc::stbu(nwii_v, memory, 3, 20, 9); }
    // 0x02401044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401044);
    // 0x02401048: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401048}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401060, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401040);
        throw;
    } catch (...) {
        cpu.pc = 0x02401040;
        nwii::runtime::batch_fault(cpu, 0x02401040);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_65_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401040: 0x9C740009
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401040}; nwii::runtime::pin::ppc::nopc::stbu(nwii_v, memory, 3, 20, 9); }
    // 0x02401044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401044);
    // 0x02401048: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401048}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401060, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401040);
        throw;
    } catch (...) {
        cpu.pc = 0x02401040;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401040);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_65(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_65_p, cpu, memory);
}
// case 66: stwu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_66(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401080: 0x9474FFF8
    cpu.pc = 0x02401080;
    nwii::runtime::ppc::stwu(cpu, memory, 3, 20, -8);
    // 0x02401084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401084);
    // 0x02401088: 0x48000019
    cpu.pc = 0x02401088;
    nwii::runtime::ppc::b(cpu, 0x024010A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401080);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401080);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_66(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401080: 0x9474FFF8
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401080}; nwii::runtime::ppc::nopc::stwu(nwii_v, memory, 3, 20, -8); }
    // 0x02401084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401084);
    // 0x02401088: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401088}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024010A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401080);
        throw;
    } catch (...) {
        cpu.pc = 0x02401080;
        nwii::runtime::batch_fault(cpu, 0x02401080);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_66_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401080: 0x9474FFF8
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401080}; nwii::runtime::pin::ppc::nopc::stwu(nwii_v, memory, 3, 20, -8); }
    // 0x02401084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401084);
    // 0x02401088: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401088}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024010A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401080);
        throw;
    } catch (...) {
        cpu.pc = 0x02401080;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401080);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_66(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_66_p, cpu, memory);
}
// case 67: lhz
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_67(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024010C0: 0xA0740002
    cpu.pc = 0x024010C0;
    nwii::runtime::ppc::lhz(cpu, memory, 3, 20, 2);
    // 0x024010C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024010C4);
    // 0x024010C8: 0x48000019
    cpu.pc = 0x024010C8;
    nwii::runtime::ppc::b(cpu, 0x024010E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024010C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024010C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_67(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024010C0: 0xA0740002
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024010C0}; nwii::runtime::ppc::nopc::lhz(nwii_v, memory, 3, 20, 2); }
    // 0x024010C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024010C4);
    // 0x024010C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024010C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024010E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024010C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024010C0;
        nwii::runtime::batch_fault(cpu, 0x024010C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_67_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024010C0: 0xA0740002
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024010C0}; nwii::runtime::pin::ppc::nopc::lhz(nwii_v, memory, 3, 20, 2); }
    // 0x024010C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024010C4);
    // 0x024010C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024010C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024010E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024010C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024010C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024010C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_67(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_67_p, cpu, memory);
}
// case 68: lhzu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_68(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401100: 0xA4740006
    cpu.pc = 0x02401100;
    nwii::runtime::ppc::lhzu(cpu, memory, 3, 20, 6);
    // 0x02401104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401104);
    // 0x02401108: 0x48000019
    cpu.pc = 0x02401108;
    nwii::runtime::ppc::b(cpu, 0x02401120, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401100);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401100);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_68(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401100: 0xA4740006
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401100}; nwii::runtime::ppc::nopc::lhzu(nwii_v, memory, 3, 20, 6); }
    // 0x02401104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401104);
    // 0x02401108: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401108}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401120, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401100);
        throw;
    } catch (...) {
        cpu.pc = 0x02401100;
        nwii::runtime::batch_fault(cpu, 0x02401100);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_68_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401100: 0xA4740006
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401100}; nwii::runtime::pin::ppc::nopc::lhzu(nwii_v, memory, 3, 20, 6); }
    // 0x02401104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401104);
    // 0x02401108: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401108}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401120, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401100);
        throw;
    } catch (...) {
        cpu.pc = 0x02401100;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401100);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_68(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_68_p, cpu, memory);
}
// case 69: lha
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_69(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401140: 0xA874000A
    cpu.pc = 0x02401140;
    nwii::runtime::ppc::lha(cpu, memory, 3, 20, 10);
    // 0x02401144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401144);
    // 0x02401148: 0x48000019
    cpu.pc = 0x02401148;
    nwii::runtime::ppc::b(cpu, 0x02401160, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401140);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401140);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_69(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401140: 0xA874000A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401140}; nwii::runtime::ppc::nopc::lha(nwii_v, memory, 3, 20, 10); }
    // 0x02401144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401144);
    // 0x02401148: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401148}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401160, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401140);
        throw;
    } catch (...) {
        cpu.pc = 0x02401140;
        nwii::runtime::batch_fault(cpu, 0x02401140);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_69_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401140: 0xA874000A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401140}; nwii::runtime::pin::ppc::nopc::lha(nwii_v, memory, 3, 20, 10); }
    // 0x02401144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401144);
    // 0x02401148: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401148}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401160, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401140);
        throw;
    } catch (...) {
        cpu.pc = 0x02401140;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401140);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_69(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_69_p, cpu, memory);
}
// case 70: lhau
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_70(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401180: 0xAC74000E
    cpu.pc = 0x02401180;
    nwii::runtime::ppc::lhau(cpu, memory, 3, 20, 14);
    // 0x02401184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401184);
    // 0x02401188: 0x48000019
    cpu.pc = 0x02401188;
    nwii::runtime::ppc::b(cpu, 0x024011A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401180);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401180);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_70(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401180: 0xAC74000E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401180}; nwii::runtime::ppc::nopc::lhau(nwii_v, memory, 3, 20, 14); }
    // 0x02401184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401184);
    // 0x02401188: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401188}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024011A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401180);
        throw;
    } catch (...) {
        cpu.pc = 0x02401180;
        nwii::runtime::batch_fault(cpu, 0x02401180);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_70_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401180: 0xAC74000E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401180}; nwii::runtime::pin::ppc::nopc::lhau(nwii_v, memory, 3, 20, 14); }
    // 0x02401184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401184);
    // 0x02401188: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401188}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024011A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401180);
        throw;
    } catch (...) {
        cpu.pc = 0x02401180;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401180);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_70(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_70_p, cpu, memory);
}
// case 71: sth
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_71(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024011C0: 0xB0740012
    cpu.pc = 0x024011C0;
    nwii::runtime::ppc::sth(cpu, memory, 3, 20, 18);
    // 0x024011C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024011C4);
    // 0x024011C8: 0x48000019
    cpu.pc = 0x024011C8;
    nwii::runtime::ppc::b(cpu, 0x024011E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024011C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024011C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_71(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024011C0: 0xB0740012
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024011C0}; nwii::runtime::ppc::nopc::sth(nwii_v, memory, 3, 20, 18); }
    // 0x024011C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024011C4);
    // 0x024011C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024011C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024011E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024011C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024011C0;
        nwii::runtime::batch_fault(cpu, 0x024011C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_71_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024011C0: 0xB0740012
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024011C0}; nwii::runtime::pin::ppc::nopc::sth(nwii_v, memory, 3, 20, 18); }
    // 0x024011C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024011C4);
    // 0x024011C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024011C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024011E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024011C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024011C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024011C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_71(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_71_p, cpu, memory);
}
// case 72: sthu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_72(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401200: 0xB4740016
    cpu.pc = 0x02401200;
    nwii::runtime::ppc::sthu(cpu, memory, 3, 20, 22);
    // 0x02401204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401204);
    // 0x02401208: 0x48000019
    cpu.pc = 0x02401208;
    nwii::runtime::ppc::b(cpu, 0x02401220, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401200);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401200);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_72(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401200: 0xB4740016
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401200}; nwii::runtime::ppc::nopc::sthu(nwii_v, memory, 3, 20, 22); }
    // 0x02401204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401204);
    // 0x02401208: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401208}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401220, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401200);
        throw;
    } catch (...) {
        cpu.pc = 0x02401200;
        nwii::runtime::batch_fault(cpu, 0x02401200);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_72_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401200: 0xB4740016
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401200}; nwii::runtime::pin::ppc::nopc::sthu(nwii_v, memory, 3, 20, 22); }
    // 0x02401204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401204);
    // 0x02401208: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401208}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401220, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401200);
        throw;
    } catch (...) {
        cpu.pc = 0x02401200;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401200);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_72(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_72_p, cpu, memory);
}
// case 73: lmw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_73(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401240: 0xBB940010
    cpu.pc = 0x02401240;
    nwii::runtime::ppc::lmw(cpu, memory, 28, 20, 16);
    // 0x02401244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401244);
    // 0x02401248: 0x48000019
    cpu.pc = 0x02401248;
    nwii::runtime::ppc::b(cpu, 0x02401260, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401240);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401240);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_73(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401240: 0xBB940010
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401240}; nwii::runtime::ppc::nopc::lmw(nwii_v, memory, 28, 20, 16); }
    // 0x02401244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401244);
    // 0x02401248: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401248}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401260, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401240);
        throw;
    } catch (...) {
        cpu.pc = 0x02401240;
        nwii::runtime::batch_fault(cpu, 0x02401240);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_73_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401240: 0xBB940010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        cpu.gpr[28] = memory.read32(nwii_ea + 0u, 0x02401240);
        cpu.gpr[29] = memory.read32(nwii_ea + 4u, 0x02401240);
        cpu.gpr[30] = memory.read32(nwii_ea + 8u, 0x02401240);
        cpu.gpr[31] = memory.read32(nwii_ea + 12u, 0x02401240);
    }
    // 0x02401244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401244);
    // 0x02401248: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401248}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401260, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401240);
        throw;
    } catch (...) {
        cpu.pc = 0x02401240;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401240);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_73(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_73_p, cpu, memory);
}
// case 74: stmw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_74(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401280: 0xBF740020
    cpu.pc = 0x02401280;
    nwii::runtime::ppc::stmw(cpu, memory, 27, 20, 32);
    // 0x02401284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401284);
    // 0x02401288: 0x48000019
    cpu.pc = 0x02401288;
    nwii::runtime::ppc::b(cpu, 0x024012A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401280);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401280);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_74(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401280: 0xBF740020
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401280}; nwii::runtime::ppc::nopc::stmw(nwii_v, memory, 27, 20, 32); }
    // 0x02401284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401284);
    // 0x02401288: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401288}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024012A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401280);
        throw;
    } catch (...) {
        cpu.pc = 0x02401280;
        nwii::runtime::batch_fault(cpu, 0x02401280);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_74_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401280: 0xBF740020
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(32);
        memory.write32(nwii_ea + 0u, cpu.gpr[27], 0x02401280);
        memory.write32(nwii_ea + 4u, cpu.gpr[28], 0x02401280);
        memory.write32(nwii_ea + 8u, cpu.gpr[29], 0x02401280);
        memory.write32(nwii_ea + 12u, cpu.gpr[30], 0x02401280);
        memory.write32(nwii_ea + 16u, cpu.gpr[31], 0x02401280);
    }
    // 0x02401284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401284);
    // 0x02401288: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401288}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024012A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401280);
        throw;
    } catch (...) {
        cpu.pc = 0x02401280;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401280);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_74(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_74_p, cpu, memory);
}
// case 75: lfs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_75(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024012C0: 0xC0340004
    cpu.pc = 0x024012C0;
    nwii::runtime::ppc::lfs(cpu, memory, 1, 20, 4);
    // 0x024012C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024012C4);
    // 0x024012C8: 0x48000019
    cpu.pc = 0x024012C8;
    nwii::runtime::ppc::b(cpu, 0x024012E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024012C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024012C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_75(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024012C0: 0xC0340004
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024012C0}; nwii::runtime::ppc::nopc::lfs(nwii_v, memory, 1, 20, 4); }
    // 0x024012C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024012C4);
    // 0x024012C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024012C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024012E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024012C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024012C0;
        nwii::runtime::batch_fault(cpu, 0x024012C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_75_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024012C0: 0xC0340004
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024012C0}; nwii::runtime::pin::ppc::nopc::lfs(nwii_v, memory, 1, 20, 4); }
    // 0x024012C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024012C4);
    // 0x024012C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024012C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024012E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024012C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024012C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024012C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_75(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_75_p, cpu, memory);
}
// case 76: lfsu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_76(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401300: 0xC4340008
    cpu.pc = 0x02401300;
    nwii::runtime::ppc::lfsu(cpu, memory, 1, 20, 8);
    // 0x02401304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401304);
    // 0x02401308: 0x48000019
    cpu.pc = 0x02401308;
    nwii::runtime::ppc::b(cpu, 0x02401320, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401300);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401300);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_76(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401300: 0xC4340008
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401300}; nwii::runtime::ppc::nopc::lfsu(nwii_v, memory, 1, 20, 8); }
    // 0x02401304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401304);
    // 0x02401308: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401308}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401320, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401300);
        throw;
    } catch (...) {
        cpu.pc = 0x02401300;
        nwii::runtime::batch_fault(cpu, 0x02401300);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_76_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401300: 0xC4340008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401300}; nwii::runtime::pin::ppc::nopc::lfsu(nwii_v, memory, 1, 20, 8); }
    // 0x02401304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401304);
    // 0x02401308: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401308}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401320, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401300);
        throw;
    } catch (...) {
        cpu.pc = 0x02401300;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401300);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_76(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_76_p, cpu, memory);
}
// case 77: lfd
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_77(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401340: 0xC8340010
    cpu.pc = 0x02401340;
    nwii::runtime::ppc::lfd(cpu, memory, 1, 20, 16);
    // 0x02401344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401344);
    // 0x02401348: 0x48000019
    cpu.pc = 0x02401348;
    nwii::runtime::ppc::b(cpu, 0x02401360, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401340);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401340);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_77(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401340: 0xC8340010
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401340}; nwii::runtime::ppc::nopc::lfd(nwii_v, memory, 1, 20, 16); }
    // 0x02401344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401344);
    // 0x02401348: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401348}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401360, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401340);
        throw;
    } catch (...) {
        cpu.pc = 0x02401340;
        nwii::runtime::batch_fault(cpu, 0x02401340);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_77_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401340: 0xC8340010
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401340}; nwii::runtime::pin::ppc::nopc::lfd(nwii_v, memory, 1, 20, 16); }
    // 0x02401344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401344);
    // 0x02401348: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401348}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401360, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401340);
        throw;
    } catch (...) {
        cpu.pc = 0x02401340;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401340);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_77(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_77_p, cpu, memory);
}
// case 78: lfdu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_78(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401380: 0xCC340018
    cpu.pc = 0x02401380;
    nwii::runtime::ppc::lfdu(cpu, memory, 1, 20, 24);
    // 0x02401384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401384);
    // 0x02401388: 0x48000019
    cpu.pc = 0x02401388;
    nwii::runtime::ppc::b(cpu, 0x024013A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401380);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401380);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_78(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401380: 0xCC340018
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401380}; nwii::runtime::ppc::nopc::lfdu(nwii_v, memory, 1, 20, 24); }
    // 0x02401384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401384);
    // 0x02401388: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401388}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024013A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401380);
        throw;
    } catch (...) {
        cpu.pc = 0x02401380;
        nwii::runtime::batch_fault(cpu, 0x02401380);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_78_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401380: 0xCC340018
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401380}; nwii::runtime::pin::ppc::nopc::lfdu(nwii_v, memory, 1, 20, 24); }
    // 0x02401384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401384);
    // 0x02401388: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401388}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024013A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401380);
        throw;
    } catch (...) {
        cpu.pc = 0x02401380;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401380);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_78(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_78_p, cpu, memory);
}
// case 79: stfs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_79(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024013C0: 0xD0540004
    cpu.pc = 0x024013C0;
    nwii::runtime::ppc::stfs(cpu, memory, 2, 20, 4);
    // 0x024013C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024013C4);
    // 0x024013C8: 0x48000019
    cpu.pc = 0x024013C8;
    nwii::runtime::ppc::b(cpu, 0x024013E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024013C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024013C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_79(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024013C0: 0xD0540004
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024013C0}; nwii::runtime::ppc::nopc::stfs(nwii_v, memory, 2, 20, 4); }
    // 0x024013C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024013C4);
    // 0x024013C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024013C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024013E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024013C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024013C0;
        nwii::runtime::batch_fault(cpu, 0x024013C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_79_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024013C0: 0xD0540004
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024013C0}; nwii::runtime::pin::ppc::nopc::stfs(nwii_v, memory, 2, 20, 4); }
    // 0x024013C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024013C4);
    // 0x024013C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024013C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024013E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024013C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024013C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024013C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_79(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_79_p, cpu, memory);
}
// case 80: stfsu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_80(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401400: 0xD454000C
    cpu.pc = 0x02401400;
    nwii::runtime::ppc::stfsu(cpu, memory, 2, 20, 12);
    // 0x02401404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401404);
    // 0x02401408: 0x48000019
    cpu.pc = 0x02401408;
    nwii::runtime::ppc::b(cpu, 0x02401420, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401400);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401400);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_80(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401400: 0xD454000C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401400}; nwii::runtime::ppc::nopc::stfsu(nwii_v, memory, 2, 20, 12); }
    // 0x02401404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401404);
    // 0x02401408: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401408}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401420, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401400);
        throw;
    } catch (...) {
        cpu.pc = 0x02401400;
        nwii::runtime::batch_fault(cpu, 0x02401400);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_80_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401400: 0xD454000C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401400}; nwii::runtime::pin::ppc::nopc::stfsu(nwii_v, memory, 2, 20, 12); }
    // 0x02401404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401404);
    // 0x02401408: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401408}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401420, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401400);
        throw;
    } catch (...) {
        cpu.pc = 0x02401400;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401400);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_80(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_80_p, cpu, memory);
}
// case 81: stfd
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_81(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401440: 0xD8540010
    cpu.pc = 0x02401440;
    nwii::runtime::ppc::stfd(cpu, memory, 2, 20, 16);
    // 0x02401444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401444);
    // 0x02401448: 0x48000019
    cpu.pc = 0x02401448;
    nwii::runtime::ppc::b(cpu, 0x02401460, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401440);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401440);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_81(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401440: 0xD8540010
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401440}; nwii::runtime::ppc::nopc::stfd(nwii_v, memory, 2, 20, 16); }
    // 0x02401444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401444);
    // 0x02401448: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401448}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401460, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401440);
        throw;
    } catch (...) {
        cpu.pc = 0x02401440;
        nwii::runtime::batch_fault(cpu, 0x02401440);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_81_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401440: 0xD8540010
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401440}; nwii::runtime::pin::ppc::nopc::stfd(nwii_v, memory, 2, 20, 16); }
    // 0x02401444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401444);
    // 0x02401448: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401448}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401460, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401440);
        throw;
    } catch (...) {
        cpu.pc = 0x02401440;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401440);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_81(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_81_p, cpu, memory);
}
// case 82: stfdu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_82(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401480: 0xDC540020
    cpu.pc = 0x02401480;
    nwii::runtime::ppc::stfdu(cpu, memory, 2, 20, 32);
    // 0x02401484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401484);
    // 0x02401488: 0x48000019
    cpu.pc = 0x02401488;
    nwii::runtime::ppc::b(cpu, 0x024014A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401480);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401480);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_82(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401480: 0xDC540020
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401480}; nwii::runtime::ppc::nopc::stfdu(nwii_v, memory, 2, 20, 32); }
    // 0x02401484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401484);
    // 0x02401488: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401488}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024014A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401480);
        throw;
    } catch (...) {
        cpu.pc = 0x02401480;
        nwii::runtime::batch_fault(cpu, 0x02401480);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_82_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401480: 0xDC540020
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401480}; nwii::runtime::pin::ppc::nopc::stfdu(nwii_v, memory, 2, 20, 32); }
    // 0x02401484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401484);
    // 0x02401488: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401488}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024014A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401480);
        throw;
    } catch (...) {
        cpu.pc = 0x02401480;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401480);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_82(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_82_p, cpu, memory);
}
// case 83: lwzx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_83(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024014C0: 0x7C74A82E
    cpu.pc = 0x024014C0;
    nwii::runtime::ppc::lwzx(cpu, memory, 3, 20, 21);
    // 0x024014C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024014C4);
    // 0x024014C8: 0x48000019
    cpu.pc = 0x024014C8;
    nwii::runtime::ppc::b(cpu, 0x024014E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024014C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024014C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_83(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024014C0: 0x7C74A82E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024014C0}; nwii::runtime::ppc::nopc::lwzx(nwii_v, memory, 3, 20, 21); }
    // 0x024014C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024014C4);
    // 0x024014C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024014C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024014E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024014C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024014C0;
        nwii::runtime::batch_fault(cpu, 0x024014C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_83_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024014C0: 0x7C74A82E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024014C0}; nwii::runtime::pin::ppc::nopc::lwzx(nwii_v, memory, 3, 20, 21); }
    // 0x024014C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024014C4);
    // 0x024014C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024014C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024014E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024014C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024014C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024014C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_83(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_83_p, cpu, memory);
}
// case 84: lwzux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_84(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401500: 0x7C74A86E
    cpu.pc = 0x02401500;
    nwii::runtime::ppc::lwzux(cpu, memory, 3, 20, 21);
    // 0x02401504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401504);
    // 0x02401508: 0x48000019
    cpu.pc = 0x02401508;
    nwii::runtime::ppc::b(cpu, 0x02401520, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401500);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401500);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_84(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401500: 0x7C74A86E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401500}; nwii::runtime::ppc::nopc::lwzux(nwii_v, memory, 3, 20, 21); }
    // 0x02401504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401504);
    // 0x02401508: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401508}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401520, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401500);
        throw;
    } catch (...) {
        cpu.pc = 0x02401500;
        nwii::runtime::batch_fault(cpu, 0x02401500);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_84_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401500: 0x7C74A86E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401500}; nwii::runtime::pin::ppc::nopc::lwzux(nwii_v, memory, 3, 20, 21); }
    // 0x02401504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401504);
    // 0x02401508: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401508}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401520, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401500);
        throw;
    } catch (...) {
        cpu.pc = 0x02401500;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401500);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_84(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_84_p, cpu, memory);
}
// case 85: lwbrx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_85(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401540: 0x7C74AC2C
    cpu.pc = 0x02401540;
    nwii::runtime::ppc::lwbrx(cpu, memory, 3, 20, 21);
    // 0x02401544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401544);
    // 0x02401548: 0x48000019
    cpu.pc = 0x02401548;
    nwii::runtime::ppc::b(cpu, 0x02401560, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401540);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401540);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_85(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401540: 0x7C74AC2C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401540}; nwii::runtime::ppc::nopc::lwbrx(nwii_v, memory, 3, 20, 21); }
    // 0x02401544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401544);
    // 0x02401548: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401548}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401560, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401540);
        throw;
    } catch (...) {
        cpu.pc = 0x02401540;
        nwii::runtime::batch_fault(cpu, 0x02401540);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_85_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401540: 0x7C74AC2C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401540}; nwii::runtime::pin::ppc::nopc::lwbrx(nwii_v, memory, 3, 20, 21); }
    // 0x02401544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401544);
    // 0x02401548: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401548}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401560, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401540);
        throw;
    } catch (...) {
        cpu.pc = 0x02401540;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401540);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_85(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_85_p, cpu, memory);
}
// case 86: lbzx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_86(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401580: 0x7C74A8AE
    cpu.pc = 0x02401580;
    nwii::runtime::ppc::lbzx(cpu, memory, 3, 20, 21);
    // 0x02401584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401584);
    // 0x02401588: 0x48000019
    cpu.pc = 0x02401588;
    nwii::runtime::ppc::b(cpu, 0x024015A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401580);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401580);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_86(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401580: 0x7C74A8AE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401580}; nwii::runtime::ppc::nopc::lbzx(nwii_v, memory, 3, 20, 21); }
    // 0x02401584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401584);
    // 0x02401588: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401588}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024015A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401580);
        throw;
    } catch (...) {
        cpu.pc = 0x02401580;
        nwii::runtime::batch_fault(cpu, 0x02401580);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_86_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401580: 0x7C74A8AE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401580}; nwii::runtime::pin::ppc::nopc::lbzx(nwii_v, memory, 3, 20, 21); }
    // 0x02401584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401584);
    // 0x02401588: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401588}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024015A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401580);
        throw;
    } catch (...) {
        cpu.pc = 0x02401580;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401580);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_86(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_86_p, cpu, memory);
}
// case 87: lbzux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_87(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024015C0: 0x7C74A8EE
    cpu.pc = 0x024015C0;
    nwii::runtime::ppc::lbzux(cpu, memory, 3, 20, 21);
    // 0x024015C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024015C4);
    // 0x024015C8: 0x48000019
    cpu.pc = 0x024015C8;
    nwii::runtime::ppc::b(cpu, 0x024015E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024015C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024015C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_87(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024015C0: 0x7C74A8EE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024015C0}; nwii::runtime::ppc::nopc::lbzux(nwii_v, memory, 3, 20, 21); }
    // 0x024015C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024015C4);
    // 0x024015C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024015C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024015E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024015C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024015C0;
        nwii::runtime::batch_fault(cpu, 0x024015C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_87_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024015C0: 0x7C74A8EE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024015C0}; nwii::runtime::pin::ppc::nopc::lbzux(nwii_v, memory, 3, 20, 21); }
    // 0x024015C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024015C4);
    // 0x024015C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024015C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024015E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024015C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024015C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024015C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_87(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_87_p, cpu, memory);
}
// case 88: lhzx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_88(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401600: 0x7C74AA2E
    cpu.pc = 0x02401600;
    nwii::runtime::ppc::lhzx(cpu, memory, 3, 20, 21);
    // 0x02401604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401604);
    // 0x02401608: 0x48000019
    cpu.pc = 0x02401608;
    nwii::runtime::ppc::b(cpu, 0x02401620, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401600);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401600);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_88(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401600: 0x7C74AA2E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401600}; nwii::runtime::ppc::nopc::lhzx(nwii_v, memory, 3, 20, 21); }
    // 0x02401604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401604);
    // 0x02401608: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401608}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401620, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401600);
        throw;
    } catch (...) {
        cpu.pc = 0x02401600;
        nwii::runtime::batch_fault(cpu, 0x02401600);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_88_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401600: 0x7C74AA2E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401600}; nwii::runtime::pin::ppc::nopc::lhzx(nwii_v, memory, 3, 20, 21); }
    // 0x02401604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401604);
    // 0x02401608: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401608}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401620, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401600);
        throw;
    } catch (...) {
        cpu.pc = 0x02401600;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401600);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_88(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_88_p, cpu, memory);
}
// case 89: lhzux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_89(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401640: 0x7C74AA6E
    cpu.pc = 0x02401640;
    nwii::runtime::ppc::lhzux(cpu, memory, 3, 20, 21);
    // 0x02401644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401644);
    // 0x02401648: 0x48000019
    cpu.pc = 0x02401648;
    nwii::runtime::ppc::b(cpu, 0x02401660, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401640);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401640);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_89(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401640: 0x7C74AA6E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401640}; nwii::runtime::ppc::nopc::lhzux(nwii_v, memory, 3, 20, 21); }
    // 0x02401644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401644);
    // 0x02401648: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401648}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401660, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401640);
        throw;
    } catch (...) {
        cpu.pc = 0x02401640;
        nwii::runtime::batch_fault(cpu, 0x02401640);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_89_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401640: 0x7C74AA6E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401640}; nwii::runtime::pin::ppc::nopc::lhzux(nwii_v, memory, 3, 20, 21); }
    // 0x02401644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401644);
    // 0x02401648: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401648}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401660, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401640);
        throw;
    } catch (...) {
        cpu.pc = 0x02401640;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401640);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_89(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_89_p, cpu, memory);
}
// case 90: lhax
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_90(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401680: 0x7C74AAAE
    cpu.pc = 0x02401680;
    nwii::runtime::ppc::lhax(cpu, memory, 3, 20, 21);
    // 0x02401684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401684);
    // 0x02401688: 0x48000019
    cpu.pc = 0x02401688;
    nwii::runtime::ppc::b(cpu, 0x024016A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401680);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401680);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_90(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401680: 0x7C74AAAE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401680}; nwii::runtime::ppc::nopc::lhax(nwii_v, memory, 3, 20, 21); }
    // 0x02401684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401684);
    // 0x02401688: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401688}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024016A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401680);
        throw;
    } catch (...) {
        cpu.pc = 0x02401680;
        nwii::runtime::batch_fault(cpu, 0x02401680);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_90_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401680: 0x7C74AAAE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401680}; nwii::runtime::pin::ppc::nopc::lhax(nwii_v, memory, 3, 20, 21); }
    // 0x02401684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401684);
    // 0x02401688: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401688}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024016A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401680);
        throw;
    } catch (...) {
        cpu.pc = 0x02401680;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401680);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_90(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_90_p, cpu, memory);
}
// case 91: lhaux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_91(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024016C0: 0x7C74AAEE
    cpu.pc = 0x024016C0;
    nwii::runtime::ppc::lhaux(cpu, memory, 3, 20, 21);
    // 0x024016C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024016C4);
    // 0x024016C8: 0x48000019
    cpu.pc = 0x024016C8;
    nwii::runtime::ppc::b(cpu, 0x024016E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024016C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024016C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_91(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024016C0: 0x7C74AAEE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024016C0}; nwii::runtime::ppc::nopc::lhaux(nwii_v, memory, 3, 20, 21); }
    // 0x024016C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024016C4);
    // 0x024016C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024016C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024016E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024016C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024016C0;
        nwii::runtime::batch_fault(cpu, 0x024016C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_91_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024016C0: 0x7C74AAEE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024016C0}; nwii::runtime::pin::ppc::nopc::lhaux(nwii_v, memory, 3, 20, 21); }
    // 0x024016C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024016C4);
    // 0x024016C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024016C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024016E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024016C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024016C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024016C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_91(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_91_p, cpu, memory);
}
// case 92: stwx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_92(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401700: 0x7C74A92E
    cpu.pc = 0x02401700;
    nwii::runtime::ppc::stwx(cpu, memory, 3, 20, 21);
    // 0x02401704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401704);
    // 0x02401708: 0x48000019
    cpu.pc = 0x02401708;
    nwii::runtime::ppc::b(cpu, 0x02401720, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401700);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401700);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_92(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401700: 0x7C74A92E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401700}; nwii::runtime::ppc::nopc::stwx(nwii_v, memory, 3, 20, 21); }
    // 0x02401704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401704);
    // 0x02401708: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401708}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401720, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401700);
        throw;
    } catch (...) {
        cpu.pc = 0x02401700;
        nwii::runtime::batch_fault(cpu, 0x02401700);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_92_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401700: 0x7C74A92E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401700}; nwii::runtime::pin::ppc::nopc::stwx(nwii_v, memory, 3, 20, 21); }
    // 0x02401704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401704);
    // 0x02401708: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401708}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401720, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401700);
        throw;
    } catch (...) {
        cpu.pc = 0x02401700;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401700);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_92(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_92_p, cpu, memory);
}
// case 93: stwux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_93(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401740: 0x7C74A96E
    cpu.pc = 0x02401740;
    nwii::runtime::ppc::stwux(cpu, memory, 3, 20, 21);
    // 0x02401744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401744);
    // 0x02401748: 0x48000019
    cpu.pc = 0x02401748;
    nwii::runtime::ppc::b(cpu, 0x02401760, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401740);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401740);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_93(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401740: 0x7C74A96E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401740}; nwii::runtime::ppc::nopc::stwux(nwii_v, memory, 3, 20, 21); }
    // 0x02401744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401744);
    // 0x02401748: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401748}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401760, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401740);
        throw;
    } catch (...) {
        cpu.pc = 0x02401740;
        nwii::runtime::batch_fault(cpu, 0x02401740);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_93_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401740: 0x7C74A96E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401740}; nwii::runtime::pin::ppc::nopc::stwux(nwii_v, memory, 3, 20, 21); }
    // 0x02401744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401744);
    // 0x02401748: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401748}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401760, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401740);
        throw;
    } catch (...) {
        cpu.pc = 0x02401740;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401740);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_93(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_93_p, cpu, memory);
}
// case 94: stwbrx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_94(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401780: 0x7C74AD2C
    cpu.pc = 0x02401780;
    nwii::runtime::ppc::stwbrx(cpu, memory, 3, 20, 21);
    // 0x02401784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401784);
    // 0x02401788: 0x48000019
    cpu.pc = 0x02401788;
    nwii::runtime::ppc::b(cpu, 0x024017A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401780);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401780);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_94(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401780: 0x7C74AD2C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401780}; nwii::runtime::ppc::nopc::stwbrx(nwii_v, memory, 3, 20, 21); }
    // 0x02401784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401784);
    // 0x02401788: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401788}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024017A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401780);
        throw;
    } catch (...) {
        cpu.pc = 0x02401780;
        nwii::runtime::batch_fault(cpu, 0x02401780);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_94_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401780: 0x7C74AD2C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401780}; nwii::runtime::pin::ppc::nopc::stwbrx(nwii_v, memory, 3, 20, 21); }
    // 0x02401784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401784);
    // 0x02401788: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401788}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024017A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401780);
        throw;
    } catch (...) {
        cpu.pc = 0x02401780;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401780);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_94(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_94_p, cpu, memory);
}
// case 95: stbx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_95(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024017C0: 0x7C74A9AE
    cpu.pc = 0x024017C0;
    nwii::runtime::ppc::stbx(cpu, memory, 3, 20, 21);
    // 0x024017C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024017C4);
    // 0x024017C8: 0x48000019
    cpu.pc = 0x024017C8;
    nwii::runtime::ppc::b(cpu, 0x024017E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024017C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024017C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_95(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024017C0: 0x7C74A9AE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024017C0}; nwii::runtime::ppc::nopc::stbx(nwii_v, memory, 3, 20, 21); }
    // 0x024017C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024017C4);
    // 0x024017C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024017C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024017E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024017C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024017C0;
        nwii::runtime::batch_fault(cpu, 0x024017C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_95_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024017C0: 0x7C74A9AE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024017C0}; nwii::runtime::pin::ppc::nopc::stbx(nwii_v, memory, 3, 20, 21); }
    // 0x024017C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024017C4);
    // 0x024017C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024017C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024017E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024017C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024017C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024017C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_95(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_95_p, cpu, memory);
}
// case 96: stbux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_96(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401800: 0x7C74A9EE
    cpu.pc = 0x02401800;
    nwii::runtime::ppc::stbux(cpu, memory, 3, 20, 21);
    // 0x02401804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401804);
    // 0x02401808: 0x48000019
    cpu.pc = 0x02401808;
    nwii::runtime::ppc::b(cpu, 0x02401820, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401800);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401800);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_96(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401800: 0x7C74A9EE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401800}; nwii::runtime::ppc::nopc::stbux(nwii_v, memory, 3, 20, 21); }
    // 0x02401804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401804);
    // 0x02401808: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401808}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401820, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401800);
        throw;
    } catch (...) {
        cpu.pc = 0x02401800;
        nwii::runtime::batch_fault(cpu, 0x02401800);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_96_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401800: 0x7C74A9EE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401800}; nwii::runtime::pin::ppc::nopc::stbux(nwii_v, memory, 3, 20, 21); }
    // 0x02401804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401804);
    // 0x02401808: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401808}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401820, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401800);
        throw;
    } catch (...) {
        cpu.pc = 0x02401800;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401800);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_96(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_96_p, cpu, memory);
}
// case 97: sthx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_97(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401840: 0x7C74AB2E
    cpu.pc = 0x02401840;
    nwii::runtime::ppc::sthx(cpu, memory, 3, 20, 21);
    // 0x02401844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401844);
    // 0x02401848: 0x48000019
    cpu.pc = 0x02401848;
    nwii::runtime::ppc::b(cpu, 0x02401860, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401840);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401840);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_97(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401840: 0x7C74AB2E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401840}; nwii::runtime::ppc::nopc::sthx(nwii_v, memory, 3, 20, 21); }
    // 0x02401844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401844);
    // 0x02401848: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401848}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401860, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401840);
        throw;
    } catch (...) {
        cpu.pc = 0x02401840;
        nwii::runtime::batch_fault(cpu, 0x02401840);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_97_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401840: 0x7C74AB2E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401840}; nwii::runtime::pin::ppc::nopc::sthx(nwii_v, memory, 3, 20, 21); }
    // 0x02401844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401844);
    // 0x02401848: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401848}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401860, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401840);
        throw;
    } catch (...) {
        cpu.pc = 0x02401840;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401840);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_97(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_97_p, cpu, memory);
}
// case 98: sthux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_98(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401880: 0x7C74AB6E
    cpu.pc = 0x02401880;
    nwii::runtime::ppc::sthux(cpu, memory, 3, 20, 21);
    // 0x02401884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401884);
    // 0x02401888: 0x48000019
    cpu.pc = 0x02401888;
    nwii::runtime::ppc::b(cpu, 0x024018A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401880);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401880);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_98(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401880: 0x7C74AB6E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401880}; nwii::runtime::ppc::nopc::sthux(nwii_v, memory, 3, 20, 21); }
    // 0x02401884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401884);
    // 0x02401888: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401888}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024018A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401880);
        throw;
    } catch (...) {
        cpu.pc = 0x02401880;
        nwii::runtime::batch_fault(cpu, 0x02401880);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_98_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401880: 0x7C74AB6E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401880}; nwii::runtime::pin::ppc::nopc::sthux(nwii_v, memory, 3, 20, 21); }
    // 0x02401884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401884);
    // 0x02401888: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401888}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024018A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401880);
        throw;
    } catch (...) {
        cpu.pc = 0x02401880;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401880);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_98(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_98_p, cpu, memory);
}
// case 99: lhbrx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_99(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024018C0: 0x7C74AE2C
    cpu.gpr[3] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(cpu.gpr[20] + cpu.gpr[21], 0x024018C0)));
    // 0x024018C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024018C4);
    // 0x024018C8: 0x48000019
    cpu.pc = 0x024018C8;
    nwii::runtime::ppc::b(cpu, 0x024018E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024018C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024018C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_99(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024018C0: 0x7C74AE2C
    cpu.gpr[3] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(cpu.gpr[20] + cpu.gpr[21], 0x024018C0)));
    // 0x024018C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024018C4);
    // 0x024018C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024018C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024018E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024018C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024018C0;
        nwii::runtime::batch_fault(cpu, 0x024018C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_99_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024018C0: 0x7C74AE2C
    cpu.gpr[3] = static_cast<uint16_t>(__builtin_bswap16(memory.read16(cpu.gpr[20] + cpu.gpr[21], 0x024018C0)));
    // 0x024018C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024018C4);
    // 0x024018C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024018C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024018E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024018C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024018C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024018C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_99(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_99_p, cpu, memory);
}
// case 100: sthbrx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_100(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401900: 0x7C74AF2C
    memory.write16(cpu.gpr[20] + cpu.gpr[21], static_cast<uint16_t>(__builtin_bswap16(static_cast<uint16_t>(cpu.gpr[3]))), 0x02401900);
    // 0x02401904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401904);
    // 0x02401908: 0x48000019
    cpu.pc = 0x02401908;
    nwii::runtime::ppc::b(cpu, 0x02401920, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401900);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401900);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_100(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401900: 0x7C74AF2C
    memory.write16(cpu.gpr[20] + cpu.gpr[21], static_cast<uint16_t>(__builtin_bswap16(static_cast<uint16_t>(cpu.gpr[3]))), 0x02401900);
    // 0x02401904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401904);
    // 0x02401908: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401908}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401920, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401900);
        throw;
    } catch (...) {
        cpu.pc = 0x02401900;
        nwii::runtime::batch_fault(cpu, 0x02401900);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_100_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401900: 0x7C74AF2C
    memory.write16(cpu.gpr[20] + cpu.gpr[21], static_cast<uint16_t>(__builtin_bswap16(static_cast<uint16_t>(cpu.gpr[3]))), 0x02401900);
    // 0x02401904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401904);
    // 0x02401908: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401908}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401920, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401900);
        throw;
    } catch (...) {
        cpu.pc = 0x02401900;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401900);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_100(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_100_p, cpu, memory);
}
// case 101: dcbz
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_101(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401940: 0x7C14AFEC
    cpu.pc = 0x02401940;
    nwii::runtime::ppc::dcbz(cpu, memory, 20, 21);
    // 0x02401944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401944);
    // 0x02401948: 0x48000019
    cpu.pc = 0x02401948;
    nwii::runtime::ppc::b(cpu, 0x02401960, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401940);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401940);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_101(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401940: 0x7C14AFEC
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401940}; nwii::runtime::ppc::nopc::dcbz(nwii_v, memory, 20, 21); }
    // 0x02401944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401944);
    // 0x02401948: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401948}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401960, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401940);
        throw;
    } catch (...) {
        cpu.pc = 0x02401940;
        nwii::runtime::batch_fault(cpu, 0x02401940);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_101_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401940: 0x7C14AFEC
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401940}; nwii::runtime::pin::ppc::nopc::dcbz(nwii_v, memory, 20, 21); }
    // 0x02401944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401944);
    // 0x02401948: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401948}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401960, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401940);
        throw;
    } catch (...) {
        cpu.pc = 0x02401940;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401940);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_101(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_101_p, cpu, memory);
}
// case 102: lswi
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_102(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401980: 0x7CB43CAA
    cpu.pc = 0x02401980;
    nwii::runtime::ppc::lswi(cpu, memory, 5, 20, 7);
    // 0x02401984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401984);
    // 0x02401988: 0x48000019
    cpu.pc = 0x02401988;
    nwii::runtime::ppc::b(cpu, 0x024019A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401980);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401980);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_102(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401980: 0x7CB43CAA
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401980}; nwii::runtime::ppc::nopc::lswi(nwii_v, memory, 5, 20, 7); }
    // 0x02401984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401984);
    // 0x02401988: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401988}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024019A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401980);
        throw;
    } catch (...) {
        cpu.pc = 0x02401980;
        nwii::runtime::batch_fault(cpu, 0x02401980);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_102_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401980: 0x7CB43CAA
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401980}; nwii::runtime::ppc::nopc::lswi(nwii_v, memory, 5, 20, 7); }
    // 0x02401984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401984);
    // 0x02401988: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401988}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024019A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401980);
        throw;
    } catch (...) {
        cpu.pc = 0x02401980;
        nwii::runtime::batch_fault(cpu, 0x02401980);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}

extern "C" void pc2_pin_102(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_102_p, cpu, memory);
}
// case 103: stswi
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_103(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024019C0: 0x7CB435AA
    cpu.pc = 0x024019C0;
    nwii::runtime::ppc::stswi(cpu, memory, 5, 20, 6);
    // 0x024019C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024019C4);
    // 0x024019C8: 0x48000019
    cpu.pc = 0x024019C8;
    nwii::runtime::ppc::b(cpu, 0x024019E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024019C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024019C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_103(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024019C0: 0x7CB435AA
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024019C0}; nwii::runtime::ppc::nopc::stswi(nwii_v, memory, 5, 20, 6); }
    // 0x024019C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024019C4);
    // 0x024019C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024019C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024019E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024019C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024019C0;
        nwii::runtime::batch_fault(cpu, 0x024019C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_103_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024019C0: 0x7CB435AA
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024019C0}; nwii::runtime::ppc::nopc::stswi(nwii_v, memory, 5, 20, 6); }
    // 0x024019C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024019C4);
    // 0x024019C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024019C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024019E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024019C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024019C0;
        nwii::runtime::batch_fault(cpu, 0x024019C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}

extern "C" void pc2_pin_103(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_103_p, cpu, memory);
}
// case 104: stfiwx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_104(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401A00: 0x7C54AFAE
    cpu.pc = 0x02401A00;
    nwii::runtime::ppc::stfiwx(cpu, memory, 2, 20, 21);
    // 0x02401A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A04);
    // 0x02401A08: 0x48000019
    cpu.pc = 0x02401A08;
    nwii::runtime::ppc::b(cpu, 0x02401A20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401A00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401A00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_104(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401A00: 0x7C54AFAE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401A00}; nwii::runtime::ppc::nopc::stfiwx(nwii_v, memory, 2, 20, 21); }
    // 0x02401A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A04);
    // 0x02401A08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401A08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401A20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401A00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401A00;
        nwii::runtime::batch_fault(cpu, 0x02401A00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_104_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401A00: 0x7C54AFAE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401A00}; nwii::runtime::pin::ppc::nopc::stfiwx(nwii_v, memory, 2, 20, 21); }
    // 0x02401A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A04);
    // 0x02401A08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401A08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401A20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401A00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401A00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401A00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_104(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_104_p, cpu, memory);
}
// case 105: stfsx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_105(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401A40: 0x7C54AD2E
    cpu.pc = 0x02401A40;
    nwii::runtime::ppc::stfsx(cpu, memory, 2, 20, 21);
    // 0x02401A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A44);
    // 0x02401A48: 0x48000019
    cpu.pc = 0x02401A48;
    nwii::runtime::ppc::b(cpu, 0x02401A60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401A40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401A40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_105(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401A40: 0x7C54AD2E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401A40}; nwii::runtime::ppc::nopc::stfsx(nwii_v, memory, 2, 20, 21); }
    // 0x02401A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A44);
    // 0x02401A48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401A48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401A60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401A40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401A40;
        nwii::runtime::batch_fault(cpu, 0x02401A40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_105_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401A40: 0x7C54AD2E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401A40}; nwii::runtime::pin::ppc::nopc::stfsx(nwii_v, memory, 2, 20, 21); }
    // 0x02401A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A44);
    // 0x02401A48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401A48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401A60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401A40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401A40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401A40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_105(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_105_p, cpu, memory);
}
// case 106: stfsux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_106(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401A80: 0x7C54AD6E
    cpu.pc = 0x02401A80;
    nwii::runtime::ppc::stfsux(cpu, memory, 2, 20, 21);
    // 0x02401A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A84);
    // 0x02401A88: 0x48000019
    cpu.pc = 0x02401A88;
    nwii::runtime::ppc::b(cpu, 0x02401AA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401A80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401A80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_106(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401A80: 0x7C54AD6E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401A80}; nwii::runtime::ppc::nopc::stfsux(nwii_v, memory, 2, 20, 21); }
    // 0x02401A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A84);
    // 0x02401A88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401A88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401AA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401A80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401A80;
        nwii::runtime::batch_fault(cpu, 0x02401A80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_106_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401A80: 0x7C54AD6E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401A80}; nwii::runtime::pin::ppc::nopc::stfsux(nwii_v, memory, 2, 20, 21); }
    // 0x02401A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401A84);
    // 0x02401A88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401A88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401AA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401A80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401A80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401A80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_106(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_106_p, cpu, memory);
}
// case 107: lfsx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_107(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401AC0: 0x7C34AC2E
    cpu.pc = 0x02401AC0;
    nwii::runtime::ppc::lfsx(cpu, memory, 1, 20, 21);
    // 0x02401AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401AC4);
    // 0x02401AC8: 0x48000019
    cpu.pc = 0x02401AC8;
    nwii::runtime::ppc::b(cpu, 0x02401AE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401AC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401AC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_107(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401AC0: 0x7C34AC2E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401AC0}; nwii::runtime::ppc::nopc::lfsx(nwii_v, memory, 1, 20, 21); }
    // 0x02401AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401AC4);
    // 0x02401AC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401AC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401AE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401AC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401AC0;
        nwii::runtime::batch_fault(cpu, 0x02401AC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_107_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401AC0: 0x7C34AC2E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401AC0}; nwii::runtime::pin::ppc::nopc::lfsx(nwii_v, memory, 1, 20, 21); }
    // 0x02401AC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401AC4);
    // 0x02401AC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401AC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401AE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401AC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401AC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401AC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_107(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_107_p, cpu, memory);
}
// case 108: lfsux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_108(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401B00: 0x7C34AC6E
    cpu.pc = 0x02401B00;
    nwii::runtime::ppc::lfsux(cpu, memory, 1, 20, 21);
    // 0x02401B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B04);
    // 0x02401B08: 0x48000019
    cpu.pc = 0x02401B08;
    nwii::runtime::ppc::b(cpu, 0x02401B20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401B00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401B00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_108(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401B00: 0x7C34AC6E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401B00}; nwii::runtime::ppc::nopc::lfsux(nwii_v, memory, 1, 20, 21); }
    // 0x02401B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B04);
    // 0x02401B08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401B08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401B20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401B00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401B00;
        nwii::runtime::batch_fault(cpu, 0x02401B00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_108_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401B00: 0x7C34AC6E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401B00}; nwii::runtime::pin::ppc::nopc::lfsux(nwii_v, memory, 1, 20, 21); }
    // 0x02401B04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B04);
    // 0x02401B08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401B08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401B20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401B00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401B00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401B00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_108(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_108_p, cpu, memory);
}
// case 109: lfdx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_109(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401B40: 0x7C34ACAE
    cpu.pc = 0x02401B40;
    nwii::runtime::ppc::lfdx(cpu, memory, 1, 20, 21);
    // 0x02401B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B44);
    // 0x02401B48: 0x48000019
    cpu.pc = 0x02401B48;
    nwii::runtime::ppc::b(cpu, 0x02401B60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401B40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401B40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_109(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401B40: 0x7C34ACAE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401B40}; nwii::runtime::ppc::nopc::lfdx(nwii_v, memory, 1, 20, 21); }
    // 0x02401B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B44);
    // 0x02401B48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401B48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401B60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401B40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401B40;
        nwii::runtime::batch_fault(cpu, 0x02401B40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_109_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401B40: 0x7C34ACAE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401B40}; nwii::runtime::pin::ppc::nopc::lfdx(nwii_v, memory, 1, 20, 21); }
    // 0x02401B44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B44);
    // 0x02401B48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401B48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401B60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401B40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401B40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401B40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_109(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_109_p, cpu, memory);
}
// case 110: lfdux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_110(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401B80: 0x7C34ACEE
    cpu.pc = 0x02401B80;
    nwii::runtime::ppc::lfdux(cpu, memory, 1, 20, 21);
    // 0x02401B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B84);
    // 0x02401B88: 0x48000019
    cpu.pc = 0x02401B88;
    nwii::runtime::ppc::b(cpu, 0x02401BA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401B80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401B80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_110(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401B80: 0x7C34ACEE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401B80}; nwii::runtime::ppc::nopc::lfdux(nwii_v, memory, 1, 20, 21); }
    // 0x02401B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B84);
    // 0x02401B88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401B88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401BA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401B80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401B80;
        nwii::runtime::batch_fault(cpu, 0x02401B80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_110_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401B80: 0x7C34ACEE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401B80}; nwii::runtime::pin::ppc::nopc::lfdux(nwii_v, memory, 1, 20, 21); }
    // 0x02401B84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401B84);
    // 0x02401B88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401B88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401BA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401B80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401B80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401B80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_110(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_110_p, cpu, memory);
}
// case 111: stfdx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_111(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401BC0: 0x7C54ADAE
    cpu.pc = 0x02401BC0;
    nwii::runtime::ppc::stfdx(cpu, memory, 2, 20, 21);
    // 0x02401BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401BC4);
    // 0x02401BC8: 0x48000019
    cpu.pc = 0x02401BC8;
    nwii::runtime::ppc::b(cpu, 0x02401BE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401BC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401BC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_111(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401BC0: 0x7C54ADAE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401BC0}; nwii::runtime::ppc::nopc::stfdx(nwii_v, memory, 2, 20, 21); }
    // 0x02401BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401BC4);
    // 0x02401BC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401BC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401BE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401BC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401BC0;
        nwii::runtime::batch_fault(cpu, 0x02401BC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_111_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401BC0: 0x7C54ADAE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401BC0}; nwii::runtime::pin::ppc::nopc::stfdx(nwii_v, memory, 2, 20, 21); }
    // 0x02401BC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401BC4);
    // 0x02401BC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401BC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401BE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401BC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401BC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401BC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_111(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_111_p, cpu, memory);
}
// case 112: stfdux
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_112(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401C00: 0x7C54ADEE
    cpu.pc = 0x02401C00;
    nwii::runtime::ppc::stfdux(cpu, memory, 2, 20, 21);
    // 0x02401C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C04);
    // 0x02401C08: 0x48000019
    cpu.pc = 0x02401C08;
    nwii::runtime::ppc::b(cpu, 0x02401C20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401C00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401C00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_112(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401C00: 0x7C54ADEE
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401C00}; nwii::runtime::ppc::nopc::stfdux(nwii_v, memory, 2, 20, 21); }
    // 0x02401C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C04);
    // 0x02401C08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401C08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401C20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401C00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401C00;
        nwii::runtime::batch_fault(cpu, 0x02401C00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_112_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401C00: 0x7C54ADEE
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401C00}; nwii::runtime::pin::ppc::nopc::stfdux(nwii_v, memory, 2, 20, 21); }
    // 0x02401C04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C04);
    // 0x02401C08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401C08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401C20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401C00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401C00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401C00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_112(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_112_p, cpu, memory);
}
// case 113: fdivs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_113(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401C40: 0xEC221824
    cpu.pc = 0x02401C40;
    nwii::runtime::ppc::fdivs(cpu, 1, 2, 3);
    // 0x02401C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C44);
    // 0x02401C48: 0x48000019
    cpu.pc = 0x02401C48;
    nwii::runtime::ppc::b(cpu, 0x02401C60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401C40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401C40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_113(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401C40: 0xEC221824
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401C40}; nwii::runtime::ppc::nopc::fdivs(nwii_v, 1, 2, 3); }
    // 0x02401C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C44);
    // 0x02401C48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401C48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401C60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401C40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401C40;
        nwii::runtime::batch_fault(cpu, 0x02401C40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_113_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401C40: 0xEC221824
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401C40}; nwii::runtime::pin::ppc::nopc::fdivs(nwii_v, 1, 2, 3); }
    // 0x02401C44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C44);
    // 0x02401C48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401C48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401C60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401C40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401C40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401C40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_113(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_113_p, cpu, memory);
}
// case 114: fsubs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_114(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401C80: 0xEC221828
    cpu.pc = 0x02401C80;
    nwii::runtime::ppc::fsubs(cpu, 1, 2, 3);
    // 0x02401C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C84);
    // 0x02401C88: 0x48000019
    cpu.pc = 0x02401C88;
    nwii::runtime::ppc::b(cpu, 0x02401CA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401C80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401C80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_114(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401C80: 0xEC221828
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401C80}; nwii::runtime::ppc::nopc::fsubs(nwii_v, 1, 2, 3); }
    // 0x02401C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C84);
    // 0x02401C88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401C88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401CA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401C80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401C80;
        nwii::runtime::batch_fault(cpu, 0x02401C80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_114_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401C80: 0xEC221828
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401C80}; nwii::runtime::pin::ppc::nopc::fsubs(nwii_v, 1, 2, 3); }
    // 0x02401C84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401C84);
    // 0x02401C88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401C88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401CA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401C80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401C80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401C80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_114(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_114_p, cpu, memory);
}
// case 115: fadds
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_115(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401CC0: 0xEC22182A
    cpu.pc = 0x02401CC0;
    nwii::runtime::ppc::fadds(cpu, 1, 2, 3);
    // 0x02401CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401CC4);
    // 0x02401CC8: 0x48000019
    cpu.pc = 0x02401CC8;
    nwii::runtime::ppc::b(cpu, 0x02401CE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401CC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401CC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_115(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401CC0: 0xEC22182A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401CC0}; nwii::runtime::ppc::nopc::fadds(nwii_v, 1, 2, 3); }
    // 0x02401CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401CC4);
    // 0x02401CC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401CC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401CE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401CC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401CC0;
        nwii::runtime::batch_fault(cpu, 0x02401CC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_115_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401CC0: 0xEC22182A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401CC0}; nwii::runtime::pin::ppc::nopc::fadds(nwii_v, 1, 2, 3); }
    // 0x02401CC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401CC4);
    // 0x02401CC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401CC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401CE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401CC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401CC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401CC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_115(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_115_p, cpu, memory);
}
// case 116: fmuls
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_116(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401D00: 0xEC220132
    cpu.pc = 0x02401D00;
    nwii::runtime::ppc::fmuls(cpu, 1, 2, 4);
    // 0x02401D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D04);
    // 0x02401D08: 0x48000019
    cpu.pc = 0x02401D08;
    nwii::runtime::ppc::b(cpu, 0x02401D20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401D00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401D00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_116(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401D00: 0xEC220132
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401D00}; nwii::runtime::ppc::nopc::fmuls(nwii_v, 1, 2, 4); }
    // 0x02401D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D04);
    // 0x02401D08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401D08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401D20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401D00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401D00;
        nwii::runtime::batch_fault(cpu, 0x02401D00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_116_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401D00: 0xEC220132
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401D00}; nwii::runtime::pin::ppc::nopc::fmuls(nwii_v, 1, 2, 4); }
    // 0x02401D04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D04);
    // 0x02401D08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401D08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401D20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401D00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401D00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401D00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_116(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_116_p, cpu, memory);
}
// case 117: fmsubs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_117(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401D40: 0xEC221938
    cpu.pc = 0x02401D40;
    nwii::runtime::ppc::fmsubs(cpu, 1, 2, 3, 4);
    // 0x02401D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D44);
    // 0x02401D48: 0x48000019
    cpu.pc = 0x02401D48;
    nwii::runtime::ppc::b(cpu, 0x02401D60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401D40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401D40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_117(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401D40: 0xEC221938
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401D40}; nwii::runtime::ppc::nopc::fmsubs(nwii_v, 1, 2, 3, 4); }
    // 0x02401D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D44);
    // 0x02401D48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401D48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401D60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401D40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401D40;
        nwii::runtime::batch_fault(cpu, 0x02401D40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_117_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401D40: 0xEC221938
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401D40}; nwii::runtime::pin::ppc::nopc::fmsubs(nwii_v, 1, 2, 3, 4); }
    // 0x02401D44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D44);
    // 0x02401D48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401D48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401D60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401D40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401D40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401D40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_117(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_117_p, cpu, memory);
}
// case 118: fmadds
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_118(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401D80: 0xEC22193A
    cpu.pc = 0x02401D80;
    nwii::runtime::ppc::fmadds(cpu, 1, 2, 3, 4);
    // 0x02401D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D84);
    // 0x02401D88: 0x48000019
    cpu.pc = 0x02401D88;
    nwii::runtime::ppc::b(cpu, 0x02401DA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401D80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401D80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_118(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401D80: 0xEC22193A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401D80}; nwii::runtime::ppc::nopc::fmadds(nwii_v, 1, 2, 3, 4); }
    // 0x02401D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D84);
    // 0x02401D88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401D88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401DA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401D80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401D80;
        nwii::runtime::batch_fault(cpu, 0x02401D80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_118_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401D80: 0xEC22193A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401D80}; nwii::runtime::pin::ppc::nopc::fmadds(nwii_v, 1, 2, 3, 4); }
    // 0x02401D84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401D84);
    // 0x02401D88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401D88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401DA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401D80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401D80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401D80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_118(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_118_p, cpu, memory);
}
// case 119: fnmsubs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_119(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401DC0: 0xEC22193C
    cpu.pc = 0x02401DC0;
    nwii::runtime::ppc::fnmsubs(cpu, 1, 2, 3, 4);
    // 0x02401DC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401DC4);
    // 0x02401DC8: 0x48000019
    cpu.pc = 0x02401DC8;
    nwii::runtime::ppc::b(cpu, 0x02401DE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401DC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401DC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_119(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401DC0: 0xEC22193C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401DC0}; nwii::runtime::ppc::nopc::fnmsubs(nwii_v, 1, 2, 3, 4); }
    // 0x02401DC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401DC4);
    // 0x02401DC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401DC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401DE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401DC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401DC0;
        nwii::runtime::batch_fault(cpu, 0x02401DC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_119_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401DC0: 0xEC22193C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401DC0}; nwii::runtime::pin::ppc::nopc::fnmsubs(nwii_v, 1, 2, 3, 4); }
    // 0x02401DC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401DC4);
    // 0x02401DC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401DC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401DE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401DC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401DC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401DC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_119(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_119_p, cpu, memory);
}
// case 120: fres
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_120(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401E00: 0xEC201830
    cpu.pc = 0x02401E00;
    nwii::runtime::ppc::fres(cpu, 1, 3);
    // 0x02401E04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E04);
    // 0x02401E08: 0x48000019
    cpu.pc = 0x02401E08;
    nwii::runtime::ppc::b(cpu, 0x02401E20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401E00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401E00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_120(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401E00: 0xEC201830
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401E00}; nwii::runtime::ppc::nopc::fres(nwii_v, 1, 3); }
    // 0x02401E04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E04);
    // 0x02401E08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401E08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401E20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401E00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401E00;
        nwii::runtime::batch_fault(cpu, 0x02401E00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_120_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401E00: 0xEC201830
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401E00}; nwii::runtime::pin::ppc::nopc::fres(nwii_v, 1, 3); }
    // 0x02401E04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E04);
    // 0x02401E08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401E08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401E20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401E00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401E00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401E00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_120(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_120_p, cpu, memory);
}
// case 121: fdiv
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_121(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401E40: 0xFC221824
    cpu.pc = 0x02401E40;
    nwii::runtime::ppc::fdiv(cpu, 1, 2, 3);
    // 0x02401E44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E44);
    // 0x02401E48: 0x48000019
    cpu.pc = 0x02401E48;
    nwii::runtime::ppc::b(cpu, 0x02401E60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401E40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401E40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_121(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401E40: 0xFC221824
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401E40}; nwii::runtime::ppc::nopc::fdiv(nwii_v, 1, 2, 3); }
    // 0x02401E44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E44);
    // 0x02401E48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401E48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401E60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401E40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401E40;
        nwii::runtime::batch_fault(cpu, 0x02401E40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_121_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401E40: 0xFC221824
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401E40}; nwii::runtime::pin::ppc::nopc::fdiv(nwii_v, 1, 2, 3); }
    // 0x02401E44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E44);
    // 0x02401E48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401E48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401E60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401E40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401E40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401E40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_121(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_121_p, cpu, memory);
}
// case 122: fsub
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_122(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401E80: 0xFC221828
    cpu.pc = 0x02401E80;
    nwii::runtime::ppc::fsub(cpu, 1, 2, 3);
    // 0x02401E84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E84);
    // 0x02401E88: 0x48000019
    cpu.pc = 0x02401E88;
    nwii::runtime::ppc::b(cpu, 0x02401EA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401E80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401E80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_122(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401E80: 0xFC221828
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401E80}; nwii::runtime::ppc::nopc::fsub(nwii_v, 1, 2, 3); }
    // 0x02401E84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E84);
    // 0x02401E88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401E88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401EA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401E80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401E80;
        nwii::runtime::batch_fault(cpu, 0x02401E80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_122_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401E80: 0xFC221828
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401E80}; nwii::runtime::pin::ppc::nopc::fsub(nwii_v, 1, 2, 3); }
    // 0x02401E84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401E84);
    // 0x02401E88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401E88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401EA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401E80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401E80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401E80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_122(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_122_p, cpu, memory);
}
// case 123: fadd
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_123(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401EC0: 0xFC22182A
    cpu.pc = 0x02401EC0;
    nwii::runtime::ppc::fadd(cpu, 1, 2, 3);
    // 0x02401EC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401EC4);
    // 0x02401EC8: 0x48000019
    cpu.pc = 0x02401EC8;
    nwii::runtime::ppc::b(cpu, 0x02401EE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401EC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401EC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_123(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401EC0: 0xFC22182A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401EC0}; nwii::runtime::ppc::nopc::fadd(nwii_v, 1, 2, 3); }
    // 0x02401EC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401EC4);
    // 0x02401EC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401EC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401EE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401EC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401EC0;
        nwii::runtime::batch_fault(cpu, 0x02401EC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_123_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401EC0: 0xFC22182A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401EC0}; nwii::runtime::pin::ppc::nopc::fadd(nwii_v, 1, 2, 3); }
    // 0x02401EC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401EC4);
    // 0x02401EC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401EC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401EE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401EC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401EC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401EC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_123(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_123_p, cpu, memory);
}
// case 124: fmul
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_124(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401F00: 0xFC220132
    cpu.pc = 0x02401F00;
    nwii::runtime::ppc::fmul(cpu, 1, 2, 4);
    // 0x02401F04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F04);
    // 0x02401F08: 0x48000019
    cpu.pc = 0x02401F08;
    nwii::runtime::ppc::b(cpu, 0x02401F20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401F00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401F00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_124(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401F00: 0xFC220132
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401F00}; nwii::runtime::ppc::nopc::fmul(nwii_v, 1, 2, 4); }
    // 0x02401F04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F04);
    // 0x02401F08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401F08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401F20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401F00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401F00;
        nwii::runtime::batch_fault(cpu, 0x02401F00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_124_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401F00: 0xFC220132
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401F00}; nwii::runtime::pin::ppc::nopc::fmul(nwii_v, 1, 2, 4); }
    // 0x02401F04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F04);
    // 0x02401F08: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401F08}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401F20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401F00);
        throw;
    } catch (...) {
        cpu.pc = 0x02401F00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401F00);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_124(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_124_p, cpu, memory);
}
// case 125: fmsub
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_125(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401F40: 0xFC221938
    cpu.pc = 0x02401F40;
    nwii::runtime::ppc::fmsub(cpu, 1, 2, 3, 4);
    // 0x02401F44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F44);
    // 0x02401F48: 0x48000019
    cpu.pc = 0x02401F48;
    nwii::runtime::ppc::b(cpu, 0x02401F60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401F40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401F40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_125(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401F40: 0xFC221938
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401F40}; nwii::runtime::ppc::nopc::fmsub(nwii_v, 1, 2, 3, 4); }
    // 0x02401F44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F44);
    // 0x02401F48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401F48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401F60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401F40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401F40;
        nwii::runtime::batch_fault(cpu, 0x02401F40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_125_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401F40: 0xFC221938
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401F40}; nwii::runtime::pin::ppc::nopc::fmsub(nwii_v, 1, 2, 3, 4); }
    // 0x02401F44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F44);
    // 0x02401F48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401F48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401F60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401F40);
        throw;
    } catch (...) {
        cpu.pc = 0x02401F40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401F40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_125(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_125_p, cpu, memory);
}
// case 126: fmadd
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_126(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401F80: 0xFC22193A
    cpu.pc = 0x02401F80;
    nwii::runtime::ppc::fmadd(cpu, 1, 2, 3, 4);
    // 0x02401F84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F84);
    // 0x02401F88: 0x48000019
    cpu.pc = 0x02401F88;
    nwii::runtime::ppc::b(cpu, 0x02401FA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401F80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401F80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_126(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401F80: 0xFC22193A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401F80}; nwii::runtime::ppc::nopc::fmadd(nwii_v, 1, 2, 3, 4); }
    // 0x02401F84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F84);
    // 0x02401F88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401F88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401FA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401F80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401F80;
        nwii::runtime::batch_fault(cpu, 0x02401F80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_126_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401F80: 0xFC22193A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401F80}; nwii::runtime::pin::ppc::nopc::fmadd(nwii_v, 1, 2, 3, 4); }
    // 0x02401F84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401F84);
    // 0x02401F88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401F88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401FA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401F80);
        throw;
    } catch (...) {
        cpu.pc = 0x02401F80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401F80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_126(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_126_p, cpu, memory);
}
// case 127: fnmsub
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_127(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02401FC0: 0xFC22193C
    cpu.pc = 0x02401FC0;
    nwii::runtime::ppc::fnmsub(cpu, 1, 2, 3, 4);
    // 0x02401FC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401FC4);
    // 0x02401FC8: 0x48000019
    cpu.pc = 0x02401FC8;
    nwii::runtime::ppc::b(cpu, 0x02401FE0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401FC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02401FC0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_127(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401FC0: 0xFC22193C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401FC0}; nwii::runtime::ppc::nopc::fnmsub(nwii_v, 1, 2, 3, 4); }
    // 0x02401FC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401FC4);
    // 0x02401FC8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02401FC8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02401FE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02401FC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401FC0;
        nwii::runtime::batch_fault(cpu, 0x02401FC0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_127_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02401FC0: 0xFC22193C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401FC0}; nwii::runtime::pin::ppc::nopc::fnmsub(nwii_v, 1, 2, 3, 4); }
    // 0x02401FC4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02401FC4);
    // 0x02401FC8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02401FC8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02401FE0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02401FC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02401FC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02401FC0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_127(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_127_p, cpu, memory);
}
// case 128: fsel
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_128(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402000: 0xFC22192E
    cpu.pc = 0x02402000;
    nwii::runtime::ppc::fsel(cpu, 1, 2, 4, 3);
    // 0x02402004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402004);
    // 0x02402008: 0x48000019
    cpu.pc = 0x02402008;
    nwii::runtime::ppc::b(cpu, 0x02402020, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402000);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402000);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_128(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402000: 0xFC22192E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402000}; nwii::runtime::ppc::nopc::fsel(nwii_v, 1, 2, 4, 3); }
    // 0x02402004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402004);
    // 0x02402008: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402008}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402020, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402000);
        throw;
    } catch (...) {
        cpu.pc = 0x02402000;
        nwii::runtime::batch_fault(cpu, 0x02402000);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_128_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402000: 0xFC22192E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402000}; nwii::runtime::pin::ppc::nopc::fsel(nwii_v, 1, 2, 4, 3); }
    // 0x02402004: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402004);
    // 0x02402008: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402008}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402020, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402000);
        throw;
    } catch (...) {
        cpu.pc = 0x02402000;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402000);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_128(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_128_p, cpu, memory);
}
// case 129: fcmpu
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_129(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402040: 0xFE821800
    cpu.pc = 0x02402040;
    nwii::runtime::ppc::fcmpu(cpu, 5, 2, 3);
    // 0x02402044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402044);
    // 0x02402048: 0x48000019
    cpu.pc = 0x02402048;
    nwii::runtime::ppc::b(cpu, 0x02402060, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402040);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402040);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_129(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402040: 0xFE821800
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402040}; nwii::runtime::ppc::nopc::fcmpu(nwii_v, 5, 2, 3); }
    // 0x02402044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402044);
    // 0x02402048: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402048}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402060, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402040);
        throw;
    } catch (...) {
        cpu.pc = 0x02402040;
        nwii::runtime::batch_fault(cpu, 0x02402040);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_129_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402040: 0xFE821800
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402040}; nwii::runtime::pin::ppc::nopc::fcmpu(nwii_v, 5, 2, 3); }
    // 0x02402044: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402044);
    // 0x02402048: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402048}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402060, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402040);
        throw;
    } catch (...) {
        cpu.pc = 0x02402040;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402040);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_129(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_129_p, cpu, memory);
}
// case 130: frsp
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_130(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402080: 0xFC201818
    cpu.pc = 0x02402080;
    nwii::runtime::ppc::frsp(cpu, 1, 3);
    // 0x02402084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402084);
    // 0x02402088: 0x48000019
    cpu.pc = 0x02402088;
    nwii::runtime::ppc::b(cpu, 0x024020A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402080);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402080);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_130(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402080: 0xFC201818
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402080}; nwii::runtime::ppc::nopc::frsp(nwii_v, 1, 3); }
    // 0x02402084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402084);
    // 0x02402088: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402088}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024020A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402080);
        throw;
    } catch (...) {
        cpu.pc = 0x02402080;
        nwii::runtime::batch_fault(cpu, 0x02402080);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_130_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402080: 0xFC201818
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402080}; nwii::runtime::pin::ppc::nopc::frsp(nwii_v, 1, 3); }
    // 0x02402084: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402084);
    // 0x02402088: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402088}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024020A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402080);
        throw;
    } catch (...) {
        cpu.pc = 0x02402080;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402080);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_130(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_130_p, cpu, memory);
}
// case 131: fctiw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_131(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024020C0: 0xFC20181C
    cpu.pc = 0x024020C0;
    nwii::runtime::ppc::fctiw(cpu, 1, 3);
    // 0x024020C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024020C4);
    // 0x024020C8: 0x48000019
    cpu.pc = 0x024020C8;
    nwii::runtime::ppc::b(cpu, 0x024020E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024020C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024020C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_131(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024020C0: 0xFC20181C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024020C0}; nwii::runtime::ppc::nopc::fctiw(nwii_v, 1, 3); }
    // 0x024020C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024020C4);
    // 0x024020C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024020C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024020E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024020C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024020C0;
        nwii::runtime::batch_fault(cpu, 0x024020C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_131_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024020C0: 0xFC20181C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024020C0}; nwii::runtime::pin::ppc::nopc::fctiw(nwii_v, 1, 3); }
    // 0x024020C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024020C4);
    // 0x024020C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024020C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024020E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024020C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024020C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024020C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_131(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_131_p, cpu, memory);
}
// case 132: fctiwz
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_132(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402100: 0xFC20181E
    cpu.pc = 0x02402100;
    nwii::runtime::ppc::fctiwz(cpu, 1, 3);
    // 0x02402104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402104);
    // 0x02402108: 0x48000019
    cpu.pc = 0x02402108;
    nwii::runtime::ppc::b(cpu, 0x02402120, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402100);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402100);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_132(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402100: 0xFC20181E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402100}; nwii::runtime::ppc::nopc::fctiwz(nwii_v, 1, 3); }
    // 0x02402104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402104);
    // 0x02402108: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402108}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402120, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402100);
        throw;
    } catch (...) {
        cpu.pc = 0x02402100;
        nwii::runtime::batch_fault(cpu, 0x02402100);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_132_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402100: 0xFC20181E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402100}; nwii::runtime::pin::ppc::nopc::fctiwz(nwii_v, 1, 3); }
    // 0x02402104: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402104);
    // 0x02402108: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402108}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402120, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402100);
        throw;
    } catch (...) {
        cpu.pc = 0x02402100;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402100);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_132(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_132_p, cpu, memory);
}
// case 133: frsqrte
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_133(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402140: 0xFC201834
    cpu.pc = 0x02402140;
    nwii::runtime::ppc::frsqrte(cpu, 1, 3);
    // 0x02402144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402144);
    // 0x02402148: 0x48000019
    cpu.pc = 0x02402148;
    nwii::runtime::ppc::b(cpu, 0x02402160, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402140);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402140);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_133(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402140: 0xFC201834
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402140}; nwii::runtime::ppc::nopc::frsqrte(nwii_v, 1, 3); }
    // 0x02402144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402144);
    // 0x02402148: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402148}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402160, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402140);
        throw;
    } catch (...) {
        cpu.pc = 0x02402140;
        nwii::runtime::batch_fault(cpu, 0x02402140);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_133_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402140: 0xFC201834
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402140}; nwii::runtime::pin::ppc::nopc::frsqrte(nwii_v, 1, 3); }
    // 0x02402144: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402144);
    // 0x02402148: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402148}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402160, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402140);
        throw;
    } catch (...) {
        cpu.pc = 0x02402140;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402140);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_133(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_133_p, cpu, memory);
}
// case 134: fneg
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_134(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402180: 0xFC201850
    cpu.pc = 0x02402180;
    nwii::runtime::ppc::fneg(cpu, 1, 3);
    // 0x02402184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402184);
    // 0x02402188: 0x48000019
    cpu.pc = 0x02402188;
    nwii::runtime::ppc::b(cpu, 0x024021A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402180);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402180);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_134(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402180: 0xFC201850
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402180}; nwii::runtime::ppc::nopc::fneg(nwii_v, 1, 3); }
    // 0x02402184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402184);
    // 0x02402188: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402188}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024021A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402180);
        throw;
    } catch (...) {
        cpu.pc = 0x02402180;
        nwii::runtime::batch_fault(cpu, 0x02402180);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_134_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402180: 0xFC201850
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402180}; nwii::runtime::pin::ppc::nopc::fneg(nwii_v, 1, 3); }
    // 0x02402184: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402184);
    // 0x02402188: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402188}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024021A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402180);
        throw;
    } catch (...) {
        cpu.pc = 0x02402180;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402180);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_134(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_134_p, cpu, memory);
}
// case 135: fmr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_135(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024021C0: 0xFC201890
    cpu.pc = 0x024021C0;
    nwii::runtime::ppc::fmr(cpu, 1, 3);
    // 0x024021C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024021C4);
    // 0x024021C8: 0x48000019
    cpu.pc = 0x024021C8;
    nwii::runtime::ppc::b(cpu, 0x024021E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024021C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024021C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_135(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024021C0: 0xFC201890
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024021C0}; nwii::runtime::ppc::nopc::fmr(nwii_v, 1, 3); }
    // 0x024021C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024021C4);
    // 0x024021C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024021C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024021E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024021C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024021C0;
        nwii::runtime::batch_fault(cpu, 0x024021C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_135_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024021C0: 0xFC201890
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024021C0}; nwii::runtime::pin::ppc::nopc::fmr(nwii_v, 1, 3); }
    // 0x024021C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024021C4);
    // 0x024021C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024021C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024021E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024021C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024021C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024021C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_135(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_135_p, cpu, memory);
}
// case 136: fnabs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_136(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402200: 0xFC201910
    cpu.pc = 0x02402200;
    nwii::runtime::ppc::fnabs(cpu, 1, 3);
    // 0x02402204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402204);
    // 0x02402208: 0x48000019
    cpu.pc = 0x02402208;
    nwii::runtime::ppc::b(cpu, 0x02402220, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402200);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402200);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_136(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402200: 0xFC201910
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402200}; nwii::runtime::ppc::nopc::fnabs(nwii_v, 1, 3); }
    // 0x02402204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402204);
    // 0x02402208: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402208}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402220, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402200);
        throw;
    } catch (...) {
        cpu.pc = 0x02402200;
        nwii::runtime::batch_fault(cpu, 0x02402200);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_136_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402200: 0xFC201910
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402200}; nwii::runtime::pin::ppc::nopc::fnabs(nwii_v, 1, 3); }
    // 0x02402204: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402204);
    // 0x02402208: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402208}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402220, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402200);
        throw;
    } catch (...) {
        cpu.pc = 0x02402200;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402200);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_136(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_136_p, cpu, memory);
}
// case 137: fabs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_137(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402240: 0xFC201A10
    cpu.pc = 0x02402240;
    nwii::runtime::ppc::fabs(cpu, 1, 3);
    // 0x02402244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402244);
    // 0x02402248: 0x48000019
    cpu.pc = 0x02402248;
    nwii::runtime::ppc::b(cpu, 0x02402260, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402240);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402240);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_137(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402240: 0xFC201A10
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402240}; nwii::runtime::ppc::nopc::fabs(nwii_v, 1, 3); }
    // 0x02402244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402244);
    // 0x02402248: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402248}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402260, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402240);
        throw;
    } catch (...) {
        cpu.pc = 0x02402240;
        nwii::runtime::batch_fault(cpu, 0x02402240);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_137_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402240: 0xFC201A10
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402240}; nwii::runtime::pin::ppc::nopc::fabs(nwii_v, 1, 3); }
    // 0x02402244: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402244);
    // 0x02402248: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402248}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402260, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402240);
        throw;
    } catch (...) {
        cpu.pc = 0x02402240;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402240);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_137(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_137_p, cpu, memory);
}
// case 138: ps_merge00
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_138(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402280: 0x10221C20
    cpu.pc = 0x02402280;
    nwii::runtime::ppc::ps_merge00(cpu, 1, 2, 3);
    // 0x02402284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402284);
    // 0x02402288: 0x48000019
    cpu.pc = 0x02402288;
    nwii::runtime::ppc::b(cpu, 0x024022A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402280);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402280);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_138(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402280: 0x10221C20
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402280}; nwii::runtime::ppc::nopc::ps_merge00(nwii_v, 1, 2, 3); }
    // 0x02402284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402284);
    // 0x02402288: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402288}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024022A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402280);
        throw;
    } catch (...) {
        cpu.pc = 0x02402280;
        nwii::runtime::batch_fault(cpu, 0x02402280);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_138_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402280: 0x10221C20
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402280}; nwii::runtime::pin::ppc::nopc::ps_merge00(nwii_v, 1, 2, 3); }
    // 0x02402284: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402284);
    // 0x02402288: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402288}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024022A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402280);
        throw;
    } catch (...) {
        cpu.pc = 0x02402280;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402280);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_138(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_138_p, cpu, memory);
}
// case 139: ps_merge01
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_139(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024022C0: 0x10221C60
    cpu.pc = 0x024022C0;
    nwii::runtime::ppc::ps_merge01(cpu, 1, 2, 3);
    // 0x024022C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024022C4);
    // 0x024022C8: 0x48000019
    cpu.pc = 0x024022C8;
    nwii::runtime::ppc::b(cpu, 0x024022E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024022C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024022C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_139(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024022C0: 0x10221C60
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024022C0}; nwii::runtime::ppc::nopc::ps_merge01(nwii_v, 1, 2, 3); }
    // 0x024022C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024022C4);
    // 0x024022C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024022C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024022E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024022C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024022C0;
        nwii::runtime::batch_fault(cpu, 0x024022C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_139_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024022C0: 0x10221C60
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024022C0}; nwii::runtime::pin::ppc::nopc::ps_merge01(nwii_v, 1, 2, 3); }
    // 0x024022C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024022C4);
    // 0x024022C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024022C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024022E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024022C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024022C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024022C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_139(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_139_p, cpu, memory);
}
// case 140: ps_merge10
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_140(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402300: 0x10221CA0
    cpu.pc = 0x02402300;
    nwii::runtime::ppc::ps_merge10(cpu, 1, 2, 3);
    // 0x02402304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402304);
    // 0x02402308: 0x48000019
    cpu.pc = 0x02402308;
    nwii::runtime::ppc::b(cpu, 0x02402320, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402300);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402300);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_140(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402300: 0x10221CA0
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402300}; nwii::runtime::ppc::nopc::ps_merge10(nwii_v, 1, 2, 3); }
    // 0x02402304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402304);
    // 0x02402308: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402308}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402320, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402300);
        throw;
    } catch (...) {
        cpu.pc = 0x02402300;
        nwii::runtime::batch_fault(cpu, 0x02402300);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_140_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402300: 0x10221CA0
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402300}; nwii::runtime::pin::ppc::nopc::ps_merge10(nwii_v, 1, 2, 3); }
    // 0x02402304: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402304);
    // 0x02402308: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402308}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402320, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402300);
        throw;
    } catch (...) {
        cpu.pc = 0x02402300;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402300);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_140(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_140_p, cpu, memory);
}
// case 141: ps_merge11
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_141(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402340: 0x10221CE0
    cpu.pc = 0x02402340;
    nwii::runtime::ppc::ps_merge11(cpu, 1, 2, 3);
    // 0x02402344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402344);
    // 0x02402348: 0x48000019
    cpu.pc = 0x02402348;
    nwii::runtime::ppc::b(cpu, 0x02402360, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402340);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402340);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_141(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402340: 0x10221CE0
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402340}; nwii::runtime::ppc::nopc::ps_merge11(nwii_v, 1, 2, 3); }
    // 0x02402344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402344);
    // 0x02402348: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402348}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402360, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402340);
        throw;
    } catch (...) {
        cpu.pc = 0x02402340;
        nwii::runtime::batch_fault(cpu, 0x02402340);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_141_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402340: 0x10221CE0
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402340}; nwii::runtime::pin::ppc::nopc::ps_merge11(nwii_v, 1, 2, 3); }
    // 0x02402344: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402344);
    // 0x02402348: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402348}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402360, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402340);
        throw;
    } catch (...) {
        cpu.pc = 0x02402340;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402340);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_141(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_141_p, cpu, memory);
}
// case 142: ps_mr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_142(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402380: 0x10201890
    cpu.pc = 0x02402380;
    nwii::runtime::ppc::ps_mr(cpu, 1, 3);
    // 0x02402384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402384);
    // 0x02402388: 0x48000019
    cpu.pc = 0x02402388;
    nwii::runtime::ppc::b(cpu, 0x024023A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402380);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402380);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_142(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402380: 0x10201890
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402380}; nwii::runtime::ppc::nopc::ps_mr(nwii_v, 1, 3); }
    // 0x02402384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402384);
    // 0x02402388: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402388}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024023A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402380);
        throw;
    } catch (...) {
        cpu.pc = 0x02402380;
        nwii::runtime::batch_fault(cpu, 0x02402380);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_142_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402380: 0x10201890
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402380}; nwii::runtime::pin::ppc::nopc::ps_mr(nwii_v, 1, 3); }
    // 0x02402384: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402384);
    // 0x02402388: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402388}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024023A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402380);
        throw;
    } catch (...) {
        cpu.pc = 0x02402380;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402380);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_142(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_142_p, cpu, memory);
}
// case 143: ps_nabs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_143(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024023C0: 0x10201910
    cpu.pc = 0x024023C0;
    nwii::runtime::ppc::ps_nabs(cpu, 1, 3);
    // 0x024023C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024023C4);
    // 0x024023C8: 0x48000019
    cpu.pc = 0x024023C8;
    nwii::runtime::ppc::b(cpu, 0x024023E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024023C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024023C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_143(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024023C0: 0x10201910
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024023C0}; nwii::runtime::ppc::nopc::ps_nabs(nwii_v, 1, 3); }
    // 0x024023C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024023C4);
    // 0x024023C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024023C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024023E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024023C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024023C0;
        nwii::runtime::batch_fault(cpu, 0x024023C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_143_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024023C0: 0x10201910
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024023C0}; nwii::runtime::pin::ppc::nopc::ps_nabs(nwii_v, 1, 3); }
    // 0x024023C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024023C4);
    // 0x024023C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024023C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024023E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024023C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024023C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024023C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_143(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_143_p, cpu, memory);
}
// case 144: ps_abs
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_144(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402400: 0x10201A10
    cpu.pc = 0x02402400;
    nwii::runtime::ppc::ps_abs(cpu, 1, 3);
    // 0x02402404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402404);
    // 0x02402408: 0x48000019
    cpu.pc = 0x02402408;
    nwii::runtime::ppc::b(cpu, 0x02402420, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402400);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402400);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_144(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402400: 0x10201A10
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402400}; nwii::runtime::ppc::nopc::ps_abs(nwii_v, 1, 3); }
    // 0x02402404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402404);
    // 0x02402408: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402408}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402420, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402400);
        throw;
    } catch (...) {
        cpu.pc = 0x02402400;
        nwii::runtime::batch_fault(cpu, 0x02402400);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_144_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402400: 0x10201A10
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402400}; nwii::runtime::pin::ppc::nopc::ps_abs(nwii_v, 1, 3); }
    // 0x02402404: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402404);
    // 0x02402408: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402408}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402420, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402400);
        throw;
    } catch (...) {
        cpu.pc = 0x02402400;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402400);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_144(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_144_p, cpu, memory);
}
// case 145: ps_neg
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_145(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402440: 0x10201850
    cpu.pc = 0x02402440;
    nwii::runtime::ppc::ps_neg(cpu, 1, 3);
    // 0x02402444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402444);
    // 0x02402448: 0x48000019
    cpu.pc = 0x02402448;
    nwii::runtime::ppc::b(cpu, 0x02402460, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402440);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402440);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_145(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402440: 0x10201850
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402440}; nwii::runtime::ppc::nopc::ps_neg(nwii_v, 1, 3); }
    // 0x02402444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402444);
    // 0x02402448: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402448}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402460, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402440);
        throw;
    } catch (...) {
        cpu.pc = 0x02402440;
        nwii::runtime::batch_fault(cpu, 0x02402440);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_145_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402440: 0x10201850
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402440}; nwii::runtime::pin::ppc::nopc::ps_neg(nwii_v, 1, 3); }
    // 0x02402444: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402444);
    // 0x02402448: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402448}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402460, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402440);
        throw;
    } catch (...) {
        cpu.pc = 0x02402440;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402440);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_145(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_145_p, cpu, memory);
}
// case 146: ps_res
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_146(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402480: 0x10201830
    cpu.pc = 0x02402480;
    nwii::runtime::ppc::ps_res(cpu, 1, 3);
    // 0x02402484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402484);
    // 0x02402488: 0x48000019
    cpu.pc = 0x02402488;
    nwii::runtime::ppc::b(cpu, 0x024024A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402480);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402480);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_146(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402480: 0x10201830
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402480}; nwii::runtime::ppc::nopc::ps_res(nwii_v, 1, 3); }
    // 0x02402484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402484);
    // 0x02402488: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402488}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024024A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402480);
        throw;
    } catch (...) {
        cpu.pc = 0x02402480;
        nwii::runtime::batch_fault(cpu, 0x02402480);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_146_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402480: 0x10201830
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402480}; nwii::runtime::pin::ppc::nopc::ps_res(nwii_v, 1, 3); }
    // 0x02402484: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402484);
    // 0x02402488: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402488}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024024A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402480);
        throw;
    } catch (...) {
        cpu.pc = 0x02402480;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402480);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_146(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_146_p, cpu, memory);
}
// case 147: ps_rsqrte
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_147(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024024C0: 0x10201834
    cpu.pc = 0x024024C0;
    nwii::runtime::ppc::ps_rsqrte(cpu, 1, 3);
    // 0x024024C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024024C4);
    // 0x024024C8: 0x48000019
    cpu.pc = 0x024024C8;
    nwii::runtime::ppc::b(cpu, 0x024024E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024024C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024024C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_147(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024024C0: 0x10201834
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024024C0}; nwii::runtime::ppc::nopc::ps_rsqrte(nwii_v, 1, 3); }
    // 0x024024C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024024C4);
    // 0x024024C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024024C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024024E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024024C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024024C0;
        nwii::runtime::batch_fault(cpu, 0x024024C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_147_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024024C0: 0x10201834
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024024C0}; nwii::runtime::pin::ppc::nopc::ps_rsqrte(nwii_v, 1, 3); }
    // 0x024024C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024024C4);
    // 0x024024C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024024C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024024E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024024C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024024C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024024C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_147(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_147_p, cpu, memory);
}
// case 148: ps_cmpo0
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_148(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402500: 0x11021840
    cpu.pc = 0x02402500;
    nwii::runtime::ppc::ps_cmpo0(cpu, 2, 2, 3);
    // 0x02402504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402504);
    // 0x02402508: 0x48000019
    cpu.pc = 0x02402508;
    nwii::runtime::ppc::b(cpu, 0x02402520, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402500);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402500);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_148(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402500: 0x11021840
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402500}; nwii::runtime::ppc::nopc::ps_cmpo0(nwii_v, 2, 2, 3); }
    // 0x02402504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402504);
    // 0x02402508: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402508}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402520, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402500);
        throw;
    } catch (...) {
        cpu.pc = 0x02402500;
        nwii::runtime::batch_fault(cpu, 0x02402500);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_148_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402500: 0x11021840
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402500}; nwii::runtime::pin::ppc::nopc::ps_cmpo0(nwii_v, 2, 2, 3); }
    // 0x02402504: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402504);
    // 0x02402508: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402508}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402520, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402500);
        throw;
    } catch (...) {
        cpu.pc = 0x02402500;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402500);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_148(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_148_p, cpu, memory);
}
// case 149: ps_div
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_149(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402540: 0x10221824
    cpu.pc = 0x02402540;
    nwii::runtime::ppc::ps_div(cpu, 1, 2, 3);
    // 0x02402544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402544);
    // 0x02402548: 0x48000019
    cpu.pc = 0x02402548;
    nwii::runtime::ppc::b(cpu, 0x02402560, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402540);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402540);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_149(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402540: 0x10221824
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402540}; nwii::runtime::ppc::nopc::ps_div(nwii_v, 1, 2, 3); }
    // 0x02402544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402544);
    // 0x02402548: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402548}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402560, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402540);
        throw;
    } catch (...) {
        cpu.pc = 0x02402540;
        nwii::runtime::batch_fault(cpu, 0x02402540);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_149_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402540: 0x10221824
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402540}; nwii::runtime::pin::ppc::nopc::ps_div(nwii_v, 1, 2, 3); }
    // 0x02402544: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402544);
    // 0x02402548: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402548}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402560, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402540);
        throw;
    } catch (...) {
        cpu.pc = 0x02402540;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402540);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_149(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_149_p, cpu, memory);
}
// case 150: ps_sub
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_150(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402580: 0x10221828
    cpu.pc = 0x02402580;
    nwii::runtime::ppc::ps_sub(cpu, 1, 2, 3);
    // 0x02402584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402584);
    // 0x02402588: 0x48000019
    cpu.pc = 0x02402588;
    nwii::runtime::ppc::b(cpu, 0x024025A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402580);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402580);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_150(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402580: 0x10221828
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402580}; nwii::runtime::ppc::nopc::ps_sub(nwii_v, 1, 2, 3); }
    // 0x02402584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402584);
    // 0x02402588: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402588}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024025A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402580);
        throw;
    } catch (...) {
        cpu.pc = 0x02402580;
        nwii::runtime::batch_fault(cpu, 0x02402580);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_150_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402580: 0x10221828
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402580}; nwii::runtime::pin::ppc::nopc::ps_sub(nwii_v, 1, 2, 3); }
    // 0x02402584: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402584);
    // 0x02402588: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402588}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024025A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402580);
        throw;
    } catch (...) {
        cpu.pc = 0x02402580;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402580);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_150(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_150_p, cpu, memory);
}
// case 151: ps_add
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_151(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024025C0: 0x1022182A
    cpu.pc = 0x024025C0;
    nwii::runtime::ppc::ps_add(cpu, 1, 2, 3);
    // 0x024025C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024025C4);
    // 0x024025C8: 0x48000019
    cpu.pc = 0x024025C8;
    nwii::runtime::ppc::b(cpu, 0x024025E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024025C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024025C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_151(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024025C0: 0x1022182A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024025C0}; nwii::runtime::ppc::nopc::ps_add(nwii_v, 1, 2, 3); }
    // 0x024025C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024025C4);
    // 0x024025C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024025C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024025E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024025C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024025C0;
        nwii::runtime::batch_fault(cpu, 0x024025C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_151_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024025C0: 0x1022182A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024025C0}; nwii::runtime::pin::ppc::nopc::ps_add(nwii_v, 1, 2, 3); }
    // 0x024025C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024025C4);
    // 0x024025C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024025C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024025E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024025C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024025C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024025C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_151(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_151_p, cpu, memory);
}
// case 152: ps_mul
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_152(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402600: 0x10220132
    cpu.pc = 0x02402600;
    nwii::runtime::ppc::ps_mul(cpu, 1, 2, 4);
    // 0x02402604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402604);
    // 0x02402608: 0x48000019
    cpu.pc = 0x02402608;
    nwii::runtime::ppc::b(cpu, 0x02402620, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402600);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402600);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_152(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402600: 0x10220132
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402600}; nwii::runtime::ppc::nopc::ps_mul(nwii_v, 1, 2, 4); }
    // 0x02402604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402604);
    // 0x02402608: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402608}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402620, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402600);
        throw;
    } catch (...) {
        cpu.pc = 0x02402600;
        nwii::runtime::batch_fault(cpu, 0x02402600);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_152_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402600: 0x10220132
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402600}; nwii::runtime::pin::ppc::nopc::ps_mul(nwii_v, 1, 2, 4); }
    // 0x02402604: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402604);
    // 0x02402608: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402608}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402620, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402600);
        throw;
    } catch (...) {
        cpu.pc = 0x02402600;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402600);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_152(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_152_p, cpu, memory);
}
// case 153: ps_muls0
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_153(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402640: 0x10220118
    cpu.pc = 0x02402640;
    nwii::runtime::ppc::ps_muls0(cpu, 1, 2, 4);
    // 0x02402644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402644);
    // 0x02402648: 0x48000019
    cpu.pc = 0x02402648;
    nwii::runtime::ppc::b(cpu, 0x02402660, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402640);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402640);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_153(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402640: 0x10220118
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402640}; nwii::runtime::ppc::nopc::ps_muls0(nwii_v, 1, 2, 4); }
    // 0x02402644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402644);
    // 0x02402648: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402648}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402660, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402640);
        throw;
    } catch (...) {
        cpu.pc = 0x02402640;
        nwii::runtime::batch_fault(cpu, 0x02402640);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_153_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402640: 0x10220118
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402640}; nwii::runtime::pin::ppc::nopc::ps_muls0(nwii_v, 1, 2, 4); }
    // 0x02402644: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402644);
    // 0x02402648: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402648}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402660, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402640);
        throw;
    } catch (...) {
        cpu.pc = 0x02402640;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402640);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_153(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_153_p, cpu, memory);
}
// case 154: ps_muls1
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_154(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402680: 0x1022011A
    cpu.pc = 0x02402680;
    nwii::runtime::ppc::ps_muls1(cpu, 1, 2, 4);
    // 0x02402684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402684);
    // 0x02402688: 0x48000019
    cpu.pc = 0x02402688;
    nwii::runtime::ppc::b(cpu, 0x024026A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402680);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402680);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_154(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402680: 0x1022011A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402680}; nwii::runtime::ppc::nopc::ps_muls1(nwii_v, 1, 2, 4); }
    // 0x02402684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402684);
    // 0x02402688: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402688}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024026A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402680);
        throw;
    } catch (...) {
        cpu.pc = 0x02402680;
        nwii::runtime::batch_fault(cpu, 0x02402680);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_154_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402680: 0x1022011A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402680}; nwii::runtime::pin::ppc::nopc::ps_muls1(nwii_v, 1, 2, 4); }
    // 0x02402684: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402684);
    // 0x02402688: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402688}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024026A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402680);
        throw;
    } catch (...) {
        cpu.pc = 0x02402680;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402680);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_154(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_154_p, cpu, memory);
}
// case 155: ps_sum0
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_155(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024026C0: 0x10221914
    cpu.pc = 0x024026C0;
    nwii::runtime::ppc::ps_sum0(cpu, 1, 2, 4, 3);
    // 0x024026C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024026C4);
    // 0x024026C8: 0x48000019
    cpu.pc = 0x024026C8;
    nwii::runtime::ppc::b(cpu, 0x024026E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024026C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024026C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_155(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024026C0: 0x10221914
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024026C0}; nwii::runtime::ppc::nopc::ps_sum0(nwii_v, 1, 2, 4, 3); }
    // 0x024026C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024026C4);
    // 0x024026C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024026C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024026E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024026C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024026C0;
        nwii::runtime::batch_fault(cpu, 0x024026C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_155_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024026C0: 0x10221914
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024026C0}; nwii::runtime::pin::ppc::nopc::ps_sum0(nwii_v, 1, 2, 4, 3); }
    // 0x024026C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024026C4);
    // 0x024026C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024026C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024026E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024026C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024026C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024026C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_155(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_155_p, cpu, memory);
}
// case 156: ps_sum1
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_156(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402700: 0x10221916
    cpu.pc = 0x02402700;
    nwii::runtime::ppc::ps_sum1(cpu, 1, 2, 4, 3);
    // 0x02402704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402704);
    // 0x02402708: 0x48000019
    cpu.pc = 0x02402708;
    nwii::runtime::ppc::b(cpu, 0x02402720, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402700);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402700);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_156(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402700: 0x10221916
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402700}; nwii::runtime::ppc::nopc::ps_sum1(nwii_v, 1, 2, 4, 3); }
    // 0x02402704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402704);
    // 0x02402708: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402708}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402720, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402700);
        throw;
    } catch (...) {
        cpu.pc = 0x02402700;
        nwii::runtime::batch_fault(cpu, 0x02402700);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_156_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402700: 0x10221916
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402700}; nwii::runtime::pin::ppc::nopc::ps_sum1(nwii_v, 1, 2, 4, 3); }
    // 0x02402704: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402704);
    // 0x02402708: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402708}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402720, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402700);
        throw;
    } catch (...) {
        cpu.pc = 0x02402700;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402700);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_156(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_156_p, cpu, memory);
}
// case 157: ps_madds0
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_157(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402740: 0x1022191C
    cpu.pc = 0x02402740;
    nwii::runtime::ppc::ps_madds0(cpu, 1, 2, 4, 3);
    // 0x02402744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402744);
    // 0x02402748: 0x48000019
    cpu.pc = 0x02402748;
    nwii::runtime::ppc::b(cpu, 0x02402760, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402740);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402740);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_157(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402740: 0x1022191C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402740}; nwii::runtime::ppc::nopc::ps_madds0(nwii_v, 1, 2, 4, 3); }
    // 0x02402744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402744);
    // 0x02402748: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402748}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402760, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402740);
        throw;
    } catch (...) {
        cpu.pc = 0x02402740;
        nwii::runtime::batch_fault(cpu, 0x02402740);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_157_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402740: 0x1022191C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402740}; nwii::runtime::pin::ppc::nopc::ps_madds0(nwii_v, 1, 2, 4, 3); }
    // 0x02402744: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402744);
    // 0x02402748: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402748}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402760, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402740);
        throw;
    } catch (...) {
        cpu.pc = 0x02402740;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402740);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_157(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_157_p, cpu, memory);
}
// case 158: ps_madds1
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_158(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402780: 0x1022191E
    cpu.pc = 0x02402780;
    nwii::runtime::ppc::ps_madds1(cpu, 1, 2, 4, 3);
    // 0x02402784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402784);
    // 0x02402788: 0x48000019
    cpu.pc = 0x02402788;
    nwii::runtime::ppc::b(cpu, 0x024027A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402780);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402780);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_158(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402780: 0x1022191E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402780}; nwii::runtime::ppc::nopc::ps_madds1(nwii_v, 1, 2, 4, 3); }
    // 0x02402784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402784);
    // 0x02402788: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402788}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024027A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402780);
        throw;
    } catch (...) {
        cpu.pc = 0x02402780;
        nwii::runtime::batch_fault(cpu, 0x02402780);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_158_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402780: 0x1022191E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402780}; nwii::runtime::pin::ppc::nopc::ps_madds1(nwii_v, 1, 2, 4, 3); }
    // 0x02402784: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402784);
    // 0x02402788: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402788}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024027A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402780);
        throw;
    } catch (...) {
        cpu.pc = 0x02402780;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402780);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_158(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_158_p, cpu, memory);
}
// case 159: ps_sel
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_159(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024027C0: 0x1022192E
    cpu.pc = 0x024027C0;
    nwii::runtime::ppc::ps_sel(cpu, 1, 2, 4, 3);
    // 0x024027C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024027C4);
    // 0x024027C8: 0x48000019
    cpu.pc = 0x024027C8;
    nwii::runtime::ppc::b(cpu, 0x024027E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024027C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024027C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_159(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024027C0: 0x1022192E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024027C0}; nwii::runtime::ppc::nopc::ps_sel(nwii_v, 1, 2, 4, 3); }
    // 0x024027C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024027C4);
    // 0x024027C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024027C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024027E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024027C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024027C0;
        nwii::runtime::batch_fault(cpu, 0x024027C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_159_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024027C0: 0x1022192E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024027C0}; nwii::runtime::pin::ppc::nopc::ps_sel(nwii_v, 1, 2, 4, 3); }
    // 0x024027C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024027C4);
    // 0x024027C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024027C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024027E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024027C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024027C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024027C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_159(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_159_p, cpu, memory);
}
// case 160: ps_msub
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_160(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402800: 0x10221938
    cpu.pc = 0x02402800;
    nwii::runtime::ppc::ps_msub(cpu, 1, 2, 4, 3);
    // 0x02402804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402804);
    // 0x02402808: 0x48000019
    cpu.pc = 0x02402808;
    nwii::runtime::ppc::b(cpu, 0x02402820, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402800);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402800);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_160(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402800: 0x10221938
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402800}; nwii::runtime::ppc::nopc::ps_msub(nwii_v, 1, 2, 4, 3); }
    // 0x02402804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402804);
    // 0x02402808: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402808}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402820, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402800);
        throw;
    } catch (...) {
        cpu.pc = 0x02402800;
        nwii::runtime::batch_fault(cpu, 0x02402800);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_160_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402800: 0x10221938
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402800}; nwii::runtime::pin::ppc::nopc::ps_msub(nwii_v, 1, 2, 4, 3); }
    // 0x02402804: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402804);
    // 0x02402808: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402808}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402820, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402800);
        throw;
    } catch (...) {
        cpu.pc = 0x02402800;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402800);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_160(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_160_p, cpu, memory);
}
// case 161: ps_madd
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_161(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402840: 0x1022193A
    cpu.pc = 0x02402840;
    nwii::runtime::ppc::ps_madd(cpu, 1, 2, 4, 3);
    // 0x02402844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402844);
    // 0x02402848: 0x48000019
    cpu.pc = 0x02402848;
    nwii::runtime::ppc::b(cpu, 0x02402860, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402840);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402840);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_161(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402840: 0x1022193A
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402840}; nwii::runtime::ppc::nopc::ps_madd(nwii_v, 1, 2, 4, 3); }
    // 0x02402844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402844);
    // 0x02402848: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402848}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402860, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402840);
        throw;
    } catch (...) {
        cpu.pc = 0x02402840;
        nwii::runtime::batch_fault(cpu, 0x02402840);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_161_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402840: 0x1022193A
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402840}; nwii::runtime::pin::ppc::nopc::ps_madd(nwii_v, 1, 2, 4, 3); }
    // 0x02402844: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402844);
    // 0x02402848: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402848}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402860, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402840);
        throw;
    } catch (...) {
        cpu.pc = 0x02402840;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402840);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_161(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_161_p, cpu, memory);
}
// case 162: ps_nmsub
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_162(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402880: 0x1022193C
    cpu.pc = 0x02402880;
    nwii::runtime::ppc::ps_nmsub(cpu, 1, 2, 4, 3);
    // 0x02402884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402884);
    // 0x02402888: 0x48000019
    cpu.pc = 0x02402888;
    nwii::runtime::ppc::b(cpu, 0x024028A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402880);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402880);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_162(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402880: 0x1022193C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402880}; nwii::runtime::ppc::nopc::ps_nmsub(nwii_v, 1, 2, 4, 3); }
    // 0x02402884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402884);
    // 0x02402888: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402888}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024028A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402880);
        throw;
    } catch (...) {
        cpu.pc = 0x02402880;
        nwii::runtime::batch_fault(cpu, 0x02402880);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_162_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402880: 0x1022193C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402880}; nwii::runtime::pin::ppc::nopc::ps_nmsub(nwii_v, 1, 2, 4, 3); }
    // 0x02402884: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402884);
    // 0x02402888: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402888}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024028A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402880);
        throw;
    } catch (...) {
        cpu.pc = 0x02402880;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402880);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_162(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_162_p, cpu, memory);
}
// case 163: ps_nmadd
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_163(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024028C0: 0x1022193E
    cpu.pc = 0x024028C0;
    nwii::runtime::ppc::ps_nmadd(cpu, 1, 2, 4, 3);
    // 0x024028C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024028C4);
    // 0x024028C8: 0x48000019
    cpu.pc = 0x024028C8;
    nwii::runtime::ppc::b(cpu, 0x024028E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024028C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024028C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_163(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024028C0: 0x1022193E
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024028C0}; nwii::runtime::ppc::nopc::ps_nmadd(nwii_v, 1, 2, 4, 3); }
    // 0x024028C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024028C4);
    // 0x024028C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024028C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024028E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024028C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024028C0;
        nwii::runtime::batch_fault(cpu, 0x024028C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_163_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024028C0: 0x1022193E
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024028C0}; nwii::runtime::pin::ppc::nopc::ps_nmadd(nwii_v, 1, 2, 4, 3); }
    // 0x024028C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024028C4);
    // 0x024028C8: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024028C8}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024028E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024028C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024028C0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024028C0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_163(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_163_p, cpu, memory);
}
// case 164: lwarx
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_164(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402900: 0x7C74A828
    cpu.pc = 0x02402900;
    nwii::runtime::ppc::lwarx(cpu, memory, 3, 20, 21);
    // 0x02402904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402904);
    // 0x02402908: 0x48000019
    cpu.pc = 0x02402908;
    nwii::runtime::ppc::b(cpu, 0x02402920, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402900);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402900);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_164(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402900: 0x7C74A828
    cpu.pc = 0x02402900;
    nwii::runtime::ppc::lwarx(cpu, memory, 3, 20, 21);
    // 0x02402904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402904);
    // 0x02402908: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402908}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402920, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402900);
        throw;
    } catch (...) {
        cpu.pc = 0x02402900;
        nwii::runtime::batch_fault(cpu, 0x02402900);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_164_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402900: 0x7C74A828
    cpu.pc = 0x02402900;
    nwii::runtime::pin::ppc::lwarx(cpu, memory, 3, 20, 21);
    // 0x02402904: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402904);
    // 0x02402908: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402908}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402920, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402900);
        throw;
    } catch (...) {
        cpu.pc = 0x02402900;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402900);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_164(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_164_p, cpu, memory);
}
// case 165: stwcx.
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_165(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402940: 0x7C74A92D
    cpu.pc = 0x02402940;
    nwii::runtime::ppc::stwcx(cpu, memory, 3, 20, 21);
    // 0x02402944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402944);
    // 0x02402948: 0x48000019
    cpu.pc = 0x02402948;
    nwii::runtime::ppc::b(cpu, 0x02402960, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402940);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402940);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_165(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402940: 0x7C74A92D
    cpu.pc = 0x02402940;
    nwii::runtime::ppc::stwcx(cpu, memory, 3, 20, 21);
    // 0x02402944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402944);
    // 0x02402948: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402948}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402960, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402940);
        throw;
    } catch (...) {
        cpu.pc = 0x02402940;
        nwii::runtime::batch_fault(cpu, 0x02402940);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_165_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402940: 0x7C74A92D
    cpu.pc = 0x02402940;
    nwii::runtime::pin::ppc::stwcx(cpu, memory, 3, 20, 21);
    // 0x02402944: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402944);
    // 0x02402948: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402948}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402960, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402940);
        throw;
    } catch (...) {
        cpu.pc = 0x02402940;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402940);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_165(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_165_p, cpu, memory);
}
// case 166: tw
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_166(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402980: 0x7C832808
    cpu.pc = 0x02402980;
    nwii::runtime::ppc::tw(cpu, 4, 3, 5);
    // 0x02402984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402984);
    // 0x02402988: 0x48000019
    cpu.pc = 0x02402988;
    nwii::runtime::ppc::b(cpu, 0x024029A0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402980);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402980);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_166(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402980: 0x7C832808
    cpu.pc = 0x02402980;
    nwii::runtime::ppc::tw(cpu, 4, 3, 5);
    // 0x02402984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402984);
    // 0x02402988: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402988}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024029A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402980);
        throw;
    } catch (...) {
        cpu.pc = 0x02402980;
        nwii::runtime::batch_fault(cpu, 0x02402980);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_166_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402980: 0x7C832808
    cpu.pc = 0x02402980;
    nwii::runtime::pin::ppc::tw(cpu, 4, 3, 5);
    // 0x02402984: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402984);
    // 0x02402988: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402988}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x024029A0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402980);
        throw;
    } catch (...) {
        cpu.pc = 0x02402980;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402980);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_166(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_166_p, cpu, memory);
}
// case 167: psq_l
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_167(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x024029C0: 0xE0340008
    cpu.pc = 0x024029C0;
    nwii::runtime::ppc::psq_l(cpu, memory, 1, 20, false, 0, 8);
    // 0x024029C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024029C4);
    // 0x024029C8: 0x48000019
    cpu.pc = 0x024029C8;
    nwii::runtime::ppc::b(cpu, 0x024029E0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024029C0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x024029C0);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_167(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024029C0: 0xE0340008
    cpu.pc = 0x024029C0;
    nwii::runtime::ppc::psq_l(cpu, memory, 1, 20, false, 0, 8);
    // 0x024029C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024029C4);
    // 0x024029C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024029C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024029E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024029C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024029C0;
        nwii::runtime::batch_fault(cpu, 0x024029C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_167_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024029C0: 0xE0340008
    cpu.pc = 0x024029C0;
    nwii::runtime::ppc::psq_l(cpu, memory, 1, 20, false, 0, 8);
    // 0x024029C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024029C4);
    // 0x024029C8: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x024029C8}; nwii::runtime::ppc::nopc::b(nwii_v, 0x024029E0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x024029C0);
        throw;
    } catch (...) {
        cpu.pc = 0x024029C0;
        nwii::runtime::batch_fault(cpu, 0x024029C0);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}

extern "C" void pc2_pin_167(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_167_p, cpu, memory);
}
// case 168: psq_st
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_168(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402A00: 0xF0548008
    cpu.pc = 0x02402A00;
    nwii::runtime::ppc::psq_st(cpu, memory, 2, 20, true, 0, 8);
    // 0x02402A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A04);
    // 0x02402A08: 0x48000019
    cpu.pc = 0x02402A08;
    nwii::runtime::ppc::b(cpu, 0x02402A20, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402A00);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_168(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402A00: 0xF0548008
    cpu.pc = 0x02402A00;
    nwii::runtime::ppc::psq_st(cpu, memory, 2, 20, true, 0, 8);
    // 0x02402A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A04);
    // 0x02402A08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402A08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402A20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402A00;
        nwii::runtime::batch_fault(cpu, 0x02402A00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_168_p(NWII_PIN_PARAMS) {
    nwii::runtime::CPUContext& cpu = nwii_pin_cpu;
    nwii::runtime::GuestMemory& memory = nwii::runtime::pin::memory_object();
    nwii::runtime::pin::spill(cpu, nwii_pin_budget, nwii_pin_g0, nwii_pin_g1,
                              nwii_pin_g2, nwii_pin_g3, nwii_pin_g4);
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402A00: 0xF0548008
    cpu.pc = 0x02402A00;
    nwii::runtime::ppc::psq_st(cpu, memory, 2, 20, true, 0, 8);
    // 0x02402A04: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A04);
    // 0x02402A08: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402A08}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402A20, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402A00;
        nwii::runtime::batch_fault(cpu, 0x02402A00);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}

extern "C" void pc2_pin_168(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_168_p, cpu, memory);
}
// case 169: addi(inline)
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_169(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402A40: 0x38640064
    cpu.gpr[3] = cpu.gpr[4] + static_cast<uint32_t>(100);
    // 0x02402A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A44);
    // 0x02402A48: 0x48000019
    cpu.pc = 0x02402A48;
    nwii::runtime::ppc::b(cpu, 0x02402A60, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402A40);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_169(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402A40: 0x38640064
    cpu.gpr[3] = cpu.gpr[4] + static_cast<uint32_t>(100);
    // 0x02402A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A44);
    // 0x02402A48: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402A48}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402A60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402A40;
        nwii::runtime::batch_fault(cpu, 0x02402A40);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_169_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402A40: 0x38640064
    cpu.gpr[3] = cpu.gpr[4] + static_cast<uint32_t>(100);
    // 0x02402A44: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A44);
    // 0x02402A48: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402A48}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402A60, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402A40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402A40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402A40);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_169(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_169_p, cpu, memory);
}
// case 170: oris(inline)
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_170(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402A80: 0x64831234
    cpu.gpr[3] = cpu.gpr[4] | 305397760;
    // 0x02402A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A84);
    // 0x02402A88: 0x48000019
    cpu.pc = 0x02402A88;
    nwii::runtime::ppc::b(cpu, 0x02402AA0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402A80);
        throw;
    }
    cpu.instruction_count += 3;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_170(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402A80: 0x64831234
    cpu.gpr[3] = cpu.gpr[4] | 305397760;
    // 0x02402A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A84);
    // 0x02402A88: 0x48000019
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402A88}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402AA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402A80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402A80;
        nwii::runtime::batch_fault(cpu, 0x02402A80);
        throw;
    }
    cpu.instruction_count += 3;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_170_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402A80: 0x64831234
    cpu.gpr[3] = cpu.gpr[4] | 305397760;
    // 0x02402A84: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02402A84);
    // 0x02402A88: 0x48000019
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402A88}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402AA0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402A80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402A80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402A80);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void pc2_pin_170(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_170_p, cpu, memory);
}
// case 171: b
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_171(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402AC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402AC4: 0x4800002C
    cpu.pc = 0x02402AC4;
    nwii::runtime::ppc::b(cpu, 0x02402AF0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402AC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402AC0);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_171(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402AC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402AC4: 0x4800002C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402AC4}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402AF0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402AC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402AC0;
        nwii::runtime::batch_fault(cpu, 0x02402AC0);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_171_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402AC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402AC4: 0x4800002C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402AC4}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402AF0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402AC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402AC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402AC0);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_171(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_171_p, cpu, memory);
}
// case 172: bl
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_172(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402B00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B04: 0x4800002D
    cpu.pc = 0x02402B04;
    nwii::runtime::ppc::b(cpu, 0x02402B30, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402B00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402B00);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_172(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402B00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B04: 0x4800002D
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402B04}; nwii::runtime::ppc::nopc::b(nwii_v, 0x02402B30, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402B00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402B00;
        nwii::runtime::batch_fault(cpu, 0x02402B00);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_172_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402B00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B04: 0x4800002D
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402B04}; nwii::runtime::pin::ppc::nopc::b(nwii_v, 0x02402B30, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402B00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402B00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402B00);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_172(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_172_p, cpu, memory);
}
// case 173: bc.lt
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_173(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402B40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B44: 0x4180002C
    cpu.pc = 0x02402B44;
    nwii::runtime::ppc::bc(cpu, 0x02402B70, 12, 0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402B40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402B40);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_173(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402B40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B44: 0x4180002C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402B44}; nwii::runtime::ppc::nopc::bc(nwii_v, 0x02402B70, 12, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402B40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402B40;
        nwii::runtime::batch_fault(cpu, 0x02402B40);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_173_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402B40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B44: 0x4180002C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402B44}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x02402B70, 12, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402B40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402B40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402B40);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_173(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_173_p, cpu, memory);
}
// case 174: bc.ne.l
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_174(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402B80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B84: 0x4086FFED
    cpu.pc = 0x02402B84;
    nwii::runtime::ppc::bc(cpu, 0x02402B70, 4, 6, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402B80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402B80);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_174(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402B80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B84: 0x4086FFED
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402B84}; nwii::runtime::ppc::nopc::bc(nwii_v, 0x02402B70, 4, 6, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402B80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402B80;
        nwii::runtime::batch_fault(cpu, 0x02402B80);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_174_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402B80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402B84: 0x4086FFED
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402B84}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x02402B70, 4, 6, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402B80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402B80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402B80);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_174(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_174_p, cpu, memory);
}
// case 175: bdnz
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_175(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402BC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402BC4: 0x4200001C
    cpu.pc = 0x02402BC4;
    nwii::runtime::ppc::bc(cpu, 0x02402BE0, 16, 0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402BC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402BC0);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_175(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402BC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402BC4: 0x4200001C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402BC4}; nwii::runtime::ppc::nopc::bc(nwii_v, 0x02402BE0, 16, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402BC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402BC0;
        nwii::runtime::batch_fault(cpu, 0x02402BC0);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_175_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402BC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402BC4: 0x4200001C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402BC4}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x02402BE0, 16, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402BC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402BC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402BC0);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_175(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_175_p, cpu, memory);
}
// case 176: bdz.eq
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_176(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402C00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C04: 0x4142001C
    cpu.pc = 0x02402C04;
    nwii::runtime::ppc::bc(cpu, 0x02402C20, 10, 2, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402C00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402C00);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_176(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402C00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C04: 0x4142001C
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402C04}; nwii::runtime::ppc::nopc::bc(nwii_v, 0x02402C20, 10, 2, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402C00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402C00;
        nwii::runtime::batch_fault(cpu, 0x02402C00);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_176_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402C00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C04: 0x4142001C
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402C04}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x02402C20, 10, 2, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402C00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402C00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402C00);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_176(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_176_p, cpu, memory);
}
// case 177: bclr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_177(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402C40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C44: 0x4E800020
    cpu.pc = 0x02402C44;
    nwii::runtime::ppc::bclr(cpu, 0x14, 0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402C40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402C40);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_177(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402C40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C44: 0x4E800020
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402C44}; nwii::runtime::ppc::nopc::bclr(nwii_v, 0x14, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402C40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402C40;
        nwii::runtime::batch_fault(cpu, 0x02402C40);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_177_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402C40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C44: 0x4E800020
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402C44}; nwii::runtime::pin::ppc::nopc::bclr(nwii_v, 0x14, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402C40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402C40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402C40);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_177(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_177_p, cpu, memory);
}
// case 178: bclrl
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_178(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402C80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C84: 0x4E800021
    cpu.pc = 0x02402C84;
    nwii::runtime::ppc::bclr(cpu, 0x14, 0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402C80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402C80);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_178(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402C80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C84: 0x4E800021
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402C84}; nwii::runtime::ppc::nopc::bclr(nwii_v, 0x14, 0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402C80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402C80;
        nwii::runtime::batch_fault(cpu, 0x02402C80);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_178_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402C80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402C84: 0x4E800021
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402C84}; nwii::runtime::pin::ppc::nopc::bclr(nwii_v, 0x14, 0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402C80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402C80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402C80);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_178(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_178_p, cpu, memory);
}
// case 179: bnelr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_179(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402CC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402CC4: 0x4C820020
    cpu.pc = 0x02402CC4;
    nwii::runtime::ppc::bclr(cpu, 0x4, 2, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402CC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402CC0);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_179(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402CC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402CC4: 0x4C820020
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402CC4}; nwii::runtime::ppc::nopc::bclr(nwii_v, 0x4, 2, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402CC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402CC0;
        nwii::runtime::batch_fault(cpu, 0x02402CC0);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_179_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402CC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402CC4: 0x4C820020
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402CC4}; nwii::runtime::pin::ppc::nopc::bclr(nwii_v, 0x4, 2, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402CC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402CC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402CC0);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_179(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_179_p, cpu, memory);
}
// case 180: bdnzlr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_180(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402D00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D04: 0x4E000020
    cpu.pc = 0x02402D04;
    nwii::runtime::ppc::bclr(cpu, 0x10, 0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402D00);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402D00);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_180(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402D00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D04: 0x4E000020
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402D04}; nwii::runtime::ppc::nopc::bclr(nwii_v, 0x10, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402D00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402D00;
        nwii::runtime::batch_fault(cpu, 0x02402D00);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_180_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402D00: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D04: 0x4E000020
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402D04}; nwii::runtime::pin::ppc::nopc::bclr(nwii_v, 0x10, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402D00);
        throw;
    } catch (...) {
        cpu.pc = 0x02402D00;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402D00);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_180(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_180_p, cpu, memory);
}
// case 181: bctr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_181(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402D40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D44: 0x4E800420
    cpu.pc = 0x02402D44;
    nwii::runtime::ppc::bcctr(cpu, 0x14, 0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402D40);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402D40);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_181(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402D40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D44: 0x4E800420
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402D44}; nwii::runtime::ppc::nopc::bcctr(nwii_v, 0x14, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402D40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402D40;
        nwii::runtime::batch_fault(cpu, 0x02402D40);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_181_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402D40: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D44: 0x4E800420
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402D44}; nwii::runtime::pin::ppc::nopc::bcctr(nwii_v, 0x14, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402D40);
        throw;
    } catch (...) {
        cpu.pc = 0x02402D40;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402D40);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_181(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_181_p, cpu, memory);
}
// case 182: bctrl
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_182(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402D80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D84: 0x4E800421
    cpu.pc = 0x02402D84;
    nwii::runtime::ppc::bcctr(cpu, 0x14, 0, true);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402D80);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402D80);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_182(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402D80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D84: 0x4E800421
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402D84}; nwii::runtime::ppc::nopc::bcctr(nwii_v, 0x14, 0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402D80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402D80;
        nwii::runtime::batch_fault(cpu, 0x02402D80);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_182_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402D80: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402D84: 0x4E800421
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402D84}; nwii::runtime::pin::ppc::nopc::bcctr(nwii_v, 0x14, 0, true); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402D80);
        throw;
    } catch (...) {
        cpu.pc = 0x02402D80;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402D80);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_182(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_182_p, cpu, memory);
}
// case 183: beqctr
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_batched_183(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    try {
    // 0x02402DC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402DC4: 0x4D860420
    cpu.pc = 0x02402DC4;
    nwii::runtime::ppc::bcctr(cpu, 0xC, 6, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402DC0);
        throw;
    } catch (...) {
        nwii::runtime::batch_fault(cpu, 0x02402DC0);
        throw;
    }
    cpu.instruction_count += 2;
}
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" void pc2_lean_183(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402DC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402DC4: 0x4D860420
    { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x02402DC4}; nwii::runtime::ppc::nopc::bcctr(nwii_v, 0xC, 6, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu, 0x02402DC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402DC0;
        nwii::runtime::batch_fault(cpu, 0x02402DC0);
        throw;
    }
    cpu.instruction_count += 2;
    cpu.pc = nwii_next;
}
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void pc2_pin_183_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02402DC0: 0x3BDE0001
    cpu.gpr[30] = cpu.gpr[30] + static_cast<uint32_t>(1);
    // 0x02402DC4: 0x4D860420
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02402DC4}; nwii::runtime::pin::ppc::nopc::bcctr(nwii_v, 0xC, 6, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02402DC0);
        throw;
    } catch (...) {
        cpu.pc = 0x02402DC0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02402DC0);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void pc2_pin_183(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&pc2_pin_183_p, cpu, memory);
}

using Pc2Block = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);
extern const Pc2Block pc2_table[][3] = {
    {&pc2_batched_0, &pc2_lean_0, &pc2_pin_0},
    {&pc2_batched_1, &pc2_lean_1, &pc2_pin_1},
    {&pc2_batched_2, &pc2_lean_2, &pc2_pin_2},
    {&pc2_batched_3, &pc2_lean_3, &pc2_pin_3},
    {&pc2_batched_4, &pc2_lean_4, &pc2_pin_4},
    {&pc2_batched_5, &pc2_lean_5, &pc2_pin_5},
    {&pc2_batched_6, &pc2_lean_6, &pc2_pin_6},
    {&pc2_batched_7, &pc2_lean_7, &pc2_pin_7},
    {&pc2_batched_8, &pc2_lean_8, &pc2_pin_8},
    {&pc2_batched_9, &pc2_lean_9, &pc2_pin_9},
    {&pc2_batched_10, &pc2_lean_10, &pc2_pin_10},
    {&pc2_batched_11, &pc2_lean_11, &pc2_pin_11},
    {&pc2_batched_12, &pc2_lean_12, &pc2_pin_12},
    {&pc2_batched_13, &pc2_lean_13, &pc2_pin_13},
    {&pc2_batched_14, &pc2_lean_14, &pc2_pin_14},
    {&pc2_batched_15, &pc2_lean_15, &pc2_pin_15},
    {&pc2_batched_16, &pc2_lean_16, &pc2_pin_16},
    {&pc2_batched_17, &pc2_lean_17, &pc2_pin_17},
    {&pc2_batched_18, &pc2_lean_18, &pc2_pin_18},
    {&pc2_batched_19, &pc2_lean_19, &pc2_pin_19},
    {&pc2_batched_20, &pc2_lean_20, &pc2_pin_20},
    {&pc2_batched_21, &pc2_lean_21, &pc2_pin_21},
    {&pc2_batched_22, &pc2_lean_22, &pc2_pin_22},
    {&pc2_batched_23, &pc2_lean_23, &pc2_pin_23},
    {&pc2_batched_24, &pc2_lean_24, &pc2_pin_24},
    {&pc2_batched_25, &pc2_lean_25, &pc2_pin_25},
    {&pc2_batched_26, &pc2_lean_26, &pc2_pin_26},
    {&pc2_batched_27, &pc2_lean_27, &pc2_pin_27},
    {&pc2_batched_28, &pc2_lean_28, &pc2_pin_28},
    {&pc2_batched_29, &pc2_lean_29, &pc2_pin_29},
    {&pc2_batched_30, &pc2_lean_30, &pc2_pin_30},
    {&pc2_batched_31, &pc2_lean_31, &pc2_pin_31},
    {&pc2_batched_32, &pc2_lean_32, &pc2_pin_32},
    {&pc2_batched_33, &pc2_lean_33, &pc2_pin_33},
    {&pc2_batched_34, &pc2_lean_34, &pc2_pin_34},
    {&pc2_batched_35, &pc2_lean_35, &pc2_pin_35},
    {&pc2_batched_36, &pc2_lean_36, &pc2_pin_36},
    {&pc2_batched_37, &pc2_lean_37, &pc2_pin_37},
    {&pc2_batched_38, &pc2_lean_38, &pc2_pin_38},
    {&pc2_batched_39, &pc2_lean_39, &pc2_pin_39},
    {&pc2_batched_40, &pc2_lean_40, &pc2_pin_40},
    {&pc2_batched_41, &pc2_lean_41, &pc2_pin_41},
    {&pc2_batched_42, &pc2_lean_42, &pc2_pin_42},
    {&pc2_batched_43, &pc2_lean_43, &pc2_pin_43},
    {&pc2_batched_44, &pc2_lean_44, &pc2_pin_44},
    {&pc2_batched_45, &pc2_lean_45, &pc2_pin_45},
    {&pc2_batched_46, &pc2_lean_46, &pc2_pin_46},
    {&pc2_batched_47, &pc2_lean_47, &pc2_pin_47},
    {&pc2_batched_48, &pc2_lean_48, &pc2_pin_48},
    {&pc2_batched_49, &pc2_lean_49, &pc2_pin_49},
    {&pc2_batched_50, &pc2_lean_50, &pc2_pin_50},
    {&pc2_batched_51, &pc2_lean_51, &pc2_pin_51},
    {&pc2_batched_52, &pc2_lean_52, &pc2_pin_52},
    {&pc2_batched_53, &pc2_lean_53, &pc2_pin_53},
    {&pc2_batched_54, &pc2_lean_54, &pc2_pin_54},
    {&pc2_batched_55, &pc2_lean_55, &pc2_pin_55},
    {&pc2_batched_56, &pc2_lean_56, &pc2_pin_56},
    {&pc2_batched_57, &pc2_lean_57, &pc2_pin_57},
    {&pc2_batched_58, &pc2_lean_58, &pc2_pin_58},
    {&pc2_batched_59, &pc2_lean_59, &pc2_pin_59},
    {&pc2_batched_60, &pc2_lean_60, &pc2_pin_60},
    {&pc2_batched_61, &pc2_lean_61, &pc2_pin_61},
    {&pc2_batched_62, &pc2_lean_62, &pc2_pin_62},
    {&pc2_batched_63, &pc2_lean_63, &pc2_pin_63},
    {&pc2_batched_64, &pc2_lean_64, &pc2_pin_64},
    {&pc2_batched_65, &pc2_lean_65, &pc2_pin_65},
    {&pc2_batched_66, &pc2_lean_66, &pc2_pin_66},
    {&pc2_batched_67, &pc2_lean_67, &pc2_pin_67},
    {&pc2_batched_68, &pc2_lean_68, &pc2_pin_68},
    {&pc2_batched_69, &pc2_lean_69, &pc2_pin_69},
    {&pc2_batched_70, &pc2_lean_70, &pc2_pin_70},
    {&pc2_batched_71, &pc2_lean_71, &pc2_pin_71},
    {&pc2_batched_72, &pc2_lean_72, &pc2_pin_72},
    {&pc2_batched_73, &pc2_lean_73, &pc2_pin_73},
    {&pc2_batched_74, &pc2_lean_74, &pc2_pin_74},
    {&pc2_batched_75, &pc2_lean_75, &pc2_pin_75},
    {&pc2_batched_76, &pc2_lean_76, &pc2_pin_76},
    {&pc2_batched_77, &pc2_lean_77, &pc2_pin_77},
    {&pc2_batched_78, &pc2_lean_78, &pc2_pin_78},
    {&pc2_batched_79, &pc2_lean_79, &pc2_pin_79},
    {&pc2_batched_80, &pc2_lean_80, &pc2_pin_80},
    {&pc2_batched_81, &pc2_lean_81, &pc2_pin_81},
    {&pc2_batched_82, &pc2_lean_82, &pc2_pin_82},
    {&pc2_batched_83, &pc2_lean_83, &pc2_pin_83},
    {&pc2_batched_84, &pc2_lean_84, &pc2_pin_84},
    {&pc2_batched_85, &pc2_lean_85, &pc2_pin_85},
    {&pc2_batched_86, &pc2_lean_86, &pc2_pin_86},
    {&pc2_batched_87, &pc2_lean_87, &pc2_pin_87},
    {&pc2_batched_88, &pc2_lean_88, &pc2_pin_88},
    {&pc2_batched_89, &pc2_lean_89, &pc2_pin_89},
    {&pc2_batched_90, &pc2_lean_90, &pc2_pin_90},
    {&pc2_batched_91, &pc2_lean_91, &pc2_pin_91},
    {&pc2_batched_92, &pc2_lean_92, &pc2_pin_92},
    {&pc2_batched_93, &pc2_lean_93, &pc2_pin_93},
    {&pc2_batched_94, &pc2_lean_94, &pc2_pin_94},
    {&pc2_batched_95, &pc2_lean_95, &pc2_pin_95},
    {&pc2_batched_96, &pc2_lean_96, &pc2_pin_96},
    {&pc2_batched_97, &pc2_lean_97, &pc2_pin_97},
    {&pc2_batched_98, &pc2_lean_98, &pc2_pin_98},
    {&pc2_batched_99, &pc2_lean_99, &pc2_pin_99},
    {&pc2_batched_100, &pc2_lean_100, &pc2_pin_100},
    {&pc2_batched_101, &pc2_lean_101, &pc2_pin_101},
    {&pc2_batched_102, &pc2_lean_102, &pc2_pin_102},
    {&pc2_batched_103, &pc2_lean_103, &pc2_pin_103},
    {&pc2_batched_104, &pc2_lean_104, &pc2_pin_104},
    {&pc2_batched_105, &pc2_lean_105, &pc2_pin_105},
    {&pc2_batched_106, &pc2_lean_106, &pc2_pin_106},
    {&pc2_batched_107, &pc2_lean_107, &pc2_pin_107},
    {&pc2_batched_108, &pc2_lean_108, &pc2_pin_108},
    {&pc2_batched_109, &pc2_lean_109, &pc2_pin_109},
    {&pc2_batched_110, &pc2_lean_110, &pc2_pin_110},
    {&pc2_batched_111, &pc2_lean_111, &pc2_pin_111},
    {&pc2_batched_112, &pc2_lean_112, &pc2_pin_112},
    {&pc2_batched_113, &pc2_lean_113, &pc2_pin_113},
    {&pc2_batched_114, &pc2_lean_114, &pc2_pin_114},
    {&pc2_batched_115, &pc2_lean_115, &pc2_pin_115},
    {&pc2_batched_116, &pc2_lean_116, &pc2_pin_116},
    {&pc2_batched_117, &pc2_lean_117, &pc2_pin_117},
    {&pc2_batched_118, &pc2_lean_118, &pc2_pin_118},
    {&pc2_batched_119, &pc2_lean_119, &pc2_pin_119},
    {&pc2_batched_120, &pc2_lean_120, &pc2_pin_120},
    {&pc2_batched_121, &pc2_lean_121, &pc2_pin_121},
    {&pc2_batched_122, &pc2_lean_122, &pc2_pin_122},
    {&pc2_batched_123, &pc2_lean_123, &pc2_pin_123},
    {&pc2_batched_124, &pc2_lean_124, &pc2_pin_124},
    {&pc2_batched_125, &pc2_lean_125, &pc2_pin_125},
    {&pc2_batched_126, &pc2_lean_126, &pc2_pin_126},
    {&pc2_batched_127, &pc2_lean_127, &pc2_pin_127},
    {&pc2_batched_128, &pc2_lean_128, &pc2_pin_128},
    {&pc2_batched_129, &pc2_lean_129, &pc2_pin_129},
    {&pc2_batched_130, &pc2_lean_130, &pc2_pin_130},
    {&pc2_batched_131, &pc2_lean_131, &pc2_pin_131},
    {&pc2_batched_132, &pc2_lean_132, &pc2_pin_132},
    {&pc2_batched_133, &pc2_lean_133, &pc2_pin_133},
    {&pc2_batched_134, &pc2_lean_134, &pc2_pin_134},
    {&pc2_batched_135, &pc2_lean_135, &pc2_pin_135},
    {&pc2_batched_136, &pc2_lean_136, &pc2_pin_136},
    {&pc2_batched_137, &pc2_lean_137, &pc2_pin_137},
    {&pc2_batched_138, &pc2_lean_138, &pc2_pin_138},
    {&pc2_batched_139, &pc2_lean_139, &pc2_pin_139},
    {&pc2_batched_140, &pc2_lean_140, &pc2_pin_140},
    {&pc2_batched_141, &pc2_lean_141, &pc2_pin_141},
    {&pc2_batched_142, &pc2_lean_142, &pc2_pin_142},
    {&pc2_batched_143, &pc2_lean_143, &pc2_pin_143},
    {&pc2_batched_144, &pc2_lean_144, &pc2_pin_144},
    {&pc2_batched_145, &pc2_lean_145, &pc2_pin_145},
    {&pc2_batched_146, &pc2_lean_146, &pc2_pin_146},
    {&pc2_batched_147, &pc2_lean_147, &pc2_pin_147},
    {&pc2_batched_148, &pc2_lean_148, &pc2_pin_148},
    {&pc2_batched_149, &pc2_lean_149, &pc2_pin_149},
    {&pc2_batched_150, &pc2_lean_150, &pc2_pin_150},
    {&pc2_batched_151, &pc2_lean_151, &pc2_pin_151},
    {&pc2_batched_152, &pc2_lean_152, &pc2_pin_152},
    {&pc2_batched_153, &pc2_lean_153, &pc2_pin_153},
    {&pc2_batched_154, &pc2_lean_154, &pc2_pin_154},
    {&pc2_batched_155, &pc2_lean_155, &pc2_pin_155},
    {&pc2_batched_156, &pc2_lean_156, &pc2_pin_156},
    {&pc2_batched_157, &pc2_lean_157, &pc2_pin_157},
    {&pc2_batched_158, &pc2_lean_158, &pc2_pin_158},
    {&pc2_batched_159, &pc2_lean_159, &pc2_pin_159},
    {&pc2_batched_160, &pc2_lean_160, &pc2_pin_160},
    {&pc2_batched_161, &pc2_lean_161, &pc2_pin_161},
    {&pc2_batched_162, &pc2_lean_162, &pc2_pin_162},
    {&pc2_batched_163, &pc2_lean_163, &pc2_pin_163},
    {&pc2_batched_164, &pc2_lean_164, &pc2_pin_164},
    {&pc2_batched_165, &pc2_lean_165, &pc2_pin_165},
    {&pc2_batched_166, &pc2_lean_166, &pc2_pin_166},
    {&pc2_batched_167, &pc2_lean_167, &pc2_pin_167},
    {&pc2_batched_168, &pc2_lean_168, &pc2_pin_168},
    {&pc2_batched_169, &pc2_lean_169, &pc2_pin_169},
    {&pc2_batched_170, &pc2_lean_170, &pc2_pin_170},
    {&pc2_batched_171, &pc2_lean_171, &pc2_pin_171},
    {&pc2_batched_172, &pc2_lean_172, &pc2_pin_172},
    {&pc2_batched_173, &pc2_lean_173, &pc2_pin_173},
    {&pc2_batched_174, &pc2_lean_174, &pc2_pin_174},
    {&pc2_batched_175, &pc2_lean_175, &pc2_pin_175},
    {&pc2_batched_176, &pc2_lean_176, &pc2_pin_176},
    {&pc2_batched_177, &pc2_lean_177, &pc2_pin_177},
    {&pc2_batched_178, &pc2_lean_178, &pc2_pin_178},
    {&pc2_batched_179, &pc2_lean_179, &pc2_pin_179},
    {&pc2_batched_180, &pc2_lean_180, &pc2_pin_180},
    {&pc2_batched_181, &pc2_lean_181, &pc2_pin_181},
    {&pc2_batched_182, &pc2_lean_182, &pc2_pin_182},
    {&pc2_batched_183, &pc2_lean_183, &pc2_pin_183},
};
extern const unsigned pc2_table_size = 184;
