// card.c: the compile card's pixels. Black, a grey bar filled in white as far as done of
// total, and a white line of text above it; nothing written outside the picture.
#include <stdlib.h>
#include <string.h>

#include "../harness.h"
#include "card.h"

static const uint8_t *at(const uint8_t *rgba, int width, int x, int y) { return rgba + ((size_t)y * width + x) * 4; }

static int shade(const uint8_t *rgba, int width, int x, int y) {
  const uint8_t *p = at(rgba, width, x, y);
  return p[0] == p[1] && p[1] == p[2] && p[3] == 255 ? p[0] : -1;
}

// White pixels along the bar's middle row.
static int filled(const uint8_t *rgba, int width, int height) {
  CardBar bar = card_bar(width, height);
  int y = bar.top + bar.height / 2, count = 0;
  for (int x = bar.left; x < bar.left + bar.width; x++) count += shade(rgba, width, x, y) == 255;
  return count;
}

// White pixels above the bar: the text.
static int text_pixels(const uint8_t *rgba, int width, int height) {
  CardBar bar = card_bar(width, height);
  int count = 0;
  for (int y = 0; y < bar.top; y++)
    for (int x = 0; x < width; x++) count += shade(rgba, width, x, y) == 255;
  return count;
}

enum { GUARD = 4096 };  // Bytes either side, set to a mark, to see nothing is written past the picture.

static uint8_t *drawn(int width, int height, unsigned done, unsigned total) {
  size_t bytes = (size_t)width * height * 4;
  uint8_t *whole = malloc(bytes + 2 * GUARD);
  memset(whole, 0x5a, bytes + 2 * GUARD);
  card_draw(whole + GUARD, width, height, done, total);
  for (int i = 0; i < GUARD; i++) {
    CHECK(whole[i] == 0x5a);
    CHECK(whole[GUARD + bytes + i] == 0x5a);
  }
  return whole;
}

// Text too wide for the picture is cut at its sides, never carried on into the row next to it:
// only the text's rows and the bar's hold anything but black.
static void check_rows_outside_black(int width, int height) {
  uint8_t *whole = drawn(width, height, 123, 456);
  const uint8_t *picture = whole + GUARD;
  CardBar bar = card_bar(width, height);
  int scale = height / 28 / 7 > 1 ? height / 28 / 7 : 1, text_top = bar.top - bar.height - 9 * scale;
  for (int y = 0; y < height; y++) {
    int text = y >= text_top && y < bar.top - bar.height, in_bar = y >= bar.top && y < bar.top + bar.height;
    if (text || in_bar) continue;
    for (int x = 0; x < width; x++) CHECK_EQ(shade(picture, width, x, y), 0);
  }
  free(whole);
}

// The text of a picture narrower than it is the middle of a wider picture's text: cut at both
// sides, nothing moved or carried into another row.
static void check_text_is_a_crop(int width, int height, int extra) {
  uint8_t *narrow = drawn(width, height, 123, 456), *wide = drawn(width + 2 * extra, height, 123, 456);
  CardBar bar = card_bar(width, height);
  int scale = height / 28 / 7 > 1 ? height / 28 / 7 : 1, text_top = bar.top - bar.height - 9 * scale, differ = 0;
  for (int y = text_top < 0 ? 0 : text_top; y < bar.top - bar.height; y++)
    for (int x = 0; x < width; x++)
      differ += shade(narrow + GUARD, width, x, y) != shade(wide + GUARD, width + 2 * extra, x + extra, y);
  CHECK_EQ(differ, 0);
  free(narrow), free(wide);
}

int main(void) {
  enum { W = 1280, H = 912 };
  CardBar bar = card_bar(W, H);
  CHECK(bar.width == W * 3 / 5 && bar.left == (W - bar.width) / 2 && bar.height >= 2);
  CHECK(bar.top > H / 2 && bar.top + bar.height <= H);
  CHECK_EQ(bar.top + bar.height, H - H * 45 / 100);  // Its lower edge 45 % up from the bottom.

  uint8_t *none = drawn(W, H, 0, 147), *third = drawn(W, H, 49, 147), *all = drawn(W, H, 147, 147);
  const uint8_t *picture = none + GUARD;
  CHECK_EQ(shade(picture, W, 0, 0), 0);  // Black corners.
  CHECK_EQ(shade(picture, W, W - 1, H - 1), 0);
  CHECK_EQ(shade(picture, W, bar.left, bar.top), 64);  // The bar's grey, unfilled.
  CHECK_EQ(filled(picture, W, H), 0);
  CHECK_EQ(filled(third + GUARD, W, H), bar.width * 49 / 147);
  CHECK_EQ(filled(all + GUARD, W, H), bar.width);
  CHECK_EQ(shade(all + GUARD, W, bar.left - 1, bar.top), 0);  // The fill stays inside the bar.
  CHECK_EQ(shade(all + GUARD, W, bar.left + bar.width, bar.top), 0);
  CHECK(text_pixels(picture, W, H) > 100);
  // The count is drawn: 49 and 147 differ from 0 and 147 in the text, not only the bar.
  CHECK(text_pixels(third + GUARD, W, H) != text_pixels(picture, W, H));

  uint8_t *past = drawn(W, H, 500, 147);  // Done past the total: all of it.
  CHECK_EQ(filled(past + GUARD, W, H), bar.width);
  CHECK(memcmp(past + GUARD, all + GUARD, (size_t)W * H * 4) == 0);  // Its text says 147 / 147 too.
  uint8_t *empty = drawn(W, H, 0, 0);  // Nothing to build: no fill, no division by zero.
  CHECK_EQ(filled(empty + GUARD, W, H), 0);

  // Tiny and odd pictures: no writes outside, whatever fits.
  int sizes[][2] = {{1, 1}, {3, 2}, {7, 50}, {640, 1}, {641, 457}};
  for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) free(drawn(sizes[i][0], sizes[i][1], 1, 2));
  check_rows_outside_black(W, H);
  check_rows_outside_black(40, 300);  // Narrower than the text.
  check_rows_outside_black(90, 60);
  check_text_is_a_crop(41, 300, 300);  // Widths whose centring rounds alike (text 167 and 501 wide).
  check_text_is_a_crop(101, 600, 250);
  card_draw(0, 10, 10, 1, 2);  // No picture: nothing done.
  uint8_t untouched[16] = {1};
  card_draw(untouched, 0, 2, 1, 2);
  card_draw(untouched, 2, -1, 1, 2);
  CHECK(untouched[0] == 1);
  // The title: white text above the progress line, nothing else changed, every letter of a title drawn.
  uint8_t *titled = drawn(W, H, 49, 147);
  card_title(titled + GUARD, W, H, "NativeU - Boom Blox");
  int scale = H / 28 / 7, line_top = bar.top - bar.height - 9 * scale;
  CHECK(text_pixels(titled + GUARD, W, H) > text_pixels(third + GUARD, W, H) + 100);
  CHECK(memcmp(titled + GUARD + (size_t)line_top * W * 4, third + GUARD + (size_t)line_top * W * 4,
               (size_t)(H - line_top) * W * 4) == 0);
  for (const char *c = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-':.&!|/"; *c; c++) {
    char one[2] = {*c, 0};
    uint8_t *letter = drawn(W, H, 0, 0);
    int before = text_pixels(letter + GUARD, W, H);
    card_title(letter + GUARD, W, H, one);
    CHECK(text_pixels(letter + GUARD, W, H) > before);
    free(letter);
  }
  card_title(titled + GUARD, W, H, 0);
  card_title(0, W, H, "x");
  uint8_t tiny[16] = {1};
  card_title(tiny, 0, 2, "x");
  CHECK(tiny[0] == 1);
  free(titled);
  free(none), free(third), free(all), free(past), free(empty);
  return finish();
}
