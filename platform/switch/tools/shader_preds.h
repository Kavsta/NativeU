// nxpredgate (fableshader2 brief 1): uniform-only predicates and the texture gate, on the deko3d GLSL that
// spirv-cross writes for a translated fragment shader (dk_glsl: plain, unoptimised SPIR-V). Host tool only.
//
// The translator keeps the Latte exec mask in `execActive`, pushes it on `execStack`, and sets it from predicates
// `bool predN_M = <compare>;`. A predicate is uniform-only when its compare reads one register component of the
// PsRegs uniform block and a constant (`floatBitsToInt(_215.b[4].z) >= 2`, `_215.b[13].x == 1.0`).
//
// --pred-table: list those predicates (byte offset in the block, int/uint/float compare, constant) for the
// NWIIU_NX_PRED_CENSUS counters (nx/pred_census.h format).
// --tex-gate: a texture fetch (and its latte_rsw swizzle) whose result is only read inside the `if (execActive)`
// block right after it moves into that block, when the mask there depends on uniform-only predicates alone. The
// mask state is a linear walk of main (push, predicate store, else, pop). Inside a guest loop, or after a mask
// statement the walk does not know, nothing is moved (an unknown statement leaves the whole shader as it was).
// Uniform control flow keeps implicit-LOD derivatives defined, so the picture is the same by construction.
#pragma once

#include "../include/nx/pred_census.h"

#include <string>
#include <vector>

namespace nwii::nx {

struct UniformPred {
    std::string name;          // pred13_0
    bool simple = false;       // one register component vs a constant: has a census entry
    predcensus::Pred pred{};   // valid when simple
};

struct PredScan {
    bool block_ok = false;     // the PsRegs block was found and laid out (all members vec4 / uvec4)
    unsigned preds = 0;        // all `bool predN_M = ...;` in the shader
    std::vector<UniformPred> uniform;  // uniform-only ones, in order of appearance
    unsigned simple() const {
        unsigned n = 0;
        for (const auto& u : uniform) n += u.simple;
        return n;
    }
};
PredScan scan_preds(const std::string& glsl);

// Table lines (nx/pred_census.h format) of the simple uniform predicates, index = order among the simple ones.
std::string pred_table_lines(const std::string& hash, const PredScan& scan);

struct GateResult {
    std::string glsl;          // the input when nothing moved
    unsigned sites = 0;        // top-level texture fetches followed by an `if (execActive)` block
    unsigned moved = 0;        // fetches moved into their block
    std::string note;          // why nothing was moved (unknown mask statement ...), empty otherwise
};
GateResult tex_gate(const std::string& glsl);

// Item 1 (predicate variants): `bits` ('0'/'1', one per simple uniform predicate in table order) replace those
// predicates' compares with the constant. Empty string + *error on a length / character mismatch.
std::string apply_pred_values(const std::string& glsl, const PredScan& scan, const std::string& bits,
                              std::string* error);

}  // namespace nwii::nx
