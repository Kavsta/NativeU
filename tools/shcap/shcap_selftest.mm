// shcap_selftest (macshgen): synthetic SDL_GPU program for the capture + replay harness (no game content).
// Renders two draws offscreen with a SPIRV-Cross-shaped fragment shader (invariant helpers, Latte alpha-test
// block): draw 0 with the alpha test off (at.x = 0), draw 1 with it on (at.x = 2 = LESS against 0.5).
// Build: clang++ -std=c++20 -O1 tools/shcap/shcap_selftest.mm -I/opt/homebrew/include -L/opt/homebrew/lib -lSDL3 -o st
// Run:   DYLD_INSERT_LIBRARIES=shcap.dylib SHCAP_DIR=<dir> SHCAP_FRAME=0 ./st
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>
#include <vector>

static const char* kVs = R"(#include <metal_stdlib>
using namespace metal;
struct VsRegs { float4 c[4]; };
struct main0_out { float4 v0 [[user(locn0)]]; float4 gl_Position [[position]]; };
struct main0_in { float4 a0 [[attribute(0)]]; };
vertex main0_out main0(main0_in in [[stage_in]], constant VsRegs& _1 [[buffer(0)]])
{
    main0_out out = {};
    out.gl_Position = float4(in.a0.xy * _1.c[0].x, 0.5, 1.0);
    out.v0 = float4(in.a0.xy * 0.5 + 0.5, in.a0.zw);
    return out;
}
)";
static const char* kFs = R"(#include <metal_stdlib>
using namespace metal;

template<typename T>
[[clang::optnone]] T spvFMul(T l, T r)
{
    return fma(l, r, T(0));
}

template<typename T>
[[clang::optnone]] T spvFAdd(T l, T r)
{
    return fma(T(1), l, r);
}

template<typename T>
[[clang::optnone]] T spvFSub(T l, T r)
{
    return fma(T(-1), r, l);
}

struct PsRegs
{
    float4 c[8];
    float4 at;
};

struct main0_out
{
    float4 outColor0 [[color(0)]];
};

struct main0_in
{
    float4 v0 [[user(locn0)]];
};

fragment main0_out main0(main0_in in [[stage_in]], constant PsRegs& _203 [[buffer(0)]], texture2d<float> tex0 [[texture(0)]], sampler tex0Smplr [[sampler(0)]])
{
    main0_out out = {};
    float4 t = tex0.sample(tex0Smplr, in.v0.xy);
    float a = spvFAdd(spvFMul(t.x, _203.c[0].x), spvFMul(t.y, _203.c[0].y));
    float b = spvFSub(spvFMul(a, _203.c[1].x), spvFMul(t.z, _203.c[1].y));
    out.outColor0 = float4(a, b, spvFMul(a, b), t.w * in.v0.x);
    if (_203.at.x > 0.5)
    {
        int _1829 = int(spvFAdd(_203.at.x, 0.5)) - 1;
        bool _1849 = (_1829 == 1) && (out.outColor0.w < _203.at.y);
        if (!_1849)
        {
            discard_fragment();
        }
    }
    return out;
}
)";

int main() {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GPUDevice* dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    if (!dev) { std::fprintf(stderr, "no device: %s\n", SDL_GetError()); return 1; }
    SDL_GPUShaderCreateInfo vi{std::strlen(kVs), (const Uint8*)kVs, "main0", SDL_GPU_SHADERFORMAT_MSL,
                               SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 1, 0};
    SDL_GPUShaderCreateInfo fi{std::strlen(kFs), (const Uint8*)kFs, "main0", SDL_GPU_SHADERFORMAT_MSL,
                               SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0, 0, 1, 0};
    SDL_GPUShader* vs = SDL_CreateGPUShader(dev, &vi);
    SDL_GPUShader* fs = SDL_CreateGPUShader(dev, &fi);
    if (!vs || !fs) { std::fprintf(stderr, "shader: %s\n", SDL_GetError()); return 1; }
    SDL_GPUVertexBufferDescription vbd{0, 16, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    SDL_GPUVertexAttribute va{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0};
    SDL_GPUColorTargetDescription ctd{};
    ctd.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs; pi.fragment_shader = fs;
    pi.vertex_input_state = {&vbd, 1, &va, 1};
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.target_info.color_target_descriptions = &ctd;
    pi.target_info.num_color_targets = 1;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &pi);
    if (!pipe) { std::fprintf(stderr, "pipe: %s\n", SDL_GetError()); return 1; }
    SDL_ReleaseGPUShader(dev, vs);  // as the runtime may: the capture must keep the pipeline's shader text
    SDL_ReleaseGPUShader(dev, fs);
    SDL_GPUTextureCreateInfo rt{SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, 256, 256, 1, 1,
                                SDL_GPU_SAMPLECOUNT_1, 0};
    SDL_GPUTexture* target = SDL_CreateGPUTexture(dev, &rt);
    SDL_GPUTextureCreateInfo ti{SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                SDL_GPU_TEXTUREUSAGE_SAMPLER, 64, 64, 1, 1, SDL_GPU_SAMPLECOUNT_1, 0};
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(dev, &ti);
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    SDL_GPUSampler* samp = SDL_CreateGPUSampler(dev, &si);
    const float verts[] = {-1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1, -0.5f, -0.5f, 0, 1, 0.5f, -0.5f, 0, 1, 0, 0.5f, 0, 1};
    SDL_GPUBufferCreateInfo bi{SDL_GPU_BUFFERUSAGE_VERTEX, sizeof verts, 0};
    SDL_GPUBuffer* vb = SDL_CreateGPUBuffer(dev, &bi);
    std::vector<uint8_t> texels(64 * 64 * 4);
    for (size_t i = 0; i < texels.size(); ++i) texels[i] = (uint8_t)(i * 37 + (i >> 8) * 11);
    SDL_GPUTransferBufferCreateInfo tbi{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, (Uint32)(texels.size() + sizeof verts), 0};
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &tbi);
    auto* m = (uint8_t*)SDL_MapGPUTransferBuffer(dev, tb, false);
    std::memcpy(m, texels.data(), texels.size());
    std::memcpy(m + texels.size(), verts, sizeof verts);
    SDL_UnmapGPUTransferBuffer(dev, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{tb, 0, 0, 0};
    SDL_GPUTextureRegion reg{};
    reg.texture = tex; reg.w = 64; reg.h = 64; reg.d = 1;
    SDL_UploadToGPUTexture(cp, &src, &reg, false);
    SDL_GPUTransferBufferLocation bsrc{tb, (Uint32)texels.size()};
    SDL_GPUBufferRegion breg{vb, 0, sizeof verts};
    SDL_UploadToGPUBuffer(cp, &bsrc, &breg, false);
    SDL_EndGPUCopyPass(cp);
    SDL_GPUColorTargetInfo ct{};
    ct.texture = target; ct.load_op = SDL_GPU_LOADOP_CLEAR; ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = {0.1f, 0.2f, 0.3f, 1.0f};
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    SDL_GPUBufferBinding vbb{vb, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vbb, 1);
    SDL_GPUTextureSamplerBinding tsb{tex, samp};
    SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
    float vsu[16] = {1.0f};
    SDL_PushGPUVertexUniformData(cmd, 0, vsu, sizeof vsu);
    float psu[36] = {0.7f, 0.3f, 0, 0, 1.1f, 0.45f};
    SDL_PushGPUFragmentUniformData(cmd, 0, psu, sizeof psu);  // at.x = 0: alpha test off
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    psu[32] = 2.0f; psu[33] = 0.5f;                             // at.x = 2 (LESS), ref 0.5
    SDL_PushGPUFragmentUniformData(cmd, 0, psu, sizeof psu);
    SDL_DrawGPUPrimitives(pass, 3, 1, 3, 0);
    SDL_EndGPURenderPass(pass);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_WaitForGPUIdle(dev);
    SDL_RenderPresent(nullptr);  // frame boundary for shcap
    std::puts("selftest: rendered");
    SDL_ReleaseGPUTransferBuffer(dev, tb);
    SDL_DestroyGPUDevice(dev);
    return 0;
}
