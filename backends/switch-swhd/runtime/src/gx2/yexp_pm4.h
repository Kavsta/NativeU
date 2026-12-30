// SPDX-License-Identifier: MPL-2.0
// (swhd-base gx2vis) Pure classification of one raw PM4 packet header (yexp_gx2.cpp pm4_translate). Host tested:
// tools/swhdbase/test_gx2vis.cpp.
#pragma once
#include <cstdint>

namespace yexp_pm4 {

enum Kind {
    kFiller,  // type 2: one word, nothing
    kRaw,     // type 0 register write that fits: not understood, skipped
    kBad,     // other type, or longer than the list: the rest of the list cannot be read
    kRegs,    // type-3 SET_* with at least one register value
    kEmpty,   // type-3 SET_* with the offset word only (GX2 writes these for a shader table of size 0): sets nothing
    kNop,     // IT_NOP
    kOther,   // any other type-3 opcode: not understood, skipped
};

// type-3 register packets: the first register of their offset 0 (Latte register file indices); 0 = not one
inline uint32_t register_base(uint32_t opcode) {
    switch (opcode) {
    case 0x68: return 0x2000;  // IT_SET_CONFIG_REG
    case 0x69: return 0xA000;  // IT_SET_CONTEXT_REG
    case 0x6A: return 0xC000;  // IT_SET_ALU_CONST
    case 0x6B: return 0xF3E0;  // IT_SET_BOOL_CONST
    case 0x6C: return 0xF880;  // IT_SET_LOOP_CONST
    case 0x6D: return 0xE000;  // IT_SET_RESOURCE
    case 0x6E: return 0xF000;  // IT_SET_SAMPLER
    case 0x6F: return 0xF3FC;  // IT_SET_CTL_CONST
    default: return 0;
    }
}

struct Packet {
    Kind kind;
    uint32_t size;    // words the packet takes, header included (1 for filler; 0 for kBad)
    uint32_t count;   // payload words
    uint32_t opcode;  // type 3 only
    uint32_t base;    // register_base(opcode)
};

// hdr: the word at index i of a list of `words` words
inline Packet classify(uint32_t hdr, uint32_t i, uint32_t words) {
    const uint32_t type = hdr >> 30;
    if (type == 2) return {kFiller, 1, 0, 0, 0};
    const uint32_t count = ((hdr >> 16) & 0x3FFF) + 1;
    const bool fits = i < words && count <= words - i - 1;
    if (type == 0 && fits) return {kRaw, 1 + count, count, 0, 0};
    if (type != 3 || !fits) return {kBad, 0, count, 0, 0};
    const uint32_t opcode = (hdr >> 8) & 0xFF;
    const uint32_t base = register_base(opcode);
    const Kind k = base ? (count >= 2 ? kRegs : kEmpty) : opcode == 0x10 ? kNop : kOther;
    return {k, 1 + count, count, opcode, base};
}

}  // namespace yexp_pm4
