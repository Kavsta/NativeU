// SPDX-License-Identifier: MPL-2.0
// (swhd-base yexpshaderall) MPL-2.0. The runtime's variant key, for host tools: VERBATIM copies of
// runtime/src/gfx/deko/shaders_dk.cpp hash_words4, gather_state, texture_unit_state, texture_state_hash, variant_core,
// declared_block_bytes and (gspack) texture_state_hash_at + geometry_variant_key (tools/swhdbase/test_variant_key_sync.py fails when a body differs), plus variant_key(),
// which is translate()'s keyFor. A translation record made on a computer (dksh_cache transrec) is found by the
// console only when this key is the console's: keep the two in step (the sync test + transrec --check against a
// console's or the rig's own shadercache_dk_translations.bin prove it).
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "canon_fetch.h"
#include "strict_mul.h"
#include "yexp/yexp_gs.h"  // (swhd-base gspack) the GS seeds, record stages

#ifndef DK_UNIFORM_BUF_MAX_SIZE
#define DK_UNIFORM_BUF_MAX_SIZE 0x10000  // deko3d.h
#endif

namespace variant_key {
using Latte::REGADDR;
constexpr size_t kStateWords = 112;  // one stage: at most 2 + 32 + 3 + 4 + 2 + 2 + 44 (vertex)

// ---- verbatim from shaders_dk.cpp (begin)
inline uint64_t hash_words4(const uint32_t* w, size_t count, uint64_t seed) {
    uint64_t h[4] = {seed, seed ^ 0xC2B2AE3D27D4EB4Full, seed ^ 0x165667B19E3779F9ull, seed ^ 0x27D4EB2F165667C5ull};
    size_t i = 0;
    for (; i + 8 <= count; i += 8)
        for (int l = 0; l < 4; l++) {
            uint64_t v = uint64_t(w[i + l * 2]) | uint64_t(w[i + l * 2 + 1]) << 32;
            h[l] = (h[l] ^ v) * 0xFF51AFD7ED558CCDull;
            h[l] ^= h[l] >> 32;
        }
    uint64_t r = h[0] ^ (h[1] * 31) ^ (h[2] * 1009) ^ (h[3] * 65537);
    for (; i < count; i++) r = (r ^ w[i]) * 0x100000001B3ull;
    return r ^ (r >> 29) ^ count;
}

inline size_t gather_state(const uint32_t* regs, bool vertex, uint32_t primitive, bool shared, bool own, uint32_t* out,
                    size_t count) {
    auto append = [&](const uint32_t* words, size_t length) {
        memcpy(out + count, words, length * sizeof(uint32_t));
        count += length;
    };
    auto put = [&](uint32_t first, uint32_t length) { append(regs + first, length); };
    if (shared) {
        put(mmSPI_PS_IN_CONTROL_0, 2);
        put(mmSPI_PS_INPUT_CNTL_0, std::min<uint32_t>(regs[mmSPI_PS_IN_CONTROL_0] & 0x3F, 32));
        uint32_t primitiveState[] = {primitive, regs[mmSPI_INTERP_CONTROL_0] & (1u << 1), regs[mmVGT_STRMOUT_EN]};
        append(primitiveState, 3);
        if (regs[mmVGT_STRMOUT_EN])
            for (uint32_t buffer = 0; buffer < 4; ++buffer) put(mmVGT_STRMOUT_VTX_STRIDE_0 + buffer * 4, 1);
        put(REGADDR::VGT_GS_MODE, 1);
        put(REGADDR::SQ_CONFIG, 1);
        uint32_t transformState[] = {regs[REGADDR::PA_CL_VTE_CNTL] & 0x3F, regs[REGADDR::PA_CL_CLIP_CNTL] & (1u << 19)};
        append(transformState, 2);
    }
    if (!own) return count;
    if (vertex) {
        put(mmSQ_VTX_SEMANTIC_0, 32);
        put(mmSPI_VS_OUT_ID_0, 10);
        put(mmSPI_VS_OUT_CONFIG, 1);
        put(mmPA_CL_VS_OUT_CNTL, 1);
    } else {
        put(mmCB_SHADER_MASK, 1);
        put(mmCB_SHADER_CONTROL, 1);
        put(mmDB_SHADER_CONTROL, 1);
        put(mmSPI_INPUT_Z, 1);
        put(REGADDR::SX_ALPHA_TEST_CONTROL, 1);
        uint32_t depth = regs[REGADDR::DB_DEPTH_CONTROL] & 0x83;
        append(&depth, 1);
        put(REGADDR::CB_COLOR_CONTROL, 1);
        put(REGADDR::CB_TARGET_MASK, 1);
        put(mmCB_COLOR0_INFO, 8);
    }
    return count;
}

inline uint32_t texture_unit_state(const uint32_t* regs, bool vertex, uint32_t t) {
    const auto* w = regs + (vertex ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS) + t * 7;
    return (w[0] & 7) | (w[4] & 0x300);
}

inline uint64_t texture_state_hash(const uint32_t* regs, bool vertex, uint32_t mask) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ mask;
    for (; mask; mask &= mask - 1) {
        uint32_t t = __builtin_ctz(mask);
        h = (h ^ (texture_unit_state(regs, vertex, t) | t << 16)) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    return h;
}

inline uint64_t texture_state_hash_at(const uint32_t* regs, uint32_t base, uint32_t mask) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ mask;
    for (; mask; mask &= mask - 1) {
        const uint32_t t = __builtin_ctz(mask);
        const uint32_t* w = regs + base + t * 7;
        h = (h ^ (((w[0] & 7) | (w[4] & 0x300)) | t << 16)) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    return h;
}

inline uint64_t variant_core(const uint32_t* regs, bool vertex, const LatteFetchShader* fetch, uint32_t exports) {
    std::array<uint32_t, kStateWords + 48> state;
    size_t count = gather_state(regs, vertex, regs[REGADDR::VGT_PRIMITIVE_TYPE] & 0x3F, true, false, state.data(), 0);
    auto put = [&](uint32_t first, uint32_t length) {
        memcpy(state.data() + count, regs + first, length * sizeof(uint32_t));
        count += length;
    };
    if (vertex) {
        // each fetch attribute's slot, a byte each (0xFF: none), four to a word, at most 32 words
        uint32_t packed = 0, bytes = 0, attributes = 0;
        if (fetch)
            for (const auto& group : fetch->bufferGroups)
                for (int i = 0; i < group.attribCount && bytes < 4 * 32; ++i) {
                    // (yexpcanon) the decompiler's own lookup: slots the clear mask clears are no input
                    const sint32 found = LatteDecompiler_VertexInputSlot(regs, group.attrib[i].semanticId);
                    const uint32_t slot = found < 0 ? 0xFF : uint32_t(found);
                    packed |= slot << (8 * (bytes++ & 3));
                    if ((bytes & 3) == 0) { state[count++] = packed; packed = 0; }
                    attributes++;
                }
        if (bytes & 3) state[count++] = packed;
        state[count++] = attributes;
        if (exports == ~0u) {
            put(mmSPI_VS_OUT_ID_0, 10);
        } else {  // the exported parameters' out ids, a byte each
            packed = bytes = 0;
            for (uint32_t i = 0; i < 32; i++) {
                if (!(exports >> i & 1)) continue;
                packed |= ((regs[mmSPI_VS_OUT_ID_0 + i / 4] >> (8 * (i % 4))) & 0xFF) << (8 * (bytes++ & 3));
                if ((bytes & 3) == 0) { state[count++] = packed; packed = 0; }
            }
            if (bytes & 3) state[count++] = packed;
            state[count++] = exports;
        }
        put(mmSPI_VS_OUT_CONFIG, 1);
        put(mmPA_CL_VS_OUT_CNTL, 1);
    } else {
        put(mmCB_SHADER_MASK, 1);
        put(mmCB_SHADER_CONTROL, 1);
        put(mmDB_SHADER_CONTROL, 1);
        put(mmSPI_INPUT_Z, 1);
        put(REGADDR::SX_ALPHA_TEST_CONTROL, 1);
        state[count++] = regs[REGADDR::DB_DEPTH_CONTROL] & 0x83;
        put(REGADDR::CB_COLOR_CONTROL, 1);
        put(REGADDR::CB_TARGET_MASK, 1);
    }
    return hash_words4(state.data(), count, vertex ? 0x1111 : 0x2222);
}

inline uint32_t declared_block_bytes(const std::string& glsl, bool vertex, int i, bool geometry = false) {
    char name[32];
    snprintf(name, sizeof name, "uf_block%s%d[", geometry ? "GS" : vertex ? "VS" : "PS", i);
    const size_t at = glsl.find(name);
    if (at == std::string::npos) return 0;
    const unsigned long n = strtoul(glsl.c_str() + at + strlen(name), nullptr, 10);
    return uint32_t(std::min<unsigned long>(n, DK_UNIFORM_BUF_MAX_SIZE / 16) * 16);
}
inline uint64_t geometry_variant_key(const uint32_t* regs, uint64_t base, uint32_t units, uint64_t strictTerm) {
    std::array<uint32_t, kStateWords + 32> state;
    size_t count = gather_state(regs, true, regs[REGADDR::VGT_PRIMITIVE_TYPE] & 0x3F, true, false, state.data(), 0);
    auto put = [&](uint32_t first, uint32_t length) {
        memcpy(state.data() + count, regs + first, length * sizeof(uint32_t));
        count += length;
    };
    put(mmSPI_VS_OUT_ID_0, 10);
    put(mmSPI_VS_OUT_CONFIG, 1);
    put(mmPA_CL_VS_OUT_CNTL, 1);
    put(mmVGT_GS_OUT_PRIM_TYPE, 1);
    put(mmSQ_GS_VERT_ITEMSIZE, 1);
    put(mmSQ_GSVS_RING_ITEMSIZE, 1);
    return hash_words4(state.data(), count, yexp_gs::kSeedGeometry) ^ (base * 0xFF51AFD7ED558CCDull + 0x2545F4914F6CDD1Dull) ^
           texture_state_hash_at(regs, REGADDR::SQ_TEX_RESOURCE_WORD0_N_GS, units) * 0xC2B2AE3D27D4EB4Full ^ strictTerm;
}
// ---- verbatim from shaders_dk.cpp (end)


// shaders_dk.cpp hash_bytes (the GLSL hash, seed 0x1111 / 0x2222, and the program / fetch hashes, default seed)
inline uint64_t hash_bytes(const void* bytes, size_t size, uint64_t hash = 0x9E3779B97F4A7C15ull) {
    const auto* p = static_cast<const uint8_t*>(bytes);
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        uint64_t word;
        memcpy(&word, p + i, 8);
        hash = (hash ^ word) * 0xFF51AFD7ED558CCDull;
        hash ^= hash >> 32;
    }
    for (; i < size; ++i) hash = (hash ^ p[i]) * 0x100000001B3ull;
    return hash ^ (hash >> 29);
}

// (yexpshaderall) YEXP_DK_CANON_FETCH=1: the runtime's own canonical fetch term (runtime/src/gfx/deko/canon_fetch.h)
inline uint64_t canonical_fetch_hash(const LatteFetchShader* fetch) { return canon_fetch::hash(fetch); }
inline bool canon_fetch_on() { return canon_fetch::on(); }
constexpr uint64_t kCanonFetchTag = canon_fetch::kTag;

// translate()'s keyFor: base = program hash ^ 0x1111 (vertex) / 0x2222 (pixel), fsKey = hash_bytes of the fetch
// program's bytes (vertex), unfetched = LatteDecompiler_UnfetchedVertexInputs (vertex), strictTerm =
// gfxdk::strict_mul_key_term(strict_mul_for(mode, vertex))
inline uint64_t variant_key(const uint32_t* regs, bool vertex, const LatteFetchShader* fetch, uint64_t base, uint64_t fsKey,
                            uint32_t units, uint32_t exports, uint32_t unfetched, uint64_t strictTerm) {
    return (variant_core(regs, vertex, fetch, exports) ^ (base * 0xFF51AFD7ED558CCDull + 0x2545F4914F6CDD1Dull)) ^
           (vertex ? fsKey * 31 : 0) ^ texture_state_hash(regs, vertex, units) * 0xC2B2AE3D27D4EB4Full ^
           uint64_t(unfetched) * 0x9E3779B97F4A7C15ull ^ strictTerm;
}
}  // namespace variant_key
