// The ubershader against each key's own shader, drawn on this Mac's GPU through the Metal backend's own
// GLSL -> SPIR-V -> MSL path (gx_metal_shader.c). Random keys (uber_keys.h); for each, both are drawn with
// the same inputs and what they give is read back as floats and compared.
//   fragment: a square of 16 by 16 pixels; the same varyings, values (PixelValues), eight textures with
//             levels and samplers; the color out, discards included (they leave the clear color).
//   vertex:   a triangle over the square; the same vertices, matrices, lights; the coordinates and colors
//             the key's fragment side reads, written to float targets by a small fragment shader.
//   test_uber_metal fragment|vertex|bench <keys> <seed>   prints "ok" and the worst difference, or each key that differs.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"
#include "gx_metal_shader.h"
#include "gx_uber.h"
#include "uber_keys.h"

// ---- what the shader writers read of the running console ----
GxState gx;
const GxBackend *gx_backend;
int gx_scale_numerator = 2, gx_scale_denominator = 1;
float gx_cached_normals[CACHED_NORMALS][4], gx_expand_size[2], gx_frozen_plane[3];
int gx_expanding, gx_vertex_format, gx_frozen_plane_known, gx_frozen_plane_wanted;
unsigned gx_xf_written[XF_PARTS];
void debug_unsupported(const char *id, const char *what, uint32_t value) { (void)id, (void)what, (void)value; }
void gap_hit(const char *id, uint32_t detail) { (void)id, (void)detail; }
void gx_constants_send(int binding, const void *data, size_t bytes) { (void)binding, (void)data, (void)bytes; }
int gx_copy_is_depth(int map) { (void)map; return 0; }
int gx_constant_alpha_used(void) { return 0; }
int gx_vertex_normals(int format) { (void)format; return 0; }
int gx_blend_needs_second_output(const TevKey *key) { return key->constant_alpha || key->logic_help; }
void gx_text_add(ShaderText *text, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int wrote = vsnprintf(text->characters + text->used, text->size - text->used, format, arguments);
  va_end(arguments);
  if (wrote < 0 || (size_t)wrote >= text->size - text->used) { fprintf(stderr, "text too long\n"); exit(9); }
  text->used += (size_t)wrote;
}

enum { SIZE = 16, TEXT = 128 * 1024, LEVELS = 5, MAP_SIZE = 16 };
static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static id<MTLTexture> maps[MAX_TEXTURE_MAPS], depth_target;
static id<MTLSamplerState> samplers[MAX_TEXTURE_MAPS];
static float random_float(float low, float high) { return low + (high - low) * (float)(uber_rnd() & 0xffffff) / 16777216.0f; }
static float steps_of_255(int low, int high) { return (float)(low + uber_pick(high - low + 1)) / 255.0f; }

static id<MTLFunction> function_of(int kind, const char *text) {
  static char full[TEXT + 1024];
  size_t bytes = gx_metal_full_text(full, sizeof full, text);
  char error[4096];
  char *msl = gx_metal_translate(kind, full, bytes, 0, error, sizeof error);
  if (!msl) { fprintf(stderr, "translate: %s\n%s\n", error, text); exit(3); }
  MTLCompileOptions *options = [MTLCompileOptions new];
  options.fastMathEnabled = NO;  // As gx_metal.m.
  NSError *failed = nil;
  id<MTLLibrary> library = [device newLibraryWithSource:@(msl) options:options error:&failed];
  free(msl);
  if (!library) { fprintf(stderr, "metal: %s\n", failed.localizedDescription.UTF8String); exit(3); }
  return [library newFunctionWithName:@"main0"];
}

static id<MTLTexture> target_texture(MTLPixelFormat format) {
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:SIZE height:SIZE mipmapped:NO];
  d.usage = MTLTextureUsageRenderTarget;
  d.storageMode = format == MTLPixelFormatDepth32Float ? MTLStorageModePrivate : MTLStorageModeShared;
  return [device newTextureWithDescriptor:d];
}

static void make_maps(void) {
  for (int m = 0; m < MAX_TEXTURE_MAPS; m++) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:MAP_SIZE height:MAP_SIZE mipmapped:YES];
    d.mipmapLevelCount = LEVELS;
    maps[m] = [device newTextureWithDescriptor:d];
    for (int level = 0; level < LEVELS; level++) {
      int size = MAP_SIZE >> level;
      uint8_t bytes[MAP_SIZE * MAP_SIZE * 4];
      for (int i = 0; i < size * size * 4; i++) bytes[i] = (uint8_t)uber_rnd();
      [maps[m] replaceRegion:MTLRegionMake2D(0, 0, size, size) mipmapLevel:level withBytes:bytes bytesPerRow:size * 4];
    }
    MTLSamplerDescriptor *s = [MTLSamplerDescriptor new];
    s.minFilter = uber_pick(2) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    s.magFilter = uber_pick(2) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    s.mipFilter = (MTLSamplerMipFilter)uber_pick(3);
    static const MTLSamplerAddressMode modes[] = {MTLSamplerAddressModeRepeat, MTLSamplerAddressModeClampToEdge, MTLSamplerAddressModeMirrorRepeat};
    s.sAddressMode = modes[uber_pick(3)], s.tAddressMode = modes[uber_pick(3)];
    if (getenv("UBER_LINEAR")) s.minFilter = s.magFilter = MTLSamplerMinMagFilterLinear, s.mipFilter = MTLSamplerMipFilterLinear;
    samplers[m] = [device newSamplerStateWithDescriptor:s];
  }
}

// Draws once and returns the float targets' pixels (count targets, RGBA32F each).
static void draw(id<MTLFunction> vertex, id<MTLFunction> fragment, int targets, MTLVertexDescriptor *layout, id<MTLBuffer> vertices,
                 int vertex_count, const void *const *blocks, const size_t *block_bytes, float *out) {
  MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
  p.vertexFunction = vertex, p.fragmentFunction = fragment;
  if (layout) p.vertexDescriptor = layout;
  for (int t = 0; t < targets; t++) p.colorAttachments[t].pixelFormat = MTLPixelFormatRGBA32Float;
  p.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
  NSError *failed = nil;
  id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:p error:&failed];
  if (!pipeline) { fprintf(stderr, "pipeline: %s\n", failed.localizedDescription.UTF8String); exit(3); }
  MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
  dd.depthCompareFunction = MTLCompareFunctionAlways, dd.depthWriteEnabled = YES;
  id<MTLDepthStencilState> depth = [device newDepthStencilStateWithDescriptor:dd];
  id<MTLTexture> colors[4];
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  for (int t = 0; t < targets; t++) {
    colors[t] = target_texture(MTLPixelFormatRGBA32Float);
    pass.colorAttachments[t].texture = colors[t];
    pass.colorAttachments[t].loadAction = MTLLoadActionClear;
    pass.colorAttachments[t].clearColor = MTLClearColorMake(-7, -7, -7, -7);
    pass.colorAttachments[t].storeAction = MTLStoreActionStore;
  }
  pass.depthAttachment.texture = depth_target, pass.depthAttachment.loadAction = MTLLoadActionClear, pass.depthAttachment.clearDepth = 1;
  pass.depthAttachment.storeAction = MTLStoreActionStore;
  id<MTLCommandBuffer> commands = [queue commandBuffer];
  id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
  [encoder setRenderPipelineState:pipeline];
  [encoder setDepthStencilState:depth];
  for (int b = 0; b < GX_CONSTANT_BLOCKS; b++) {
    if (!blocks[b]) continue;
    [encoder setVertexBytes:blocks[b] length:block_bytes[b] atIndex:GX_METAL_FIRST_BLOCK + b];
    [encoder setFragmentBytes:blocks[b] length:block_bytes[b] atIndex:GX_METAL_FIRST_BLOCK + b];
  }
  for (int m = 0; m < MAX_TEXTURE_MAPS; m++) {
    [encoder setFragmentTexture:maps[m] atIndex:m];
    [encoder setFragmentSamplerState:samplers[m] atIndex:m];
  }
  if (vertices) [encoder setVertexBuffer:vertices offset:0 atIndex:GX_METAL_VERTICES];
  [encoder drawPrimitives:vertices ? MTLPrimitiveTypeTriangle : MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:vertex_count];
  [encoder endEncoding];
  // Depth after the colors: the frozen plane a fragment shader writes, or the vertex shader's position.
  id<MTLBuffer> depths = [device newBufferWithLength:SIZE * SIZE * 4 options:MTLResourceStorageModeShared];
  id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
  [blit copyFromTexture:depth_target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(SIZE, SIZE, 1)
               toBuffer:depths destinationOffset:0 destinationBytesPerRow:SIZE * 4 destinationBytesPerImage:SIZE * SIZE * 4
                options:MTLBlitOptionDepthFromDepthStencil];
  [blit endEncoding];
  [commands commit];
  [commands waitUntilCompleted];
  for (int t = 0; t < targets; t++) {
    [colors[t] getBytes:out + t * SIZE * SIZE * 4 bytesPerRow:SIZE * 16 fromRegion:MTLRegionMake2D(0, 0, SIZE, SIZE) mipmapLevel:0];
  }
  memcpy(out + targets * SIZE * SIZE * 4, depths.contents, SIZE * SIZE * 4);
}

static double worst;
static long compared, covered, live;  // Values drawn, and of those not 0 (the vertex test's).

// How many of the pixels differ by more than `tolerance`, relative above 1; both NaN counts as the same.
static int differing(const float *a, const float *b, int floats, float tolerance, int *first) {
  int count = 0;
  *first = -1;
  for (int i = 0; i < floats; i++) {
    if (isnan(a[i]) && isnan(b[i])) continue;
    double scale = fmax(1.0, fmax(fabs(a[i]), fabs(b[i]))), difference = fabs((double)a[i] - b[i]) / scale;
    if (isnan(difference) || isinf(difference)) difference = 1e9;
    compared++;
    if (difference > worst) worst = difference;
    if (difference > tolerance) {
      if (*first < 0) *first = i;
      count++;
    }
  }
  return count;
}

// ---- fragment ----

static void random_values(TevValues *v) {
  memset(v, 0, sizeof *v);
  for (int i = 0; i < 4; i++) {
    for (int c = 0; c < 4; c++) v->registers[i][c] = steps_of_255(-255, 2 * 255), v->constants[i][c] = steps_of_255(0, 255);
  }
  v->alpha_settings[0] = steps_of_255(0, 255), v->alpha_settings[1] = steps_of_255(0, 255), v->alpha_settings[2] = steps_of_255(0, 255);
  v->alpha_settings[3] = random_float(0.2f, 0.6f);
  for (int i = 0; i < TEV_INDIRECT_MATRICES; i++) {
    // Few bits each, so the products are exact and a shader's own order of adding can't move a sample a texel.
    for (int c = 0; c < 3; c++) v->indirect_row_s[i][c] = (float)(uber_pick(65) - 32) / 16, v->indirect_row_t[i][c] = (float)(uber_pick(65) - 32) / 16;
    v->indirect_row_s[i][3] = (float)(1 + uber_pick(64)) / 64;
  }
  for (int m = 0; m < MAX_TEXTURE_MAPS; m++) {
    v->map_size[m][0] = (float)(8 << uber_pick(4)), v->map_size[m][1] = (float)(8 << uber_pick(4));  // Each map its own.
    v->map_size[m][2] = (float)(8 << uber_pick(3)), v->map_size[m][3] = (float)(8 << uber_pick(3));
    v->map_bias[m / 4][m % 4] = random_float(-1.5f, 1.5f);
  }
  for (int c = 0; c < 3; c++) v->fog_color[c] = (float)uber_pick(256);
  v->fog_settings[0] = random_float(0.0f, 2.0f), v->fog_settings[1] = random_float(-0.5f, 1.0f);
  v->fog_settings[2] = (float)(8388608 + uber_pick(8388607)), v->fog_settings[3] = (float)(1 + uber_pick(8));
  v->fog_range_center[0] = random_float(-4, 12), v->fog_range_center[1] = random_float(4, 16);
  v->fog_range_center[2] = random_float(-0.01f, 0.01f), v->fog_range_center[3] = random_float(-0.01f, 0.01f);
  for (int i = 0; i < 3; i++) for (int c = 0; c < 4; c++) v->fog_range_k[i][c] = random_float(0.5f, 4.0f);
}

// A vertex shader feeding a fragment text the four corners' varyings as it declares them.
static void feeding(const char *fragment, const float uv[4][MAX_TEXTURE_MAPS][3], const float color[4][2][4], const float depth[4], char *out, size_t room) {
  ShaderText text = {out, 0, room};
  for (const char *at = fragment; (at = strstr(at, "GX_VARYING(")); at++) {
    int location, size;
    char name[64];
    if (sscanf(at, "GX_VARYING(%d) in vec%d %63[a-z_0-9]", &location, &size, name) != 3) continue;
    gx_text_add(&text, "GX_VARYING(%d) out vec%d %s;\n", location, getenv("UBER_WIDE") && size == 2 ? 3 : size, name);
  }
  gx_text_add(&text, "void main() {\n  int v = gl_VertexIndex;\n  vec2 corners[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));\n");
  gx_text_add(&text, "  float depths[4] = float[4](%.9g, %.9g, %.9g, %.9g);\n", depth[0], depth[1], depth[2], depth[3]);
  gx_text_add(&text, "  gl_Position = vec4(corners[v], depths[v], 1.0);\n");
  for (const char *at = fragment; (at = strstr(at, "GX_VARYING(")); at++) {
    int location, size;
    char name[64];
    if (sscanf(at, "GX_VARYING(%d) in vec%d %63[a-z_0-9]", &location, &size, name) != 3) continue;
    gx_text_add(&text, "  { vec4 values[4] = vec4[4](");
    for (int v = 0; v < 4; v++) {
      const float *f = location < GX_VARYING_COLOR ? uv[v][location] : color[v][location - GX_VARYING_COLOR];
      gx_text_add(&text, "%svec4(%.9g, %.9g, %.9g, %.9g)", v ? ", " : "", f[0], f[1], f[2], location < GX_VARYING_COLOR ? 0.0f : f[3]);
    }
    gx_text_add(&text, ");\n    %s = values[v]%s; }\n", name, size == 2 && !getenv("UBER_WIDE") ? ".xy" : size <= 3 ? ".xyz" : "");
  }
  gx_text_add(&text, "}\n");
}

// The second blending output made a second target: blend_alpha is compared too, with or without dual source.
static void replace_once(char *text, const char *from, const char *to) {
  char *at = strstr(text, from);
  if (!at) return;
  size_t from_length = strlen(from), to_length = strlen(to);
  memmove(at + to_length, at + from_length, strlen(at + from_length) + 1);
  memcpy(at, to, to_length);
}
static void exposing(char *text) {
  replace_once(text, "layout(location = 0, index = 0) out vec4 out_color;", "layout(location = 0) out vec4 out_color;");
  if (strstr(text, "#ifdef GX_NO_DUAL_SOURCE\n")) {
    replace_once(text, "#ifdef GX_NO_DUAL_SOURCE\nvec4 blend_alpha;\n#else\nlayout(location = 0, index = 1) out vec4 blend_alpha;\n#endif\n",
                 "layout(location = 1) out vec4 blend_alpha;\n");
  } else {
    replace_once(text, "\nvec4 blend_alpha;\n", "\nlayout(location = 1) out vec4 blend_alpha;\n");
  }
  if (!strstr(text, "layout(location = 1) out vec4 blend_alpha;")) { fprintf(stderr, "no blend_alpha\n%s\n", text); exit(3); }
}

static int halfway_keys;

static void plain_ends(TevKey *key) {
  key->bump_alpha = 0, key->projected = 0, key->diagonal_maps = 0, key->biased_maps = 0;
  key->alpha_test = 0, key->fog_type = 0, key->logic_help = 0, key->constant_alpha = 0, key->wrap_output = 0;
  key->depth_mode = 0, key->early_depth = 0;
}
static void shown(TevStage *s) {
  s->texture_on = s->reads_texture = 1, s->map = (uint8_t)uber_pick(8), s->coordinate = (uint8_t)uber_pick(8), s->texture_swap = 0xe4;
  s->color_in[0] = s->color_in[1] = s->color_in[2] = 15, s->color_in[3] = 8;  // Zero, zero, zero, the texture.
  s->alpha_in[0] = s->alpha_in[1] = s->alpha_in[2] = 7, s->alpha_in[3] = 4;
  s->color_clamp = s->alpha_clamp = 1;
}
// One key in eight: a texture sampled and shown, with its map's level bias and diagonal slopes at random.
static void forced_plain(TevKey *key) {
  key->no_coordinates = 0, key->stages = 1;
  memset(&key->stage[0], 0, sizeof key->stage[0]);
  plain_ends(key);
  shown(&key->stage[0]);
  key->biased_maps = (uint8_t)uber_rnd(), key->diagonal_maps = (uint8_t)uber_rnd(), key->projected = (uint8_t)uber_rnd();
}
// One key in eight: an indirect stage whose offset is read from a map and moved by a matrix (the
// path random keys reach rarely), sampled at the offset and shown, so a wrong bias or scale there shows.
static void forced_indirect(TevKey *key) {
  key->no_coordinates = 0, key->stages = 2;
  // First an offset of its own (not sampled, into the last register), which the second adds to or not.
  TevStage *first = &key->stage[0];
  memset(first, 0, sizeof *first);
  first->indirect = 1, first->coordinate = (uint8_t)uber_pick(8), first->wrap_s = (uint8_t)uber_pick(6), first->wrap_t = (uint8_t)uber_pick(6);
  first->color_in[0] = first->color_in[1] = first->color_in[2] = first->color_in[3] = 15;
  first->alpha_in[0] = first->alpha_in[1] = first->alpha_in[2] = first->alpha_in[3] = 7;
  first->color_target = first->alpha_target = 3;
  TevStage *s = &key->stage[1];
  memset(s, 0, sizeof *s);
  s->add_previous = (uint8_t)uber_pick(2);
  shown(s);
  s->indirect = s->indirect_used = s->indirect_read = 1, s->indirect_fetch = (uint8_t)uber_pick(4);
  s->indirect_format = (uint8_t)(uber_pick(2) ? 0 : uber_pick(4)), s->indirect_matrix = (uint8_t)(1 + uber_pick(3));
  s->indirect_kind = (uint8_t)(uber_pick(2) ? 0 : 1 + uber_pick(2)), s->indirect_bias = (uint8_t)(1 + uber_pick(7));
  s->wrap_s = (uint8_t)uber_pick(6), s->wrap_t = (uint8_t)uber_pick(6);
  plain_ends(key);
}
static int fragment_test(int keys) {
  static char own[TEXT], uber[TEXT], feed_own[TEXT], feed_uber[TEXT];
  enum { VALUES = 2 * SIZE * SIZE * 4 + SIZE * SIZE };  // out_color, blend_alpha, depth.
  static float a[VALUES], b[VALUES];
  int bad_keys = 0, variants_seen[GX_UBER_VARIANTS] = {0};
  id<MTLFunction> uber_functions[GX_UBER_VARIANTS] = {nil};
  for (int n = 0; n < keys; n++) {
    TevKey key;
    uber_random_tev(&key, 1);
    if (n % 8 == 3) forced_indirect(&key);
    if (n % 8 == 7) forced_plain(&key);
    int variant = gx_uber_fragment_variant(&key);
    if (variant < 0) { fprintf(stderr, "key %d: no variant\n", n); return 1; }
    variants_seen[variant]++;
    ShaderText text = {own, 0, sizeof own};
    gx_tev_write_shader(&key, 0, &text);
    exposing(own);
    ShaderText u = {uber, 0, sizeof uber};
    gx_uber_write_fragment(variant, &u);
    exposing(uber);
    if (!uber_functions[variant]) uber_functions[variant] = function_of(GX_STAGE_FRAGMENT, uber);
    // Each varying is a plane over the square with values of few bits, so that every way of working it out
    // at a pixel gives it exactly: a shader's own way of interpolating then can't tell the two apart.
    float uv[4][MAX_TEXTURE_MAPS][3], color[4][2][4], depth[4];
    static const float corner[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (int c = 0; c < MAX_TEXTURE_MAPS + 2; c++) {
      for (int i = 0; i < 4; i++) {
        float base = (float)(uber_pick(33) - 16) / 8, across = (float)(uber_pick(17) - 8) / 8, down = (float)(uber_pick(17) - 8) / 8;
        if (c < MAX_TEXTURE_MAPS && i == 2) base = (float)(8 + uber_pick(9)) / 8 * (uber_pick(2) ? 1 : -1), across /= 8, down /= 8;  // Never 0.
        if (c >= MAX_TEXTURE_MAPS) base = (float)(4 + uber_pick(9)) / 16, across /= 8, down /= 8;  // 0 to 1.
        for (int v = 0; v < 4; v++) {
          float value = base + across * corner[v][0] + down * corner[v][1];
          if (c < MAX_TEXTURE_MAPS && i < 3) uv[v][c][i] = value;
          else if (c >= MAX_TEXTURE_MAPS) color[v][c - MAX_TEXTURE_MAPS][i] = value;
        }
      }
    }
    for (int v = 0; v < 4; v++) depth[v] = 0.5f + corner[v][0] / 8 + corner[v][1] / 16;
    feeding(own, uv, color, depth, feed_own, sizeof feed_own);
    feeding(uber, uv, color, depth, feed_uber, sizeof feed_uber);
    TevValues values;
    random_values(&values);
    GxUberBlock block;
    VertexKey none;
    memset(&none, 0, sizeof none);
    if (!gx_uber_pack(&key, &none, &block)) { fprintf(stderr, "key %d: doesn't pack\n", n); return 1; }
    const void *blocks[GX_CONSTANT_BLOCKS] = {0};
    size_t bytes[GX_CONSTANT_BLOCKS] = {0};
    blocks[CONSTANTS_PIXEL] = &values, bytes[CONSTANTS_PIXEL] = sizeof values;
    blocks[CONSTANTS_UBER] = &block, bytes[CONSTANTS_UBER] = sizeof block;
    @autoreleasepool {
      draw(function_of(GX_STAGE_VERTEX, feed_own), function_of(GX_STAGE_FRAGMENT, own), 2, nil, nil, 4, blocks, bytes, a);
      draw(function_of(GX_STAGE_VERTEX, feed_uber), uber_functions[variant], 2, nil, nil, 4, blocks, bytes, b);
    }
    // A step of one in 255 where a value sits exactly halfway between two (x.5 before the rounding a
    // stage or the output makes) is the two compilers' order of adding, not a different sum: as the GPU's
    // own compiler may order two shaders' arithmetic differently anyway. Such keys count as the same while
    // the steps are few; any bigger difference counts at once.
    int first, coarse = differing(a, b, VALUES, 1.01f / 255, &first), count = 0;
    if (!coarse) {
      double before = worst;
      long counted = compared;
      int fine = differing(a, b, VALUES, 1e-5f, &first);
      compared = counted, worst = fmax(before, worst);
      if (fine) halfway_keys++;
      if (fine * 8 > VALUES) count = fine;
    } else {
      count = coarse;
    }
    if (getenv("UBER_SHOW") && atoi(getenv("UBER_SHOW")) == n) fprintf(stderr, "%s\n", own);
    if (count) {
      bad_keys++;
      printf("key %d (variant %d, %d stages): %d values differ, first at pixel %d.%d: %.6f vs %.6f\n", n, variant, key.stages, count, first / 4,
             first % 4, a[first], b[first]);
    }
  }
  printf("fragment: %d keys, %d differ (%d more by single halfway steps only); variants", keys, bad_keys, halfway_keys);
  for (int v = 0; v < GX_UBER_VARIANTS; v++) printf(" %d", variants_seen[v]);
  printf("; %ld values compared, worst %.3g\n", compared, worst);
  return bad_keys != 0;
}

// ---- vertex ----

// The key's coordinates and colors that its fragment side reads, ten slots of four, in three passes.
static void dumping(const char *vertex_text, const VertexKey *key, int pass, char *out, size_t room) {
  ShaderText text = {out, 0, room};
  for (const char *at = vertex_text; (at = strstr(at, "GX_VARYING(")); at++) {
    int location, size;
    char name[64];
    if (sscanf(at, "GX_VARYING(%d) out vec%d %63[a-z_0-9]", &location, &size, name) != 3) continue;
    gx_text_add(&text, "GX_VARYING(%d) in vec%d %s;\n", location, size, name);
  }
  for (int t = 0; t < 4; t++) gx_text_add(&text, "layout(location = %d) out vec4 out%d;\n", t, t);
  gx_text_add(&text, "void main() {\n");
  for (int t = 0; t < 4; t++) {
    int slot = pass * 4 + t;
    if (slot < MAX_TEXTURE_MAPS && (key->coordinates_read & (1u << slot))) {
      char third[32] = "0.0";
      if (key->coordinates_projected & (1u << slot)) snprintf(third, sizeof third, "v_uv%d.z", slot);
      gx_text_add(&text, "  out%d = vec4(v_uv%d.xy, %s, 0.0);\n", t, slot, third);
    } else if (slot >= MAX_TEXTURE_MAPS && slot < MAX_TEXTURE_MAPS + 2 && (key->channels_read & (1u << (slot - MAX_TEXTURE_MAPS)))) {
      gx_text_add(&text, "  out%d = v_color%d;\n", t, slot - MAX_TEXTURE_MAPS);
    } else {
      gx_text_add(&text, "  out%d = vec4(0.0);\n", t);
    }
  }
  gx_text_add(&text, "}\n");
}

typedef struct { float position[4][4], material[2][4], ambient[2][4]; int32_t post_index[2][4]; float cached[3][4], expand[4]; } DrawBlock;
typedef struct { float color[4], cosine[4], distance[4], position[4], direction[4]; } LightBlock;

static int vertex_test(int keys) {
  static char own[TEXT], uber[TEXT], dump_own[TEXT], dump_uber[TEXT];
  enum { VALUES = 4 * SIZE * SIZE * 4 + SIZE * SIZE };  // Four targets, then depth.
  static float a[3][VALUES], b[3][VALUES];
  ShaderText u = {uber, 0, sizeof uber};
  gx_uber_write_vertex(&u);
  id<MTLFunction> uber_function = function_of(GX_STAGE_VERTEX, uber);
  MTLVertexDescriptor *layout = [MTLVertexDescriptor vertexDescriptor];
  struct { int location, components, bytes; size_t offset; } inputs[] = {
    {ATTRIBUTE_POSITION, 3, 0, offsetof(Vertex, position)}, {ATTRIBUTE_NORMAL, 3, 0, offsetof(Vertex, normal)},
    {ATTRIBUTE_COLOR, 4, 0, offsetof(Vertex, color)}, {ATTRIBUTE_COLOR + 1, 4, 0, offsetof(Vertex, color) + 16},
  };
  static const MTLVertexFormat floats[] = {[2] = MTLVertexFormatFloat2, [3] = MTLVertexFormatFloat3, [4] = MTLVertexFormatFloat4};
  for (unsigned i = 0; i < sizeof inputs / sizeof inputs[0]; i++) {
    layout.attributes[inputs[i].location].format = floats[inputs[i].components];
    layout.attributes[inputs[i].location].offset = inputs[i].offset;
    layout.attributes[inputs[i].location].bufferIndex = GX_METAL_VERTICES;
  }
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) {
    layout.attributes[ATTRIBUTE_UV + i].format = MTLVertexFormatFloat2;
    layout.attributes[ATTRIBUTE_UV + i].offset = offsetof(Vertex, uv) + (size_t)i * 8;
    layout.attributes[ATTRIBUTE_UV + i].bufferIndex = GX_METAL_VERTICES;
  }
  for (int i = 0; i < ATTRIBUTE_MATRIX_GROUPS; i++) {
    layout.attributes[ATTRIBUTE_MATRICES + i].format = MTLVertexFormatUChar4;
    layout.attributes[ATTRIBUTE_MATRICES + i].offset = offsetof(Vertex, matrix) + (size_t)i * 4;
    layout.attributes[ATTRIBUTE_MATRICES + i].bufferIndex = GX_METAL_VERTICES;
  }
  layout.layouts[GX_METAL_VERTICES].stride = sizeof(Vertex);
  int bad_keys = 0;
  for (int n = 0; n < keys; n++) {
    VertexKey key;
    uber_random_vertex(&key);
    if (!gx_uber_vertex_ok(&key)) { fprintf(stderr, "key %d: doesn't fit\n", n); return 1; }
    ShaderText text = {own, 0, sizeof own};
    gx_transform_write_shader(&key, &text);
    // Values: the position's matrix is the identity at a random place, so the triangle covers the square.
    static float rows[66][4], post[66][4], normal_rows[66][4];
    for (int r = 0; r < 66; r++) for (int c = 0; c < 4; c++) rows[r][c] = random_float(-1, 1), post[r][c] = random_float(-1, 1), normal_rows[r][c] = random_float(-1, 1);
    // Some matrices' third rows 0: coordinates whose third value is 0 (the rule for those, K_THIRD_VARIES).
    for (int r = 0; r + 2 < 66; r += 3) {
      if (!uber_pick(4)) memset(rows[r + 2], 0, sizeof rows[r + 2]);
      if (!uber_pick(4)) memset(post[r + 2], 0, sizeof post[r + 2]);
    }
    int at = 3 * uber_pick(20);
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) rows[at + r][c] = r == c ? 1.0f : 0.0f;
    DrawBlock values;
    memset(&values, 0, sizeof values);
    for (int r = 0; r < 4; r++) values.position[r][r] = 1;
    // Depth from a projection's third row, kept inside the clip range, sometimes right at its ends (the clamps).
    for (int c = 0; c < 2; c++) values.position[2][c] = random_float(-0.1f, 0.1f);
    values.position[2][2] = random_float(-0.3f, 0.3f), values.position[2][3] = uber_pick(4) ? random_float(-0.6f, 0.2f) : 0.0f;
    for (int ch = 0; ch < 2; ch++) for (int c = 0; c < 4; c++) values.material[ch][c] = random_float(0, 1), values.ambient[ch][c] = random_float(0, 1);
    for (int i = 0; i < MAX_TEXTURE_MAPS; i++) values.post_index[i / 4][i % 4] = uber_pick(64);
    for (int i = 0; i < 3; i++) for (int c = 0; c < 3; c++) values.cached[i][c] = random_float(-1, 1);
    values.expand[0] = random_float(0, 0.1f), values.expand[1] = random_float(0, 0.1f);
    LightBlock lights[8];
    for (int l = 0; l < 8; l++) {
      for (int c = 0; c < 4; c++) lights[l].color[c] = random_float(0, 1);
      for (int c = 0; c < 3; c++) {
        lights[l].cosine[c] = random_float(-1, 1), lights[l].distance[c] = random_float(0.1f, 1), lights[l].position[c] = random_float(-3, 3);
        lights[l].direction[c] = random_float(-1, 1);
      }
      lights[l].cosine[3] = lights[l].distance[3] = lights[l].position[3] = lights[l].direction[3] = 0;
    }
    Vertex vertices[3];
    static const float corners[3][2] = {{-1, -1}, {3, -1}, {-1, 3}};
    for (int v = 0; v < 3; v++) {
      Vertex *w = &vertices[v];
      memset(w, 0, sizeof *w);
      w->position[0] = corners[v][0], w->position[1] = corners[v][1], w->position[2] = -0.5f;
      for (int c = 0; c < 3; c++) w->normal[c] = random_float(-1, 1);
      for (int ch = 0; ch < 2; ch++) for (int c = 0; c < 4; c++) w->color[ch][c] = random_float(0, 1);
      for (int i = 0; i < MAX_TEXTURE_MAPS; i++) w->uv[i][0] = random_float(-2, 2), w->uv[i][1] = random_float(-2, 2);
      w->matrix[0] = (uint8_t)at;
      for (int i = 1; i < VERTEX_MATRIX_SLOTS; i++) w->matrix[i] = (uint8_t)(uber_pick(4) ? 3 * uber_pick(21) : 60);
      w->matrix[VERTEX_CORNER] = (uint8_t)(uber_pick(3) | uber_pick(3) << 2);
    }
    GxUberBlock block;
    TevKey one;
    memset(&one, 0, sizeof one);
    one.stages = 1;
    if (!gx_uber_pack(&one, &key, &block)) { fprintf(stderr, "key %d: doesn't pack\n", n); return 1; }
    const void *blocks[GX_CONSTANT_BLOCKS] = {0};
    size_t bytes[GX_CONSTANT_BLOCKS] = {0};
    blocks[CONSTANTS_DRAW] = &values, bytes[CONSTANTS_DRAW] = sizeof values;
    blocks[CONSTANTS_MATRICES] = rows, bytes[CONSTANTS_MATRICES] = sizeof rows;
    blocks[CONSTANTS_POST] = post, bytes[CONSTANTS_POST] = sizeof post;
    blocks[CONSTANTS_NORMALS] = normal_rows, bytes[CONSTANTS_NORMALS] = sizeof normal_rows;
    blocks[CONSTANTS_LIGHTS] = lights, bytes[CONSTANTS_LIGHTS] = sizeof lights;
    blocks[CONSTANTS_UBER] = &block, bytes[CONSTANTS_UBER] = sizeof block;
    int count = 0, first = -1, pass_first = 0;
    @autoreleasepool {
      id<MTLBuffer> buffer = [device newBufferWithBytes:vertices length:sizeof vertices options:MTLResourceStorageModeShared];
      id<MTLFunction> own_function = function_of(GX_STAGE_VERTEX, own);
      for (int pass = 0; pass < 3; pass++) {
        dumping(own, &key, pass, dump_own, sizeof dump_own);
        dumping(uber, &key, pass, dump_uber, sizeof dump_uber);
        draw(own_function, function_of(GX_STAGE_FRAGMENT, dump_own), 4, layout, buffer, 3, blocks, bytes, a[pass]);
        draw(uber_function, function_of(GX_STAGE_FRAGMENT, dump_uber), 4, layout, buffer, 3, blocks, bytes, b[pass]);
        int f, c = differing(a[pass], b[pass], VALUES, 1e-5f, &f);
        for (int i = 0; i < 4 * SIZE * SIZE * 4; i++) covered += a[pass][i] != -7.0f, live += a[pass][i] != -7.0f && a[pass][i] != 0.0f;
        if (c && first < 0) first = f, pass_first = pass;
        count += c;
      }
    }
    if (count) {
      bad_keys++;
      int slot = pass_first * 4 + first / (SIZE * SIZE * 4);
      printf("vertex key %d: %d values differ, first in slot %d: %.6f vs %.6f\n", n, count, slot, a[pass_first][first], b[pass_first][first]);
    }
  }
  printf("vertex: %d keys, %d differ; %ld values compared (%ld drawn, %ld of them not 0), worst %.3g\n", keys, bad_keys, compared, covered, live, worst);
  return bad_keys != 0 || live < compared / 20;  // Nothing drawn would compare equal too.
}

// bench: what the fragment ubershader costs against each key's own, on this GPU: a 1024 by 1024 square drawn
// 32 times by each, the fastest of 3 tries. Relative numbers only (another GPU, another compiler than a console's).
static double timed(id<MTLRenderPipelineState> pipeline, const void *const *blocks, const size_t *block_bytes, id<MTLTexture> __strong *colors) {
  double best = 1e9;
  for (int attempt = 0; attempt < 3; attempt++) {
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    for (int t = 0; t < 2; t++) {
      pass.colorAttachments[t].texture = colors[t], pass.colorAttachments[t].loadAction = MTLLoadActionDontCare;
      pass.colorAttachments[t].storeAction = MTLStoreActionStore;
    }
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    [encoder setRenderPipelineState:pipeline];
    for (int b = 0; b < GX_CONSTANT_BLOCKS; b++) {
      if (!blocks[b]) continue;
      [encoder setVertexBytes:blocks[b] length:block_bytes[b] atIndex:GX_METAL_FIRST_BLOCK + b];
      [encoder setFragmentBytes:blocks[b] length:block_bytes[b] atIndex:GX_METAL_FIRST_BLOCK + b];
    }
    for (int m = 0; m < MAX_TEXTURE_MAPS; m++) [encoder setFragmentTexture:maps[m] atIndex:m], [encoder setFragmentSamplerState:samplers[m] atIndex:m];
    for (int i = 0; i < 32; i++) [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    best = fmin(best, (commands.GPUEndTime - commands.GPUStartTime) * 1000 / 32);
  }
  return best;
}

static int compare_doubles(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

static int bench(int keys) {
  static char own[TEXT], uber[TEXT], feed_own[TEXT], feed_uber[TEXT];
  id<MTLTexture> colors[2];
  for (int t = 0; t < 2; t++) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:1024 height:1024 mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget, d.storageMode = MTLStorageModePrivate;
    colors[t] = [device newTextureWithDescriptor:d];
  }
  double *ratios = malloc(keys * sizeof *ratios), own_total = 0, uber_total = 0;
  for (int n = 0; n < keys; n++) {
    TevKey key;
    uber_random_tev(&key, 0);
    key.early_depth = 0;  // No depth target here.
    int variant = gx_uber_fragment_variant(&key);
    ShaderText text = {own, 0, sizeof own}, u = {uber, 0, sizeof uber};
    gx_tev_write_shader(&key, 0, &text), exposing(own);
    gx_uber_write_fragment(variant, &u), exposing(uber);
    float uv[4][MAX_TEXTURE_MAPS][3], color[4][2][4], depth[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    for (int v = 0; v < 4; v++) {
      for (int c = 0; c < MAX_TEXTURE_MAPS; c++) uv[v][c][0] = random_float(-2, 2), uv[v][c][1] = random_float(-2, 2), uv[v][c][2] = random_float(0.5f, 2);
      for (int c = 0; c < 2; c++) for (int i = 0; i < 4; i++) color[v][c][i] = random_float(0, 1);
    }
    feeding(own, uv, color, depth, feed_own, sizeof feed_own);
    feeding(uber, uv, color, depth, feed_uber, sizeof feed_uber);
    TevValues values;
    random_values(&values);
    GxUberBlock block;
    VertexKey none;
    memset(&none, 0, sizeof none);
    gx_uber_pack(&key, &none, &block);
    const void *blocks[GX_CONSTANT_BLOCKS] = {0};
    size_t bytes[GX_CONSTANT_BLOCKS] = {0};
    blocks[CONSTANTS_PIXEL] = &values, bytes[CONSTANTS_PIXEL] = sizeof values;
    blocks[CONSTANTS_UBER] = &block, bytes[CONSTANTS_UBER] = sizeof block;
    double ms[2];
    @autoreleasepool {
      for (int which = 0; which < 2; which++) {
        MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
        p.vertexFunction = function_of(GX_STAGE_VERTEX, which ? feed_uber : feed_own);
        p.fragmentFunction = function_of(GX_STAGE_FRAGMENT, which ? uber : own);
        for (int t = 0; t < 2; t++) {
          // Blended, so every one of the 32 is shaded: a tiled GPU leaves out what an opaque draw covers.
          p.colorAttachments[t].pixelFormat = MTLPixelFormatRGBA16Float, p.colorAttachments[t].blendingEnabled = YES;
          p.colorAttachments[t].sourceRGBBlendFactor = p.colorAttachments[t].destinationRGBBlendFactor = MTLBlendFactorOne;
          p.colorAttachments[t].sourceAlphaBlendFactor = p.colorAttachments[t].destinationAlphaBlendFactor = MTLBlendFactorOne;
        }
        NSError *failed = nil;
        id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:p error:&failed];
        if (!pipeline) { fprintf(stderr, "pipeline: %s\n", failed.localizedDescription.UTF8String); return 1; }
        ms[which] = timed(pipeline, blocks, bytes, colors);
      }
    }
    ratios[n] = ms[1] / ms[0], own_total += ms[0], uber_total += ms[1];
    printf("key %d (%d stages): own %.3f uber %.3f ms per 1M pixels, x%.2f\n", n, key.stages, ms[0], ms[1], ratios[n]);
  }
  qsort(ratios, keys, sizeof *ratios, compare_doubles);
  printf("bench: %d keys; per 1M pixels own %.3f uber %.3f ms (mean); uber/own median x%.2f, p10 x%.2f, p90 x%.2f\n", keys, own_total / keys,
         uber_total / keys, ratios[keys / 2], ratios[keys / 10], ratios[keys * 9 / 10]);
  free(ratios);
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 4) return 2;
  uber_random_state += strtoull(argv[3], 0, 10) * 0x2545f4914f6cdd1dull + 1;
  @autoreleasepool {
    device = MTLCreateSystemDefaultDevice();
    if (!device) { printf("no metal device\n"); return 4; }
    queue = [device newCommandQueue];
    depth_target = target_texture(MTLPixelFormatDepth32Float);
    make_maps();
    int failed = !strcmp(argv[1], "fragment") ? fragment_test(atoi(argv[2])) : !strcmp(argv[1], "vertex") ? vertex_test(atoi(argv[2]))
               : !strcmp(argv[1], "bench") ? bench(atoi(argv[2])) : 2;
    printf(failed ? "FAILED\n" : "ok\n");
    return failed;
  }
}
