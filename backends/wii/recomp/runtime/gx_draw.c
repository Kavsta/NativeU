#include <pthread.h>
// Turns the game's drawing registers into what a backend needs. Colors are worked out
// in gx_tev.c, and nothing here knows which graphics API is doing the work.
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cpu_log.h"
#include "gx_zones.h"
#include "debug.h"
#include "debug.h"
#include "gx_tint.h"
#include "gx_backend.h"
#include "gx_hash.h"
#include "gx_inspect.h"
#include "hud.h"
#include "memory_watch.h"
#include "title.h"

enum {
  BP_GEN_MODE = 0x00, Z_FREEZE_BIT = 19, BP_SCISSOR_FIRST = 0x20, BP_SCISSOR_LAST = 0x21, BP_Z_MODE = 0x40, BP_BLEND = 0x41, BP_CONSTANT_ALPHA = 0x42,
  CONSTANT_ALPHA_ENABLE_BIT = 8, BP_CLEAR_COLOR_AR = 0x4f, BP_CLEAR_COLOR_GB = 0x50, BP_CLEAR_DEPTH = 0x51, BP_SCISSOR_OFFSET = 0x59,
  BP_TEXTURE_MODE_LOW = 0x80, BP_TEXTURE_MODE_HIGH = 0xa0, BP_TEXTURE_LIMITS_LOW = 0x84, BP_TEXTURE_LIMITS_HIGH = 0xa4,
  BP_TEXTURE_CACHE_LOW = 0x8c, BP_TEXTURE_CACHE_HIGH = 0xac, CACHE_MANAGED_BIT = 21,
  MODE_MAGNIFY_BIT = 4, MODE_MIP_SHIFT = 5, MODE_MINIFY_BIT = 7, MODE_EDGE_LEVEL_BIT = 8, MODE_ANISOTROPY_SHIFT = 19, MODE_LEVEL_CLAMP_BIT = 21,
  MIP_FILTER_NONE = 0, MIP_FILTER_LINEAR = 2, WRAP_MODES = 3,
  XF_VIEWPORT = 0x101a, VIEWPORT_Z_RANGE = 2, VIEWPORT_FAR = 5, DEPTH_STEPS = 16777216, VERTICES_PER_QUAD = 4,
  CACHE_SLOTS = 4096, CACHE_SLOT_SHIFT = 20, CACHE_PROBES = 16, BLEND_SUBTRACT_BIT = 11, LOGIC_ENABLE_BIT = 1, LOGIC_MODE_SHIFT = 12,
  LOGIC_NOOP = 5, BP_PIXEL_FORMAT = 0x43, PIXEL_FORMAT_MASK = 7, PIXEL_FORMAT_RGBA6 = 1, PIXEL_FORMAT_DEPTH = 3, PIXEL_FORMAT_UNSEEN = 8, BP_LINE_POINT_SIZE = 0x22, POINT_SIZE_SHIFT = 8, LINE_OFFSET_SHIFT = 16, POINT_OFFSET_SHIFT = 19, ASPECT_ADJUST_BIT = 22,
  BP_COORDINATE_SCALE = 0x30, LINE_OFFSET_BIT = 18, POINT_OFFSET_BIT = 19, SIXTHS = 6, EXPAND_LINES = 1, EXPAND_POINTS = 2,
  EXPANDED_QUADS = MAX_VERTICES / VERTICES_PER_QUAD,
  BP_TEXTURE_ADDRESS = 0x94, BP_TEXTURE_ADDRESS_HIGH = 0xb4, BP_TEXTURE_IMAGE = 0x88, BP_TEXTURE_IMAGE_HIGH = 0xa8,
  BP_TEXTURE_PALETTE = 0x98, BP_TEXTURE_PALETTE_HIGH = 0xb8, MAX_ATTRIBUTES = 16,
};

static unsigned frames;

int gx_scale_numerator = 2, gx_scale_denominator = 1;
int gx_shaders_live;
static int scale_asked;  // WII_RECOMP_SCALE set it, so a title's own doesn't.

// Read before anything is drawn, as every picture and copy is made at this size. From 1,
// the Wii's own, to 4; 2 keeps a heavy scene within reach of a small graphics chip.
__attribute__((constructor)) static void choose_scale(void) {
  const char *asked = getenv("WII_RECOMP_SCALE");
  int numerator = 0, denominator = 1;
  if (!asked) return;
  if (sscanf(asked, "%d/%d", &numerator, &denominator) < 1 || denominator < 1 || numerator < denominator || numerator > 4 * denominator) {
    fprintf(stderr, "WII_RECOMP_SCALE=%s isn't a scale from 1 to 4, such as 2 or 5/2, so it stays at %d\n", asked, gx_scale_numerator);
    return;
  }
  gx_scale_numerator = numerator, gx_scale_denominator = denominator;
  scale_asked = 1;
}

// A game built with add_game.py --scale draws at its own size, unless WII_RECOMP_SCALE says otherwise.
void gx_choose_scale(void) {
  if (scale_asked || !title || !title->scale_numerator) return;
  gx_scale_numerator = title->scale_numerator, gx_scale_denominator = title->scale_denominator;
  fprintf(stderr, "picture: this game is drawn at %d/%d of the Wii's size, as it was built to be\n", gx_scale_numerator, gx_scale_denominator);
}
unsigned gx_frame_number(void) { return frames; }

typedef struct {
  int used;
  uint32_t address, image, palette;
  uint64_t colors;  // A paletted image's colors (gx_palette_identity): each set is a texture of its own.
  TextureMemo memo;
  unsigned checked_frame;
  GxTexture *texture;
} CacheEntry;

static CacheEntry cache[CACHE_SLOTS];
static int started;

static void start(void) {
  GxAttribute attributes[MAX_ATTRIBUTES];
  int count = 0;
  attributes[count++] = (GxAttribute){ATTRIBUTE_POSITION, 3, GX_ATTRIBUTE_FLOAT, offsetof(Vertex, position)};
  attributes[count++] = (GxAttribute){ATTRIBUTE_NORMAL, 3, GX_ATTRIBUTE_FLOAT, offsetof(Vertex, normal)};
  for (int i = 0; i < 2; i++) attributes[count++] = (GxAttribute){ATTRIBUTE_COLOR + i, 4, GX_ATTRIBUTE_FLOAT, offsetof(Vertex, color) + (size_t)i * 4 * sizeof(float)};
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) attributes[count++] = (GxAttribute){ATTRIBUTE_UV + i, 2, GX_ATTRIBUTE_FLOAT, offsetof(Vertex, uv) + (size_t)i * 2 * sizeof(float)};
  for (int i = 0; i < ATTRIBUTE_MATRIX_GROUPS; i++) attributes[count++] = (GxAttribute){ATTRIBUTE_MATRICES + i, 4, GX_ATTRIBUTE_BYTE, offsetof(Vertex, matrix) + (size_t)i * 4};
  gx_backend->start(attributes, count, sizeof(Vertex));
  started = 1;
  gx_bounding_box_started();
  gx_recipes_start();
  // The hashes gx_texture.c and gx_shader.c take (gx_hash.c), said only when one isn't the usual.
  if (gx_fast_texture_hash() || gx_fast_key_hash()) {
    fprintf(stderr, "graphics: hashes: textures %s, shader keys %s\n", gx_fast_texture_hash() ? "8 bytes a place" : "1 byte a place",
            gx_fast_key_hash() ? "8 bytes a step" : "1 byte a step");
    if (gx_fast_texture_hash() && gx_texture_hash_places() != 4096) fprintf(stderr, "graphics: hashes: %u texture places\n", gx_texture_hash_places());
  }
  gx_shaders_live = 1;
}

// Finds a texture's slot by what identifies it, and starts using a free one if new.
static uint32_t cache_slot(uint32_t address, uint32_t image, uint32_t palette, uint64_t colors) {
  uint32_t mixed = (address ^ (image * 31u) ^ (palette * 131u) ^ (uint32_t)colors ^ (uint32_t)(colors >> 32)) * 2654435761u;
  uint32_t first = mixed >> CACHE_SLOT_SHIFT;
  for (uint32_t step = 0; step < CACHE_PROBES; step++) {
    uint32_t slot = (first + step) % CACHE_SLOTS;
    CacheEntry *entry = &cache[slot];
    if (!entry->used || (entry->address == address && entry->image == image && entry->palette == palette && entry->colors == colors)) {
      entry->used = 1;
      entry->address = address;
      entry->image = image;
      entry->palette = palette;
      entry->colors = colors;
      return slot;
    }
  }
  cache[first].address = address;
  cache[first].image = image;
  cache[first].palette = palette;
  cache[first].colors = colors;
  cache[first].checked_frame = 0;  // Another texture's slot now: what it holds isn't this one.
  return first;
}

static void report_unsupported_sampling(int map, uint32_t mode) {
  if ((mode >> MODE_LEVEL_CLAMP_BIT) & 1) debug_unsupported("gx.0x84_0x87_0xa4_0xa7_texture_mode_1", "texture level of detail clamp bit", (uint32_t)map);
  if ((gx.bp[map < 4 ? BP_TEXTURE_CACHE_LOW + map : BP_TEXTURE_CACHE_HIGH + map - 4] >> CACHE_MANAGED_BIT) & 1) debug_unsupported("vtx.tmem_preload", "texture preloaded to texture memory", (uint32_t)map);
}

// A wrap mode of 3 clamps, as Dolphin's tests found. With no mip filter only the full
// image is read, and when the largest level is below the smallest, the largest wins.
static void use_texture(int map, GxTexture *texture, int has_levels) {
  static const uint8_t wraps[4] = {GX_WRAP_CLAMP, GX_WRAP_REPEAT, GX_WRAP_MIRROR, GX_WRAP_CLAMP};
  uint32_t mode = gx.bp[map < 4 ? BP_TEXTURE_MODE_LOW + map : BP_TEXTURE_MODE_HIGH + map - 4];
  uint32_t limits = gx.bp[map < 4 ? BP_TEXTURE_LIMITS_LOW + map : BP_TEXTURE_LIMITS_HIGH + map - 4];
  uint32_t filter = (mode >> MODE_MIP_SHIFT) & 3;
  report_unsupported_sampling(map, mode);
  GxSampling sampling;
  memset(&sampling, 0, sizeof sampling);
  sampling.wrap_s = wraps[mode & 3];
  sampling.wrap_t = wraps[(mode >> 2) & 3];
  sampling.magnify_linear = (mode >> MODE_MAGNIFY_BIT) & 1;
  sampling.minify_linear = (mode >> MODE_MINIFY_BIT) & 1;
  // 1 and 2 allow 2 and 4 samples along a slope, as Dolphin's samplers do. 3 means none.
  uint32_t anisotropy = (mode >> MODE_ANISOTROPY_SHIFT) & 3;
  sampling.anisotropy = anisotropy == 3 ? 0 : (uint8_t)anisotropy;
  if (has_levels && filter != MIP_FILTER_NONE) {
    uint8_t smallest = limits & 255, largest = (limits >> 8) & 255;
    sampling.mip_mode = filter == MIP_FILTER_LINEAR ? GX_MIP_LINEAR : GX_MIP_NEAREST;
    sampling.min_level = smallest < largest ? smallest : largest;
    sampling.max_level = largest;
  }
  gx_backend->texture_bind(map, texture, &sampling);
}

static void bind_texture(int map) {
  uint32_t address = gx.bp[map < 4 ? BP_TEXTURE_ADDRESS + map : BP_TEXTURE_ADDRESS_HIGH + map - 4] & 0xffffff;
  uint32_t image = gx.bp[map < 4 ? BP_TEXTURE_IMAGE + map : BP_TEXTURE_IMAGE_HIGH + map - 4];
  uint32_t palette = gx.bp[map < 4 ? BP_TEXTURE_PALETTE + map : BP_TEXTURE_PALETTE_HIGH + map - 4];
  GxTexture *copied = gx_copy_find(map);
  if (gx_tint_on()) gx_tint_stats.binds++, gx_tint_stats.copies += copied != 0;
  if (copied) {
    use_texture(map, copied, 0);
    return;
  }
  // A tinted texture (gx_tint.h) is a texture of its own, as a paletted one with other colors is.
  CacheEntry *entry = &cache[cache_slot(address, image, palette, gx_palette_identity(image, palette) ^ gx_tint_identity())];
  if (!entry->texture) entry->texture = gx_backend->texture_create();
  use_texture(map, entry->texture, 1);
  // Checking for changed pictures once a frame is plenty.
  if (entry->checked_frame != frames + 1) {
    entry->checked_frame = frames + 1;
    DecodedTexture texture = gx_decode_texture(map, &entry->memo);
    if (texture.rgba) gx_backend->texture_upload(entry->texture, texture.width, texture.height, texture.levels, texture.rgba);
  }
}

// No graphics API this runs on everywhere has logic operations, so they are blending that
// gets as close as it can, with the shader's help where the stages' color is replaced. This
// is Dolphin's table from RenderState.cpp, exact for clear, copy, no-op, invert, inverted
// copy and set.
static void approximate_logic(GxRenderState *state, int mode) {
  static const struct { uint8_t on, subtract, source, target; } table[16] = {
    {0, 0, GX_FACTOR_ONE, GX_FACTOR_ZERO},                                    // Clear, with the shader giving 0.
    {1, 0, GX_FACTOR_TARGET_COLOR, GX_FACTOR_ZERO},                           // And.
    {1, 1, GX_FACTOR_ONE, GX_FACTOR_INVERSE_SOURCE_COLOR},                    // And reverse.
    {0, 0, GX_FACTOR_ONE, GX_FACTOR_ZERO},                                    // Copy.
    {1, 1, GX_FACTOR_TARGET_COLOR, GX_FACTOR_ONE},                            // And inverted.
    {1, 0, GX_FACTOR_ZERO, GX_FACTOR_ONE},                                    // No-op.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_INVERSE_SOURCE_COLOR},   // Xor.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_ONE},                    // Or.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_INVERSE_SOURCE_COLOR},   // Nor.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_ZERO},                   // Equivalent.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_ZERO},                   // Invert, with the shader giving 1.
    {1, 0, GX_FACTOR_ONE, GX_FACTOR_INVERSE_TARGET_ALPHA},                    // Or reverse.
    {0, 0, GX_FACTOR_ONE, GX_FACTOR_ZERO},                                    // Inverted copy, with the shader inverting.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_ONE},                    // Or inverted.
    {1, 0, GX_FACTOR_INVERSE_TARGET_COLOR, GX_FACTOR_INVERSE_SOURCE_COLOR},   // Nand.
    {0, 0, GX_FACTOR_ONE, GX_FACTOR_ZERO},                                    // Set, with the shader giving 1.
  };
  static const uint16_t exact = (1u << 0) | (1u << 3) | (1u << 5) | (1u << 10) | (1u << 12) | (1u << 15);
  if (!((exact >> mode) & 1)) debug_unsupported("pixel.logic_ops_16", "logic operation, approximated by blending", (uint32_t)mode);
  state->blend_on = table[mode].on;
  state->blend_subtract = state->blend_subtract_alpha = table[mode].subtract;
  state->blend_source = state->blend_source_alpha = table[mode].source;
  state->blend_target = state->blend_target_alpha = table[mode].target;
}

static void apply_blending(void) {
  // Blending reads the color stages' alpha, kept apart from the alpha that gets stored.
  static const uint8_t source_factors[8] = {GX_FACTOR_ZERO, GX_FACTOR_ONE, GX_FACTOR_TARGET_COLOR, GX_FACTOR_INVERSE_TARGET_COLOR,
                                            GX_FACTOR_SOURCE1_ALPHA, GX_FACTOR_INVERSE_SOURCE1_ALPHA, GX_FACTOR_TARGET_ALPHA, GX_FACTOR_INVERSE_TARGET_ALPHA};
  static const uint8_t target_factors[8] = {GX_FACTOR_ZERO, GX_FACTOR_ONE, GX_FACTOR_SOURCE_COLOR, GX_FACTOR_INVERSE_SOURCE_COLOR,
                                            GX_FACTOR_SOURCE1_ALPHA, GX_FACTOR_INVERSE_SOURCE1_ALPHA, GX_FACTOR_TARGET_ALPHA, GX_FACTOR_INVERSE_TARGET_ALPHA};
  static const uint8_t source_alpha_factors[8] = {GX_FACTOR_ZERO, GX_FACTOR_ONE, GX_FACTOR_TARGET_ALPHA, GX_FACTOR_INVERSE_TARGET_ALPHA,
                                                  GX_FACTOR_SOURCE1_ALPHA, GX_FACTOR_INVERSE_SOURCE1_ALPHA, GX_FACTOR_TARGET_ALPHA, GX_FACTOR_INVERSE_TARGET_ALPHA};
  static const uint8_t target_alpha_factors[8] = {GX_FACTOR_ZERO, GX_FACTOR_ONE, GX_FACTOR_SOURCE1_ALPHA, GX_FACTOR_INVERSE_SOURCE1_ALPHA,
                                                  GX_FACTOR_SOURCE1_ALPHA, GX_FACTOR_INVERSE_SOURCE1_ALPHA, GX_FACTOR_TARGET_ALPHA, GX_FACTOR_INVERSE_TARGET_ALPHA};
  uint32_t blend = gx.bp[BP_BLEND], z = gx.bp[BP_Z_MODE];
  // A picture with no alpha keeps none, and reads as full where blending asks, as in
  // Dolphin's RenderState.cpp. A constant output alpha replaces what is stored without blending.
  int target_alpha = gx_target_has_alpha(), constant_alpha = gx_constant_alpha_used();
  GxRenderState state;
  memset(&state, 0, sizeof state);
  state.blend_on = blend & 1;
  // Alpha blends with the same factors as color, with color factors reading alpha.
  // Mii face masks are built on that: two passes add up coverage in the alpha.
  if ((blend >> BLEND_SUBTRACT_BIT) & 1) {
    state.blend_subtract = state.blend_subtract_alpha = 1;
    state.blend_source = state.blend_target = state.blend_source_alpha = state.blend_target_alpha = GX_FACTOR_ONE;
    if (constant_alpha) {
      state.blend_subtract_alpha = 0;
      state.blend_target_alpha = GX_FACTOR_ZERO;
    }
  } else {
    uint32_t source = (blend >> 8) & 7, target = (blend >> 5) & 7;
    state.blend_source = source_factors[source];
    state.blend_target = target_factors[target];
    if (!target_alpha) {
      if (state.blend_source == GX_FACTOR_TARGET_ALPHA || state.blend_source == GX_FACTOR_INVERSE_TARGET_ALPHA) {
        state.blend_source = state.blend_source == GX_FACTOR_TARGET_ALPHA ? GX_FACTOR_ONE : GX_FACTOR_ZERO;
      }
      if (state.blend_target == GX_FACTOR_TARGET_ALPHA || state.blend_target == GX_FACTOR_INVERSE_TARGET_ALPHA) {
        state.blend_target = state.blend_target == GX_FACTOR_TARGET_ALPHA ? GX_FACTOR_ONE : GX_FACTOR_ZERO;
      }
    }
    state.blend_source_alpha = constant_alpha ? GX_FACTOR_ONE : source_alpha_factors[source];
    state.blend_target_alpha = constant_alpha ? GX_FACTOR_ZERO : target_alpha_factors[target];
  }
  state.depth_test_on = z & 1;
  state.depth_test = (z >> 1) & 7;
  state.depth_write = (z >> 4) & 1;
  state.color_write = (blend >> 3) & 1;
  state.alpha_write = ((blend >> 4) & 1) && target_alpha;
  if (!state.blend_on && ((blend >> LOGIC_ENABLE_BIT) & 1)) {
    int mode = (int)((blend >> LOGIC_MODE_SHIFT) & 15);
    // As Dolphin does, a no-op only stops writing, though a constant alpha still lands.
    if (mode == LOGIC_NOOP) {
      state.color_write = 0;
      state.alpha_write = state.alpha_write && constant_alpha;
    } else {
      approximate_logic(&state, mode);
    }
  }
  state.cull = gx_expanding ? GX_CULL_NONE : (gx.bp[BP_GEN_MODE] >> 14) & 3;  // As in Dolphin.
  // Without a second output the stages' alpha is the output's own, the same number.
  extern TevKey gx_last_tev;
  if (!gx_blend_needs_second_output(&gx_last_tev)) {
    uint8_t *factors[4] = {&state.blend_source, &state.blend_target, &state.blend_source_alpha, &state.blend_target_alpha};
    for (int i = 0; i < 4; i++) {
      if (*factors[i] == GX_FACTOR_SOURCE1_ALPHA) *factors[i] = GX_FACTOR_SOURCE_ALPHA;
      else if (*factors[i] == GX_FACTOR_INVERSE_SOURCE1_ALPHA) *factors[i] = GX_FACTOR_INVERSE_SOURCE_ALPHA;
    }
  }
  gx_backend->render_state(&state);
}

static float xf_float(int address) {
  union { uint32_t bits; float value; } word = {gx.xf[address]};
  return word.value;
}

static void viewport_depth(float *depth_near, float *depth_far);

// The XF viewport and BP scissor use the same screen coordinates. GX's usual offset
// is 342, but games move it when drawing a texture in another part of the EFB. Moving
// only the scissor clipped those draws against an unmoved viewport, leaving most of
// the copied texture blank (and large offsets when it was used for water distortion).
static float viewport_center(int axis) {
  uint32_t offset = gx.bp[BP_SCISSOR_OFFSET];
  return xf_float(XF_VIEWPORT + 3 + axis) - (float)(((offset >> (axis * 10)) & 0x3ff) * 2);
}

// Fog that a draw's depths prove adds nothing needn't be worked out for every pixel. Pixels
// lie between their triangle's vertices in depth, and the viewport maps that range.
static int fog_adds_nothing(int count) {
  enum { MOST_VERTICES = 1024 };
  float low, high, depth_near, depth_far;
  if (count > MOST_VERTICES || !gx_transform_depths(gx_reserved, count, &low, &high)) return 0;
  if (low < 0) low = 0;
  if (high > 1) high = 1;
  if (low > high) return 0;
  viewport_depth(&depth_near, &depth_far);
  double a = depth_near + (double)(depth_far - depth_near) * low, b = depth_near + (double)(depth_far - depth_near) * high;
  return gx_fog_none_between(a < b ? a : b, a < b ? b : a);
}

// The plane a frozen depth is read from (gx.h): through the last three vertices of a filled
// shape, on the picture buffer as the card has it. Left as it was when a vertex is behind
// the camera or the three lie on one line, as Dolphin leaves it.
float gx_frozen_plane[3];
int gx_frozen_plane_known, gx_frozen_plane_wanted;
static void note_depth_plane(int primitive, int count) {
  if (primitive > PRIM_FAN || count < 3) return;
  float half_width = xf_float(XF_VIEWPORT), half_height = -xf_float(XF_VIEWPORT + 1);
  float center_x = viewport_center(0), center_y = viewport_center(1);
  float depth_near, depth_far, scale = (float)gx_scale_numerator / (float)gx_scale_denominator, at[3][3];
  viewport_depth(&depth_near, &depth_far);
  for (int i = 0; i < 3; i++) {
    float point[3];
    if (!gx_transform_point(&gx_reserved[count - 3 + i], point)) return;
    at[i][0] = (center_x + point[0] * half_width) * scale;
    at[i][1] = (center_y - point[1] * half_height) * scale;
    at[i][2] = depth_near + (depth_far - depth_near) * point[2];
  }
  float dx31 = at[2][0] - at[0][0], dx12 = at[0][0] - at[1][0], dy12 = at[0][1] - at[1][1], dy31 = at[2][1] - at[0][1];
  float depth31 = at[2][2] - at[0][2], depth21 = at[1][2] - at[0][2];
  float a = depth31 * -dy12 - depth21 * dy31, b = dx31 * depth21 + dx12 * depth31, c = -dx12 * dy31 - dx31 * -dy12;
  if (c == 0) return;
  gx_frozen_plane[0] = -a / c;
  gx_frozen_plane[1] = -b / c;
  gx_frozen_plane[2] = at[0][2] - (at[0][0] * gx_frozen_plane[0] + at[0][1] * gx_frozen_plane[1]);
  gx_frozen_plane_known = 1;
}

// The game's viewport is in pixels of its own frame.
static void apply_viewport(void) {
  float half_width = xf_float(XF_VIEWPORT), half_height = -xf_float(XF_VIEWPORT + 1);
  float center_x = viewport_center(0), center_y = viewport_center(1);
  GxViewport viewport = {center_x - half_width, center_y - half_height, half_width * 2, half_height * 2, 0, 1};
  viewport_depth(&viewport.depth_near, &viewport.depth_far);
  gx_backend->viewport(&viewport);
}

// The chip's depth is far + range * z / w, from 0 to 2^24. Dolphin's BPFunctions.cpp works the
// same two ends out. Ends outside the depth buffer's range would need the shader to do it.
static void viewport_depth(float *depth_near, float *depth_far) {
  float range = xf_float(XF_VIEWPORT + VIEWPORT_Z_RANGE), far = xf_float(XF_VIEWPORT + VIEWPORT_FAR);
  *depth_near = (far - range) / DEPTH_STEPS;
  *depth_far = far / DEPTH_STEPS;
  if (!(*depth_near >= 0 && *depth_near <= 1 && *depth_far >= 0 && *depth_far <= 1)) {
    debug_unsupported("pixel.depth_range", "viewport depth past the depth buffer", gx.xf[XF_VIEWPORT + VIEWPORT_FAR]);
    *depth_near = *depth_near > 0 ? (*depth_near < 1 ? *depth_near : 1) : 0;
    *depth_far = *depth_far > 0 ? (*depth_far < 1 ? *depth_far : 1) : 0;
  }
}

static void apply_scissor(void) {
  uint32_t first = gx.bp[BP_SCISSOR_FIRST], last = gx.bp[BP_SCISSOR_LAST], offset = gx.bp[BP_SCISSOR_OFFSET];
  int offset_x = (int)(offset & 0x3ff) * 2, offset_y = (int)((offset >> 10) & 0x3ff) * 2;
  int left = (int)((first >> 12) & 0x7ff) - offset_x, top = (int)(first & 0x7ff) - offset_y;
  int right = (int)((last >> 12) & 0x7ff) - offset_x + 1, bottom = (int)(last & 0x7ff) - offset_y + 1;
  GxRectangle scissor = {left, top, right - left, bottom - top};
  gx_backend->scissor(&scissor);
}

int gx_draw_wanted(int primitive, int count) {
  if (primitive == PRIM_QUADS || primitive == PRIM_QUADS2) return count >= VERTICES_PER_QUAD;
  return (primitive == PRIM_TRIANGLES || primitive == PRIM_STRIP || primitive == PRIM_FAN) && count >= 3;
}

Vertex *gx_reserved;
int gx_vertex_format;
TevKey gx_last_tev;
unsigned gx_used_maps;
int gx_draw_unchanged;
int gx_bounds_known;
float gx_bounds[4];
enum { BOUNDED_VERTICES = 128 };

// Vertices are decoded here, in ordinary memory, and only sent to the graphics card's
// once the draw is sure. Its memory is uncached for the processor, so the checks that
// read vertices back (fog, bounds) are slow there, and scattered writes are too.
static Vertex staged[MAX_VERTICES];

Vertex *gx_draw_reserve(int count) {
  (void)count;
  if (!started) start();
  return gx_reserved = staged;
}

// Whether the color stages must give full alpha, whatever the texture holds. Only one
// plain stage is worked out, and anything else counts as not known.
int gx_output_is_opaque(void) {
  const TevKey *key = &gx_last_tev;
  if (key->stages != 1 || key->alpha_test || key->early_depth || key->constant_alpha) return 0;
  const TevStage *s = &key->stage[0];
  if (s->alpha_subtract || s->alpha_bias || s->alpha_scale || s->alpha_target) return 0;
  float least[4];
  for (int i = 0; i < 4; i++) least[i] = s->alpha_in[i] < 4 ? gx_last_registers_alpha[s->alpha_in[i]] : 0;
  // a and b are mixed by c, so the result is never below the lesser of them.
  float mixed = least[0] < least[1] ? least[0] : least[1];
  return mixed + least[3] >= 0.999f;
}

int gx_draw_started(void) { return started; }

void gx_draw_start(void) {
  if (!started) start();
}

// WII_RECOMP_TINT_DRAWS=1 (a test word): each tinted draw's textures (the keys gx_tint_hide takes), vertex count and
// primitive, counted and listed every 600 frames, so a part to hide can be told from the rest.
static int tint_capture = -1;
static int tint_capture_on(void) {
  if (tint_capture < 0) {
    const char *on = getenv("WII_RECOMP_TINT_DRAWS");
    tint_capture = on ? atoi(on) : 0;  // 2: every draw, tinted or not (marked "tinted" when it is)
  }
  return tint_capture;
}

// A vertex's place after its position matrix (view space): x, y.
static void view_place(const Vertex *v, float out[2]) {
  uint32_t row = v->matrix[0];
  for (int axis = 0; axis < 2; axis++) {
    float m[4];
    memcpy(m, &gx.xf[(row + axis) * 4], sizeof m);
    out[axis] = m[0] * v->position[0] + m[1] * v->position[1] + m[2] * v->position[2] + m[3];
  }
}

// A draw whose texture comes from where an `nth`-hidden texture was seen (a compare per map, no key).
static int from_hidden_place(unsigned maps) {
  if (!gx_tint_places_any()) return 0;
  for (int map = 0; map < MAX_TEXTURE_MAPS; map++)
    if ((maps & (1u << map)) && gx_tint_known_place(gx_texture_where(map))) return 1;
  return 0;
}

static int tint_draw_hidden(unsigned maps, int primitive, int count) {
  uint64_t keys[MAX_TEXTURE_MAPS] = {0};
  int hidden = 0;
  float place[2] = {0, 0};
  if (count && gx_tint_hides_near()) {
    view_place(&gx_reserved[0], place);
    if (gx_tint_on()) gx_tint_note_body(place[0], frames);
  }
  for (int map = 0; map < MAX_TEXTURE_MAPS; map++) {
    if (!(maps & (1u << map))) continue;
    keys[map] = gx_texture_key(map);
    if (gx_tint_is_hidden_key(keys[map])) gx_tint_learn_place(gx_texture_where(map));
    int seen = 0;  // a texture on two maps of one draw counts once
    for (int before = 0; before < map; before++) seen |= keys[before] == keys[map];
    if (!seen) hidden |= gx_tint_hidden_at(keys[map], place[0], frames);
  }
  static uint64_t watch[16];
  static int watching = -1;
  if (watching < 0) {  // WII_RECOMP_TINT_WATCH=KEY,KEY...: with TINT_DRAWS=2, only the draws of these textures
    watching = 0;
    const char *list = getenv("WII_RECOMP_TINT_WATCH");
    for (char *end; list && *list && watching < 16; list = *end ? end + 1 : end) {
      watch[watching] = strtoull(list, &end, 16);
      if (end == list) break;
      watching++;
    }
  }
  int watched = !watching || gx_tint_on();
  for (int map = 0; map < MAX_TEXTURE_MAPS && !watched; map++)
    for (int w = 0; w < watching && !watched; w++) watched = keys[map] && keys[map] == watch[w];
  int listed = 0;
  for (int map = 0; map < MAX_TEXTURE_MAPS && !listed; map++)
    for (int w = 0; w < watching && !listed; w++) listed = keys[map] && keys[map] == watch[w];
  static float body_sum[2], body_n;
  static unsigned body_frame;
  if (tint_capture_on() == 3 && gx_tint_on() && count) {  // the shadow's own draws: where its body is this frame
    if (body_frame != frames) body_frame = frames, body_sum[0] = body_sum[1] = 0, body_n = 0;
    float at[2];
    view_place(&gx_reserved[0], at);
    body_sum[0] += at[0], body_sum[1] += at[1], body_n++;
  }
  if (tint_capture_on() == 3 && listed) {  // each watched draw as it comes, for a while
    static int told;
    float at[2] = {0, 0};
    if (count) view_place(&gx_reserved[0], at);
    if (told++ < 600) {
      fprintf(stderr, "tint place: frame %u tex %016llx at %.2f %.2f shadow body %.2f %.2f (%d)%s\n", frames, (unsigned long long)keys[0], at[0], at[1],
              body_n ? body_sum[0] / body_n : 0, body_n ? body_sum[1] / body_n : 0, (int)body_n, hidden ? " HIDDEN" : "");
    }
    // After those, one line when a frame's pattern changes (and every 600 frames): per watched draw, which key (A, B...),
    // n/f = over the shadow's body or not (0.9 left of its centre to 0.1 right), H = left out; "-" = no body drawn.
    static char sig[64], last_sig[64];
    static unsigned sig_frame, last_print;
    static int sig_at;
    if (sig_frame != frames) {
      sig[sig_at] = 0;
      if (sig_at && (strcmp(sig, last_sig) || frames >= last_print + 600)) {
        fprintf(stderr, "tint sig: frame %u %s\n", sig_frame, sig);
        memcpy(last_sig, sig, sizeof sig), last_print = frames;
      }
      sig_frame = frames, sig_at = 0;
    }
    int which = 0;
    for (int w = 0; w < watching; w++)
      for (int map = 0; map < MAX_TEXTURE_MAPS; map++)
        if (keys[map] && keys[map] == watch[w] && !which) which = w + 1;
    float d = body_n ? at[0] - body_sum[0] / body_n : 99;
    if (sig_at < (int)sizeof sig - 5) {
      sig[sig_at++] = which ? (char)('A' + which - 1) : '.';
      sig[sig_at++] = !body_n ? '-' : (d > -0.9f && d < 0.1f) ? 'n' : 'f';
      if (hidden) sig[sig_at++] = 'H';
      sig[sig_at++] = ' ';
    }
    if (gx_trace_now && told < 300) {
      GxTraceNote n = gx_trace_notes[gx_trace_now & (GX_TRACE_RING - 1)];
      fprintf(stderr, "tint order: frame %u tex %016llx verts %d mark %06x%s entry %u object %08x table %08x pass %u%s%s\n", frames,
              (unsigned long long)keys[0], count, gx_trace_now & 0x7fffff, gx_trace_now & 0x800000 ? " (after)" : "", n.entry, n.object, n.table, n.pass,
              n.owned ? " the shadow's" : "", hidden ? " HIDDEN" : "");
    }
  }
  if (tint_capture_on() && watched) {
    enum { SEEN = 1024 };
    static struct { uint64_t key0, key1; uint32_t image0; int primitive, count, hidden, tinted; unsigned long long draws; float rgb[3]; uint32_t trace; } seen[SEEN];
    static unsigned last_listed;
    uint64_t k0 = 0, k1 = 0;
    uint32_t image0 = 0;
    for (int map = 0, n = 0; map < MAX_TEXTURE_MAPS && n < 2; map++) {
      if (!(maps & (1u << map))) continue;
      if (!n++) k0 = keys[map], image0 = gx.bp[(map < 4 ? BP_TEXTURE_IMAGE + map : BP_TEXTURE_IMAGE_HIGH + map - 4)];
      else k1 = keys[map];
    }
    for (int i = 0; i < SEEN; i++) {
      if (seen[i].draws && (seen[i].key0 != k0 || seen[i].key1 != k1 || seen[i].count != count || seen[i].primitive != primitive || seen[i].tinted != !!gx_tint_on() || seen[i].hidden != hidden)) continue;
      if (!seen[i].draws) {
        seen[i].key0 = k0, seen[i].key1 = k1, seen[i].image0 = image0, seen[i].primitive = primitive, seen[i].count = count, seen[i].tinted = !!gx_tint_on();
        for (int v = 0; v < count; v++)  // the vertices' first colour, on average (after the tint)
          for (int c = 0; c < 3; c++) seen[i].rgb[c] += gx_reserved[v].color[0][c] / (float)count;
      }
      seen[i].draws++, seen[i].hidden = hidden, seen[i].trace = gx_trace_now;
      break;
    }
    if (frames >= last_listed + 600) {
      last_listed = frames;
      for (int i = 0; i < SEEN && seen[i].draws; i++)
        fprintf(stderr, "tint draws: tex %016llx %016llx %ux%u fmt %u prim %d verts %d draws %llu colour %.2f %.2f %.2f%s%s\n", (unsigned long long)seen[i].key0,
                (unsigned long long)seen[i].key1, (seen[i].image0 & 0x3ff) + 1, ((seen[i].image0 >> 10) & 0x3ff) + 1, (seen[i].image0 >> 20) & 15,
                seen[i].primitive, seen[i].count, seen[i].draws, seen[i].rgb[0], seen[i].rgb[1], seen[i].rgb[2], seen[i].hidden ? " HIDDEN" : "", seen[i].tinted ? " tinted" : "");
      for (int i = 0; i < SEEN && seen[i].draws; i++) {
        if (!seen[i].trace) continue;
        GxTraceNote n = gx_trace_notes[seen[i].trace & (GX_TRACE_RING - 1)];
        fprintf(stderr, "tint trace: tex %016llx verts %d last mark %06x%s: entry %u object %08x table %08x pass %u%s\n", (unsigned long long)seen[i].key0,
                seen[i].count, seen[i].trace & 0x7fffff, seen[i].trace & 0x800000 ? " (after)" : "", n.entry, n.object, n.table, n.pass, n.owned ? " the shadow's" : "");
      }
    }
  }
  return hidden;
}

// Draws the vertices just decoded into the reserved room.
void gx_draw(int primitive, int count) {
  if (!gx_draw_wanted(primitive, count)) return;  // Too many were left out.
  gx_efb_changed();
  // What a draw works out from the registers is the same as the last draw's until one is
  // written, and in a model's display lists most draws follow one another with only
  // matrices and vertices between them. So the color stages, the transform's shape, the
  // shader, blending, viewport and scissor are kept, and the backend still holds what they
  // set. Fog that a draw's depths prove adds nothing is still decided for each draw.
  static struct { int valid, format, expanding; unsigned written, maps, frame, xf[XF_PARTS]; TevKey tev; VertexKey vertex; } last;
  static int reuse_off = -1;
  if (reuse_off < 0) reuse_off = getenv("WII_RECOMP_NO_DRAW_REUSE") != 0;
  // A new frame looks each texture over again (bind_texture), so nothing is kept across one.
  int same = last.valid && !reuse_off && last.written == gx_settings_written && last.format == gx_vertex_format && last.expanding == gx_expanding
             && last.frame == frames;
  uint8_t fog_none_before = last.tev.fog_none;
  int zone = gx_zone_enter_fine(ZONE_GX_TEV);
  if (!same) {
    last.maps = gx_tev_apply(&last.tev);
    gx_transform_read(&last.tev, &last.vertex);  // Which reads nothing fog decides.
  }
  // A tint's hidden parts (gx_tint.h): a draw under the tint that samples a hidden texture is left out. The backend
  // was told nothing of it, so the next draw works its state out afresh.
  if (((gx_tint_on() || gx_tint_hiding() || tint_capture_on() >= 2) && (gx_tint_hides_any() || tint_capture_on()) || from_hidden_place(last.maps)) &&
      tint_draw_hidden(last.maps, primitive, count)) {
    last.valid = 0;
    gx_zone_leave(zone);
    return;
  }
  static int keep_fog = -1;
  if (keep_fog < 0) keep_fog = getenv("WII_RECOMP_KEEP_FOG") != 0;
  last.tev.fog_none = 0;
  if (last.tev.fog_type && !last.tev.depth_mode && !last.tev.fog_range && !keep_fog) last.tev.fog_none = (uint8_t)fog_adds_nothing(count);
  int same_shader = same && last.tev.fog_none == fog_none_before;
  // The matrices and lights are XF memory, which a model's lists write between draws with
  // no setting written. The draw's own values hold the last vertex's normals where the
  // format has none, and those change with every draw. With neither, what was sent holds.
  const VertexKey *vertex = &last.vertex;
  int same_values = same && !memcmp(last.xf, gx_xf_written, sizeof last.xf) && !(vertex->has_normal && !vertex->normals_present) && !vertex->embossed
                    && !vertex->expanded;
  if (!same_values) {
    gx_zone_fine(ZONE_GX_XF);
    gx_transform_apply(vertex);
  }
  if (!same_shader) {
    gx_zone_fine(ZONE_GX_SHADER);
    gx_shader_use(&last.tev, vertex);
    gx_last_tev = last.tev;
  }
  gx_used_maps = last.maps;
  if (!same) {
    // Textures stay bound until a setting is written: a copy made, a texture's registers
    // and work handed in between two draws all count as one (gx_settings_written).
    gx_zone_fine(ZONE_GX_TEXTURE);
    for (int map = 0; map < MAX_TEXTURE_MAPS; map++) {
      if (last.maps & (1u << map)) bind_texture(map);
    }
    gx_zone_fine(ZONE_GX_STATE);
    apply_blending();
    apply_viewport();
    apply_scissor();
    last.written = gx_settings_written, last.format = gx_vertex_format, last.expanding = gx_expanding, last.frame = frames, last.valid = 1;
  }
  memcpy(last.xf, gx_xf_written, sizeof last.xf);
  // Nothing was handed to the backend since its last draw but vertices: it may go on as it was.
  gx_draw_unchanged = same && same_shader && same_values;
  if (gx_frozen_plane_wanted && !((gx.bp[BP_GEN_MODE] >> Z_FREEZE_BIT) & 1)) note_depth_plane(primitive, count);
  if (gx_inspect_draw(&last.tev, last.maps, gx_vertex_format, primitive, count, gx_reserved)) {
    gx_zone_fine(ZONE_GX_BACKEND);
    gx_backend->vertices_send(gx_reserved, count);
    gx_backend->draw(primitive, count);
  } else {
    last.valid = 0;  // The backend's last draw isn't the one before the next.
  }
  gx_zone_leave(zone);
}

int gx_target_has_alpha(void) {
  uint32_t format = gx.bp[BP_PIXEL_FORMAT] & PIXEL_FORMAT_MASK;
  // The picture's pixels aren't turned into the new format's, as the chip and Dolphin do.
  static uint32_t last_format = PIXEL_FORMAT_UNSEEN;
  if (format != last_format) {
    int had_alpha = last_format == PIXEL_FORMAT_RGBA6, has_alpha = format == PIXEL_FORMAT_RGBA6;
    if (last_format != PIXEL_FORMAT_UNSEEN && had_alpha != has_alpha && format != PIXEL_FORMAT_DEPTH) debug_unsupported("pixel.reinterpreting_efb_after_a_format_change", "pixel format change, read without conversion", format);
    last_format = format;
  }
  return format == PIXEL_FORMAT_RGBA6;
}

// The stored alpha leaves the stages' only for a constant alpha or a logic operation's help.
int gx_blend_needs_second_output(const TevKey *key) { return key->constant_alpha || key->logic_help; }

int gx_constant_alpha_used(void) {
  return ((gx.bp[BP_CONSTANT_ALPHA] >> CONSTANT_ALPHA_ENABLE_BIT) & 1) && ((gx.bp[BP_BLEND] >> 4) & 1) && gx_target_has_alpha();
}

int gx_expanding;
float gx_expand_size[2];
static Vertex expand_from[MAX_VERTICES];

// Corners keep -1, 0 or 1 on each axis as 0 to 2, in a spare matrix slot the shader reads.
static void put_corner(Vertex *to, const Vertex *from, int x, int y) {
  *to = *from;
  to->matrix[VERTEX_CORNER] = (uint8_t)((x + 1) | ((y + 1) << 2));
}

// Texture coordinates nudged across a line or point aren't done.
static void report_unsupported_expansion(int lines, uint32_t sizes) {
  int shift = lines ? LINE_OFFSET_SHIFT : POINT_OFFSET_SHIFT, bit = lines ? LINE_OFFSET_BIT : POINT_OFFSET_BIT;
  if ((sizes >> shift) & 7) {
    for (int i = 0; i < MAX_TEXTURE_MAPS; i++) {
      if ((gx.bp[BP_COORDINATE_SCALE + i * 2] >> bit) & 1) debug_unsupported(lines ? "gx.draw_lines_line_strip" : "gx.draw_points", lines ? "line texture offset" : "point texture offset", (sizes >> shift) & 7);
    }
  }
  if ((sizes >> ASPECT_ADJUST_BIT) & 1) debug_unsupported("gx.draw_lines_line_strip", "line and point aspect adjustment", sizes);
}

// Lines and points become quads, as in Dolphin's GeometryShaderGen.cpp and ShaderGenCommon.cpp.
// A line is widened up and down, or left and right if it runs more tall than wide in
// pixels, so its ends are cut square to the screen rather than to the line. Sizes count in
// sixths of a pixel. Which way to widen is worked out here, and the shader moves each corner.
int gx_draw_expanded(int primitive, int format, const uint8_t *data, int count) {
  if (primitive != PRIM_LINES && primitive != PRIM_LINE_STRIP && primitive != PRIM_POINTS) return 0;
  int lines = primitive != PRIM_POINTS, kept = gx_read_vertices(data, format, count, expand_from);
  if (gx_tint_on()) gx_tint_vertex_colors(expand_from[0].color[0], sizeof(Vertex), kept, 2);  // (gx_tint.h)
  int shapes = primitive == PRIM_LINES ? kept / 2 : primitive == PRIM_LINE_STRIP ? kept - 1 : kept;
  if (shapes <= 0) return 1;
  if (!started) start();
  uint32_t sizes = gx.bp[BP_LINE_POINT_SIZE];
  report_unsupported_expansion(lines, sizes);
  float size = (float)((sizes >> (lines ? 0 : POINT_SIZE_SHIFT)) & 255) / SIXTHS;
  float half_width = fabsf(xf_float(XF_VIEWPORT)), half_height = fabsf(xf_float(XF_VIEWPORT + 1));
  if (half_width <= 0 || half_height <= 0) return 1;
  gx_expand_size[0] = size / (2 * half_width);
  gx_expand_size[1] = size / (2 * half_height);
  gx_expanding = lines ? EXPAND_LINES : EXPAND_POINTS;
  for (int first = 0; first < shapes; first += EXPANDED_QUADS) {
    int part = shapes - first < EXPANDED_QUADS ? shapes - first : EXPANDED_QUADS;
    Vertex *out = gx_draw_reserve(part * VERTICES_PER_QUAD);
    for (int i = 0; i < part; i++, out += VERTICES_PER_QUAD) {
      int shape = first + i;
      if (!lines) {
        const Vertex *p = &expand_from[shape];
        put_corner(&out[0], p, -1, -1);
        put_corner(&out[1], p, 1, -1);
        put_corner(&out[2], p, 1, 1);
        put_corner(&out[3], p, -1, 1);
        continue;
      }
      const Vertex *a = &expand_from[primitive == PRIM_LINES ? shape * 2 : shape], *b = a + 1;
      float ax = 0, ay = 0, bx = 0, by = 0;
      gx_transform_screen(a, &ax, &ay);
      gx_transform_screen(b, &bx, &by);
      int tall = fabsf(ay - by) * half_height > fabsf(ax - bx) * half_width;
      int x = tall ? 1 : 0, y = tall ? 0 : 1;
      put_corner(&out[0], a, -x, -y);
      put_corner(&out[1], a, x, y);
      put_corner(&out[2], b, x, y);
      put_corner(&out[3], b, -x, -y);
    }
    gx_draw(PRIM_QUADS, part * VERTICES_PER_QUAD);
  }
  gx_expanding = 0;
  return 1;
}

void gx_clear(void) {
  if (!started) start();
  uint32_t ar = gx.bp[BP_CLEAR_COLOR_AR], gb = gx.bp[BP_CLEAR_COLOR_GB], blend = gx.bp[BP_BLEND];
  GxClear clear;
  gx_copy_rectangle(&clear.area.x, &clear.area.y, &clear.area.width, &clear.area.height);
  clear.color[0] = (float)(ar & 255) / 255;
  clear.color[1] = (float)((gb >> 8) & 255) / 255;
  clear.color[2] = (float)(gb & 255) / 255;
  clear.color[3] = (float)((ar >> 8) & 255) / 255;
  clear.depth = (double)(gx.bp[BP_CLEAR_DEPTH] & 0xffffff) / 0xffffff;
  clear.color_write = (blend >> 3) & 1;
  clear.alpha_write = ((blend >> 4) & 1) && gx_target_has_alpha();  // As in Dolphin's ClearScreen.
  // A picture with no alpha never shows what its alpha holds: blending reads it as full
  // and copies make it full. So a clear of color may clear alpha too, which lets a
  // backend begin its next pass with the clear instead of drawing it.
  if (!gx_target_has_alpha() && clear.color_write) clear.alpha_write = 1;
  clear.depth_write = (gx.bp[BP_Z_MODE] >> 4) & 1;
  gx_backend->clear(&clear);
  gx_efb_changed();
}

// Called after each once-a-second line (io_worker.c sets it: the disc pack's counters line).
void (*gx_second_hook)(void);

// The frames shown in each second of real time: the title bar's, and with WII_RECOMP_FPS_LOG set the log's.
static void log_frame_rate(void) {
  static int wanted = -1;
  static struct timespec second_began;
  static unsigned shown;
  if (wanted < 0) wanted = getenv("WII_RECOMP_FPS_LOG") != 0;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (!second_began.tv_sec) second_began = now;
  shown++;
  double seconds = (double)(now.tv_sec - second_began.tv_sec) + (now.tv_nsec - second_began.tv_nsec) / 1e9;
  if (seconds < 1) return;
  window_title_frames(shown, seconds);
  if (wanted) {
    fprintf(stderr, "fps %.1f\n", shown / seconds);
    cpu_log_second(shown);
    gx_zones_second(shown);
    if (gx_second_hook) gx_second_hook();
  }
  shown = 0;
  second_began = now;
}

// With WII_RECOMP_PACE_LOG set, the gap in ms since the last event of the same kind, one line each:
// g = the game finished a picture, v = Vulkan's present call returned, p = Metal queued a present,
// m = Metal's picture reached the display (the drawable's presented time, from Metal's own handler).
void gx_pace_note(char kind, double host_seconds) {
  static int wanted = -1;
  static double last[256];
  static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  if (wanted < 0) wanted = getenv("WII_RECOMP_PACE_LOG") != 0;
  if (!wanted) return;
  if (host_seconds <= 0) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    host_seconds = (double)now.tv_sec + now.tv_nsec / 1e9;
  }
  pthread_mutex_lock(&lock);
  double before = last[(unsigned char)kind];
  last[(unsigned char)kind] = host_seconds;
  if (before > 0) fprintf(stderr, "pace %c %.2f\n", kind, (host_seconds - before) * 1000.0);
  pthread_mutex_unlock(&lock);
}

void gx_present(void) {
  if (!started) start();
  gx_pace_note('g', 0);
  gx_inspect_frame();
  GxRectangle from;
  gx_copy_rectangle(&from.x, &from.y, &from.width, &from.height);
  hud_draw(&from);  // Over the finished picture, which the game clears after this copy.
  gx_backend->present(&from);
  gx_efb_shown();  // A backend may hold the picture's pixels apart until it's shown.
  gx_copy_frame_shown();
  watch_next_frame();
  if (++frames <= 3 || frames % 300 == 0) {
    fprintf(stderr, "frame %u: %u writes caught watching memory, list draws %u reused and %u decoded\n", frames, watch_faults(), gx_list_draws_reused, gx_list_draws_decoded);
  }
  log_frame_rate();
}
