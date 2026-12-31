// See card.h. The look follows the Metal backend's card (gx_metal.m): black, a grey bar 60 %
// of the width a little under the middle, filled in white as the build goes on, and
// "Compiling shaders  N / M" centred above it.
#include "card.h"

#include <stdio.h>
#include <string.h>

enum { GLYPH_WIDTH = 5, GLYPH_HEIGHT = 7, GLYPH_ROWS = 9, GLYPH_ADVANCE = 6 };  // Two rows under the line for p and g.

// Rows of five pixels, the leftmost in bit 4, seven to the line and two under it: only what
// the card's line uses.
static const struct { char letter; uint8_t rows[GLYPH_ROWS]; } glyphs[] = {
  {'0', {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}}, {'1', {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}},
  {'2', {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f}}, {'3', {0x1e, 0x01, 0x01, 0x0e, 0x01, 0x01, 0x1e}},
  {'4', {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}}, {'5', {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}},
  {'6', {0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e}}, {'7', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
  {'8', {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}}, {'9', {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c}},
  {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}}, {'C', {0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e}},
  {'a', {0x00, 0x00, 0x0e, 0x01, 0x0f, 0x11, 0x0f}}, {'d', {0x01, 0x01, 0x0d, 0x13, 0x11, 0x11, 0x0f}},
  {'e', {0x00, 0x00, 0x0e, 0x11, 0x1f, 0x10, 0x0e}}, {'g', {0x00, 0x00, 0x0f, 0x11, 0x11, 0x11, 0x0f, 0x01, 0x0e}},
  {'h', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}}, {'i', {0x04, 0x00, 0x0c, 0x04, 0x04, 0x04, 0x0e}},
  {'l', {0x0c, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e}}, {'m', {0x00, 0x00, 0x1a, 0x15, 0x15, 0x15, 0x15}},
  {'n', {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}}, {'o', {0x00, 0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e}},
  {'p', {0x00, 0x00, 0x1e, 0x11, 0x11, 0x11, 0x1e, 0x10, 0x10}}, {'r', {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}},
  {'s', {0x00, 0x00, 0x0f, 0x10, 0x0e, 0x01, 0x1e}},
};

static const uint8_t *glyph(char letter) {
  for (size_t i = 0; i < sizeof glyphs / sizeof *glyphs; i++) if (glyphs[i].letter == letter) return glyphs[i].rows;
  return 0;  // A space, or anything else: nothing drawn.
}

static void fill(uint8_t *rgba, int width, int height, int left, int top, int w, int h, uint8_t shade) {
  int right = left + w, bottom = top + h;
  if (left < 0) left = 0;
  if (top < 0) top = 0;
  if (right > width) right = width;
  if (bottom > height) bottom = height;
  for (int y = top; y < bottom; y++) {
    uint8_t *row = rgba + ((size_t)y * width + left) * 4;
    for (int x = left; x < right; x++, row += 4) row[0] = row[1] = row[2] = shade, row[3] = 255;
  }
}

CardBar card_bar(int width, int height) {
  CardBar bar;
  bar.width = width * 3 / 5;
  bar.height = height / 45 > 2 ? height / 45 : 2;
  bar.left = (width - bar.width) / 2;
  bar.top = height - height * 45 / 100 - bar.height;  // Its lower edge 45 % up from the bottom.
  return bar;
}

void card_draw(uint8_t *rgba, int width, int height, unsigned done, unsigned total) {
  if (!rgba || width <= 0 || height <= 0) return;
  if (done > total) done = total;
  fill(rgba, width, height, 0, 0, width, height, 0);
  CardBar bar = card_bar(width, height);
  fill(rgba, width, height, bar.left, bar.top, bar.width, bar.height, 64);
  int filled = total ? (int)((uint64_t)bar.width * done / total) : 0;
  fill(rgba, width, height, bar.left, bar.top, filled, bar.height, 255);

  char line[64];
  snprintf(line, sizeof line, "Compiling shaders  %u / %u", done, total);
  int scale = height / 28 / GLYPH_HEIGHT;
  if (scale < 1) scale = 1;
  int length = (int)strlen(line), line_width = (length * GLYPH_ADVANCE - 1) * scale;
  int x = (width - line_width) / 2, bottom = bar.top - bar.height - 2 * scale;  // Room for p and g, then a bar's height.
  int top = bottom - GLYPH_HEIGHT * scale;
  for (int i = 0; i < length; i++, x += GLYPH_ADVANCE * scale) {
    const uint8_t *rows = glyph(line[i]);
    if (!rows) continue;
    for (int r = 0; r < GLYPH_ROWS; r++) {
      for (int c = 0; c < GLYPH_WIDTH; c++) {
        if (rows[r] >> (GLYPH_WIDTH - 1 - c) & 1) fill(rgba, width, height, x + c * scale, top + r * scale, scale, scale, 255);
      }
    }
  }
}
