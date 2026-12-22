// drawbench (num4 2026-12-21): CPU cost per draw of the NativeU per-draw binding
// pattern (wiiu_gpu.h flush: pipeline every 2nd draw, viewport+scissor, 3 VBs + IB,
// 4 FS texture/sampler pairs, VS+FS uniform push, 34 passes, 4 command buffers per
// frame) on SDL_GPU (Metal driver) vs a raw Metal 4 path (argument tables with a
// VB shadow cache, per-frame uniform arena, gpuResourceID textures, residency set).
// Synthetic data only. Build (macOS 26+ SDK):
//   clang++ -std=c++20 -O2 -fobjc-arc [-DKTEX=3000] drawbench.mm -I/opt/homebrew/include \
//     -L/opt/homebrew/lib -lSDL3 -framework Metal -framework Foundation -o drawbench
// Usage: drawbench sdl|mtl4 [frames=300] [draws=380] [passes=34]
// nucps1 (2026-12-21), SDL arm only: real NativeU uniform sizes via env
//   DB_VS_BYTES (default 512)  DB_FS_BYTES (default 256)  every draw pushes these;
//   DB_FETCH_PCT=<0-100>, DB_FETCH_BYTES (default 29440 = 4.1 KB regs + 24.6 KB fetch block):
//   that share of draws pushes the big VS image instead;
//   DB_SKIP_SAME=1: skip a push whose image equals the last pushed one in the pass
//   (NWIIU_UNIFORM_DIRECT), DB_SAME_PCT=<0-100> share of draws whose FS image repeats.
#import <Metal/Metal.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static const char* kMsl = R"(
#include <metal_stdlib>
using namespace metal;
struct VU { float4 m[32]; };
struct FU { float4 c[16]; };
struct VI { float4 p [[attribute(0)]]; float4 c [[attribute(1)]]; float2 t [[attribute(2)]]; };
struct VO { float4 p [[position]]; float4 c; float2 t; };
vertex VO vmain(VI i [[stage_in]], constant VU& u [[buffer(0)]]) {
  VO o; o.p = float4(i.p.xy * u.m[0].x, 0.5, 1); o.c = i.c * u.m[1]; o.t = i.t; return o; }
fragment float4 fmain(VO i [[stage_in]], constant FU& u [[buffer(0)]],
  texture2d<float> t0 [[texture(0)]], texture2d<float> t1 [[texture(1)]],
  texture2d<float> t2 [[texture(2)]], texture2d<float> t3 [[texture(3)]],
  sampler s0 [[sampler(0)]], sampler s1 [[sampler(1)]], sampler s2 [[sampler(2)]], sampler s3 [[sampler(3)]]) {
  return i.c * u.c[0] + t0.sample(s0,i.t) + t1.sample(s1,i.t) + t2.sample(s2,i.t) + t3.sample(s3,i.t); }
)";

#ifndef KTEX
#define KTEX 300
#endif
enum { kPipes = 40, kTex = KTEX, kSamp = 8, kVbBytes = 4 << 20 };
static double now_ms() {
  return std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct Pattern { int pipe, tex[4], samp[4]; uint32_t vb_off[3], ib_off; };
static std::vector<Pattern> make_pattern(int draws) {
  std::vector<Pattern> p(draws);
  uint32_t seed = 1;
  auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
  for (int i = 0; i < draws; ++i) {
    p[i].pipe = (i / 2) % kPipes;  // a pipeline change every 2nd draw
    for (int k = 0; k < 4; ++k) { p[i].tex[k] = rnd() % kTex; p[i].samp[k] = rnd() % kSamp; }
    for (int k = 0; k < 3; ++k) p[i].vb_off[k] = (rnd() % 1000) * 1024;
    p[i].ib_off = (rnd() % 1000) * 1024;
  }
  return p;
}

static void report(const char* name, std::vector<double>& t, int draws) {
  std::sort(t.begin(), t.end());
  const double p50 = t[t.size() / 2], p90 = t[t.size() * 9 / 10];
  std::printf("%s draws=%d frame_ms p50=%.3f p90=%.3f us/draw p50=%.2f\n", name, draws, p50,
              p90, p50 * 1000.0 / draws);
}

static int run_sdl(int frames, int draws, int passes) {
  SDL_Init(SDL_INIT_VIDEO);
  SDL_GPUDevice* dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
  if (!dev) { std::fprintf(stderr, "no device %s\n", SDL_GetError()); return 1; }
  SDL_GPUShaderCreateInfo vi{strlen(kMsl), (const uint8_t*)kMsl, "vmain", SDL_GPU_SHADERFORMAT_MSL,
                             SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 1, 0};
  SDL_GPUShaderCreateInfo fi{strlen(kMsl), (const uint8_t*)kMsl, "fmain", SDL_GPU_SHADERFORMAT_MSL,
                             SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 0, 0, 1, 0};
  auto* vs = SDL_CreateGPUShader(dev, &vi);
  auto* fs = SDL_CreateGPUShader(dev, &fi);
  if (!vs || !fs) { std::fprintf(stderr, "shader %s\n", SDL_GetError()); return 1; }
  SDL_GPUVertexBufferDescription vbd[3]{{0, 16, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
                                        {1, 16, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
                                        {2, 8, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0}};
  SDL_GPUVertexAttribute va[3]{{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
                               {1, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
                               {2, 2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0}};
  std::vector<SDL_GPUGraphicsPipeline*> pipes;
  for (int i = 0; i < kPipes; ++i) {
    SDL_GPUColorTargetDescription ct{};
    ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ct.blend_state.enable_blend = (i & 1) != 0;
    ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    ct.blend_state.color_write_mask = 0xF;
    ct.blend_state.enable_color_write_mask = (i & 2) != 0;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs; pi.fragment_shader = fs;
    pi.vertex_input_state = {vbd, 3, va, 3};
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = (i & 4) == 0;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.has_depth_stencil_target = true;
    pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    pipes.push_back(SDL_CreateGPUGraphicsPipeline(dev, &pi));
    if (!pipes.back()) { std::fprintf(stderr, "pipe %s\n", SDL_GetError()); return 1; }
  }
  std::vector<SDL_GPUTexture*> tex;
  for (int i = 0; i < kTex; ++i) {
    SDL_GPUTextureCreateInfo ti{SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                SDL_GPU_TEXTUREUSAGE_SAMPLER, 64, 64, 1, 1, SDL_GPU_SAMPLECOUNT_1, 0};
    tex.push_back(SDL_CreateGPUTexture(dev, &ti));
  }
  std::vector<SDL_GPUSampler*> smp;
  for (int i = 0; i < kSamp; ++i) {
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = (i & 1) ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
    si.address_mode_u = (i & 2) ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT : SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp.push_back(SDL_CreateGPUSampler(dev, &si));
  }
  SDL_GPUTextureCreateInfo rti{SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                               SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, 1280, 720, 1, 1,
                               SDL_GPU_SAMPLECOUNT_1, 0};
  SDL_GPUTexture* rt[2]{SDL_CreateGPUTexture(dev, &rti), SDL_CreateGPUTexture(dev, &rti)};
  SDL_GPUTextureCreateInfo dti = rti;
  dti.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT; dti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
  SDL_GPUTexture* ds = SDL_CreateGPUTexture(dev, &dti);
  SDL_GPUBufferCreateInfo bi{SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_INDEX, kVbBytes + (1 << 20), 0};
  SDL_GPUBuffer* buf = SDL_CreateGPUBuffer(dev, &bi);
  const auto pat = make_pattern(draws);
  const auto envi = [](const char* k, int d) { const char* v = std::getenv(k); return v ? std::atoi(v) : d; };
  const int vs_bytes = envi("DB_VS_BYTES", 512), fs_bytes = envi("DB_FS_BYTES", 256);
  const int fetch_pct = envi("DB_FETCH_PCT", 0), fetch_bytes = envi("DB_FETCH_BYTES", 29440);
  const bool skip_same = envi("DB_SKIP_SAME", 0) != 0;
  const int same_pct = envi("DB_SAME_PCT", 0);
  std::vector<float> vu(std::max(vs_bytes, fetch_bytes) / 4 + 4), fu(fs_bytes / 4 + 4);
  std::fprintf(stderr, "sdl uniforms: vs=%d fs=%d fetch=%d%% x %d skip_same=%d same=%d%%\n", vs_bytes, fs_bytes,
               fetch_pct, fetch_bytes, skip_same ? 1 : 0, same_pct);
  std::vector<double> t;
  const int per_pass = std::max(1, draws / passes);
  for (int f = 0; f < frames; ++f) {
    const double t0 = now_ms();
    int d = 0;
    for (int b = 0; b < 4; ++b) {  // 4 command buffers per frame like NativeU batches
      auto* cmd = SDL_AcquireGPUCommandBuffer(dev);
      const int end = draws * (b + 1) / 4;
      while (d < end) {
        SDL_GPUColorTargetInfo ci{};
        ci.texture = rt[(d / per_pass) & 1]; ci.load_op = SDL_GPU_LOADOP_LOAD; ci.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo di{};
        di.texture = ds; di.load_op = SDL_GPU_LOADOP_LOAD; di.store_op = SDL_GPU_STOREOP_STORE;
        di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE; di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        auto* pass = SDL_BeginGPURenderPass(cmd, &ci, 1, &di);
        const int pend = std::min(end, d + per_pass);
        int last_pipe = -1;
        float last_fs = -1;
        for (; d < pend; ++d) {
          const auto& p = pat[d];
          if (p.pipe != last_pipe) { SDL_BindGPUGraphicsPipeline(pass, pipes[p.pipe]); last_pipe = p.pipe; }
          SDL_GPUViewport vp{0, 0, 1280, 720, 0, 1};
          SDL_SetGPUViewport(pass, &vp);
          SDL_Rect sc{0, 0, 1280, 720};
          SDL_SetGPUScissor(pass, &sc);
          SDL_GPUBufferBinding vb[3]{{buf, p.vb_off[0]}, {buf, p.vb_off[1]}, {buf, p.vb_off[2]}};
          SDL_BindGPUVertexBuffers(pass, 0, vb, 3);
          SDL_GPUBufferBinding ib{buf, p.ib_off};
          SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
          SDL_GPUTextureSamplerBinding ts[4];
          for (int k = 0; k < 4; ++k) ts[k] = {tex[p.tex[k]], smp[p.samp[k]]};
          SDL_BindGPUFragmentSamplers(pass, 0, ts, 4);
          const float fs_id = (int)((unsigned)d * 2654435761u % 100) < same_pct && d > 0 ? last_fs : (float)d;
          if (!(skip_same && fs_id == last_fs)) {
            fu[0] = fs_id;
            SDL_PushGPUFragmentUniformData(cmd, 0, fu.data(), fs_bytes);
          }
          last_fs = fs_id;
          vu[0] = (float)d;
          const bool fetch = (int)((unsigned)(d * 7 + 3) * 40503u % 100) < fetch_pct;
          SDL_PushGPUVertexUniformData(cmd, 0, vu.data(), fetch ? fetch_bytes : vs_bytes);
          SDL_DrawGPUIndexedPrimitives(pass, 6, 1, 0, 0, 0);
        }
        SDL_EndGPURenderPass(pass);
      }
      if (b == 3) {
        auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        t.push_back(now_ms() - t0);
        SDL_WaitForGPUFences(dev, true, &fence, 1);
        SDL_ReleaseGPUFence(dev, fence);
      } else {
        SDL_SubmitGPUCommandBuffer(cmd);
      }
    }
  }
  t.erase(t.begin(), t.begin() + std::min<size_t>(t.size() / 5, 30));
  report("sdl_gpu", t, draws);
  SDL_DestroyGPUDevice(dev);
  return 0;
}

static int run_mtl4(int frames, int draws, int passes) {
  @autoreleasepool {
  id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
  if (![dev supportsFamily:MTLGPUFamilyMetal4]) { std::fprintf(stderr, "no metal4\n"); return 1; }
  NSError* err = nil;
  id<MTL4CommandQueue> q = [dev newMTL4CommandQueue];
  id<MTL4CommandAllocator> alloc[3];
  for (auto& a : alloc) a = [dev newCommandAllocator];
  id<MTL4Compiler> comp = [dev newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&err];
  MTL4LibraryDescriptor* ld = [MTL4LibraryDescriptor new];
  ld.source = [NSString stringWithUTF8String:kMsl];
  id<MTLLibrary> lib = [comp newLibraryWithDescriptor:ld error:&err];
  if (!lib) { std::fprintf(stderr, "lib %s\n", err.localizedDescription.UTF8String); return 1; }
  MTL4LibraryFunctionDescriptor* vf = [MTL4LibraryFunctionDescriptor new]; vf.library = lib; vf.name = @"vmain";
  MTL4LibraryFunctionDescriptor* ff = [MTL4LibraryFunctionDescriptor new]; ff.library = lib; ff.name = @"fmain";
  MTLVertexDescriptor* vd = [MTLVertexDescriptor vertexDescriptor];
  const MTLVertexFormat fmts[3]{MTLVertexFormatFloat4, MTLVertexFormatFloat4, MTLVertexFormatFloat2};
  const int strides[3]{16, 16, 8};
  for (int i = 0; i < 3; ++i) {
    vd.attributes[i].format = fmts[i]; vd.attributes[i].bufferIndex = 14 + i; vd.attributes[i].offset = 0;
    vd.layouts[14 + i].stride = strides[i];
  }
  std::vector<id<MTLRenderPipelineState>> pipes;
  for (int i = 0; i < kPipes; ++i) {
    MTL4RenderPipelineDescriptor* pd = [MTL4RenderPipelineDescriptor new];
    pd.vertexFunctionDescriptor = vf; pd.fragmentFunctionDescriptor = ff;
    pd.vertexDescriptor = vd;
    pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    pd.colorAttachments[0].blendingState = (i & 1) ? MTL4BlendStateEnabled : MTL4BlendStateDisabled;
    pd.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
    pd.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    pipes.push_back([comp newRenderPipelineStateWithDescriptor:pd compilerTaskOptions:nil error:&err]);
    if (!pipes.back()) { std::fprintf(stderr, "pipe %s\n", err.localizedDescription.UTF8String); return 1; }
  }
  id<MTLDepthStencilState> dss[2];
  for (int i = 0; i < 2; ++i) {
    MTLDepthStencilDescriptor* dd = [MTLDepthStencilDescriptor new];
    dd.depthCompareFunction = MTLCompareFunctionLessEqual; dd.depthWriteEnabled = i == 0;
    dss[i] = [dev newDepthStencilStateWithDescriptor:dd];
  }
  MTLResidencySetDescriptor* rsd = [MTLResidencySetDescriptor new]; rsd.initialCapacity = 1024;
  id<MTLResidencySet> res = [dev newResidencySetWithDescriptor:rsd error:&err];
  std::vector<id<MTLTexture>> tex;
  MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:64 height:64 mipmapped:NO];
  td.storageMode = MTLStorageModePrivate; td.usage = MTLTextureUsageShaderRead;
  for (int i = 0; i < kTex; ++i) { tex.push_back([dev newTextureWithDescriptor:td]); [res addAllocation:tex.back()]; }
  std::vector<MTLResourceID> texid; for (auto& x : tex) texid.push_back(x.gpuResourceID);
  std::vector<id<MTLSamplerState>> smp; std::vector<MTLResourceID> smpid;
  for (int i = 0; i < kSamp; ++i) {
    MTLSamplerDescriptor* sd = [MTLSamplerDescriptor new];
    sd.minFilter = (i & 1) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    sd.sAddressMode = (i & 2) ? MTLSamplerAddressModeRepeat : MTLSamplerAddressModeClampToEdge;
    sd.supportArgumentBuffers = YES;
    smp.push_back([dev newSamplerStateWithDescriptor:sd]); smpid.push_back(smp.back().gpuResourceID);
  }
  MTLTextureDescriptor* rtd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1280 height:720 mipmapped:NO];
  rtd.storageMode = MTLStorageModePrivate; rtd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  id<MTLTexture> rt[2]{[dev newTextureWithDescriptor:rtd], [dev newTextureWithDescriptor:rtd]};
  rtd.pixelFormat = MTLPixelFormatDepth32Float; rtd.usage = MTLTextureUsageRenderTarget;
  id<MTLTexture> ds = [dev newTextureWithDescriptor:rtd];
  id<MTLBuffer> buf = [dev newBufferWithLength:kVbBytes + (1 << 20) options:MTLResourceStorageModePrivate];
  const size_t arena_bytes = 4 << 20;  // per-frame uniform arena, 3 frames in flight
  id<MTLBuffer> arena[3];
  for (auto& a : arena) { a = [dev newBufferWithLength:arena_bytes options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined]; [res addAllocation:a]; }
  for (auto x : rt) [res addAllocation:x];
  [res addAllocation:ds]; [res addAllocation:buf];
  [res commit];
  [q addResidencySet:res];
  MTL4ArgumentTableDescriptor* atd = [MTL4ArgumentTableDescriptor new];
  atd.maxBufferBindCount = 17; atd.maxTextureBindCount = 4; atd.maxSamplerStateBindCount = 4;
  id<MTL4ArgumentTable> vt = [dev newArgumentTableWithDescriptor:atd error:&err];
  id<MTL4ArgumentTable> ft = [dev newArgumentTableWithDescriptor:atd error:&err];
  id<MTLSharedEvent> ev = [dev newSharedEvent];
  uint64_t ev_val = 0;
  const auto pat = make_pattern(draws);
  float vu[128]{}, fu[64]{};
  std::vector<double> t;
  const int per_pass = std::max(1, draws / passes);
  const uint64_t base = buf.gpuAddress;
  for (int f = 0; f < frames; ++f) {
    @autoreleasepool {
    const int slot = f % 3;
    if (f >= 3) [ev waitUntilSignaledValue:f - 2 timeoutMS:1000];
    const double t0 = now_ms();
    [alloc[slot] reset];
    uint8_t* ap = (uint8_t*)arena[slot].contents;
    const uint64_t abase = arena[slot].gpuAddress;
    size_t aoff = 0;
    int d = 0;
    for (int b = 0; b < 4; ++b) {
      id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
      [cb beginCommandBufferWithAllocator:alloc[slot]];
      const int end = draws * (b + 1) / 4;
      while (d < end) {
        MTL4RenderPassDescriptor* rp = [MTL4RenderPassDescriptor new];
        rp.colorAttachments[0].texture = rt[(d / per_pass) & 1];
        rp.colorAttachments[0].loadAction = MTLLoadActionLoad; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.depthAttachment.texture = ds; rp.depthAttachment.loadAction = MTLLoadActionLoad;
        rp.depthAttachment.storeAction = MTLStoreActionStore;
        id<MTL4RenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
        [e barrierAfterQueueStages:MTLStageFragment beforeStages:MTLStageFragment visibilityOptions:MTL4VisibilityOptionDevice];
        [e setArgumentTable:vt atStages:MTLRenderStageVertex];
        [e setArgumentTable:ft atStages:MTLRenderStageFragment];
        const int pend = std::min(end, d + per_pass);
        int last_pipe = -1, last_ds = -1;
        uint64_t shadow_vb[3]{~0ull, ~0ull, ~0ull};
        for (; d < pend; ++d) {
          const auto& p = pat[d];
          if (p.pipe != last_pipe) { [e setRenderPipelineState:pipes[p.pipe]]; last_pipe = p.pipe; }
          const int dsi = (p.pipe & 4) ? 1 : 0;
          if (dsi != last_ds) { [e setDepthStencilState:dss[dsi]]; last_ds = dsi; }
          [e setViewport:(MTLViewport){0, 0, 1280, 720, 0, 1}];
          [e setScissorRect:(MTLScissorRect){0, 0, 1280, 720}];
          for (int k = 0; k < 3; ++k) {
            const uint64_t a = base + p.vb_off[k];
            if (shadow_vb[k] != a) { [vt setAddress:a atIndex:14 + k]; shadow_vb[k] = a; }
          }
          for (int k = 0; k < 4; ++k) { [ft setTexture:texid[p.tex[k]] atIndex:k]; [ft setSamplerState:smpid[p.samp[k]] atIndex:k]; }
          fu[0] = (float)d; vu[0] = (float)d;
          std::memcpy(ap + aoff, fu, sizeof(fu)); [ft setAddress:abase + aoff atIndex:0]; aoff += 256;
          std::memcpy(ap + aoff, vu, sizeof(vu)); [vt setAddress:abase + aoff atIndex:0]; aoff += 512;
          [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt32
                       indexBuffer:base + p.ib_off indexBufferLength:24 instanceCount:1 baseVertex:0 baseInstance:0];
        }
        [e endEncoding];
      }
      [cb endCommandBuffer];
      [q commit:&cb count:1];
    }
    [q signalEvent:ev value:++ev_val];
    t.push_back(now_ms() - t0);
    }
  }
  [ev waitUntilSignaledValue:ev_val timeoutMS:5000];
  t.erase(t.begin(), t.begin() + std::min<size_t>(t.size() / 5, 30));
  report("metal4", t, draws);
  }
  return 0;
}

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "mtl4";
  const int frames = argc > 2 ? std::atoi(argv[2]) : 300;
  const int draws = argc > 3 ? std::atoi(argv[3]) : 380;
  const int passes = argc > 4 ? std::atoi(argv[4]) : 34;
  return mode == "sdl" ? run_sdl(frames, draws, passes) : run_mtl4(frames, draws, passes);
}
