// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// A tint for some of a frame's draws: see gx_tint.h.
#include "gx_tint.h"

#include <math.h>
#include <string.h>

static GxTint tints[GX_TINTS];
static uint8_t defined[GX_TINTS];
static int now;  // The commands side's: the tint the draws after the last mark have.
GxTintStats gx_tint_stats;

#ifndef GX_TINT_ALONE
#include "gx.h"
static void settings_changed(void) {
  // Everything worked out from the registers is worked out again: the colours and the textures differ.
  gx_settings_written++;
  for (int part = 0; part < XF_PARTS; part++) gx_xf_written[part]++;
}
#else
static void settings_changed(void) {}
#endif

int gx_tint_define(int number, const GxTint *tint) {
  if (number < 1 || number >= GX_TINTS) return 0;
  if (!(tint->hue_low >= 0) || !(tint->hue_high <= 360) || !(tint->hue_low < tint->hue_high) || !(tint->hue_to >= 0) || !(tint->hue_to < 360) ||
      !(tint->value > 0) || !(tint->value <= 4) || !(tint->saturation >= 0) || !(tint->saturation <= 4))
    return 0;
  tints[number] = *tint;
  defined[number] = 1;
  return 1;
}

void gx_tint_marked(uint32_t data) {
  int number = (int)(data & 0xff);
  if (number >= GX_TINTS || !defined[number]) number = 0;  // A mark for a tint nobody defined turns it off.
  if (number == now) return;
  now = number;
  gx_tint_stats.changes++;
  settings_changed();
}

int gx_tint_on(void) { return now; }

uint64_t gx_tint_identity(void) {
  if (!now) return 0;
  const GxTint *t = &tints[now];
  uint32_t words[5];
  memcpy(words, t, sizeof words);
  uint64_t hash = 1469598103934665603ull ^ (uint64_t)now;
  for (int i = 0; i < 5; i++) hash = (hash ^ words[i]) * 1099511628211ull;
  return hash | 1;
}

void gx_tint_apply(const GxTint *t, float rgb[3]) {
  float r = rgb[0], g = rgb[1], b = rgb[2];
  float most = r > g ? (r > b ? r : b) : (g > b ? g : b), least = r < g ? (r < b ? r : b) : (g < b ? g : b);
  float spread = most - least;
  // Greys and near-greys have no hue to speak of, and black has nothing to scale.
  if (!(most > 0.02f) || !(spread > 0.08f * most)) return;
  float hue = most == r ? 60 * fmodf((g - b) / spread, 6) : most == g ? 60 * ((b - r) / spread + 2) : 60 * ((r - g) / spread + 4);
  if (hue < 0) hue += 360;
  if (hue < t->hue_low || hue > t->hue_high) return;
  float saturation = spread / most * t->saturation, value = most * t->value;
  if (saturation > 1) saturation = 1;
  // The hue range's own spread is kept at a quarter, so shading that leans to one side still shows.
  float middle = (t->hue_low + t->hue_high) / 2, to = t->hue_to + (hue - middle) / 4;
  to = fmodf(to + 360, 360);
  float chroma = value * saturation, part = to / 60, x = chroma * (1 - fabsf(fmodf(part, 2) - 1)), base = value - chroma;
  float out[3] = {0, 0, 0};
  switch ((int)part) {
    case 0: out[0] = chroma, out[1] = x; break;
    case 1: out[0] = x, out[1] = chroma; break;
    case 2: out[1] = chroma, out[2] = x; break;
    case 3: out[1] = x, out[2] = chroma; break;
    case 4: out[0] = x, out[2] = chroma; break;
    default: out[0] = chroma, out[2] = x; break;
  }
  for (int i = 0; i < 3; i++) rgb[i] = out[i] + base;
}

void gx_tint_pixels(uint8_t *rgba, size_t pixels) {
  if (!now) return;
  gx_tint_stats.textures++;
  const GxTint *t = &tints[now];
  // A picture has few colours next to its size: the last one worked out answers most pixels.
  // (Black stays black under every tint, so the pair starts out true.)
  uint32_t last_in = 0, last_out = 0;
  for (size_t i = 0; i < pixels; i++, rgba += 4) {
    uint32_t in = (uint32_t)rgba[0] | (uint32_t)rgba[1] << 8 | (uint32_t)rgba[2] << 16;
    if (in != last_in) {
      float rgb[3] = {rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f};
      gx_tint_apply(t, rgb);
      uint32_t out = 0;
      for (int k = 0; k < 3; k++) {
        float v = rgb[k] < 0 ? 0 : rgb[k] > 1 ? 1 : rgb[k];
        out |= (uint32_t)(v * 255.0f + 0.5f) << (8 * k);
      }
      last_in = in, last_out = out;
    }
    rgba[0] = (uint8_t)last_out, rgba[1] = (uint8_t)(last_out >> 8), rgba[2] = (uint8_t)(last_out >> 16);
  }
}

void gx_tint_colors(float (*colors)[4], int count) {
  if (!now) return;
  gx_tint_stats.colors++;
  for (int i = 0; i < count; i++) {
    // A register can hold a colour outside 0..1 (a signed stage register): those are left alone.
    if (colors[i][0] < 0 || colors[i][1] < 0 || colors[i][2] < 0 || colors[i][0] > 1 || colors[i][1] > 1 || colors[i][2] > 1) continue;
    gx_tint_apply(&tints[now], colors[i]);
  }
}

void gx_tint_vertex_colors(float *first, size_t stride, int count, int each) {
  if (!now) return;
  gx_tint_stats.vertices++;
  const GxTint *t = &tints[now];
  // A strip of yarn is one colour from end to end: the last one worked out answers most vertices.
  float last_in[3] = {0, 0, 0}, last_out[3] = {0, 0, 0};
  for (int i = 0; i < count; i++, first = (float *)((char *)first + stride)) {
    for (int k = 0; k < each; k++) {
      float *c = first + 4 * k;
      if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[0] > 1 || c[1] > 1 || c[2] > 1) continue;
      if (c[0] != last_in[0] || c[1] != last_in[1] || c[2] != last_in[2]) {
        last_in[0] = last_out[0] = c[0], last_in[1] = last_out[1] = c[1], last_in[2] = last_out[2] = c[2];
        gx_tint_apply(t, last_out);
      }
      c[0] = last_out[0], c[1] = last_out[1], c[2] = last_out[2];
    }
  }
}
