// Texture decoding (gx_texture.c): the fast loops (gx_texture_fast.h) and the shared ones
// (tex_worker.c) against the plain ones, on random bytes, and what a register write asks for.
//   test_texture_decode check <seed>    test_texture_decode time
#include <pthread.h>
#include <string.h>
#include <time.h>
#include "harness.h"
#include "gx.h"
#include "tex_worker.h"

#include "gx_texture.c"

GxState gx;
uint32_t hw_read(uint32_t a, int n) { return 0; }
void hw_write(uint32_t a, uint32_t v, int n) {}
void gx_copy_prepare_read(uint32_t address, uint32_t bytes) {}
uint64_t watch_range(uint32_t address, uint32_t bytes) { return WATCH_NONE; }
uint64_t watch_count(uint32_t address, uint32_t bytes) { return WATCH_NONE; }

static uint32_t seed;
static uint32_t any(uint32_t below) {
  seed = seed * 1664525u + 1013904223u;
  return (uint32_t)((uint64_t)(seed >> 4) * below >> 28);
}
static const int formats[] = {FORMAT_I4, FORMAT_I8, FORMAT_IA4, FORMAT_IA8, FORMAT_RGB565, FORMAT_RGB5A3, FORMAT_RGBA8, FORMAT_C4, FORMAT_C8, FORMAT_C14X2, FORMAT_CMPR};
static const char *const names[] = {"I4", "I8", "IA4", "IA8", "RGB565", "RGB5A3", "RGBA8", "C4", "C8", "C14X2", "CMPR"};
enum { FORMATS = sizeof formats / sizeof *formats, SOURCE = 0x80400000u, GUARD = 64 };

// Plain, fast and shared, each into memory of its own with a guard round it, from bytes that end
// where the image does (so reading further is seen by AddressSanitizer).
static void compare(int which, uint32_t width, uint32_t height, const uint8_t *filled) {
  int format = formats[which];
  uint32_t bytes = image_bytes(format, width, height), size = width * height * 4, palette = any(1024) << PALETTE_SLOT_SHIFT;
  int palette_format = (int)any(3);
  uint8_t *source = malloc(bytes), *plain = malloc(size + 2 * GUARD), *other = malloc(size + 2 * GUARD);
  if (filled) memcpy(source, filled, bytes);
  else for (uint32_t i = 0; i < bytes; i++) source[i] = (uint8_t)any(256);
  memset(plain, 0xa5, size + 2 * GUARD);
  decode(source, format, width, height, palette, palette_format, plain + GUARD);
  for (int way = 1; way < 4; way++) {  // Fast; shared; both.
    int (*share)(void (*)(const void *, uint32_t), const void *, uint32_t) = gx_texture_share;
    gx_texture_fast = way & 1;
    if (!(way & 2)) gx_texture_share = 0;
    memset(other, 0xa5, size + 2 * GUARD);
    decode_level(source, format, width, height, palette, palette_format, other + GUARD);
    gx_texture_share = share;
    if (memcmp(plain, other, size + 2 * GUARD)) {
      printf("%s %ux%u way %d differs\n", names[which], width, height, way);
      failures++;
      break;
    }
  }
  free(source), free(plain), free(other);
}

static void every_value(void) {
  // All 65536 colors of the two-byte formats, all byte values of the others, and every pair of
  // CMPR colors that differ in one channel (either way round, and equal), with every pick.
  static uint8_t words[0x20000];
  for (uint32_t i = 0; i < 0x10000; i++) words[i * 2] = (uint8_t)(i >> 8), words[i * 2 + 1] = (uint8_t)i;
  for (int which = 0; which < FORMATS; which++) {
    uint32_t bytes = image_bytes(formats[which], 256, 256);
    if (bytes <= sizeof words) compare(which, 256, 256, words);
  }
  static uint8_t blocks[4096 * 3 * 8];
  uint32_t at = 0;
  for (int shift = 0; shift < 3; shift++) {
    static const int place[3] = {11, 5, 0}, most[3] = {32, 64, 32};
    for (int a = 0; a < most[shift]; a++) {
      for (int b = 0; b < most[shift]; b++) {
        uint8_t *block = blocks + at;
        uint32_t c0 = (uint32_t)a << place[shift], c1 = (uint32_t)b << place[shift];
        block[0] = (uint8_t)(c0 >> 8), block[1] = (uint8_t)c0, block[2] = (uint8_t)(c1 >> 8), block[3] = (uint8_t)c1;
        for (int row = 0; row < 4; row++) block[4 + row] = (uint8_t)(0x1b * (row + 1) + a);
        at += 8;
      }
    }
  }
  compare(FORMATS - 1, 8, at / 32 * 8, blocks);
}

static void set_texture(int map, int format, uint32_t width, uint32_t height, uint32_t address, uint32_t levels) {
  gx.bp[BP_IMAGE_LOW + map] = (width - 1) | (height - 1) << 10 | (uint32_t)format << 20;
  gx.bp[BP_ADDRESS_LOW + map] = (address & 0x3fffffff) >> 5;
  gx.bp[BP_MODE_LOW + map] = levels > 1 ? 1u << MIP_FILTER_SHIFT : 0;
  gx.bp[BP_LIMITS_LOW + map] = (levels - 1) * LEVEL_STEPS << MAX_LEVEL_SHIFT;
}

// The whole way in, as a draw takes it, with the memory rewritten between draws: the same
// pictures at the same draws, and nothing left of the image before.
static void through_registers(int rounds) {
  uint8_t *kept = malloc(1024 * 1024 * 8);
  for (int round = 0; round < rounds; round++) {
    int which = (int)any(FORMATS);
    uint32_t width = 1 + any(300), height = 1 + any(300), levels = 1 + any(4);
    for (uint32_t i = 0; i < 0x90000; i += 4) wr32(SOURCE + i, any(1u << 28) * 17u);
    set_texture(0, formats[which], width, height, SOURCE, levels);
    TextureMemo memos[4] = {0};
    uint32_t size = 0;
    for (int way = 0; way < 4; way++) {
      int (*share)(void (*)(const void *, uint32_t), const void *, uint32_t) = gx_texture_share;
      gx_texture_fast = way & 1;
      if (!(way & 2)) gx_texture_share = 0;
      DecodedTexture got = gx_decode_texture(0, &memos[way]);
      CHECK(got.rgba && got.width == width && got.height == height);
      if (!got.rgba) break;
      if (!way) {
        for (uint32_t level = 0; level < got.levels; level++) size += level_size(width, level) * level_size(height, level) * 4;
        memcpy(kept, got.rgba, size);
      } else if (memcmp(kept, got.rgba, size)) {
        printf("round %d %s %ux%u, %u levels, way %d differs\n", round, names[which], width, height, got.levels, way);
        failures++;
      }
      CHECK(!gx_decode_texture(0, &memos[way]).rgba);  // As it was: not decoded again.
      memset(pixels, 0x5a, pixels_size);
      gx_texture_share = share;
    }
  }
  free(kept);
}

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}
static void time_formats(void) {
  enum { SIDE = 512, TIMES = 40 };
  uint8_t *source = malloc(SIDE * SIDE * 4), *out = malloc(SIDE * SIDE * 4);
  for (uint32_t i = 0; i < SIDE * SIDE * 4; i++) source[i] = (uint8_t)any(256);
  memset(out, 0, SIDE * SIDE * 4);
  decode_level(source, FORMAT_I8, SIDE, SIDE, 0, 0, out);  // The worker started.
  for (int which = 0; which < FORMATS; which++) {
    double best[4] = {1e9, 1e9, 1e9, 1e9};
    for (int i = 0; i < TIMES; i++) {
      for (int way = 0; way < 4; way++) {
        int (*share)(void (*)(const void *, uint32_t), const void *, uint32_t) = gx_texture_share;
        gx_texture_fast = way & 1;
        if (!(way & 2)) gx_texture_share = 0;
        double start = now();
        decode_level(source, formats[which], SIDE, SIDE, 0, 0, out);
        double took = now() - start;
        if (took < best[way]) best[way] = took;
        gx_texture_share = share;
      }
    }
    printf("%-6s ms a MiB of RGBA: plain %.3f, fast %.3f, shared %.3f, both %.3f\n", names[which], best[0], best[1], best[2], best[3]);
  }
}

int main(int count, char **arguments) {
  memory_start();
  for (uint32_t i = 0; i < PALETTE_BYTES; i++) palette_memory[i] = (uint8_t)any(256);
  if (count > 1 && !strcmp(arguments[1], "time")) { time_formats(); return 0; }
  seed = count > 2 ? (uint32_t)atoi(arguments[2]) : 1;
  for (int which = 0; which < FORMATS; which++) {
    for (uint32_t height = 1; height <= 17; height++)
      for (uint32_t width = 1; width <= 17; width++) compare(which, width, height, 0);
    for (int i = 0; i < 12; i++) compare(which, 120 + any(400), 120 + any(400), 0);
    compare(which, 1024, 1024, 0);
  }
  every_value();
  through_registers(60);
  tex_worker_stop();
  through_registers(5);  // Alone again.
  return finish();
}
