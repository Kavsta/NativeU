// nxmaskmerge (mk8shader brief 2): same-mask merge of the optimised fragment text, and the --class-report counters.
// Host tool only. Works on spirv-cross output of the --opt module, where the translator's `if (execActive)` blocks
// have become `if (_N)` on SSA-like bool temporaries. Two selections on the same local bool `_N` (or `_N` / `!_N`)
// at the same nesting level become one when everything between them can move out of the way:
//  - plain declarations without an initialiser move up;
//  - a statement or compound that neither reads what the first selection writes nor writes what it reads (or the
//    condition) moves up; one that cannot move up must be independent of the second selection and moves down;
//  - neither branch of either selection may write the condition, and nothing that moves may hold a discard,
//    break, continue or return (no kill, no loop edge); case labels stop the merge.
// Anything the parser does not know (else-if chains, comments, preprocessor lines inside main, out / inout
// parameters, image / buffer stores, atomics) leaves the whole shader untouched with a note.
// Exact by construction under those rules: every statement keeps its control condition and sees the same values.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace nwii::nx {

struct MaskMergeResult {
    std::string glsl;    // merged text (== input when merged == 0)
    unsigned merged = 0; // selection pairs merged
    unsigned moved = 0;  // statements / compounds moved out of the way (declarations not counted)
    std::string note;    // why the shader was left alone ("" = parsed)
};

MaskMergeResult mask_merge(const std::string& glsl);

// --class-report: Maxwell instructions of a DKSH (schedule words excluded) and how many are moves / selects and
// control flow (SSY, SYNC, BRA, BRK, PBK, PCNT, CONT). Opcode classes as fableshader2 dis.py (longest prefix over
// the emitInsn constants of nv50_ir_emit_gm107.cpp). All zero for a buffer that is not a DKSH.
struct ClassCount {
    uint32_t insns = 0;
    uint32_t moves = 0;
    uint32_t flow = 0;
};
ClassCount class_count(const uint8_t* dksh, size_t size);
// One 64-bit instruction word -> 0 other, 1 move / select, 2 control flow.
int maxwell_class(uint64_t insn);

}  // namespace nwii::nx
