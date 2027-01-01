// The Metal backend, chosen with WII_RECOMP_RENDERER=metal. Like the Vulkan backend its
// pictures count rows from the top, as the game does, and shaders see OpenGL's clip space
// with depth from 0 (gx_metal_shader.c); Metal's own clip space already has up positive,
// so no viewport is turned over. Shader text goes GLSL to SPIR-V to MSL.
//
// The picture is drawn in one render pass for as long as nothing has to read it: copies,
// reads back and the copy to the window end the pass, and the next draw opens another that
// loads what the last stored. Each frame's vertices and constants go into memory of its
// own, FRAMES of them taking turns, so the game runs ahead of the card without waiting.
#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

#include "debug.h"
#include "gx_backend.h"
#include "gx_metal_shader.h"
#include "gx_shot.h"
#include "window_title.h"

#define EFB_PIXEL_WIDTH (EFB_WIDTH * EFB_SCALE)
#define EFB_PIXEL_HEIGHT (EFB_HEIGHT * EFB_SCALE)

enum {
  FRAMES = 3, TEXT_BYTES = 64 * 1024, MOST_STAGES = 16384, MOST_SHADERS = 16384, MOST_PIPELINES = 32768, PIPELINE_SLOTS = 65536,
  MOST_SAMPLERS = 4096, SAMPLER_SLOTS = 8192, LEVEL_STEPS = 16, READ_SLOTS = 8, CONSTANT_ALIGNMENT = 256,
  VERTEX_RING_BYTES = 32 << 20, CONSTANT_RING_BYTES = 16 << 20, INDEX_RING_BYTES = 4 << 20,
  VERTICES_PER_QUAD = 4, INDICES_PER_QUAD = 6, QUADS = MAX_VERTICES / VERTICES_PER_QUAD,
};

// Metal's picture sink, as the Vulkan backend's vk_picture_sink: for recomp/tools/replay.
typedef void (*GxMetalPictureSink)(const uint8_t *rgba, int width, int height);
GxMetalPictureSink gx_metal_picture_sink;

struct GxTexture {
  id<MTLTexture> texture;  // As stored.
  id<MTLTexture> view;     // As sampled: with a copy's channels.
  int width, height, depth, written;
  GxChannels channels;
};

typedef struct {
  id<MTLBuffer> buffer;
  uint8_t *base;
  size_t used, size;
} Ring;

static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static CAMetalLayer *layer;
static id<MTLTexture> efb_color, efb_depth;
static id<MTLCommandBuffer> commands;
static id<MTLRenderCommandEncoder> encoder;
static dispatch_semaphore_t frames_free;
static int frame_index, efb_blank = 1;
static Ring vertex_rings[FRAMES], constant_rings[FRAMES], index_rings[FRAMES];
static id<MTLBuffer> quad_indices;
static MTLVertexDescriptor *vertex_descriptor;
static size_t vertex_bytes;
static size_t vertices_at;  // Where the vertices of the draw at hand are, in this frame's ring.
static id<MTLBuffer> vertices_buffer;
static int draw_reuse, draw_ready;
static id<MTLBuffer> bounding_box;  // Four ints that shaders with the bounding box on widen.

// Stages and shaders, numbered from 1.
static id<MTLFunction> stage_functions[MOST_STAGES];
static uint64_t stage_hashes[MOST_STAGES];
static int stage_count;
static struct { int vertex, fragment; } shaders[MOST_SHADERS];
static int shader_count;

// Pipelines, found by a 64-bit key of shader and blending.
static id<MTLRenderPipelineState> pipelines[MOST_PIPELINES];
static int pipeline_count;
static struct { uint64_t key; int index; } pipeline_slots[PIPELINE_SLOTS];

static id<MTLDepthStencilState> depth_states[2][8][2];
static id<MTLSamplerState> samplers[MOST_SAMPLERS];
static struct { uint64_t key; int index; } sampler_slots[SAMPLER_SLOTS];
static int sampler_count;

// Our own pipelines: clears by color and alpha writes, copies by target format.
static id<MTLRenderPipelineState> clear_pipelines[4], copy_color_pipelines[3], copy_depth_pipelines[3], copy_filtered_pipeline;
static id<MTLRenderPipelineState> peek_pipelines[2];
static int filter_top, filter_bottom;
static uint8_t copy_weights[3] = {0, 64, 0};  // The vertical filter for color copies (copy_filter).
static id<MTLSamplerState> nearest_clamp, linear_clamp;
enum { TARGET_RGBA8, TARGET_R32F, TARGET_BGRA8 };

// What the game set, waiting for the next draw.
static GxShader shader_in_use;
static GxRenderState state_in_use;
static MTLViewport viewport_wanted;
static MTLScissorRect scissor_wanted;
static struct { GxTexture *texture; GxSampling sampling; } bindings[MAX_TEXTURE_MAPS];
static GxTexture *blank_texture;
static uint8_t blocks[GX_CONSTANT_BLOCKS][GX_CONSTANT_BYTES];
static uint32_t block_bytes[GX_CONSTANT_BLOCKS];
static unsigned blocks_waiting;

// What the open encoder has, so nothing is set twice.
static struct {
  id<MTLRenderPipelineState> pipeline;
  id<MTLDepthStencilState> depth;
  int cull;
  MTLViewport viewport;
  MTLScissorRect scissor;
  id<MTLTexture> textures[MAX_TEXTURE_MAPS];
  id<MTLSamplerState> samplers[MAX_TEXTURE_MAPS];
  id<MTLBuffer> vertices, constants;
  int vertices_bound, constants_bound[GX_CONSTANT_BLOCKS];
} set;

static unsigned live_stages, live_pipelines;

static void stop(const char *what, NSError *error) {
  fprintf(stderr, "stop: metal: %s%s%s\n", what, error ? ": " : "", error ? error.localizedDescription.UTF8String : "");
  exit(10);
}

// ---- Window ----

static void window_prepare(void) { glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); }

static void make_device(void) {
  if (device) return;
  device = MTLCreateSystemDefaultDevice();
  if (!device) stop("no Metal device", nil);
  queue = [device newCommandQueueWithMaxCommandBufferCount:64];
}

static void window_ready(struct GLFWwindow *window) {
  make_device();
  if (!window) return;  // A tool with no window: pictures go to gx_metal_picture_sink.
  NSWindow *cocoa = glfwGetCocoaWindow(window);
  layer = [CAMetalLayer layer];
  layer.device = device;
  layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
  layer.framebufferOnly = YES;
  layer.maximumDrawableCount = 3;
  // Plain 8-bit output with no color matching, as the Vulkan and OpenGL backends show it.
  layer.colorspace = nil;
  const char *present = getenv("WII_RECOMP_PRESENT");
  layer.displaySyncEnabled = !(present && (!strcmp(present, "immediate") || !strcmp(present, "mailbox")));
  cocoa.contentView.layer = layer;
  cocoa.contentView.wantsLayer = YES;
  fprintf(stderr, "metal: %s, pictures shown %s\n", device.name.UTF8String, layer.displaySyncEnabled ? "at the display's refresh" : "at once");
}

// ---- Memory ----

static Ring make_ring(size_t size) {
  Ring ring = {[device newBufferWithLength:size options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined], 0, 0, size};
  ring.base = ring.buffer.contents;
  return ring;
}

// Space in this frame's ring. A full ring gives way to a larger one: what used the old one
// keeps it alive until the card is done (command buffers hold what they use).
static size_t ring_take(Ring *ring, size_t bytes, size_t alignment) {
  size_t at = (ring->used + alignment - 1) & ~(alignment - 1);
  if (at + bytes > ring->size) {
    size_t size = ring->size * 2;
    while (size < bytes) size *= 2;
    *ring = make_ring(size);
    at = 0;
    if (ring == &constant_rings[frame_index]) memset(set.constants_bound, 0, sizeof set.constants_bound), set.constants = nil;
  }
  ring->used = at + bytes;
  return at;
}

// ---- Passes ----

static void forget_set(void) {
  set.pipeline = nil;
  set.depth = nil;
  set.cull = -1;
  set.viewport.width = -1;
  set.scissor.width = 0;
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) set.textures[i] = nil, set.samplers[i] = nil;
  set.vertices = nil;
  set.vertices_bound = 0;
  set.constants = nil;
  memset(set.constants_bound, 0, sizeof set.constants_bound);
  for (int i = 0; i < GX_CONSTANT_BLOCKS; i++) if (block_bytes[i]) blocks_waiting |= 1u << i;
}

static void end_pass(void) {
  draw_ready = 0;
  if (!encoder) return;
  [encoder endEncoding];
  encoder = nil;
}

static void begin_pass(void) {
  if (encoder) return;
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = efb_color;
  pass.colorAttachments[0].loadAction = efb_blank ? MTLLoadActionClear : MTLLoadActionLoad;
  pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  pass.depthAttachment.texture = efb_depth;
  pass.depthAttachment.loadAction = efb_blank ? MTLLoadActionClear : MTLLoadActionLoad;
  pass.depthAttachment.clearDepth = 0;
  pass.depthAttachment.storeAction = MTLStoreActionStore;
  efb_blank = 0;
  encoder = [commands renderCommandEncoderWithDescriptor:pass];
  [encoder setFrontFacingWinding:MTLWindingCounterClockwise];
  [encoder setFragmentBuffer:bounding_box offset:0 atIndex:GX_METAL_BOUNDING_BOX];
  forget_set();
}

static void new_commands(void) { commands = [queue commandBuffer]; }

// Sends everything so far and goes on in a new command buffer, in the same frame.
static void send_now(void) {
  end_pass();
  [commands commit];
  new_commands();
}

static void begin_frame(void) {
  dispatch_semaphore_wait(frames_free, DISPATCH_TIME_FOREVER);
  vertex_rings[frame_index].used = constant_rings[frame_index].used = index_rings[frame_index].used = 0;
  new_commands();
}

static void end_frame(void) {
  end_pass();
  dispatch_semaphore_t done = frames_free;
  [commands addCompletedHandler:^(id<MTLCommandBuffer> finished) {
    (void)finished;
    dispatch_semaphore_signal(done);
  }];
  [commands commit];
  frame_index = (frame_index + 1) % FRAMES;
  begin_frame();
}

// ---- Our own shaders ----

static const char own_source[] =
  "#include <metal_stdlib>\n"
  "using namespace metal;\n"
  "struct Clear { float4 color; float depth; };\n"
  "vertex float4 clear_vertex(uint id [[vertex_id]], constant Clear& v [[buffer(0)]]) {\n"
  "  float2 corner = float2((id << 1) & 2, id & 2);\n"
  "  return float4(corner * 2.0 - 1.0, v.depth, 1.0);\n"
  "}\n"
  "fragment float4 clear_fragment(constant Clear& v [[buffer(0)]]) { return v.color; }\n"
  "struct Copy { float4 source; };\n"
  "struct Corner { float4 position [[position]]; float2 uv; };\n"
  "vertex Corner copy_vertex(uint id [[vertex_id]], constant Copy& v [[buffer(0)]]) {\n"
  "  float2 corner = float2(id & 1, (id >> 1) & 1);\n"
  "  Corner out;\n"
  "  out.position = float4(corner.x * 2.0 - 1.0, 1.0 - corner.y * 2.0, 0.0, 1.0);\n"
  "  out.uv = mix(v.source.xy, v.source.zw, corner);\n"
  "  return out;\n"
  "}\n"
  "fragment float4 copy_color(Corner in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }\n"
  // The copy filter: rows above, own and below, weighted in 64ths on 8-bit values and
  // rounded down, as the chip does it (gx_encode.c's gx_copy_texel); alpha unfiltered.
  "struct Filter { float4 weights; float4 limits; };\n"
  "fragment float4 copy_filtered(Corner in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant Filter& f [[buffer(0)]]) {\n"
  "  float2 row = float2(0.0, f.weights.w);\n"
  "  float4 own = t.sample(s, in.uv);\n"
  "  float3 above = round(t.sample(s, float2(in.uv.x, max(f.limits.x, in.uv.y - row.y))).rgb * 255.0), below = round(t.sample(s, float2(in.uv.x, min(f.limits.y, in.uv.y + row.y))).rgb * 255.0);\n"
  "  float3 sum = floor((above * f.weights.x + round(own.rgb * 255.0) * f.weights.y + below * f.weights.z) / 64.0);\n"
  "  return float4(min(fmod(sum, 512.0), 255.0) / 255.0, own.a);\n"
  "}\n"
  "fragment float4 copy_depth(Corner in [[stage_in]], depth2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n"
  "  float d = t.sample(s, in.uv);\n"
  "  return float4(d, d, d, 1.0);\n"
  "}\n"
  // A global integer location keeps a peek identical whether read alone, in a
  // block or in the whole EFB. Interpolated UVs can choose different neighbours
  // at a nearest-sampling tie when the read rectangle changes size.
  "struct Peek { uint2 origin; uint numerator; uint denominator; };\n"
  "uint2 peek_pixel(float2 position, constant Peek& p) { return ((p.origin + uint2(position)) * 2u + 1u) * p.numerator / (p.denominator * 2u); }\n"
  "fragment float4 peek_color(Corner in [[stage_in]], texture2d<float, access::read> t [[texture(0)]], constant Peek& p [[buffer(0)]]) { return t.read(peek_pixel(in.position.xy, p)); }\n"
  "fragment float4 peek_depth(Corner in [[stage_in]], depth2d<float, access::read> t [[texture(0)]], constant Peek& p [[buffer(0)]]) { float z = t.read(peek_pixel(in.position.xy, p)); return float4(z,z,z,1.0); }\n";

static id<MTLRenderPipelineState> own_pipeline(id<MTLLibrary> library, NSString *vertex, NSString *fragment, MTLPixelFormat color, MTLPixelFormat depth,
                                               MTLColorWriteMask mask) {
  MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
  d.vertexFunction = [library newFunctionWithName:vertex];
  d.fragmentFunction = [library newFunctionWithName:fragment];
  d.colorAttachments[0].pixelFormat = color;
  d.colorAttachments[0].writeMask = mask;
  d.depthAttachmentPixelFormat = depth;
  NSError *error = nil;
  id<MTLRenderPipelineState> made = [device newRenderPipelineStateWithDescriptor:d error:&error];
  if (!made) stop("building one of its own pipelines", error);
  return made;
}

static void make_own_pipelines(void) {
  NSError *error = nil;
  id<MTLLibrary> library = [device newLibraryWithSource:@(own_source) options:nil error:&error];
  if (!library) stop("compiling its own shaders", error);
  for (int i = 0; i < 4; i++) {
    MTLColorWriteMask mask = (i & 1 ? MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue : 0) | (i & 2 ? MTLColorWriteMaskAlpha : 0);
    clear_pipelines[i] = own_pipeline(library, @"clear_vertex", @"clear_fragment", MTLPixelFormatRGBA8Unorm, MTLPixelFormatDepth32Float, mask);
  }
  const MTLPixelFormat formats[3] = {MTLPixelFormatRGBA8Unorm, MTLPixelFormatR32Float, MTLPixelFormatBGRA8Unorm};
  for (int i = 0; i < 3; i++) {
    copy_color_pipelines[i] = own_pipeline(library, @"copy_vertex", @"copy_color", formats[i], MTLPixelFormatInvalid, MTLColorWriteMaskAll);
    copy_depth_pipelines[i] = own_pipeline(library, @"copy_vertex", @"copy_depth", formats[i], MTLPixelFormatInvalid, MTLColorWriteMaskAll);
  }
  copy_filtered_pipeline = own_pipeline(library, @"copy_vertex", @"copy_filtered", MTLPixelFormatRGBA8Unorm, MTLPixelFormatInvalid, MTLColorWriteMaskAll);
  peek_pipelines[0] = own_pipeline(library, @"copy_vertex", @"peek_color", MTLPixelFormatRGBA8Unorm, MTLPixelFormatInvalid, MTLColorWriteMaskAll);
  peek_pipelines[1] = own_pipeline(library, @"copy_vertex", @"peek_depth", MTLPixelFormatR32Float, MTLPixelFormatInvalid, MTLColorWriteMaskAll);
  MTLSamplerDescriptor *s = [MTLSamplerDescriptor new];
  s.sAddressMode = s.tAddressMode = MTLSamplerAddressModeClampToEdge;
  nearest_clamp = [device newSamplerStateWithDescriptor:s];
  s.minFilter = s.magFilter = MTLSamplerMinMagFilterLinear;
  linear_clamp = [device newSamplerStateWithDescriptor:s];
}

// ---- Start ----

static void upload_pixels(GxTexture *texture, uint32_t width, uint32_t height, uint32_t levels, const uint8_t *rgba);
static GxTexture *texture_create(void) { return (GxTexture *)calloc(1, sizeof(GxTexture)); }
static void msl_cache_open(void);

static void start(const GxAttribute *attributes, int attribute_count, size_t bytes) {
  make_device();
  draw_reuse = getenv("WII_RECOMP_METAL_DRAW_REUSE") != 0 && getenv("WII_RECOMP_NO_METAL_DRAW_REUSE") == 0;
  vertex_bytes = bytes;
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:EFB_PIXEL_WIDTH height:EFB_PIXEL_HEIGHT mipmapped:NO];
  d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  d.storageMode = MTLStorageModePrivate;
  efb_color = [device newTextureWithDescriptor:d];
  d.pixelFormat = MTLPixelFormatDepth32Float;
  efb_depth = [device newTextureWithDescriptor:d];

  vertex_descriptor = [MTLVertexDescriptor vertexDescriptor];
  static const MTLVertexFormat floats[] = {[1] = MTLVertexFormatFloat, [2] = MTLVertexFormatFloat2, [3] = MTLVertexFormatFloat3, [4] = MTLVertexFormatFloat4};
  static const MTLVertexFormat bytes_formats[] = {[1] = MTLVertexFormatUChar, [2] = MTLVertexFormatUChar2, [4] = MTLVertexFormatUChar4};
  for (int i = 0; i < attribute_count; i++) {
    MTLVertexAttributeDescriptor *a = vertex_descriptor.attributes[attributes[i].location];
    a.format = attributes[i].kind == GX_ATTRIBUTE_BYTE ? bytes_formats[attributes[i].components] : floats[attributes[i].components];
    a.offset = attributes[i].offset;
    a.bufferIndex = GX_METAL_VERTICES;
  }
  vertex_descriptor.layouts[GX_METAL_VERTICES].stride = bytes;

  static uint16_t indices[QUADS * INDICES_PER_QUAD];
  for (int quad = 0; quad < QUADS; quad++) {
    static const int corners[INDICES_PER_QUAD] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < INDICES_PER_QUAD; i++) indices[quad * INDICES_PER_QUAD + i] = (uint16_t)(quad * VERTICES_PER_QUAD + corners[i]);
  }
  quad_indices = [device newBufferWithBytes:indices length:sizeof indices options:MTLResourceStorageModeShared];
  for (int i = 0; i < FRAMES; i++) {
    vertex_rings[i] = make_ring(VERTEX_RING_BYTES);
    constant_rings[i] = make_ring(CONSTANT_RING_BYTES);
    index_rings[i] = make_ring(INDEX_RING_BYTES);
  }
  for (int write = 0; write < 2; write++) {
    for (int test = 0; test < 8; test++) {
      for (int on = 0; on < 2; on++) {
        MTLDepthStencilDescriptor *s = [MTLDepthStencilDescriptor new];
        static const MTLCompareFunction tests[8] = {MTLCompareFunctionNever, MTLCompareFunctionLess, MTLCompareFunctionEqual, MTLCompareFunctionLessEqual,
                                                    MTLCompareFunctionGreater, MTLCompareFunctionNotEqual, MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways};
        s.depthCompareFunction = on ? tests[test] : MTLCompareFunctionAlways;
        s.depthWriteEnabled = on && write;  // Depth is only written while testing is on.
        depth_states[write][test][on] = [device newDepthStencilStateWithDescriptor:s];
      }
    }
  }
  make_own_pipelines();
  msl_cache_open();
  bounding_box = [device newBufferWithLength:4 * sizeof(int32_t) options:MTLResourceStorageModeShared];
  frames_free = dispatch_semaphore_create(FRAMES);
  viewport_wanted = (MTLViewport){0, 0, EFB_PIXEL_WIDTH, EFB_PIXEL_HEIGHT, 0, 1};
  scissor_wanted = (MTLScissorRect){0, 0, EFB_PIXEL_WIDTH, EFB_PIXEL_HEIGHT};
  begin_frame();
  static const uint8_t black[4] = {0, 0, 0, 255};  // What OpenGL samples from an empty texture.
  blank_texture = texture_create();
  upload_pixels(blank_texture, 1, 1, 1, black);
  fprintf(stderr, "metal: picture %dx%d\n", EFB_PIXEL_WIDTH, EFB_PIXEL_HEIGHT);
}

// ---- Shaders ----

static int stage_find(uint64_t hash) {
  for (int i = stage_count; i > 0; i--) if (stage_hashes[i] == hash) return i;
  return 0;
}

// The MSL made from each stage's text, kept in WII_RECOMP_SHADER_CACHE as metal-msl.bin
// (a header naming the build that made it, then records: hash, length, text), so a later run
// skips GLSL to SPIR-V to MSL. Another build's file is dropped whole, as its translator may
// write other MSL for the same text: everything is made again at the start. Metal keeps its
// own cache of what it compiles from MSL.
enum { MSL_SLOTS = 1 << 15 };
static struct { uint64_t hash; char *msl; } msl_slots[MSL_SLOTS];
static FILE *msl_file;
static pthread_mutex_t msl_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t msl_slot(uint64_t hash) {
  uint32_t slot = (uint32_t)(hash * 0x9e3779b97f4a7c15ull >> 40) & (MSL_SLOTS - 1);
  while (msl_slots[slot].hash && msl_slots[slot].hash != hash) slot = (slot + 1) & (MSL_SLOTS - 1);
  return slot;
}

// "WMSL" and the running binary's LC_UUID, which every new link changes.
typedef struct { char magic[4]; uint8_t uuid[16]; } MslHeader;

static MslHeader msl_header(void) {
  MslHeader header = {{'W', 'M', 'S', 'L'}, {0}};
  Dl_info info;
  if (!dladdr((const void *)&msl_slots, &info)) return header;
  const struct mach_header_64 *image = info.dli_fbase;
  const struct load_command *command = (const void *)(image + 1);
  for (uint32_t i = 0; i < image->ncmds; i++) {
    if (command->cmd == LC_UUID) memcpy(header.uuid, ((const struct uuid_command *)command)->uuid, sizeof header.uuid);
    command = (const void *)((const char *)command + command->cmdsize);
  }
  return header;
}

static void msl_cache_open(void) {
  const char *folder = getenv("WII_RECOMP_SHADER_CACHE"), *off = getenv("WII_RECOMP_NO_SHADER_CACHE");
  if (!folder || !*folder || (off && *off && strcmp(off, "0"))) return;
  mkdir(folder, 0755);
  char path[4096];
  snprintf(path, sizeof path, "%s/metal-msl.bin", folder);
  FILE *in = fopen(path, "rb");
  int loaded = 0, ours = 0;
  MslHeader own = msl_header(), there;
  if (in && fread(&there, sizeof there, 1, in) == 1) ours = !memcmp(&there, &own, sizeof own);
  if (in && !ours) {
    fprintf(stderr, "shader cache: from another build, made again\n");
    fclose(in);
    in = 0;
  }
  if (in) {
    uint64_t hash;
    uint32_t bytes;
    while (fread(&hash, sizeof hash, 1, in) == 1 && fread(&bytes, sizeof bytes, 1, in) == 1 && bytes < (1u << 22) && loaded < MSL_SLOTS / 2) {
      char *msl = malloc(bytes + 1);
      if (fread(msl, 1, bytes, in) != bytes) { free(msl); break; }
      msl[bytes] = 0;
      uint32_t slot = msl_slot(hash);
      if (msl_slots[slot].hash) { free(msl); continue; }
      msl_slots[slot].hash = hash, msl_slots[slot].msl = msl;
      loaded++;
    }
    fclose(in);
  }
  msl_file = fopen(path, ours ? "ab" : "wb");
  if (msl_file && !ours) fwrite(&own, sizeof own, 1, msl_file), fflush(msl_file);
  if (loaded) fprintf(stderr, "shader cache: %d metal stages kept from earlier runs\n", loaded);
}

// The MSL for a stage's full text, from the cache or made now. The caller frees it.
static char *msl_for(int kind, const char *source, size_t bytes, uint64_t hash, char *error, size_t error_size) {
  pthread_mutex_lock(&msl_lock);
  uint32_t slot = msl_slot(hash);
  char *kept = msl_slots[slot].hash ? strdup(msl_slots[slot].msl) : 0;
  pthread_mutex_unlock(&msl_lock);
  if (kept) return kept;
  char *msl = gx_metal_translate(kind, source, bytes, 0, error, error_size);
  if (!msl) return 0;
  pthread_mutex_lock(&msl_lock);
  slot = msl_slot(hash);
  if (!msl_slots[slot].hash && msl_file) {
    uint32_t length = (uint32_t)strlen(msl);
    msl_slots[slot].hash = hash, msl_slots[slot].msl = strdup(msl);
    fwrite(&hash, sizeof hash, 1, msl_file);
    fwrite(&length, sizeof length, 1, msl_file);
    fwrite(msl, 1, length, msl_file);
    fflush(msl_file);
  }
  pthread_mutex_unlock(&msl_lock);
  return msl;
}

// MSL to a function, or nil with the reason printed.
static id<MTLFunction> function_from(const char *msl) {
  NSError *error = nil;
  MTLCompileOptions *options = [MTLCompileOptions new];
  options.fastMathEnabled = NO;  // The game's arithmetic, as the other backends do it.
  id<MTLLibrary> library = [device newLibraryWithSource:@(msl) options:options error:&error];
  if (!library) {
    fprintf(stderr, "shader: metal: %s\n%s\n", error.localizedDescription.UTF8String, msl);
    return nil;
  }
  return [library newFunctionWithName:@"main0"];
}

static int stage_keep(uint64_t hash, id<MTLFunction> function) {
  if (stage_count + 1 >= MOST_STAGES) stop("too many shader stages", nil);
  stage_count++;
  stage_functions[stage_count] = function;
  stage_hashes[stage_count] = hash;
  return stage_count;
}

static GxStage stage_compile(int kind, const char *text) {
  static char source[TEXT_BYTES];
  size_t bytes = gx_metal_full_text(source, sizeof source, text);
  uint64_t hash = gx_metal_text_hash(kind, source, bytes);
  int found = stage_find(hash);
  if (found) return (GxStage)found;
  // Anything built here wasn't known at the start: a compile in the middle of play.
  fprintf(stderr, "metal: live compile: stage %u (%s)\n", ++live_stages, kind == GX_STAGE_VERTEX ? "vertex" : "fragment");
  char error[4096];
  char *msl = msl_for(kind, source, bytes, hash, error, sizeof error);
  if (!msl) { fprintf(stderr, "shader: %s\n%s\n", error, source); exit(9); }
  id<MTLFunction> function = function_from(msl);
  free(msl);
  if (!function) exit(9);
  return (GxStage)stage_keep(hash, function);
}

// Many at once, side by side: everything a title drew with last time.
static void stages_prepare(int count, const int *kinds, const char *const *texts) {
  char **sources = calloc((size_t)count, sizeof *sources);
  size_t *lengths = calloc((size_t)count, sizeof *lengths);
  uint64_t *hashes = calloc((size_t)count, sizeof *hashes);
  __strong id<MTLFunction> *made = (__strong id<MTLFunction> *)calloc((size_t)count, sizeof(id));
  for (int i = 0; i < count; i++) {
    sources[i] = malloc(TEXT_BYTES);
    lengths[i] = gx_metal_full_text(sources[i], TEXT_BYTES, texts[i]);
    hashes[i] = gx_metal_text_hash(kinds[i], sources[i], lengths[i]);
  }
  dispatch_apply((size_t)count, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t i) {
    if (stage_find(hashes[i])) return;
    for (size_t j = 0; j < i; j++) if (hashes[j] == hashes[i]) return;  // Recipes that share a stage: once.
    char error[1024];
    char *msl = msl_for(kinds[i], sources[i], lengths[i], hashes[i], error, sizeof error);
    if (!msl) return;
    made[i] = function_from(msl);
    free(msl);
  });
  for (int i = 0; i < count; i++) {
    if (made[i] && !stage_find(hashes[i])) stage_keep(hashes[i], made[i]);
    made[i] = nil;
    free(sources[i]);
  }
  free(made);
  free(sources);
  free(lengths);
  free(hashes);
}

static GxShader shader_link(GxStage vertex, GxStage fragment) {
  for (int i = shader_count; i > 0; i--) if (shaders[i].vertex == (int)vertex && shaders[i].fragment == (int)fragment) return (GxShader)i;
  if (shader_count + 1 >= MOST_SHADERS) stop("too many shaders", nil);
  shader_count++;
  shaders[shader_count].vertex = (int)vertex;
  shaders[shader_count].fragment = (int)fragment;
  return (GxShader)shader_count;
}

static void shader_use(GxShader shader) { if (shader != shader_in_use) draw_ready = 0; shader_in_use = shader; }

// ---- Pipelines ----

static uint64_t pipeline_key(GxShader shader, const GxRenderState *s) {
  uint64_t key = shader;
  key = key << 1 | s->blend_on;
  if (s->blend_on) {
    key = key << 1 | s->blend_subtract;
    key = key << 1 | s->blend_subtract_alpha;
    key = key << 4 | s->blend_source;
    key = key << 4 | s->blend_target;
    key = key << 4 | s->blend_source_alpha;
    key = key << 4 | s->blend_target_alpha;
  } else {
    key <<= 18;
  }
  key = key << 1 | s->color_write;
  key = key << 1 | s->alpha_write;
  return key;
}

static uint32_t pipeline_slot(uint64_t key) {
  uint32_t slot = (uint32_t)((key * 0x9e3779b97f4a7c15ull) >> 40) & (PIPELINE_SLOTS - 1);
  while (pipeline_slots[slot].key && pipeline_slots[slot].key != key) slot = (slot + 1) & (PIPELINE_SLOTS - 1);
  return slot;
}

static MTLBlendFactor factor(int which) {
  static const MTLBlendFactor factors[] = {
    [GX_FACTOR_ZERO] = MTLBlendFactorZero, [GX_FACTOR_ONE] = MTLBlendFactorOne, [GX_FACTOR_SOURCE_COLOR] = MTLBlendFactorSourceColor,
    [GX_FACTOR_INVERSE_SOURCE_COLOR] = MTLBlendFactorOneMinusSourceColor, [GX_FACTOR_TARGET_COLOR] = MTLBlendFactorDestinationColor,
    [GX_FACTOR_INVERSE_TARGET_COLOR] = MTLBlendFactorOneMinusDestinationColor, [GX_FACTOR_SOURCE_ALPHA] = MTLBlendFactorSourceAlpha,
    [GX_FACTOR_INVERSE_SOURCE_ALPHA] = MTLBlendFactorOneMinusSourceAlpha, [GX_FACTOR_TARGET_ALPHA] = MTLBlendFactorDestinationAlpha,
    [GX_FACTOR_INVERSE_TARGET_ALPHA] = MTLBlendFactorOneMinusDestinationAlpha, [GX_FACTOR_SOURCE1_ALPHA] = MTLBlendFactorSource1Alpha,
    [GX_FACTOR_INVERSE_SOURCE1_ALPHA] = MTLBlendFactorOneMinusSource1Alpha,
  };
  return factors[which];
}

static MTLRenderPipelineDescriptor *pipeline_descriptor(GxShader shader, const GxRenderState *s) {
  MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
  d.vertexFunction = stage_functions[shaders[shader].vertex];
  d.fragmentFunction = stage_functions[shaders[shader].fragment];
  d.vertexDescriptor = vertex_descriptor;
  d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
  MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
  c.pixelFormat = MTLPixelFormatRGBA8Unorm;
  c.writeMask = (s->color_write ? MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue : 0) | (s->alpha_write ? MTLColorWriteMaskAlpha : 0);
  c.blendingEnabled = s->blend_on;
  if (s->blend_on) {
    c.rgbBlendOperation = s->blend_subtract ? MTLBlendOperationReverseSubtract : MTLBlendOperationAdd;
    c.alphaBlendOperation = s->blend_subtract_alpha ? MTLBlendOperationReverseSubtract : MTLBlendOperationAdd;
    c.sourceRGBBlendFactor = factor(s->blend_source);
    c.destinationRGBBlendFactor = factor(s->blend_target);
    c.sourceAlphaBlendFactor = factor(s->blend_source_alpha);
    c.destinationAlphaBlendFactor = factor(s->blend_target_alpha);
  }
  return d;
}

static void pipeline_store(uint64_t key, id<MTLRenderPipelineState> made) {
  if (pipeline_count + 1 >= MOST_PIPELINES) stop("too many pipelines", nil);
  uint32_t slot = pipeline_slot(key);
  if (pipeline_slots[slot].key) return;
  pipelines[++pipeline_count] = made;
  pipeline_slots[slot].key = key;
  pipeline_slots[slot].index = pipeline_count;
}

static id<MTLRenderPipelineState> pipeline_find(GxShader shader, const GxRenderState *s) {
  if (!shader) return nil;
  uint64_t key = pipeline_key(shader, s);
  uint32_t slot = pipeline_slot(key);
  if (pipeline_slots[slot].key) return pipelines[pipeline_slots[slot].index];
  NSError *error = nil;
  id<MTLRenderPipelineState> made = [device newRenderPipelineStateWithDescriptor:pipeline_descriptor(shader, s) error:&error];
  if (!made) {
    fprintf(stderr, "shader: metal: a pipeline failed: %s\n", error.localizedDescription.UTF8String);
    return nil;
  }
  pipeline_store(key, made);
  fprintf(stderr, "metal: live compile: pipeline %u\n", ++live_pipelines);
  gx_recipe_note(shader, s);
  return made;
}

static void pipeline_prepare(GxShader shader, const GxRenderState *state) { pipeline_find(shader, state); }

static void pipelines_prepare(int count, const GxShader *list, const GxRenderState *states) {
  __strong id<MTLRenderPipelineState> *made = (__strong id<MTLRenderPipelineState> *)calloc((size_t)count, sizeof(id));
  uint64_t *keys = calloc((size_t)count, sizeof *keys);
  MTLRenderPipelineDescriptor *__strong *descriptors = (MTLRenderPipelineDescriptor * __strong *)calloc((size_t)count, sizeof(id));
  for (int i = 0; i < count; i++) {
    keys[i] = pipeline_key(list[i], &states[i]);
    if (list[i] && !pipeline_slots[pipeline_slot(keys[i])].key && stage_functions[shaders[list[i]].vertex] && stage_functions[shaders[list[i]].fragment]) {
      descriptors[i] = pipeline_descriptor(list[i], &states[i]);
    }
  }
  dispatch_apply((size_t)count, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t i) {
    if (descriptors[i]) made[i] = [device newRenderPipelineStateWithDescriptor:descriptors[i] error:nil];
  });
  int built = 0;
  for (int i = 0; i < count; i++) {
    if (made[i]) pipeline_store(keys[i], made[i]), built++;
    made[i] = nil;
    descriptors[i] = nil;
  }
  free(made);
  free(descriptors);
  free(keys);
  fprintf(stderr, "metal: %d pipelines built ahead\n", built);
}

// ---- The compile card ----

// Shown while everything the title is known to draw with is built, before the first picture:
// a line of text and a bar. Drawn by the processor into a picture the size of the window.
static void card_picture(uint8_t *bgra, size_t width, size_t height, unsigned done, unsigned total) {
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  CGContextRef canvas = CGBitmapContextCreate(bgra, width, height, 8, width * 4, space,
                                              (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
  CGColorSpaceRelease(space);
  if (!canvas) return;
  CGContextSetRGBFillColor(canvas, 0, 0, 0, 1);
  CGContextFillRect(canvas, CGRectMake(0, 0, width, height));
  CGFloat bar_width = width * 0.6, bar_height = height / 45.0, left = (width - bar_width) / 2, bottom = height * 0.45;
  CGContextSetRGBFillColor(canvas, 0.25, 0.25, 0.25, 1);
  CGContextFillRect(canvas, CGRectMake(left, bottom, bar_width, bar_height));
  CGContextSetRGBFillColor(canvas, 1, 1, 1, 1);
  CGContextFillRect(canvas, CGRectMake(left, bottom, total ? bar_width * done / total : 0, bar_height));
  [NSGraphicsContext saveGraphicsState];
  [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithCGContext:canvas flipped:NO]];
  NSString *line = [NSString stringWithFormat:@"Compiling shaders  %u / %u", done, total];
  NSDictionary *style = @{NSFontAttributeName : [NSFont systemFontOfSize:height / 28.0], NSForegroundColorAttributeName : NSColor.whiteColor};
  [line drawAtPoint:NSMakePoint((width - [line sizeWithAttributes:style].width) / 2, bottom + bar_height * 2) withAttributes:style];
  char title[WII_TITLE_BYTES];  // Whose card it is, above the progress line.
  wii_title(title, sizeof title);
  NSString *heading = [NSString stringWithUTF8String:title];
  [heading drawAtPoint:NSMakePoint((width - [heading sizeWithAttributes:style].width) / 2, bottom + bar_height * 2 + height / 16.0)
        withAttributes:style];
  [NSGraphicsContext restoreGraphicsState];
  CGContextRelease(canvas);
}

static void prepare_progress(unsigned done, unsigned total) {
  if (done == total) fprintf(stderr, "metal: compile card: %u of %u\n", done, total);
  if (!layer) return;
  @autoreleasepool {
    int width, height;
    window_refresh_size();
    window_size(&width, &height);
    if (width <= 0 || height <= 0) return;
    CGSize size = CGSizeMake(width, height);
    if (!CGSizeEqualToSize(layer.drawableSize, size)) layer.drawableSize = size;
    uint8_t *bgra = calloc((size_t)width * height, 4);
    if (!bgra) return;
    card_picture(bgra, (size_t)width, (size_t)height, done, total);
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:(NSUInteger)width
                                                                                height:(NSUInteger)height mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    id<MTLTexture> picture = [device newTextureWithDescriptor:d];
    [picture replaceRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0 withBytes:bgra bytesPerRow:(NSUInteger)width * 4];
    free(bgra);
    id<CAMetalDrawable> drawable = [layer nextDrawable];
    if (!drawable) return;
    id<MTLCommandBuffer> card = [queue commandBuffer];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [card renderCommandEncoderWithDescriptor:pass];
    [e setRenderPipelineState:copy_color_pipelines[TARGET_BGRA8]];
    float whole[4] = {0, 0, 1, 1};
    [e setVertexBytes:whole length:sizeof whole atIndex:0];
    [e setFragmentTexture:picture atIndex:0];
    [e setFragmentSamplerState:nearest_clamp atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [e endEncoding];
    [card presentDrawable:drawable];
    [card commit];
  }
}

// ---- State ----

static void constants_send(int block, const void *data, size_t bytes) {
  if (bytes > GX_CONSTANT_BYTES) stop("constant block too large", nil);
  if (block_bytes[block] == bytes && !memcmp(blocks[block], data, bytes)) return;
  draw_ready = 0;
  memcpy(blocks[block], data, bytes);
  block_bytes[block] = (uint32_t)bytes;
  blocks_waiting |= 1u << block;
}

static void render_state(const GxRenderState *state) { draw_ready = 0; state_in_use = *state; }

static void viewport(const GxViewport *v) {
  draw_ready = 0;
  double width = v->width * EFB_SCALE, height = v->height * EFB_SCALE;
  if (width <= 0 || height <= 0) return;
  viewport_wanted = (MTLViewport){v->x * EFB_SCALE, v->y * EFB_SCALE, width, height, v->depth_near, v->depth_far};
}

// The game's rectangles can go past the picture, which Metal refuses.
static MTLScissorRect clip_to_efb(const GxRectangle *area) {
  int left = area->x * EFB_SCALE, top = area->y * EFB_SCALE;
  int right = (area->x + area->width) * EFB_SCALE, bottom = (area->y + area->height) * EFB_SCALE;
  if (left < 0) left = 0;
  if (top < 0) top = 0;
  if (right > EFB_PIXEL_WIDTH) right = EFB_PIXEL_WIDTH;
  if (bottom > EFB_PIXEL_HEIGHT) bottom = EFB_PIXEL_HEIGHT;
  if (right < left) right = left;
  if (bottom < top) bottom = top;
  return (MTLScissorRect){(NSUInteger)left, (NSUInteger)top, (NSUInteger)(right - left), (NSUInteger)(bottom - top)};
}

static void scissor(const GxRectangle *area) { draw_ready = 0; scissor_wanted = clip_to_efb(area); }

// ---- Textures ----

static uint32_t level_side(uint32_t size, uint32_t level) { return size >> level ? size >> level : 1; }

// Always a new texture: draws already sent must still see the old picture.
static void upload_pixels(GxTexture *texture, uint32_t width, uint32_t height, uint32_t levels, const uint8_t *rgba) {
  draw_ready = 0;
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:width height:height mipmapped:levels > 1];
  d.mipmapLevelCount = levels;
  d.usage = MTLTextureUsageShaderRead;
  d.storageMode = MTLStorageModeShared;
  id<MTLTexture> t = [device newTextureWithDescriptor:d];
  for (uint32_t level = 0; level < levels; level++) {
    uint32_t w = level_side(width, level), h = level_side(height, level);
    [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:level withBytes:rgba bytesPerRow:w * 4];
    rgba += (size_t)w * h * 4;
  }
  texture->texture = t;
  texture->view = t;
  texture->width = (int)width;
  texture->height = (int)height;
  texture->depth = 0;
  texture->written = 1;
}

static void texture_upload(GxTexture *texture, uint32_t width, uint32_t height, uint32_t levels, const uint8_t *rgba) {
  upload_pixels(texture, width, height, levels, rgba);
}

static void texture_bind(int map, GxTexture *texture, const GxSampling *sampling) {
  draw_ready = 0;
  bindings[map].texture = texture;
  bindings[map].sampling = *sampling;
}

static id<MTLSamplerState> sampler_for(const GxSampling *sampling) {
  static const MTLSamplerAddressMode wraps[] = {[GX_WRAP_CLAMP] = MTLSamplerAddressModeClampToEdge, [GX_WRAP_REPEAT] = MTLSamplerAddressModeRepeat,
                                                [GX_WRAP_MIRROR] = MTLSamplerAddressModeMirrorRepeat};
  GxSampling keyed = *sampling;
  keyed.anisotropy = (uint8_t)(sampling->anisotropy | GX_SAMPLING_IN_USE);  // No key is ever 0, a free slot.
  uint64_t key;
  memcpy(&key, &keyed, sizeof key);
  uint32_t slot = (uint32_t)((key * 0x9e3779b97f4a7c15ull) >> 40) & (SAMPLER_SLOTS - 1);
  while (sampler_slots[slot].key && sampler_slots[slot].key != key) slot = (slot + 1) & (SAMPLER_SLOTS - 1);
  if (sampler_slots[slot].key) return samplers[sampler_slots[slot].index];
  if (sampler_count + 1 >= MOST_SAMPLERS) return linear_clamp;
  MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
  d.sAddressMode = wraps[sampling->wrap_s];
  d.tAddressMode = wraps[sampling->wrap_t];
  d.magFilter = sampling->magnify_linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
  d.minFilter = sampling->minify_linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
  d.mipFilter = sampling->mip_mode == GX_MIP_NONE ? MTLSamplerMipFilterNotMipmapped : sampling->mip_mode == GX_MIP_LINEAR ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
  d.lodMinClamp = (float)sampling->min_level / LEVEL_STEPS;
  // With no smaller versions, the level must still be free to rise above 0, or shrinking
  // would filter as growing does (Vulkan's own recipe, as in gx_vulkan_pipeline.c).
  d.lodMaxClamp = sampling->mip_mode == GX_MIP_NONE ? 0.25f : (float)sampling->max_level / LEVEL_STEPS;
  if (sampling->anisotropy) d.maxAnisotropy = 1u << sampling->anisotropy;
  samplers[++sampler_count] = [device newSamplerStateWithDescriptor:d];
  sampler_slots[slot].key = key;
  sampler_slots[slot].index = sampler_count;
  return samplers[sampler_count];
}

// ---- Drawing ----

static void vertices_send(const void *vertices, int count) {
  size_t bytes = (size_t)count * vertex_bytes;
  Ring *ring = &vertex_rings[frame_index];
  vertices_at = ring_take(ring, bytes, 16);
  vertices_buffer = ring->buffer;
  memcpy(ring->base + vertices_at, vertices, bytes);
}

static void bind_constants(void) {
  Ring *ring = &constant_rings[frame_index];
  for (int block = 0; block < GX_CONSTANT_BLOCKS; block++) {
    if (!(blocks_waiting & (1u << block)) || !block_bytes[block]) continue;
    size_t at = ring_take(ring, block_bytes[block], CONSTANT_ALIGNMENT);
    memcpy(ring->base + at, blocks[block], block_bytes[block]);
    NSUInteger index = GX_METAL_FIRST_BLOCK + (NSUInteger)block;
    if (set.constants == ring->buffer && set.constants_bound[block]) {
      [encoder setVertexBufferOffset:at atIndex:index];
      [encoder setFragmentBufferOffset:at atIndex:index];
    } else {
      [encoder setVertexBuffer:ring->buffer offset:at atIndex:index];
      [encoder setFragmentBuffer:ring->buffer offset:at atIndex:index];
      if (set.constants != ring->buffer) memset(set.constants_bound, 0, sizeof set.constants_bound);
      set.constants = ring->buffer;
      set.constants_bound[block] = 1;
    }
  }
  blocks_waiting = 0;
}

static void bind_maps(void) {
  for (int map = 0; map < MAX_TEXTURE_MAPS; map++) {
    GxTexture *t = bindings[map].texture && bindings[map].texture->written ? bindings[map].texture : blank_texture;
    if (set.textures[map] != t->view) {
      [encoder setFragmentTexture:t->view atIndex:(NSUInteger)map];
      set.textures[map] = t->view;
    }
    id<MTLSamplerState> s = sampler_for(&bindings[map].sampling);
    if (set.samplers[map] != s) {
      [encoder setFragmentSamplerState:s atIndex:(NSUInteger)map];
      set.samplers[map] = s;
    }
  }
}

static void set_viewport_and_scissor(const MTLViewport *v, const MTLScissorRect *s) {
  if (memcmp(&set.viewport, v, sizeof *v)) {
    [encoder setViewport:*v];
    set.viewport = *v;
  }
  if (memcmp(&set.scissor, s, sizeof *s)) {
    [encoder setScissorRect:*s];
    set.scissor = *s;
  }
}

static void draw(int primitive, int count) {
  if (count <= 0 || !scissor_wanted.width || !scissor_wanted.height) return;
  // The shared GX layer certifies that only the vertices changed. Keep the draw
  // itself identical, but avoid walking all maps/samplers and pipeline state again.
  if (draw_reuse && draw_ready && gx_draw_unchanged && primitive == PRIM_STRIP && !blocks_waiting && encoder) {
    if (set.vertices != vertices_buffer || !set.vertices_bound) {
      [encoder setVertexBuffer:vertices_buffer offset:vertices_at atIndex:GX_METAL_VERTICES];
      set.vertices = vertices_buffer;
      set.vertices_bound = 1;
    } else {
      [encoder setVertexBufferOffset:vertices_at atIndex:GX_METAL_VERTICES];
    }
    [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:(NSUInteger)count];
    return;
  }
  draw_ready = 0;
  id<MTLRenderPipelineState> pipeline = pipeline_find(shader_in_use, &state_in_use);
  if (!pipeline) return;
  begin_pass();
  if (set.pipeline != pipeline) {
    [encoder setRenderPipelineState:pipeline];
    set.pipeline = pipeline;
  }
  const GxRenderState *s = &state_in_use;
  id<MTLDepthStencilState> depth = depth_states[s->depth_write ? 1 : 0][s->depth_test & 7][s->depth_test_on ? 1 : 0];
  if (set.depth != depth) {
    [encoder setDepthStencilState:depth];
    set.depth = depth;
  }
  if (set.cull != s->cull) {
    if (s->cull == GX_CULL_ALL) return;  // Nothing faces neither way.
    static const MTLCullMode culls[] = {[GX_CULL_NONE] = MTLCullModeNone, [GX_CULL_FRONT] = MTLCullModeFront, [GX_CULL_BACK] = MTLCullModeBack};
    [encoder setCullMode:culls[s->cull]];
    set.cull = s->cull;
  }
  set_viewport_and_scissor(&viewport_wanted, &scissor_wanted);
  bind_maps();
  bind_constants();
  if (set.vertices != vertices_buffer || !set.vertices_bound) {
    [encoder setVertexBuffer:vertices_buffer offset:vertices_at atIndex:GX_METAL_VERTICES];
    set.vertices = vertices_buffer;
    set.vertices_bound = 1;
  } else {
    [encoder setVertexBufferOffset:vertices_at atIndex:GX_METAL_VERTICES];
  }
  if (primitive == PRIM_QUADS || primitive == PRIM_QUADS2) {
    int quads = count / VERTICES_PER_QUAD;
    if (!quads) return;
    [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:(NSUInteger)quads * INDICES_PER_QUAD indexType:MTLIndexTypeUInt16
                       indexBuffer:quad_indices indexBufferOffset:0];
  } else if (primitive == PRIM_FAN) {
    if (count < 3) return;
    Ring *ring = &index_rings[frame_index];
    size_t triangles = (size_t)count - 2, at = ring_take(ring, triangles * 3 * sizeof(uint16_t), 4);
    uint16_t *index = (uint16_t *)(ring->base + at);
    for (size_t i = 0; i < triangles; i++) index[i * 3] = 0, index[i * 3 + 1] = (uint16_t)(i + 1), index[i * 3 + 2] = (uint16_t)(i + 2);
    [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:triangles * 3 indexType:MTLIndexTypeUInt16 indexBuffer:ring->buffer indexBufferOffset:at];
  } else {
    [encoder drawPrimitives:primitive == PRIM_STRIP ? MTLPrimitiveTypeTriangleStrip : MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:(NSUInteger)count];
  }
  draw_ready = 1;
}

// Draws over the rectangle, as clears in a pass must, honouring the write flags.
static void clear_area(MTLScissorRect area, const float color[4], float depth_value, int color_write, int alpha_write, int depth_write) {
  if (!color_write && !alpha_write && !depth_write) return;
  if (!area.width || !area.height) return;
  draw_ready = 0;
  begin_pass();
  id<MTLRenderPipelineState> pipeline = clear_pipelines[(color_write ? 1 : 0) | (alpha_write ? 2 : 0)];
  [encoder setRenderPipelineState:pipeline];
  set.pipeline = pipeline;
  id<MTLDepthStencilState> depth = depth_states[depth_write ? 1 : 0][7][depth_write ? 1 : 0];
  if (set.depth != depth) [encoder setDepthStencilState:depth], set.depth = depth;
  if (set.cull != GX_CULL_NONE) [encoder setCullMode:MTLCullModeNone], set.cull = GX_CULL_NONE;
  MTLViewport whole = {0, 0, EFB_PIXEL_WIDTH, EFB_PIXEL_HEIGHT, 0, 1};
  set_viewport_and_scissor(&whole, &area);
  struct { float color[4]; float depth; float pad[3]; } values = {{color[0], color[1], color[2], color[3]}, depth_value, {0, 0, 0}};
  [encoder setVertexBytes:&values length:sizeof values atIndex:0];
  [encoder setFragmentBytes:&values length:sizeof values atIndex:0];
  [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

static void clear(const GxClear *c) {
  clear_area(clip_to_efb(&c->area), c->color, (float)c->depth, c->color_write, c->alpha_write, c->depth_write);
}

// ---- Copies ----

// Clips a copy's source to the picture, moving the target's edges to keep the scale.
static int copy_areas(const GxRectangle *from, int width, int height, MTLScissorRect *source, MTLScissorRect *target) {
  *source = clip_to_efb(from);
  int full_width = from->width * EFB_SCALE, full_height = from->height * EFB_SCALE;
  if (full_width <= 0 || full_height <= 0 || !source->width || !source->height) return 0;
  int skipped_x = (int)source->x - from->x * EFB_SCALE, skipped_y = (int)source->y - from->y * EFB_SCALE;
  int x0 = skipped_x * width / full_width, y0 = skipped_y * height / full_height;
  int x1 = (skipped_x + (int)source->width) * width / full_width, y1 = (skipped_y + (int)source->height) * height / full_height;
  if (x1 <= x0 || y1 <= y0) return 0;
  *target = (MTLScissorRect){(NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0)};
  return 1;
}

static MTLTextureSwizzle swizzle(uint8_t channel) {
  static const MTLTextureSwizzle names[] = {[GX_CHANNEL_RED] = MTLTextureSwizzleRed, [GX_CHANNEL_GREEN] = MTLTextureSwizzleGreen,
                                            [GX_CHANNEL_BLUE] = MTLTextureSwizzleBlue, [GX_CHANNEL_ALPHA] = MTLTextureSwizzleAlpha,
                                            [GX_CHANNEL_ONE] = MTLTextureSwizzleOne};
  return names[channel];
}

// A new size or kind means a new texture; channels are part of the view.
static void prepare_copy(GxTexture *to, int width, int height, int depth, GxChannels channels) {
  if (!to->texture || to->width != width || to->height != height || to->depth != depth || to->texture.mipmapLevelCount != 1
      || !(to->texture.usage & MTLTextureUsageRenderTarget)) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:depth ? MTLPixelFormatR32Float : MTLPixelFormatRGBA8Unorm
                                                                                 width:(NSUInteger)width height:(NSUInteger)height mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
    d.storageMode = MTLStorageModePrivate;
    to->texture = [device newTextureWithDescriptor:d];
    to->width = width;
    to->height = height;
    to->depth = depth;
    to->view = nil;
  }
  if (!to->view || memcmp(&to->channels, &channels, sizeof channels)) {
    MTLTextureSwizzleChannels mapping = MTLTextureSwizzleChannelsMake(swizzle(channels.red), swizzle(channels.green), swizzle(channels.blue), swizzle(channels.alpha));
    to->view = [to->texture newTextureViewWithPixelFormat:to->texture.pixelFormat textureType:MTLTextureType2D levels:NSMakeRange(0, 1)
                                                   slices:NSMakeRange(0, 1) swizzle:mapping];
    to->channels = channels;
  }
  to->written = 1;
}

// Draws `source` of `from` into `target` of `to`, shrinking or stretching it.
static void copy_pass_filtered(id<MTLTexture> from, MTLScissorRect source, id<MTLTexture> to, MTLScissorRect target, int depth, int smooth, int format,
                               const uint8_t *weights) {
  end_pass();
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = to;
  int whole = target.x == 0 && target.y == 0 && target.width == to.width && target.height == to.height;
  pass.colorAttachments[0].loadAction = whole ? MTLLoadActionDontCare : MTLLoadActionLoad;
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  id<MTLRenderCommandEncoder> e = [commands renderCommandEncoderWithDescriptor:pass];
  [e setRenderPipelineState:weights ? copy_filtered_pipeline : depth ? copy_depth_pipelines[format] : copy_color_pipelines[format]];
  if (weights) {
    float step = (smooth ? 2.f : 1.f) * EFB_SCALE / (float)from.height;
    float lo = filter_top ? source.y / (float)from.height : 0.f;
    float hi = filter_bottom ? (source.y + source.height) / (float)from.height : 1.f;
    float filter[8] = {weights[0], weights[1], weights[2], step, lo + step * 0.5f, hi - step * 0.5f, 0, 0};
    [e setFragmentBytes:filter length:sizeof filter atIndex:0];
  }
  [e setViewport:(MTLViewport){target.x, target.y, target.width, target.height, 0, 1}];
  float w = (float)from.width, h = (float)from.height;
  float values[4] = {source.x / w, source.y / h, (source.x + source.width) / w, (source.y + source.height) / h};
  [e setVertexBytes:values length:sizeof values atIndex:0];
  [e setFragmentTexture:from atIndex:0];
  [e setFragmentSamplerState:smooth && !depth ? linear_clamp : nearest_clamp atIndex:0];
  [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
  [e endEncoding];
}

static void copy_pass(id<MTLTexture> from, MTLScissorRect source, id<MTLTexture> to, MTLScissorRect target, int depth, int smooth, int format) {
  copy_pass_filtered(from, source, to, target, depth, smooth, format, 0);
}

static void copy_filter(const uint8_t weights[3], int clamp_top, int clamp_bottom) {
  memcpy(copy_weights, weights, sizeof copy_weights);
  filter_top = clamp_top;
  filter_bottom = clamp_bottom;
}

static void copy_color(GxTexture *to, const GxRectangle *from, int width, int height, GxChannels channels, int smooth) {
  if (width <= 0 || height <= 0) return;
  MTLScissorRect source, target;
  prepare_copy(to, width, height, 0, channels);
  if (!copy_areas(from, width, height, &source, &target)) return;
  int filtered = copy_weights[0] || copy_weights[2] || copy_weights[1] != 64;
  if (filtered) {
    copy_pass_filtered(efb_color, source, to->texture, target, 0, smooth, TARGET_RGBA8, copy_weights);
  } else if (source.width == target.width && source.height == target.height) {
    end_pass();
    id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
    [blit copyFromTexture:efb_color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(source.x, source.y, 0) sourceSize:MTLSizeMake(source.width, source.height, 1)
                toTexture:to->texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(target.x, target.y, 0)];
    [blit endEncoding];
  } else {
    copy_pass(efb_color, source, to->texture, target, 0, smooth, TARGET_RGBA8);
  }
}

// Depth is copied as one float a pixel, which reads as depth, depth, depth, 1.
static void copy_depth(GxTexture *to, const GxRectangle *from, int width, int height) {
  if (width <= 0 || height <= 0) return;
  MTLScissorRect source, target;
  GxChannels channels = {GX_CHANNEL_RED, GX_CHANNEL_RED, GX_CHANNEL_RED, GX_CHANNEL_ONE};
  prepare_copy(to, width, height, 1, channels);
  if (!copy_areas(from, width, height, &source, &target)) return;
  copy_pass(efb_depth, source, to->texture, target, 1, 0, TARGET_R32F);
}

// ---- Reading back ----

static struct {
  unsigned ticket;
  int width, height;
  id<MTLBuffer> buffer;
  id<MTLCommandBuffer> commands;
} reads[READ_SLOTS];
static unsigned next_ticket = 1;
static id<MTLTexture> small_textures[2][2];  // By depth, then by smooth: the Wii's own size.

static int read_slot(int width, int height) {
  int slot = (int)(next_ticket % READ_SLOTS);
  size_t bytes = (size_t)width * (size_t)height * 4;
  if (!reads[slot].buffer || reads[slot].buffer.length < bytes) reads[slot].buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
  reads[slot].ticket = next_ticket++;
  reads[slot].width = width, reads[slot].height = height;
  reads[slot].commands = commands;
  return slot;
}

static void to_buffer(id<MTLTexture> from, int width, int height, id<MTLBuffer> buffer) {
  end_pass();
  id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
  [blit copyFromTexture:from sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake((NSUInteger)width, (NSUInteger)height, 1)
               toBuffer:buffer destinationOffset:0 destinationBytesPerRow:(NSUInteger)width * 4 destinationBytesPerImage:(NSUInteger)width * height * 4];
  [blit endEncoding];
}

static id<MTLTexture> small_texture(int depth) {
  if (!small_textures[depth][0]) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:depth ? MTLPixelFormatR32Float : MTLPixelFormatRGBA8Unorm
                                                                                 width:EFB_WIDTH height:EFB_HEIGHT mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModePrivate;
    small_textures[depth][0] = [device newTextureWithDescriptor:d];
  }
  return small_textures[depth][0];
}

// A copy's texture as stored, before its channels, shrunk to about width by height.
static unsigned read_texture(GxTexture *t, int width, int height, int smooth) {
  if (!t->texture || !t->written || width <= 0 || height <= 0 || width > EFB_WIDTH || height > EFB_HEIGHT) return 0;
  if (!(t->texture.usage & MTLTextureUsageRenderTarget)) return 0;  // Only copies are read back.
  int slot = read_slot(width, height);
  if (width == t->width && height == t->height) {
    to_buffer(t->texture, width, height, reads[slot].buffer);
  } else {
    id<MTLTexture> small = small_texture(t->depth);
    copy_pass(t->texture, (MTLScissorRect){0, 0, (NSUInteger)t->width, (NSUInteger)t->height}, small, (MTLScissorRect){0, 0, (NSUInteger)width, (NSUInteger)height}, 0,
              smooth, t->depth ? TARGET_R32F : TARGET_RGBA8);
    to_buffer(small, width, height, reads[slot].buffer);
  }
  return reads[slot].ticket;
}

// The picture at the Wii's own size, each pixel the one nearest its middle.
static void read_efb_area(int depth, const GxRectangle *area, id<MTLTexture> to) {
  end_pass();
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = to;
  pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  id<MTLRenderCommandEncoder> e = [commands renderCommandEncoderWithDescriptor:pass];
  [e setRenderPipelineState:peek_pipelines[depth]];
  [e setViewport:(MTLViewport){0, 0, (NSUInteger)area->width, (NSUInteger)area->height, 0, 1}];
  const float unused_uv[4] = {0, 0, 1, 1};
  const uint32_t location[4] = {(uint32_t)area->x, (uint32_t)area->y, (uint32_t)gx_scale_numerator, (uint32_t)gx_scale_denominator};
  [e setVertexBytes:unused_uv length:sizeof unused_uv atIndex:0];
  [e setFragmentBytes:location length:sizeof location atIndex:0];
  [e setFragmentTexture:depth ? efb_depth : efb_color atIndex:0];
  [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
  [e endEncoding];
}

static unsigned read_picture(int depth, const GxRectangle *area) {
  if (area->width <= 0 || area->height <= 0 || area->width > EFB_WIDTH || area->height > EFB_HEIGHT) return 0;
  MTLScissorRect source, target;
  if (!copy_areas(area, area->width, area->height, &source, &target)) return 0;
  int slot = read_slot(area->width, area->height);
  id<MTLTexture> small = small_texture(depth);
  if (area->x >= 0 && area->y >= 0 && area->x + area->width <= EFB_WIDTH && area->y + area->height <= EFB_HEIGHT) {
    read_efb_area(depth, area, small);
  } else {
    copy_pass(depth ? efb_depth : efb_color, source, small, target, depth, 0, depth ? TARGET_R32F : TARGET_RGBA8);
  }
  to_buffer(small, area->width, area->height, reads[slot].buffer);
  return reads[slot].ticket;
}

static int read_ready(unsigned ticket) {
  int slot = (int)(ticket % READ_SLOTS);
  if (reads[slot].ticket != ticket) return 0;
  if (reads[slot].commands == commands) return 0;  // Not sent yet.
  MTLCommandBufferStatus status = reads[slot].commands.status;
  return status == MTLCommandBufferStatusCompleted || status == MTLCommandBufferStatusError;
}

static const void *read_finish(unsigned ticket, int *width, int *height) {
  int slot = (int)(ticket % READ_SLOTS);
  if (reads[slot].ticket != ticket) return 0;
  if (reads[slot].commands == commands) {
    gx_stats.waited_reads++;
    send_now();
  }
  [reads[slot].commands waitUntilCompleted];
  *width = reads[slot].width, *height = reads[slot].height;
  return reads[slot].buffer.contents;
}

// A poke sets the picture's pixels covering the game's ones.
static void poke(int depth, int x, int y, int pixels, uint32_t rgba, float depth_value) {
  GxRectangle area = {x, y, pixels, 1};
  float color[4] = {(rgba & 255) / 255.0f, ((rgba >> 8) & 255) / 255.0f, ((rgba >> 16) & 255) / 255.0f, (rgba >> 24) / 255.0f};
  clear_area(clip_to_efb(&area), color, depth_value, !depth, !depth, depth);
}

// Fills (the overlays of hud.h): a clear of each rectangle, as a poke is of one row.
static void fill(const GxFill *fills, int count) {
  for (int i = 0; i < count; i++) {
    GxRectangle area = {fills[i].x, fills[i].y, fills[i].width, fills[i].height};
    uint32_t rgba = fills[i].rgba;
    float color[4] = {(rgba & 255) / 255.0f, ((rgba >> 8) & 255) / 255.0f, ((rgba >> 16) & 255) / 255.0f, (rgba >> 24) / 255.0f};
    clear_area(clip_to_efb(&area), color, 0, 1, 1, 0);
  }
}

// ---- The bounding box ----

// Set in order with the draws: the values go through this frame's memory and are copied in
// by the card between passes.
static int bounding_box_set(int first, int a, int b) {
  int32_t values[2] = {a, b};
  Ring *ring = &constant_rings[frame_index];
  size_t at = ring_take(ring, sizeof values, 16);
  memcpy(ring->base + at, values, sizeof values);
  end_pass();
  id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
  [blit copyFromBuffer:ring->buffer sourceOffset:at toBuffer:bounding_box destinationOffset:(NSUInteger)first * sizeof(int32_t) size:sizeof values];
  [blit endEncoding];
  return 1;
}

static void bounding_box_get(int values[4]) {
  send_now();
  // The buffer just sent is the newest: waiting for an empty one sent after it waits for all.
  id<MTLCommandBuffer> marker = [queue commandBuffer];
  [marker commit];
  [marker waitUntilCompleted];
  memcpy(values, bounding_box.contents, 4 * sizeof(int32_t));
}

// ---- Showing ----

static id<MTLBuffer> picture_buffer;

static void present_frame(const GxRectangle *from) {
  end_pass();
  MTLScissorRect source = clip_to_efb(from);
  int wants_picture = (gx_metal_picture_sink || gx_shot_wanted()) && source.width && source.height;
  if (wants_picture) {
    size_t bytes = (size_t)source.width * source.height * 4;
    if (!picture_buffer || picture_buffer.length < bytes) picture_buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
    [blit copyFromTexture:efb_color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(source.x, source.y, 0) sourceSize:MTLSizeMake(source.width, source.height, 1)
                 toBuffer:picture_buffer destinationOffset:0 destinationBytesPerRow:source.width * 4 destinationBytesPerImage:bytes];
    [blit endEncoding];
  }
  if (layer && source.width && source.height) {
    int window_width, window_height;
    window_refresh_size();
    window_size(&window_width, &window_height);
    if (window_width > 0 && window_height > 0) {
      CGSize size = CGSizeMake(window_width, window_height);
      if (!CGSizeEqualToSize(layer.drawableSize, size)) layer.drawableSize = size;
      id<CAMetalDrawable> drawable = [layer nextDrawable];
      if (drawable) {
        copy_pass(efb_color, source, drawable.texture, (MTLScissorRect){0, 0, (NSUInteger)window_width, (NSUInteger)window_height}, 0, 1, TARGET_BGRA8);
        [commands presentDrawable:drawable];
        gx_pace_note('p', 0);
        [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
          if (shown.presentedTime > 0) gx_pace_note('m', shown.presentedTime);
        }];
      }
    }
  }
  id<MTLCommandBuffer> sent = commands;
  end_frame();
  stage_shown();
  if (wants_picture) {
    [sent waitUntilCompleted];
    if (gx_metal_picture_sink) gx_metal_picture_sink(picture_buffer.contents, (int)source.width, (int)source.height);
    if (gx_shot_wanted()) gx_shot_write(picture_buffer.contents, (int)source.width, (int)source.height);
  }
}

static void present(const GxRectangle *from) {
  @autoreleasepool { present_frame(from); }
}

const GxBackend gx_backend_metal = {
  .name = "metal",
  .window_prepare = window_prepare,
  .window_ready = window_ready,
  .start = start,
  .stage_compile = stage_compile,
  .shader_link = shader_link,
  .stages_prepare = stages_prepare,
  .pipeline_prepare = pipeline_prepare,
  .pipelines_prepare = pipelines_prepare,
  .prepare_progress = prepare_progress,
  .shader_use = shader_use,
  .constants_send = constants_send,
  .render_state = render_state,
  .viewport = viewport,
  .scissor = scissor,
  .texture_create = texture_create,
  .texture_upload = texture_upload,
  .texture_bind = texture_bind,
  .vertices_send = vertices_send,
  .draw = draw,
  .clear = clear,
  .copy_color = copy_color,
  .copy_depth = copy_depth,
  .copy_filter = copy_filter,
  .present = present,
  .read_texture = read_texture,
  .read_picture = read_picture,
  .read_picture_exact = 1,
  .read_ready = read_ready,
  .read_finish = read_finish,
  .poke = poke,
  .fill = fill,
  .bounding_box_set = bounding_box_set,
  .bounding_box_get = bounding_box_get,
};
