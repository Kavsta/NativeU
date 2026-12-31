// macyoshi-gs NWIIU_GS_EMU: the GS expand kernel (latte_shader.h translate_gs_expand) on the real GPU through the
// renderer's stream-out compute path (WiiUGpu::run_stream_out_batch, the call gs_draw makes). Synthetic ES / GS
// microcode (gs_test_programs.h): every output record and the strip -> list indices are checked word by word.
// Opt-in like the other GPU tests (NWIIU_GPU_RENDER_TEST=1), exit 77 otherwise.
#include "runtime/wiiu_gpu.h"
#include "runtime/gx2_gs_emu.h"
#include "runtime/gs_prep.h"
#include "runtime/gs_rows.h"
#include "gs_test_programs.h"
#include "test_support.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace nwii::runtime;

namespace {
float f(uint32_t w) { return std::bit_cast<float>(w); }
uint32_t u(float v) { return std::bit_cast<uint32_t>(v); }

struct Run {
    std::vector<uint32_t> out;
    uint32_t slots{}, index_base{};
    float base{};  // added to attribute x of every input vertex (jobs of one batch get different inputs)
};

sobatch::Job make_job(const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value, uint64_t key, Run& r,
                      uint32_t& out_dwords);
Run run(WiiUGpu& gpu, const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value, uint64_t key,
        float base = 0.0f) {
    Run r;
    r.base = base;
    uint32_t out_dwords = 0;
    sobatch::Job job = make_job(k, prims, es_value, gs_value, key, r, out_dwords);
    r.out = gpu.run_stream_out_batch(std::span<const sobatch::Job>(&job, 1), out_dwords, false);
    test::require(r.out.size() == out_dwords, "output size");
    return r;
}
sobatch::Job make_job(const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value, uint64_t key, Run& r,
                      uint32_t& out_dwords) {
    // inputs: prims x 3 rows of (attribute, vertex id); vertex i = (i, 10 + i, 20 + i, 0)
    const uint32_t row = 2;
    sobatch::Job job;
    job.input.assign(size_t{prims} * 3 * row * 16, 0);
    for (uint32_t p = 0; p < prims; ++p)
        for (uint32_t v = 0; v < 3; ++v) {
            const uint32_t id = p * 3 + v;
            const float a[4] = {r.base + float(id), 10.0f + id, 20.0f + id, 0.0f};
            uint8_t* r = job.input.data() + (size_t{p} * 3 + v) * row * 16;
            std::memcpy(r, a, 16);
            std::memcpy(r + 16, &id, 4);
        }
    // uniform image: ES c[256] b[1], then GS gc[256] gb[1]
    std::vector<uint32_t> uni(2 * 4 * 257, 0);
    uni[1024] = u(es_value);
    uni[4 * 257 + 1024] = u(gs_value);
    r.slots = 1 + prims * k.max_verts;
    r.index_base = r.slots * k.vert_dwords;
    out_dwords = r.index_base + prims * k.index_slots;
    job.key = key;
    job.spirv = &k.spirv;
    job.uniforms = std::move(uni);
    job.params = {prims, row, k.vert_dwords, r.index_base};
    job.vertices = prims;
    return job;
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
            test::require(f(rec[0]) == r.base + float(id) && f(rec[1]) == 10.0f + id && f(rec[2]) == 20.0f + id &&
                              f(rec[3]) == es_value,
                          what);
            std::snprintf(what, sizeof(what), "prim %u vertex %u: GS block value in dword 4, rest 0", p, n);
            test::require(f(rec[4]) == gs_value && rec[5] == 0 && rec[6] == 0 && rec[7] == 0, what);
        }
    }
}

// gsfur: gs_loop_program(start, step, kill_at) on the GPU. `x_of_slot(k)` = the pass that wrote record slot k
// (-1 = never written: all zero); `emitted` vertices form one strip.
template <class PassOf>
void check_loop(const Run& r, const LatteGsKernel& k, uint32_t prims, float es_value, float gs_value,
                uint32_t emitted, PassOf&& pass_of, const char* what) {
    // slot 0 (the degenerate vertex) sits right below prim 0's ring item: a write that slips under the item
    // (a negative element) would land here
    for (uint32_t d = 0; d < k.vert_dwords; ++d)
        test::require(r.out[d] == (d == 3 ? u(1.0f) : 0u), std::string(what) + ": slot 0 = (0, 0, 0, 1), untouched");
    for (uint32_t p = 0; p < prims; ++p) {
        const uint32_t b = 1 + p * k.max_verts;
        const uint32_t id = p * 3;
        for (uint32_t n = 0; n < k.max_verts; ++n) {
            const uint32_t* rec = r.out.data() + size_t{b + n} * k.vert_dwords;
            const int pass = pass_of(n);
            char msg[128];
            std::snprintf(msg, sizeof(msg), "%s: prim %u slot %u", what, p, n);
            if (pass < 0) {
                for (uint32_t d = 0; d < k.vert_dwords; ++d) test::require(rec[d] == 0, std::string(msg) + " untouched = 0");
                continue;
            }
            test::require(f(rec[0]) == float(id) + float(pass) && f(rec[1]) == 10.0f + id && f(rec[2]) == 20.0f + id &&
                              f(rec[3]) == es_value,
                          std::string(msg) + " position written by its pass");
            test::require(f(rec[4]) == gs_value && rec[5] == 0 && rec[6] == 0 && rec[7] == 0,
                          std::string(msg) + " masked write (x only)");
        }
        const uint32_t* idx = r.out.data() + r.index_base + p * k.index_slots;
        const uint32_t tris = emitted >= 3 ? emitted - 2 : 0;
        for (uint32_t t = 0; t < k.index_slots / 3; ++t) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "%s: prim %u triangle %u", what, p, t);
            if (t >= tris) {
                test::require(idx[3 * t] == 0 && idx[3 * t + 1] == 0 && idx[3 * t + 2] == 0, std::string(msg) + " unused");
            } else if ((t & 1u) == 0) {
                test::require(idx[3 * t] == b + t && idx[3 * t + 1] == b + t + 1 && idx[3 * t + 2] == b + t + 2, msg);
            } else {
                test::require(idx[3 * t] == b + t + 1 && idx[3 * t + 1] == b + t && idx[3 * t + 2] == b + t + 2, msg);
            }
        }
    }
}

// macyoshi-gsbatch NWIIU_GS_GPU_BATCH: the batch path (gs_gpu_prepare -> encode_gs_gpu: kernel + GPU split in one
// command buffer, no wait) against the synchronous path. Batch 1 holds two jobs (two slots; the second one smaller, so
// sharing a slot would not hide behind a grow), batch 2 reuses slot 0 with more primitives (its buffers grow). Records + triangle list = the synchronous run's on
// every word the kernel writes; the planes = split_streams of the batch's own records, word for word (params in the
// record, one ending past it, one wholly past it).
void batch_matches_sync(WiiUGpu& gpu, const LatteGsKernel& k) {
    const std::vector<gsemu::CopyParam> params{{0, 1, 60}, {16, 2, 0}, {28, 2, 1}, {40, 2, 2}};
    struct Case { uint32_t prims; float es, gs, base; };
    const std::vector<std::vector<Case>> batches{{{130, -2.5f, 0.125f, 0.0f}, {5, 7.0f, 9.0f, 1000.0f}},
                                                 {{200, 1.5f, -4.0f, 2000.0f}}};
    std::vector<uint32_t> tag(1);
    for (const auto& batch : batches) {
        std::vector<WiiUGpu::GsGpuRead> reads;
        std::vector<Run> shapes, syncs;
        for (const auto& c : batch) {
            Run r;
            r.base = c.base;
            uint32_t out_dwords = 0;
            sobatch::Job job = make_job(k, c.prims, c.es, c.gs, 0x6753000000000001ull, r, out_dwords);
            syncs.push_back(run(gpu, k, c.prims, c.es, c.gs, 0x6753000000000001ull, c.base));
            std::vector<sobatch::Gather> g;
            for (const auto& p : gsemu::plane_copies(k.vert_dwords, r.slots, params))
                g.push_back(sobatch::Gather{p.src_dword, p.stride_dw, p.comps, p.count, p.valid, 0u, p.dst_dword,
                                            p.dst_stride_dw});
            const uint32_t plane_dwords = static_cast<uint32_t>(gsemu::plane_bytes(r.slots, params.size()) / 4u);
            test::require(gpu.gs_gpu_room(), "batch has room");
            const auto q = gpu.gs_gpu_prepare(std::move(job), out_dwords, std::move(g), plane_dwords * 4u,
                                              r.index_base * 4u, &tag);
            test::require(!gpu.gs_gpu_room(), "one pending job at a time");
            gpu.gs_gpu_commit_for_test();
            reads.push_back({q, out_dwords, plane_dwords});
            shapes.push_back(r);
        }
        if (batch.size() == 2) test::require(reads[0].q.out != reads[1].q.out, "two jobs of a batch: two slots");
        const auto res = gpu.gs_gpu_run_for_test(reads);
        for (size_t i = 0; i < batch.size(); ++i) {
            Run b = shapes[i];
            b.out = res[i].first;
            check_strip(b, k, batch[i].prims, batch[i].es, batch[i].gs, false);
            const Run& s = syncs[i];
            for (size_t w = b.index_base; w < b.out.size(); ++w)
                test::require(b.out[w] == s.out[w], "batched triangle list = synchronous");
            for (uint32_t slot = 0; slot < b.slots; ++slot) {
                const bool written = slot == 0 || (slot - 1) % k.max_verts < 4;
                for (uint32_t d = 0; written && d < k.vert_dwords; ++d)
                    test::require(b.out[size_t{slot} * k.vert_dwords + d] == s.out[size_t{slot} * k.vert_dwords + d],
                                  "batched record = synchronous");
            }
            std::vector<std::vector<uint8_t>> planes;
            gsemu::split_streams(std::span<const uint32_t>(b.out.data(), b.index_base), k.vert_dwords, b.slots,
                                 params, planes);
            for (size_t p = 0; p < params.size(); ++p)
                test::require(std::memcmp(res[i].second.data() + p * b.slots * 4, planes[p].data(),
                                          planes[p].size()) == 0,
                              "GPU split plane " + std::to_string(p) + " = split_streams");
        }
    }
    const auto st = gpu.gs_gpu_stats();
    test::require(st.encoded == 3 && st.flushes == 2 && st.max_jobs == 2 && st.dropped == 0, "batch counters");
    // a prepared job whose draw is never recorded is dropped, not encoded
    Run r;
    uint32_t od = 0;
    sobatch::Job job = make_job(k, 2, 1.0f, 1.0f, 0x6753000000000001ull, r, od);
    (void)gpu.gs_gpu_prepare(std::move(job), od, {}, 16u, r.index_base * 4u, &tag);
    test::require(!gpu.gs_gpu_finish(), "unrecorded job reported");
    test::require(gpu.gs_gpu_room() && gpu.gs_gpu_stats().dropped == 1, "unrecorded job dropped");
    std::puts("gs batch: batched kernel + GPU split = synchronous path");
}

// gsfur, opt-in (NWIIU_GS_COMPARE_DIR=<dir of *.bfsha>, the player's own files; nothing is written): every GS
// group whose kernel is ring-addressed runs in both forms (ring-addressed and the reference form that ignores
// the index and trusts the write order) on random inputs and uniform images. The compiler keeps a loop's writes
// in address order, so the two outputs must agree: the triangle lists word for word, the records word for word or
// within the near-exact float rule below.
int compare_dir(WiiUGpu& gpu, const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    size_t groups = 0, compared = 0, differ = 0, refused = 0;
    uint64_t key = 0x6753000000001000ull;
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".bfsha") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (const auto& g : gsprep::find_groups(bytes)) {
            ++groups;
            try {
                std::string why;
                const auto info = gsemu::info_of(g.gs, &why);
                const auto params = gsemu::parse_copy(g.copy_program, &why);
                if (!info || !params) throw std::runtime_error(why);
                const auto pos = gsemu::position_offset(*params);
                if (!pos) throw std::runtime_error("no position");
                const uint32_t prim_verts = gsrows::gs_ring_vertices(g.gs_program);
                const std::span<const uint32_t> regs(g.es.words.data(), std::min<size_t>(g.es.words.size(), 52));
                std::vector<LatteVertexInput> inputs;  // every semantic the ES maps, as a float4
                for (uint32_t i = 0; regs.size() > 17 + i && i < std::min<uint32_t>(regs[16], 32); ++i) {
                    LatteVertexInput v{};
                    v.semantic = regs[17 + i] & 0xFFu;
                    v.data_format = 35;
                    v.dst_sel = {0, 1, 2, 3};
                    inputs.push_back(v);
                }
                LatteGsShape shape{prim_verts, info->out_prim, info->vert_dwords, info->max_verts, *pos / 4u};
                const auto ring = translate_gs_expand(g.es_program, regs, inputs, g.gs_program, shape, true);
                if (!ring.ring_addressed) continue;
                shape.ring_index_ignored = true;
                const auto ref = translate_gs_expand(g.es_program, regs, inputs, g.gs_program, shape, true);
                const auto words = [](const LatteGsKernel& k, size_t refs, size_t fetch) {
                    return 4u * (256u + std::max<size_t>(1, refs) + size_t{k.fetch_vectors} * fetch);
                };
                const size_t uni_words = words(ring, ring.es_uniform_blocks.size(), ring.es_fetch_blocks.size()) +
                                         words(ring, ring.gs_uniform_blocks.size(), ring.gs_fetch_blocks.size());
                const uint32_t prims = 37, row = static_cast<uint32_t>(inputs.size()) + 1;
                const uint32_t slots = 1 + prims * ring.max_verts, index_base = slots * ring.vert_dwords;
                const uint32_t out_dwords = index_base + prims * ring.index_slots;
                uint64_t tris = 0, bad_runs = 0, inexact_words = 0, record_words = 0;
                float max_rel = 0.0f;
                const uint64_t ka = key++, kb = key++;
                for (uint32_t seed = 0; seed < 6; ++seed) {
                    std::mt19937 rng(0x67530000u + seed);
                    std::uniform_real_distribution<float> unit(-1.0f, 1.0f), wide(-4.0f, 4.0f);
                    std::vector<uint8_t> input(size_t{prims} * prim_verts * row * 16, 0);
                    for (uint32_t r = 0; r < prims * prim_verts; ++r) {
                        for (uint32_t c = 0; c + 1 < row; ++c)
                            for (uint32_t w = 0; w < 4; ++w) {
                                const float v = seed == 5 ? 0.0f : unit(rng) * (seed >= 3 ? 8.0f : 1.0f);
                                std::memcpy(input.data() + (size_t{r} * row + c) * 16 + w * 4, &v, 4);
                            }
                        std::memcpy(input.data() + (size_t{r} * row + row - 1) * 16, &r, 4);
                    }
                    std::vector<uint32_t> uni(uni_words, 0);
                    for (auto& w : uni) {  // floats, and small integers (loop counts, flags) from seed 1 on
                        if (seed >= 1 && rng() % 4 == 0) w = rng() % 9;
                        else w = u(seed == 2 ? 1.0f : wide(rng));
                    }
                    const auto go = [&](const LatteGsKernel& k, uint64_t pipeline) {
                        sobatch::Job job;
                        job.input = input;
                        job.key = pipeline;
                        job.spirv = &k.spirv;
                        job.uniforms = uni;
                        job.params = {prims, row, k.vert_dwords, index_base};
                        job.vertices = prims;
                        return gpu.run_stream_out_batch(std::span<const sobatch::Job>(&job, 1), out_dwords, false);
                    };
                    const auto a = go(ring, ka), b = go(ref, kb);
                    test::require(a.size() == out_dwords && b.size() == out_dwords, "compare: output size");
                    for (size_t i = index_base; i + 2 < out_dwords; i += 3) tris += (a[i] | a[i + 1] | a[i + 2]) != 0;
                    // triangle list: exact. Records: exact, or float values within the near-exact rule (two
                    // kernels are two compilations: Metal contracts / reorders float expressions per module,
                    // seen as 1-32 ulp on cancelling sums): |a - b| <= 1e-4 * max(|a|, |b|, 1e-2).
                    bool same = true;
                    for (size_t i = index_base; i < out_dwords; ++i) same = same && a[i] == b[i];
                    for (size_t i = 0; i < index_base; ++i) {
                        if (a[i] == b[i]) continue;
                        ++inexact_words;
                        const float x = f(a[i]), y = f(b[i]);
                        const float scale = std::max({std::fabs(x), std::fabs(y), 1e-2f});
                        const float rel = std::fabs(x - y) / scale;
                        if (!(rel <= 1e-4f)) {
                            same = false;
                            if (std::getenv("NWIIU_GS_COMPARE_VERBOSE") != nullptr)
                                std::printf("  seed %u record slot %zu dword %zu: ring %08x ref %08x\n", seed,
                                            i / ring.vert_dwords, i % ring.vert_dwords, a[i], b[i]);
                        } else {
                            max_rel = std::max(max_rel, rel);
                        }
                    }
                    record_words += index_base;
                    bad_runs += !same;
                }
                ++compared;
                differ += bad_runs != 0;
                std::printf("GS-COMPARE %s gs@%x prim_verts=%u vert_dwords=%u max_verts=%u runs=6 triangles=%llu "
                            "record_words=%llu inexact=%llu max_rel=%.2g %s\n",
                            entry.path().filename().string().c_str(), g.record, prim_verts, info->vert_dwords,
                            ring.max_verts, static_cast<unsigned long long>(tris),
                            static_cast<unsigned long long>(record_words),
                            static_cast<unsigned long long>(inexact_words), static_cast<double>(max_rel),
                            bad_runs != 0 ? "DIFFERENT" : inexact_words == 0 ? "identical" : "near-exact");
            } catch (const std::exception& e) {
                ++refused;
                std::printf("GS-COMPARE %s gs@%x refused: %s\n", entry.path().filename().string().c_str(), g.record,
                            e.what());
            }
        }
    }
    std::printf("GS-COMPARE groups=%zu ring_addressed=%zu different=%zu refused=%zu\n", groups, compared, differ,
                refused);
    if (compared == 0) std::puts("GS-COMPARE: no ring-addressed GS group found in that directory");
    return differ == 0 && compared != 0 ? 0 : 1;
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
        batch_matches_sync(gpu, k);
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
        {  // gsfur: loops that emit through indexed MEM_RING writes
            const auto es = gstest::es_program();
            const auto regs = gstest::es_regs();
            const auto inputs = gstest::es_inputs();
            LatteGsShape ref = shape;
            ref.ring_index_ignored = true;
            // forward, the guard ends it after 5 vertices
            const auto fwd = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 10), shape, true);
            test::require(fwd.ring_addressed && fwd.max_verts == 8, "loop kernel");
            for (const uint32_t prims : {1u, 70u}) {
                const auto r = run(gpu, fwd, prims, 7.0f, 9.0f, 0x6753000000000010ull);
                check_loop(r, fwd, prims, 7.0f, 9.0f, 5, [](uint32_t n) { return n < 5 ? int(n) : -1; }, "forward");
            }
            // the same program in the reference form (index ignored, write order): identical output words
            const auto fwd_ref = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 10), ref, true);
            {
                const auto a = run(gpu, fwd, 9, -1.5f, 4.0f, 0x6753000000000010ull);
                const auto b = run(gpu, fwd_ref, 9, -1.5f, 4.0f, 0x6753000000000011ull);
                // (the GPU output buffer is reused between runs and the reference form leaves never-emitted slots
                // alone, so those words are the ring run's zeros: the compare is about the emitted records + lists)
                test::require(a.out == b.out, "in-order loop: ring-addressed = reference form, word for word");
            }
            // the guard never fires inside the ring: writes past the item are dropped, emits stop at the maximum
            const auto over = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(0, 2, 100), shape, true);
            {
                const auto r = run(gpu, over, 3, 7.0f, 9.0f, 0x6753000000000012ull);
                check_loop(r, over, 3, 7.0f, 9.0f, 8, [](uint32_t n) { return int(n); }, "overflow");
            }
            // back to front (start at element 6, step -2): slot k was written by pass 3 - k; the pass after the
            // last has index -2, an unsigned value over the guard
            const auto rev = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(6, -2, 8), shape, true);
            {
                const auto r = run(gpu, rev, 4, 7.0f, 9.0f, 0x6753000000000013ull);
                check_loop(r, rev, 4, 7.0f, 9.0f, 4, [](uint32_t n) { return n < 4 ? 3 - int(n) : -1; }, "reverse");
                const auto rev_ref = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(6, -2, 8), ref, true);
                const auto b = run(gpu, rev_ref, 4, 7.0f, 9.0f, 0x6753000000000014ull);
                test::require(r.out != b.out, "out-of-order writes: the address decides, not the write order");
            }
            // a negative element (start -2): the first pass's writes are dropped, its vertex stays zero
            const auto neg = translate_gs_expand(es, regs, inputs, gstest::gs_loop_program(-2, 2, 0xFFFFFFFFu), shape, true);
            {
                const auto r = run(gpu, neg, 2, 7.0f, 9.0f, 0x6753000000000015ull);
                // pass 0 -> element -2 (dropped), pass j -> slot j - 1; 8 emits, slot 7 written by pass 8
                check_loop(r, neg, 2, 7.0f, 9.0f, 8, [](uint32_t n) { return int(n) + 1; }, "negative index");
            }
        }
    }
    if (const char* dir = std::getenv("NWIIU_GS_COMPARE_DIR"); dir != nullptr && dir[0] != '\0') {
        WiiUGpu gpu;
        if (compare_dir(gpu, dir) != 0) {
            std::puts("gs_kernel_render_test FAILED: ring-addressed and reference kernels differ (or none compared)");
            return 1;
        }
    }
    SDL_Quit();
    std::puts("gs_kernel_render_test passed");
    return 0;
}
