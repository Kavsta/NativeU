// The ubershader: one vertex and a few fragment shaders that draw any key, reading it from a block of
// constants (CONSTANTS_UBER) rather than having it written into their text. For a console with no
// shader compiler (the Switch), whose offline pack lacks a key's own shader: gx_shader.c draws the key
// with these at once, and its recipe is noted as usual, so the next pack has its own (Dolphin's hybrid
// ubershaders). Slower on the card than a key's own shader. See research/kirby-exp/uber-design.md.
#pragma once
#include <stdint.h>

#include "gx.h"

// The fragment texts: early depth tests (key.early_depth), a second output for blending
// (gx_blend_needs_second_output) and frozen depth, by bit. Early tests never come with frozen depth.
enum { GX_UBER_EARLY = 1, GX_UBER_DUAL = 2, GX_UBER_FROZEN = 4, GX_UBER_VARIANTS = 8 };

// The block, std140: as the UberKey block in the texts.
typedef struct {
  uint32_t tev[4];
  uint32_t stage[MAX_STAGES][4];
  uint32_t vertex[4];
  uint32_t coordinate[MAX_TEXTURE_MAPS];
} GxUberBlock;

// Whether a variant's text exists (5 and 7, early with frozen, don't).
int gx_uber_variant_valid(int variant);
// The variant that draws a key, or -1 where the ubershader can't: depth taken from a texture (as the
// stand-in, gx_tev_fallback_key), or a field past the room the block has for it.
int gx_uber_fragment_variant(const TevKey *key);
// Whether the vertex ubershader can draw a key: every field fits.
int gx_uber_vertex_ok(const VertexKey *key);
// Fills the block for a pair of keys; 0 if either doesn't fit.
int gx_uber_pack(const TevKey *tev, const VertexKey *vertex, GxUberBlock *out);
void gx_uber_write_fragment(int variant, ShaderText *text);
void gx_uber_write_vertex(ShaderText *text);
