// SPDX-License-Identifier: MPL-2.0
// (swhd-base gspack) MPL-2.0. The geometry-shader programs of dksh_cache translate / transrec --gs (translate.cpp),
// pure logic (host unit test: tools/swhdbase/test_gs_programs.sh, synthetic data).
//
// A Cemu cache holds each geometry shader (GS) with its copy shader and the registers of the draw that built it; a
// pipeline state drawn in GS mode names neither program, only their addresses in that session. The GS of a state is
// the one whose GX2SetGeometryShader words (runtime/src/yexp/yexp_gs.h geometry_shader_writes) are the state's and
// whose two programs have the sizes the state's registers give. The runtime keys a GS by both programs' bytes and the
// ES's ring parameter count (shaders_dk.cpp translate_geometry: geometry_base below; test_variant_key_sync.py keeps
// the two in step).
//
// WGP1 file: "WGP1", u32 count, then per GS: u32 GS program size + bytes, u32 copy shader size + bytes, u32 register
// count + {u16 register, u32 value}. Little-endian. Game-derived (programs): local data only, never a repository.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "yexp/yexp_gs.h"

namespace gs_programs {

struct GsProgram {
    std::vector<uint8_t> gs, copy;
    std::unordered_map<uint32_t, uint32_t> regs;
    uint64_t gsHash = 0, copyHash = 0;
};

// WGP1 bytes -> out (appended); false when d is not a whole WGP1 file. hash: the runtime's program hash
// (shaders_dk.cpp hash_bytes, default seed) of a program's bytes.
template <class Hash>
bool read_wgp1(const std::vector<uint8_t>& d, std::vector<GsProgram>& out, Hash&& hash) {
    if (d.size() < 8 || memcmp(d.data(), "WGP1", 4)) return false;
    auto u32 = [&](size_t at) {
        uint32_t v;
        memcpy(&v, d.data() + at, 4);
        return v;
    };
    const uint32_t count = u32(4);
    size_t at = 8;
    auto take = [&](std::vector<uint8_t>& v) {
        if (at + 4 > d.size()) return false;
        const uint32_t n = u32(at);
        if (n > d.size() - at - 4) return false;
        v.assign(d.data() + at + 4, d.data() + at + 4 + n);
        at += 4 + size_t(n);
        return true;
    };
    std::vector<GsProgram> got;
    for (uint32_t i = 0; i < count; i++) {
        GsProgram g;
        if (!take(g.gs) || !take(g.copy) || at + 4 > d.size()) return false;
        const uint32_t n = u32(at);
        at += 4;
        if (n > (d.size() - at) / 6) return false;
        for (uint32_t r = 0; r < n; r++, at += 6) {
            uint16_t reg;
            memcpy(&reg, d.data() + at, 2);
            g.regs[reg] = u32(at + 2);
        }
        g.gsHash = hash(g.gs.data(), g.gs.size());
        g.copyHash = hash(g.copy.data(), g.copy.size());
        got.push_back(std::move(g));
    }
    if (at != d.size()) return false;
    for (auto& g : got) out.push_back(std::move(g));
    return true;
}

// the registers GX2SetGeometryShader writes other than the two program addresses and the out ids
inline constexpr uint32_t kMatchRegs[] = {yexp_gs::kSqPgmStartGs + 1, yexp_gs::kSqPgmResourcesGs, yexp_gs::kVgtGsOutPrimType,
                                          yexp_gs::kSqGsVertItemsize, yexp_gs::kSqPgmStartVs + 1, yexp_gs::kSqPgmResourcesVs,
                                          yexp_gs::kPaClVsOutCntl, yexp_gs::kSpiVsOutConfig, yexp_gs::kSqGsvsRingItemsize};

// the GS programs of a GS-mode state's registers (regs: the full register file, 0x10000 words). Several when the
// registers cannot tell them apart: then those at the state's own program addresses when any are, else all.
inline std::vector<const GsProgram*> for_state(const uint32_t* regs, const std::vector<GsProgram>& all) {
    std::vector<const GsProgram*> out;
    for (const GsProgram& g : all) {
        if (g.gs.empty() || g.copy.empty() || g.gs.size() != size_t(regs[yexp_gs::kSqPgmStartGs + 1]) << 3 ||
            g.copy.size() != size_t(regs[yexp_gs::kSqPgmStartVs + 1]) << 3)
            continue;
        bool same = true;
        for (uint32_t r : kMatchRegs) {
            auto it = g.regs.find(r);
            if ((it == g.regs.end() ? 0u : it->second) != regs[r]) same = false;
        }
        if (same) out.push_back(&g);
    }
    if (out.size() > 1) {
        std::vector<const GsProgram*> at;
        for (const GsProgram* g : out) {
            auto a = g->regs.find(yexp_gs::kSqPgmStartGs), c = g->regs.find(yexp_gs::kSqPgmStartVs);
            if (a != g->regs.end() && c != g->regs.end() && a->second == regs[yexp_gs::kSqPgmStartGs] &&
                c->second == regs[yexp_gs::kSqPgmStartVs])
                at.push_back(g);
        }
        if (!at.empty()) out = std::move(at);
    }
    return out;
}

// shaders_dk.cpp translate_geometry's base: the GS program's and its copy shader's hashes, the ES's ring parameter
// count (as the runtime keeps it, Shader::ringParams: at most 255) and kSeedGeometry
inline uint64_t geometry_base(uint64_t gsHash, uint64_t copyHash, uint32_t ringParams) {
    return gsHash ^ copyHash * 0x9E3779B97F4A7C15ull ^ (uint64_t(std::min<uint32_t>(ringParams, 255)) << 48) ^ yexp_gs::kSeedGeometry;
}

}  // namespace gs_programs
