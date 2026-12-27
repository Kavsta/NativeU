#pragma once

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::leaf {
// Native replacements for short guest leaf loops that walk guest memory
// (NWIIU_HLE_LEAF=1|verify, default off; heaphook 2026-12-22). Each one is a
// read-only walk: it computes exactly the registers, CR0, XER, LR, pc,
// instruction count and (ResDicFind only) the two stack words the guest code
// leaves, and writes nothing until the whole result is known. Anything the
// walk cannot prove (a fault, a cycle cap, a read that would see the
// function's own stack stores) declines: the guest code runs instead.
//
// Profile rows ([hle_hooks]); registers and addresses are per build:
//   ExpHeapFitLoop(node=rN,req=rN,tmp=rN,found=ADDR,end=ADDR)
//       H:     lwz tmp,4(node); cmplw tmp,req; blt NEXT        -> found
//       NEXT:  lwz node,0xC(node); cmpwi node,0; bne H          -> end
//     first-fit scan of an expanded-heap free list (size +4, next +0xC).
//   ExpHeapAddrLoop(node=rN,blk=rN,tmp=rN,below=ADDR,end=ADDR)
//       H:     cmplw blk,node; bge X                            -> below
//       X:     lwz tmp,0xC(node); cmpwi tmp,0; beq end
//              mr node,tmp; b H
//     address-ordered free-list insertion scan.
//   StrlenLoop(cur=rN,tmp=rN,exit=ADDR)
//       H:     lbzu tmp,1(cur); cmpwi tmp,0; bne H              -> exit
//   U16CopyLoop(src=rN,dst=rN,i=rN,tmp=rN,exit=ADDR)    (nxleaf 2026-12-23)
//       H:     lhzx tmp,src,i; sthx tmp,dst,i; addi i,i,2; bdnz H  -> exit
//     the NintendoWare g3d u16 index-table copy (ctr = element count). Reads
//     every element and probes the destination first; a source/destination
//     overlap, a ctr of 0, a fault or an address wrap declines. The row is
//     installed only when the four words at the hook address are exactly the
//     loop for the named registers (verify_pattern).
//   BiquadS32Loop(exit=ADDR)                             (pmcsmain 2026-12-26)
//     an in-place biquad (direct form I) over int32 samples with a clamp, the
//     41 words at the loop head H exactly as the compiler emitted them in Color
//     Splash's sound effect code (025BD28C, 6 channels x 4 stages per audio
//     frame; hw min36: 4.2 % of the main thread, 11.2 % of core 0):
//       H:  lis r5,ha; lfd f12,lo(r5)      (int->double magic 0x4330000080000000)
//           lis r0,0x4330; lwzu r5,4(r12); stw r0,8(r1); xoris r5,r5,0x8000
//           fmuls f11,f5,f27; stw r5,0xc(r1); lfd f7,8(r1); fsub f9,f7,f12; frsp f9,f9
//           fmadds f7,f3,f9,f11; fmadds f11,f6,f28,f7
//           fnmsubs f12,f31,f29,f11; fnmsubs f11,f1,f30,f12
//           fcmpu cr0,f11,f2; bge B
//           A: y = lo (f2) ... ; bdnz H; b EXIT
//           B: fcmpu cr0,f11,f4; ble +8; fmr f11,f4 ... ; bdnz H     -> EXIT = H + 0xA4
//     (x = f9; x1/x2 = f27/f28; y1/y2 = f29/f30; b0,b1,b2 = f3,f5,f6; a1,a2 = f31,f1;
//     the result is stored back with fctiwz/stfiwx through the stack word r1+8).
//     The native run is the interpreter's arithmetic step by step (std::fma,
//     float rounding, fctiwz saturation, both paired-single lanes as the guest
//     writes them), so every FPR, CR0, r0/r5/r12, CTR, the two stack words and
//     the samples equal the guest's. Declines: ctr 0, samples overlapping the
//     stack words or the constant, a fault or an address wrap. Installed only
//     over the 41 words (lis/lfd immediates free).
//   ResDicFind(tail=ADDR)
//     the whole Patricia-trie name lookup function (r3 = dictionary,
//     r4 = name, r5 = name length; returns the entry or 0), including its
//     linked bit-test helper; `tail` = the epilogue block (verify checkpoint).
//     Installed only when the function's 56 words (the `bl` to the helper
//     compared by opcode, its target by its 10 words) match the NW4F
//     ResDicPatricia::Find code: a re-linked or recompiled copy of the same
//     library matches wherever it sits (scan() finds the addresses).
// The loop hooks stop at the instruction budget on an iteration boundary
// (pc = H, state exactly as the guest's after that iteration), so a slice
// ends where the guest's would and a corrupt cyclic list cannot hang the host.
enum class Kind : uint8_t { fit, addr, strlen_loop, resdic, u16copy, biquad };

struct Params {
    Kind kind = Kind::fit;
    uint32_t node = 0, key = 0, tmp = 0;  // registers (cur = node for strlen, i = node for u16copy)
    uint32_t dst = 0;                     // u16copy: destination base register (key = source)
    uint32_t exit_a = 0, exit_b = 0;      // found/below/exit/tail ; end (0 = none)
    // lock60c (fit / addr, optional): heap=rN (register holding the heap object) and head=0xNN (offset of
    // its free-list head word) enable the shadow free-list index (runtime/heap_index.h).
    uint32_t heap = kNoReg, head_off = 0;
    static constexpr uint32_t kNoReg = 0xFFu;
    bool indexable() const { return (kind == Kind::fit || kind == Kind::addr) && heap != kNoReg; }
};

// One native run of a hook at `hook`. ok=false: decline (nothing was written).
struct Outcome {
    bool ok = false;
    std::array<uint32_t, 32> gpr{};
    uint32_t gpr_mask = 0;  // bit n: gpr[n] written
    uint8_t cr0 = 0;
    bool cr0_set = false;
    bool ca_clear = false;  // XER.CA cleared (sraw of a non-negative byte)
    uint32_t lr = 0;
    bool lr_set = false;
    uint32_t ctr = 0;
    bool ctr_set = false;
    // u16copy: `copy.size()` big-endian halfwords stored from `copy_dst` (the
    // destination range was probed writable; apply() stores them).
    uint32_t copy_dst = 0;
    std::vector<uint16_t> copy;
    // biquad: `copy32.size()` big-endian words stored from `copy32_dst` (probed
    // writable), and the FPRs it leaves (bit n of fpr_mask: both lanes of fpr[n]).
    uint32_t copy32_dst = 0;
    std::vector<uint32_t> copy32;
    std::array<std::array<uint64_t, 2>, 32> fpr{};
    uint32_t fpr_mask = 0;
    uint32_t pc = 0;
    uint64_t count = 0;     // guest instructions the guest code executes
    uint32_t mem_n = 0;     // stack words written, in guest order
    std::array<uint32_t, 2> mem_at{}, mem_value{};
    bool partial = false;   // stopped at the budget (pc = hook)
};

// Pure: reads guest memory only. `limit` = remaining instruction budget for
// the loop hooks (at least one iteration always runs); ResDicFind ignores it.
Outcome run(const Params& p, const CPUContext& cpu, const GuestMemory& memory,
            uint32_t hook, uint64_t limit);
// Writes the stack words (in guest order), then the registers. Throws
// GuestFault from a stack write before any register changed.
void apply(const Outcome& o, CPUContext& cpu, GuestMemory& memory, uint32_t hook);

// True when the guest words at `hook` are the code the row names (always true
// for the heap / strlen rows, whose layout the profile author vouches for).
bool verify_pattern(const Params& p, const GuestMemory& memory, uint32_t hook);

// Finds every copy of the NW4F code in a big-endian text image loaded at
// `base` (4-byte aligned). `spec` is a ready [hle_hooks] value.
struct Hit { uint32_t address; std::string spec; };
std::vector<Hit> scan(const uint8_t* text, size_t size, uint32_t base);

Params parse(std::string_view spec);           // throws std::runtime_error
// lock60c NWIIU_HLE_LEAF_HEAP="ADDR=rN@0xOFF[,ADDR=rN@0xOFF...]": heap register + head offset for the fit / addr
// row at ADDR, for modules generated before the rows carried heap=/head= (the specs are baked into the
// generated module; the patch coverage does not depend on them). True when it applied to `p`; throws on a
// malformed list or a clashing register.
bool apply_heap_override(const char* list, uint32_t address, Params& p);
std::vector<uint32_t> exits(const Params& p);  // verify checkpoints
bool is_leaf_hook(std::string_view name);

int mode();  // NWIIU_HLE_LEAF at registration: 0 off, 1 native, 2 verify
// NWIIU_HLE_LEAF_OFF=Name[,Name...] (pmcsmain): rows of these hook names are
// not installed even with NWIIU_HLE_LEAF on (A/B one hook; "all" = every one).
bool name_off(std::string_view name, const char* list);

struct Stats {
    uint64_t calls = 0, native = 0, partial = 0, declined = 0, verified = 0,
             mismatches = 0, count_mismatches = 0, guest_instructions = 0;
};
Stats stats();
void reset_stats();

// nxsched NWIIU_NX_LEAF_FAST=1|verify (native_hooks.cpp): per-host-thread parameter copies, no session lock per call.
// hits = the calling thread's own hits plus every thread's flushed blocks of 1024 (exact on one thread).
struct FastStats {
    uint64_t hits = 0, fills = 0, verified = 0, mismatches = 0;
};
FastStats fast_stats();
void reset_fast_stats();  // the calling thread's hits and the globals

namespace detail {  // counters, bumped by the thunks in native_hooks.cpp
void count_call();
uint64_t count_native(bool partial, uint64_t guest_instructions);  // returns native count
bool count_fast_native(bool partial, uint64_t guest_instructions);  // nxsched: per-thread block; true = summary due
void count_fast_call_only();                                          // nxsched: a fast-path call that declined
uint64_t count_declined();
uint64_t count_verified();
uint64_t count_mismatch();
void count_count_mismatch();
} // namespace detail
} // namespace nwii::runtime::leaf
