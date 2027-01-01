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

// Parts a tint's draws leave out (kirby3p2: a shadow of a character without the character's crown): a draw made with
// tint `number` on that samples a texture whose key is one of these is skipped; every other draw goes on as ever.
// The key is the texture's own: its format, size and level-0 texel bytes as the game holds them (gx_tint_texture_key),
// so the same on every machine and wherever the game loaded it. The game's thread, before any mark; 0 when full.
// A part can also be drawn just after its owner's draws, by the game's own drawer and outside them: a hide window
// (gx_tint_hide_mark_word) applies tint `number`'s hides to the draws after it until the next window mark, with no
// colour change.
// Another register no chip has; the low byte is the number, as for the tint's mark.
enum { GX_TINT_HIDES = 8, GX_TINT_HIDE_REGISTER = 0x7b };
static inline uint32_t gx_tint_hide_mark_word(int number) { return (uint32_t)GX_TINT_HIDE_REGISTER << 24 | (uint32_t)(number & 0xff); }
void gx_tint_hide_marked(uint32_t data);  // The commands side, for a hide window's mark: nothing kept changes.
int gx_tint_hide(int number, uint64_t key);
// Which of those draws: `nth` (1..) only that one of the texture's draws under the tint or a window each frame (0: all); `near` only a
// draw whose place (view space x of its first vertex) is within that of the centre of this frame's tinted draws (the
// shadow's own body; 0: anywhere). Two players' crowns drawn together are told apart so.
int gx_tint_hide_rule(int number, uint64_t key, int nth, float near);
void gx_tint_hides_clear(int number);  // The game's thread, before the tint's first mark: none left out.
void gx_tint_note_body(float x, unsigned frame);  // The commands side: a tinted draw's place, this frame.
int gx_tint_hides_near(void);                      // A hide in force needs places.
int gx_tint_hidden_at(uint64_t key, float x, unsigned frame);
int gx_tint_is_hidden_key(uint64_t key);       // A key an `nth` hide names (the commands side learns its place then).
void gx_tint_learn_place(uint64_t where);      // Where such a texture was: gx_texture_where.
int gx_tint_places_any(void);                 // Any learnt (a draw need not look otherwise).
int gx_tint_known_place(uint64_t where);       // A draw's texture from such a place: work its key out.
int gx_tint_hides_any(void);           // Any hide for the tint or the hide window on now (the commands side: keys only then).
int gx_tint_hiding(void);              // A hide window is open.
int gx_tint_hidden(uint64_t key);      // The commands side: under the tint or window on now, whether this texture's draws are skipped.
uint64_t gx_tint_texture_key(uint32_t image_register, const uint8_t *texels, uint32_t bytes);  // FNV-1a 64; never 0

// A test word's trace (shadow_player.c, SHADOW_PLAYER_DRAW_TRACE=1): a sequence number marked into the command stream
// at each scene object's draw entry, so a draw can be told apart by who made it. Another register no chip has.
enum { GX_TRACE_REGISTER = 0x7c, GX_TRACE_RING = 4096 };
typedef struct { uint32_t object, table, entry, pass, owned; } GxTraceNote;
extern GxTraceNote gx_trace_notes[GX_TRACE_RING];  // by sequence number, the game's thread writes
extern uint32_t gx_trace_now;                      // the commands side: the last mark (0x800000 set: after the entry)

// The colour itself, for tests: one pixel through a tint.
void gx_tint_apply(const GxTint *tint, float rgb[3]);
