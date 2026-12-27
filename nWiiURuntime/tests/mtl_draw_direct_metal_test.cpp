// macdirect NWIIU_MTL_DRAW_DIRECT: the Metal half (src/mtl_draw_direct_metal.cpp) on a real device, synthetic data.
// The test plays SDL_GPU's part by hand: SDL binds its own uniform buffer at index 0 of a stage whenever its "need"
// flag is set (after a pipeline bind or a push). With the ring owning the index those binds must be dropped, and
// the pixels must carry the ring's bytes. Compiled as Objective-C++ on Apple; exit 77 (skip) without a Metal device.
#include "runtime/mtl_draw_direct.h"

#include <cstdio>
#include <cstring>

#if defined(__APPLE__) && defined(__OBJC__)
#import <Metal/Metal.h>
#include <unistd.h>

namespace {
using namespace nwii::runtime::mtldd;

int g_fail = 0;
void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        g_fail = 1;
    }
}

struct Colour {
    float v[4];
};
Colour col(int r, int g, int b, int a) { return {{r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f}}; }

const char* kSource = R"(
#include <metal_stdlib>
using namespace metal;
struct U { float4 v; };
struct VOut { float4 pos [[position]]; float4 c; };
vertex VOut vs(uint vid [[vertex_id]], constant U& u [[buffer(0)]]) {
    float2 p = float2(float((vid << 1) & 2), float(vid & 2));
    VOut o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); o.c = u.v; return o;
}
fragment float4 fs(VOut in [[stage_in]], constant U& u [[buffer(0)]]) { return float4(in.c.x, in.c.y, u.v.z, u.v.w); }
)";

// SDL's draw: bind its uniform buffers where its need flag is set, then draw.
void sdl_draw(id<MTLRenderCommandEncoder> enc, id<MTLBuffer> sdl, bool need_vs, uint32_t vs_off, bool need_fs,
              uint32_t fs_off, int cell) {
    [enc setViewport:(MTLViewport){double(cell), 0, 1, 1, 0, 1}];
    [enc setScissorRect:(MTLScissorRect){NSUInteger(cell), 0, 1, 1}];
    if (need_vs) [enc setVertexBuffer:sdl offset:vs_off atIndex:0];
    if (need_fs) [enc setFragmentBuffer:sdl offset:fs_off atIndex:0];
    [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

int run() {
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (dev == nil) {
            std::puts("mtl_draw_direct_metal_test skipped (no Metal device)");
            return 77;
        }
        void* h = nullptr;
        uint8_t* cpu = nullptr;
        require(metal::install(), "install");
        require(metal::install(), "install twice");
        require(!metal::pass_begin(), "no encoder seen yet: pass_begin refuses");
        require(metal::bind(0, &h, 0) == BindOp::None, "bind outside a pass does nothing");

        NSError* err = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:@(kSource) options:nil error:&err];
        if (lib == nil) {
            std::fprintf(stderr, "library: %s\n", err.localizedDescription.UTF8String);
            return 1;
        }
        MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
        pd.vertexFunction = [lib newFunctionWithName:@"vs"];
        pd.fragmentFunction = [lib newFunctionWithName:@"fs"];
        pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
        id<MTLRenderPipelineState> pso = [dev newRenderPipelineStateWithDescriptor:pd error:&err];
        if (pso == nil) return 1;
        constexpr int kCells = 8;
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                      width:kCells
                                                                                     height:1
                                                                                  mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModeShared;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
        id<MTLCommandQueue> q = [dev newCommandQueue];

        // "SDL's" uniform buffer: two images at 0 and 256
        id<MTLBuffer> sdl = [dev newBufferWithLength:4096 options:MTLResourceStorageModeShared];
        const Colour sdl_vs = col(200, 201, 202, 203), sdl_fs = col(210, 211, 212, 213);
        std::memcpy(static_cast<uint8_t*>(sdl.contents), &sdl_vs, sizeof(Colour));
        std::memcpy(static_cast<uint8_t*>(sdl.contents) + 256, &sdl_fs, sizeof(Colour));

        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].texture = tex;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);

        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        require(metal::pass_begin(), "pass_begin takes the encoder the hook saw");
        require(!metal::pass_begin(), "the seen encoder is consumed once");
        // (the refused second pass_begin left no pass: take it again through a fresh encoder below)
        [enc endEncoding];
        enc = [cb renderCommandEncoderWithDescriptor:rp];
        require(metal::pass_begin(), "pass_begin on the second encoder");

        // the ring: segments exist once the device is known (the hook saw a command buffer)
        RingConfig cfg;
        cfg.seg_bytes = 1u << 20;
        Ring ring(cfg, [](uint32_t bytes, void*& handle, uint8_t*& c) { return metal::create_segment(bytes, handle, c); });
        const Colour a = col(10, 11, 12, 13), b = col(20, 21, 22, 23), c = col(30, 31, 32, 33);
        const Ref ra = ring.alloc(sizeof(Colour)), rb = ring.alloc(sizeof(Colour)), rc = ring.alloc(sizeof(Colour));
        require(ra.ok() && rb.ok() && rc.ok() && ra.seg == rb.seg && rb.offset == 64 && rc.offset == 128, "ring images");
        std::memcpy(ring.cpu(ra), &a, sizeof(a));
        std::memcpy(ring.cpu(rb), &b, sizeof(b));
        std::memcpy(ring.cpu(rc), &c, sizeof(c));
        const uint64_t serial = ring.batch();
        require(metal::attach_completion(serial), "completion attached to the pass's command buffer");
        require(metal::completed_serial() < serial, "not completed yet");

        [enc setRenderPipelineState:pso];
        (void)metal::take_dropped();
        // cell 0: direct A / B; SDL re-binds its buffers after the pipeline bind -> dropped
        require(metal::bind(0, ring.handle(ra), ra.offset) == BindOp::Full, "vs full bind");
        require(metal::bind(1, ring.handle(rb), rb.offset) == BindOp::Full, "fs full bind");
        sdl_draw(enc, sdl, true, 0, true, 256, 0);
        require(metal::take_dropped() == 2, "SDL's two uniform binds were dropped");
        // cell 1: vs moves to C by offset only; SDL binds nothing
        require(metal::bind(0, ring.handle(rc), rc.offset) == BindOp::Offset, "vs offset bind");
        require(metal::bind(1, ring.handle(rb), rb.offset) == BindOp::None, "fs unchanged");
        sdl_draw(enc, sdl, false, 0, false, 0, 1);
        // cell 2: a pipeline bind in between (SDL re-binds both) -> still the ring
        [enc setRenderPipelineState:pso];
        sdl_draw(enc, sdl, true, 0, true, 256, 2);
        require(metal::take_dropped() == 2, "dropped again after the pipeline bind");
        // cell 3: the vertex stage goes back to SDL (legacy draw pushes -> SDL binds its buffer)
        require(metal::release(0), "release vs");
        sdl_draw(enc, sdl, true, 0, false, 0, 3);
        require(metal::take_dropped() == 0, "SDL's vs bind went through");
        // cell 4: fs back to SDL too, at its second image; vs at SDL's second image
        require(metal::release(1), "release fs");
        sdl_draw(enc, sdl, true, 256, true, 0, 4);
        // cell 5: both direct again (full binds: SDL's buffer is at the index)
        require(metal::bind(0, ring.handle(ra), ra.offset) == BindOp::Full, "vs full bind after SDL's");
        require(metal::bind(1, ring.handle(rc), rc.offset) == BindOp::Full, "fs full bind after SDL's");
        sdl_draw(enc, sdl, false, 0, false, 0, 5);
        // index 1 is never ours: SDL's bind there passes with the ring owning index 0
        [enc setVertexBuffer:sdl offset:0 atIndex:1];
        require(metal::take_dropped() == 0, "other indices are not touched");
        metal::pass_end();
        // cell 6: after pass_end the hook is transparent for the same encoder
        sdl_draw(enc, sdl, true, 0, true, 256, 6);
        require(metal::take_dropped() == 0, "transparent after pass_end");
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        for (int i = 0; i < 200 && metal::completed_serial() < serial; ++i) usleep(5000);
        require(metal::completed_serial() == serial, "completion handler reported the serial");
        ring.end_batch(true);
        ring.completed(metal::completed_serial());
        require(ring.inflight() == 0, "ring sees the batch completed");

        uint8_t px[kCells * 4]{};
        [tex getBytes:px bytesPerRow:kCells * 4 fromRegion:MTLRegionMake2D(0, 0, kCells, 1) mipmapLevel:0];
        const uint8_t want[kCells][4] = {
            {10, 11, 22, 23},      // A (vs) + B (fs)
            {30, 31, 22, 23},      // C + B
            {30, 31, 22, 23},      // unchanged across the pipeline bind
            {200, 201, 22, 23},    // SDL vs + ring B
            {210, 211, 202, 203},  // SDL second image (vs) + SDL first image (fs)
            {10, 11, 32, 33},      // A + C
            {200, 201, 212, 213},  // plain SDL after pass_end
            {0, 0, 0, 0},
        };
        for (int i = 0; i < kCells; ++i) {
            if (std::memcmp(px + i * 4, want[i], 4) != 0) {
                std::fprintf(stderr, "FAIL: cell %d = %u %u %u %u, want %u %u %u %u\n", i, px[i * 4], px[i * 4 + 1],
                             px[i * 4 + 2], px[i * 4 + 3], want[i][0], want[i][1], want[i][2], want[i][3]);
                g_fail = 1;
            }
        }

        // a thread / pass that never calls pass_begin is untouched
        cb = [q commandBuffer];
        enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:pso];
        sdl_draw(enc, sdl, true, 0, true, 256, 0);
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        [tex getBytes:px bytesPerRow:kCells * 4 fromRegion:MTLRegionMake2D(0, 0, kCells, 1) mipmapLevel:0];
        const uint8_t plain[4] = {200, 201, 212, 213};
        require(std::memcmp(px, plain, 4) == 0, "a pass without pass_begin renders SDL's bytes");
        require(metal::take_dropped() == 0, "nothing dropped without pass_begin");
    }
    if (g_fail == 0) std::puts("mtl_draw_direct_metal_test ok");
    return g_fail;
}
}  // namespace

int main() { return run(); }
#else
int main() {
    std::puts("mtl_draw_direct_metal_test skipped (not Apple)");
    return 77;
}
#endif
