// macyoshi-gs2 (gs_prep.h): GS emulation shaders prepared behind the start card, on synthetic data only
// (hand-made NW4F records around the gs_test_programs.h microcode; no game bytes).
#include "runtime/first_launch.h"
#include "runtime/gs_prep.h"
#include "runtime/gx2_gs_emu.h"
#include "runtime/latte_shader.h"
#include "gs_test_programs.h"
#include "test_support.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace gp = nwii::runtime::gsprep;
namespace g = nwii::runtime::gsemu;

void be(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    if (b.size() < at + 4) b.resize(at + 4, 0);
    b[at] = static_cast<uint8_t>(v >> 24);
    b[at + 1] = static_cast<uint8_t>(v >> 16);
    b[at + 2] = static_cast<uint8_t>(v >> 8);
    b[at + 3] = static_cast<uint8_t>(v);
}
// SET_CONTEXT_REG runs, written big-endian at `at`; returns the end offset
size_t put_list(std::vector<uint8_t>& b, size_t at, const std::vector<std::pair<uint32_t, std::vector<uint32_t>>>& runs) {
    for (const auto& [reg, values] : runs) {
        be(b, at, 0xC0000000u | static_cast<uint32_t>(values.size()) << 16 | 0x69u << 8);
        be(b, at + 4, reg);
        for (size_t i = 0; i < values.size(); ++i) be(b, at + 8 + 4 * i, values[i]);
        at += 8 + 4 * values.size();
    }
    return at;
}
void put_bytes(std::vector<uint8_t>& b, size_t at, const std::vector<uint8_t>& src) {
    if (b.size() < at + src.size()) b.resize(at + src.size(), 0);
    std::memcpy(b.data() + at, src.data(), src.size());
}
// record: tag, flag, word1, size, program (absolute), display list (absolute)
void put_record(std::vector<uint8_t>& b, size_t p, uint8_t tag, uint8_t flag, uint32_t word1, uint32_t size,
                size_t program, size_t dl) {
    if (b.size() < p + 0x18) b.resize(p + 0x18, 0);
    b[p] = tag;
    b[p + 1] = flag;
    b[p + 2] = 0;
    b[p + 3] = 0;
    be(b, p + 4, word1);
    be(b, p + 8, size);
    be(b, p + 0xC, 0);
    be(b, p + 0x10, static_cast<uint32_t>(static_cast<int64_t>(program) - static_cast<int64_t>(p + 0x10)));
    be(b, p + 0x14, static_cast<uint32_t>(static_cast<int64_t>(dl) - static_cast<int64_t>(p + 0x14)));
}
std::vector<uint8_t> pad8(std::vector<uint8_t> v) {
    v.resize((v.size() + 7) & ~size_t{7}, 0);
    return v;
}
std::vector<uint8_t> ps_program() {
    std::vector<uint8_t> ps;
    gstest::cf(ps, 0, 0u | 0u << 13 | 0u << 15, gstest::kSelXyzw | 1u << 21 | 0x28u << 23 | gstest::kBarrier);
    return pad8(ps);
}

struct Fixture {
    std::vector<uint8_t> file;
    std::vector<uint8_t> es, gs, copy, ps;
    std::vector<uint32_t> es_regs;
};
// One GS program as NW4F keeps it: ES (tag 2), GS (tag 4) + copy (tag 3) on one list, PS (tag 5), flag byte 2.
// `flag` / `copy_dl_other` / `es_tag` build the refusal cases.
// `short_regs`: the display lists' size registers name 8 bytes less than the program (as GX2 headers that
// leave clause data past the register size): GS + ES are extended to the program extent, the copy is not.
Fixture make_file(uint8_t flag = 2, bool copy_dl_other = false, uint8_t es_tag = 2, uint32_t ring = 64,
                  bool short_regs = false) {
    Fixture f;
    f.es = pad8(gstest::es_program());
    f.gs = pad8(gstest::gs_program());
    f.copy = pad8(gstest::copy_program());
    f.ps = ps_program();
    f.es_regs = gstest::es_regs();
    auto& b = f.file;
    b.assign(0x400, 0);
    std::memcpy(b.data(), "FSHA", 4);
    const size_t es_prog = 0x1000, gs_prog = 0x1400, copy_prog = 0x1800, ps_prog = 0x1C00;
    put_bytes(b, es_prog, f.es);
    put_bytes(b, gs_prog, f.gs);
    put_bytes(b, copy_prog, f.copy);
    put_bytes(b, ps_prog, f.ps);
    b.resize(0x2400, 0);
    const size_t es_dl = 0x600, gs_dl = 0x700, other_dl = 0x900, ps_dl = 0xA00;
    const uint32_t cut = short_regs ? 8u : 0u;
    put_list(b, es_dl, {{0x220, {static_cast<uint32_t>(es_prog >> 8), static_cast<uint32_t>((f.es.size() - cut) >> 3)}},
                        {0x224, {0x11}},
                        {0xE0, {f.es_regs[17]}}});
    put_list(b, gs_dl, {{0x21B, {static_cast<uint32_t>(gs_prog >> 8), static_cast<uint32_t>((f.gs.size() - cut) >> 3)}},
                        {0x21F, {0x21}},
                        {0x216, {static_cast<uint32_t>(copy_prog >> 8), static_cast<uint32_t>((f.copy.size() - cut) >> 3)}},
                        {0x21A, {0x22}},
                        {0x29B, {2}},
                        {0x290, {3}},
                        {0x207, {0x44}},
                        {0x232, {8}},
                        {0x1B1, {0x55}},
                        {0x185, {0x66, 0x67}},
                        {0x2C8, {0}},
                        {0x22B, {ring}}});
    put_list(b, other_dl, {{0x216, {0, 1}}});
    put_list(b, ps_dl, {{0x210, {static_cast<uint32_t>(ps_prog >> 8), static_cast<uint32_t>(f.ps.size() >> 3)}},
                        {0x214, {0x77}},
                        {0x1B3, {0x1}},
                        {0x191, {0x100}}});
    const size_t r = 0x100;
    put_record(b, r, es_tag, flag, 0, static_cast<uint32_t>(f.es.size()), es_prog, es_dl);
    put_record(b, r + 0x18, 4, flag, 0, static_cast<uint32_t>(f.gs.size()), gs_prog, gs_dl);
    put_record(b, r + 0x30, 3, flag, 0x58, static_cast<uint32_t>(f.copy.size()), copy_prog,
               copy_dl_other ? other_dl : gs_dl);
    put_record(b, r + 0x48, 5, flag, 0, static_cast<uint32_t>(f.ps.size()), ps_prog, ps_dl);
    return f;
}

void groups_found() {
    const auto f = make_file();
    size_t skipped = 0;
    const auto groups = gp::find_groups(f.file, &skipped);
    test::require(groups.size() == 1 && skipped == 0, "one GS group, none skipped");
    const auto& gr = groups[0];
    test::require(gr.record == 0x118, "the GS record");
    test::require(gr.gs_program == f.gs && gr.copy_program == f.copy && gr.es_program == f.es, "programs");
    test::require(gr.gs.regs[0] == 0x21 && gr.gs.regs[1] == 2 && gr.gs.regs[2] == 3 && gr.gs.regs[3] == 0x44 &&
                      gr.gs.regs[4] == 0x22 && gr.gs.regs[5] == 8 && gr.gs.regs[6] == 0x55 && gr.gs.regs[7] == 2 &&
                      gr.gs.regs[8] == 0x66 && gr.gs.regs[9] == 0x67,
                  "GS registers in GX2GeometryShader order");
    test::require(gr.gs.ring_itemsize == 64 && gr.gs.copy_size == f.copy.size() && gr.gs.program_size == f.gs.size(),
                  "ring item size, program sizes");
    const auto regs = pm4::vs_regs(gr.es);
    test::require(regs.size() == 52 && regs[0] == 0x11 && regs[16] == 1 && regs[17] == f.es_regs[17],
                  "ES registers (synth_es)");
    test::require(gr.ps && gr.ps_program == f.ps && pm4::ps_regs(*gr.ps)[0] == 0x77, "the group's PS");

    // The runtime reads the same object from the synthesised GX2GeometryShader in memory (read_object): equal.
    const auto words = *pm4::synth_geometry(pm4::decode_list(pm4::words_from_be_bytes(
        std::span<const uint8_t>(f.file).subspan(0x700, 0x100))));
    std::map<uint32_t, uint32_t> mem;
    for (size_t i = 0; i < words.words.size(); ++i) mem[0x8000 + 4 * static_cast<uint32_t>(i)] = words.words[i];
    const auto o = g::read_object(0x8000, [&](uint32_t a) { return mem.count(a) ? mem[a] : 0u; });
    test::require(o.regs == gr.gs.regs && o.ring_itemsize == gr.gs.ring_itemsize && o.copy_size == gr.gs.copy_size,
                  "find_groups == read_object of the runtime's synthesised object");
    // Register sizes short of the program: GS / ES follow the program extent (as synth_inner does at draw
    // time) and their size words say so; the copy shader keeps the register size (read from guest memory).
    const auto fs = make_file(2, false, 2, 64, true);
    const auto gshort = gp::find_groups(fs.file, nullptr);
    test::require(gshort.size() == 1, "short registers: one group");
    const auto& s = gshort[0];
    test::require(latte_program_extent(std::vector<uint8_t>(fs.gs.begin(), fs.gs.end() - 8)) > fs.gs.size() - 8 &&
                      latte_program_extent(std::vector<uint8_t>(fs.copy.begin(), fs.copy.end() - 8)) > fs.copy.size() - 8,
                  "fixture: the cut tail is inside the program extent");
    test::require(s.gs_program == fs.gs && s.gs.program_size == fs.gs.size(), "short GS register: extended, size word");
    test::require(s.es_program == fs.es && s.es.words[s.es.size_word] == fs.es.size(),
                  "short ES register: extended, size word");
    test::require(s.copy_program.size() == fs.copy.size() - 8 && s.gs.copy_size == fs.copy.size() - 8,
                  "short copy register: never extended");
}

void groups_refused() {
    size_t skipped = 0;
    test::require(gp::find_groups(make_file(1).file, &skipped).empty(), "flag 1 records are no GS group");
    skipped = 0;
    test::require(gp::find_groups(make_file(2, true).file, &skipped).empty() && skipped == 1,
                  "copy shader on another list: skipped");
    skipped = 0;
    test::require(gp::find_groups(make_file(2, false, 5).file, &skipped).empty() && skipped == 1,
                  "no ES record before the GS: skipped");
    test::require(gp::find_groups(std::vector<uint8_t>(16, 0)).empty(), "tiny file");
    auto f = make_file();
    f.file.resize(0x1500);  // the copy / PS programs cut off
    test::require(gp::find_groups(f.file).empty(), "truncated archive: no crash, no group");
}

// NW4F GS variants: one ES, then (GS, copy, PS, attribute table) per variant. The second variant's GS finds the
// shared ES across the first variant's records and its 0xFF table; a plain (flag 0) record ends the walk.
void groups_share_es() {
    auto f = make_file();
    auto& b = f.file;
    const size_t gs2_prog = 0x2000, gs2_dl = 0xB00, r = 0x100;
    b.resize(0x2400, 0);
    put_bytes(b, gs2_prog, f.gs);
    put_list(b, gs2_dl, {{0x21B, {static_cast<uint32_t>(gs2_prog >> 8), static_cast<uint32_t>(f.gs.size() >> 3)}},
                         {0x21F, {0x31}},
                         {0x216, {static_cast<uint32_t>(0x1800 >> 8), static_cast<uint32_t>(f.copy.size() >> 3)}},
                         {0x22B, {64}}});
    for (size_t i = 0; i < 0x48; ++i) b[r + 0x60 + i] = 0xFF;  // attribute table between the variants
    put_record(b, r + 0xA8, 4, 2, 0, static_cast<uint32_t>(f.gs.size()), gs2_prog, gs2_dl);
    put_record(b, r + 0xC0, 3, 2, 0x58, static_cast<uint32_t>(f.copy.size()), 0x1800, gs2_dl);
    size_t skipped = 0;
    const auto groups = gp::find_groups(b, &skipped);
    test::require(groups.size() == 2 && skipped == 0, "two GS variants, none skipped");
    test::require(groups[1].record == r + 0xA8 && groups[1].gs.regs[0] == 0x31, "second variant's GS");
    test::require(groups[1].es_program == f.es && std::ranges::equal(pm4::vs_regs(groups[1].es), pm4::vs_regs(groups[0].es)),
                  "both variants use the shared ES");
    // a plain shader record (flag 0) between the variants: the walk stops there
    put_record(b, r + 0x90, 2, 0, 0, static_cast<uint32_t>(f.es.size()), 0x1000, 0x600);
    skipped = 0;
    test::require(gp::find_groups(b, &skipped).size() == 1 && skipped == 1, "a flag-0 record ends the ES walk");
}

void program_bytes_rule() {
    std::vector<uint8_t> rt(64, 0);
    test::require(gp::program_bytes(rt, 0, false).empty() && gp::program_bytes(rt, 72, false).empty(),
                  "size 0 / past the bytes refused");
    test::require(gp::program_bytes(rt, 16, false).size() == 16, "cut to the register size");
    // a CF that references a VTX clause past the register size: extended (as the runtime's synth path does)
    std::vector<uint8_t> code;
    gstest::cf(code, 0, 4, gstest::cf_clause(2, 1, true));  // VTX clause at byte 32, 1 fetch (16 bytes)
    code.resize(64, 0);
    test::require(gp::program_bytes(code, 8, true).size() == 48 && gp::program_bytes(code, 8, false).size() == 8,
                  "extent extension only when asked");
}

std::vector<LatteVertexInput> inputs_b() {
    auto v = gstest::es_inputs();
    v[0].offset = 4;
    return v;
}

void ids() {
    const auto f = make_file();
    const auto gr = gp::find_groups(f.file).at(0);
    const auto regs = pm4::vs_regs(gr.es);
    const auto in = gstest::es_inputs();
    const auto base = gp::program_id(gr.gs_program, gr.copy_program, gr.gs, gr.es_program, regs, in, 3);
    test::require(base == gp::program_id(gr.gs_program, gr.copy_program, gr.gs, gr.es_program, regs, in, 3),
                  "deterministic");
    test::require(!(base == gp::program_id(gr.gs_program, gr.copy_program, gr.gs, gr.es_program, regs, in, 1)),
                  "input primitive size");
    test::require(!(base == gp::program_id(gr.gs_program, gr.copy_program, gr.gs, gr.es_program, regs, inputs_b(), 3)),
                  "ES input layout");
    auto o = gr.gs;
    o.ring_itemsize = 128;
    test::require(!(base == gp::program_id(gr.gs_program, gr.copy_program, o, gr.es_program, regs, in, 3)), "ring");
    o = gr.gs;
    o.regs[18] = 1;
    test::require(!(base == gp::program_id(gr.gs_program, gr.copy_program, o, gr.es_program, regs, in, 3)), "GS regs");
    auto bytes = gr.copy_program;
    bytes[0] ^= 1;
    test::require(!(base == gp::program_id(gr.gs_program, bytes, gr.gs, gr.es_program, regs, in, 3)), "copy bytes");
    bytes = gr.gs_program;
    bytes.back() ^= 1;
    test::require(!(base == gp::program_id(bytes, gr.copy_program, gr.gs, gr.es_program, regs, in, 3)), "GS bytes");
    bytes = gr.es_program;
    bytes[0] ^= 1;
    test::require(!(base == gp::program_id(gr.gs_program, gr.copy_program, gr.gs, bytes, regs, in, 3)), "ES bytes");
    std::vector<uint32_t> r2(regs.begin(), regs.end());
    r2[16] = 2;
    test::require(!(base == gp::program_id(gr.gs_program, gr.copy_program, gr.gs, gr.es_program, r2, in, 3)), "ES regs");
    test::require(!(gp::kernel_key(base, "a") == gp::kernel_key(base, "b")), "kernel key carries the stamp");
    const auto k_off = gp::kernel_key(base, "a");
    latte_set_mul_nonieee_for_test(1);
    const auto k_on = gp::kernel_key(base, "a");
    latte_set_mul_nonieee_for_test(0);
    const auto k_off2 = gp::kernel_key(base, "a");
    latte_set_mul_nonieee_for_test(-1);
    test::require(!(k_on == k_off2), "kernel key carries translator gates (NWIIU_MUL_NONIEEE)");
    test::require(k_off2 == k_off || !(k_on == k_off), "kernel key is stable per gate set");
    test::require(gp::pipeline_key(base) != gp::pipeline_key(gp::kernel_key(base, "a")), "pipeline keys differ per id");
}

void rows_text() {
    gp::Row a{shcache::ShaderKey{1, 2}, 1, gstest::es_inputs()};
    gp::Row b{shcache::ShaderKey{3, 4}, 3, inputs_b()};
    b.es_inputs[0].is_signed = true;
    b.es_inputs[0].endian = 2;
    b.es_inputs[0].dst_sel = {3, 2, 1, 0};
    const auto text = gp::serialize_rows({b, a, b});
    std::vector<gp::Row> back;
    test::require(gp::parse_rows(text, back).empty() && back.size() == 2, "round trip, deduplicated");
    test::require(back[0] == a && back[1] == b, "sorted by id, every input field kept");
    test::require(gp::serialize_rows(back) == text, "stable text");
    std::vector<gp::Row> none;
    test::require(gp::parse_rows("# only a comment\n\n", none).empty() && none.empty(), "comments and blank lines");
    const std::string id(32, 'a');
    for (const std::string bad : {"X " + id + " 1 0", std::string("G zz 1 0"), "G " + id + " 0 0", "G " + id + " 4 0",
                                  "G " + id + " 1 2 0,0,0,35,0,0,0,1,2,3,0", "G " + id + " 1 1 0,0,0,35,0,2,0,1,2,3,0",
                                  "G " + id + " 1 1 0,0,0,35,0,0,0,1,2,3", "G " + id + " 1 33",
                                  "G " + id + " 1 1 0,0,0,35,0,0,0,1,2,3,x"}) {
        std::vector<gp::Row> out;
        test::require(!gp::parse_rows(bad, out).empty() && out.empty(), "refused: " + bad);
    }
    std::vector<gp::Row> kept;
    const std::string mixed = "G " + id + " 1 0\nG zz 1 0\nG " + std::string(32, 'b') + " 3 0\n";
    const auto why = gp::parse_rows(mixed, kept);
    test::require(why.rfind("line 2:", 0) == 0 && kept.size() == 2, "a bad line is skipped, good rows kept: " + why);
    std::vector<gp::Row> one;
    test::require(gp::parse_rows("G " + id + " 2 0\r\n", one).empty() && one.size() == 1 && one[0].prim_verts == 2,
                  "CRLF, no inputs");
}

std::filesystem::path temp_dir(const char* tag) {
    auto d = std::filesystem::temp_directory_path() / ("gs_prep_test_" + std::string(tag) + "_" + std::to_string(::getpid()));
    std::filesystem::remove_all(d);
    std::filesystem::create_directories(d);
    return d;
}

void journal_and_launch_rows() {
    const auto dir = temp_dir("journal");
    gp::Row a{shcache::ShaderKey{1, 2}, 1, gstest::es_inputs()};
    gp::Row b{shcache::ShaderKey{3, 4}, 3, inputs_b()};
    test::require(gp::journal_row(dir, a) && gp::journal_row(dir, a) && gp::journal_row(dir, b), "journal writes");
    std::vector<gp::Row> got;
    test::require(gp::read_rows(gp::journal_path(dir), got).empty() && got.size() == 2, "journal holds each row once");
    const auto list = dir / "t.nwpl";
    test::require(gp::rows_path(list) == dir / "t.nwgs" && gp::rows_path("").empty() && gp::rows_path("0").empty(),
                  "sidecar path");
    gp::Row c{shcache::ShaderKey{5, 6}, 1, {}};
    test::require(gp::write_rows(gp::rows_path(list), {c, a}), "sidecar written");
    const auto rows = gp::launch_rows(list, dir);
    test::require(rows.size() == 3 && rows[0] == a && rows[1] == c && rows[2] == b, "sidecar first, journal added");
    test::require(gp::launch_rows("", "").empty(), "no list, no cache: none");
    std::ofstream(gp::journal_path(dir)) << "garbage\n" << gp::serialize_rows({a});
    test::require(gp::journal_row(dir, c), "a damaged journal is repaired");
    got.clear();
    test::require(gp::read_rows(gp::journal_path(dir), got).empty() && got.size() == 2 && got[0] == a && got[1] == c,
                  "damaged lines dropped, good rows kept");
    std::filesystem::remove_all(dir);
}

void kernel_files() {
    const auto dir = temp_dir("kernel");
    const shcache::ShaderKey k{7, 8};
    test::require(!gp::load_kernel(dir, k), "missing");
    const std::vector<uint32_t> spirv{0x07230203u, 1, 2, 3};
    test::require(!gp::store_kernel(dir, k, {}), "empty refused");
    test::require(gp::store_kernel(dir, k, spirv) && gp::load_kernel(dir, k) == spirv, "round trip");
    {
        std::fstream io(gp::kernel_path(dir, k), std::ios::in | std::ios::out | std::ios::binary);
        io.seekp(24);
        io.put('\x55');
    }
    test::require(!gp::load_kernel(dir, k), "checksum mismatch refused");
    test::require(gp::store_kernel(dir, k, std::vector<uint32_t>{1, 2}) && !gp::load_kernel(dir, k),
                  "not SPIR-V refused");
    std::filesystem::remove_all(dir);
}

void build_matches_parts() {
    const auto f = make_file();
    const auto gr = gp::find_groups(f.file).at(0);
    const auto regs = pm4::vs_regs(gr.es);
    const auto b = gp::build(gr.gs, gr.gs_program, gr.copy_program, gr.es_program, regs, gstest::es_inputs(), 3, false);
    test::require(b.error.empty(), "built: " + b.error);
    test::require(b.kernel.spirv.empty() && !b.kernel.glsl.empty(), "with_spirv=false: text only");
    const auto direct = translate_gs_expand(gr.es_program, regs, gstest::es_inputs(), gr.gs_program,
                                            LatteGsShape{3, 2, 8, 8, 0}, false);
    test::require(direct.glsl == b.kernel.glsl && direct.max_verts == b.kernel.max_verts, "same kernel as translate_gs_expand");
    std::string why;
    const auto pass = gp::passthrough(gr.gs, gr.copy_program, &why);
    test::require(pass && pass->vs == b.pass.vs && pass->fs == b.pass.fs && pass->vs_regs == b.pass.vs_regs,
                  "passthrough() == build().pass");
    auto o = gr.gs;
    o.regs[1] = 0;  // point output
    test::require(gp::build(o, gr.gs_program, gr.copy_program, gr.es_program, regs, gstest::es_inputs(), 3, false)
                          .error.find("output primitive") != std::string::npos,
                  "refusal carried in error");
    o = gr.gs;
    o.regs[5] = 2;  // vertex smaller than the copy shader's reads
    test::require(!gp::build(o, gr.gs_program, gr.copy_program, gr.es_program, regs, gstest::es_inputs(), 3, false)
                       .error.empty(),
                  "reads past the vertex refused");
    test::require(!gp::passthrough(gr.gs, gstest::copy_program(true), &why), "swizzled copy shader: no pass-through");
}

void prepare_cache() {
    const auto dir = temp_dir("prepare");
    const auto f = make_file();
    shcache::ShaderDiskCache disk(dir);
    plist::PsCatalog catalog;
    gp::Input in;
    in.groups = gp::find_groups(f.file);
    const auto& gr = in.groups[0];
    const auto regs = pm4::vs_regs(gr.es);
    const auto id = gp::program_id(gr.gs_program, gr.copy_program, gr.gs, gr.es_program, regs, gstest::es_inputs(), 3);
    in.rows = {gp::Row{id, 3, gstest::es_inputs()}, gp::Row{shcache::ShaderKey{9, 9}, 3, gstest::es_inputs()}};
    in.disk = &disk;
    in.stamp = "gs-prep-test";
    in.catalog = &catalog;
    const auto r = gp::prepare(in);
    test::require(r.errors.empty(), r.line());
    test::require(r.groups == 1 && r.pass_stages == 1 && r.pass_cached == 0 && r.index_entries == 1, r.line());
    test::require(r.rows == 2 && r.rows_matched == 1 && r.kernels_built == 1 && r.kernels_failed == 0, r.line());
    test::require(r.ps_added == 1 && catalog.by_id.count(shcache::ps_stage_id(f.ps)) == 1, "PS joined the catalog");
    // the pass-through stage resolves exactly as a listed record's vs_id does in the prewarm
    std::string why;
    const auto pass = *gp::passthrough(gr.gs, gr.copy_program, &why);
    const auto sig = shcache::vertex_signature(latte_vertex_inputs(pass.fs, pass.vs_regs));
    plist::StageIndex idx;
    test::require(idx.load(plist::StageIndex::path(dir), "gs-prep-test"), "index written");
    const auto key = idx.vs(shcache::vs_stage_id(pass.vs, pass.vs_regs, sig));
    LatteStage st;
    test::require(key && *key == shcache::vs_stage_key(pass.vs, pass.vs_regs, sig, "gs-prep-test") &&
                      disk.load_stage(*key, st) == shcache::ShaderDiskCache::Load::hit,
                  "index V line -> stored pass-through stage");
    const auto spirv = gp::load_kernel(dir, gp::kernel_key(id, "gs-prep-test"));
    const auto direct = gp::build(gr.gs, gr.gs_program, gr.copy_program, gr.es_program, regs, gstest::es_inputs(), 3, true);
    test::require(spirv && *spirv == direct.kernel.spirv, "the kernel's SPIR-V in the cache = the runtime's build");
    // second run: everything cached, catalog unchanged
    const auto again = gp::prepare(in);
    test::require(again.pass_stages == 0 && again.pass_cached == 1 && again.kernels_cached == 1 &&
                      again.kernels_built == 0 && again.ps_added == 0,
                  again.line());
    // another stamp: rebuilt
    in.stamp = "gs-prep-test-2";
    const auto other = gp::prepare(in);
    test::require(other.pass_stages == 1 && other.kernels_built == 1, other.line());
    // no catalog / no index write / no kernels
    const auto dir2 = temp_dir("prepare2");
    shcache::ShaderDiskCache disk2(dir2);
    in.disk = &disk2;
    in.catalog = nullptr;
    in.write_index = false;
    in.with_kernels = false;
    const auto lean = gp::prepare(in);
    test::require(lean.pass_stages == 1 && lean.kernels_built == 0 && lean.rows_matched == 1 &&
                      !std::filesystem::exists(plist::StageIndex::path(dir2)),
                  lean.line());
    std::filesystem::remove_all(dir);
    std::filesystem::remove_all(dir2);
}

void marker_word() {
    const auto dir = temp_dir("marker");
    const auto list = dir / "x.nwpl";
    std::ofstream(list) << "list";
    g::set_mode_for_test(0);
    const auto off = firstlaunch::marker("s", list, "");
    test::require(off.find(" gs=") == std::string::npos, "word off: marker unchanged");
    g::set_mode_for_test(1);
    const auto on = firstlaunch::marker("s", list, "");
    test::require(on.find(" gs=") != std::string::npos && on != off && on.back() == '\n', "word on: rescans once");
    gp::write_rows(gp::rows_path(list), {gp::Row{shcache::ShaderKey{1, 1}, 1, {}}});
    const auto rows = firstlaunch::marker("s", list, "");
    test::require(rows != on, "new GS rows: rescans");
    g::set_mode_for_test(-1);
    std::filesystem::remove_all(dir);
}
}  // namespace

int main() {
    groups_found();
    groups_refused();
    groups_share_es();
    program_bytes_rule();
    ids();
    rows_text();
    journal_and_launch_rows();
    kernel_files();
    build_matches_parts();
    prepare_cache();
    marker_word();
    std::puts("gs_prep_test passed");
    return 0;
}
