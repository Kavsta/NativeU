// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base yexpshaderall) licence TBD by USER. Host test of variant_key.h's canonical fetch hash (YEXP_DK_CANON_FETCH)
// and key parts on synthetic fetch shaders and registers (no game data).
//   cmake --build <dir> --target variant_key_test && <dir>/variant_key_test
#include <cstdio>
#include <vector>

#include "variant_key.h"
#include "Cafe/HW/Latte/Renderer/OpenGL/OpenGLRenderer.h"

std::unique_ptr<Renderer> g_renderer = std::make_unique<OpenGLRenderer>();
void cemu_shim_log(const std::string& msg) { std::fprintf(stderr, "[decompiler] %s\n", msg.c_str()); }
void cemu_shim_printf(const char*, ...) {}

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

struct Fs {
    std::vector<LatteParsedFetchShaderAttribute> attrs;
    LatteFetchShader fs;
    void build() {
        fs.bufferGroups.clear();
        // one group per distinct buffer index, in the attributes' order
        for (size_t i = 0; i < attrs.size();) {
            LatteParsedFetchShaderBufferGroup g{};
            g.attributeBufferIndex = attrs[i].attributeBufferIndex;
            g.attrib = &attrs[i];
            size_t j = i;
            while (j < attrs.size() && attrs[j].attributeBufferIndex == g.attributeBufferIndex) j++;
            g.attribCount = sint8(j - i);
            fs.bufferGroups.push_back(g);
            i = j;
        }
    }
};

LatteParsedFetchShaderAttribute attr(uint8 sem, uint32_t fmt, uint32_t offset, uint8 buffer = 0) {
    LatteParsedFetchShaderAttribute a{};
    a.attributeBufferIndex = buffer;
    a.semanticId = sem;
    a.format = (Latte::E_HWFMT)fmt;
    a.fetchType = LatteConst::VertexFetchType2::VERTEX_DATA;
    a.nfa = 2;
    a.endianSwap = LatteConst::VertexFetchEndianMode::SWAP_U32;
    a.ds[0] = 0; a.ds[1] = 1; a.ds[2] = 2; a.ds[3] = 5;
    a.aluDivisor = 0;
    a.offset = offset;
    return a;
}

uint64_t h(Fs& f) {
    f.build();
    return variant_key::canonical_fetch_hash(&f.fs);
}
}  // namespace

int main() {
    Fs a, b;
    a.attrs = {attr(0, 0x23, 0), attr(1, 0x30, 12)};
    b.attrs = {attr(0, 0x23, 4), attr(1, 0x30, 40)};
    check(h(a) == h(b), "offsets do not change the canonical fetch hash");
    b.attrs = a.attrs;
    b.attrs[1].aluDivisor = -1;  // Cemu's parser on vertex data
    check(h(a) == h(b), "the divisor of vertex data is ignored");
    for (auto* f : {&a, &b}) f->attrs[1].fetchType = LatteConst::VertexFetchType2::INSTANCE_DATA;
    a.attrs[1].aluDivisor = 1;
    b.attrs[1].aluDivisor = 2;
    check(h(a) != h(b), "the divisor of instance data counts");
    b.attrs = a.attrs;
    check(h(a) == h(b), "same attributes, same hash");
    b.attrs[0].format = (Latte::E_HWFMT)0x1E;
    check(h(a) != h(b), "format counts");
    b.attrs = a.attrs; b.attrs[0].nfa = 0;
    check(h(a) != h(b), "number format counts");
    b.attrs = a.attrs; b.attrs[0].isSigned = 1;
    check(h(a) != h(b), "sign counts");
    b.attrs = a.attrs; b.attrs[0].endianSwap = LatteConst::VertexFetchEndianMode::SWAP_NONE;
    check(h(a) != h(b), "endian swap counts");
    b.attrs = a.attrs; b.attrs[0].ds[3] = 4;
    check(h(a) != h(b), "destination select counts");
    b.attrs = a.attrs; b.attrs[0].semanticId = 7;
    check(h(a) != h(b), "semantic counts");
    b.attrs = {a.attrs[1], a.attrs[0]};
    check(h(a) != h(b), "attribute order counts (the decompiler's order)");
    b.attrs = a.attrs; b.attrs.pop_back();
    check(h(a) != h(b), "attribute count counts");
    b.attrs = a.attrs; b.attrs[0].attributeBufferIndex = b.attrs[1].attributeBufferIndex = 3;
    check(h(a) == h(b), "a valid buffer index is not in the hash");
    b.attrs[0].attributeBufferIndex = b.attrs[1].attributeBufferIndex = 16;
    check(h(a) != h(b), "an invalid buffer index counts");
    check(variant_key::canonical_fetch_hash(nullptr) == variant_key::kCanonFetchTag, "no fetch shader");
    Fs e;
    check(h(e) != variant_key::kCanonFetchTag, "an empty fetch shader is not the null one");

    // key parts on registers
    std::vector<uint32_t> regs(0x10000, 0);
    const uint32_t units = 0x3;
    const uint64_t t0 = variant_key::texture_state_hash(regs.data(), false, units);
    regs[Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + 7 * 1] = 3;  // unit 1 dimension
    check(variant_key::texture_state_hash(regs.data(), false, units) != t0, "a sampled unit's dimension is in the key");
    const uint64_t t1 = variant_key::texture_state_hash(regs.data(), false, units);
    regs[Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + 7 * 5] = 3;  // unit 5: not sampled
    check(variant_key::texture_state_hash(regs.data(), false, units) == t1, "an unsampled unit is not in the key");
    const uint64_t c0 = variant_key::variant_core(regs.data(), false, nullptr, 0);
    regs[Latte::REGADDR::SQ_CONFIG] = 0x1B000008;
    check(variant_key::variant_core(regs.data(), false, nullptr, 0) != c0, "SQ_CONFIG is in the key (Cemu states need the runtime's value)");
    const uint64_t k1 = variant_key::variant_key(regs.data(), true, nullptr, 1, 2, units, 0, 0, 0);
    check(k1 != variant_key::variant_key(regs.data(), true, nullptr, 1, 3, units, 0, 0, 0), "the fetch term is in a vertex key");
    check(variant_key::variant_key(regs.data(), false, nullptr, 1, 2, units, 0, 0, 0) ==
              variant_key::variant_key(regs.data(), false, nullptr, 1, 3, units, 0, 0, 0),
          "no fetch term in a pixel key");
    printf("%s (%d failures)\n", failures ? "FAILED" : "ok", failures);
    return failures ? 1 : 0;
}
