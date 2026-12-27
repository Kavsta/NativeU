// case 0: cmpw beq
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400000: 0x7C032000
    cpu.pc = 0x02400000;
    nwii::runtime::pin::ppc::cmp(cpu, 0, 3, 4);
    // 0x02400004: 0x41820008
    cpu.pc = 0x02400004;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240000C, 12, 2, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_0_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400000: 0x7C032000
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400000}; nwii::runtime::pin::ppc::nopc::cmp(nwii_v, 0, 3, 4); }
    // 0x02400004: 0x41820008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400004}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240000C, 12, 2, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_0_p, cpu, memory);
}
// case 1: cmpwi cr5 bgt
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400020: 0x2E83FFFF
    cpu.pc = 0x02400020;
    nwii::runtime::pin::ppc::cmpi(cpu, 5, 3, -1);
    // 0x02400024: 0x41950008
    cpu.pc = 0x02400024;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240002C, 12, 21, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400020);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400020);
        throw;
    }
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_1_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400020: 0x2E83FFFF
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400020}; nwii::runtime::pin::ppc::nopc::cmpi(nwii_v, 5, 3, -1); }
    // 0x02400024: 0x41950008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400024}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240002C, 12, 21, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400020);
        throw;
    } catch (...) {
        cpu.pc = 0x02400020;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400020);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_1_p, cpu, memory);
}
// case 2: cmplw cr7 blt
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400040: 0x7F832040
    cpu.pc = 0x02400040;
    nwii::runtime::pin::ppc::cmpl(cpu, 7, 3, 4);
    // 0x02400044: 0x419C0008
    cpu.pc = 0x02400044;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240004C, 12, 28, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_2_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400040: 0x7F832040
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400040}; nwii::runtime::pin::ppc::nopc::cmpl(nwii_v, 7, 3, 4); }
    // 0x02400044: 0x419C0008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400044}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240004C, 12, 28, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_2_p, cpu, memory);
}
// case 3: cmplwi bne
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400060: 0x28038000
    cpu.pc = 0x02400060;
    nwii::runtime::pin::ppc::cmpli(cpu, 0, 3, 32768);
    // 0x02400064: 0x40820008
    cpu.pc = 0x02400064;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240006C, 4, 2, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400060);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400060);
        throw;
    }
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_3_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400060: 0x28038000
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400060}; nwii::runtime::pin::ppc::nopc::cmpli(nwii_v, 0, 3, 32768); }
    // 0x02400064: 0x40820008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400064}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240006C, 4, 2, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400060);
        throw;
    } catch (...) {
        cpu.pc = 0x02400060;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400060);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_3_p, cpu, memory);
}
// case 4: cmpw bso
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400080: 0x7C032000
    cpu.pc = 0x02400080;
    nwii::runtime::pin::ppc::cmp(cpu, 0, 3, 4);
    // 0x02400084: 0x41830008
    cpu.pc = 0x02400084;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240008C, 12, 3, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_4_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400080: 0x7C032000
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400080}; nwii::runtime::pin::ppc::nopc::cmp(nwii_v, 0, 3, 4); }
    // 0x02400084: 0x41830008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400084}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240008C, 12, 3, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_4_p, cpu, memory);
}
// case 5: cmpwi cr1 bns
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024000A0: 0x2C840007
    cpu.pc = 0x024000A0;
    nwii::runtime::pin::ppc::cmpi(cpu, 1, 4, 7);
    // 0x024000A4: 0x40870008
    cpu.pc = 0x024000A4;
    nwii::runtime::pin::ppc::bc(cpu, 0x024000AC, 4, 7, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000A0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000A0);
        throw;
    }
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_5_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024000A0: 0x2C840007
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000A0}; nwii::runtime::pin::ppc::nopc::cmpi(nwii_v, 1, 4, 7); }
    // 0x024000A4: 0x40870008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000A4}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x024000AC, 4, 7, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000A0);
        throw;
    } catch (...) {
        cpu.pc = 0x024000A0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000A0);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_5_p, cpu, memory);
}
// case 6: add. beq
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024000C0: 0x7CA32215
    cpu.pc = 0x024000C0;
    nwii::runtime::pin::ppc::add(cpu, 5, 3, 4, true);
    // 0x024000C4: 0x41820008
    cpu.pc = 0x024000C4;
    nwii::runtime::pin::ppc::bc(cpu, 0x024000CC, 12, 2, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_6_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024000C0: 0x7CA32215
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000C0}; nwii::runtime::pin::ppc::nopc::add(nwii_v, 5, 3, 4, true); }
    // 0x024000C4: 0x41820008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000C4}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x024000CC, 12, 2, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_6_p, cpu, memory);
}
// case 7: add. bso
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024000E0: 0x7CA32215
    cpu.pc = 0x024000E0;
    nwii::runtime::pin::ppc::add(cpu, 5, 3, 4, true);
    // 0x024000E4: 0x41830008
    cpu.pc = 0x024000E4;
    nwii::runtime::pin::ppc::bc(cpu, 0x024000EC, 12, 3, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000E0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000E0);
        throw;
    }
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_7_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024000E0: 0x7CA32215
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000E0}; nwii::runtime::pin::ppc::nopc::add(nwii_v, 5, 3, 4, true); }
    // 0x024000E4: 0x41830008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024000E4}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x024000EC, 12, 3, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024000E0);
        throw;
    } catch (...) {
        cpu.pc = 0x024000E0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024000E0);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_7_p, cpu, memory);
}
// case 8: rlwinm. beq
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400100: 0x5465077B
    cpu.pc = 0x02400100;
    nwii::runtime::pin::ppc::rlwinm(cpu, 5, 3, 0, 29, 29, true);
    // 0x02400104: 0x41820008
    cpu.pc = 0x02400104;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240010C, 12, 2, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_8_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400100: 0x5465077B
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400100}; nwii::runtime::pin::ppc::nopc::rlwinm(nwii_v, 5, 3, 0, 29, 29, true); }
    // 0x02400104: 0x41820008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400104}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240010C, 12, 2, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_8_p, cpu, memory);
}
// case 9: and. blt
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400120: 0x7C652039
    cpu.pc = 0x02400120;
    nwii::runtime::pin::ppc::and_(cpu, 5, 3, 4, true);
    // 0x02400124: 0x41800008
    cpu.pc = 0x02400124;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240012C, 12, 0, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400120);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400120);
        throw;
    }
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_9_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400120: 0x7C652039
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400120}; nwii::runtime::pin::ppc::nopc::and_(nwii_v, 5, 3, 4, true); }
    // 0x02400124: 0x41800008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400124}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240012C, 12, 0, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400120);
        throw;
    } catch (...) {
        cpu.pc = 0x02400120;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400120);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_9_p, cpu, memory);
}
// case 10: or. bgt
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400140: 0x7C652379
    cpu.pc = 0x02400140;
    nwii::runtime::pin::ppc::or_(cpu, 5, 3, 4, true);
    // 0x02400144: 0x41810008
    cpu.pc = 0x02400144;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240014C, 12, 1, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_10_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400140: 0x7C652379
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400140}; nwii::runtime::pin::ppc::nopc::or_(nwii_v, 5, 3, 4, true); }
    // 0x02400144: 0x41810008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400144}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240014C, 12, 1, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_10_p, cpu, memory);
}
// case 11: subf. bso
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400160: 0x7CA32051
    cpu.pc = 0x02400160;
    nwii::runtime::pin::ppc::subf(cpu, 5, 3, 4, true);
    // 0x02400164: 0x41830008
    cpu.pc = 0x02400164;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240016C, 12, 3, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400160);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400160);
        throw;
    }
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_11_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400160: 0x7CA32051
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400160}; nwii::runtime::pin::ppc::nopc::subf(nwii_v, 5, 3, 4, true); }
    // 0x02400164: 0x41830008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400164}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240016C, 12, 3, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x02400160);
        throw;
    } catch (...) {
        cpu.pc = 0x02400160;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x02400160);
        throw;
    }
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_11_p, cpu, memory);
}
// case 12: addic. bne
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x02400180: 0x34A3FFFF
    cpu.pc = 0x02400180;
    nwii::runtime::pin::ppc::addic(cpu, 5, 3, -1, true);
    // 0x02400184: 0x40820008
    cpu.pc = 0x02400184;
    nwii::runtime::pin::ppc::bc(cpu, 0x0240018C, 4, 2, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_12_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400180: 0x34A3FFFF
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400180}; nwii::runtime::pin::ppc::nopc::addic(nwii_v, 5, 3, -1, true); }
    // 0x02400184: 0x40820008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x02400184}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x0240018C, 4, 2, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_12_p, cpu, memory);
}
// case 13: lwarx stwcx. bne
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024001A0: 0x7CA0A028
    cpu.pc = 0x024001A0;
    nwii::runtime::pin::ppc::lwarx(cpu, memory, 5, 0, 20);
    // 0x024001A4: 0x7C60A12D
    cpu.pc = 0x024001A4;
    nwii::runtime::pin::ppc::stwcx(cpu, memory, 3, 0, 20);
    // 0x024001A8: 0x40820008
    cpu.pc = 0x024001A8;
    nwii::runtime::pin::ppc::bc(cpu, 0x024001B0, 4, 2, false);
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        if (fault.pc != 0) cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024001A0);
        throw;
    } catch (...) {
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024001A0);
        throw;
    }
    cpu.account(3);
    cpu.flush_exit(3);
}

extern "C" void so_on_pin_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_13_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024001A0: 0x7CA0A028
    cpu.pc = 0x024001A0;
    nwii::runtime::pin::ppc::lwarx(cpu, memory, 5, 0, 20);
    // 0x024001A4: 0x7C60A12D
    cpu.pc = 0x024001A4;
    nwii::runtime::pin::ppc::stwcx(cpu, memory, 3, 0, 20);
    // 0x024001A8: 0x40820008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024001A8}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x024001B0, 4, 2, false); nwii_next = nwii_v.pc; }
    } catch (const nwii::runtime::GuestFault& fault) {
        cpu.flush_fault();
        cpu.pc = fault.pc;
        nwii::runtime::batch_fault(cpu.real, 0x024001A0);
        throw;
    } catch (...) {
        cpu.pc = 0x024001A0;
        cpu.flush_fault();
        nwii::runtime::batch_fault(cpu.real, 0x024001A0);
        throw;
    }
    cpu.account(3);
    cpu.pc = nwii_next;
    cpu.flush_exit(3);
}

extern "C" void so_on_pc2_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_13_p, cpu, memory);
}
// case 14: stwcx. alone bso
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pin_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    try {
    // 0x024001C0: 0x7C60A12D
    cpu.pc = 0x024001C0;
    nwii::runtime::pin::ppc::stwcx(cpu, memory, 3, 0, 20);
    // 0x024001C4: 0x41830008
    cpu.pc = 0x024001C4;
    nwii::runtime::pin::ppc::bc(cpu, 0x024001CC, 12, 3, false);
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
    cpu.account(2);
    cpu.flush_exit(2);
}

extern "C" void so_on_pin_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pin_14_p, cpu, memory);
}
#define NWII_SO_STATIC 1
#include "runtime/pinned_args.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void so_on_pc2_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x024001C0: 0x7C60A12D
    cpu.pc = 0x024001C0;
    nwii::runtime::pin::ppc::stwcx(cpu, memory, 3, 0, 20);
    // 0x024001C4: 0x41830008
    { nwii::runtime::pin::ppc::nopc::Ctx nwii_v{cpu, 0x024001C4}; nwii::runtime::pin::ppc::nopc::bc(nwii_v, 0x024001CC, 12, 3, false); nwii_next = nwii_v.pc; }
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
    cpu.account(2);
    cpu.pc = nwii_next;
    cpu.flush_exit(2);
}

extern "C" void so_on_pc2_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&so_on_pc2_14_p, cpu, memory);
}

using SoBlock = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);
extern const SoBlock so_on_table[][2] = {
    {&so_on_pin_0, &so_on_pc2_0},
    {&so_on_pin_1, &so_on_pc2_1},
    {&so_on_pin_2, &so_on_pc2_2},
    {&so_on_pin_3, &so_on_pc2_3},
    {&so_on_pin_4, &so_on_pc2_4},
    {&so_on_pin_5, &so_on_pc2_5},
    {&so_on_pin_6, &so_on_pc2_6},
    {&so_on_pin_7, &so_on_pc2_7},
    {&so_on_pin_8, &so_on_pc2_8},
    {&so_on_pin_9, &so_on_pc2_9},
    {&so_on_pin_10, &so_on_pc2_10},
    {&so_on_pin_11, &so_on_pc2_11},
    {&so_on_pin_12, &so_on_pc2_12},
    {&so_on_pin_13, &so_on_pc2_13},
    {&so_on_pin_14, &so_on_pc2_14},
};
