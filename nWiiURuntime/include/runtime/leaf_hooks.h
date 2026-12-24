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
enum class Kind : uint8_t { fit, addr, strlen_loop, resdic, u16copy };

struct Params {
    Kind kind = Kind::fit;
    uint32_t node = 0, key = 0, tmp = 0;  // registers (cur = node for strlen, i = node for u16copy)
    uint32_t dst = 0;                     // u16copy: destination base register (key = source)
    uint32_t exit_a = 0, exit_b = 0;      // found/below/exit/tail ; end (0 = none)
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
std::vector<uint32_t> exits(const Params& p);  // verify checkpoints
bool is_leaf_hook(std::string_view name);

int mode();  // NWIIU_HLE_LEAF at registration: 0 off, 1 native, 2 verify

struct Stats {
    uint64_t calls = 0, native = 0, partial = 0, declined = 0, verified = 0,
             mismatches = 0, count_mismatches = 0, guest_instructions = 0;
};
Stats stats();
void reset_stats();

namespace detail {  // counters, bumped by the thunks in native_hooks.cpp
void count_call();
uint64_t count_native(bool partial, uint64_t guest_instructions);  // returns native count
uint64_t count_declined();
uint64_t count_verified();
uint64_t count_mismatch();
void count_count_mismatch();
} // namespace detail
} // namespace nwii::runtime::leaf
