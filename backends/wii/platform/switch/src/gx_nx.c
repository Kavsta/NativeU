// SPDX-License-Identifier: MPL-2.0
// Switch: the Horizon graphics backend, step 1 (gx_backend.h).
//
// Nothing is drawn yet: every draw is accepted and dropped, and each picture the game
// presents shows as a plain screen whose shade steps with the present count, so a boot
// shows on screen and in the log ("present N"). What it does keep is every shader text the
// game's colour stages ask for: each one, once, goes to NX_WII_ROOT/glsl/<key>.<v|f>.glsl.
// Those are the input of the offline shader build (Horizon has no shader compiler at run
// time): GLSL -> uam -> DKSH on the build machine, as the Wii U port does
// (platform/switch/tools/nx_dksh_build --glsl), and the deko3d backend, step 2, loads DKSH by
// the same key. TODO(switch): the deko3d backend itself.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>

#include "../../../recomp/runtime/gx_backend.h"
#include "nx_dev.h"
#include "nx_wii.h"

struct GxTexture {
  uint32_t width, height;
};

enum { MOST_STAGES = 65536, MOST_SHADERS = 65536 };
static uint64_t stage_keys[MOST_STAGES];
static unsigned stage_count, shader_count, dumped;
static int dump_glsl = -1;
static Framebuffer framebuffer;
static int framebuffer_made;
static uint64_t presents, draws, last_report_tick;


// Also the deko3d backend's (gx_deko.c), for a text its shader pack lacks.
void nx_wii_dump_glsl(int kind, uint64_t key, const char *text) {
  nx_wii_shader_report(nx_wii_out_dir, NX_WII_ROOT, key, kind == GX_STAGE_VERTEX, text);
  if (dump_glsl < 0) {
    const char *wanted = getenv("NX_WII_DUMP_GLSL");
    dump_glsl = !wanted || wanted[0] != '0';
    if (dump_glsl) mkdir(NX_WII_ROOT "/glsl", 0777);
  }
  if (!dump_glsl) return;
  char path[320];
  // Also into the nxremote run folder, which the agent pulls (flat), so the next pack can have it:
  // every run, even when an earlier run already left it in NX_WII_ROOT/glsl (callers ask once a key a run).
  if (strcmp(nx_wii_out_dir, NX_WII_ROOT) && nx_wii_run_glsl_path(path, sizeof path, nx_wii_out_dir, key, kind == GX_STAGE_VERTEX) > 0) {
    FILE *copy = fopen(path, "wb");
    if (copy) {
      fputs(text, copy);
      fclose(copy);
    }
  }
  snprintf(path, sizeof path, NX_WII_ROOT "/glsl/%016llx.%c.glsl", (unsigned long long)key, kind == GX_STAGE_VERTEX ? 'v' : 'f');
  FILE *existing = fopen(path, "rb");
  if (existing) { fclose(existing); return; }
  FILE *file = fopen(path, "wb");
  if (!file) return;
  fputs(text, file);
  fclose(file);
  dumped++;
}

static void window_prepare(void) {}

static void window_ready(struct GLFWwindow *window) {
  (void)window;
  if (R_FAILED(framebufferCreate(&framebuffer, nwindowGetDefault(), 1280, 720, PIXEL_FORMAT_RGBA_8888, 2))) {
    nx_wii_log("graphics: no framebuffer");
    return;
  }
  framebufferMakeLinear(&framebuffer);
  framebuffer_made = 1;
  nx_wii_log("graphics: nx backend step 1 (no drawing; shader texts kept)");
}

static void start(const GxAttribute *attributes, int attribute_count, size_t vertex_bytes) {
  (void)attributes, (void)attribute_count;
  nx_wii_log("graphics: %d vertex attributes, %zu bytes a vertex at most", attribute_count, vertex_bytes);
}

static GxStage stage_compile(int kind, const char *text) {
  uint64_t key = nx_glsl_key(kind, text);
  for (unsigned i = 0; i < stage_count; i++) {
    if (stage_keys[i] == key) return i + 1;
  }
  if (stage_count == MOST_STAGES) return 1;
  stage_keys[stage_count++] = key;
  nx_wii_dump_glsl(kind, key, text);
  return stage_count;
}

static GxShader shader_link(GxStage vertex, GxStage fragment) {
  (void)vertex, (void)fragment;
  return shader_count < MOST_SHADERS ? ++shader_count : MOST_SHADERS;
}

static void shader_use(GxShader shader) { (void)shader; }
static void constants_send(int block, const void *data, size_t bytes) { (void)block, (void)data, (void)bytes; }
static void render_state(const GxRenderState *state) { (void)state; }
static void viewport(const GxViewport *viewport) { (void)viewport; }
static void scissor(const GxRectangle *scissor) { (void)scissor; }
static GxTexture *texture_create(void) { return calloc(1, sizeof(GxTexture)); }
static void texture_upload(GxTexture *texture, uint32_t width, uint32_t height, uint32_t levels, const uint8_t *rgba) {
  (void)levels, (void)rgba;
  texture->width = width, texture->height = height;
}
static void texture_bind(int map, GxTexture *texture, const GxSampling *sampling) { (void)map, (void)texture, (void)sampling; }
static void vertices_send(const void *vertices, int count) { (void)vertices, (void)count; }
static void draw(int primitive, int count) { (void)primitive, (void)count; draws++; }
static void clear(const GxClear *clear) { (void)clear; }
static void copy_color(GxTexture *to, const GxRectangle *from, int width, int height, GxChannels channels, int smooth) {
  (void)from, (void)channels, (void)smooth;
  to->width = (uint32_t)width, to->height = (uint32_t)height;
}
static void copy_depth(GxTexture *to, const GxRectangle *from, int width, int height) {
  (void)from;
  to->width = (uint32_t)width, to->height = (uint32_t)height;
}

static void present(const GxRectangle *from) {
  (void)from;
  presents++;
  if (framebuffer_made) {
    uint32_t stride;
    uint32_t *pixels = framebufferBegin(&framebuffer, &stride);
    uint8_t shade = (uint8_t)(32 + (presents & 63) * 3);
    uint32_t color = 0xff000000u | (uint32_t)shade << 16 | 0x2000u | 0x40u;  // ABGR: a blue that steps.
    for (uint32_t y = 0; y < 720; y++) {
      uint32_t *row = pixels + y * (stride / 4);
      for (uint32_t x = 0; x < 1280; x++) row[x] = color;
    }
    framebufferEnd(&framebuffer);
  }
  uint64_t now = armGetSystemTick();
  if (presents == 1 || now - last_report_tick >= armNsToTicks(5000000000ull)) {
    nx_wii_log_soon("present %llu: %llu draws so far, %u stage texts (%u written), %u programs", (unsigned long long)presents,
               (unsigned long long)draws, stage_count, dumped, shader_count);
    last_report_tick = now;
  }
}

static unsigned read_texture(GxTexture *texture, int width, int height, int smooth) {
  (void)texture, (void)width, (void)height, (void)smooth;
  return 0;
}
static unsigned read_picture(int depth, const GxRectangle *area) { (void)depth, (void)area; return 0; }
static int read_ready(unsigned ticket) { (void)ticket; return 1; }
static const void *read_finish(unsigned ticket, int *width, int *height) {
  (void)ticket;
  *width = 0, *height = 0;
  return 0;
}
static void poke(int depth, int x, int y, int width, uint32_t rgba, float depth_value) {
  (void)depth, (void)x, (void)y, (void)width, (void)rgba, (void)depth_value;
}

const GxBackend gx_backend_nx = {
  .name = "nx",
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
