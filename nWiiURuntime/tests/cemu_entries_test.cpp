// zshaders: Cemu cache export (.nwce) reader + signature derivation, on synthetic entries only.
#include "runtime/cemu_entries.h"

#include "test_support.h"

#include <cstring>

using namespace nwii::runtime;

namespace {
void put_le(std::vector<uint8_t>& out, uint32_t w) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(w >> (8 * i)));
}

// A fetch program in the layout GX2InitFetchShaderEx emits: one VTX_TC clause (CF word 0 ADDR = 2, i.e.
// byte 16, COUNT = n - 1), RETURN, then n SEMANTIC fetches (16 bytes each), little-endian words.
std::vector<uint8_t> fetch_program(const std::vector<uint32_t>& semantics) {
    std::vector<uint8_t> p;
    const uint32_t n = static_cast<uint32_t>(semantics.size());
    put_le(p, 2);                                                         // ADDR (x8 bytes) = 16
    put_le(p, (((n - 1) & 7u) << 10) | ((((n - 1) >> 3) & 1u) << 19) | (3u << 23));  // VTX_TC, COUNT
    put_le(p, 0);
    put_le(p, 0x14u << 23);                                               // RETURN
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t w0 = 1u | ((0x140u + i - 0xA0u) << 8) | (3u << 26);       // SEMANTIC, buffer i, 4 bytes
        const uint32_t w1 = (semantics[i] & 0xFFu) | (0u << 9) | (1u << 12) | (2u << 15) | (3u << 18) |
                            (14u << 22);                                  // dst xyzw, FMT_32_FLOAT
        const uint32_t w2 = (4u * i) | (2u << 16) | (1u << 19);           // offset, 8in32, mega fetch
        put_le(p, w0);
        put_le(p, w1);
        put_le(p, w2);
        put_le(p, 0);
    }
    return p;
}

cemu::Entry vertex_entry(const std::vector<uint32_t>& fetch_semantics, const std::vector<uint32_t>& table,
                         uint32_t stale_tail) {
    cemu::Entry e;
    e.kind = cemu::Kind::vertex;
    e.base = 0x1234;
    e.aux = 0x5678;
    // Cemu captures every register of its ranges: zeros too, and stale semantic registers past the table
    for (uint32_t r = 0xA000; r < 0xA400; ++r) e.regs[r] = 0;
    e.regs[0xA216] = 0x00012345;  // SQ_PGM_START_VS (program address >> 8)
    e.regs[0xA217] = 0x20;        // SQ_PGM_SIZE_VS (>> 3)
    e.regs[0xA21A] = 0x10000006;  // SQ_PGM_RESOURCES_VS
    for (uint32_t i = 0; i < 32; ++i) e.regs[0xA0E0 + i] = i < table.size() ? table[i] : stale_tail;
    std::vector<uint8_t> vs(256);
    for (size_t i = 0; i < vs.size(); ++i) vs[i] = static_cast<uint8_t>(i * 7 + 1);
    e.programs.emplace_back(cemu::Role::fetch, fetch_program(fetch_semantics));
    e.programs.emplace_back(cemu::Role::vertex, vs);
    return e;
}

void test_export_round_trips_and_damage_is_refused() {
    std::vector<cemu::Entry> in;
    in.push_back(vertex_entry({0, 1}, {0, 1}, 0xFF));
    cemu::Entry p;
    p.kind = cemu::Kind::pipeline;
    p.links[0] = cemu::Link{0x1234, 0x5678};
    p.links[2] = cemu::Link{9, 10};
    p.regs[0xA202] = 0xCC0010;
    in.push_back(p);
    const auto bytes = cemu::serialize_entries(in);
    std::vector<cemu::Entry> out;
    test::require(cemu::parse_entries(bytes, out).empty(), "a written export reads back");
    test::require(out.size() == 2 && out[0].kind == cemu::Kind::vertex && out[1].kind == cemu::Kind::pipeline,
                  "entry kinds survive");
    test::require(out[0].regs == in[0].regs && out[0].programs == in[0].programs, "registers + programs survive");
    test::require(out[1].links[0] && *out[1].links[0] == (cemu::Link{0x1234, 0x5678}) && !out[1].links[1] &&
                      out[1].links[2] && out[1].reg(0xA202) == 0xCC0010,
                  "pipeline links survive, an absent link stays absent");
    auto bad = bytes;
    bad[0] = 'X';
    std::vector<cemu::Entry> untouched{in[0]};
    test::require(!cemu::parse_entries(bad, untouched).empty() && untouched.size() == 1, "bad magic refused, out untouched");
    const std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 3);
    test::require(!cemu::parse_entries(cut, untouched).empty(), "a truncated export is refused");
    auto extra = bytes;
    extra.push_back(0);
    test::require(!cemu::parse_entries(extra, untouched).empty(), "trailing bytes are refused");
}

void test_vertex_words_follow_the_context_registers() {
    const auto e = vertex_entry({0}, {0, 1, 2}, 0xFF);
    const auto all = cemu::vertex_words(e);
    test::require(all.has_value() && all->size() == 52, "52 vertex register words");
    test::require((*all)[0] == 0x10000006, "word 0 = SQ_PGM_RESOURCES_VS");
    test::require((*all)[16] == 32 && (*all)[17] == 0 && (*all)[19] == 2 && (*all)[48] == 0xFF,
                  "a full register file gives all 32 semantic registers, stale tail included");
    const auto cut = cemu::vertex_words(e, 3);
    test::require(cut.has_value() && (*cut)[16] == 3 && (*cut)[20] == 0, "a semantic count cuts the stale tail");
    cemu::Entry none;
    test::require(!cemu::vertex_words(none).has_value(), "no SQ_PGM_START_VS: no words");
}

void test_signatures_filter_by_the_semantic_table() {
    // fetch reads semantics 0 and 5; the shader's table holds only 0, the stale tail 0xFF
    const auto e = vertex_entry({0, 5}, {0}, 0xFF);
    cemu::SigStats st;
    const auto sigs = cemu::signatures({e}, &st);
    test::require(st.vertex_entries == 1 && st.signatures == 1 && sigs.size() == 1, "one signature");
    test::require(sigs[0].vs_program == shcache::program_id(*e.program(cemu::Role::vertex)),
                  "keyed by the stamp-free program id");
    test::require(sigs[0].inputs.size() == 1 && sigs[0].inputs[0].semantic == 0 && sigs[0].inputs[0].data_format == 14 &&
                      sigs[0].inputs[0].endian == 2,
                  "only the input the table names survives, fields decoded");
    // a stale tail entry that happens to name semantic 5 keeps it: the documented limit of a register file
    const auto stale = cemu::signatures({vertex_entry({0, 5}, {0}, 5)});
    test::require(stale.size() == 1 && stale[0].inputs.size() == 2, "a stale semantic register keeps an extra input");
    // a broken fetch program is counted, not fatal
    auto broken = vertex_entry({0}, {0}, 0xFF);
    broken.programs[0].second.assign(8, 0xEE);
    cemu::SigStats bs;
    test::require(cemu::signatures({broken}, &bs).empty() && bs.fetch_failed == 1, "unparsable fetch counted");
    // duplicates collapse (same program + same inputs)
    test::require(cemu::signatures({e, e}).size() == 1, "duplicate entries give one signature");
}

// zshaders2: the Cemu-only programs (ids) of an export against what our harvests hold.
void test_missing_programs_name_cemu_only_ids() {
    auto a = vertex_entry({0}, {0}, 0xFF);
    auto b = vertex_entry({0}, {0}, 0xFF);
    std::vector<uint8_t> other(64, 0x5A);
    for (auto& [role, bytes] : b.programs) {
        if (role == cemu::Role::vertex) bytes = other;
    }
    cemu::Entry px;
    px.kind = cemu::Kind::pixel;
    const std::vector<uint8_t> pp(32, 0x33);
    px.programs.emplace_back(cemu::Role::pixel, pp);
    const std::vector<cemu::Entry> entries{a, b, b, px};
    const auto id_a = shcache::program_id(*a.program(cemu::Role::vertex));
    const auto id_b = shcache::program_id(other), id_p = shcache::program_id(pp);
    const auto m = cemu::missing_programs(entries, {id_a}, {});
    test::require(m.vs.size() == 1 && m.vs[0] == id_b && m.ps.size() == 1 && m.ps[0] == id_p,
                  "the program we lack is named once, the harvested one not");
    const auto none = cemu::missing_programs(entries, {id_a, id_b}, {id_p});
    test::require(none.vs.empty() && none.ps.empty(), "nothing missing when every program is harvested");
}
}  // namespace

int main() {
    test_missing_programs_name_cemu_only_ids();
    test_export_round_trips_and_damage_is_refused();
    test_vertex_words_follow_the_context_registers();
    test_signatures_filter_by_the_semantic_table();
    return 0;
}
