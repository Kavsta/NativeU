// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base yexpshaderall) licence TBD by USER. YEXP_DK_CANON_FETCH=1 (default off): a vertex variant's key takes the fetch
// shader as the GLSL translation reads it instead of the hash of the fetch program's bytes (shaders_dk.cpp translate).
// Per attribute, in the decompiler's order (buffer groups, then attributes): semantic, format, number format, sign,
// endian swap, destination selects, fetch type, the divisor of instance data, whether the buffer index is valid. Not
// the offsets or the strides (the vertex layout: deko3d vertex state, not GLSL), not the divisor of vertex data (Cemu's
// fetch-program parser leaves -1 there, the runtime's compact builder 0). Measured (yexpshaderall, 46,362 recorded and
// Cemu-derived Yoshi variants): 0 keys with two outputs; HW keys made from Cemu states alone 89.0 % -> 98.5 %.
// The term is tagged, so a session with the word never uses a record made without it (other keys). Pure logic: host
// tools (dksh_cache transrec, variant_key_test) include it.
#pragma once
#include <array>
#include <cstdint>
#include <cstdlib>

#include "Cafe/HW/Latte/Core/FetchShader.h"

namespace canon_fetch {
constexpr uint64_t kTag = 0x5DEECE66D1F2C3B5ull;

inline uint64_t mix(uint64_t h, uint32_t w) {
    h = (h ^ w) * 0xFF51AFD7ED558CCDull;
    return h ^ (h >> 32);
}

inline uint64_t hash(const LatteFetchShader* fetch) {
    if (!fetch) return kTag;
    uint64_t h = kTag;
    uint32_t n = 0;
    for (const auto& group : fetch->bufferGroups)
        for (int i = 0; i < group.attribCount; ++i) {
            const LatteParsedFetchShaderAttribute& a = group.attrib[i];
            h = mix(h, uint32_t(a.semanticId) | uint32_t(a.format) << 8 | uint32_t(a.nfa) << 16 | uint32_t(a.isSigned) << 20 |
                           uint32_t(a.endianSwap) << 24 | uint32_t(a.attributeBufferIndex >= 16) << 30);
            h = mix(h, uint32_t(a.ds[0]) | uint32_t(a.ds[1]) << 8 | uint32_t(a.ds[2]) << 16 | uint32_t(a.ds[3]) << 24);
            h = mix(h, uint32_t(a.fetchType));
            h = mix(h, a.fetchType == LatteConst::VertexFetchType2::INSTANCE_DATA ? uint32_t(a.aluDivisor) : 0u);
            n++;
        }
    return mix(h, n) ^ kTag;
}

inline bool on() {
    static const bool v = [] {
        const char* e = getenv("YEXP_DK_CANON_FETCH");
        return e && *e == '1';
    }();
    return v;
}
}  // namespace canon_fetch
