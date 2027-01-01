#pragma once

// asa-gcctx NWIIU_OSCONTEXT (default on; "0" = off): keep a guest OSThread's OSContext (the first 0x320 bytes of the
// OSThread) in step with the thread's registers whenever it stops running, as Cafe OS does on every context switch.
//
// Why: the runtime keeps a thread's registers in its host-side CPUContext and wrote the guest OSContext only once,
// at OSCreateThread. Guest code that inspects another, stopped thread through its OSThread read stale values. Mono's
// Boehm GC on the Wii U (Unity 4 titles, e.g. GC_push_all_stacks) does exactly that for every other managed thread:
// it marks context.gpr[0..31] as roots and scans that thread's stack from context.gpr[1] up to the stack base. With
// gpr[1] left at the creation value (the stack top) it scanned almost nothing, so objects held only by a stopped
// thread's stack or registers were freed and reused while still live (ASA: a corrupt Dictionary at level load).
//
// Where: Machine calls publish() for the thread that just ran, at the end of each slice (both schedulers) and when a
// rendezvous hands the worker to another thread mid-slice. Only the host thread that ran the thread writes it, under
// the scheduler gate, from registers no other host thread is changing. Cost: 104 guest stores per slice end.
//
// Layout (Cafe OSContext, Cemu / decaf): tag 0x00 (left as is), gpr[32] 0x08, cr 0x88, lr 0x8C, ctr 0x90, xer 0x94,
// srr0 0x98 (= the resume pc), fpscr 0xB4, fpr[32] 0xB8 (paired-single slot 0 as doubles), gqr[8] 0x1BC,
// psf[32] 0x1E0 (paired-single slot 1). srr1, dsisr, dar, pir, attr and the time fields are not touched.

#include "runtime/cafe_abi.h"
#include "runtime/cpu_context.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::oscontext {

constexpr uint32_t kCrOffset = 0x88;
constexpr uint32_t kCtrOffset = 0x90;
constexpr uint32_t kXerOffset = 0x94;
constexpr uint32_t kFprOffset = 0xB8;
constexpr uint32_t kPsfOffset = 0x1E0;
static_assert(abi::kOsContextGprOffset == 0x08 && abi::kOsContextLrOffset == 0x8C &&
              abi::kOsContextSrr0Offset == 0x98 && abi::kOsContextFpscrOffset == 0xB4 &&
              abi::kOsContextGqrOffset == 0x1BC);
static_assert(kPsfOffset + 32 * 8 <= abi::kOsContextSize);

// NWIIU_OSCONTEXT: on unless set to "0".
inline bool enabled_from_env() {
    const char* v = std::getenv("NWIIU_OSCONTEXT");
    return v == nullptr || std::strcmp(v, "0") != 0;
}

inline uint32_t pack_cr(const CPUContext& cpu) {
    uint32_t value = 0;
    for (const uint8_t field : cpu.cr) value = (value << 4) | (field & 0xF);
    return value;
}

// Writes cpu into the OSContext at `thread` (an OSThread starts with its OSContext). Memory: GuestMemory, or any type
// with write32 / write64(address, value, pc) storing big-endian (tests use a byte map).
template <class Memory>
inline void publish(Memory& memory, uint32_t thread, const CPUContext& cpu) {
    for (uint32_t i = 0; i < 32; ++i)
        memory.write32(thread + abi::kOsContextGprOffset + i * 4, cpu.gpr[i], 0);
    memory.write32(thread + kCrOffset, pack_cr(cpu), 0);
    memory.write32(thread + abi::kOsContextLrOffset, cpu.lr, 0);
    memory.write32(thread + kCtrOffset, cpu.ctr, 0);
    memory.write32(thread + kXerOffset, cpu.xer, 0);
    memory.write32(thread + abi::kOsContextSrr0Offset, cpu.pc, 0);
    memory.write32(thread + abi::kOsContextFpscrOffset, cpu.fpscr, 0);
    for (uint32_t i = 0; i < 32; ++i) {
        memory.write64(thread + kFprOffset + i * 8, cpu.fpr[i][0], 0);
        memory.write64(thread + kPsfOffset + i * 8, cpu.fpr[i][1], 0);
    }
    for (uint32_t i = 0; i < 8; ++i)
        memory.write32(thread + abi::kOsContextGqrOffset + i * 4, cpu.gqr[i], 0);
}

// asa-mac-swhdcpu: a thread the SWHD CPU tier ran (runtime/swhd_cpu.h). Its CPUContext comes from the translation's
// Cpu, where r1 and the callee-saved registers can be an outer frame's (the Switch form keeps them in C locals across
// direct calls and loop yields). A stale r1 above the real stack pointer would make the GC skip the live inner
// frames, so r1 is published as 0: Mono's GC_push_all_stacks then scans the thread's whole stack ("pushing
// everything"), as on the Switch (swhd-base asa-gcctx core_release). The other fields are published as they are.
template <class Memory>
inline void publish_swhd(Memory& memory, uint32_t thread, const CPUContext& cpu) {
    CPUContext copy = cpu;
    copy.gpr[1] = 0;
    publish(memory, thread, copy);
}
// Machine::publish_os_context: the SWHD form while the tier runs guest threads (swhd::active()), else publish().
template <class Memory>
inline void publish_thread(Memory& memory, uint32_t thread, const CPUContext& cpu, bool swhd_tier) {
    if (swhd_tier)
        publish_swhd(memory, thread, cpu);
    else
        publish(memory, thread, cpu);
}
}  // namespace nwii::runtime::oscontext
