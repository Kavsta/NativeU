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
//   texts <shaders.bin> <out folder> [scale, as 2 or 5/2]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"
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

enum { TEXT_BYTES = 64 * 1024, HEADER_BYTES = 32, MOST_STAND_INS = 256 };
static TevKey stand_ins[MOST_STAND_INS];
static unsigned stand_in_count;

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

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s <shaders.bin> <out folder> [scale]\n", argv[0]);
    return 2;
  }
  if (argc > 3 && sscanf(argv[3], "%d/%d", &gx_scale_numerator, &gx_scale_denominator) < 1) return 2;
  FILE *in = fopen(argv[1], "rb");
  if (!in) { fprintf(stderr, "can't read %s\n", argv[1]); return 1; }
  uint8_t header[HEADER_BYTES];
  uint32_t version, record_bytes;
  if (fread(header, 1, sizeof header, in) != sizeof header || memcmp(header, "WRSR", 4)) {
    fprintf(stderr, "%s isn't a recipe file\n", argv[1]);
    return 1;
  }
  memcpy(&version, header + 4, 4);
  memcpy(&record_bytes, header + 8, 4);
  if (version != 1 || record_bytes != sizeof(GxRecipe)) {
    fprintf(stderr, "%s: recipes of version %u and %u bytes, this tool reads version 1 of %zu\n", argv[1], version,
            record_bytes, sizeof(GxRecipe));
    return 1;
  }
  static char characters[TEXT_BYTES];
  GxRecipe recipe;
  unsigned recipes = 0, written = 0, fallbacks = 0;
  while (fread(&recipe, sizeof recipe, 1, in) == 1) {
    recipes++;
    ShaderText text = {characters, 0, sizeof characters};
    gx_transform_write_shader(&recipe.vertex, &text);
    if (write_text(argv[2], GX_STAGE_VERTEX, characters, &written)) return 1;
    text.used = 0;
    gx_tev_write_shader(&recipe.tev, 0, &text);
    if (write_text(argv[2], GX_STAGE_FRAGMENT, characters, &written)) return 1;
    // The stand-in a console would use if it met this key without its shader (gx_tev_fallback_key): keys the
    // pack doesn't have mostly differ from ones it has in their stages, which the stand-in doesn't keep.
    TevKey reduced;
    if (gx_tev_fallback_key(&recipe.tev, &reduced)) {
      int known = 0;
      for (unsigned i = 0; i < stand_in_count && !known; i++) known = !memcmp(&stand_ins[i], &reduced, sizeof reduced);
      if (!known && stand_in_count < MOST_STAND_INS) stand_ins[stand_in_count++] = reduced;
    }
  }
  // Every stand-in seen, and each one's one stage under every other one's settings (alpha test, depth, fog,
  // blending help): a key not met yet most often pairs a stage and settings that were each met apart.
  for (unsigned i = 0; i < stand_in_count; i++) {
    for (unsigned j = 0; j < stand_in_count; j++) {
      TevKey mixed = stand_ins[i], again;
      const TevKey *from = &stand_ins[j];
      mixed.stage[0] = from->stage[0];
      mixed.projected = from->projected, mixed.biased_maps = from->biased_maps, mixed.diagonal_maps = from->diagonal_maps;
      // Only keys that are their own stand-in are ones a console can ask for (no texture with no coordinates on).
      if (!gx_tev_fallback_key(&mixed, &again) || memcmp(&again, &mixed, sizeof mixed)) continue;
      ShaderText text = {characters, 0, sizeof characters};
      gx_tev_write_shader(&mixed, 0, &text);
      unsigned before = written;
      if (write_text(argv[2], GX_STAGE_FRAGMENT, characters, &written)) return 1;
      fallbacks += written - before;
    }
  }
  fclose(in);
  printf("%u recipes, %u new texts in %s (%u of them fallback stand-ins; scale %d/%d)\n", recipes, written, argv[2], fallbacks, gx_scale_numerator, gx_scale_denominator);
  return 0;
}
