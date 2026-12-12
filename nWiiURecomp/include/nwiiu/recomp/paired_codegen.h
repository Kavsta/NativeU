#pragma once

#include "nwiiu/analyzer/ppc_instruction.h"

#include <span>

namespace nwiiu::recomp {

inline bool paired_float_candidate(const analyzer::PpcInstruction& op) {
    return op.opcode() == 56 && !op.ps_w() && op.ps_i() == 0;
}

// Concentrate the extra inline code in dense vector and matrix kernels.
// The selection depends only on instructions, independent of title and PC.
inline bool use_paired_loads(std::span<const uint32_t> code) {
    if (code.size() < 17) return false;
    unsigned products = 0;
    bool load = false;
    for (uint32_t word : code) {
        const analyzer::PpcInstruction op{word};
        if (op.opcode() == 4) {
            switch (op.xo5()) {
            case 12: case 13: case 14: case 15: case 25: case 29:
                ++products;
                break;
            }
        } else if (paired_float_candidate(op)) {
            load = true;
        }
        if (load && products >= 16) return true;
    }
    return false;
}
} // namespace nwiiu::recomp
