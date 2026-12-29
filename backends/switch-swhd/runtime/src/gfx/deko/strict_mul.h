// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp bow) YEXP_STRICT_MUL: the GPU's multiplication rule (MUL / MULADD / DOT: 0 * anything = 0, also for an
// infinite or NaN operand) in the deko3d renderer's translations. Latte's legacy multiply gives 0 where IEEE gives NaN
// (0 * inf from a normalize of a zero vector, rsqrt(0), a division by 0); the NaN reaches the colour output and a unorm
// target stores it as 0: black. Cemu's default ("accurate multiplication") and the Vulkan renderer's
// (gfx/vulkan/shaders.cpp WWHD_STRICT_MUL) emulate it; this renderer only did for vertex shaders with an unfilled
// input (strictMulUnfetchedInputs, docs/switch-port.md "Rito post office"). Yoshi's yarn bow on the blue block of 1-1
// came out black on the Switch from that.
//   YEXP_STRICT_MUL=1 (or all): every stage; ps: pixel shaders; vs: vertex shaders; unset / 0 / anything else: off.
// The decompiler's finiteness analysis (WWHD_MUL_FINITE) keeps a plain multiply where neither operand can be
// infinite or NaN, so only those products pay the selects. A translation with the rule has another GLSL text (so
// another DKSH key) and its variant key gets strict_mul_key_term: every key of a session without the word stays as it
// was, and a translation record of one mode is never reused in the other. Pure logic: host tests include it.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gfxdk {
enum : uint8_t { kStrictMulOff = 0, kStrictMulPixel = 1, kStrictMulVertex = 2, kStrictMulAll = 3 };

inline uint8_t strict_mul_parse(const char* v) {
    if (!v) return kStrictMulOff;
    if (!strcmp(v, "1") || !strcmp(v, "all")) return kStrictMulAll;
    if (!strcmp(v, "ps")) return kStrictMulPixel;
    if (!strcmp(v, "vs")) return kStrictMulVertex;
    return kStrictMulOff;
}

// the process's mode (read once)
inline uint8_t strict_mul_mode() {
    static const uint8_t mode = strict_mul_parse(getenv("YEXP_STRICT_MUL"));
    return mode;
}

inline bool strict_mul_for(uint8_t mode, bool vertex) { return (mode & (vertex ? kStrictMulVertex : kStrictMulPixel)) != 0; }

// (swhd-base) YEXP_MUL_FMZ=1: the rule's multiplies as Maxwell's FMUL.FMZ (uam patch 15, our uam fork's -z latte):
// the decompiler writes mul_nonIEEE in Cemu's branch form (the shape uam matches), uam emits each as one FMUL.FMZ,
// so YEXP_STRICT_MUL costs no selects. Another uamId (shader_files.cpp) and another key term. Read once.
inline bool mul_fmz_parse(const char* v) { return v && !strcmp(v, "1"); }
inline bool mul_fmz_on() {
    static const bool on = mul_fmz_parse(getenv("YEXP_MUL_FMZ"));
    return on;
}

// the term translate's variant key gets: 0 without the rule (keys as before)
inline uint64_t strict_mul_key_term(bool strict, bool fmz) {
    return strict ? (fmz ? 0x6A09E667F3BCC909ull : 0xB0E5A17D1C3F9E27ull) : 0;
}
inline uint64_t strict_mul_key_term(bool strict) { return strict_mul_key_term(strict, mul_fmz_on()); }
}  // namespace gfxdk
