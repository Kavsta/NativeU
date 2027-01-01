// SPDX-License-Identifier: MPL-2.0
// Switch: the deko3d backend's (gx_deko.c) parts that need no console, so the host's unit tests
// (test/c/test_deko_logic.c) run them as they are: the shader pack, the image heap, rings, the
// mapping of GxBackend's state to deko3d's, rectangles at the picture's scale, and reading a
// picture back at the Wii's own size. Only deko3d.h's enums are used; nothing here calls deko3d.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <deko3d.h>

#include "../../../recomp/runtime/gx_backend.h"

// Must match tools/wii_dksh_pack.py's PREFIX byte for byte.
#define DEKO_PREFIX                             \
  "#version 460\n"                              \
  "#define GX_VARYING(n) layout(location = n)\n" \
  "#define GX_BLOCK(n) layout(std140, binding = n)\n" \
  "#define GX_MAP(n) layout(binding = n)\n"     \
  "#define GX_DEPTH(z, w) ((z) + (w))\n"        \
  "#define GX_EARLY_TESTS\n"

enum { DEKO_PACK_VERSION = 1, DEKO_PACK_ALIGN = 256, DEKO_PACK_HEADER = 16, DEKO_PACK_ENTRY = 16 };

uint32_t deko_fnv32(const char *text);

// The pack (tools/wii_dksh_pack.py) as loaded into memory.
typedef struct {
  const uint8_t *data;
  size_t bytes;
  uint32_t count;
} DekoPack;
// 0 if `data` is a whole, well-formed pack built with this prefix; a reason otherwise.
const char *deko_pack_open(DekoPack *pack, const uint8_t *data, size_t bytes);
// The DKSH for `key`, or 0.
const uint8_t *deko_pack_find(const DekoPack *pack, uint64_t key, uint32_t *size);

// First-fit ranges of one block of memory, freed ranges joined with their neighbours.
enum { DEKO_HEAP_RANGES = 4096 };
typedef struct {
  uint32_t size, count;
  struct { uint32_t at, bytes; } free[DEKO_HEAP_RANGES];
} DekoHeap;
void deko_heap_init(DekoHeap *heap, uint32_t size);
// The offset, a multiple of `alignment` (a power of two), or UINT32_MAX when nothing fits.
uint32_t deko_heap_alloc(DekoHeap *heap, uint32_t bytes, uint32_t alignment);
void deko_heap_free(DekoHeap *heap, uint32_t at, uint32_t bytes);
uint32_t deko_heap_free_bytes(const DekoHeap *heap);
// deko_heap_alloc, letting go of other holders' memory, oldest first, until it fits: `age`
// gives slot i's age (0 = holds nothing; lower = older), `evict` frees slot i's memory. Slot
// `keep` is never let go. UINT32_MAX when even all of them aren't enough.
uint32_t deko_heap_take_evicting(DekoHeap *heap, uint32_t bytes, uint32_t alignment, int count, int keep,
                                 unsigned (*age)(int slot, void *user), void (*evict)(int slot, void *user), void *user);

// A ring filled from 0 each frame: the offset, or UINT32_MAX when full.
typedef struct { uint32_t size, used; } DekoRing;
uint32_t deko_ring_take(DekoRing *ring, uint32_t bytes, uint32_t alignment);

// GxBackend's values as deko3d's.
DkBlendFactor deko_blend_factor(int factor);
DkCompareOp deko_compare(int test);
DkFace deko_cull(int cull);
DkPrimitive deko_primitive(int primitive);  // DkPrimitive_Points for one it can't draw.
DkImageSwizzle deko_swizzle(int channel);
void deko_sampler(const GxSampling *sampling, DkSampler *sampler);

// A rectangle of the game's pixels at the picture's scale, inside a picture of width x height.
// Returns 0 when nothing of it is left.
int deko_scaled_rect(const GxRectangle *from, int numerator, int denominator, uint32_t width, uint32_t height,
                     DkScissor *out);
// GxBackend.fill (hud.h's overlays) at the picture's scale: each fill's rectangle as a scissor (deko_scaled_rect, so
// clipped to the picture; rectangles left with no area are dropped) and its color as four floats 0..1, red from the low
// byte. Up to `most`; returns how many.
int deko_fill_rects(const GxFill *fills, int count, int numerator, int denominator, uint32_t width, uint32_t height,
                    DkScissor *areas, float (*colors)[4], int most);
void deko_viewport(const GxViewport *from, int numerator, int denominator, DkViewport *out);

// From a read back of `width` x `height` pixels of 4 bytes, top row first, covering `area` of the game's
// pixels: each of the game's pixels takes the one at its middle (gx_gl.c's read_picture, rows not turned).
void deko_pick_pixels(const uint8_t *whole, int width, int height, int area_width, int area_height, uint8_t *out);

// Uploads through the 2D engine: each level of a `width` x `height` RGBA8 texture as a pitch-linear
// picture in the staging memory, rows `pitch` bytes apart (a multiple of `pitch_align`), each level
// starting at a multiple of `level_align`. Fills out[0..levels) and returns the bytes all take.
typedef struct { uint32_t width, height, pitch, offset; } DekoLevel;
uint32_t deko_upload_layout(uint32_t width, uint32_t height, uint32_t levels, uint32_t pitch_align, uint32_t level_align,
                            DekoLevel *out);
// The tile height (in GOBs of 8 rows) for a block-linear 2D image `height` rows tall: deko3d's own pick
// (dkImageLayoutInitialize: 1.5 x the height in GOBs, rounded down to a power of two, at most 16), made no
// taller than the texture unit uses for the image's first level. For a tile at least twice the height
// (8 << (tile - 1) >= height, e.g. 6-8 rows -> two GOBs) the texture unit samples level 0 with the
// smaller tile, as it does every smaller level (deko3d's calcLevelOffset agrees), while deko3d hands
// the copy and 2D engines the tile as picked: an upload then lands in another layout (the 64x8 dialog
// sides grey and one 16-pixel block off) and writes past the image's end. Picking the smaller tile
// up front gives every engine the same layout.
DkTileSize deko_tile_height(uint32_t height);
// Copies one level's tight rows (width * 4 bytes each) to rows `pitch` bytes apart.
void deko_rows_copy(uint8_t *to, const uint8_t *from, uint32_t width, uint32_t height, uint32_t pitch);

// A read back's fence when its bytes are asked for (gx_deko.c read_wait): one already signalled is
// "back already", only one still running is a wait. Returns 1 when the caller must wait on the fence.
// (hw8's present line counted every pending read as a wait, signalled or not: kirbyhw8slow.)
typedef struct { uint64_t waits, back_already; } DekoReadCounts;
int deko_read_must_wait(DekoReadCounts *counts, int pending, int signalled);

// The shader stages that read constant block `block` (DEKO_STAGE_VERTEX | DEKO_STAGE_FRAGMENT): the
// fragment text declares only the pixel block (gx_tev.c), the vertex text every other one
// (gx_transform.c, gx_light.c). With `one_stage` off (NX_WII_DEKO_ONE_STAGE unset) every block goes to
// both, as before. Binding a block to the stage that never reads it was a second command a block a
// draw (hw9 HW profile: dkCmdBufBindUniformBuffers 1.2 ms a picture of the GX thread).
enum { DEKO_STAGE_VERTEX = 1, DEKO_STAGE_FRAGMENT = 2 };
unsigned deko_block_stages(int block, int pixel_block, int one_stage);
