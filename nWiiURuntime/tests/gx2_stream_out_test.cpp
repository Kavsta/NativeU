// GX2 stream-out register logic (gx2_stream_out.h, Cemu GX2_Streamout +
// LatteStreamoutGPU semantics) and the MEM_STREAM translation
// (latte_shader.h). Synthetic data.
#include "runtime/gx2_stream_out.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/gx2_runtime.h"
#include "runtime/latte_shader.h"
#include "runtime/msl_convert.h"
#include "runtime/so_spirv.h"
#include "test_support.h"
#include <filesystem>
#include <stdexcept>

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using namespace nwii::runtime;

void test_buffer_desc() {
    const auto d = gx2_stream_out_buffer(0x400, 0x10000000, 4, 8, 0x20000000);
    test::require(d.address == 0x10000000 && d.size == 0x400, "dataPtr set: dataPtr + size");
    const auto r = gx2_stream_out_buffer(0x400, 0, 24, 100, 0x20000000);
    test::require(r.address == 0x20000000 && r.size == 2400,
                  "dataPtr 0: GX2RBuffer ptr, elementSize * elementCount");
}

void test_plan_and_advance() {
    Gx2StreamOutState so;
    so.base[0] = 0x1000;
    so.size[0] = 100 * 24;
    gx2_stream_out_plan(so, 1, {24, 0, 0, 0}, 40, 1);
    test::require(so.draw_mask == 0, "stream-out disabled: nothing planned");
    so.enabled = true;
    gx2_stream_out_plan(so, 0, {24, 0, 0, 0}, 40, 1);
    test::require(so.draw_mask == 0, "VS without MEM_STREAM writes: nothing planned");
    gx2_stream_out_plan(so, 1, {24, 0, 0, 0}, 40, 1);
    test::require(so.draw_mask == 1 && so.draw_vertices == 40 && so.draw_address[0] == 0x1000 &&
                      so.draw_bytes[0] == 960 && so.draw_stride[0] == 24,
                  "first draw writes at base, count * stride bytes");
    gx2_stream_out_advance(so);
    test::require(so.offset[0] == 960 && so.draw_mask == 0, "advance moves the offset");
    gx2_stream_out_plan(so, 1, {24, 0, 0, 0}, 80, 1);
    test::require(so.draw_address[0] == 0x1000 + 960 && so.draw_bytes[0] == 2400 - 960,
                  "second draw continues at the offset, bounded by the buffer size");
    gx2_stream_out_advance(so);
    gx2_stream_out_plan(so, 1, {24, 0, 0, 0}, 10, 1);
    test::require(so.draw_bytes[0] == 0, "full buffer: nothing more is written");
    so.offset[0] = 0;  // GX2SetStreamOutContext(.., mode 1)
    gx2_stream_out_plan(so, 3, {24, 16, 0, 0}, 10, 2);
    test::require(so.draw_vertices == 20 && so.draw_bytes[0] == 480 && so.draw_mask == 3 && so.draw_bytes[1] == 0,
                  "instances multiply the vertex count; buffer 1 has size 0 (mask still set, 0 bytes)" );
}

// CF program: MEM_STREAM0_WRITE base 2, GPR 1, array size 4, mask xyz; END.
std::vector<uint8_t> stream_program(uint32_t mask) {
    const uint32_t w0 = 2u | (1u << 15);
    const uint32_t w1 = 3u | (mask << 12) | (1u << 21) | (0x20u << 23);
    std::vector<uint8_t> p;
    for (uint32_t w : {w0, w1})
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<uint8_t>(w >> (8 * i)));
    return p;
}

void test_translation() {
    const auto program = stream_program(0x7);
    test::require(latte_streamout_write_mask(program) == 1, "MEM_STREAM0 -> write mask bit 0");
    const auto graphics = translate_vertex_stage(program, {}, {});
    test::require(graphics.glsl.find("soOut") == std::string::npos && !graphics.spirv.empty(),
                  "graphics form omits the stream write (no unsupported-export throw)");
    // one float4 input (semantic 0 -> R1), as the decoded stream slot 0
    const std::vector<LatteVertexInput> inputs{{0, 0, 0, 35, 0, false, {0, 1, 2, 3}, 0}};
    const auto so = translate_streamout_compute(program, {}, inputs);
    test::require(so.write_mask == 1, "compute form reports the buffers");
    test::require(so.glsl.find("vec4 a0 = soIn[gid * so.y + 0u];") != std::string::npos &&
                      so.glsl.find("R[1] = vec4(a0.x, a0.y, a0.z, a0.w);") != std::string::npos,
                  "input slot k of the vertex feeds the semantic's GPR");
    test::require(so.glsl.find("soOut[soBase0 + 2u] = floatBitsToUint(R[1].x);") != std::string::npos &&
                      so.glsl.find("soOut[soBase0 + 4u] = floatBitsToUint(R[1].z);") != std::string::npos &&
                      so.glsl.find("soBase0 + 5u") == std::string::npos,
                  "masked components go to base + component (w masked out)");
    test::require(!so.spirv.empty(), "compute GLSL compiles to SPIR-V");
    const auto msl = msl::spirv_to_msl(so.spirv, msl::Stage::compute, 0);
    if (std::getenv("SO_TEST_PRINT")) std::puts(msl.c_str());
    test::require(msl.find("kernel") != std::string::npos &&
                      msl.find("[[buffer(3)]]") != std::string::npos &&
                      msl.find("[[buffer(2)]]") != std::string::npos,
                  "MSL kernel: readonly input buffer(2), soOut buffer(3)");
    // lock60c NWIIU_SO_SPIRV_LAZY: the text-only form has the same text and bindings, no SPIR-V; compiling the
    // text later gives the same words; the disk copy round-trips and a different text is a miss.
    const auto lazy = translate_streamout_compute(program, {}, inputs, false);
    test::require(lazy.spirv.empty() && lazy.glsl == so.glsl && lazy.write_mask == so.write_mask &&
                      lazy.fetch_blocks == so.fetch_blocks,
                  "lazy form: text only");
    test::require(latte_streamout_spirv(lazy.glsl) == so.spirv, "late compile == in-line compile");
    namespace zs = nwii::runtime::sospirv;
    test::require(zs::parse_mode(nullptr) == 0 && zs::parse_mode("1") == 1 && zs::parse_mode("verify") == 2,
                  "SO_SPIRV_LAZY parse");
    const std::string dir = (std::filesystem::temp_directory_path() / "nwiiu_so_spirv_test").string();
    std::filesystem::remove_all(dir);
    zs::Stats st;
    int compiles = 0;
    const auto comp = [&](const std::string& t) { ++compiles; return latte_streamout_spirv(t); };
    test::require(zs::get(so.glsl, dir, comp, st) == so.spirv && compiles == 1 && st.disk_stores == 1,
                  "first get compiles and stores");
    test::require(zs::get(so.glsl, dir, comp, st) == so.spirv && compiles == 1 && st.disk_hits == 1,
                  "second get loads the stored words");
    std::vector<uint32_t> none;
    test::require(!zs::load(zs::path_for(dir, so.glsl), so.glsl + " ", none), "stored text must match exactly");
    zs::verify(so.glsl, so.spirv, dir, st);
    test::require(st.verified == 1 && st.mismatches == 0, "verify: equal");
    auto bad = so.spirv;
    bad.back() ^= 1;
    zs::verify(so.glsl, bad, dir, st);
    test::require(st.verified == 2 && st.mismatches == 1, "verify: a different compile is counted");
    zs::Stats nodisk;
    test::require(zs::get(so.glsl, "", comp, nodisk) == so.spirv && nodisk.compiled == 1 && nodisk.disk_stores == 0,
                  "no cache dir: compile only");
    std::filesystem::remove_all(dir);
}

// eatcrash (2026-12-26): with SO_SPIRV_LAZY the SPIR-V of a CPU-rejected kernel (or of a refused CPU job's GPU
// fallback) is compiled late, outside translate's try. On NX the shaderc stand-in throws when the pack has no spv
// for the kernel ("Latte stream-out: nx: no offline SPIR-V for <key>"); that escaped the render thread ->
// std::terminate (card: crash when Yoshi is eaten; rig b39 swap 3190). ensure() must never throw: it reports the
// failure (error text, stats.failed) so the caller skips the job like the in-line path's kernel-error, and it does
// not retry a failed kernel on every job.
void test_lazy_missing_spirv() {
    namespace zs = nwii::runtime::sospirv;
    const auto program = stream_program(0x7);
    const std::vector<LatteVertexInput> inputs{{0, 0, 0, 35, 0, false, {0, 1, 2, 3}, 0}};
    const auto lazy = translate_streamout_compute(program, {}, inputs, false);
    int calls = 0;
    const auto missing = [&](const std::string&) -> std::vector<uint32_t> {
        ++calls;
        throw std::runtime_error("Latte stream-out: nx: no offline SPIR-V for 42509d2b6f96bb91");
    };
    zs::Stats st;
    std::vector<uint32_t> spirv;
    std::string error;
    bool threw = false, ok = true;
    try {
        ok = zs::ensure(spirv, error, lazy.glsl, "", missing, st);
    } catch (...) {
        threw = true;
    }
    test::require(!threw, "late compile failure does not escape ensure()");
    test::require(!ok && spirv.empty() && error.find("no offline SPIR-V") != std::string::npos && st.failed == 1,
                  "failure reported: false, error text, failed counted");
    threw = false;
    try {
        ok = zs::ensure(spirv, error, lazy.glsl, "", missing, st);
    } catch (...) {
        threw = true;
    }
    test::require(!threw && !ok && calls == 1 && st.failed == 1, "a failed kernel is not recompiled per job");
    const auto empty = [&](const std::string&) { return std::vector<uint32_t>{}; };
    std::vector<uint32_t> s2;
    std::string e2;
    test::require(!zs::ensure(s2, e2, lazy.glsl, "", empty, st) && !e2.empty() && st.failed == 2,
                  "empty SPIR-V is a failure too");
    std::vector<uint32_t> s3;
    std::string e3;
    test::require(zs::ensure(s3, e3, lazy.glsl, "", latte_streamout_spirv, st) && !s3.empty() && e3.empty(),
                  "a compiling kernel gets its SPIR-V");
}

// CF: VTX clause (2 fetches at byte 16) + end; fetches from uniform blocks
// 0 and 1 (resource 0x80 + n) into R1 / R2.
std::vector<uint8_t> two_block_fetch_program() {
    std::vector<uint32_t> w(12, 0);
    w[0] = 2;                                    // clause at 2 * 8 bytes
    w[1] = (1u << 23) | (1u << 10) | (1u << 21); // fetch clause, count 2, end
    const uint32_t sel = (0u << 9) | (1u << 12) | (2u << 15) | (3u << 18);
    w[4] = 0x80u << 8;  w[5] = 1u | sel;        // fb block 0 -> R1
    w[8] = 0x81u << 8;  w[9] = 2u | sel;        // fb block 1 -> R2
    std::vector<uint8_t> p;
    for (uint32_t v : w)
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<uint8_t>(v >> (8 * i)));
    return p;
}

void test_two_fetch_blocks() {
    test::require(latte_fetch_block_vectors(1) == kLatteFetchBlockVectors &&
                      latte_fetch_block_vectors(2) == kLatteFetchBlockVectors / 2 &&
                      latte_fetch_block_vectors(3) == kLatteFetchBlockVectors / 3,
                  "fetch-block budget is split between the blocks of one stage");
    const auto vs = translate_vertex_stage(two_block_fetch_program(), {}, {});
    test::require(vs.fetch_blocks.size() == 2 && vs.fetch_blocks[0] == 0 && vs.fetch_blocks[1] == 1,
                  "two uniform-block fetches translate (was: 'more than one' throw)");
    const std::string half = std::to_string(kLatteFetchBlockVectors / 2);
    test::require(vs.glsl.find("vec4 fb0[" + half + "]; vec4 fb1[" + half + "];") != std::string::npos,
                  "both blocks declared at half size");
    test::require(vs.glsl.find("fb1.length() - 1") != std::string::npos && !vs.spirv.empty(),
                  "index clamp follows the declared size; compiles");
}

void test_draw_stream_out() {
    test::require(gx2_stream_out_draw_count(96, 0x100, 16) == 6, "filled / stride");
    test::require(gx2_stream_out_draw_count(0x1000, 0x100, 16) == 16, "bounded by the buffer size");
    test::require(gx2_stream_out_draw_count(96, 0x100, 0) == 0, "no stride: no draw");
    test::require(gx2_stream_out_draw_count(15, 0x100, 16) == 0, "less than one vertex");

    constexpr uint32_t data = 0x10000000, buffer = data + 0x100, context = data + 0x200;
    constexpr uint32_t import = 0xC0010000, resume = 0x02000000;
    ExecutionImage image;
    image.memory.map(data, 0x1000, {true, true, false});
    const uint8_t blr[] = {0x4e, 0x80, 0x00, 0x20};
    image.memory.map(resume, 4, {true, false, true}, blr);
    image.imports.emplace(import, ImportTarget{"gx2", "GX2DrawStreamOut"});
    CafeRuntime runtime(image);
    Executor executor(image);
    runtime.register_imports(executor);
    auto& memory = image.memory;
    auto call = [&](uint32_t mode, uint32_t address) {
        CPUContext cpu;
        cpu.pc = import;
        cpu.lr = resume;
        cpu.gpr[3] = mode;
        cpu.gpr[4] = address;
        executor.run(cpu, 1);
        test::require(cpu.pc == resume, "GX2DrawStreamOut returns");
    };
    memory.write32(buffer, 0x100, 0);             // size
    memory.write32(buffer + 4, data + 0x400, 0);  // dataPtr
    memory.write32(buffer + 8, 16, 0);            // vertexStride
    memory.write32(buffer + 0x1C, context, 0);
    memory.write32(context, 96, 0);
    const auto& state = runtime.gx2().state();
    call(4, buffer);
    test::require(state.draw_count == 1 && state.last_draw.valid && !state.last_draw.indexed &&
                      state.last_draw.mode == 4 && state.last_draw.count == 6 &&
                      state.last_draw.instances == 1,
                  "one non-indexed draw of the vertices written");
    memory.write32(context, 0, 0);
    call(4, buffer);
    call(4, 0);
    memory.write32(buffer + 0x1C, 0, 0);
    call(4, buffer);
    test::require(state.draw_count == 1, "nothing written, no buffer or no context: no draw");
    memory.write32(buffer + 0x1C, context, 0);
    memory.write32(buffer + 4, 0, 0);       // GX2RBuffer form
    memory.write32(buffer + 0x10, 16, 0);   // elementSize
    memory.write32(buffer + 0x14, 4, 0);    // elementCount
    memory.write32(buffer + 0x18, data + 0x400, 0);
    memory.write32(context, 0x1000, 0);
    call(5, buffer);
    test::require(state.draw_count == 2 && state.last_draw.count == 4 && state.last_draw.mode == 5,
                  "GX2R buffer: size = elementSize * elementCount");
}

void test_display_list_payload() {
    test::require(stream_out_payload_command("GX2SetStreamOutBuffer") &&
                      stream_out_payload_command("GX2SetStreamOutContext") &&
                      stream_out_payload_command("GX2SaveStreamOutContext") &&
                      stream_out_payload_command("GX2DrawStreamOut"),
                  "the GX2StreamOutBuffer calls snapshot their struct");
    test::require(!stream_out_payload_command("GX2SetStreamOutEnable") &&
                      !stream_out_payload_command("GX2SetColorBuffer"),
                  "other calls keep their payload rules");
    test::require(kGx2StreamOutBufferSize == 0x20, "GX2StreamOutBuffer is 0x20 bytes");
}
}  // namespace

int main() {
    test_display_list_payload();
    test_draw_stream_out();
    test_buffer_desc();
    test_plan_and_advance();
    test_translation();
    test_lazy_missing_spirv();
    test_two_fetch_blocks();
    std::puts("gx2_stream_out_test: ok");
    return 0;
}
