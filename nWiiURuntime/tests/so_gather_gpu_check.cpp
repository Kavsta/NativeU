// yoshidraw2: manual GPU check of the stream-out gather kernel (latte_so_gather_glsl) on
// Metal through SDL_GPU, against sobatch::gather_cpu. Needs a GPU, so not in ctest. Build:
//   clang++ -std=c++20 -I nWiiURuntime/include -I nWiiUAnalyzer/include ... so_gather_gpu_check.cpp
//   latte_shader.cpp msl_convert.cpp zcache.cpp hash.cpp -lSDL3 -lshaderc_shared -lzstd -lcrypto -lspirv-cross-*
// Found: the pipeline needs num_uniform_buffers = 2 (buffer numbering of msl::spirv_to_msl).
#include <SDL3/SDL.h>
#include "runtime/latte_shader.h"
#include "runtime/latte_so_gather.h"
#include "runtime/msl_convert.h"
#include "runtime/so_batch.h"
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
using namespace nwii::runtime;
int main() {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GPUDevice* dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, true, "metal");
    if (!dev) { std::printf("no device: %s\n", SDL_GetError()); return 2; }
    const auto& spirv = latte_so_gather_spirv();
    std::string text = msl::spirv_to_msl(spirv, msl::Stage::compute, 0);
    if (getenv("SHOW")) std::puts(text.c_str());
    SDL_GPUComputePipelineCreateInfo info{};
    info.code_size = text.size(); info.code = (const uint8_t*)text.data(); info.entrypoint = msl::kEntryPoint;
    info.format = SDL_GPU_SHADERFORMAT_MSL; info.num_readonly_storage_buffers = 1; info.num_readwrite_storage_buffers = 1;
    info.num_uniform_buffers = 2; info.threadcount_x = kLatteSoGatherGroup; info.threadcount_y = 1; info.threadcount_z = 1;
    auto* pipe = SDL_CreateGPUComputePipeline(dev, &info);
    if (!pipe) { std::printf("pipe: %s\n", SDL_GetError()); return 2; }
    std::mt19937 rng(5);
    int bad = 0;
    for (int round = 0; round < 200; ++round) {
        const uint32_t srcn = 4096, dstn = 4096;
        std::vector<uint32_t> src(srcn), dst(dstn);
        for (auto& w : src) w = rng();
        for (auto& w : dst) w = rng();
        sobatch::Gather g;
        g.comps = 1 + rng() % 4; g.stride_dw = g.comps + rng() % 6; g.count = 1 + rng() % 200;
        g.valid = (rng() % 3 == 0) ? rng() % (g.count + 1) : g.count; g.endian = rng() % 3;
        g.src_dword = rng() % 64; g.dst_stride_dw = (rng() % 2) ? 0 : 4 * (1 + rng() % 4);
        if (g.dst_stride_dw && g.dst_stride_dw < g.comps) g.dst_stride_dw = 4;
        g.dst_dword = (rng() % 4) * 4;
        const uint32_t ds = g.dst_stride_dw ? g.dst_stride_dw : g.comps;
        if (g.src_dword + g.count * g.stride_dw + 8 > srcn || g.dst_dword + g.count * ds + 8 > dstn) continue;
        std::vector<uint32_t> want = dst; sobatch::gather_cpu(src, g, want.data());
        SDL_GPUBufferCreateInfo bi{}; bi.size = srcn * 4; bi.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        auto* bs = SDL_CreateGPUBuffer(dev, &bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE; bi.size = dstn * 4;
        auto* bd = SDL_CreateGPUBuffer(dev, &bi);
        SDL_GPUTransferBufferCreateInfo ti{}; ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; ti.size = (srcn + dstn) * 4;
        auto* up = SDL_CreateGPUTransferBuffer(dev, &ti);
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD; ti.size = dstn * 4;
        auto* down = SDL_CreateGPUTransferBuffer(dev, &ti);
        auto* m = (uint8_t*)SDL_MapGPUTransferBuffer(dev, up, false);
        memcpy(m, src.data(), srcn * 4); memcpy(m + srcn * 4, dst.data(), dstn * 4); SDL_UnmapGPUTransferBuffer(dev, up);
        auto* cmd = SDL_AcquireGPUCommandBuffer(dev);
        auto* cp = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation f0{up, 0}, f1{up, srcn * 4}; SDL_GPUBufferRegion t0{bs, 0, srcn * 4}, t1{bd, 0, dstn * 4};
        SDL_UploadToGPUBuffer(cp, &f0, &t0, false); SDL_UploadToGPUBuffer(cp, &f1, &t1, false); SDL_EndGPUCopyPass(cp);
        SDL_GPUStorageBufferReadWriteBinding rw{bd, false, 0, 0, 0};
        auto* pass = SDL_BeginGPUComputePass(cmd, nullptr, 0, &rw, 1);
        SDL_BindGPUComputePipeline(pass, pipe);
        SDL_BindGPUComputeStorageBuffers(pass, 0, &bs, 1);
        uint32_t u[8] = {g.count, g.valid, g.src_dword, g.stride_dw, g.comps, g.dst_dword, g.endian, g.dst_stride_dw};
        SDL_PushGPUComputeUniformData(cmd, 0, u, sizeof u);
        SDL_DispatchGPUCompute(pass, (g.count + 63) / 64, 1, 1);
        SDL_EndGPUComputePass(pass);
        cp = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUBufferRegion s{bd, 0, dstn * 4}; SDL_GPUTransferBufferLocation d{down, 0};
        SDL_DownloadFromGPUBuffer(cp, &s, &d); SDL_EndGPUCopyPass(cp);
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        SDL_WaitForGPUFences(dev, true, &fence, 1); SDL_ReleaseGPUFence(dev, fence);
        auto* r = (const uint32_t*)SDL_MapGPUTransferBuffer(dev, down, false);
        if (memcmp(r, want.data(), dstn * 4) != 0) {
            ++bad;
            if (bad < 4) {
                for (uint32_t i = 0; i < dstn; ++i) if (r[i] != want[i]) { std::printf("round %d mismatch at %u got %08x want %08x (comps %u stride %u ds %u endian %u valid %u/%u)\n", round, i, r[i], want[i], g.comps, g.stride_dw, g.dst_stride_dw, g.endian, g.valid, g.count); break; }
            }
        }
        SDL_UnmapGPUTransferBuffer(dev, down);
        SDL_ReleaseGPUBuffer(dev, bs); SDL_ReleaseGPUBuffer(dev, bd); SDL_ReleaseGPUTransferBuffer(dev, up); SDL_ReleaseGPUTransferBuffer(dev, down);
    }
    std::printf("gather gpu check: bad=%d\n", bad);
    return bad != 0;
}
