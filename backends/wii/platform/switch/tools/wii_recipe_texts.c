// SPDX-License-Identifier: MPL-2.0
// Switch, build machine: every shader text a title's recipes (shaders.bin, gx_recipes.c) need, written
// as <key>.<v|f>.glsl, the same names the console's deko3d backend dumps and looks up (nx_glsl_key).
// These texts are the input of wii_dksh_pack.py (GLSL -> uam -> DKSH pack), so the console starts with
// every shader the title has drawn with on any computer, and Horizon never needs a shader compiler.
//
// Built with the host's compiler from the runtime's own shader writers (gx_tev.c, gx_transform.c,
// gx_light.c), so a text here is byte for byte what the console writes. What the writers read from the
// running console is set here to a console that hasn't drawn yet; the picture's scale (EFB_SCALE) is
// part of the text, so it must be the console's: 2 unless WII_RECOMP_SCALE or the title says otherwise.
//   cc -I<runtime> wii_recipe_texts.c ../src/nx_portable.c <runtime>/gx_{tev,transform,light}.c -o texts
//   texts <shaders.bin> <out folder> [scale, as 2 or 5/2] [likely]
//
// With them go the stand-ins a console asks for when it meets a key whose shader the pack lacks
// (NX_WII_SHADER_FALLBACK, gx_tev_fallback_key and gx_transform_fallback_key), and with "likely" the
// exact vertex shaders of keys not met yet that only pair met parts anew: every way to make one to three
// coordinates from the ones met, under every channel setup met, lighting included. (For Kirby's Epic Yarn
// that was so for six of the seven vertex shaders its first hour on a console turned out to lack.) It also
// writes more fragment stand-ins: any one's color with any other's alpha, and with its texture in any other's place.
//
// Always, whatever the recipes: the ubershader's texts (gx_uber.h, one vertex and six fragment), which a console
// with NX_WII_UBERSHADER=1 draws any key with whose own shader the pack lacks. Not counted with the others.
//   cc ... <runtime>/gx_{tev,transform,light,uber}.c
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"
#include "gx_uber.h"
#include "../src/nx_wii.h"

// ---- the running console, as one that hasn't drawn anything ----
GxState gx;
const GxBackend *gx_backend;
float gx_cached_normals[CACHED_NORMALS][4];
float gx_expand_size[2];
int gx_expanding;
float gx_frozen_plane[3];
int gx_frozen_plane_known, gx_frozen_plane_wanted;
int gx_scale_numerator = 2, gx_scale_denominator = 1;
int gx_vertex_format;
unsigned gx_xf_written[XF_PARTS];
void debug_unsupported(const char *id, const char *what, uint32_t value) { (void)id, (void)what, (void)value; }
void gap_hit(const char *id, uint32_t detail) { (void)id, (void)detail; }
void gx_constants_send(int binding, const void *data, size_t bytes) { (void)binding, (void)data, (void)bytes; }
int gx_copy_is_depth(int map) { (void)map; return 0; }
int gx_constant_alpha_used(void) { return 0; }
int gx_vertex_normals(int format) { (void)format; return 0; }
// As gx_draw.c: the writers ask this of the key alone.
int gx_blend_needs_second_output(const TevKey *key) { return key->constant_alpha || key->logic_help; }

// As gx_shader.c.
void gx_text_add(ShaderText *text, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int wrote = vsnprintf(text->characters + text->used, text->size - text->used, format, arguments);
  va_end(arguments);
  if (wrote < 0 || (size_t)wrote >= text->size - text->used) {
    fprintf(stderr, "shader: text too long\n");
    exit(9);
  }
  text->used += (size_t)wrote;
}

enum { TEXT_BYTES = 64 * 1024, HEADER_BYTES = 32, MOST_STAND_INS = 4096, MOST_CROSSED = 256, MOST_VERTEX_KEYS = 1024, MOST_ROWS = 32, LIKELY_COORDINATES = 3 };
static TevKey stand_ins[MOST_STAND_INS];
static VertexKey vertex_stand_ins[MOST_STAND_INS], vertex_keys[MOST_VERTEX_KEYS];
static unsigned stand_in_count, vertex_stand_in_count, vertex_key_count;
static const char *out_folder;

static int write_text(const char *folder, int kind, const char *text, unsigned *written) {
  char path[4096];
  snprintf(path, sizeof path, "%s/%016llx.%c.glsl", folder, (unsigned long long)nx_glsl_key(kind, text),
           kind == GX_STAGE_VERTEX ? 'v' : 'f');
  FILE *existing = fopen(path, "rb");
  if (existing) { fclose(existing); return 0; }
  FILE *out = fopen(path, "wb");
  if (!out || fputs(text, out) < 0 || fclose(out)) {
    fprintf(stderr, "can't write %s\n", path);
    return -1;
  }
  (*written)++;
  return 0;
}

// Every stand-in kept is written, but of very many only the first ones are crossed.
static unsigned crossed_of(unsigned count) { return count < MOST_CROSSED ? count : MOST_CROSSED; }

// Keeps a key not kept yet; -1 when the list is full.
static int keep(void *list, unsigned *count, unsigned most, const void *key, size_t bytes) {
  for (unsigned i = 0; i < *count; i++) {
    if (!memcmp((uint8_t *)list + i * bytes, key, bytes)) return 0;
  }
  if (*count == most) { fprintf(stderr, "more than %u keys of one kind\n", most); return -1; }
  memcpy((uint8_t *)list + (*count)++ * bytes, key, bytes);
  return 0;
}

static int write_vertex(const VertexKey *key, unsigned *written) {
  static char characters[TEXT_BYTES];
  ShaderText text = {characters, 0, sizeof characters};
  gx_transform_write_shader(key, &text);
  return write_text(out_folder, GX_STAGE_VERTEX, characters, written);
}

// A key's channels with another's coordinates. Not for a key where one half needs the other: a coordinate
// made from a color, or by emboss, which brings normals and lights.
static int is_two_halves(const VertexKey *key) {
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) {
    if (key->coordinate[i].from_color || key->coordinate[i].emboss) return 0;
  }
  return 1;
}

static VertexKey mixed_vertex(const VertexKey *channels, const VertexKey *coordinates) {
  VertexKey key = *channels;
  key.coordinates_read = coordinates->coordinates_read, key.coordinates_made = coordinates->coordinates_made;
  key.coordinates_projected = coordinates->coordinates_projected, key.post_matrices = coordinates->post_matrices;
  memcpy(key.coordinate, coordinates->coordinate, sizeof key.coordinate);
  return key;
}

static int write_mixed(const VertexKey *channels, unsigned channel_count, const VertexKey *coordinates, unsigned *written) {
  for (unsigned i = 0; i < channel_count; i++) {
    if (!is_two_halves(&channels[i])) continue;
    VertexKey key = mixed_vertex(&channels[i], coordinates);
    if (write_vertex(&key, written)) return -1;
  }
  return 0;
}

// Every list of one to three coordinates made from the ways met (`rows`), each with its post matrix use,
// under every channel setup met and those of the stand-ins, so a stand-in for new lights is there too.
static int write_likely(unsigned *written) {
  static VertexKey setups[MOST_VERTEX_KEYS];
  static struct { CoordinateKey made; uint8_t post; } rows[MOST_ROWS], row;
  unsigned setup_count = 0, row_count = 0;
  const VertexKey none = {0};
  for (unsigned i = 0; i < vertex_key_count; i++) {
    const VertexKey *key = &vertex_keys[i];
    if (!is_two_halves(key)) continue;
    VertexKey setup = mixed_vertex(key, &none);
    keep(setups, &setup_count, MOST_VERTEX_KEYS, &setup, sizeof setup);
    for (int c = 0; c < MAX_TEXTURE_MAPS; c++) {
      if (!key->coordinate[c].generated) continue;
      row.made = key->coordinate[c], row.post = key->post_matrices;
      keep(rows, &row_count, MOST_ROWS, &row, sizeof row);
    }
  }
  for (unsigned i = 0; i < vertex_stand_in_count; i++) {
    if (!is_two_halves(&vertex_stand_ins[i])) continue;
    VertexKey setup = mixed_vertex(&vertex_stand_ins[i], &none);
    keep(setups, &setup_count, MOST_VERTEX_KEYS, &setup, sizeof setup);
  }
  if (!row_count) return 0;
  for (unsigned i = 0; i < vertex_key_count; i++) {
    if (is_two_halves(&vertex_keys[i]) && write_mixed(setups, setup_count, &vertex_keys[i], written)) return -1;
  }
  unsigned lists = 1;
  for (int count = 1; count <= LIKELY_COORDINATES; count++) {
    lists *= row_count;
    for (unsigned list = 0; list < lists; list++) {
      VertexKey made = none;
      unsigned left = list;
      int same_post = 1;
      made.coordinates_read = made.coordinates_made = (uint8_t)((1u << count) - 1);
      made.post_matrices = rows[list % row_count].post;
      for (int c = 0; c < count; c++, left /= row_count) {
        made.coordinate[c] = rows[left % row_count].made;
        if (made.coordinate[c].third_varies) made.coordinates_projected |= (uint8_t)(1u << c);
        same_post &= rows[left % row_count].post == made.post_matrices;
      }
      if (same_post && write_mixed(setups, setup_count, &made, written)) return -1;
    }
  }
  return 0;
}

static int write_fragment(const TevKey *key, unsigned *written) {
  static char characters[TEXT_BYTES];
  ShaderText text = {characters, 0, sizeof characters};
  gx_tev_write_shader(key, 0, &text);
  return write_text(out_folder, GX_STAGE_FRAGMENT, characters, written);
}

// The stand-in with one's color, another's alpha and a third's settings: what gx_tev_fallback_key makes of
// a key with the stages of both, so it is one a console can ask for. The color's textures are read at
// `place` where that is given: a stage of a fourth, and the key it is from.
static int write_halves(const TevKey *color, const TevKey *alpha, const TevKey *settings, const TevStage *place, const TevKey *place_key, unsigned *written) {
  enum { COLOR_ZERO = 15, ALPHA_ZERO = 7 };
  TevKey whole = *settings, made;
  memset(whole.stage, 0, sizeof whole.stage);
  whole.projected = whole.biased_maps = whole.diagonal_maps = whole.stages = 0;
  const TevKey *from[3] = {color, alpha, place_key};
  for (int half = 0; half < 2; half++) {
    for (int i = 0; i < from[half]->stages; i++) {
      TevStage *s = &whole.stage[whole.stages++];
      *s = from[half]->stage[i];
      if (half) {
        for (int n = 0; n < 4; n++) s->color_in[n] = n < 3 ? COLOR_ZERO : 0;  // The color so far.
        continue;
      }
      for (int n = 0; n < 4; n++) s->alpha_in[n] = ALPHA_ZERO;
      if (place && s->texture_on) s->map = place->map, s->coordinate = place->coordinate, s->texture_swap = place->texture_swap;
    }
  }
  for (int i = 0; i < 3; i++) {
    if (!from[i] || (!i && place)) continue;
    whole.projected |= from[i]->projected, whole.biased_maps |= from[i]->biased_maps, whole.diagonal_maps |= from[i]->diagonal_maps;
  }
  unsigned maps, coordinates, channels;
  gx_tev_reads(&whole, &maps, &coordinates, &channels);
  if (!gx_tev_fallback_key(&whole, &made) || (settings->no_coordinates && maps)) return 0;
  return write_fragment(&made, written);
}

static int write_likely_fragments(unsigned *written) {
  static TevKey settings[MOST_STAND_INS];
  unsigned setting_count = 0, crossed = crossed_of(stand_in_count);
  for (unsigned i = 0; i < crossed; i++) {
    TevKey one = stand_ins[i];
    memset(one.stage, 0, sizeof one.stage);
    one.stages = one.projected = one.biased_maps = one.diagonal_maps = 0;
    keep(settings, &setting_count, MOST_STAND_INS, &one, sizeof one);
  }
  for (unsigned i = 0; i < crossed; i++) {
    for (unsigned j = 0; j < crossed; j++) {
      for (unsigned k = 0; k < setting_count; k++) {
        if (write_halves(&stand_ins[i], &stand_ins[j], &settings[k], 0, 0, written)) return -1;
      }
      // Its texture elsewhere, only with the settings most keys have: none on.
      TevKey plain = {0};
      for (unsigned k = 0; k < crossed; k++) {
        for (int n = 0; n < stand_ins[k].stages; n++) {
          const TevStage *place = &stand_ins[k].stage[n];
          if (place->texture_on && write_halves(&stand_ins[i], &stand_ins[j], &plain, place, &stand_ins[k], written)) return -1;
        }
      }
    }
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s <shaders.bin | - for none> <out folder> [scale] [likely]\n", argv[0]);
    return 2;
  }
  if (argc > 3 && sscanf(argv[3], "%d/%d", &gx_scale_numerator, &gx_scale_denominator) < 1) {
    fprintf(stderr, "%s: not a scale\n", argv[3]);
    return 2;
  }
  int likely = argc > 4 && !strcmp(argv[4], "likely");
  if (argc > 4 && !likely) { fprintf(stderr, "%s: not \"likely\"\n", argv[4]); return 2; }
  out_folder = argv[2];
  int none = !strcmp(argv[1], "-");  // No recipes: the ubershader's texts (and likely ones) only.
  FILE *in = none ? 0 : fopen(argv[1], "rb");
  if (!in && !none) { fprintf(stderr, "can't read %s\n", argv[1]); return 1; }
  uint8_t header[HEADER_BYTES];
  uint32_t version = 1, record_bytes = sizeof(GxRecipe);
  if (none) memcpy(header, "WRSR", 4);
  else if (fread(header, 1, sizeof header, in) != sizeof header || memcmp(header, "WRSR", 4)) {
    fprintf(stderr, "%s isn't a recipe file\n", argv[1]);
    return 1;
  }
  if (!none) memcpy(&version, header + 4, 4), memcpy(&record_bytes, header + 8, 4);
  if (version != 1 || record_bytes != sizeof(GxRecipe)) {
    fprintf(stderr, "%s: recipes of version %u and %u bytes, this tool reads version 1 of %zu\n", argv[1], version,
            record_bytes, sizeof(GxRecipe));
    return 1;
  }
  static char characters[TEXT_BYTES];
  GxRecipe recipe;
  unsigned recipes = 0, written = 0;
  while (in && fread(&recipe, sizeof recipe, 1, in) == 1) {
    recipes++;
    ShaderText text = {characters, 0, sizeof characters};
    gx_transform_write_shader(&recipe.vertex, &text);
    if (write_text(argv[2], GX_STAGE_VERTEX, characters, &written)) return 1;
    text.used = 0;
    gx_tev_write_shader(&recipe.tev, 0, &text);
    if (write_text(argv[2], GX_STAGE_FRAGMENT, characters, &written)) return 1;
    if (keep(vertex_keys, &vertex_key_count, MOST_VERTEX_KEYS, &recipe.vertex, sizeof recipe.vertex)) return 1;
    // The stand-in a console would use if it met this key without its shader (gx_tev_fallback_key): keys the
    // pack doesn't have mostly differ from ones it has in their stages, which the stand-in doesn't keep.
    TevKey reduced;
    VertexKey reduced_vertex;
    if (gx_tev_fallback_key(&recipe.tev, &reduced) && keep(stand_ins, &stand_in_count, MOST_STAND_INS, &reduced, sizeof reduced)) return 1;
    if (gx_transform_fallback_key(&recipe.vertex, &reduced_vertex)
        && keep(vertex_stand_ins, &vertex_stand_in_count, MOST_STAND_INS, &reduced_vertex, sizeof reduced_vertex)) return 1;
  }
  if (in) fclose(in);
  unsigned plain = written;
  // Every stand-in seen, and each one's stages under every other one's settings (alpha test, depth, fog,
  // blending help): a key not met yet most often pairs stages and settings that were each met apart.
  for (unsigned i = 0; i < stand_in_count; i++) {
    if (write_fragment(&stand_ins[i], &written)) return 1;
  }
  unsigned crossed = crossed_of(stand_in_count);
  for (unsigned i = 0; i < crossed; i++) {
    for (unsigned j = 0; j < crossed; j++) {
      TevKey mixed = stand_ins[i], again;
      const TevKey *from = &stand_ins[j];
      mixed.stages = from->stages;
      memcpy(mixed.stage, from->stage, sizeof mixed.stage);
      mixed.projected = from->projected, mixed.biased_maps = from->biased_maps, mixed.diagonal_maps = from->diagonal_maps;
      // Only keys that are their own stand-in are ones a console can ask for (no texture with no coordinates on).
      if (!gx_tev_fallback_key(&mixed, &again) || memcmp(&again, &mixed, sizeof mixed)) continue;
      if (write_fragment(&mixed, &written)) return 1;
    }
  }
  unsigned fragments = written - plain;
  // The same for the vertex stand-ins, each one's coordinates with every other's channels. Parts of
  // stand-ins only, so each is its own stand-in.
  for (unsigned i = 0; i < vertex_stand_in_count; i++) {
    if (write_vertex(&vertex_stand_ins[i], &written)) return 1;
    if (i < MOST_CROSSED && is_two_halves(&vertex_stand_ins[i]) && write_mixed(vertex_stand_ins, crossed_of(vertex_stand_in_count), &vertex_stand_ins[i], &written)) return 1;
  }
  unsigned vertices = written - plain - fragments;
  if (likely && (write_likely(&written) || write_likely_fragments(&written))) return 1;
  unsigned ubers = 0;
  ShaderText text = {characters, 0, sizeof characters};
  gx_uber_write_vertex(&text);
  if (write_text(argv[2], GX_STAGE_VERTEX, characters, &ubers)) return 1;
  for (int variant = 0; variant < GX_UBER_VARIANTS; variant++) {
    if (!gx_uber_variant_valid(variant)) continue;
    text.used = 0;
    gx_uber_write_fragment(variant, &text);
    if (write_text(argv[2], GX_STAGE_FRAGMENT, characters, &ubers)) return 1;
  }
  printf("%u recipes, %u new texts in %s (%u of them fallback stand-ins: %u fragment, %u vertex; %u likely; scale %d/%d); "
         "%u new ubershader texts\n", recipes, written, argv[2], fragments + vertices, fragments, vertices, written - plain - fragments - vertices,
         gx_scale_numerator, gx_scale_denominator, ubers);
  return 0;
}
