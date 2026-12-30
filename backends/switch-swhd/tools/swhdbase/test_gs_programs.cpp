// SPDX-License-Identifier: MPL-2.0
// (swhd-base gspack) MPL-2.0. Host unit tests of tools/switch/dksh_cache/gs_programs.h (dksh_cache --gs): the WGP1
// reader, the match of a GS-mode state's registers to its GS program, the runtime's GS base. Synthetic data only.
#include "gs_programs.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
int failures = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                  \
        }                                                                \
    } while (0)

using namespace gs_programs;
using R = std::vector<std::pair<uint16_t, uint32_t>>;

void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
}
void entry(std::vector<uint8_t>& b, size_t gsSize, uint8_t gsFill, size_t copySize, uint8_t copyFill, const R& regs) {
    put32(b, uint32_t(gsSize));
    b.insert(b.end(), gsSize, gsFill);
    put32(b, uint32_t(copySize));
    b.insert(b.end(), copySize, copyFill);
    put32(b, uint32_t(regs.size()));
    for (auto& [r, v] : regs) {
        b.push_back(uint8_t(r));
        b.push_back(uint8_t(r >> 8));
        put32(b, v);
    }
}
std::vector<uint8_t> file(const std::vector<std::vector<uint8_t>>& entries) {
    std::vector<uint8_t> b = {'W', 'G', 'P', '1'};
    put32(b, uint32_t(entries.size()));
    for (auto& e : entries) b.insert(b.end(), e.begin(), e.end());
    return b;
}
// a test hash: the bytes' sum and length (the reader must hash the GS and the copy shader each)
uint64_t th(const void* p, size_t n) {
    uint64_t s = 0;
    for (size_t i = 0; i < n; i++) s += static_cast<const uint8_t*>(p)[i];
    return s << 20 | n;
}

using namespace yexp_gs;
// the GS-written registers of a state: GS program 0x40 bytes (8 words), copy 0x20 (4 words)
R gsRegs(uint32_t gsAddr, uint32_t copyAddr, uint32_t ring) {
    return {{kSqPgmStartGs, gsAddr}, {kSqPgmStartGs + 1, 0x40 >> 3}, {kSqPgmResourcesGs, 0x115}, {kVgtGsOutPrimType, 2},
            {kSqGsVertItemsize, 0x1C}, {kSqPgmStartVs, copyAddr}, {kSqPgmStartVs + 1, 0x20 >> 3}, {kSqPgmResourcesVs, 3},
            {kPaClVsOutCntl, 0x10}, {kSpiVsOutConfig, 0xC}, {kSqGsvsRingItemsize, ring}};
}
std::vector<uint32_t> state(const R& regs) {
    std::vector<uint32_t> r(0x10000);
    for (auto& [a, v] : regs) r[a] = v;
    return r;
}

void test_read() {
    std::vector<uint8_t> e1, e2;
    entry(e1, 0x40, 1, 0x20, 2, gsRegs(0x100, 0x200, 0x508));
    entry(e2, 8, 3, 0, 0, {});
    std::vector<GsProgram> out;
    CHECK(read_wgp1(file({e1, e2}), out, th));
    CHECK(out.size() == 2);
    CHECK(out[0].gs.size() == 0x40 && out[0].gs[0x3F] == 1 && out[0].copy.size() == 0x20 && out[0].copy[0] == 2);
    CHECK(out[0].gsHash == th(out[0].gs.data(), 0x40) && out[0].copyHash == th(out[0].copy.data(), 0x20));
    CHECK(out[0].gsHash != out[0].copyHash);
    CHECK(out[0].regs.size() == 11 && out[0].regs.at(kSqGsvsRingItemsize) == 0x508 && out[0].regs.at(kSqPgmStartGs) == 0x100);
    CHECK(out[1].gs.size() == 8 && out[1].copy.empty() && out[1].regs.empty());
    // empty file, wrong magic, cut short anywhere, a trailing byte, a count past the data: refused, out untouched
    std::vector<GsProgram> none;
    CHECK(read_wgp1(file({}), none, th) && none.empty());
    std::vector<uint8_t> f = file({e1, e2});
    for (size_t cut = 0; cut < f.size(); cut++) {
        std::vector<uint8_t> c(f.begin(), f.begin() + cut);
        std::vector<GsProgram> o;
        CHECK(!read_wgp1(c, o, th));
        CHECK(o.empty());
    }
    std::vector<uint8_t> extra = f;
    extra.push_back(0);
    std::vector<GsProgram> o2;
    CHECK(!read_wgp1(extra, o2, th) && o2.empty());
    std::vector<uint8_t> bad = f;
    bad[0] = 'X';
    CHECK(!read_wgp1(bad, o2, th));
    std::vector<uint8_t> more = f;
    more[4] = 3;  // three entries said, two there
    CHECK(!read_wgp1(more, o2, th) && o2.empty());
    std::vector<uint8_t> huge = file({});
    put32(huge, 0xFFFFFFF0u);  // a size past the end
    huge[4] = 1;
    CHECK(!read_wgp1(huge, o2, th));
    // appends to what out holds
    std::vector<GsProgram> acc(1);
    CHECK(read_wgp1(file({e1}), acc, th) && acc.size() == 2);
}

void test_match() {
    std::vector<uint8_t> a, b, c, d;
    entry(a, 0x40, 1, 0x20, 2, gsRegs(0x100, 0x200, 0x508));
    entry(b, 0x40, 5, 0x20, 6, gsRegs(0x300, 0x400, 0x5C0));  // other ring item size
    R cr = gsRegs(0x500, 0x600, 0x508);
    cr[1].second = 0x48 >> 3;
    entry(c, 0x48, 7, 0x20, 8, cr);  // its GS is 0x48 bytes
    entry(d, 0x40, 9, 0x20, 9, gsRegs(0x700, 0x800, 0x508));  // the same words as a at other addresses
    std::vector<GsProgram> all;
    CHECK(read_wgp1(file({a, b, c, d}), all, th));
    // a state at a's addresses: a and d have its words, a is at its addresses
    auto s = state(gsRegs(0x100, 0x200, 0x508));
    auto m = for_state(s.data(), all);
    CHECK(m.size() == 1 && m[0] == &all[0]);
    // the same words at addresses no GS has: both a and d
    s = state(gsRegs(0x900, 0xA00, 0x508));
    m = for_state(s.data(), all);
    CHECK(m.size() == 2 && m[0] == &all[0] && m[1] == &all[3]);
    // only the GS address agrees: not "at its addresses" (both must), both again
    s = state(gsRegs(0x100, 0xA00, 0x508));
    CHECK(for_state(s.data(), all).size() == 2);
    // b's ring: b only, wherever it is
    s = state(gsRegs(0x900, 0xA00, 0x5C0));
    m = for_state(s.data(), all);
    CHECK(m.size() == 1 && m[0] == &all[1]);
    // each matched word: another value, no GS
    for (uint32_t r : kMatchRegs) {
        if (r == kSqPgmStartGs + 1 || r == kSqPgmStartVs + 1) continue;  // (sizes: below)
        auto x = state(gsRegs(0x100, 0x200, 0x508));
        x[r] ^= 1;
        CHECK(for_state(x.data(), all).empty());
    }
    // the sizes: GS 0x48 bytes = c; a copy shader of another size: none; the words agree but the bytes do not: none
    s = state(cr);
    m = for_state(s.data(), all);
    CHECK(m.size() == 1 && m[0] == &all[2]);
    std::vector<uint8_t> lie;
    entry(lie, 0x40, 1, 0x20, 2, cr);  // says 0x48, holds 0x40
    std::vector<GsProgram> liar;
    CHECK(read_wgp1(file({lie}), liar, th));
    CHECK(for_state(s.data(), liar).empty());
    s = state(gsRegs(0x100, 0x200, 0x508));
    s[kSqPgmStartVs + 1] = 0x28 >> 3;
    CHECK(for_state(s.data(), all).empty());
    std::vector<uint8_t> copyLie;
    entry(copyLie, 0x40, 1, 0x28, 2, gsRegs(0x100, 0x200, 0x508));  // its words say a 0x20-byte copy shader, holds 0x28
    std::vector<GsProgram> copyLiar;
    CHECK(read_wgp1(file({copyLie}), copyLiar, th));
    s = state(gsRegs(0x100, 0x200, 0x508));
    CHECK(for_state(s.data(), copyLiar).empty());
    // a GS entry without a register the state holds (0 there): differs; a word the state has as 0 = absent: same
    std::vector<uint8_t> e;
    R partial = gsRegs(0x100, 0x200, 0x508);
    partial.erase(partial.begin() + 2);  // no SQ_PGM_RESOURCES_GS
    entry(e, 0x40, 1, 0x20, 2, partial);
    std::vector<GsProgram> one;
    CHECK(read_wgp1(file({e}), one, th));
    s = state(gsRegs(0x100, 0x200, 0x508));
    CHECK(for_state(s.data(), one).empty());
    s[kSqPgmResourcesGs] = 0;
    CHECK(for_state(s.data(), one).size() == 1);
    // empty programs never match (a state with size 0)
    std::vector<uint8_t> z;
    R zr = gsRegs(0, 0, 0x508);
    zr[1].second = 0;  // SQ_PGM_START_GS + 1: no GS program
    zr[6].second = 0;  // SQ_PGM_START_VS + 1: no copy shader
    entry(z, 0, 0, 0, 0, zr);
    std::vector<GsProgram> zero;
    CHECK(read_wgp1(file({z}), zero, th));
    auto zs = state(zr);
    CHECK(for_state(zs.data(), zero).empty());
    // no GS programs: none
    CHECK(for_state(s.data(), {}).empty());
}

void test_base() {
    // shaders_dk.cpp translate_geometry: program_hash(GS) ^ program_hash(copy) * 0x9E3779B97F4A7C15 ^ (ringParams << 48)
    // ^ 0x3333, ringParams a u8 (clamped to 255)
    const uint64_t g = 0x397BDB805B498573ull, c = 0x978DD3EBA44B3510ull;
    CHECK(geometry_base(g, c, 9) == (g ^ (c * 0x9E3779B97F4A7C15ull) ^ (uint64_t(9) << 48) ^ 0x3333));
    CHECK(geometry_base(g, c, 0) == (g ^ (c * 0x9E3779B97F4A7C15ull) ^ 0x3333));
    CHECK(geometry_base(g, c, 300) == geometry_base(g, c, 255));
    CHECK(geometry_base(g, c, 255) == (g ^ (c * 0x9E3779B97F4A7C15ull) ^ (uint64_t(255) << 48) ^ 0x3333));
    CHECK(geometry_base(g, c, 9) != geometry_base(c, g, 9));  // the copy shader's hash is the multiplied one
    CHECK(geometry_base(g, c, 9) != geometry_base(g, c, 10));
}
}  // namespace

int main() {
    test_read();
    test_match();
    test_base();
    if (failures) {
        fprintf(stderr, "test_gs_programs: %d FAILED\n", failures);
        return 1;
    }
    printf("test_gs_programs: ALL OK\n");
    return 0;
}
