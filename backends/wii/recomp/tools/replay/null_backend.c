// WII_RECOMP_RENDERER=null: a backend with no GPU, for timing the graphics files' own work
// (command parsing, vertices, colour stages, textures) with `--repeat`. It keeps the CPU side
// a GPU backend has and the Switch's deko3d one does on each call (gx_deko.c): values for
// shaders compared and copied when changed, vertices copied into a ring, texels copied into
// a staging ring. Nothing is drawn, so no frame is saved and read-backs come back empty.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"

struct GxTexture {
  uint32_t width, height, levels;
};

enum { VERTEX_RING = 8u << 20, STAGING_RING = 16u << 20 };
static uint8_t *vertex_ring, *staging_ring;
static size_t vertex_bytes, vertex_used, staging_used;
static struct { size_t bytes; uint8_t data[GX_CONSTANT_BYTES]; int dirty; } blocks[GX_CONSTANT_BLOCKS];
static GxRenderState state_wanted;
static GxShader program_count;

static void window_prepare(void) {}
static void window_ready(struct GLFWwindow *window) { (void)window; }
static void start(const GxAttribute *attributes, int attribute_count, size_t bytes) {
  (void)attributes, (void)attribute_count;
  vertex_bytes = bytes;
  if (!vertex_ring) vertex_ring = malloc(VERTEX_RING), staging_ring = malloc(STAGING_RING);
  if (!vertex_ring || !staging_ring) {
    fprintf(stderr, "null backend: no memory for its rings\n");
    exit(1);
  }
}
static GxStage stage_compile(int kind, const char *text) {
  (void)kind, (void)text;
  return 1;
}
static GxShader shader_link(GxStage vertex, GxStage fragment) {
  (void)vertex, (void)fragment;
  return ++program_count;
}
static void shader_use(GxShader shader) { (void)shader; }
static void constants_send(int index, const void *data, size_t bytes) {
  if (index < 0 || index >= GX_CONSTANT_BLOCKS || bytes > GX_CONSTANT_BYTES) return;
  if (blocks[index].bytes == bytes && !memcmp(blocks[index].data, data, bytes)) return;
  memcpy(blocks[index].data, data, bytes);
  blocks[index].bytes = bytes, blocks[index].dirty = 1;
}
static void render_state(const GxRenderState *state) {
  if (memcmp(&state_wanted, state, sizeof *state)) state_wanted = *state;
}
static void viewport(const GxViewport *v) { (void)v; }
static void scissor(const GxRectangle *area) { (void)area; }
static GxTexture *texture_create(void) { return calloc(1, sizeof(GxTexture)); }
static void texture_upload(GxTexture *texture, uint32_t width, uint32_t height, uint32_t levels, const uint8_t *rgba) {
  size_t bytes = 0;
  for (uint32_t level = 0; level < levels; level++) {
    uint32_t w = width >> level ? width >> level : 1, h = height >> level ? height >> level : 1;
    bytes += (size_t)w * h * 4;
  }
  if (bytes > STAGING_RING) return;
  if (staging_used + bytes > STAGING_RING) staging_used = 0;
  memcpy(staging_ring + staging_used, rgba, bytes);
  staging_used += bytes;
  texture->width = width, texture->height = height, texture->levels = levels;
}
static void texture_bind(int map, GxTexture *texture, const GxSampling *sampling) { (void)map, (void)texture, (void)sampling; }
static void vertices_send(const void *vertices, int count) {
  size_t bytes = (size_t)count * vertex_bytes;
  if (count <= 0 || bytes > VERTEX_RING) return;
  if (vertex_used + bytes > VERTEX_RING) vertex_used = 0;
  memcpy(vertex_ring + vertex_used, vertices, bytes);
  vertex_used += bytes;
}
static void draw(int primitive, int count) {
  (void)primitive, (void)count;
  for (int i = 0; i < GX_CONSTANT_BLOCKS; i++) blocks[i].dirty = 0;  // As bound for this draw.
}
static void clear(const GxClear *c) { (void)c; }
static void copy_color(GxTexture *to, const GxRectangle *from, int width, int height, GxChannels channels, int smooth) {
  (void)from, (void)channels, (void)smooth;
  to->width = (uint32_t)width, to->height = (uint32_t)height, to->levels = 1;
}
static void copy_depth(GxTexture *to, const GxRectangle *from, int width, int height) {
  (void)from;
  to->width = (uint32_t)width, to->height = (uint32_t)height, to->levels = 1;
}
static void present(const GxRectangle *from) { (void)from; }
static unsigned read_texture(GxTexture *texture, int width, int height, int smooth) {
  (void)texture, (void)width, (void)height, (void)smooth;
  return 0;
}
static unsigned read_picture(int depth, const GxRectangle *area) {
  (void)depth, (void)area;
  return 0;
}
static int read_ready(unsigned ticket) {
  (void)ticket;
  return 1;
}
static const void *read_finish(unsigned ticket, int *width, int *height) {
  (void)ticket;
  *width = 0, *height = 0;
  return 0;
}
static void poke(int depth, int x, int y, int width, uint32_t rgba, float depth_value) {
  (void)depth, (void)x, (void)y, (void)width, (void)rgba, (void)depth_value;
}

const GxBackend gx_backend_null = {
  .name = "null",
  .window_prepare = window_prepare,
  .window_ready = window_ready,
  .start = start,
  .stage_compile = stage_compile,
  .shader_link = shader_link,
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
  .present = present,
  .read_texture = read_texture,
  .read_picture = read_picture,
  .read_ready = read_ready,
  .read_finish = read_finish,
  .poke = poke,
};
