// Random keys for the ubershader's tests (test_ubershader.c, test_uber_metal.m): keys as gx_tev.c's and
// gx_transform.c's readers could leave them, each one whose own text compiles, with every field the
// ubershader reads at random. Made-up keys only.
#pragma once
#include <stdint.h>
#include <string.h>

#include "gx.h"

static uint64_t uber_random_state = 0x9e3779b97f4a7c15ull;
static uint32_t uber_rnd(void) {
  uber_random_state ^= uber_random_state << 13, uber_random_state ^= uber_random_state >> 7, uber_random_state ^= uber_random_state << 17;
  return (uint32_t)(uber_random_state >> 11);
}
static int uber_pick(int n) { return (int)(uber_rnd() % (uint32_t)n); }

static int uber_uses(const TevStage *s, int color_first, int color_last, int alpha) {
  for (int n = 0; n < 4; n++) {
    if ((s->color_in[n] >= color_first && s->color_in[n] <= color_last) || s->alpha_in[n] == alpha) return 1;
  }
  return 0;
}

// `frozen`: whether frozen depth may come up.
static void uber_random_tev(TevKey *k, int frozen) {
  static const uint8_t rasters[] = {0, 1, 2, 5, 6};
  memset(k, 0, sizeof *k);
  k->stages = (uint8_t)(uber_pick(4) ? 1 + uber_pick(4) : 1 + uber_pick(MAX_STAGES));
  k->no_coordinates = uber_pick(12) == 0;
  for (int i = 0; i < TEV_INDIRECT_SOURCES; i++) {
    k->indirect_source[i] = (TevIndirectSource){(uint8_t)uber_pick(8), (uint8_t)(k->no_coordinates ? 0 : uber_pick(8)), (uint8_t)(uber_pick(2) ? uber_pick(3) : uber_pick(16)), (uint8_t)(uber_pick(2) ? uber_pick(3) : uber_pick(16))};  // Mostly small: fetches that vary.
  }
  for (int i = 0; i < k->stages; i++) {
    TevStage *s = &k->stage[i];
    for (int n = 0; n < 4; n++) s->color_in[n] = (uint8_t)uber_pick(16), s->alpha_in[n] = (uint8_t)uber_pick(8);
    s->color_bias = (uint8_t)uber_pick(4), s->color_subtract = (uint8_t)uber_pick(2), s->color_clamp = uber_pick(3) != 0;
    s->color_scale = (uint8_t)uber_pick(4), s->color_target = (uint8_t)uber_pick(4);
    s->alpha_bias = (uint8_t)uber_pick(4), s->alpha_subtract = (uint8_t)uber_pick(2), s->alpha_clamp = uber_pick(3) != 0;
    s->alpha_scale = (uint8_t)uber_pick(4), s->alpha_target = (uint8_t)uber_pick(4);
    s->konst_color = (uint8_t)uber_pick(32), s->konst_alpha = (uint8_t)uber_pick(32);
    if (uber_uses(s, 8, 9, 4)) {
      s->reads_texture = 1;
      if (!k->no_coordinates && uber_pick(5)) {
        s->texture_on = 1, s->map = (uint8_t)uber_pick(8), s->coordinate = (uint8_t)uber_pick(8);
        s->texture_swap = (uint8_t)(uber_pick(3) ? 0xe4 : uber_rnd());
      }
    }
    if (uber_uses(s, 10, 11, 5)) {
      s->reads_raster = 1, s->raster = rasters[uber_pick(5)], s->raster_swap = (uint8_t)(uber_pick(3) ? 0xe4 : uber_rnd());
      if (s->raster >= 5) k->bump_alpha = 1;
    }
    if (uber_pick(4) == 0) {
      s->indirect = 1, s->indirect_used = uber_pick(4) != 0;
      if (!s->texture_on) s->coordinate = (uint8_t)(k->no_coordinates ? 0 : uber_pick(8));
      s->wrap_s = (uint8_t)uber_pick(8), s->wrap_t = (uint8_t)uber_pick(8), s->add_previous = (uint8_t)uber_pick(2);
      if (s->indirect_used && uber_pick(3)) {
        s->indirect_read = 1, s->indirect_fetch = (uint8_t)uber_pick(4), s->indirect_format = (uint8_t)uber_pick(4);
        s->bump_alpha = (uint8_t)uber_pick(4), s->indirect_matrix = (uint8_t)uber_pick(4);
        if (s->bump_alpha) k->bump_alpha = 1;
        if (s->indirect_matrix) s->indirect_kind = (uint8_t)(uber_pick(2) ? 0 : 1 + uber_pick(2)), s->indirect_bias = (uint8_t)uber_pick(8);
      }
    }
  }
  k->alpha_test = (uint8_t)uber_pick(2);
  if (k->alpha_test) k->alpha_first = (uint8_t)uber_pick(8), k->alpha_second = (uint8_t)uber_pick(8), k->alpha_logic = (uint8_t)uber_pick(4);
  k->constant_alpha = uber_pick(4) == 0;
  k->wrap_output = uber_pick(4) == 0;
  k->projected = (uint8_t)(uber_pick(2) ? uber_rnd() : 0);
  k->biased_maps = (uint8_t)(uber_pick(3) ? 0 : uber_rnd());
  k->diagonal_maps = (uint8_t)(uber_pick(3) ? 0 : uber_rnd());
  k->depth_mode = (uint8_t)(frozen && uber_pick(5) == 0 ? 3 : 0);
  k->early_depth = k->alpha_test && !k->depth_mode && uber_pick(2);
  if (uber_pick(2)) {
    k->fog_type = (uint8_t)(1 + uber_pick(7)), k->fog_orthographic = (uint8_t)uber_pick(2), k->fog_range = uber_pick(3) == 0;
    k->fog_none = uber_pick(5) == 0;
  }
  k->logic_help = (uint8_t)(uber_pick(4) ? 0 : 1 + uber_pick(3));
}

static void uber_random_vertex(VertexKey *k) {
  memset(k, 0, sizeof *k);
  int normals = (int[]){0, 1, 3}[uber_pick(3)];
  k->expanded = uber_pick(6) == 0;
  k->coordinates_read = (uint8_t)(uber_rnd() & (uber_pick(2) ? 7 : 255));
  k->channels_read = (uint8_t)uber_pick(4);
  k->channels_zero = (uint8_t)(k->channels_read & (uber_pick(5) ? 0 : uber_pick(4)));
  unsigned used = k->channels_read & ~(unsigned)k->channels_zero;
  if (uber_pick(2)) used |= k->channels_zero;  // A zero channel still worked out, as for a coordinate from its color.
  k->post_matrices = (uint8_t)uber_pick(2);
  unsigned made = k->coordinates_read | (uber_rnd() & 255 & (uber_pick(3) ? 0 : 255));
  int embossed = 0;
  for (int c = 0; c < MAX_TEXTURE_MAPS; c++) {
    if (!(made & (1u << c))) continue;
    CoordinateKey *ck = &k->coordinate[c];
    if (uber_pick(10) == 0) continue;  // Not generated: past the game's count.
    ck->generated = 1;
    int kind = uber_pick(8), earlier = -1;
    for (int e = 0; e < c; e++) {
      if ((made & (1u << e)) && uber_pick(2)) earlier = e;
    }
    if (kind == 0) {
      ck->from_color = (uint8_t)(1 + uber_pick(2));
      used |= 1u << (ck->from_color - 1);
    } else if (kind <= 2 && earlier >= 0) {
      ck->emboss = 1, ck->emboss_source = (uint8_t)earlier, ck->emboss_light = (uint8_t)(normals == 3 ? uber_pick(8) : 0);
      ck->third_varies = k->coordinate[earlier].third_varies;
      embossed = 1;
    } else {
      int source = uber_pick(13);
      if (source == 1 && !normals) source = 2;
      if ((source == 3 || source == 4) && normals != 3) source = 2;
      ck->source = (uint8_t)source;
      ck->keeps_z = (uint8_t)uber_pick(2), ck->projected = (uint8_t)uber_pick(2);
      ck->normalized = (uint8_t)(k->post_matrices && uber_pick(2));
      ck->third_varies = ck->projected || ck->normalized || uber_pick(4) == 0;
    }
  }
  k->coordinates_made = (uint8_t)made;
  for (int c = 0; c < MAX_TEXTURE_MAPS; c++) {
    if (k->coordinate[c].third_varies && (k->coordinates_read & (1u << c))) k->coordinates_projected |= (uint8_t)(1u << c);
  }
  int lit = 0;
  for (int ch = 0; ch < 2; ch++) {
    if (!(used & (1u << ch))) continue;
    ChannelKey *parts[2] = {&k->color[ch], &k->alpha[ch]};
    for (int p = 0; p < 2; p++) {
      parts[p]->vertex_base = (uint8_t)uber_pick(2);
      if (uber_pick(2)) {
        parts[p]->lit = 1, parts[p]->vertex_start = (uint8_t)uber_pick(2), parts[p]->lights = (uint8_t)uber_rnd();
        parts[p]->diffuse = (uint8_t)uber_pick(3), parts[p]->attenuation = (uint8_t)uber_pick(4);
        lit = 1;
      }
    }
  }
  k->channels_used = (uint8_t)used;
  k->embossed = (uint8_t)embossed;
  k->uses_lights = (uint8_t)(lit || embossed);
  if (k->uses_lights) k->has_normal = 1, k->normals_present = (uint8_t)normals;
}
