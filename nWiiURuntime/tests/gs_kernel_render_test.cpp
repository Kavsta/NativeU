// macyoshi-gs NWIIU_GS_EMU: the GS expand kernel (latte_shader.h translate_gs_expand) on the real GPU through the
// renderer's stream-out compute path (WiiUGpu::run_stream_out_batch, the call gs_draw makes). Synthetic ES / GS
// microcode (gs_test_programs.h): every output record and the strip -> list indices are checked word by word.
// Opt-in like the other GPU tests (NWIIU_GPU_RENDER_TEST=1), exit 77 otherwise.
#include "runtime/wiiu_gpu.h"
#include "runtime/gx2_gs_emu.h"
#include "gs_test_programs.h"
#include "test_support.h"

#include <bit>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace nwii::runtime;

namespace {
float f(uint32_t w) { return std::bit_cast<float>(w); }
uint32_t u(float v) { return std::bit_cast<uint32_t>(v); }

struct Run {
    std::vector<uint32_t> out;
    uint32_t slots{}, index_base{};
};

Run run(WiiUGpu& gpu, const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value, uint64_t key) {
    // inputs: prims x 3 rows of (attribute, vertex id); vertex i = (i, 10 + i, 20 + i, 0)
    const uint32_t row = 2;
    sobatch::Job job;
    job.input.assign(size_t{prims} * 3 * row * 16, 0);
    for (uint32_t p = 0; p < prims; ++p)
        for (uint32_t v = 0; v < 3; ++v) {
            const uint32_t id = p * 3 + v;
            const float a[4] = {float(id), 10.0f + id, 20.0f + id, 0.0f};
            uint8_t* r = job.input.data() + (size_t{p} * 3 + v) * row * 16;
            std::memcpy(r, a, 16);
            std::memcpy(r + 16, &id, 4);
        }
    // uniform image: ES c[256] b[1], then GS gc[256] gb[1]
    std::vector<uint32_t> uni(2 * 4 * 257, 0);
    uni[1024] = u(es_value);
    uni[4 * 257 + 1024] = u(gs_value);
    Run r;
    r.slots = 1 + prims * k.max_verts;
    r.index_base = r.slots * k.vert_dwords;
    const uint32_t out_dwords = r.index_base + prims * k.index_slots;
    job.key = key;
    job.spirv = &k.spirv;
    job.uniforms = std::move(uni);
    job.params = {prims, row, k.vert_dwords, r.index_base};
    job.vertices = prims;
    r.out = gpu.run_stream_out_batch(std::span<const sobatch::Job>(&job, 1), out_dwords, false);
    test::require(r.out.size() == out_dwords, "output size");
    return r;
}

void check_records(const Run& r, const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value);
void check_strip(const Run& r, const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value, bool cut) {
    check_records(r, k, prims, es_value, gs_value);
    for (uint32_t p = 0; p < prims; ++p) {
        const uint32_t b = 1 + p * k.max_verts;
        const uint32_t* idx = r.out.data() + r.index_base + p * k.index_slots;
        if (!cut) {
            test::require(idx[0] == b && idx[1] == b + 1 && idx[2] == b + 2, "even strip triangle");
            test::require(idx[3] == b + 2 && idx[4] == b + 1 && idx[5] == b + 3, "odd strip triangle swaps");
        } else {
            // emits 2, cut, emits 2: no triangle at all (two 2-vertex strips)
            for (uint32_t i = 0; i < k.index_slots; ++i) test::require(idx[i] == 0, "cut strips: no triangles");
        }
    }
}
void check_records(const Run& r, const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value) {
    // slot 0: the degenerate vertex
    for (uint32_t d = 0; d < k.vert_dwords; ++d)
        test::require(r.out[d] == (d == 3 ? u(1.0f) : 0u), "slot 0 = (0, 0, 0, 1)");
    const uint32_t order[4] = {0, 1, 2, 0};
    for (uint32_t p = 0; p < prims; ++p) {
        for (uint32_t n = 0; n < 4; ++n) {
            const uint32_t slot = 1 + p * k.max_verts + n;
            const uint32_t* rec = r.out.data() + size_t{slot} * k.vert_dwords;
            const uint32_t id = p * 3 + order[n];
            char what[96];
            std::snprintf(what, sizeof(what), "prim %u vertex %u: ES output through the ring", p, n);
            test::require(f(rec[0]) == float(id) && f(rec[1]) == 10.0f + id && f(rec[2]) == 20.0f + id &&
                              f(rec[3]) == es_value,
                          what);
            std::snprintf(what, sizeof(what), "prim %u vertex %u: GS block value in dword 4, rest 0", p, n);
            test::require(f(rec[4]) == gs_value && rec[5] == 0 && rec[6] == 0 && rec[7] == 0, what);
        }
    }
}
}  // namespace

int main() {
    if (std::getenv("NWIIU_GPU_RENDER_TEST") == nullptr) {
        std::puts("SKIP: set NWIIU_GPU_RENDER_TEST=1 for the GPU kernel run");
        return 77;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    {
        WiiUGpu gpu;
        const LatteGsShape shape{3, 2, 8, 8, 0};
        const auto k = translate_gs_expand(gstest::es_program(), gstest::es_regs(), gstest::es_inputs(),
                                           gstest::gs_program(), shape, true);
        for (const uint32_t prims : {1u, 5u, 130u}) {  // 130: more than two thread groups
            const auto r = run(gpu, k, prims, 7.0f, 9.0f, 0x6753000000000001ull);
            check_strip(r, k, prims, 7.0f, 9.0f, false);
        }
        const auto r2 = run(gpu, k, 3, -2.5f, 0.125f, 0x6753000000000001ull);  // new uniforms, same pipeline
        check_strip(r2, k, 3, -2.5f, 0.125f, false);
        const auto kc = translate_gs_expand(gstest::es_program(), gstest::es_regs(), gstest::es_inputs(),
                                            gstest::gs_program(2), shape, true);
        const auto r3 = run(gpu, kc, 4, 7.0f, 9.0f, 0x6753000000000002ull);
        check_strip(r3, kc, 4, 7.0f, 9.0f, true);
        // cut after 3: one triangle (b, b+1, b+2), then a lone vertex: the rest of the slots unused (0)
        for (const bool emit_cut : {false, true}) {  // CUT_VERTEX after the 3rd emit, or the 3rd is EMIT_CUT_VERTEX
        const auto k3 = translate_gs_expand(gstest::es_program(), gstest::es_regs(), gstest::es_inputs(),
                                            gstest::gs_program(3, emit_cut), shape, true);
        const auto r4 = run(gpu, k3, 2, 7.0f, 9.0f, emit_cut ? 0x6753000000000004ull : 0x6753000000000003ull);
        check_records(r4, k3, 2, 7.0f, 9.0f);
        for (uint32_t p = 0; p < 2; ++p) {
            const uint32_t b = 1 + p * k3.max_verts;
            const uint32_t* idx = r4.out.data() + r4.index_base + p * k3.index_slots;
            test::require(idx[0] == b && idx[1] == b + 1 && idx[2] == b + 2, "cut after 3: first triangle");
            for (uint32_t i = 3; i < k3.index_slots; ++i) test::require(idx[i] == 0, "cut after 3: no second triangle");
        }
        }
    }
    SDL_Quit();
    std::puts("gs_kernel_render_test passed");
    return 0;
}
