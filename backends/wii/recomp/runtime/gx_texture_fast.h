// Whole tiles of the Wii's image formats to RGBA with NEON, for gx_texture.c (NX_WII_TEX_FAST=1).
// The same bytes as its one-pixel-at-a-time loops, to the bit: 5, 6 and 3-bit channels go
// through tables made by the same divisions. Included by gx_texture.c alone.
#pragma once
#if defined(__aarch64__) && !defined(__AARCH64EB__)
#include <arm_neon.h>
#define GX_TEXTURE_HAS_FAST 1

typedef struct {
  uint8x16x2_t five;   // v * 255 / 31
  uint8x16x4_t six;    // v * 255 / 63
  uint8x16_t three;    // v * 255 / 7
} FastTables;

static FastTables fast_tables(void) {
  static const uint8_t five[32] = {
#define F(v) (v) * 255 / 31
#define FOUR(m, v) m(v), m(v + 1), m(v + 2), m(v + 3)
      FOUR(F, 0), FOUR(F, 4), FOUR(F, 8), FOUR(F, 12), FOUR(F, 16), FOUR(F, 20), FOUR(F, 24), FOUR(F, 28)};
  static const uint8_t six[64] = {
#define S(v) (v) * 255 / 63
      FOUR(S, 0), FOUR(S, 4), FOUR(S, 8), FOUR(S, 12), FOUR(S, 16), FOUR(S, 20), FOUR(S, 24), FOUR(S, 28),
      FOUR(S, 32), FOUR(S, 36), FOUR(S, 40), FOUR(S, 44), FOUR(S, 48), FOUR(S, 52), FOUR(S, 56), FOUR(S, 60)};
#undef F
#undef S
#undef FOUR
  static const uint8_t three[16] = {0, 255 / 7, 2 * 255 / 7, 3 * 255 / 7, 4 * 255 / 7, 5 * 255 / 7, 6 * 255 / 7, 255};
  FastTables tables = {{{vld1q_u8(five), vld1q_u8(five + 16)}},
                       {{vld1q_u8(six), vld1q_u8(six + 16), vld1q_u8(six + 32), vld1q_u8(six + 48)}},
                       vld1q_u8(three)};
  return tables;
}

// Eight grey pixels a row, all four channels alike.
static inline __attribute__((always_inline)) void fast_grey_row(uint8x8_t v, uint8_t *to) {
  uint8x16_t twice = vzip1q_u8(vcombine_u8(v, v), vcombine_u8(v, v));
  vst1q_u8(to, vzip1q_u8(twice, twice));
  vst1q_u8(to + 16, vzip2q_u8(twice, twice));
}

static inline __attribute__((always_inline)) void fast_i4(const uint8_t *s, uint8_t *to, size_t stride) {
  for (int row = 0; row < 8; row += 2, s += 8, to += 2 * stride) {
    uint8x8_t v = vld1_u8(s), high = vshr_n_u8(v, 4), low = vand_u8(v, vdup_n_u8(15));
    high = vsli_n_u8(high, high, 4), low = vsli_n_u8(low, low, 4);  // Times 17.
    fast_grey_row(vzip1_u8(high, low), to);
    fast_grey_row(vzip2_u8(high, low), to + stride);
  }
}

static inline __attribute__((always_inline)) void fast_i8(const uint8_t *s, uint8_t *to, size_t stride) {
  for (int row = 0; row < 4; row++) fast_grey_row(vld1_u8(s + row * 8), to + (size_t)row * stride);
}

static inline __attribute__((always_inline)) void fast_ia4(const uint8_t *s, uint8_t *to, size_t stride) {
  for (int row = 0; row < 4; row++) {
    uint8x8_t v = vld1_u8(s + row * 8), grey = vand_u8(v, vdup_n_u8(15)), alpha = vshr_n_u8(v, 4);
    grey = vsli_n_u8(grey, grey, 4), alpha = vsli_n_u8(alpha, alpha, 4);
    uint8x8x4_t pixels = {{grey, grey, grey, alpha}};
    vst4_u8(to + (size_t)row * stride, pixels);
  }
}

static inline __attribute__((always_inline)) void fast_ia8(const uint8_t *s, uint8_t *to, size_t stride) {
  static const uint8_t order[16] = {1, 1, 1, 0, 3, 3, 3, 2, 5, 5, 5, 4, 7, 7, 7, 6};
  uint8x16_t from = vld1q_u8(order);
  for (int row = 0; row < 4; row++) vst1q_u8(to + (size_t)row * stride, vqtbl1q_u8(vcombine_u8(vld1_u8(s + row * 8), vdup_n_u8(0)), from));
}

static inline __attribute__((always_inline)) void fast_rgba8(const uint8_t *s, uint8_t *to, size_t stride) {
  static const uint8_t order[16] = {1, 16, 17, 0, 3, 18, 19, 2, 5, 20, 21, 4, 7, 22, 23, 6};
  uint8x16_t from = vld1q_u8(order), next = vaddq_u8(from, vdupq_n_u8(8));
  for (int pair = 0; pair < 2; pair++) {
    uint8x16x2_t both = {{vld1q_u8(s + pair * 16), vld1q_u8(s + 32 + pair * 16)}};
    vst1q_u8(to + (size_t)(pair * 2) * stride, vqtbl2q_u8(both, from));
    vst1q_u8(to + (size_t)(pair * 2 + 1) * stride, vqtbl2q_u8(both, next));
  }
}

static inline __attribute__((always_inline)) uint8x8x4_t fast_565(uint16x8_t v, const FastTables *tables) {
  uint8x8x4_t out;
  out.val[0] = vqtbl2_u8(tables->five, vmovn_u16(vshrq_n_u16(v, 11)));
  out.val[1] = vqtbl4_u8(tables->six, vand_u8(vshrn_n_u16(v, 5), vdup_n_u8(63)));
  out.val[2] = vqtbl2_u8(tables->five, vand_u8(vmovn_u16(v), vdup_n_u8(31)));
  out.val[3] = vdup_n_u8(255);
  return out;
}

static inline __attribute__((always_inline)) uint8x8x4_t fast_5a3(uint16x8_t v, const FastTables *tables) {
  uint8x8_t solid = vmovn_u16(vcltzq_s16(vreinterpretq_s16_u16(v))), fifteen = vdup_n_u8(15), low = vmovn_u16(v), high = vshrn_n_u16(v, 8);
  uint8x8_t r = vand_u8(high, fifteen), g = vshr_n_u8(low, 4), b = vand_u8(low, fifteen);
  uint8x8x4_t out;
  out.val[0] = vbsl_u8(solid, vqtbl2_u8(tables->five, vand_u8(vmovn_u16(vshrq_n_u16(v, 10)), vdup_n_u8(31))), vsli_n_u8(r, r, 4));
  out.val[1] = vbsl_u8(solid, vqtbl2_u8(tables->five, vand_u8(vshrn_n_u16(v, 5), vdup_n_u8(31))), vsli_n_u8(g, g, 4));
  out.val[2] = vbsl_u8(solid, vqtbl2_u8(tables->five, vand_u8(low, vdup_n_u8(31))), vsli_n_u8(b, b, 4));
  out.val[3] = vorr_u8(solid, vqtbl1_u8(tables->three, vand_u8(vshr_n_u8(high, 4), vdup_n_u8(7))));
  return out;
}

static inline __attribute__((always_inline)) void fast_words(const uint8_t *s, uint8_t *to, size_t stride, int is_565, const FastTables *tables) {
  for (int pair = 0; pair < 2; pair++) {
    uint16x8_t v = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(s + pair * 16)));
    uint8x8x4_t p = is_565 ? fast_565(v, tables) : fast_5a3(v, tables);
    uint8x8x2_t rg = vzip_u8(p.val[0], p.val[1]), ba = vzip_u8(p.val[2], p.val[3]);
    uint16x4x2_t first = vzip_u16(vreinterpret_u16_u8(rg.val[0]), vreinterpret_u16_u8(ba.val[0]));
    uint16x4x2_t second = vzip_u16(vreinterpret_u16_u8(rg.val[1]), vreinterpret_u16_u8(ba.val[1]));
    vst1q_u8(to + (size_t)(pair * 2) * stride, vreinterpretq_u8_u16(vcombine_u16(first.val[0], first.val[1])));
    vst1q_u8(to + (size_t)(pair * 2 + 1) * stride, vreinterpretq_u8_u16(vcombine_u16(second.val[0], second.val[1])));
  }
}

// The four 4x4 blocks of a CMPR tile at once: their colors as gx_texture.c's cmpr_tile mixes
// them, then each block's sixteen 2-bit numbers looked up in its own four.
static inline __attribute__((always_inline)) void fast_cmpr(const uint8_t *s, uint8_t *to, size_t stride, const FastTables *tables) {
  static const uint8_t spread[16] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3};
  static const int8_t shifts[16] = {-6, -4, -2, 0, -6, -4, -2, 0, -6, -4, -2, 0, -6, -4, -2, 0};
  static const uint8_t bytes[16] = {0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3};
  uint32x4x2_t halves = vld2q_u32((const uint32_t *)s);  // Colors; picks.
  uint16x8_t words = vreinterpretq_u16_u8(vrev16q_u8(vreinterpretq_u8_u32(halves.val[0])));
  uint16x8_t ends = vuzp1q_u16(words, words), others = vuzp2q_u16(words, words);
  uint16x4_t more = vcgt_u16(vget_low_u16(ends), vget_low_u16(others));  // Four colors, or three and nothing.
  uint8x8x4_t given = fast_565(vcombine_u16(vget_low_u16(ends), vget_low_u16(others)), tables);
  uint8x16x4_t colors;
  for (int i = 0; i < 3; i++) {
    uint16x8_t wide = vmovl_u8(given.val[i]);
    uint16x4_t a = vget_low_u16(wide), b = vget_high_u16(wide), sum = vadd_u16(a, b), triple = vadd_u16(sum, vadd_u16(sum, sum));
    uint16x4_t average = vshr_n_u16(sum, 1);
    uint16x4_t third = vbsl_u16(more, vshr_n_u16(vadd_u16(triple, vadd_u16(a, a)), 3), average);
    uint16x4_t fourth = vbsl_u16(more, vshr_n_u16(vadd_u16(triple, vadd_u16(b, b)), 3), average);
    colors.val[i] = vcombine_u8(given.val[i], vmovn_u16(vcombine_u16(third, fourth)));
  }
  colors.val[3] = vcombine_u8(vdup_n_u8(255), vmovn_u16(vcombine_u16(vdup_n_u16(255), more)));
  uint8x16x2_t rg = vzipq_u8(colors.val[0], colors.val[1]), ba = vzipq_u8(colors.val[2], colors.val[3]);
  uint16x8x2_t low = vzipq_u16(vreinterpretq_u16_u8(rg.val[0]), vreinterpretq_u16_u8(ba.val[0]));
  uint16x8x2_t high = vzipq_u16(vreinterpretq_u16_u8(rg.val[1]), vreinterpretq_u16_u8(ba.val[1]));
  // One vector a color, one lane a block; turned to one vector a block.
  uint32x4_t c0 = vreinterpretq_u32_u16(low.val[0]), c1 = vreinterpretq_u32_u16(low.val[1]);
  uint32x4_t c2 = vreinterpretq_u32_u16(high.val[0]), c3 = vreinterpretq_u32_u16(high.val[1]);
  uint32x4_t c01a = vzip1q_u32(c0, c1), c01b = vzip2q_u32(c0, c1), c23a = vzip1q_u32(c2, c3), c23b = vzip2q_u32(c2, c3);
  uint8x16_t table[4] = {
      vreinterpretq_u8_u64(vzip1q_u64(vreinterpretq_u64_u32(c01a), vreinterpretq_u64_u32(c23a))),
      vreinterpretq_u8_u64(vzip2q_u64(vreinterpretq_u64_u32(c01a), vreinterpretq_u64_u32(c23a))),
      vreinterpretq_u8_u64(vzip1q_u64(vreinterpretq_u64_u32(c01b), vreinterpretq_u64_u32(c23b))),
      vreinterpretq_u8_u64(vzip2q_u64(vreinterpretq_u64_u32(c01b), vreinterpretq_u64_u32(c23b)))};
  uint8x16_t picks = vreinterpretq_u8_u32(halves.val[1]), by_four = vld1q_u8(spread), channel = vld1q_u8(bytes);
  int8x16_t shift = vld1q_s8(shifts);
  for (int block = 0; block < 4; block++) {
    uint8x16_t at = vqtbl1q_u8(picks, vaddq_u8(by_four, vdupq_n_u8((uint8_t)(block * 4))));
    at = vshlq_n_u8(vandq_u8(vshlq_u8(at, shift), vdupq_n_u8(3)), 2);  // Where each pixel's color starts.
    uint8x16x2_t twice = vzipq_u8(at, at);
    uint8x16x2_t rows01 = vzipq_u8(twice.val[0], twice.val[0]), rows23 = vzipq_u8(twice.val[1], twice.val[1]);
    uint8_t *corner = to + (size_t)(block >> 1) * 4 * stride + (size_t)(block & 1) * 16;
    vst1q_u8(corner, vqtbl1q_u8(table[block], vaddq_u8(rows01.val[0], channel)));
    vst1q_u8(corner + stride, vqtbl1q_u8(table[block], vaddq_u8(rows01.val[1], channel)));
    vst1q_u8(corner + 2 * stride, vqtbl1q_u8(table[block], vaddq_u8(rows23.val[0], channel)));
    vst1q_u8(corner + 3 * stride, vqtbl1q_u8(table[block], vaddq_u8(rows23.val[1], channel)));
  }
}

static inline __attribute__((always_inline)) void fast_tiles(const uint8_t *s, const int format, uint32_t width, uint32_t height, uint8_t *out) {
  const FastTables tables = fast_tables();
  const uint32_t tw = format == FORMAT_IA8 || format == FORMAT_RGB565 || format == FORMAT_RGB5A3 || format == FORMAT_RGBA8 ? 4 : 8;
  const uint32_t th = format == FORMAT_I4 || format == FORMAT_CMPR ? 8 : 4, tile = format == FORMAT_RGBA8 ? 64 : 32;
  size_t stride = (size_t)width * 4;
  for (uint32_t y = 0; y < height; y += th) {
    for (uint32_t x = 0; x < width; x += tw, s += tile) {
      uint8_t *to = out + y * stride + x * 4;
      uint8_t whole[8 * 8 * 4];
      int part = width - x < tw || height - y < th;
      size_t to_stride = stride;
      if (part) to = whole, to_stride = tw * 4;
      switch (format) {
        case FORMAT_I4: fast_i4(s, to, to_stride); break;
        case FORMAT_I8: fast_i8(s, to, to_stride); break;
        case FORMAT_IA4: fast_ia4(s, to, to_stride); break;
        case FORMAT_IA8: fast_ia8(s, to, to_stride); break;
        case FORMAT_RGB565: fast_words(s, to, to_stride, 1, &tables); break;
        case FORMAT_RGB5A3: fast_words(s, to, to_stride, 0, &tables); break;
        case FORMAT_RGBA8: fast_rgba8(s, to, to_stride); break;
        case FORMAT_CMPR: fast_cmpr(s, to, to_stride, &tables); break;
      }
      if (part) {  // The image's edge: only what's inside it.
        uint32_t columns = width - x < tw ? width - x : tw, rows = height - y < th ? height - y : th;
        for (uint32_t row = 0; row < rows; row++) memcpy(out + (y + row) * stride + x * 4, whole + row * to_stride, columns * 4);
      }
    }
  }
}

// 0 for a format left to the plain loops: the ones with palettes, and none.
static int decode_fast(const uint8_t *s, int format, uint32_t width, uint32_t height, uint8_t *out) {
  switch (format) {
    case FORMAT_I4: fast_tiles(s, FORMAT_I4, width, height, out); return 1;
    case FORMAT_I8: fast_tiles(s, FORMAT_I8, width, height, out); return 1;
    case FORMAT_IA4: fast_tiles(s, FORMAT_IA4, width, height, out); return 1;
    case FORMAT_IA8: fast_tiles(s, FORMAT_IA8, width, height, out); return 1;
    case FORMAT_RGB565: fast_tiles(s, FORMAT_RGB565, width, height, out); return 1;
    case FORMAT_RGB5A3: fast_tiles(s, FORMAT_RGB5A3, width, height, out); return 1;
    case FORMAT_RGBA8: fast_tiles(s, FORMAT_RGBA8, width, height, out); return 1;
    case FORMAT_CMPR: fast_tiles(s, FORMAT_CMPR, width, height, out); return 1;
    default: return 0;
  }
}
#else
#define GX_TEXTURE_HAS_FAST 0
static int decode_fast(const uint8_t *s, int format, uint32_t width, uint32_t height, uint8_t *out) {
  (void)s, (void)format, (void)width, (void)height, (void)out;
  return 0;
}
#endif
