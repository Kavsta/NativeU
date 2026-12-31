// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// A tint for some of a frame's draws (kirby3p, 2026-12-31): the runtime can have what one actor draws recoloured,
// with no change to the game's files or shaders. Default: none defined, nothing changes.
//
// The game's thread brackets the draws with a mark in the command stream (gx_tint_mark_word: a write to a pixel
// register the chip doesn't have, so it travels in order with the draws it is for, through every pipe and thread).
// While a tint is on, the commands side recolours what the draws take their colour from: the textures they bind (a
// tinted texture is a texture of its own in the cache), the colour stage registers and constants, and the channel
// material and ambient colours. A tint moves a range of hues to one hue and scales value and saturation; colours
// outside the range, greys and alpha stay as they are, so a blue body can turn green while its eyes stay white.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { GX_TINT_REGISTER = 0x7d, GX_TINTS = 4 };  // 0x6a..0x7f are no pixel register of the chip's

typedef struct {
  float hue_low, hue_high, hue_to;  // degrees
  float value, saturation;          // multipliers
} GxTint;

// The game's thread, before any mark: tint `number` (1..GX_TINTS - 1). 0 when the number or the tint is refused.
int gx_tint_define(int number, const GxTint *tint);
// The command word that turns tint `number` on (0: off) for the draws after it.
static inline uint32_t gx_tint_mark_word(int number) { return (uint32_t)GX_TINT_REGISTER << 24 | (uint32_t)(number & 0xff); }

// The commands side.
// A mark arrived. 1 if the tint changed: what was worked out from the registers must then be worked out again
// (the caller's part, gx_fifo.c, so this file needs nothing of the rest).
int gx_tint_marked(uint32_t data);
int gx_tint_on(void);                // The tint the next draw has, or 0.
uint64_t gx_tint_identity(void);     // 0 with no tint on: what tells a tinted texture from the plain one.
void gx_tint_pixels(uint8_t *rgba, size_t pixels);  // Recolours with the tint that is on.
void gx_tint_colors(float (*colors)[4], int count);  // The same for colours as floats (0..1 is the full range).
// The same for a draw's vertices: `each` colours of four floats at `first`, then every `stride` bytes on, `count` times.
void gx_tint_vertex_colors(float *first, size_t stride, int count, int each);

// Counts for a log: textures decoded with a tint on, colour sets read with one on, marks that changed the tint,
// textures bound with one on, those of them that were picture copies (never tinted), and draws whose vertex colours were.
typedef struct { unsigned long long textures, colors, changes, binds, copies, vertices; } GxTintStats;
extern GxTintStats gx_tint_stats;

// The colour itself, for tests: one pixel through a tint.
void gx_tint_apply(const GxTint *tint, float rgb[3]);
