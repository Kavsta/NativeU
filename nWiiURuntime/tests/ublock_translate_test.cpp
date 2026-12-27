// nxublock step 1: the real translator with NWIIU_NX_UBLOCK_BIND=1 (ublock_glsl.h through translate_*_stage).
// Synthetic Latte programs (latte_shader_test / gx2_stream_out_test shapes): a kcache read of block 3 vector 32,
// the same read through the relative kcache window, two VTX fetches from blocks 0 and 1, a stage without block
// reads. Every bound stage must compile to SPIR-V (shaderc, warnings as errors), keep the packed stage's access
// lists, and say so (ubind); the cache records carry the flag and live under their own stamp.
#include "runtime/latte_shader.h"
#include "runtime/shader_cache.h"
#include "runtime/ublock_glsl.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "test_support.h"

using namespace nwii::runtime;
using namespace nwii::runtime::shcache;

namespace {
void put_word(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (int i = 0; i < 4; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}
uint32_t cf_normal(uint32_t opcode, uint32_t count, bool end = false) {
    return (opcode << 23) | ((count - 1) << 10) | (static_cast<uint32_t>(end) << 21) | 0x80000000u;
}
uint32_t cf_export(uint32_t gpr, uint32_t type, uint32_t base) { return base | (type << 13) | (gpr << 15); }
uint32_t cf_export_word(bool end) {
    return (0x28u << 23) | (1u << 28) | (static_cast<uint32_t>(end) << 21) | 0x80000000u | (1u << 3) | (2u << 6) |
           (3u << 9);
}
uint32_t alu_mov_word0(uint32_t source, uint32_t channel, bool last) {
    return source | (channel << 10) | (static_cast<uint32_t>(last) << 31);
}
uint32_t alu_mov_word1(uint32_t destination, uint32_t channel) {
    return (0x19u << 7) | (1u << 4) | (destination << 21) | (channel << 29);
}
std::vector<uint8_t> uniform_block_vertex_program() {  // MOV R1.x, KC0[0] with kcache bank 3, line 2 (vector 32)
    std::vector<uint8_t> b(24);
    put_word(b, 0, 2 | (3u << 22));
    put_word(b, 4, (8u << 26) | (2u << 2) | 0x80000000u);
    put_word(b, 8, cf_export(1, 1, 60));
    put_word(b, 12, cf_export_word(true));
    put_word(b, 16, alu_mov_word0(128, 0, true));
    put_word(b, 20, alu_mov_word1(1, 0));
    return b;
}
std::vector<uint8_t> pixel_program() {
    std::vector<uint8_t> b(32);
    put_word(b, 0, 2);
    put_word(b, 4, cf_normal(1, 1));
    put_word(b, 8, cf_export(0, 0, 0));
    put_word(b, 12, cf_export_word(true));
    put_word(b, 16, 0x10u);
    put_word(b, 20, 0xF00D1000u);
    put_word(b, 24, 0x10800000u);
    return b;
}
std::vector<uint8_t> two_block_fetch_program() {
    std::vector<uint32_t> w(12, 0);
    w[0] = 2;
    w[1] = (1u << 23) | (1u << 10) | (1u << 21);
    const uint32_t sel = (0u << 9) | (1u << 12) | (2u << 15) | (3u << 18);
    w[4] = 0x80u << 8;
    w[5] = 1u | sel;
    w[8] = 0x81u << 8;
    w[9] = 2u | sel;
    std::vector<uint8_t> p;
    for (uint32_t v : w)
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<uint8_t>(v >> (8 * i)));
    return p;
}
bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }
bool spirv_ok(const std::vector<uint32_t>& w) { return w.size() > 5 && w[0] == 0x07230203u; }
}  // namespace

int main() {
    ::setenv("NWIIU_NX_UBLOCK_BIND", "1", 1);
    ::setenv("NWIIU_GPU_BATCH", "2", 1);
    ::unsetenv("NWIIU_UB_OOR_READ");
    ublock::set_test_platform(true);
    test::require(ublock::bind_requested(), "word 1 + BATCH=2 + a range backend: the translator emits the variant");
    test::require(build_stamp().size() > 8 && build_stamp().substr(build_stamp().size() - 8) == "+ublock1",
                  "the variant's records live under their own stamp");

    const std::vector<uint32_t> no_regs;
    {
        const auto vs = translate_vertex_stage(uniform_block_vertex_program(), no_regs, {});
        std::printf("%s\n", vs.glsl.substr(0, std::min<size_t>(vs.glsl.size(), 2000)).c_str());
        test::require(vs.ubind, "kcache stage: bound variant");
        test::require(vs.uniform_blocks == std::vector<LatteUniformBlockRef>{{3, 32}} && vs.fetch_blocks.empty(),
                      "access lists unchanged (block 3 vector 32)");
        test::require(has(vs.glsl, "uniform VsRegs { vec4 c[256]; vec4 b[1]; ") && !has(vs.glsl, "b[0]"),
                      "register block keeps b[1], no b[k] read left");
        test::require(has(vs.glsl, "layout(std140, set=1, binding=1) uniform NuBlknuv0 { vec4 nuv0[33]; };") &&
                          has(vs.glsl, "nuv0[32].x"),
                      "block 3 at binding 1, vector 32 read from it");
        test::require(spirv_ok(vs.spirv), "bound VS compiles to SPIR-V");
        // cache records keep the flag; a packed record (no trailing byte) still loads
        LatteStage back;
        test::require(deserialize_stage(serialize_stage(vs), back) && back.ubind && back.spirv == vs.spirv,
                      "stage record round trip keeps ubind");
        auto packed = vs;
        packed.ubind = false;
        test::require(deserialize_stage(serialize_stage(packed), back) && !back.ubind, "packed stage record: ubind off");
        const auto ps = translate_pixel_stage(pixel_program(), no_regs, 0);
        test::require(!ps.ubind && has(ps.glsl, "vec4 b[1]; ") && !has(ps.glsl, "nup"), "no block reads: packed text");
        const LatteTranslation t = assemble_latte(vs, ps, {});
        test::require(t.vertex_ubind && !t.fragment_ubind, "translation flags per stage");
        LatteTranslation tb;
        test::require(deserialize_translation(serialize_translation(t), tb) && tb.vertex_ubind && !tb.fragment_ubind,
                      "translation record round trip keeps the flags");
        LatteTranslation tp = t;
        tp.vertex_ubind = false;
        test::require(deserialize_translation(serialize_translation(tp), tb) && !tb.vertex_ubind,
                      "packed translation record: flags off");
    }
    {  // relative kcache window: one block, consecutive vectors
        auto prog = uniform_block_vertex_program();
        put_word(prog, 16, alu_mov_word0(130, 0, true) | (1u << 9));
        latte_set_kcache_rel_for_test(1);
        const auto vs = translate_vertex_stage(prog, no_regs, {});
        latte_set_kcache_rel_for_test(-1);
        test::require(vs.ubind && vs.uniform_blocks.size() == kLatteKcacheRelWindow, "relative window: bound variant");
        test::require(has(vs.glsl, "nuv0[32 + clamp(2 + int(AR.x), 0, 31)].x") && has(vs.glsl, "vec4 nuv0[64];"),
                      "window read indexes the block from its base vector");
        test::require(spirv_ok(vs.spirv), "relative bound VS compiles");
    }
    {  // two VTX fetch blocks: 768 vec4 each (the packed budget), both bound
        const auto vs = translate_vertex_stage(two_block_fetch_program(), no_regs, {});
        test::require(vs.ubind && vs.fetch_blocks == std::vector<uint32_t>{0, 1}, "fetch stage: bound variant");
        test::require(!has(vs.glsl, "fb0") && !has(vs.glsl, "fb1") && has(vs.glsl, "vec4 nuv0[768];") &&
                          has(vs.glsl, "vec4 nuv1[768];") && has(vs.glsl, "nuv0[clamp(") && has(vs.glsl, "nuv1[clamp(") &&
                          has(vs.glsl, ", 0, 768 - 1)]"),
                      "fbN[] reads become block reads with the same clamp");
        test::require(spirv_ok(vs.spirv), "fetch bound VS compiles");
    }
    std::printf("ublock_translate_test: OK\n");
    return 0;
}
