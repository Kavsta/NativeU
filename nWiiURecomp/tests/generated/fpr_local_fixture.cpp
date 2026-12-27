// case 0: single chain
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400000};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400000: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400000}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400004: 0xC0540004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400004}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400008: 0xEC6100B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400008}; nwii::runtime::pin::leaf::ppc::nopc::fmuls(nwii_v, 3, 1, 2); }
    // 0x0240000C: 0xEC83082A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240000C}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 4, 3, 1); }
    // 0x02400010: 0xECA41028
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400010}; nwii::runtime::pin::leaf::ppc::nopc::fsubs(nwii_v, 5, 4, 2); }
    // 0x02400014: 0xECC51824
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400014}; nwii::runtime::pin::leaf::ppc::nopc::fdivs(nwii_v, 6, 5, 3); }
    // 0x02400018: 0xD0D40008
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400018}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 6, 20, 8); }
    // 0x0240001C: 0xD094000C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240001C}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 4, 20, 12); }
    // 0x02400020: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400020);
    // 0x02400024: 0x48000059
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400024}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240007C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_leaf_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_0_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_0_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400000};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400000: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400000}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400004: 0xC0540004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400004}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400008: 0xEC6100B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400008}; nwii::runtime::pin::leaff::ppc::nopc::fmuls(nwii_v, 3, 1, 2); }
    // 0x0240000C: 0xEC83082A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240000C}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 4, 3, 1); }
    // 0x02400010: 0xECA41028
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400010}; nwii::runtime::pin::leaff::ppc::nopc::fsubs(nwii_v, 5, 4, 2); }
    // 0x02400014: 0xECC51824
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400014}; nwii::runtime::pin::leaff::ppc::nopc::fdivs(nwii_v, 6, 5, 3); }
    // 0x02400018: 0xD0D40008
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400018}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 6, 20, 8); }
    // 0x0240001C: 0xD094000C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240001C}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 4, 20, 12); }
    // 0x02400020: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400020);
    // 0x02400024: 0x48000059
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400024}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240007C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_fpr_0(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_0_p, cpu, memory);
}
// case 1: single on register inputs
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400080};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400080: 0xEC6100B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400080}; nwii::runtime::pin::leaf::ppc::nopc::fmuls(nwii_v, 3, 1, 2); }
    // 0x02400084: 0xEC83382A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400084}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 4, 3, 7); }
    // 0x02400088: 0xEC644028
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400088}; nwii::runtime::pin::leaf::ppc::nopc::fsubs(nwii_v, 3, 4, 8); }
    // 0x0240008C: 0xED231824
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240008C}; nwii::runtime::pin::leaf::ppc::nopc::fdivs(nwii_v, 9, 3, 3); }
    // 0x02400090: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400090);
    // 0x02400094: 0x48000069
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400094}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024000FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(6);
    cpu.pc = nwii_next;
    cpu.flush_exit(6);
}

extern "C" void fl_leaf_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_1_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_1_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400080};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400080: 0xEC6100B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400080}; nwii::runtime::pin::leaff::ppc::nopc::fmuls(nwii_v, 3, 1, 2); }
    // 0x02400084: 0xEC83382A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400084}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 4, 3, 7); }
    // 0x02400088: 0xEC644028
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400088}; nwii::runtime::pin::leaff::ppc::nopc::fsubs(nwii_v, 3, 4, 8); }
    // 0x0240008C: 0xED231824
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240008C}; nwii::runtime::pin::leaff::ppc::nopc::fdivs(nwii_v, 9, 3, 3); }
    // 0x02400090: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400090);
    // 0x02400094: 0x48000069
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400094}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024000FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(6);
    cpu.pc = nwii_next;
    cpu.flush_exit(6);
}

extern "C" void fl_fpr_1(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_1_p, cpu, memory);
}
// case 2: double chain
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400100};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400100: 0xC8340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400100}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 1, 20, 0); }
    // 0x02400104: 0xC8540008
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400104}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 2, 20, 8); }
    // 0x02400108: 0xFC6100B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400108}; nwii::runtime::pin::leaf::ppc::nopc::fmul(nwii_v, 3, 1, 2); }
    // 0x0240010C: 0xFC83082A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240010C}; nwii::runtime::pin::leaf::ppc::nopc::fadd(nwii_v, 4, 3, 1); }
    // 0x02400110: 0xFCA41028
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400110}; nwii::runtime::pin::leaf::ppc::nopc::fsub(nwii_v, 5, 4, 2); }
    // 0x02400114: 0xFCC51824
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400114}; nwii::runtime::pin::leaf::ppc::nopc::fdiv(nwii_v, 6, 5, 3); }
    // 0x02400118: 0xD8D40010
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400118}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 6, 20, 16); }
    // 0x0240011C: 0xD8740018
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240011C}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 3, 20, 24); }
    // 0x02400120: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400120);
    // 0x02400124: 0x48000059
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400124}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240017C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_leaf_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_2_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_2_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400100};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400100: 0xC8340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400100}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 1, 20, 0); }
    // 0x02400104: 0xC8540008
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400104}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 2, 20, 8); }
    // 0x02400108: 0xFC6100B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400108}; nwii::runtime::pin::leaff::ppc::nopc::fmul(nwii_v, 3, 1, 2); }
    // 0x0240010C: 0xFC83082A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240010C}; nwii::runtime::pin::leaff::ppc::nopc::fadd(nwii_v, 4, 3, 1); }
    // 0x02400110: 0xFCA41028
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400110}; nwii::runtime::pin::leaff::ppc::nopc::fsub(nwii_v, 5, 4, 2); }
    // 0x02400114: 0xFCC51824
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400114}; nwii::runtime::pin::leaff::ppc::nopc::fdiv(nwii_v, 6, 5, 3); }
    // 0x02400118: 0xD8D40010
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400118}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 6, 20, 16); }
    // 0x0240011C: 0xD8740018
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240011C}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 3, 20, 24); }
    // 0x02400120: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400120);
    // 0x02400124: 0x48000059
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400124}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240017C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_fpr_2(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_2_p, cpu, memory);
}
// case 3: single fma forms
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400180};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400180: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400180}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400184: 0xC0540004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400184}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400188: 0xC0740008
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400188}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 3, 20, 8); }
    // 0x0240018C: 0xEC8118BA
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240018C}; nwii::runtime::pin::leaf::ppc::nopc::fmadds(nwii_v, 4, 1, 3, 2); }
    // 0x02400190: 0xECA408B8
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400190}; nwii::runtime::pin::leaf::ppc::nopc::fmsubs(nwii_v, 5, 4, 1, 2); }
    // 0x02400194: 0xECC520F8
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400194}; nwii::runtime::pin::leaf::ppc::nopc::fmsubs(nwii_v, 6, 5, 4, 3); }
    // 0x02400198: 0xECE6287C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400198}; nwii::runtime::pin::leaf::ppc::nopc::fnmsubs(nwii_v, 7, 6, 5, 1); }
    // 0x0240019C: 0xD0F4000C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240019C}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 7, 20, 12); }
    // 0x024001A0: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001A0);
    // 0x024001A4: 0x48000059
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024001A4}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024001FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_leaf_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_3_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_3_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400180};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400180: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400180}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400184: 0xC0540004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400184}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400188: 0xC0740008
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400188}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 3, 20, 8); }
    // 0x0240018C: 0xEC8118BA
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240018C}; nwii::runtime::pin::leaff::ppc::nopc::fmadds(nwii_v, 4, 1, 3, 2); }
    // 0x02400190: 0xECA408B8
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400190}; nwii::runtime::pin::leaff::ppc::nopc::fmsubs(nwii_v, 5, 4, 1, 2); }
    // 0x02400194: 0xECC520F8
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400194}; nwii::runtime::pin::leaff::ppc::nopc::fmsubs(nwii_v, 6, 5, 4, 3); }
    // 0x02400198: 0xECE6287C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400198}; nwii::runtime::pin::leaff::ppc::nopc::fnmsubs(nwii_v, 7, 6, 5, 1); }
    // 0x0240019C: 0xD0F4000C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240019C}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 7, 20, 12); }
    // 0x024001A0: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024001A0);
    // 0x024001A4: 0x48000059
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024001A4}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024001FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_fpr_3(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_3_p, cpu, memory);
}
// case 4: double fma forms
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400200};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400200: 0xC8340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400200}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 1, 20, 0); }
    // 0x02400204: 0xFC8118BA
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400204}; nwii::runtime::pin::leaf::ppc::nopc::fmadd(nwii_v, 4, 1, 3, 2); }
    // 0x02400208: 0xFCA408B8
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400208}; nwii::runtime::pin::leaf::ppc::nopc::fmsub(nwii_v, 5, 4, 1, 2); }
    // 0x0240020C: 0xFCC520F8
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240020C}; nwii::runtime::pin::leaf::ppc::nopc::fmsub(nwii_v, 6, 5, 4, 3); }
    // 0x02400210: 0xFCE6287C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400210}; nwii::runtime::pin::leaf::ppc::nopc::fnmsub(nwii_v, 7, 6, 5, 1); }
    // 0x02400214: 0xD8F40010
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400214}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 7, 20, 16); }
    // 0x02400218: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400218);
    // 0x0240021C: 0x48000061
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240021C}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240027C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_leaf_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_4_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_4_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400200};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400200: 0xC8340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400200}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 1, 20, 0); }
    // 0x02400204: 0xFC8118BA
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400204}; nwii::runtime::pin::leaff::ppc::nopc::fmadd(nwii_v, 4, 1, 3, 2); }
    // 0x02400208: 0xFCA408B8
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400208}; nwii::runtime::pin::leaff::ppc::nopc::fmsub(nwii_v, 5, 4, 1, 2); }
    // 0x0240020C: 0xFCC520F8
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240020C}; nwii::runtime::pin::leaff::ppc::nopc::fmsub(nwii_v, 6, 5, 4, 3); }
    // 0x02400210: 0xFCE6287C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400210}; nwii::runtime::pin::leaff::ppc::nopc::fnmsub(nwii_v, 7, 6, 5, 1); }
    // 0x02400214: 0xD8F40010
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400214}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 7, 20, 16); }
    // 0x02400218: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400218);
    // 0x0240021C: 0x48000061
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240021C}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240027C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_fpr_4(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_4_p, cpu, memory);
}
// case 5: mixed single / double
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400280};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400280: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400280}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400284: 0xC8540008
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400284}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 2, 20, 8); }
    // 0x02400288: 0xEC61102A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400288}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 3, 1, 2); }
    // 0x0240028C: 0xFC8300B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240028C}; nwii::runtime::pin::leaf::ppc::nopc::fmul(nwii_v, 4, 3, 2); }
    // 0x02400290: 0xECA40828
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400290}; nwii::runtime::pin::leaf::ppc::nopc::fsubs(nwii_v, 5, 4, 1); }
    // 0x02400294: 0xFCC02018
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400294}; nwii::runtime::pin::leaf::ppc::nopc::frsp(nwii_v, 6, 4); }
    // 0x02400298: 0xD0B40004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400298}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 5, 20, 4); }
    // 0x0240029C: 0xD8D40010
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240029C}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 6, 20, 16); }
    // 0x024002A0: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002A0);
    // 0x024002A4: 0x48000059
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024002A4}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024002FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_leaf_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_5_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_5_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400280};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400280: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400280}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400284: 0xC8540008
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400284}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 2, 20, 8); }
    // 0x02400288: 0xEC61102A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400288}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 3, 1, 2); }
    // 0x0240028C: 0xFC8300B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240028C}; nwii::runtime::pin::leaff::ppc::nopc::fmul(nwii_v, 4, 3, 2); }
    // 0x02400290: 0xECA40828
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400290}; nwii::runtime::pin::leaff::ppc::nopc::fsubs(nwii_v, 5, 4, 1); }
    // 0x02400294: 0xFCC02018
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400294}; nwii::runtime::pin::leaff::ppc::nopc::frsp(nwii_v, 6, 4); }
    // 0x02400298: 0xD0B40004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400298}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 5, 20, 4); }
    // 0x0240029C: 0xD8D40010
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240029C}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 6, 20, 16); }
    // 0x024002A0: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024002A0);
    // 0x024002A4: 0x48000059
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024002A4}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024002FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_fpr_5(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_5_p, cpu, memory);
}
// case 6: conversions
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400300};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400300: 0xC8340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400300}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 1, 20, 0); }
    // 0x02400304: 0xFC400818
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400304}; nwii::runtime::pin::leaf::ppc::nopc::frsp(nwii_v, 2, 1); }
    // 0x02400308: 0xFC60081E
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400308}; nwii::runtime::pin::leaf::ppc::nopc::fctiwz(nwii_v, 3, 1); }
    // 0x0240030C: 0xFC80101C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240030C}; nwii::runtime::pin::leaf::ppc::nopc::fctiw(nwii_v, 4, 2); }
    // 0x02400310: 0x7C74AFAE
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400310}; nwii::runtime::pin::leaf::ppc::nopc::stfiwx(nwii_v, memory, 3, 20, 21); }
    // 0x02400314: 0xD8940018
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400314}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 4, 20, 24); }
    // 0x02400318: 0xD0540004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400318}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 2, 20, 4); }
    // 0x0240031C: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x0240031C);
    // 0x02400320: 0x4800005D
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400320}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240037C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(9);
    cpu.pc = nwii_next;
    cpu.flush_exit(9);
}

extern "C" void fl_leaf_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_6_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_6_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400300};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400300: 0xC8340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400300}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 1, 20, 0); }
    // 0x02400304: 0xFC400818
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400304}; nwii::runtime::pin::leaff::ppc::nopc::frsp(nwii_v, 2, 1); }
    // 0x02400308: 0xFC60081E
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400308}; nwii::runtime::pin::leaff::ppc::nopc::fctiwz(nwii_v, 3, 1); }
    // 0x0240030C: 0xFC80101C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240030C}; nwii::runtime::pin::leaff::ppc::nopc::fctiw(nwii_v, 4, 2); }
    // 0x02400310: 0x7C74AFAE
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400310}; nwii::runtime::pin::leaff::ppc::nopc::stfiwx(nwii_v, memory, 3, 20, 21); }
    // 0x02400314: 0xD8940018
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400314}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 4, 20, 24); }
    // 0x02400318: 0xD0540004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400318}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 2, 20, 4); }
    // 0x0240031C: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x0240031C);
    // 0x02400320: 0x4800005D
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400320}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240037C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(9);
    cpu.pc = nwii_next;
    cpu.flush_exit(9);
}

extern "C" void fl_fpr_6(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_6_p, cpu, memory);
}
// case 7: compares
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400380};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400380: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400380}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400384: 0xC0540004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400384}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400388: 0xFC011000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400388}; nwii::runtime::pin::leaf::ppc::nopc::fcmpu(nwii_v, 0, 1, 2); }
    // 0x0240038C: 0xFC820800
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240038C}; nwii::runtime::pin::leaf::ppc::nopc::fcmpu(nwii_v, 1, 2, 1); }
    // 0x02400390: 0xEC61102A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400390}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 3, 1, 2); }
    // 0x02400394: 0xFF033800
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400394}; nwii::runtime::pin::leaf::ppc::nopc::fcmpu(nwii_v, 6, 3, 7); }
    // 0x02400398: 0xFF881800
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400398}; nwii::runtime::pin::leaf::ppc::nopc::fcmpu(nwii_v, 7, 8, 3); }
    // 0x0240039C: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x0240039C);
    // 0x024003A0: 0x4800005D
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024003A0}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024003FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(9);
    cpu.pc = nwii_next;
    cpu.flush_exit(9);
}

extern "C" void fl_leaf_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_7_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_7_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400380};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400380: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400380}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400384: 0xC0540004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400384}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400388: 0xFC011000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400388}; nwii::runtime::pin::leaff::ppc::nopc::fcmpu(nwii_v, 0, 1, 2); }
    // 0x0240038C: 0xFC820800
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240038C}; nwii::runtime::pin::leaff::ppc::nopc::fcmpu(nwii_v, 1, 2, 1); }
    // 0x02400390: 0xEC61102A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400390}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 3, 1, 2); }
    // 0x02400394: 0xFF033800
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400394}; nwii::runtime::pin::leaff::ppc::nopc::fcmpu(nwii_v, 6, 3, 7); }
    // 0x02400398: 0xFF881800
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400398}; nwii::runtime::pin::leaff::ppc::nopc::fcmpu(nwii_v, 7, 8, 3); }
    // 0x0240039C: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x0240039C);
    // 0x024003A0: 0x4800005D
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024003A0}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024003FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(9);
    cpu.pc = nwii_next;
    cpu.flush_exit(9);
}

extern "C" void fl_fpr_7(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_7_p, cpu, memory);
}
// case 8: bit forms
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400400};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400400: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400400}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400404: 0xFC400890
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400404}; nwii::runtime::pin::leaf::ppc::nopc::fmr(nwii_v, 2, 1); }
    // 0x02400408: 0xFC601050
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400408}; nwii::runtime::pin::leaf::ppc::nopc::fneg(nwii_v, 3, 2); }
    // 0x0240040C: 0xFC801A10
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240040C}; nwii::runtime::pin::leaf::ppc::nopc::fabs(nwii_v, 4, 3); }
    // 0x02400410: 0xFCA02110
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400410}; nwii::runtime::pin::leaf::ppc::nopc::fnabs(nwii_v, 5, 4); }
    // 0x02400414: 0xFCC1196E
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400414}; nwii::runtime::pin::leaf::ppc::nopc::fsel(nwii_v, 6, 1, 5, 3); }
    // 0x02400418: 0xFCE320AE
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400418}; nwii::runtime::pin::leaf::ppc::nopc::fsel(nwii_v, 7, 3, 2, 4); }
    // 0x0240041C: 0xD8D40010
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240041C}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 6, 20, 16); }
    // 0x02400420: 0xD8F40018
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400420}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 7, 20, 24); }
    // 0x02400424: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400424);
    // 0x02400428: 0x48000055
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400428}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240047C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(11);
    cpu.pc = nwii_next;
    cpu.flush_exit(11);
}

extern "C" void fl_leaf_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_8_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_8_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400400};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400400: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400400}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400404: 0xFC400890
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400404}; nwii::runtime::pin::leaff::ppc::nopc::fmr(nwii_v, 2, 1); }
    // 0x02400408: 0xFC601050
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400408}; nwii::runtime::pin::leaff::ppc::nopc::fneg(nwii_v, 3, 2); }
    // 0x0240040C: 0xFC801A10
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240040C}; nwii::runtime::pin::leaff::ppc::nopc::fabs(nwii_v, 4, 3); }
    // 0x02400410: 0xFCA02110
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400410}; nwii::runtime::pin::leaff::ppc::nopc::fnabs(nwii_v, 5, 4); }
    // 0x02400414: 0xFCC1196E
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400414}; nwii::runtime::pin::leaff::ppc::nopc::fsel(nwii_v, 6, 1, 5, 3); }
    // 0x02400418: 0xFCE320AE
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400418}; nwii::runtime::pin::leaff::ppc::nopc::fsel(nwii_v, 7, 3, 2, 4); }
    // 0x0240041C: 0xD8D40010
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240041C}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 6, 20, 16); }
    // 0x02400420: 0xD8F40018
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400420}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 7, 20, 24); }
    // 0x02400424: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400424);
    // 0x02400428: 0x48000055
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400428}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240047C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(11);
    cpu.pc = nwii_next;
    cpu.flush_exit(11);
}

extern "C" void fl_fpr_8(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_8_p, cpu, memory);
}
// case 9: estimates
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400480};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400480: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400480}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400484: 0xC8540008
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400484}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 2, 20, 8); }
    // 0x02400488: 0xEC600830
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400488}; nwii::runtime::pin::leaf::ppc::nopc::fres(nwii_v, 3, 1); }
    // 0x0240048C: 0xFC801034
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240048C}; nwii::runtime::pin::leaf::ppc::nopc::frsqrte(nwii_v, 4, 2); }
    // 0x02400490: 0xECA3202A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400490}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 5, 3, 4); }
    // 0x02400494: 0xD0B4000C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400494}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 5, 20, 12); }
    // 0x02400498: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400498);
    // 0x0240049C: 0x48000061
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240049C}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024004FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_leaf_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_9_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_9_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400480};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400480: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400480}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400484: 0xC8540008
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400484}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 2, 20, 8); }
    // 0x02400488: 0xEC600830
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400488}; nwii::runtime::pin::leaff::ppc::nopc::fres(nwii_v, 3, 1); }
    // 0x0240048C: 0xFC801034
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240048C}; nwii::runtime::pin::leaff::ppc::nopc::frsqrte(nwii_v, 4, 2); }
    // 0x02400490: 0xECA3202A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400490}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 5, 3, 4); }
    // 0x02400494: 0xD0B4000C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400494}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 5, 20, 12); }
    // 0x02400498: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400498);
    // 0x0240049C: 0x48000061
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240049C}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024004FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_fpr_9(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_9_p, cpu, memory);
}
// case 10: copy (no arithmetic)
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400500};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400500: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400500}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400504: 0xC0540004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400504}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400508: 0xD0340008
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400508}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 1, 20, 8); }
    // 0x0240050C: 0xD054000C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240050C}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 2, 20, 12); }
    // 0x02400510: 0xD0340010
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400510}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 1, 20, 16); }
    // 0x02400514: 0xC8740018
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400514}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 3, 20, 24); }
    // 0x02400518: 0xD8740020
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400518}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 3, 20, 32); }
    // 0x0240051C: 0xD0740028
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240051C}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 3, 20, 40); }
    // 0x02400520: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400520);
    // 0x02400524: 0x48000059
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400524}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240057C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_leaf_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_10_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_10_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400500};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400500: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400500}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400504: 0xC0540004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400504}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400508: 0xD0340008
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400508}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 1, 20, 8); }
    // 0x0240050C: 0xD054000C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240050C}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 2, 20, 12); }
    // 0x02400510: 0xD0340010
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400510}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 1, 20, 16); }
    // 0x02400514: 0xC8740018
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400514}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 3, 20, 24); }
    // 0x02400518: 0xD8740020
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400518}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 3, 20, 32); }
    // 0x0240051C: 0xD0740028
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240051C}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 3, 20, 40); }
    // 0x02400520: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400520);
    // 0x02400524: 0x48000059
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400524}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240057C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(10);
    cpu.pc = nwii_next;
    cpu.flush_exit(10);
}

extern "C" void fl_fpr_10(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_10_p, cpu, memory);
}
// case 11: paired chain
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400580};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400580: 0xE0340000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 1, nwii_ea, 0x02400580)) [[unlikely]] {
            cpu.pc = 0x02400580;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400580);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400584: 0xE0540008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 2, nwii_ea, 0x02400584)) [[unlikely]] {
            cpu.pc = 0x02400584;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400584);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 2, nwii_ea);
#endif
        }
    }
    // 0x02400588: 0x106100B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400588}; nwii::runtime::pin::leaf::ppc::nopc::ps_mul(nwii_v, 3, 1, 2); }
    // 0x0240058C: 0x1083107A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240058C}; nwii::runtime::pin::leaf::ppc::nopc::ps_madd(nwii_v, 4, 3, 1, 2); }
    // 0x02400590: 0x10A41894
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400590}; nwii::runtime::pin::leaf::ppc::nopc::ps_sum0(nwii_v, 5, 4, 2, 3); }
    // 0x02400594: 0x10C52056
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400594}; nwii::runtime::pin::leaf::ppc::nopc::ps_sum1(nwii_v, 6, 5, 1, 4); }
    // 0x02400598: 0x10E62CA0
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400598}; nwii::runtime::pin::leaf::ppc::nopc::ps_merge10(nwii_v, 7, 6, 5); }
    // 0x0240059C: 0xF0F40010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 7, nwii_ea, 0x0240059C)) [[unlikely]] {
            cpu.pc = 0x0240059C;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x0240059C);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 7, nwii_ea);
#endif
        }
    }
    // 0x024005A0: 0xF0940018
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(24);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 4, nwii_ea, 0x024005A0)) [[unlikely]] {
            cpu.pc = 0x024005A0;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024005A0);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 4, nwii_ea);
#endif
        }
    }
    // 0x024005A4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005A4);
    // 0x024005A8: 0x48000055
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024005A8}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024005FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(11);
    cpu.pc = nwii_next;
    cpu.flush_exit(11);
}

extern "C" void fl_leaf_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_11_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_11_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400580};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400580: 0xE0340000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 1, nwii_ea, 0x02400580)) [[unlikely]] {
            cpu.pc = 0x02400580;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400580);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400584: 0xE0540008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 2, nwii_ea, 0x02400584)) [[unlikely]] {
            cpu.pc = 0x02400584;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400584);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 2, nwii_ea);
#endif
        }
    }
    // 0x02400588: 0x106100B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400588}; nwii::runtime::pin::leaff::ppc::nopc::ps_mul(nwii_v, 3, 1, 2); }
    // 0x0240058C: 0x1083107A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240058C}; nwii::runtime::pin::leaff::ppc::nopc::ps_madd(nwii_v, 4, 3, 1, 2); }
    // 0x02400590: 0x10A41894
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400590}; nwii::runtime::pin::leaff::ppc::nopc::ps_sum0(nwii_v, 5, 4, 2, 3); }
    // 0x02400594: 0x10C52056
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400594}; nwii::runtime::pin::leaff::ppc::nopc::ps_sum1(nwii_v, 6, 5, 1, 4); }
    // 0x02400598: 0x10E62CA0
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400598}; nwii::runtime::pin::leaff::ppc::nopc::ps_merge10(nwii_v, 7, 6, 5); }
    // 0x0240059C: 0xF0F40010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 7, nwii_ea, 0x0240059C)) [[unlikely]] {
            cpu.pc = 0x0240059C;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x0240059C);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 7, nwii_ea);
#endif
        }
    }
    // 0x024005A0: 0xF0940018
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(24);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 4, nwii_ea, 0x024005A0)) [[unlikely]] {
            cpu.pc = 0x024005A0;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024005A0);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 4, nwii_ea);
#endif
        }
    }
    // 0x024005A4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024005A4);
    // 0x024005A8: 0x48000055
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024005A8}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024005FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(11);
    cpu.pc = nwii_next;
    cpu.flush_exit(11);
}

extern "C" void fl_fpr_11(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_11_p, cpu, memory);
}
// case 12: paired ops
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400600};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400600: 0xE0340000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 1, nwii_ea, 0x02400600)) [[unlikely]] {
            cpu.pc = 0x02400600;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400600);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400604: 0x1041402A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400604}; nwii::runtime::pin::leaf::ppc::nopc::ps_add(nwii_v, 2, 1, 8); }
    // 0x02400608: 0x10620828
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400608}; nwii::runtime::pin::leaf::ppc::nopc::ps_sub(nwii_v, 3, 2, 1); }
    // 0x0240060C: 0x10831024
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240060C}; nwii::runtime::pin::leaf::ppc::nopc::ps_div(nwii_v, 4, 3, 2); }
    // 0x02400610: 0x10A40058
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400610}; nwii::runtime::pin::leaf::ppc::nopc::ps_muls0(nwii_v, 5, 4, 1); }
    // 0x02400614: 0x10C5009A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400614}; nwii::runtime::pin::leaf::ppc::nopc::ps_muls1(nwii_v, 6, 5, 2); }
    // 0x02400618: 0x10E6185C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400618}; nwii::runtime::pin::leaf::ppc::nopc::ps_madds0(nwii_v, 7, 6, 1, 3); }
    // 0x0240061C: 0x1127209E
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240061C}; nwii::runtime::pin::leaf::ppc::nopc::ps_madds1(nwii_v, 9, 7, 2, 4); }
    // 0x02400620: 0xF1340010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 9, nwii_ea, 0x02400620)) [[unlikely]] {
            cpu.pc = 0x02400620;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400620);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 9, nwii_ea);
#endif
        }
    }
    // 0x02400624: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400624);
    // 0x02400628: 0x48000055
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400628}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240067C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(11);
    cpu.pc = nwii_next;
    cpu.flush_exit(11);
}

extern "C" void fl_leaf_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_12_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_12_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400600};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400600: 0xE0340000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 1, nwii_ea, 0x02400600)) [[unlikely]] {
            cpu.pc = 0x02400600;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400600);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400604: 0x1041402A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400604}; nwii::runtime::pin::leaff::ppc::nopc::ps_add(nwii_v, 2, 1, 8); }
    // 0x02400608: 0x10620828
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400608}; nwii::runtime::pin::leaff::ppc::nopc::ps_sub(nwii_v, 3, 2, 1); }
    // 0x0240060C: 0x10831024
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240060C}; nwii::runtime::pin::leaff::ppc::nopc::ps_div(nwii_v, 4, 3, 2); }
    // 0x02400610: 0x10A40058
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400610}; nwii::runtime::pin::leaff::ppc::nopc::ps_muls0(nwii_v, 5, 4, 1); }
    // 0x02400614: 0x10C5009A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400614}; nwii::runtime::pin::leaff::ppc::nopc::ps_muls1(nwii_v, 6, 5, 2); }
    // 0x02400618: 0x10E6185C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400618}; nwii::runtime::pin::leaff::ppc::nopc::ps_madds0(nwii_v, 7, 6, 1, 3); }
    // 0x0240061C: 0x1127209E
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240061C}; nwii::runtime::pin::leaff::ppc::nopc::ps_madds1(nwii_v, 9, 7, 2, 4); }
    // 0x02400620: 0xF1340010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 9, nwii_ea, 0x02400620)) [[unlikely]] {
            cpu.pc = 0x02400620;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400620);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 9, nwii_ea);
#endif
        }
    }
    // 0x02400624: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400624);
    // 0x02400628: 0x48000055
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400628}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240067C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(11);
    cpu.pc = nwii_next;
    cpu.flush_exit(11);
}

extern "C" void fl_fpr_12(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_12_p, cpu, memory);
}
// case 13: paired misc
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400680};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400680: 0xE0348000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<true>(cpu, memory, 1, nwii_ea, 0x02400680)) [[unlikely]] {
            cpu.pc = 0x02400680;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400680);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<true>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400684: 0xE0540008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 2, nwii_ea, 0x02400684)) [[unlikely]] {
            cpu.pc = 0x02400684;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400684);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 2, nwii_ea);
#endif
        }
    }
    // 0x02400688: 0x10601050
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400688}; nwii::runtime::pin::leaf::ppc::nopc::ps_neg(nwii_v, 3, 2); }
    // 0x0240068C: 0x10801A10
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240068C}; nwii::runtime::pin::leaf::ppc::nopc::ps_abs(nwii_v, 4, 3); }
    // 0x02400690: 0x10A02110
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400690}; nwii::runtime::pin::leaf::ppc::nopc::ps_nabs(nwii_v, 5, 4); }
    // 0x02400694: 0x10C02890
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400694}; nwii::runtime::pin::leaf::ppc::nopc::ps_mr(nwii_v, 6, 5); }
    // 0x02400698: 0x10E111AE
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400698}; nwii::runtime::pin::leaf::ppc::nopc::ps_sel(nwii_v, 7, 1, 6, 2); }
    // 0x0240069C: 0x11070C20
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240069C}; nwii::runtime::pin::leaf::ppc::nopc::ps_merge00(nwii_v, 8, 7, 1); }
    // 0x024006A0: 0x11281460
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006A0}; nwii::runtime::pin::leaf::ppc::nopc::ps_merge01(nwii_v, 9, 8, 2); }
    // 0x024006A4: 0x11493CE0
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006A4}; nwii::runtime::pin::leaf::ppc::nopc::ps_merge11(nwii_v, 10, 9, 7); }
    // 0x024006A8: 0xF1540010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 10, nwii_ea, 0x024006A8)) [[unlikely]] {
            cpu.pc = 0x024006A8;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024006A8);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 10, nwii_ea);
#endif
        }
    }
    // 0x024006AC: 0xF0D48018
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(24);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<true>(cpu, memory, 6, nwii_ea, 0x024006AC)) [[unlikely]] {
            cpu.pc = 0x024006AC;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024006AC);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<true>(cpu, memory, 6, nwii_ea);
#endif
        }
    }
    // 0x024006B0: 0x11620CA0
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006B0}; nwii::runtime::pin::leaf::ppc::nopc::ps_merge10(nwii_v, 11, 2, 1); }
    // 0x024006B4: 0x118B08B8
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006B4}; nwii::runtime::pin::leaf::ppc::nopc::ps_msub(nwii_v, 12, 11, 2, 1); }
    // 0x024006B8: 0x11AC587C
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006B8}; nwii::runtime::pin::leaf::ppc::nopc::ps_nmsub(nwii_v, 13, 12, 1, 11); }
    // 0x024006BC: 0x11CD133E
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006BC}; nwii::runtime::pin::leaf::ppc::nopc::ps_nmadd(nwii_v, 14, 13, 12, 2); }
    // 0x024006C0: 0xF1D40020
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(32);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 14, nwii_ea, 0x024006C0)) [[unlikely]] {
            cpu.pc = 0x024006C0;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024006C0);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 14, nwii_ea);
#endif
        }
    }
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000035
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024006C8}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024006FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(19);
    cpu.pc = nwii_next;
    cpu.flush_exit(19);
}

extern "C" void fl_leaf_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_13_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_13_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400680};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400680: 0xE0348000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<true>(cpu, memory, 1, nwii_ea, 0x02400680)) [[unlikely]] {
            cpu.pc = 0x02400680;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400680);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<true>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400684: 0xE0540008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 2, nwii_ea, 0x02400684)) [[unlikely]] {
            cpu.pc = 0x02400684;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400684);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 2, nwii_ea);
#endif
        }
    }
    // 0x02400688: 0x10601050
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400688}; nwii::runtime::pin::leaff::ppc::nopc::ps_neg(nwii_v, 3, 2); }
    // 0x0240068C: 0x10801A10
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240068C}; nwii::runtime::pin::leaff::ppc::nopc::ps_abs(nwii_v, 4, 3); }
    // 0x02400690: 0x10A02110
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400690}; nwii::runtime::pin::leaff::ppc::nopc::ps_nabs(nwii_v, 5, 4); }
    // 0x02400694: 0x10C02890
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400694}; nwii::runtime::pin::leaff::ppc::nopc::ps_mr(nwii_v, 6, 5); }
    // 0x02400698: 0x10E111AE
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400698}; nwii::runtime::pin::leaff::ppc::nopc::ps_sel(nwii_v, 7, 1, 6, 2); }
    // 0x0240069C: 0x11070C20
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240069C}; nwii::runtime::pin::leaff::ppc::nopc::ps_merge00(nwii_v, 8, 7, 1); }
    // 0x024006A0: 0x11281460
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006A0}; nwii::runtime::pin::leaff::ppc::nopc::ps_merge01(nwii_v, 9, 8, 2); }
    // 0x024006A4: 0x11493CE0
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006A4}; nwii::runtime::pin::leaff::ppc::nopc::ps_merge11(nwii_v, 10, 9, 7); }
    // 0x024006A8: 0xF1540010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 10, nwii_ea, 0x024006A8)) [[unlikely]] {
            cpu.pc = 0x024006A8;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024006A8);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 10, nwii_ea);
#endif
        }
    }
    // 0x024006AC: 0xF0D48018
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(24);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<true>(cpu, memory, 6, nwii_ea, 0x024006AC)) [[unlikely]] {
            cpu.pc = 0x024006AC;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024006AC);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<true>(cpu, memory, 6, nwii_ea);
#endif
        }
    }
    // 0x024006B0: 0x11620CA0
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006B0}; nwii::runtime::pin::leaff::ppc::nopc::ps_merge10(nwii_v, 11, 2, 1); }
    // 0x024006B4: 0x118B08B8
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006B4}; nwii::runtime::pin::leaff::ppc::nopc::ps_msub(nwii_v, 12, 11, 2, 1); }
    // 0x024006B8: 0x11AC587C
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006B8}; nwii::runtime::pin::leaff::ppc::nopc::ps_nmsub(nwii_v, 13, 12, 1, 11); }
    // 0x024006BC: 0x11CD133E
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006BC}; nwii::runtime::pin::leaff::ppc::nopc::ps_nmadd(nwii_v, 14, 13, 12, 2); }
    // 0x024006C0: 0xF1D40020
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(32);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 14, nwii_ea, 0x024006C0)) [[unlikely]] {
            cpu.pc = 0x024006C0;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x024006C0);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 14, nwii_ea);
#endif
        }
    }
    // 0x024006C4: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x024006C4);
    // 0x024006C8: 0x48000035
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024006C8}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024006FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(19);
    cpu.pc = nwii_next;
    cpu.flush_exit(19);
}

extern "C" void fl_fpr_13(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_13_p, cpu, memory);
}
// case 14: paired estimates
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400700};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400700: 0xE0340000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 1, nwii_ea, 0x02400700)) [[unlikely]] {
            cpu.pc = 0x02400700;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400700);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400704: 0x10400830
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400704}; nwii::runtime::pin::leaf::ppc::nopc::ps_res(nwii_v, 2, 1); }
    // 0x02400708: 0x10600834
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400708}; nwii::runtime::pin::leaf::ppc::nopc::ps_rsqrte(nwii_v, 3, 1); }
    // 0x0240070C: 0x1082182A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240070C}; nwii::runtime::pin::leaf::ppc::nopc::ps_add(nwii_v, 4, 2, 3); }
    // 0x02400710: 0xF0940010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 4, nwii_ea, 0x02400710)) [[unlikely]] {
            cpu.pc = 0x02400710;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400710);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 4, nwii_ea);
#endif
        }
    }
    // 0x02400714: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400714);
    // 0x02400718: 0x48000065
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400718}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240077C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(7);
    cpu.pc = nwii_next;
    cpu.flush_exit(7);
}

extern "C" void fl_leaf_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_14_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_14_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400700};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400700: 0xE0340000
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(0);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 1, nwii_ea, 0x02400700)) [[unlikely]] {
            cpu.pc = 0x02400700;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400700);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 1, nwii_ea);
#endif
        }
    }
    // 0x02400704: 0x10400830
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400704}; nwii::runtime::pin::leaff::ppc::nopc::ps_res(nwii_v, 2, 1); }
    // 0x02400708: 0x10600834
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400708}; nwii::runtime::pin::leaff::ppc::nopc::ps_rsqrte(nwii_v, 3, 1); }
    // 0x0240070C: 0x1082182A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240070C}; nwii::runtime::pin::leaff::ppc::nopc::ps_add(nwii_v, 4, 2, 3); }
    // 0x02400710: 0xF0940010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 4, nwii_ea, 0x02400710)) [[unlikely]] {
            cpu.pc = 0x02400710;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400710);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 4, nwii_ea);
#endif
        }
    }
    // 0x02400714: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400714);
    // 0x02400718: 0x48000065
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400718}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240077C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(7);
    cpu.pc = nwii_next;
    cpu.flush_exit(7);
}

extern "C" void fl_fpr_14(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_14_p, cpu, memory);
}
// case 15: psq after dirty
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_15_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400780};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400780: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400780}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400784: 0xEC41082A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400784}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 2, 1, 1); }
    // 0x02400788: 0xE0740008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 3, nwii_ea, 0x02400788)) [[unlikely]] {
            cpu.pc = 0x02400788;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400788);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 3, nwii_ea);
#endif
        }
    }
    // 0x0240078C: 0x1083102A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240078C}; nwii::runtime::pin::leaf::ppc::nopc::ps_add(nwii_v, 4, 3, 2); }
    // 0x02400790: 0xF0940010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 4, nwii_ea, 0x02400790)) [[unlikely]] {
            cpu.pc = 0x02400790;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400790);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 4, nwii_ea);
#endif
        }
    }
    // 0x02400794: 0xECA400B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400794}; nwii::runtime::pin::leaf::ppc::nopc::fmuls(nwii_v, 5, 4, 2); }
    // 0x02400798: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400798);
    // 0x0240079C: 0x48000061
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240079C}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x024007FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_leaf_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_15_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_15_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400780};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400780: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400780}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400784: 0xEC41082A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400784}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 2, 1, 1); }
    // 0x02400788: 0xE0740008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 3, nwii_ea, 0x02400788)) [[unlikely]] {
            cpu.pc = 0x02400788;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400788);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 3, nwii_ea);
#endif
        }
    }
    // 0x0240078C: 0x1083102A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240078C}; nwii::runtime::pin::leaff::ppc::nopc::ps_add(nwii_v, 4, 3, 2); }
    // 0x02400790: 0xF0940010
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(16);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 4, nwii_ea, 0x02400790)) [[unlikely]] {
            cpu.pc = 0x02400790;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400790);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 4, nwii_ea);
#endif
        }
    }
    // 0x02400794: 0xECA400B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400794}; nwii::runtime::pin::leaff::ppc::nopc::fmuls(nwii_v, 5, 4, 2); }
    // 0x02400798: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400798);
    // 0x0240079C: 0x48000061
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240079C}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x024007FC, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_fpr_15(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_15_p, cpu, memory);
}
// case 16: same register reuse
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_leaf_16_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400800};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400800: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400800}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400804: 0xEC21082A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400804}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 1, 1, 1); }
    // 0x02400808: 0xEC210072
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400808}; nwii::runtime::pin::leaf::ppc::nopc::fmuls(nwii_v, 1, 1, 1); }
    // 0x0240080C: 0xEC210828
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240080C}; nwii::runtime::pin::leaf::ppc::nopc::fsubs(nwii_v, 1, 1, 1); }
    // 0x02400810: 0xFC200850
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400810}; nwii::runtime::pin::leaf::ppc::nopc::fneg(nwii_v, 1, 1); }
    // 0x02400814: 0xD0340004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400814}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 1, 20, 4); }
    // 0x02400818: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400818);
    // 0x0240081C: 0x48000061
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240081C}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240087C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_leaf_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_leaf_16_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_fpr_16_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400800};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400800: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400800}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400804: 0xEC21082A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400804}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 1, 1, 1); }
    // 0x02400808: 0xEC210072
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400808}; nwii::runtime::pin::leaff::ppc::nopc::fmuls(nwii_v, 1, 1, 1); }
    // 0x0240080C: 0xEC210828
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240080C}; nwii::runtime::pin::leaff::ppc::nopc::fsubs(nwii_v, 1, 1, 1); }
    // 0x02400810: 0xFC200850
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400810}; nwii::runtime::pin::leaff::ppc::nopc::fneg(nwii_v, 1, 1); }
    // 0x02400814: 0xD0340004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400814}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 1, 20, 4); }
    // 0x02400818: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400818);
    // 0x0240081C: 0x48000061
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240081C}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240087C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_fpr_16(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_fpr_16_p, cpu, memory);
}
// chained pair (leaf)
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_cb_leaf_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400900};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400900: 0xED23202A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400900}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 9, 3, 4); }
    // 0x02400904: 0x1146282A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400904}; nwii::runtime::pin::leaf::ppc::nopc::ps_add(nwii_v, 10, 6, 5); }
    // 0x02400908: 0xFD683828
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400908}; nwii::runtime::pin::leaf::ppc::nopc::fsub(nwii_v, 11, 8, 7); }
    // 0x0240090C: 0xD1340020
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240090C}; nwii::runtime::pin::leaf::ppc::nopc::stfs(nwii_v, memory, 9, 20, 32); }
    // 0x02400910: 0xF1540028
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(40);
        if (!nwii::runtime::pin::leaf::ppc::psq_st_gqr0<false>(cpu, memory, 10, nwii_ea, 0x02400910)) [[unlikely]] {
            cpu.pc = 0x02400910;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400910);
#else
            nwii::runtime::pin::leaf::ppc::psq_st_miss<false>(cpu, memory, 10, nwii_ea);
#endif
        }
    }
    // 0x02400914: 0xD9740030
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400914}; nwii::runtime::pin::leaf::ppc::nopc::stfd(nwii_v, memory, 11, 20, 48); }
    // 0x02400918: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400918);
    // 0x0240091C: 0x48000061
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240091C}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x0240097C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_cb_leaf(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_cb_leaf_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void fl_cb_leaf_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void fl_ca_leaf_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextView cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaf::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400880};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400880: 0xC0340000
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400880}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400884: 0xC0540004
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400884}; nwii::runtime::pin::leaf::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400888: 0xEC6100B2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400888}; nwii::runtime::pin::leaf::ppc::nopc::fmuls(nwii_v, 3, 1, 2); }
    // 0x0240088C: 0xEC83082A
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240088C}; nwii::runtime::pin::leaf::ppc::nopc::fadds(nwii_v, 4, 3, 1); }
    // 0x02400890: 0xE0B40008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaf::ppc::psq_l_gqr0<false>(cpu, memory, 5, nwii_ea, 0x02400890)) [[unlikely]] {
            cpu.pc = 0x02400890;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400890);
#else
            nwii::runtime::pin::leaf::ppc::psq_l_miss<false>(cpu, memory, 5, nwii_ea);
#endif
        }
    }
    // 0x02400894: 0x10C50172
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400894}; nwii::runtime::pin::leaf::ppc::nopc::ps_mul(nwii_v, 6, 5, 5); }
    // 0x02400898: 0xC8F40010
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x02400898}; nwii::runtime::pin::leaf::ppc::nopc::lfd(nwii_v, memory, 7, 20, 16); }
    // 0x0240089C: 0xFD0701F2
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x0240089C}; nwii::runtime::pin::leaf::ppc::nopc::fmul(nwii_v, 8, 7, 7); }
    // 0x024008A0: 0x48000060
    { nwii::runtime::pin::leaf::ppc::nopc::Ctx nwii_v{cpu, 0x024008A0}; nwii::runtime::pin::leaf::ppc::nopc::b(nwii_v, 0x02400900, false); nwii_next = nwii_v.pc; }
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
    cpu.account(9);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02400900 && nwii::runtime::pin::chain_ok(cpu.budget, 0x02400900, 8)) {
            NWII_MUSTTAIL return fl_cb_leaf_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(9);
}

extern "C" void fl_ca_leaf(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_ca_leaf_p, cpu, memory);
}
// chained pair (fpr)
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"

extern "C" NWII_PIN_CC void fl_cb_fpr_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400900};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400900: 0xED23202A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400900}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 9, 3, 4); }
    // 0x02400904: 0x1146282A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400904}; nwii::runtime::pin::leaff::ppc::nopc::ps_add(nwii_v, 10, 6, 5); }
    // 0x02400908: 0xFD683828
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400908}; nwii::runtime::pin::leaff::ppc::nopc::fsub(nwii_v, 11, 8, 7); }
    // 0x0240090C: 0xD1340020
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240090C}; nwii::runtime::pin::leaff::ppc::nopc::stfs(nwii_v, memory, 9, 20, 32); }
    // 0x02400910: 0xF1540028
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(40);
        if (!nwii::runtime::pin::leaff::ppc::psq_st_gqr0<false>(cpu, memory, 10, nwii_ea, 0x02400910)) [[unlikely]] {
            cpu.pc = 0x02400910;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400910);
#else
            nwii::runtime::pin::leaff::ppc::psq_st_miss<false>(cpu, memory, 10, nwii_ea);
#endif
        }
    }
    // 0x02400914: 0xD9740030
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400914}; nwii::runtime::pin::leaff::ppc::nopc::stfd(nwii_v, memory, 11, 20, 48); }
    // 0x02400918: 0x83590000
    cpu.gpr[26] = memory.read32(cpu.gpr[25] + static_cast<uint32_t>(0), 0x02400918);
    // 0x0240091C: 0x48000061
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240091C}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x0240097C, true); nwii_next = nwii_v.pc; }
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
    cpu.account(8);
    cpu.pc = nwii_next;
    cpu.flush_exit(8);
}

extern "C" void fl_cb_fpr(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_cb_fpr_p, cpu, memory);
}
#include "runtime/pinned_args.h"
#include "runtime/fault_access.h"
#include "runtime/leaf_access.h"
#include "runtime/fpr_local.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include "runtime/ppc_semantics.h"
#include "runtime/ppc_nopc.h"
#include "runtime/batch_accounting.h"
#include "runtime/block_chain.h"
#if NWII_CAN_CHAIN
extern "C" NWII_PIN_CC void fl_cb_fpr_p(NWII_PIN_TYPES);
#endif

extern "C" NWII_PIN_CC void fl_ca_fpr_p(NWII_PIN_PARAMS) {
    nwii::runtime::pin::CPUContextViewF cpu{nwii_pin_cpu, nwii_pin_budget,
        nwii_pin_g0, nwii_pin_g1, nwii_pin_g2, nwii_pin_g3, nwii_pin_g4};
    nwii::runtime::pin::leaff::GuestMemoryView memory{nwii_pin_attr, nwii_pin_base, cpu, 0x02400880};
    (void)memory;
    uint32_t nwii_next = 0;
    try {
    // 0x02400880: 0xC0340000
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400880}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 1, 20, 0); }
    // 0x02400884: 0xC0540004
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400884}; nwii::runtime::pin::leaff::ppc::nopc::lfs(nwii_v, memory, 2, 20, 4); }
    // 0x02400888: 0xEC6100B2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400888}; nwii::runtime::pin::leaff::ppc::nopc::fmuls(nwii_v, 3, 1, 2); }
    // 0x0240088C: 0xEC83082A
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240088C}; nwii::runtime::pin::leaff::ppc::nopc::fadds(nwii_v, 4, 3, 1); }
    // 0x02400890: 0xE0B40008
    {
        const uint32_t nwii_ea = cpu.gpr[20] + static_cast<uint32_t>(8);
        if (!nwii::runtime::pin::leaff::ppc::psq_l_gqr0<false>(cpu, memory, 5, nwii_ea, 0x02400890)) [[unlikely]] {
            cpu.pc = 0x02400890;
#if NWII_FAULT_UNCHECKED
            memory.bail_insn(0x02400890);
#else
            nwii::runtime::pin::leaff::ppc::psq_l_miss<false>(cpu, memory, 5, nwii_ea);
#endif
        }
    }
    // 0x02400894: 0x10C50172
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400894}; nwii::runtime::pin::leaff::ppc::nopc::ps_mul(nwii_v, 6, 5, 5); }
    // 0x02400898: 0xC8F40010
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x02400898}; nwii::runtime::pin::leaff::ppc::nopc::lfd(nwii_v, memory, 7, 20, 16); }
    // 0x0240089C: 0xFD0701F2
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x0240089C}; nwii::runtime::pin::leaff::ppc::nopc::fmul(nwii_v, 8, 7, 7); }
    // 0x024008A0: 0x48000060
    { nwii::runtime::pin::leaff::ppc::nopc::Ctx nwii_v{cpu, 0x024008A0}; nwii::runtime::pin::leaff::ppc::nopc::b(nwii_v, 0x02400900, false); nwii_next = nwii_v.pc; }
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
    cpu.account(9);
#if NWII_CAN_CHAIN
    {
        if (nwii_next == 0x02400900 && nwii::runtime::pin::chain_ok(cpu.budget, 0x02400900, 8)) {
            NWII_MUSTTAIL return fl_cb_fpr_p(NWII_PIN_PASS);
        }
    }
#endif
    cpu.pc = nwii_next;
    cpu.flush_exit(9);
}

extern "C" void fl_ca_fpr(nwii::runtime::CPUContext& cpu,
                               nwii::runtime::GuestMemory& memory) {
    nwii::runtime::pin::enter(&fl_ca_fpr_p, cpu, memory);
}

using FprBlock = void (*)(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&);
extern const FprBlock fpr_table[][2] = {
    {&fl_leaf_0, &fl_fpr_0},
    {&fl_leaf_1, &fl_fpr_1},
    {&fl_leaf_2, &fl_fpr_2},
    {&fl_leaf_3, &fl_fpr_3},
    {&fl_leaf_4, &fl_fpr_4},
    {&fl_leaf_5, &fl_fpr_5},
    {&fl_leaf_6, &fl_fpr_6},
    {&fl_leaf_7, &fl_fpr_7},
    {&fl_leaf_8, &fl_fpr_8},
    {&fl_leaf_9, &fl_fpr_9},
    {&fl_leaf_10, &fl_fpr_10},
    {&fl_leaf_11, &fl_fpr_11},
    {&fl_leaf_12, &fl_fpr_12},
    {&fl_leaf_13, &fl_fpr_13},
    {&fl_leaf_14, &fl_fpr_14},
    {&fl_leaf_15, &fl_fpr_15},
    {&fl_leaf_16, &fl_fpr_16},
};
extern const unsigned fpr_table_size = 17;
extern const FprBlock chain_entry[2][2] = {
    {&fl_ca_leaf, &fl_cb_leaf},
    {&fl_ca_fpr, &fl_cb_fpr},
};
using FprPinned = void (*)();
extern const FprPinned chain_pinned[2][2] = {
    {reinterpret_cast<FprPinned>(&fl_ca_leaf_p), reinterpret_cast<FprPinned>(&fl_cb_leaf_p)},
    {reinterpret_cast<FprPinned>(&fl_ca_fpr_p), reinterpret_cast<FprPinned>(&fl_cb_fpr_p)},
};
