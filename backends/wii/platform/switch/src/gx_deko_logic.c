// SPDX-License-Identifier: MPL-2.0
// Switch: see gx_deko_logic.h.
#include "gx_deko_logic.h"

#include <string.h>

uint32_t deko_fnv32(const char *text) {
  uint32_t value = 2166136261u;
  for (const unsigned char *at = (const unsigned char *)text; *at; at++) value = (value ^ *at) * 16777619u;
  return value;
}

static uint32_t read32(const uint8_t *at) { return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24; }
static uint64_t read64(const uint8_t *at) { return read32(at) | (uint64_t)read32(at + 4) << 32; }

const char *deko_pack_open(DekoPack *pack, const uint8_t *data, size_t bytes) {
  memset(pack, 0, sizeof *pack);
  if (bytes < DEKO_PACK_HEADER || memcmp(data, "WDKP", 4)) return "not a shader pack";
  if (read32(data + 4) != DEKO_PACK_VERSION) return "a pack of another version";
  if (read32(data + 12) != deko_fnv32(DEKO_PREFIX)) return "a pack built with another shader prefix";
  uint32_t count = read32(data + 8);
  if ((bytes - DEKO_PACK_HEADER) / DEKO_PACK_ENTRY < count) return "a pack cut short in its table";
  uint64_t last = 0;
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t *entry = data + DEKO_PACK_HEADER + (size_t)i * DEKO_PACK_ENTRY;
    uint64_t key = read64(entry);
    uint32_t at = read32(entry + 8), size = read32(entry + 12);
    if (i && key <= last) return "a pack whose keys aren't in order";
    if (at % DEKO_PACK_ALIGN || !size || at < DEKO_PACK_HEADER + (size_t)count * DEKO_PACK_ENTRY || (uint64_t)at + size > bytes) {
      return "a pack with a shader outside it";
    }
    last = key;
  }
  pack->data = data, pack->bytes = bytes, pack->count = count;
  return 0;
}

const uint8_t *deko_pack_find(const DekoPack *pack, uint64_t key, uint32_t *size) {
  uint32_t low = 0, high = pack->count;
  while (low < high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *entry = pack->data + DEKO_PACK_HEADER + (size_t)middle * DEKO_PACK_ENTRY;
    uint64_t here = read64(entry);
    if (here == key) {
      *size = read32(entry + 12);
      return pack->data + read32(entry + 8);
    }
    if (here < key) low = middle + 1;
    else high = middle;
  }
  return 0;
}

void deko_heap_init(DekoHeap *heap, uint32_t size) {
  heap->size = size;
  heap->count = size ? 1 : 0;
  heap->free[0].at = 0, heap->free[0].bytes = size;
}

uint32_t deko_heap_alloc(DekoHeap *heap, uint32_t bytes, uint32_t alignment) {
  if (!bytes || !alignment || (alignment & (alignment - 1))) return UINT32_MAX;
  for (uint32_t i = 0; i < heap->count; i++) {
    uint32_t at = heap->free[i].at, end = at + heap->free[i].bytes;
    uint32_t aligned = (at + alignment - 1) & ~(alignment - 1);
    if (aligned < at || aligned > end || end - aligned < bytes) continue;
    uint32_t before = aligned - at, after = end - aligned - bytes;
    if (before && after) {
      if (heap->count == DEKO_HEAP_RANGES) return UINT32_MAX;  // No room to keep both pieces.
      memmove(&heap->free[i + 2], &heap->free[i + 1], (heap->count - i - 1) * sizeof heap->free[0]);
      heap->count++;
      heap->free[i].bytes = before;
      heap->free[i + 1].at = aligned + bytes, heap->free[i + 1].bytes = after;
    } else if (before) {
      heap->free[i].bytes = before;
    } else if (after) {
      heap->free[i].at = aligned + bytes, heap->free[i].bytes = after;
    } else {
      memmove(&heap->free[i], &heap->free[i + 1], (heap->count - i - 1) * sizeof heap->free[0]);
      heap->count--;
    }
    return aligned;
  }
  return UINT32_MAX;
}

void deko_heap_free(DekoHeap *heap, uint32_t at, uint32_t bytes) {
  if (!bytes) return;
  uint32_t i = 0;
  while (i < heap->count && heap->free[i].at < at) i++;  // Ranges stay in address order.
  int joins_before = i > 0 && heap->free[i - 1].at + heap->free[i - 1].bytes == at;
  int joins_after = i < heap->count && at + bytes == heap->free[i].at;
  if (joins_before && joins_after) {
    heap->free[i - 1].bytes += bytes + heap->free[i].bytes;
    memmove(&heap->free[i], &heap->free[i + 1], (heap->count - i - 1) * sizeof heap->free[0]);
    heap->count--;
  } else if (joins_before) {
    heap->free[i - 1].bytes += bytes;
  } else if (joins_after) {
    heap->free[i].at = at, heap->free[i].bytes += bytes;
  } else if (heap->count < DEKO_HEAP_RANGES) {
    memmove(&heap->free[i + 1], &heap->free[i], (heap->count - i) * sizeof heap->free[0]);
    heap->free[i].at = at, heap->free[i].bytes = bytes;
    heap->count++;
  }  // Else lost until the heap is made again: a table this fragmented is named by its caller's counts.
}

uint32_t deko_heap_free_bytes(const DekoHeap *heap) {
  uint32_t total = 0;
  for (uint32_t i = 0; i < heap->count; i++) total += heap->free[i].bytes;
  return total;
}

uint32_t deko_ring_take(DekoRing *ring, uint32_t bytes, uint32_t alignment) {
  uint32_t at = (ring->used + alignment - 1) & ~(alignment - 1);
  if (at < ring->used || at > ring->size || ring->size - at < bytes) return UINT32_MAX;
  ring->used = at + bytes;
  return at;
}

DkBlendFactor deko_blend_factor(int factor) {
  static const DkBlendFactor factors[] = {
    [GX_FACTOR_ZERO] = DkBlendFactor_Zero, [GX_FACTOR_ONE] = DkBlendFactor_One, [GX_FACTOR_SOURCE_COLOR] = DkBlendFactor_SrcColor,
    [GX_FACTOR_INVERSE_SOURCE_COLOR] = DkBlendFactor_InvSrcColor, [GX_FACTOR_TARGET_COLOR] = DkBlendFactor_DstColor,
    [GX_FACTOR_INVERSE_TARGET_COLOR] = DkBlendFactor_InvDstColor, [GX_FACTOR_SOURCE_ALPHA] = DkBlendFactor_SrcAlpha,
    [GX_FACTOR_INVERSE_SOURCE_ALPHA] = DkBlendFactor_InvSrcAlpha, [GX_FACTOR_TARGET_ALPHA] = DkBlendFactor_DstAlpha,
    [GX_FACTOR_INVERSE_TARGET_ALPHA] = DkBlendFactor_InvDstAlpha, [GX_FACTOR_SOURCE1_ALPHA] = DkBlendFactor_Src1Alpha,
    [GX_FACTOR_INVERSE_SOURCE1_ALPHA] = DkBlendFactor_InvSrc1Alpha,
  };
  return factor >= 0 && factor < (int)(sizeof factors / sizeof factors[0]) ? factors[factor] : DkBlendFactor_One;
}

DkCompareOp deko_compare(int test) { return (DkCompareOp)(DkCompareOp_Never + (test & 7)); }  // Both in the chip's order.

DkFace deko_cull(int cull) {
  switch (cull) {
    case GX_CULL_FRONT: return DkFace_Front;
    case GX_CULL_BACK: return DkFace_Back;
    case GX_CULL_ALL: return DkFace_FrontAndBack;
    default: return DkFace_None;
  }
}

DkPrimitive deko_primitive(int primitive) {
  switch (primitive) {
    case PRIM_QUADS: case PRIM_QUADS2: return DkPrimitive_Quads;
    case PRIM_TRIANGLES: return DkPrimitive_Triangles;
    case PRIM_STRIP: return DkPrimitive_TriangleStrip;
    case PRIM_FAN: return DkPrimitive_TriangleFan;
    default: return DkPrimitive_Points;
  }
}

DkImageSwizzle deko_swizzle(int channel) {
  switch (channel) {
    case GX_CHANNEL_RED: return DkImageSwizzle_Red;
    case GX_CHANNEL_GREEN: return DkImageSwizzle_Green;
    case GX_CHANNEL_BLUE: return DkImageSwizzle_Blue;
    case GX_CHANNEL_ALPHA: return DkImageSwizzle_Alpha;
    default: return DkImageSwizzle_One;
  }
}

void deko_sampler(const GxSampling *s, DkSampler *sampler) {
  static const DkWrapMode wraps[] = {[GX_WRAP_CLAMP] = DkWrapMode_ClampToEdge, [GX_WRAP_REPEAT] = DkWrapMode_Repeat,
                                     [GX_WRAP_MIRROR] = DkWrapMode_MirroredRepeat};
  dkSamplerDefaults(sampler);
  sampler->magFilter = s->magnify_linear ? DkFilter_Linear : DkFilter_Nearest;
  sampler->minFilter = s->minify_linear ? DkFilter_Linear : DkFilter_Nearest;
  sampler->mipFilter = s->mip_mode == GX_MIP_LINEAR ? DkMipFilter_Linear : s->mip_mode == GX_MIP_NEAREST ? DkMipFilter_Nearest : DkMipFilter_None;
  sampler->wrapMode[0] = wraps[s->wrap_s <= GX_WRAP_MIRROR ? s->wrap_s : GX_WRAP_CLAMP];
  sampler->wrapMode[1] = wraps[s->wrap_t <= GX_WRAP_MIRROR ? s->wrap_t : GX_WRAP_CLAMP];
  sampler->wrapMode[2] = DkWrapMode_ClampToEdge;
  sampler->lodClampMin = (float)s->min_level / 16.0f;
  // Without smaller versions the level may still rise a little, so shrinking and growing stay
  // apart (gx_vulkan_pipeline.c's NO_MIPMAP_MAX_LOD, Vulkan's own recipe).
  sampler->lodClampMax = s->mip_mode == GX_MIP_NONE ? 0.25f : (float)s->max_level / 16.0f;
  sampler->maxAnisotropy = (float)(1 << (s->anisotropy & 3));
}

static int64_t scaled(int64_t value, int numerator, int denominator) { return value * numerator / denominator; }

int deko_scaled_rect(const GxRectangle *from, int numerator, int denominator, uint32_t width, uint32_t height, DkScissor *out) {
  int64_t left = scaled(from->x, numerator, denominator), top = scaled(from->y, numerator, denominator);
  int64_t right = scaled((int64_t)from->x + from->width, numerator, denominator);
  int64_t bottom = scaled((int64_t)from->y + from->height, numerator, denominator);
  if (left < 0) left = 0;
  if (top < 0) top = 0;
  if (right > width) right = width;
  if (bottom > height) bottom = height;
  if (right <= left || bottom <= top) {
    out->x = out->y = out->width = out->height = 0;
    return 0;
  }
  out->x = (uint32_t)left, out->y = (uint32_t)top, out->width = (uint32_t)(right - left), out->height = (uint32_t)(bottom - top);
  return 1;
}

int deko_fill_rects(const GxFill *fills, int count, int numerator, int denominator, uint32_t width, uint32_t height,
                    DkScissor *areas, float (*colors)[4], int most) {
  int out = 0;
  for (int i = 0; i < count && out < most; i++) {
    GxRectangle r = {fills[i].x, fills[i].y, fills[i].width, fills[i].height};
    if (!deko_scaled_rect(&r, numerator, denominator, width, height, &areas[out])) continue;
    for (int c = 0; c < 4; c++) colors[out][c] = (float)((fills[i].rgba >> (c * 8)) & 255) / 255.0f;
    out++;
  }
  return out;
}

// deko3d with DkDeviceFlags_OriginUpperLeft puts clip space's y = +1 at the viewport's top row (its
// scaleY is -height / 2), which is OpenGL's clip space on a picture stored top row first: the
// runtime's shaders as they are, and the game's top-left rectangles unchanged.
void deko_viewport(const GxViewport *v, int numerator, int denominator, DkViewport *out) {
  float scale = (float)numerator / (float)denominator;
  out->x = v->x * scale, out->y = v->y * scale, out->width = v->width * scale, out->height = v->height * scale;
  out->near = v->depth_near, out->far = v->depth_far;
}

void deko_pick_pixels(const uint8_t *whole, int width, int height, int area_width, int area_height, uint8_t *out) {
  for (int y = 0; y < area_height; y++) {
    int from_y = (int)(((int64_t)y * 2 + 1) * height / ((int64_t)area_height * 2));
    for (int x = 0; x < area_width; x++) {
      int from_x = (int)(((int64_t)x * 2 + 1) * width / ((int64_t)area_width * 2));
      memcpy(out + ((size_t)y * area_width + x) * 4, whole + ((size_t)from_y * width + from_x) * 4, 4);
    }
  }
}

static uint32_t align_up(uint32_t value, uint32_t to) { return (value + to - 1) / to * to; }

DkTileSize deko_tile_height(uint32_t height) {
  uint32_t gobs = (height + height / 2 + 7) / 8;
  int tile = gobs >= 16 ? 4 : gobs >= 8 ? 3 : gobs >= 4 ? 2 : gobs >= 2 ? 1 : 0;
  while (tile > 0 && (8u << (tile - 1)) >= height) tile--;
  return (DkTileSize)tile;
}

uint32_t deko_upload_layout(uint32_t width, uint32_t height, uint32_t levels, uint32_t pitch_align, uint32_t level_align,
                            DekoLevel *out) {
  uint32_t at = 0;
  for (uint32_t level = 0; level < levels; level++) {
    uint32_t w = width >> level ? width >> level : 1, h = height >> level ? height >> level : 1;
    at = align_up(at, level_align);
    out[level] = (DekoLevel){w, h, align_up(w * 4, pitch_align), at};
    at += out[level].pitch * h;
  }
  return at;
}

void deko_rows_copy(uint8_t *to, const uint8_t *from, uint32_t width, uint32_t height, uint32_t pitch) {
  for (uint32_t row = 0; row < height; row++) memcpy(to + (size_t)row * pitch, from + (size_t)row * width * 4, (size_t)width * 4);
}

uint32_t deko_heap_take_evicting(DekoHeap *heap, uint32_t bytes, uint32_t alignment, int count, int keep,
                                 unsigned (*age)(int slot, void *user), void (*evict)(int slot, void *user), void *user) {
  for (;;) {
    uint32_t at = deko_heap_alloc(heap, bytes, alignment);
    if (at != UINT32_MAX) return at;
    int oldest = -1;
    unsigned oldest_age = 0;
    for (int i = 0; i < count; i++) {
      unsigned a = i == keep ? 0 : age(i, user);
      if (a && (oldest < 0 || a < oldest_age)) oldest = i, oldest_age = a;
    }
    if (oldest < 0) return UINT32_MAX;
    evict(oldest, user);
  }
}

int deko_read_must_wait(DekoReadCounts *counts, int pending, int signalled) {
  if (!pending) return 0;
  if (signalled) {
    counts->back_already++;
    return 0;
  }
  counts->waits++;
  return 1;
}

unsigned deko_block_stages(int block, int pixel_block, int one_stage) {
  if (!one_stage) return DEKO_STAGE_VERTEX | DEKO_STAGE_FRAGMENT;
  return block == pixel_block ? DEKO_STAGE_FRAGMENT : DEKO_STAGE_VERTEX;
}
