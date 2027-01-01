// The deko3d backend's console-free parts (platform/switch/src/gx_deko_logic.c), on synthetic data.
//   test_deko_logic <pack file> <expected.txt>   expected: "key size first_byte" lines, from the pack tool
// Prints the prefix hash and a few text keys for test_recomp_switch_platform.py to compare with the tool.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>

#include "../../platform/switch/src/gx_deko_logic.h"
#include "../../platform/switch/src/nx_wii.h"
#include "../../platform/switch/src/nx_census.h"

static int failures;
#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

void nx_wii_log(const char *format, ...) { (void)format; }

static uint8_t *read_all(const char *path, size_t *bytes) {
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);
  uint8_t *data = malloc((size_t)size + 1);
  *bytes = fread(data, 1, (size_t)size, file);
  fclose(file);
  return data;
}

static void put32(uint8_t *at, uint32_t value) { for (int i = 0; i < 4; i++) at[i] = (uint8_t)(value >> (i * 8)); }

static void packs(const char *pack_path, const char *expected_path) {
  size_t bytes = 0, listed = 0;
  uint8_t *data = read_all(pack_path, &bytes);
  char *expected = (char *)read_all(expected_path, &listed);
  CHECK(data && expected);
  if (!data || !expected) return;
  expected[listed] = 0;
  DekoPack pack;
  CHECK(deko_pack_open(&pack, data, bytes) == 0);
  unsigned lines = 0;
  for (char *line = strtok(expected, "\n"); line; line = strtok(0, "\n")) {
    unsigned long long key;
    unsigned size, first;
    if (sscanf(line, "%llx %u %u", &key, &size, &first) != 3) continue;
    lines++;
    uint32_t found_size = 0;
    const uint8_t *found = deko_pack_find(&pack, key, &found_size);
    CHECK(found && found_size == size && found[0] == first);
    CHECK(found && (size_t)(found - data) % DEKO_PACK_ALIGN == 0);
    CHECK(!deko_pack_find(&pack, key + 1, &found_size) || 1);  // Neighbours may exist; the exact key matters.
  }
  CHECK(lines == pack.count);
  uint32_t count = pack.count;
  uint32_t size = 0;
  CHECK(!deko_pack_find(&pack, 0x0123456789abcdefull, &size));  // Not in the pack.

  // Each kind of damage is refused, and an empty pack is fine.
  uint8_t *copy = malloc(bytes);
  memcpy(copy, data, bytes), copy[0] = 'X';
  CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  memcpy(copy, data, bytes), put32(copy + 4, 2);
  CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  memcpy(copy, data, bytes), put32(copy + 12, deko_fnv32(DEKO_PREFIX) ^ 1);
  CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  CHECK(deko_pack_open(&pack, data, DEKO_PACK_HEADER + 8) != 0);  // Table cut short.
  deko_pack_open(&pack, data, bytes);
  size_t end = 0;  // Where the last shader ends: the padding after it may go, one byte of it may not.
  for (uint32_t i = 0; i < pack.count; i++) {
    const uint8_t *entry = data + DEKO_PACK_HEADER + (size_t)i * DEKO_PACK_ENTRY;
    size_t to = (size_t)entry[8] | (size_t)entry[9] << 8 | (size_t)entry[10] << 16 | (size_t)entry[11] << 24;
    to += (size_t)entry[12] | (size_t)entry[13] << 8 | (size_t)entry[14] << 16 | (size_t)entry[15] << 24;
    if (to > end) end = to;
  }
  CHECK(deko_pack_open(&pack, data, end) == 0);
  CHECK(deko_pack_open(&pack, data, end - 1) != 0);  // Last shader cut short.
  deko_pack_open(&pack, data, bytes);
  CHECK(count >= 2);
  if (count >= 2) {
    memcpy(copy, data, bytes);  // Two entries swapped: out of order.
    uint8_t entry[DEKO_PACK_ENTRY];
    memcpy(entry, copy + DEKO_PACK_HEADER, DEKO_PACK_ENTRY);
    memcpy(copy + DEKO_PACK_HEADER, copy + DEKO_PACK_HEADER + DEKO_PACK_ENTRY, DEKO_PACK_ENTRY);
    memcpy(copy + DEKO_PACK_HEADER + DEKO_PACK_ENTRY, entry, DEKO_PACK_ENTRY);
    CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  }
  memcpy(copy, data, bytes), put32(copy + DEKO_PACK_HEADER + 8, 16 * 1024 + 4);  // Misaligned.
  CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  memcpy(copy, data, bytes), put32(copy + DEKO_PACK_HEADER + 12, 0);  // Empty shader.
  CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  memcpy(copy, data, bytes), put32(copy + DEKO_PACK_HEADER + 8, 0);  // Inside the header.
  CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  if (count >= 2) {
    memcpy(copy, data, bytes);  // Two entries with one key.
    memcpy(copy + DEKO_PACK_HEADER + DEKO_PACK_ENTRY, copy + DEKO_PACK_HEADER, 8);
    CHECK(deko_pack_open(&pack, copy, bytes) != 0);
  }
  {  // 15 entries end the table at 256 exactly: the first shader may start right there.
    enum { N = 15 };
    static uint8_t built[256 + N * 256];
    memset(built, 0, sizeof built);
    memcpy(built, "WDKP", 4), put32(built + 4, DEKO_PACK_VERSION), put32(built + 8, N), put32(built + 12, deko_fnv32(DEKO_PREFIX));
    for (int i = 0; i < N; i++) {
      uint8_t *entry = built + DEKO_PACK_HEADER + i * DEKO_PACK_ENTRY;
      put32(entry, (uint32_t)i + 1), put32(entry + 4, 0), put32(entry + 8, 256 + (uint32_t)i * 256), put32(entry + 12, 256);
      built[256 + i * 256] = (uint8_t)(i + 1);
    }
    CHECK(deko_pack_open(&pack, built, sizeof built) == 0 && pack.count == N);
    uint32_t got = 0;
    for (int i = 0; i < N; i++) CHECK(deko_pack_find(&pack, (uint64_t)i + 1, &got) && got == 256);
    CHECK(deko_pack_find(&pack, 1, &got)[0] == 1 && deko_pack_find(&pack, N, &got)[0] == N);
    CHECK(!deko_pack_find(&pack, 0, &got) && !deko_pack_find(&pack, N + 1, &got));
    CHECK(deko_pack_open(&pack, built, sizeof built - 1) != 0);
  }
  uint8_t empty[DEKO_PACK_HEADER] = {'W', 'D', 'K', 'P'};
  put32(empty + 4, DEKO_PACK_VERSION), put32(empty + 12, deko_fnv32(DEKO_PREFIX));
  CHECK(deko_pack_open(&pack, empty, sizeof empty) == 0 && pack.count == 0 && !deko_pack_find(&pack, 1, &size));
  free(copy);
  free(data);
  free(expected);
}

// The heap against a byte map of what's taken.
static void heaps(void) {
  static DekoHeap heap;
  deko_heap_init(&heap, 4096);
  CHECK(deko_heap_free_bytes(&heap) == 4096);
  uint32_t a = deko_heap_alloc(&heap, 100, 1), b = deko_heap_alloc(&heap, 100, 256), c = deko_heap_alloc(&heap, 1000, 1024);
  CHECK(a == 0 && b == 256 && c == 1024);
  CHECK(deko_heap_free_bytes(&heap) == 4096 - 1200);
  CHECK(deko_heap_alloc(&heap, 4096, 1) == UINT32_MAX);
  CHECK(deko_heap_alloc(&heap, 0, 1) == UINT32_MAX && deko_heap_alloc(&heap, 8, 3) == UINT32_MAX && deko_heap_alloc(&heap, 8, 0) == UINT32_MAX);
  uint32_t d = deko_heap_alloc(&heap, 156, 1);  // Fits in the gap between a and b.
  CHECK(d == 100);
  deko_heap_free(&heap, b, 100);
  deko_heap_free(&heap, a, 100);
  deko_heap_free(&heap, d, 156);
  deko_heap_free(&heap, c, 1000);
  CHECK(heap.count == 1 && heap.free[0].at == 0 && heap.free[0].bytes == 4096);  // All joined again.
  CHECK(deko_heap_alloc(&heap, 4096, 4096) == 0);
  deko_heap_free(&heap, 0, 4096);

  enum { SIZE = 1 << 16, TAKES = 512 };
  static uint8_t used[SIZE];
  struct { uint32_t at, bytes; } taken[TAKES];
  int count = 0;
  deko_heap_init(&heap, SIZE);
  memset(used, 0, sizeof used);
  uint32_t seed = 12345;
  int overlaps = 0, misaligned = 0;
  for (int step = 0; step < 20000; step++) {
    seed = seed * 1103515245u + 12345u;
    if ((seed >> 16) % 3 && count < TAKES) {
      uint32_t bytes = 1 + (seed >> 8) % 3000, alignment = 1u << ((seed >> 4) % 10);
      uint32_t at = deko_heap_alloc(&heap, bytes, alignment);
      if (at == UINT32_MAX) continue;
      misaligned += at % alignment != 0 || at + bytes > SIZE;
      for (uint32_t i = at; i < at + bytes && i < SIZE; i++) overlaps += used[i], used[i] = 1;
      taken[count].at = at, taken[count++].bytes = bytes;
    } else if (count) {
      int which = (int)((seed >> 12) % (uint32_t)count);
      for (uint32_t i = taken[which].at; i < taken[which].at + taken[which].bytes; i++) used[i] = 0;
      deko_heap_free(&heap, taken[which].at, taken[which].bytes);
      taken[which] = taken[--count];
    }
    uint32_t free_now = 0;
    for (int i = 0; i < SIZE; i++) free_now += !used[i];
    if (deko_heap_free_bytes(&heap) != free_now) { CHECK(deko_heap_free_bytes(&heap) == free_now); break; }
  }
  CHECK(overlaps == 0 && misaligned == 0);
  for (uint32_t i = 1; i < heap.count; i++) CHECK(heap.free[i - 1].at + heap.free[i - 1].bytes < heap.free[i].at);  // Ordered, apart.
  while (count) deko_heap_free(&heap, taken[count - 1].at, taken[count - 1].bytes), count--;
  CHECK(heap.count == 1 && heap.free[0].bytes == SIZE);

  // A table of free ranges that's full: one more lone range is dropped, never written past the table.
  deko_heap_init(&heap, 2 * DEKO_HEAP_RANGES + 2);
  for (uint32_t i = 0; i < 2 * DEKO_HEAP_RANGES + 2; i++) CHECK(deko_heap_alloc(&heap, 1, 1) == i);
  CHECK(heap.count == 0);
  for (uint32_t i = 0; i < DEKO_HEAP_RANGES; i++) deko_heap_free(&heap, i * 2, 1);
  CHECK(heap.count == DEKO_HEAP_RANGES);
  deko_heap_free(&heap, 2 * DEKO_HEAP_RANGES, 1);
  CHECK(heap.count == DEKO_HEAP_RANGES && deko_heap_free_bytes(&heap) == DEKO_HEAP_RANGES);
  deko_heap_free(&heap, 1, 1);  // Joins its neighbours: the table shrinks.
  CHECK(heap.count == DEKO_HEAP_RANGES - 1 && heap.free[0].at == 0 && heap.free[0].bytes == 3);
  // Large alignments leave a piece before and after.
  deko_heap_init(&heap, 1 << 20);
  deko_heap_free(&heap, 0, 0);
  CHECK(deko_heap_alloc(&heap, 16, 1 << 19) == 0 && deko_heap_alloc(&heap, 16, 1 << 19) == 1 << 19);
}

static void rings(void) {
  DekoRing ring = {1024, 0};
  CHECK(deko_ring_take(&ring, 10, 256) == 0);
  CHECK(deko_ring_take(&ring, 10, 256) == 256);
  CHECK(deko_ring_take(&ring, 500, 256) == 512);
  CHECK(ring.used == 1012);
  CHECK(deko_ring_take(&ring, 12, 4) == 1012);
  CHECK(deko_ring_take(&ring, 1, 1) == UINT32_MAX);  // Full.
  CHECK(deko_ring_take(&ring, 0, 1) == 1024);  // Nothing more fits, but nothing fits exactly.
  ring.used = 1000;
  CHECK(deko_ring_take(&ring, 1, 256) == UINT32_MAX);  // Aligned past the end.
}

static void mappings(void) {
  static const DkBlendFactor factors[] = {
    DkBlendFactor_Zero, DkBlendFactor_One, DkBlendFactor_SrcColor, DkBlendFactor_InvSrcColor, DkBlendFactor_DstColor,
    DkBlendFactor_InvDstColor, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendFactor_DstAlpha,
    DkBlendFactor_InvDstAlpha, DkBlendFactor_Src1Alpha, DkBlendFactor_InvSrc1Alpha,
  };
  for (int i = 0; i < 12; i++) CHECK(deko_blend_factor(i) == factors[i]);
  CHECK(deko_blend_factor(12) == DkBlendFactor_One && deko_blend_factor(-1) == DkBlendFactor_One);
  static const DkCompareOp tests[] = {DkCompareOp_Never, DkCompareOp_Less, DkCompareOp_Equal, DkCompareOp_Lequal,
                                      DkCompareOp_Greater, DkCompareOp_NotEqual, DkCompareOp_Gequal, DkCompareOp_Always};
  for (int i = 0; i < 8; i++) CHECK(deko_compare(i) == tests[i]);
  CHECK(deko_cull(GX_CULL_NONE) == DkFace_None && deko_cull(GX_CULL_FRONT) == DkFace_Front && deko_cull(GX_CULL_BACK) == DkFace_Back &&
        deko_cull(GX_CULL_ALL) == DkFace_FrontAndBack);
  CHECK(deko_primitive(PRIM_QUADS) == DkPrimitive_Quads && deko_primitive(PRIM_QUADS2) == DkPrimitive_Quads);
  CHECK(deko_primitive(PRIM_TRIANGLES) == DkPrimitive_Triangles && deko_primitive(PRIM_STRIP) == DkPrimitive_TriangleStrip);
  CHECK(deko_primitive(PRIM_FAN) == DkPrimitive_TriangleFan && deko_primitive(PRIM_LINES) == DkPrimitive_Points);
  CHECK(deko_swizzle(GX_CHANNEL_RED) == DkImageSwizzle_Red && deko_swizzle(GX_CHANNEL_GREEN) == DkImageSwizzle_Green &&
        deko_swizzle(GX_CHANNEL_BLUE) == DkImageSwizzle_Blue && deko_swizzle(GX_CHANNEL_ALPHA) == DkImageSwizzle_Alpha &&
        deko_swizzle(GX_CHANNEL_ONE) == DkImageSwizzle_One);

  GxSampling s;
  DkSampler d;
  memset(&s, 0, sizeof s);
  s.wrap_s = GX_WRAP_REPEAT, s.wrap_t = GX_WRAP_MIRROR, s.magnify_linear = 1, s.mip_mode = GX_MIP_LINEAR, s.min_level = 8,
  s.max_level = 40, s.anisotropy = 2;
  deko_sampler(&s, &d);
  CHECK(d.wrapMode[0] == DkWrapMode_Repeat && d.wrapMode[1] == DkWrapMode_MirroredRepeat);
  CHECK(d.magFilter == DkFilter_Linear && d.minFilter == DkFilter_Nearest && d.mipFilter == DkMipFilter_Linear);
  CHECK(d.lodClampMin == 0.5f && d.lodClampMax == 2.5f && d.maxAnisotropy == 4.0f);
  s.wrap_s = GX_WRAP_CLAMP, s.wrap_t = 7, s.minify_linear = 1, s.magnify_linear = 0, s.mip_mode = GX_MIP_NEAREST, s.anisotropy = 0;
  deko_sampler(&s, &d);
  CHECK(d.wrapMode[0] == DkWrapMode_ClampToEdge && d.wrapMode[1] == DkWrapMode_ClampToEdge);
  CHECK(d.minFilter == DkFilter_Linear && d.magFilter == DkFilter_Nearest && d.mipFilter == DkMipFilter_Nearest && d.maxAnisotropy == 1.0f);
  s.wrap_s = GX_WRAP_MIRROR, s.wrap_t = GX_WRAP_REPEAT;
  deko_sampler(&s, &d);
  CHECK(d.wrapMode[0] == DkWrapMode_MirroredRepeat && d.wrapMode[1] == DkWrapMode_Repeat && d.wrapMode[2] == DkWrapMode_ClampToEdge);
  s.mip_mode = GX_MIP_NONE;
  deko_sampler(&s, &d);
  CHECK(d.mipFilter == DkMipFilter_None && d.lodClampMax == 0.25f && d.lodClampMin == 0.5f);
}

// deko3d's pick (dk_image.cpp pickTileSize on 1.5 x the height) and the texture unit's shrink
// (adjustTileSize / Ryujinx MipGobBlocksInY); the pinned values below guard both apart from this model.
static int deko_pick(uint32_t height) {
  uint32_t gobs = (height + height / 2 + 7) / 8;
  int tile = 0;
  while (tile < 4 && gobs >= (2u << tile)) tile++;
  return tile;
}
static int unit_shrink(int tile, uint32_t height) {
  while (tile && (8u << (tile - 1)) >= height) tile--;
  return tile;
}

static void tiles(void) {
  // 64x8 (the dialog sides) and the other 6-8 row images: one GOB, not deko3d's two.
  CHECK(deko_tile_height(8) == DkTileSize_OneGob);
  CHECK(deko_tile_height(7) == DkTileSize_OneGob && deko_tile_height(6) == DkTileSize_OneGob);
  CHECK(deko_pick(8) == DkTileSize_TwoGobs);  // The case that broke.
  // Unchanged where deko3d's pick already fits.
  CHECK(deko_tile_height(1) == DkTileSize_OneGob && deko_tile_height(5) == DkTileSize_OneGob);
  CHECK(deko_tile_height(9) == DkTileSize_TwoGobs && deko_tile_height(16) == DkTileSize_TwoGobs);
  CHECK(deko_tile_height(17) == DkTileSize_FourGobs && deko_tile_height(32) == DkTileSize_FourGobs);
  CHECK(deko_tile_height(64) == DkTileSize_EightGobs && deko_tile_height(128) == DkTileSize_SixteenGobs);
  CHECK(deko_tile_height(528) == DkTileSize_SixteenGobs && deko_tile_height(4096) == DkTileSize_SixteenGobs);
  int changed = 0;
  for (uint32_t height = 1; height <= 2048; height++) {
    int pick = deko_pick(height), tile = (int)deko_tile_height(height);
    CHECK(tile == unit_shrink(pick, height));  // What the texture unit uses for level 0.
    CHECK(unit_shrink(tile, height) == tile);  // ... so it shrinks it no further.
    changed += tile != pick;
  }
  CHECK(changed == 3);  // Heights 6, 7 and 8 only.
}

// (boomblox-nxmeter-1231) GxBackend.fill: rectangles at the scale, clipped, empty ones dropped, colors red-low, `most`.
static void fills(void) {
  GxFill f[4] = {{10, 20, 5, 6, 0xff0080ffu}, {700, 0, 10, 10, 0xffffffffu}, {630, 440, 20, 20, 0x00000000u}, {1, 2, 3, 4, 0x40302010u}};
  DkScissor areas[4];
  float colors[4][4];
  int n = deko_fill_rects(f, 4, 2, 1, 1280, 896, areas, colors, 4);
  CHECK(n == 3);  // the one right of the picture has no area left
  CHECK(areas[0].x == 20 && areas[0].y == 40 && areas[0].width == 10 && areas[0].height == 12);
  CHECK(colors[0][0] == 1 && colors[0][1] == 128 / 255.0f && colors[0][2] == 0 && colors[0][3] == 1);
  CHECK(areas[1].x == 1260 && areas[1].y == 880 && areas[1].width == 20 && areas[1].height == 16);  // clipped at the corner
  CHECK(colors[1][0] == 0 && colors[1][3] == 0);
  CHECK(areas[2].x == 2 && areas[2].y == 4 && areas[2].width == 6 && areas[2].height == 8);
  CHECK(colors[2][0] == 0x10 / 255.0f && colors[2][1] == 0x20 / 255.0f && colors[2][2] == 0x30 / 255.0f && colors[2][3] == 0x40 / 255.0f);
  CHECK(deko_fill_rects(f, 4, 2, 1, 1280, 896, areas, colors, 1) == 1 && areas[0].x == 20);  // up to `most`
  CHECK(deko_fill_rects(f, 0, 2, 1, 1280, 896, areas, colors, 4) == 0);
  CHECK(deko_fill_rects(f + 1, 1, 2, 1, 1280, 896, areas, colors, 4) == 0);
  CHECK(deko_fill_rects(f + 3, 1, 3, 1, 1920, 1344, areas, colors, 4) == 1 && areas[0].x == 3 && areas[0].width == 9);
}

static void rectangles(void) {
  DkScissor out;
  GxRectangle r = {10, 20, 100, 50};
  CHECK(deko_scaled_rect(&r, 2, 1, 1280, 1056, &out) && out.x == 20 && out.y == 40 && out.width == 200 && out.height == 100);
  CHECK(deko_scaled_rect(&r, 5, 2, 1600, 1320, &out) && out.x == 25 && out.y == 50 && out.width == 250 && out.height == 125);
  GxRectangle odd = {1, 1, 1, 1};  // 5/2: from 2 (2.5 down) to 5: the right edge counts from x + width.
  CHECK(deko_scaled_rect(&odd, 5, 2, 1600, 1320, &out) && out.x == 2 && out.width == 3);
  GxRectangle outside = {-10, -10, 700, 600};  // Clamped to the picture.
  CHECK(deko_scaled_rect(&outside, 2, 1, 1280, 1056, &out) && out.x == 0 && out.y == 0 && out.width == 1280 && out.height == 1056);
  GxRectangle gone = {700, 0, 10, 10}, flat = {0, 0, 0, 10};
  CHECK(!deko_scaled_rect(&gone, 2, 1, 1280, 1056, &out) && out.width == 0);
  CHECK(!deko_scaled_rect(&flat, 2, 1, 1280, 1056, &out));
  GxRectangle thin = {0, 0, 10, 0}, below = {0, 600, 10, 10};
  CHECK(!deko_scaled_rect(&thin, 2, 1, 1280, 1056, &out) && !deko_scaled_rect(&below, 2, 1, 1280, 1056, &out));
  GxViewport v = {10, 20, 300, 200, 0.25f, 0.75f};
  DkViewport dv;
  deko_viewport(&v, 2, 1, &dv);
  CHECK(dv.x == 20 && dv.y == 40 && dv.width == 600 && dv.height == 400 && dv.near == 0.25f && dv.far == 0.75f);
  deko_viewport(&v, 3, 2, &dv);
  CHECK(dv.x == 15 && dv.y == 30 && dv.width == 450 && dv.height == 300);
}

static void picking(void) {
  enum { W = 8, H = 6 };
  uint8_t whole[W * H * 4], out[4 * 3 * 4];
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) whole[(y * W + x) * 4] = (uint8_t)x, whole[(y * W + x) * 4 + 1] = (uint8_t)y, whole[(y * W + x) * 4 + 2] = 7, whole[(y * W + x) * 4 + 3] = 9;
  deko_pick_pixels(whole, W, H, 4, 3, out);  // Half size: each takes the pixel at its middle, rows not turned.
  int good = 1;
  for (int y = 0; y < 3; y++)
    for (int x = 0; x < 4; x++) {
      const uint8_t *p = out + (y * 4 + x) * 4;
      good &= p[0] == x * 2 + 1 && p[1] == y * 2 + 1 && p[2] == 7 && p[3] == 9;
    }
  CHECK(good);
  uint8_t same[W * H * 4];
  deko_pick_pixels(whole, W, H, W, H, same);
  CHECK(!memcmp(same, whole, sizeof whole));  // At its own size, unchanged.
}

// Pitch-linear upload pictures: pitches, level starts, total, and the rows landing where the pitch says.
static void uploads(void) {
  DekoLevel l[8];
  uint32_t total = deko_upload_layout(64, 8, 1, 64, 512, l);
  CHECK(l[0].width == 64 && l[0].height == 8 && l[0].pitch == 256 && l[0].offset == 0 && total == 2048);
  total = deko_upload_layout(8, 64, 1, 64, 512, l);  // 32 bytes a row: padded to 64.
  CHECK(l[0].pitch == 64 && total == 64 * 64);
  total = deko_upload_layout(20, 6, 3, 64, 512, l);  // 20x6, 10x3, 5x1
  CHECK(l[0].pitch == 128 && l[0].offset == 0);
  CHECK(l[1].width == 10 && l[1].height == 3 && l[1].pitch == 64 && l[1].offset == 1024);
  CHECK(l[2].width == 5 && l[2].height == 1 && l[2].pitch == 64 && l[2].offset == 1536);
  CHECK(total == 1536 + 64);
  total = deko_upload_layout(1, 1, 4, 64, 512, l);  // Levels below 1x1 stay 1x1.
  CHECK(l[3].width == 1 && l[3].height == 1 && l[3].offset == 1536 && total == 1600);
  total = deko_upload_layout(16, 2, 2, 64, 512, l);  // A level ending on the boundary starts the next there.
  CHECK(l[0].pitch == 64 && l[1].offset == 512 && total == 512 + 64);
  total = deko_upload_layout(128, 4, 1, 64, 512, l);
  CHECK(l[0].pitch == 512 && total == 2048);
  uint8_t from[3 * 2 * 4], to[2 * 64];
  for (int i = 0; i < (int)sizeof from; i++) from[i] = (uint8_t)(i + 1);
  memset(to, 0xee, sizeof to);
  deko_rows_copy(to, from, 3, 2, 64);
  CHECK(!memcmp(to, from, 12) && !memcmp(to + 64, from + 12, 12));
  CHECK(to[12] == 0xee && to[63] == 0xee && to[76] == 0xee);
}

// The scripted route: one-shots, repeats, windows, junk.
static char script_log[512];
static void script_note(const char *command, void *user) {
  (void)user;
  strncat(script_log, command, sizeof script_log - strlen(script_log) - 2);
  strcat(script_log, "|");
}
static int script_run(const char *script, double before, double now) {
  script_log[0] = 0;
  return nx_wii_input_due(script, before, now, script_note, 0);
}
static void scripts(void) {
  const char *s = "20+1.5:press two;95:press a;100: hold b";
  CHECK(script_run(s, 0, 19.9) == 0);
  CHECK(script_run(s, 19.9, 20.0) == 1 && !strcmp(script_log, "press two|"));  // The first firing is at the start.
  CHECK(script_run(s, 20.0, 21.4) == 0);
  CHECK(script_run(s, 21.4, 21.5) == 1);
  CHECK(script_run(s, 21.5, 21.5) == 0);  // No time passed.
  CHECK(script_run(s, 93.6, 95.0) == 2 && !strcmp(script_log, "press two|press a|"));  // 20 + 50 * 1.5 = 95 too.
  CHECK(script_run(s, 99.9, 100.0) == 1 && !strcmp(script_log, "hold b|"));  // Leading spaces go.
  CHECK(script_run(s, 95.0, 96.0) == 0);  // The next repeat is 96.5; 95 itself is not in (95, 96].
  CHECK(script_run(s, 95.0, 96.5) == 1 && !strcmp(script_log, "press two|"));
  CHECK(script_run("5:press a", 0, 4.99) == 0 && script_run("5:press a", 5.0, 9) == 0 && script_run("5:press a", 4.99, 5.0) == 1);
  CHECK(script_run("x:press a;5:;:press b;-1:press a;3+0:press a;3+-1:press a", 0, 100) == 0);
  CHECK(script_run("1:press a;;2:press b;", 0, 10) == 2 && !strcmp(script_log, "press a|press b|"));
  CHECK(script_run(0, 0, 10) == 0);
  CHECK(script_run("0:press a", 0, 1) == 0 && script_run("0:press a", -1, 0) == 1);
}

// rename over an existing file, against a rename that refuses existing names as Horizon's FAT does.
static int fat_renames, fat_fail_at;  // fat_fail_at: that call fails with EIO (0 = none).
static int fat_rename(const char *from, const char *to) {
  struct stat info;
  if (++fat_renames == fat_fail_at) { errno = EIO; return -1; }
  if (!stat(to, &info)) { errno = EEXIST; return -1; }
  return rename(from, to);
}
static void write_text(const char *path, const char *text) { FILE *f = fopen(path, "w"); fputs(text, f); fclose(f); }
static int read_is(const char *path, const char *text) {
  char got[64] = {0};
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  size_t n = fread(got, 1, sizeof got - 1, f);
  fclose(f);
  return n == strlen(text) && !memcmp(got, text, n);
}
static void renames(void) {
  char folder[] = "/tmp/nxrenameXXXXXX", a[64], b[64], d[64];
  if (!mkdtemp(folder)) { CHECK(0); return; }
  snprintf(a, sizeof a, "%s/new", folder), snprintf(b, sizeof b, "%s/old", folder), snprintf(d, sizeof d, "%s/dir", folder);
  write_text(a, "new"), write_text(b, "old");
  char backup[96];
  CHECK(nx_wii_backup_name(b, backup, sizeof backup) && !strcmp(strrchr(backup, '/'), "/.old.old"));
  fat_renames = 0, fat_fail_at = 0;
  // Refused, old one aside, new one in: three renames, no backup left.
  CHECK(nx_wii_rename_with(a, b, fat_rename, unlink) == 0 && read_is(b, "new") && access(a, F_OK) && fat_renames == 3 &&
        access(backup, F_OK));
  // The new one's rename fails after the old one went aside: the old one is put back, the new one stays.
  write_text(a, "lost?");
  fat_renames = 0, fat_fail_at = 3;
  CHECK(nx_wii_rename_with(a, b, fat_rename, unlink) == -1 && errno == EIO && read_is(b, "new") && read_is(a, "lost?") &&
        access(backup, F_OK));
  // Moving the old one aside fails: nothing is removed.
  fat_renames = 0, fat_fail_at = 2;
  CHECK(nx_wii_rename_with(a, b, fat_rename, unlink) == -1 && read_is(b, "new") && read_is(a, "lost?"));
  fat_fail_at = 0;
  // A stale backup beside a whole file goes; the rename then works.
  write_text(backup, "stale");
  CHECK(nx_wii_rename_with(a, b, fat_rename, unlink) == 0 && read_is(b, "lost?") && access(backup, F_OK));
  // Onto itself: refused, the file stays.
  CHECK(nx_wii_rename_with(b, b, fat_rename, unlink) == -1 && read_is(b, "lost?"));
  // A cut between the two steps: no file, a backup. Recovery puts it back; with the file there it does nothing.
  rename(b, backup);
  CHECK(nx_wii_rename_recover(b) == 1 && read_is(b, "lost?") && access(backup, F_OK));
  write_text(backup, "older");
  CHECK(nx_wii_rename_recover(b) == 0 && read_is(b, "lost?") && read_is(backup, "older"));
  unlink(backup);
  CHECK(nx_wii_rename_recover(a) == 0);  // Neither there.
  write_text(a, "new");
  write_text(a, "two");  // No old file: one rename.
  unlink(b);
  fat_renames = 0;
  CHECK(nx_wii_rename_with(a, b, fat_rename, unlink) == 0 && read_is(b, "two") && fat_renames == 1);
  // A missing source keeps the target.
  CHECK(nx_wii_rename_with(a, b, fat_rename, unlink) == -1 && read_is(b, "two"));
  // A folder in the way stays.
  mkdir(d, 0700), write_text(a, "x");
  CHECK(nx_wii_rename_with(a, d, fat_rename, unlink) == -1 && access(a, F_OK) == 0);
  rmdir(d), unlink(a), unlink(b), rmdir(folder);
}

// --overlay= names a file or the arm's folder.
static void overlays(void) {
  char folder[] = "/tmp/nxoverlayXXXXXX", file[96], out[128];
  if (!mkdtemp(folder)) { CHECK(0); return; }
  snprintf(file, sizeof file, "%s/env.txt", folder);
  write_text(file, "A=1\n");
  CHECK(!strcmp(nx_wii_overlay_file(file, out, sizeof out), file));          // A file: itself.
  CHECK(!strcmp(nx_wii_overlay_file(folder, out, sizeof out), file));        // The folder: its env.txt.
  char slashed[100];
  snprintf(slashed, sizeof slashed, "%s/", folder);
  CHECK(!strcmp(nx_wii_overlay_file(slashed, out, sizeof out), file));       // A trailing slash.
  CHECK(!strcmp(nx_wii_overlay_file("/no/such/arm", out, sizeof out), "/no/such/arm/env.txt"));
  CHECK(!strcmp(nx_wii_overlay_file(folder, out, 8), folder));               // Too long to join: as given.
  unlink(file), rmdir(folder);
}

// The nxremote agent's launch words and the run folder name.
static void launch(void) {
  NxWiiLaunch l;
  char *agent[] = {"sdmc:/switch/nxremote/builds/0123456789abcdef.nro", "--overlay=sdmc:/switch/nxremote/arms/kirby/env.txt",
                   "--remote-home=sdmc:/switch/nxremote/nxremote.nro", 0};
  CHECK(nx_wii_launch_words(3, agent, &l) == 2);
  CHECK(l.overlay && !strcmp(l.overlay, "sdmc:/switch/nxremote/arms/kirby/env.txt"));
  CHECK(l.remote_home && !strcmp(l.remote_home, "sdmc:/switch/nxremote/nxremote.nro"));
  char *swapped[] = {"x.nro", "--remote-home=h.nro", "--overlay=o.txt"};
  CHECK(nx_wii_launch_words(3, swapped, &l) == 2 && !strcmp(l.overlay, "o.txt") && !strcmp(l.remote_home, "h.nro"));
  char *plain[] = {"sdmc:/wii_recomp/wii_recomp_nx.nro"};  // hbmenu: no words, the rig's env.txt.
  CHECK(nx_wii_launch_words(1, plain, &l) == 0 && !l.overlay && !l.remote_home);
  CHECK(nx_wii_launch_words(0, 0, &l) == 0);
  char *empty[] = {"x", "--overlay=", "--remote-home=", "--overlayx=a", "-overlay=b", 0};
  CHECK(nx_wii_launch_words(6, empty, &l) == 0 && !l.overlay && !l.remote_home);
  char *first[] = {"--overlay=self.txt"};  // Word 0 is the program, never a setting.
  CHECK(nx_wii_launch_words(1, first, &l) == 0);
  char out[64];
  CHECK(nx_wii_run_folder(out, sizeof out, "sdmc:/nxport/runs", "kirby", 1767000000) && !strcmp(out, "sdmc:/nxport/runs/kirby-1767000000"));
  CHECK(!nx_wii_run_folder(out, 20, "sdmc:/nxport/runs", "kirby", 1767000000));
  CHECK(nx_wii_run_folder(out, 35, "sdmc:/nxport/runs", "kirby", 1767000000));  // 34 characters + the end.
  CHECK(!nx_wii_run_folder(out, 34, "sdmc:/nxport/runs", "kirby", 1767000000));
}

// NX_WII_AUDIO_CORE / NX_WII_AUDIO_BUFFERS: off unless the word is whole, in range and the core is the process's.
static void audio_plans(void) {
  NxAudioPlan p;
  nx_wii_audio_plan(0, 0, 0x7, &p);
  CHECK(p.core == -1 && p.buffers == 3);           // Unset: as before.
  nx_wii_audio_plan("2", "4", 0x7, &p);
  CHECK(p.core == 2 && p.buffers == 4);
  nx_wii_audio_plan("3", "8", 0x7, &p);
  CHECK(p.core == -1 && p.buffers == 8);           // Core 3 not granted.
  nx_wii_audio_plan("3", "9", 0xf, &p);
  CHECK(p.core == 3 && p.buffers == 3);            // Granted; 9 buffers too many.
  nx_wii_audio_plan("0", "2", 0x1, &p);
  CHECK(p.core == 0 && p.buffers == 2);
  nx_wii_audio_plan("2x", "1", 0x7, &p);
  CHECK(p.core == -1 && p.buffers == 3);           // Not a number; too few.
  nx_wii_audio_plan("-1", "", 0x7, &p);
  CHECK(p.core == -1 && p.buffers == 3);
  nx_wii_audio_plan("4", "4x", 0xff, &p);
  CHECK(p.core == -1 && p.buffers == 3);           // No core 4.
}

// A heap full of older read-backs makes room by letting the oldest go, never the slot asking.
typedef struct { uint32_t at[4], bytes[4]; unsigned ticket[4]; DekoHeap *heap; int evictions[8], evicted; } FakeReads;
static unsigned fake_age(int i, void *user) { FakeReads *r = user; return r->bytes[i] ? r->ticket[i] : 0; }
static void fake_evict(int i, void *user) {
  FakeReads *r = user;
  deko_heap_free(r->heap, r->at[i], r->bytes[i]);
  r->bytes[i] = 0, r->ticket[i] = 0;
  r->evictions[r->evicted++] = i;
}
static void evicting(void) {
  static DekoHeap heap;
  deko_heap_init(&heap, 4096);
  FakeReads r = {.heap = &heap};
  unsigned tickets[4] = {7, 5, 9, 0};  // Slot 1 is the oldest, then 0, then 2; 3 is empty.
  for (int i = 0; i < 3; i++) {
    r.at[i] = deko_heap_alloc(&heap, 1024, 256), r.bytes[i] = 1024, r.ticket[i] = tickets[i];
    CHECK(r.at[i] != UINT32_MAX);
  }
  // 1024 free: fits without letting anything go.
  uint32_t at = deko_heap_take_evicting(&heap, 1024, 256, 4, 3, fake_age, fake_evict, &r);
  CHECK(at != UINT32_MAX && r.evicted == 0);
  r.at[3] = at, r.bytes[3] = 1024, r.ticket[3] = 10;
  // Full: 2048 for slot 3 again (its own memory kept): the two oldest go, in age order.
  at = deko_heap_take_evicting(&heap, 2048, 256, 4, 3, fake_age, fake_evict, &r);
  CHECK(at != UINT32_MAX && r.evicted == 2 && r.evictions[0] == 1 && r.evictions[1] == 0);
  CHECK(r.bytes[2] == 1024 && r.bytes[3] == 1024);  // Slot 2 (newer) and the asker stay.
  // More than the heap: everything else goes, then it gives up; the asker's slot is never let go.
  at = deko_heap_take_evicting(&heap, 8192, 256, 4, 3, fake_age, fake_evict, &r);
  CHECK(at == UINT32_MAX && r.bytes[2] == 0 && r.bytes[3] == 1024 && r.evicted == 3);
}

// The census line: per picture, only what happened, KiB where bytes count.
static void census_lines(void) {
  NxCensusTotals t = {0};
  char line[640];
  int n = nx_census_format(&t, 0, 0, 1000, line, sizeof line);
  CHECK(n > 0 && !strcmp(line, "census 0.0 s, 0 pictures (0.0 a second)"));
  t.ticks[NX_CENSUS_FENCE] = 3000, t.count[NX_CENSUS_FENCE] = 30;            // 3 s of ticks at 1 kHz over 300 pictures.
  t.ticks[NX_CENSUS_UPLOAD] = 600, t.count[NX_CENSUS_UPLOAD] = 600, t.bytes[NX_CENSUS_UPLOAD] = 300 * 10240;
  t.count[NX_CENSUS_PIPE_WRITE] = 3000, t.bytes[NX_CENSUS_PIPE_WRITE] = 300 * 512;
  nx_census_format(&t, 300, 5, 1000, line, sizeof line);
  CHECK(strstr(line, "census 5.0 s, 300 pictures (60.0 a second)") == line);
  CHECK(strstr(line, ", fence 10.00 ms 0.1x"));
  CHECK(strstr(line, ", upload 2.00 ms 2.0x 10.0 KiB"));
  CHECK(strstr(line, ", pipe writes 0.00 ms 10.0x 0.5 KiB"));
  CHECK(!strstr(line, "present") && !strstr(line, "flush"));
  CHECK(nx_census_format(&t, 300, 5, 1000, line, 16) == 15 && strlen(line) == 15);  // Cut short, still ended.
}

// kirbyhw8slow: a read back whose fence already signalled is not a wait.
static void read_waits(void) {
  DekoReadCounts counts = {0};
  CHECK(deko_read_must_wait(&counts, 0, 0) == 0 && counts.waits == 0 && counts.back_already == 0);  // Nothing pending.
  CHECK(deko_read_must_wait(&counts, 1, 1) == 0 && counts.waits == 0 && counts.back_already == 1);
  CHECK(deko_read_must_wait(&counts, 1, 0) == 1 && counts.waits == 1 && counts.back_already == 1);
  CHECK(deko_read_must_wait(&counts, 0, 1) == 0 && counts.waits == 1 && counts.back_already == 1);
}

// Constant blocks: both stages unless asked; asked, the pixel block to the fragment stage only, the rest
// to the vertex stage only (the texts each stage declares: gx_tev.c, gx_transform.c, gx_light.c).
static void block_stages(void) {
  for (int block = 0; block < CONSTANTS_BLOCKS; block++) {
    CHECK(deko_block_stages(block, CONSTANTS_PIXEL, 0) == (DEKO_STAGE_VERTEX | DEKO_STAGE_FRAGMENT));
    CHECK(deko_block_stages(block, CONSTANTS_PIXEL, 1) == (block == CONSTANTS_PIXEL ? DEKO_STAGE_FRAGMENT : DEKO_STAGE_VERTEX));
  }
}

int main(int argc, char **argv) {
  read_waits();
  block_stages();
  if (argc >= 3) packs(argv[1], argv[2]);
  heaps();
  rings();
  mappings();
  tiles();
  rectangles();
  fills();
  picking();
  launch();
  uploads();
  scripts();
  renames();
  audio_plans();
  evicting();
  census_lines();
  overlays();
  printf("prefix %08x\n", deko_fnv32(DEKO_PREFIX));
  printf("key-v %016llx\n", (unsigned long long)nx_glsl_key(GX_STAGE_VERTEX, "void main() {}\n"));
  printf("key-f %016llx\n", (unsigned long long)nx_glsl_key(GX_STAGE_FRAGMENT, "void main() {}\n"));
  if (failures) return 1;
  printf("all passed\n");
  return 0;
}
