// gx_tev_fallback_key and gx_shader.c's use of it (WII_RECOMP_SHADER_FALLBACK, WII_RECOMP_SHADER_WITHHOLD):
// a fragment shader the backend doesn't have is stood in for by one of one or two stages that reads no more
// than the wanted one and keeps what decides which pixels are written. Made-up keys and a made-up backend.
// The same for vertex shaders and gx_transform_fallback_key, whose stand-in feeds the wanted key's fragment
// shader and leaves out lighting.
//   test_shader_fallback keys | flow <fallback 0|1> | withhold <fallback 0|1>
//   test_shader_fallback vertex_keys | vertex_flow <fallback 0|1> | vertex_withhold <fallback 0|1>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"

GxState gx;
float gx_cached_normals[CACHED_NORMALS][4];
int gx_scale_numerator = 2, gx_scale_denominator = 1;
int gx_bounding_box_on;
GxStats gx_stats;
float gx_frozen_plane[3];
int gx_frozen_plane_known, gx_frozen_plane_wanted;
void debug_unsupported(const char *id, const char *what, uint32_t value) { (void)id, (void)what, (void)value; }
void gap_hit(const char *id, uint32_t detail) { (void)id, (void)detail; }
int gx_copy_is_depth(int map) { (void)map; return 0; }
int gx_constant_alpha_used(void) { return 0; }
int gx_target_has_alpha(void) { return 1; }
int gx_blend_needs_second_output(const TevKey *key) { return key->constant_alpha || key->logic_help; }
void gx_recipe_note(GxShader shader, const GxRenderState *state) { (void)shader, (void)state; }
float gx_expand_size[2];
int gx_expanding, gx_vertex_format;
unsigned gx_xf_written[XF_PARTS];
int gx_vertex_normals(int format) { (void)format; return 0; }
double glfwGetTime(void) { return 0; }

static int failures;
#define CHECK(what) do { if (!(what)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #what); } } while (0)

static uint32_t random_state = 12345;
static uint32_t rnd(void) { random_state = random_state * 1664525u + 1013904223u; return random_state >> 8; }

// A key as gx_tev.c's readers could leave it: stages with any inputs, some with a texture, a colour, an
// indirect coordinate; alpha test, fog, depth and the rest at random.
static void random_key(TevKey *key) {
  memset(key, 0, sizeof *key);
  key->stages = (uint8_t)(1 + rnd() % 6);
  key->alpha_test = rnd() & 1;
  key->alpha_first = rnd() & 7, key->alpha_second = rnd() & 7, key->alpha_logic = rnd() & 3;
  key->constant_alpha = rnd() % 4 == 0;
  key->wrap_output = rnd() % 5 == 0;
  key->projected = (uint8_t)(rnd() % 3 == 0 ? rnd() : 0);
  key->no_coordinates = rnd() % 9 == 0;
  key->biased_maps = (uint8_t)(rnd() % 4 == 0 ? rnd() : 0);
  key->diagonal_maps = (uint8_t)(rnd() % 4 == 0 ? rnd() : 0);
  key->depth_mode = rnd() % 6 == 0 ? (uint8_t)(rnd() & 3) : 0;
  key->early_depth = key->alpha_test && (rnd() & 1);
  key->fog_type = rnd() % 3 == 0 ? (uint8_t)(2 + rnd() % 2) : 0;
  key->logic_help = rnd() % 7 == 0 ? (uint8_t)(1 + rnd() % 3) : 0;
  key->bump_alpha = rnd() % 8 == 0;
  if (rnd() % 8 == 0) key->indirect_source[rnd() & 3] = (TevIndirectSource){.map = rnd() & 7, .coordinate = rnd() & 7};
  for (int i = 0; i < key->stages; i++) {
    TevStage *s = &key->stage[i];
    for (int n = 0; n < 4; n++) s->color_in[n] = rnd() & 15, s->alpha_in[n] = rnd() & 7;
    s->color_scale = rnd() & 3, s->alpha_scale = rnd() & 3, s->color_target = rnd() & 3, s->alpha_target = rnd() & 3;
    if (rnd() % 3) {
      s->reads_texture = 1;
      if (rnd() % 4) s->texture_on = 1, s->map = rnd() & 7, s->coordinate = rnd() & 7, s->texture_swap = (uint8_t)rnd();
    }
    if (rnd() % 3) s->reads_raster = 1, s->raster = (uint8_t)(rnd() % 4 == 0 ? 2 : rnd() & 1), s->raster_swap = (uint8_t)rnd();
    if (s->texture_on && rnd() % 5 == 0) s->indirect = s->indirect_used = 1, s->indirect_matrix = 1;
    s->konst_color = rnd() & 31, s->konst_alpha = rnd() & 31;
  }
}

static const char *line_with(const char *text, const char *what, char *out, size_t room) {
  const char *at = strstr(text, what);
  out[0] = 0;
  if (!at) return out;
  const char *start = at, *end = strchr(at, '\n');
  while (start > text && start[-1] != '\n') start--;
  snprintf(out, room, "%.*s", (int)(end ? end - start : (long)strlen(start)), start);
  return out;
}

// What the stages make of these inputs, as the shader text has it, for keys with no indirect stage or comparison.
typedef struct { float first[4][4], konst[4][4], map[8][4], raster[2][4]; } Inputs;

static float between(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static float konst_part(const Inputs *in, int select, int part) {
  if (select < 8) return select ? (8 - select) / 8.0f : 1;
  return select < 16 ? in->konst[select & 3][part] : in->konst[select & 3][(select - 16) >> 2];
}

static void run_stages(const TevKey *key, const Inputs *in, float out[4]) {
  float r[4][4];
  memcpy(r, in->first, sizeof r);
  for (int i = 0; i < key->stages; i++) {
    const TevStage *s = &key->stage[i];
    float t[4], c[4], made[4], v[4];
    for (int n = 0; n < 4; n++) {
      t[n] = s->texture_on ? in->map[s->map][(s->texture_swap >> (n * 2)) & 3] : key->no_coordinates ? 0 : 1;
      c[n] = s->reads_raster && s->raster < 2 ? in->raster[s->raster][(s->raster_swap >> (n * 2)) & 3] : 0;
    }
    for (int part = 0; part < 4; part++) {
      for (int n = 0; n < 4; n++) {
        int from = part < 3 ? s->color_in[n] : s->alpha_in[n];
        if (part == 3) v[n] = from < 4 ? r[from][3] : from == 4 ? t[3] : from == 5 ? c[3] : from == 6 ? konst_part(in, s->konst_alpha, 3) : 0;
        else v[n] = from < 8 ? r[from >> 1][from & 1 ? 3 : part] : from == 8 ? t[part] : from == 9 ? t[3] : from == 10 ? c[part] : from == 11 ? c[3]
                  : from == 12 ? 1 : from == 13 ? 0.5f : from == 14 ? konst_part(in, s->konst_color, part) : 0;
      }
      made[part] = between(v[3] + v[0] * (1 - v[2]) + v[1] * v[2]);
    }
    memcpy(r[s->color_target], made, 3 * sizeof(float));
    r[s->alpha_target][3] = made[3];
  }
  const TevStage *last = &key->stage[key->stages - 1];
  memcpy(out, r[last->color_target], 3 * sizeof(float));
  out[3] = r[last->alpha_target][3];
}

static void set_stage(TevStage *s, const char *color, const char *alpha, int map, int konst) {
  static const char *digits = "0123456789abcdef";
  memset(s, 0, sizeof *s);
  for (int n = 0; n < 4; n++) s->color_in[n] = (uint8_t)(strchr(digits, color[n]) - digits), s->alpha_in[n] = (uint8_t)(alpha[n] - '0');
  s->color_clamp = s->alpha_clamp = 1;
  if (strpbrk(color, "89") || strchr(alpha, '4')) s->reads_texture = s->texture_on = 1, s->map = s->coordinate = (uint8_t)map, s->texture_swap = 0xe4;
  if (strpbrk(color, "ab") || strchr(alpha, '5')) s->reads_raster = 1, s->raster_swap = 0xe4;
  if (strchr(color, 'e')) s->konst_color = (uint8_t)konst;
  if (strchr(alpha, '6')) s->konst_alpha = (uint8_t)konst;
}

// Keys whose picture the stand-in gives exactly: inputs as the chip numbers them, a, b, c then d.
static void test_exact(void) {
  static const struct { int stages; struct { const char *color, *alpha; int map, konst; } stage[4]; int made; } keys[] = {
    {1, {{"f8af", "7457", 0, 0}}, 1},                                        // Texture x color.
    {1, {{"fff8", "7774", 2, 0}}, 1},                                        // Texture.
    {1, {{"fffa", "7775", 0, 0}}, 1},                                        // Color.
    {1, {{"fff2", "7771", 0, 0}}, 1},                                        // A register.
    {1, {{"f8ef", "7467", 0, 0x0d}}, 1},                                     // Texture x constant.
    {1, {{"f8ef", "7467", 0, 0x1d}}, 1},                                     // The same, one part of it.
    {1, {{"248f", "1247", 0, 0}}, 1},                                        // Text: two registers blended by the texture (alpha below).
    {2, {{"f8af", "7457", 0, 0}, {"fff0", "7407", 1, 0}}, 2},                // The second texture is a mask.
    {2, {{"fff8", "7776", 0, 0}, {"fff0", "7774", 1, 0}}, 2},                // The alpha is all another texture's.
    {2, {{"248f", "7147", 0, 0}, {"f0af", "7057", 0, 0}}, 2},                // Text x color.
    {3, {{"fff8", "7774", 3, 0}, {"f0af", "7057", 0, 0}, {"fff0", "7047", 1, 0}}, 2},  // One thing a stage.
    {2, {{"fff8", "7147", 0, 0}, {"f0af", "7057", 0, 0}}, 2},                // An alpha of three things.
    {2, {{"fff8", "7467", 0, 0x1c}, {"f0af", "7057", 0, 0}}, 2},
    {3, {{"ffff", "7777", 0, 0}, {"fff8", "7774", 1, 0}, {"f0ef", "7067", 0, 0x0c}}, 1},
    {1, {{"28ff", "1477", 0, 0}}, 1},                                        // Blended none of the way: a register alone.
    {1, {{"fff3", "7771", 0, 0}}, 1},                                        // A register's alpha as the color.
    {2, {{"fffb", "7774", 0, 0}, {"f08f", "7770", 1, 0}}, 2},                // A vertex color's alpha as the color.
    {2, {{"ffff", "7775", 0, 0}, {"f18f", "7774", 1, 0}}, 1},                // The same through a register.
    {2, {{"248f", "7774", 0, 0}, {"f0bf", "7770", 0, 0}}, 2},                // Text x such an alpha.
    {2, {{"fffa", "7774", 0, 0}, {"fff1", "7770", 0, 0}}, 1},                // The alpha so far as the color.
    {2, {{"fff9", "7774", 1, 0}, {"f0af", "7057", 0, 0}}, 1},                // A texture's alpha as the color.
    {2, {{"fffa", "7774", 0, 0}, {"fff0", "7057", 0, 0}}, 1},                // The color has no texture, the alpha has.
  };
  for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
    TevKey key, out;
    memset(&key, 0, sizeof key);
    key.stages = (uint8_t)keys[i].stages;
    for (int n = 0; n < keys[i].stages; n++) set_stage(&key.stage[n], keys[i].stage[n].color, keys[i].stage[n].alpha, keys[i].stage[n].map, keys[i].stage[n].konst);
    int text_alpha = !strcmp(keys[i].stage[0].alpha, "1247");
    CHECK(gx_tev_fallback_key(&key, &out) && out.stages == keys[i].made);
    for (int round = 0; round < 50; round++) {
      Inputs in;
      for (unsigned n = 0; n < sizeof in / sizeof(float); n++) ((float *)&in)[n] = (float)(rnd() & 255) / 255;
      // Text's alpha goes from one register to another: nearly always from 0 to 1, where it is the texture's.
      if (text_alpha) in.first[1][3] = 0, in.first[2][3] = 1;
      float first[4], second[4], off = 0;
      run_stages(&key, &in, first), run_stages(&out, &in, second);
      for (int part = 0; part < 4; part++) off += first[part] > second[part] ? first[part] - second[part] : second[part] - first[part];
      if (off > 0.001f) { failures++; printf("FAILED exact key %u: %.3f off\n", i, off); break; }
    }
  }
}

static int test_keys(void) {
  static char wanted_text[64 * 1024], reduced_text[64 * 1024];
  int stood_in = 0, refused = 0, two = 0;
  for (int round = 0; round < 20000; round++) {
    TevKey wanted, reduced, again;
    random_key(&wanted);
    memset(&reduced, 0xaa, sizeof reduced);
    if (!gx_tev_fallback_key(&wanted, &reduced)) {
      refused++;
      CHECK(wanted.depth_mode == 1 || wanted.depth_mode == 2);  // The only reason given.
      continue;
    }
    stood_in++, two += reduced.stages == 2;
    CHECK(wanted.depth_mode == 0 || wanted.depth_mode == 3);
    unsigned maps, coordinates, channels, less_maps, less_coordinates, less_channels;
    gx_tev_reads(&wanted, &maps, &coordinates, &channels);
    gx_tev_reads(&reduced, &less_maps, &less_coordinates, &less_channels);
    // Reads no more than the wanted key, so the wanted key's vertex shader and bindings feed it.
    CHECK(!(less_maps & ~maps) && !(less_coordinates & ~coordinates) && !(less_channels & ~channels));
    CHECK((reduced.stages == 1 || reduced.stages == 2) && reduced.wrap_output == 0 && reduced.bump_alpha == 0);
    // What decides which pixels are written, and how blending is set up, is the wanted key's.
    CHECK(reduced.alpha_test == wanted.alpha_test && reduced.alpha_first == wanted.alpha_first && reduced.alpha_second == wanted.alpha_second
          && reduced.alpha_logic == wanted.alpha_logic && reduced.early_depth == wanted.early_depth && reduced.depth_mode == wanted.depth_mode
          && reduced.constant_alpha == wanted.constant_alpha && reduced.logic_help == wanted.logic_help && reduced.fog_type == wanted.fog_type
          && reduced.no_coordinates == wanted.no_coordinates);
    CHECK(gx_blend_needs_second_output(&reduced) == gx_blend_needs_second_output(&wanted));
    // Each coordinate and map it reads is read as the wanted key reads it, and nothing is said of others.
    CHECK(reduced.projected == (wanted.projected & less_coordinates));
    CHECK(reduced.biased_maps == (wanted.biased_maps & less_maps) && reduced.diagonal_maps == (wanted.diagonal_maps & less_maps));
    for (int i = 0; i < reduced.stages; i++) {
      const TevStage *s = &reduced.stage[i];
      CHECK(!s->indirect && !s->indirect_used && !s->indirect_read && !(reduced.no_coordinates && s->texture_on));
      int texture = s->alpha_in[0] == 4 || s->alpha_in[1] == 4 || s->alpha_in[2] == 4 || s->alpha_in[3] == 4;
      int raster = s->alpha_in[0] == 5 || s->alpha_in[1] == 5 || s->alpha_in[2] == 5 || s->alpha_in[3] == 5;
      for (int n = 0; n < 4; n++) texture |= s->color_in[n] == 8 || s->color_in[n] == 9, raster |= s->color_in[n] == 10 || s->color_in[n] == 11;
      CHECK(texture == s->reads_texture && texture == s->texture_on && raster == s->reads_raster);
      CHECK(!raster || s->raster < 2);
      if (!texture) CHECK(!s->map && !s->coordinate && !s->texture_swap);
      if (!raster) CHECK(!s->raster && !s->raster_swap);
      // Both halves of a texture's place come from one stage of the wanted key.
      int from_one = !texture;
      for (int n = 0; n < wanted.stages; n++) {
        const TevStage *w = &wanted.stage[n];
        from_one |= w->texture_on && w->map == s->map && w->coordinate == s->coordinate && w->texture_swap == s->texture_swap;
      }
      CHECK(from_one);
    }
    // Nothing left of the stages that weren't kept (a key is compared and hashed by its bytes).
    static const TevStage none;
    for (int i = reduced.stages; i < MAX_STAGES; i++) CHECK(!memcmp(&reduced.stage[i], &none, sizeof none));
    static const TevIndirectSource no_source[TEV_INDIRECT_SOURCES];
    CHECK(!memcmp(reduced.indirect_source, no_source, sizeof no_source));
    // A stand-in is its own stand-in: the family is closed.
    CHECK(gx_tev_fallback_key(&reduced, &again) && !memcmp(&again, &reduced, sizeof reduced));
    if (round % 16) continue;
    ShaderText a = {wanted_text, 0, sizeof wanted_text}, b = {reduced_text, 0, sizeof reduced_text};
    gx_tev_write_shader(&wanted, 0, &a);
    gx_tev_write_shader(&reduced, 0, &b);
    char first[512], second[512];
    CHECK(!strcmp(line_with(wanted_text, "discard", first, sizeof first), line_with(reduced_text, "discard", second, sizeof second)));
    CHECK(!strcmp(line_with(wanted_text, "early_fragment_tests", first, sizeof first), line_with(reduced_text, "early_fragment_tests", second, sizeof second)));
    CHECK(!strcmp(line_with(wanted_text, "index = 1", first, sizeof first), line_with(reduced_text, "index = 1", second, sizeof second)));
    CHECK(!strstr(reduced_text, "Stage 2."));
    // Every name the stand-in's text uses is declared in it.
    for (int i = 0; i < 8; i++) {
      char name[16];
      snprintf(name, sizeof name, "(map%d,", i);
      if (strstr(reduced_text, name)) CHECK(less_maps & (1u << i));
      snprintf(name, sizeof name, " uv%d", i);
      if (strstr(reduced_text, name) && !reduced.no_coordinates) CHECK(less_coordinates & (1u << i));
    }
  }
  printf("keys: %d stood in (%d with two stages), %d refused\n", stood_in, two, refused);
  CHECK(stood_in > 10000 && two > 1000 && refused > 500);
  test_exact();
  // By hand: light added to a texture is dropped, not multiplied in; a comparison's inputs are followed.
  TevKey key, out;
  memset(&key, 0, sizeof key);
  key.stages = 1;
  set_stage(&key.stage[0], "f8a2", "7451", 0, 0);
  CHECK(gx_tev_fallback_key(&key, &out) && out.stages == 1);
  CHECK(out.stage[0].color_in[1] == 8 && out.stage[0].color_in[2] == 10 && out.stage[0].color_in[3] == 15 && out.stage[0].alpha_in[3] == 7);
  set_stage(&key.stage[0], "248a", "7547", 0, 0);
  key.stage[0].color_bias = 3;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stage[0].color_in[0] == 15 && out.stage[0].color_in[1] == 8 && out.stage[0].color_in[2] == 10);
  set_stage(&key.stage[0], "fe8f", "7777", 0, 0x0d);
  key.stage[0].color_bias = 3;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stage[0].color_in[3] == 8 && out.stage[0].color_in[1] == 15);  // Not times what it compares.
  set_stage(&key.stage[0], "fec2", "7777", 0, 0x0d);  // Two constants added: the last one.
  CHECK(gx_tev_fallback_key(&key, &out) && out.stage[0].color_in[3] == 2);
  // One map at two places is two textures.
  key.stages = 2;
  set_stage(&key.stage[0], "fff8", "7776", 0, 0), set_stage(&key.stage[1], "fff0", "7774", 0, 0);
  key.stage[1].coordinate = 1;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stages == 2 && out.stage[1].map == 0 && out.stage[1].coordinate == 1 && out.stage[0].coordinate == 0);
  // One read with another swap is two as well: the shape may be in its red.
  key.stage[1].coordinate = 0, key.stage[1].texture_swap = 0;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stages == 2 && out.stage[0].texture_swap == 0xe4 && out.stage[1].texture_on && out.stage[1].texture_swap == 0);
  // The color's vertex color comes first where the alpha has the other one.
  set_stage(&key.stage[0], "fffa", "7777", 0, 0), set_stage(&key.stage[1], "fff0", "7775", 0, 0);
  key.stage[1].raster = 1;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stages == 1 && out.stage[0].raster == 0 && out.stage[0].color_in[3] == 10 && out.stage[0].alpha_in[3] == 6);
  // A third thing in the alpha can't be the register the first stage writes.
  key.stages = 3;
  set_stage(&key.stage[0], "fff8", "7407", 0, 0), set_stage(&key.stage[1], "fff0", "7057", 0, 0), set_stage(&key.stage[2], "fff0", "7017", 0, 0);
  CHECK(gx_tev_fallback_key(&key, &out) && out.stages == 2 && out.stage[1].alpha_in[1] == 1 && out.stage[1].alpha_in[2] == 0);
  // A key of no stages, or more than there are, has none.
  key.stages = 0;
  CHECK(!gx_tev_fallback_key(&key, &out));
  key.stages = MAX_STAGES + 1;
  CHECK(!gx_tev_fallback_key(&key, &out));
  // A coordinate read twice for two maps, and a texture with no coordinates on, which reads as zero.
  key.stages = 1, key.no_coordinates = 1;
  set_stage(&key.stage[0], "f8af", "7457", 0, 0);
  CHECK(gx_tev_fallback_key(&key, &out) && !out.stage[0].texture_on && out.stage[0].color_in[3] == 15 && out.stage[0].alpha_in[3] == 7);
  return failures;
}

// ---- vertex keys ----

// A key as gx_transform_read could leave it: coordinates of every kind, emboss from any other one (chains
// too), channels unlit, lit by any lights or past the game's count, points and lines as quads.
static void random_vertex_key(VertexKey *key) {
  memset(key, 0, sizeof *key);
  key->coordinates_read = (uint8_t)(rnd() & rnd());
  key->channels_read = rnd() & 3;
  key->channels_zero = rnd() % 6 == 0 ? key->channels_read & rnd() : 0;
  unsigned channels = key->channels_read & ~(unsigned)key->channels_zero, made = key->coordinates_read;
  int normals = rnd() % 3 == 0 ? 0 : rnd() % 2 ? 3 : 1, post = rnd() & 1;
  uint8_t emboss[8], source[8];
  for (int i = 0; i < 8; i++) emboss[i] = i && rnd() % 5 == 0, source[i] = i ? rnd() % (unsigned)i : 0;  // From an earlier one, as the chip has it.
  for (int pass = 0; pass < 8; pass++) for (int i = 0; i < 8; i++) if ((made & (1u << i)) && emboss[i]) made |= 1u << source[i];
  key->coordinates_made = (uint8_t)made;
  for (int i = 0; i < 8; i++) {
    CoordinateKey *c = &key->coordinate[i];
    if (!(made & (1u << i)) || rnd() % 12 == 0) continue;
    c->generated = 1;
    if (emboss[i]) { c->emboss = 1, c->emboss_source = source[i], c->emboss_light = normals == 3 ? rnd() & 7 : 0, key->embossed = 1; continue; }
    if (rnd() % 6 == 0) { c->from_color = 1 + (rnd() & 1), channels |= c->from_color; continue; }
    c->source = (uint8_t)(rnd() % 13);
    c->projected = rnd() % 3 == 0, c->keeps_z = rnd() & 1, c->third_varies = c->projected;
    key->post_matrices = (uint8_t)post;
    if (post) c->normalized = rnd() % 3 == 0, c->third_varies |= c->normalized;
  }
  for (int i = 0; i < 8; i++) {
    CoordinateKey *c = &key->coordinate[i];
    if (c->emboss) c->third_varies = key->coordinate[c->emboss_source].third_varies;
    if (c->third_varies && (key->coordinates_read & (1u << i))) key->coordinates_projected |= (uint8_t)(1u << i);
  }
  for (int n = 0; n < 4; n++) {
    ChannelKey *c = n < 2 ? &key->color[n] : &key->alpha[n - 2];
    if (!(channels & (1u << (n & 1)))) continue;
    c->vertex_base = rnd() & 1;
    if (rnd() % 2) continue;
    c->lit = 1, c->vertex_start = rnd() & 1, c->lights = (uint8_t)(rnd() % 3 ? rnd() : 0), c->diffuse = rnd() % 3, c->attenuation = rnd() & 3;
    key->uses_lights = 1;
  }
  key->channels_used = (uint8_t)channels;
  key->expanded = rnd() % 5 == 0;
  key->uses_lights |= key->embossed;
  if (key->uses_lights) key->has_normal = 1, key->normals_present = (uint8_t)normals;
}

static char *vertex_text_of(const VertexKey *key) {
  static char characters[64 * 1024];
  ShaderText text = {characters, 0, sizeof characters};
  gx_transform_write_shader(key, &text);
  return strdup(characters);
}

// The lines of a text that start with this, one after another.
static void lines_from(const char *text, const char *start, char *out, size_t room) {
  size_t used = 0;
  out[0] = 0;
  for (const char *at = text; at && *at; at = strchr(at, '\n'), at += at != 0) {
    const char *end = strchr(at, '\n');
    if (strncmp(at, start, strlen(start)) || !end || used + (size_t)(end - at) + 2 > room) continue;
    used += (size_t)snprintf(out + used, room - used, "%.*s\n", (int)(end - at), at);
  }
}

static int lights_in(const VertexKey *key) { return key->color[0].lights | key->color[1].lights | key->alpha[0].lights | key->alpha[1].lights; }

static int test_vertex_keys(void) {
  static const CoordinateKey no_coordinate;
  static const ChannelKey no_channel;
  int stood_in = 0, lit = 0, embossed = 0, same = 0;
  for (int round = 0; round < 20000; round++) {
    VertexKey wanted, out, again;
    random_vertex_key(&wanted);
    memset(&out, 0xaa, sizeof out);
    CHECK(gx_transform_fallback_key(&wanted, &out));
    stood_in++, lit += wanted.uses_lights, embossed += wanted.embossed, same += !memcmp(&wanted, &out, sizeof out);
    // The fragment shader's side: every output it was written for, each in its shape.
    CHECK(out.coordinates_read == wanted.coordinates_read && out.coordinates_projected == wanted.coordinates_projected);
    CHECK(out.channels_read == wanted.channels_read && out.channels_zero == wanted.channels_zero);
    CHECK(out.expanded == wanted.expanded);
    CHECK(out.coordinates_made == (wanted.embossed ? wanted.coordinates_made : out.coordinates_read));
    int ambient = out.color[0].lit | out.color[1].lit | out.alpha[0].lit | out.alpha[1].lit;
    // An emboss coordinate needs a light and the normals, which are sent for the wanted key too.
    int normals = ambient || wanted.embossed;
    CHECK(out.embossed == wanted.embossed && out.uses_lights == normals && out.has_normal == normals && out.normals_present == (normals ? wanted.normals_present : 0));
    // Blocks filled for the wanted key alone (gx_transform_apply).
    CHECK(!out.post_matrices || wanted.post_matrices);
    CHECK(!(out.channels_used & ~wanted.channels_used) && !((out.channels_read & ~out.channels_zero) & ~out.channels_used));
    for (int i = 0; i < 8; i++) {
      const CoordinateKey *c = &out.coordinate[i];
      if (!(out.coordinates_made & (1u << i))) CHECK(!memcmp(c, &no_coordinate, sizeof *c));
      else CHECK(!memcmp(c, &wanted.coordinate[i], sizeof *c));
      if (c->from_color) CHECK(out.channels_used & c->from_color);
      if (c->generated && !c->from_color) CHECK(out.post_matrices == wanted.post_matrices);
    }
    for (int n = 0; n < 4; n++) {
      const ChannelKey *c = n < 2 ? &out.color[n] : &out.alpha[n - 2], *from = n < 2 ? &wanted.color[n] : &wanted.alpha[n - 2];
      ChannelKey base = no_channel;
      if (out.channels_used & (1u << (n & 1))) base.vertex_base = from->vertex_base;
      // Ambient light alone is kept, as it can be a shadow's black.
      if (from->lit && !from->lights && (out.channels_used & (1u << (n & 1)))) base.lit = 1, base.vertex_start = from->vertex_start;
      CHECK(!memcmp(c, &base, sizeof base));
    }
    CHECK(gx_transform_fallback_key(&out, &again) && !memcmp(&again, &out, sizeof out));
    if (!wanted.uses_lights && wanted.coordinates_made == wanted.coordinates_read) CHECK(!memcmp(&wanted, &out, sizeof out));
    if (round % 16) continue;
    char *first = vertex_text_of(&wanted), *second = vertex_text_of(&out);
    static char some[8192], others[8192];
    static const char *const kept[] = {"GX_VARYING(", "  int matrix = ", "  vec4 object", "  vec4 view", "  vec4 clip", "  if (clip", "  gl_Position", "  uint corner"};
    for (unsigned i = 0; i < sizeof kept / sizeof *kept; i++) {
      lines_from(first, kept[i], some, sizeof some), lines_from(second, kept[i], others, sizeof others);
      CHECK(!strcmp(some, others));
      if (i && i < 7) CHECK(some[0]);
    }
    CHECK(!strstr(second, "light +="));
    if (!normals) CHECK(!strstr(second, "NormalMatrices") && !strstr(second, "cached_normal.") && !strstr(second, "light"));
    CHECK(!strstr(second, "NormalMatrices") || strstr(first, "NormalMatrices"));
    CHECK(!strstr(second, "= unit(turned_normal(cached_normal") || strstr(first, "= unit(turned_normal(cached_normal"));
    if (!lights_in(&wanted) && !wanted.embossed && wanted.coordinates_made == wanted.coordinates_read) CHECK(!strcmp(first, second));
    // Every input declared is the wanted shader's, at the same place, and every coordinate is made the same way.
    for (const char *at = second; (at = strstr(at, "layout(location=")); at++) {
      char line[256];
      snprintf(line, sizeof line, "%.*s", (int)strcspn(at, "\n"), at);
      CHECK(strstr(first, line));
    }
    lines_from(first, "    made", some, sizeof some), lines_from(second, "    made", others, sizeof others);
    if (wanted.embossed) CHECK(!strcmp(some, others));
    CHECK(!strstr(second, "PostMatrices") || strstr(first, "PostMatrices"));
    // Every input it reads is one the wanted key's shader could have asked for: each is at its own place in
    // the one vertex layout, so its declarations are the usual ones.
    for (int i = 0; i < 8; i++) {
      char use[16], declared[64];
      snprintf(use, sizeof use, "= vec4(a_uv%d,", i), snprintf(declared, sizeof declared, "layout(location=%d) in vec2 a_uv%d;", ATTRIBUTE_UV + i, i);
      if (strstr(second, use)) CHECK(strstr(second, declared));
    }
    for (int i = 0; i < 2; i++) {
      char use[16], declared[64];
      snprintf(use, sizeof use, "= a_color%d", i), snprintf(declared, sizeof declared, " in vec4 a_color%d;", i);
      CHECK(!strstr(second, use) == !strstr(second, declared));
    }
    free(first), free(second);
  }
  printf("vertex keys: %d stood in (%d lit, %d embossed, %d their own)\n", stood_in, lit, embossed, same);
  CHECK(stood_in > 15000 && lit > 5000 && embossed > 2000 && same > 1000);
  // By hand: a lit channel gives its base, and emboss coordinates stay with all they start from.
  VertexKey key, out;
  memset(&key, 0, sizeof key);
  key.coordinates_read = 2, key.coordinates_made = 11, key.coordinates_projected = 2, key.channels_read = key.channels_used = 1;
  key.has_normal = key.embossed = key.uses_lights = key.post_matrices = 1, key.normals_present = 3;
  key.color[0] = (ChannelKey){.vertex_base = 1, .lit = 1, .vertex_start = 1, .lights = 7, .diffuse = 2, .attenuation = 3};
  key.alpha[0] = (ChannelKey){.lit = 1, .lights = 1};
  key.coordinate[0] = (CoordinateKey){.generated = 1, .source = 6, .projected = 1, .third_varies = 1};
  key.coordinate[3] = (CoordinateKey){.generated = 1, .emboss = 1, .emboss_source = 0, .emboss_light = 2, .third_varies = 1};
  key.coordinate[1] = (CoordinateKey){.generated = 1, .emboss = 1, .emboss_source = 3, .third_varies = 1};
  CHECK(gx_transform_fallback_key(&key, &out));
  CHECK(!memcmp(out.coordinate, key.coordinate, sizeof key.coordinate) && out.coordinates_made == 11 && out.post_matrices && out.embossed && out.uses_lights && out.normals_present == 3);
  CHECK(out.color[0].vertex_base && !out.color[0].lit && !out.alpha[0].lit && !out.alpha[0].vertex_base);
  // One made of a color, whose channel nothing else reads.
  key.coordinate[0] = (CoordinateKey){.generated = 1, .from_color = 2}, key.channels_used = 3, key.post_matrices = 0;
  key.color[1].vertex_base = 1;
  CHECK(gx_transform_fallback_key(&key, &out) && out.channels_used == 3 && out.color[1].vertex_base && !out.post_matrices);
  // That one alone, in a key that asks for a block nothing reads any more.
  key.coordinates_read = key.coordinates_made = key.post_matrices = 1, key.embossed = 0;
  CHECK(gx_transform_fallback_key(&key, &out) && out.channels_used == 3 && !out.post_matrices && !out.uses_lights);
  return failures;
}

// ---- a backend that has only the texts it was given, as a console's pack ----
enum { MOST = 64 };
static char *have[MOST], *asked[MOST];
static int have_count, asked_count, asked_ok[MOST];
static unsigned linked_fragment[MOST], linked_vertex[MOST], used;
static int link_count;

static GxStage stage_compile(int kind, const char *text) {
  (void)kind;
  for (int i = 0; i < asked_count; i++) if (!strcmp(asked[i], text)) return (GxStage)(i + 1);
  asked[asked_count] = strdup(text);
  asked_ok[asked_count] = 0;
  for (int i = 0; i < have_count; i++) asked_ok[asked_count] |= !strcmp(have[i], text);
  return (GxStage)++asked_count;
}
static GxShader shader_link(GxStage vertex, GxStage fragment) { linked_vertex[link_count] = vertex, linked_fragment[link_count] = fragment; return (GxShader)++link_count; }
static int stage_ok(GxStage stage) { return stage && (int)stage <= asked_count && asked_ok[stage - 1]; }
static void shader_use(GxShader shader) { used = shader; }
static const GxBackend pack_backend = {.stage_compile = stage_compile, .shader_link = shader_link, .stage_ok = stage_ok, .shader_use = shader_use};
const GxBackend *gx_backend = &pack_backend;
extern unsigned gx_shader_fallbacks, gx_shader_fallbacks_none, gx_shader_vertex_fallbacks, gx_shader_vertex_fallbacks_none;

static char *text_of(const TevKey *key) {
  static char characters[64 * 1024];
  ShaderText text = {characters, 0, sizeof characters};
  gx_tev_write_shader(key, 0, &text);
  return strdup(characters);
}

static int test_flow(int fallback) {
  TevKey two_stage, reduced, lonely;
  VertexKey vertex;
  memset(&vertex, 0, sizeof vertex);
  memset(&two_stage, 0, sizeof two_stage);
  two_stage.stages = 2;
  two_stage.alpha_test = 1, two_stage.alpha_first = 4, two_stage.alpha_second = 7;
  two_stage.stage[0].texture_on = two_stage.stage[0].reads_texture = 1;
  two_stage.stage[0].color_in[3] = 8, two_stage.stage[0].alpha_in[3] = 4;
  two_stage.stage[1].reads_raster = 1, two_stage.stage[1].color_in[1] = 0, two_stage.stage[1].color_in[2] = 10;
  CHECK(gx_tev_fallback_key(&two_stage, &reduced));
  memset(&lonely, 0, sizeof lonely);  // Takes depth from its texture: no stand-in.
  lonely.stages = 1, lonely.depth_mode = 2, lonely.stage[0].reads_texture = lonely.stage[0].texture_on = 1;
  have[have_count++] = vertex_text_of(&vertex);
  have[have_count++] = text_of(&reduced);  // The pack has the stand-in, not the wanted shader.

  gx_shader_use(&two_stage, &vertex);
  unsigned fragment = linked_fragment[used - 1];
  if (fallback) {
    CHECK(fragment && stage_ok(fragment) && !strcmp(asked[fragment - 1], have[1]));
    CHECK(gx_shader_fallbacks == 1 && gx_shader_fallbacks_none == 0);
  } else {
    // As before the word: the stage that isn't there, whose draws the backend leaves out.
    CHECK(fragment && !stage_ok(fragment) && gx_shader_fallbacks == 0);
  }
  int asked_before = asked_count;
  gx_shader_use(&lonely, &vertex);
  gx_shader_use(&two_stage, &vertex);  // Kept by its own key: nothing asked of the backend again.
  CHECK(linked_fragment[used - 1] == fragment);
  gx_shader_use(&lonely, &vertex);
  CHECK(linked_fragment[used - 1] && !stage_ok(linked_fragment[used - 1]));  // Kept, as a stage that isn't there.
  CHECK(asked_count == asked_before + 1);
  CHECK(gx_shader_fallbacks == (unsigned)fallback && gx_shader_fallbacks_none == (unsigned)fallback);
  // A key whose stand-in the pack doesn't have either: left out, and counted so.
  TevKey other_test = two_stage, other_reduced;
  other_test.alpha_first = 1;
  CHECK(gx_tev_fallback_key(&other_test, &other_reduced) && memcmp(&other_reduced, &reduced, sizeof reduced));
  gx_shader_use(&other_test, &vertex);
  CHECK(!stage_ok(linked_fragment[used - 1]));
  CHECK(gx_shader_fallbacks == (unsigned)fallback && gx_shader_fallbacks_none == 2u * (unsigned)fallback);
  // A key the pack has is never touched.
  gx_shader_use(&reduced, &vertex);
  CHECK(stage_ok(linked_fragment[used - 1]) && gx_shader_fallbacks == (unsigned)fallback);
  return failures;
}

// WII_RECOMP_SHADER_WITHHOLD=1: every fragment text counts as missing though the backend has it.
static int test_withhold(int fallback) {
  TevKey two_stage, reduced;
  VertexKey vertex;
  memset(&vertex, 0, sizeof vertex);
  memset(&two_stage, 0, sizeof two_stage);
  two_stage.stages = 2;
  two_stage.stage[0].texture_on = two_stage.stage[0].reads_texture = 1;
  two_stage.stage[0].color_in[3] = 8;
  two_stage.stage[1].reads_raster = 1, two_stage.stage[1].color_in[2] = 10;
  CHECK(gx_tev_fallback_key(&two_stage, &reduced));
  have[have_count++] = vertex_text_of(&vertex);
  have[have_count++] = text_of(&reduced);
  have[have_count++] = text_of(&two_stage);
  gx_shader_use(&two_stage, &vertex);
  unsigned fragment = linked_fragment[used - 1];
  if (fallback) {
    // The stand-in itself is never withheld.
    CHECK(fragment && stage_ok(fragment) && !strcmp(asked[fragment - 1], have[1]) && gx_shader_fallbacks == 1);
  } else {
    CHECK(fragment == 0 && gx_shader_fallbacks == 0 && gx_shader_fallbacks_none == 1);
    for (int i = 0; i < asked_count; i++) CHECK(strcmp(asked[i], have[1]));  // Never even asked for.
  }
  return failures;
}

// A made-up lit vertex key, and a fragment key that reads what it writes.
static void lit_pair(VertexKey *vertex, TevKey *fragment) {
  memset(vertex, 0, sizeof *vertex);
  vertex->coordinates_read = vertex->coordinates_made = 1, vertex->channels_read = vertex->channels_used = 1;
  vertex->uses_lights = vertex->has_normal = vertex->normals_present = 1;
  vertex->color[0] = (ChannelKey){.lit = 1, .lights = 7, .diffuse = 2, .attenuation = 3};
  vertex->coordinate[0] = (CoordinateKey){.generated = 1, .source = 5};
  memset(fragment, 0, sizeof *fragment);
  fragment->stages = 2;
  fragment->stage[0].texture_on = fragment->stage[0].reads_texture = 1, fragment->stage[0].color_in[3] = 8;
  fragment->stage[1].reads_raster = 1, fragment->stage[1].color_in[2] = 10;
}

static int test_vertex_flow(int fallback) {
  VertexKey lit, plain, circle, other;
  TevKey fragment, one_stage;
  lit_pair(&lit, &fragment);
  CHECK(gx_transform_fallback_key(&lit, &plain) && memcmp(&lit, &plain, sizeof lit) && gx_tev_fallback_key(&fragment, &one_stage));
  have[have_count++] = vertex_text_of(&plain);  // The pack has the vertex stand-in and both fragments.
  have[have_count++] = text_of(&fragment);
  // Only the vertex shader is missing.
  gx_shader_use(&fragment, &lit);
  CHECK(!strcmp(asked[linked_fragment[used - 1] - 1], have[1]) && stage_ok(linked_fragment[used - 1]));
  if (fallback) CHECK(stage_ok(linked_vertex[used - 1]) && !strcmp(asked[linked_vertex[used - 1] - 1], have[0]));
  else CHECK(linked_vertex[used - 1] && !stage_ok(linked_vertex[used - 1]));
  CHECK(gx_shader_vertex_fallbacks == (unsigned)fallback && !gx_shader_vertex_fallbacks_none && !gx_shader_fallbacks && !gx_shader_fallbacks_none);
  if (!fallback) CHECK(asked_count == 2);  // The stand-in isn't even asked for.
  // Only the fragment shader is missing.
  TevKey missing = fragment, missing_stand_in;
  missing.stage[1].color_in[0] = 2;
  have[have_count++] = text_of(&one_stage);
  CHECK(gx_tev_fallback_key(&missing, &missing_stand_in) && !memcmp(&missing_stand_in, &one_stage, sizeof one_stage));
  gx_shader_use(&missing, &plain);
  CHECK(stage_ok(linked_vertex[used - 1]) && !stage_ok(linked_fragment[used - 1]) == !fallback);
  CHECK(gx_shader_fallbacks == (unsigned)fallback && gx_shader_vertex_fallbacks == (unsigned)fallback);
  // Both missing: both stood in for, neither asked for again.
  int asked_before = asked_count;
  gx_shader_use(&missing, &lit);
  CHECK(!stage_ok(linked_vertex[used - 1]) == !fallback && !stage_ok(linked_fragment[used - 1]) == !fallback);
  CHECK(asked_count == asked_before && gx_shader_vertex_fallbacks == (unsigned)fallback);
  // A key whose stand-in is missing too, one that is its own stand-in, and one that has none.
  other = lit, other.expanded = 1;
  gx_shader_use(&fragment, &other);
  CHECK(!stage_ok(linked_vertex[used - 1]) && gx_shader_vertex_fallbacks_none == (unsigned)fallback);
  other = plain, other.expanded = 1;
  gx_shader_use(&fragment, &other);
  CHECK(!stage_ok(linked_vertex[used - 1]) && gx_shader_vertex_fallbacks_none == 2u * (unsigned)fallback);
  circle = lit, circle.embossed = 1, circle.coordinate[0].emboss = 1;
  gx_shader_use(&fragment, &circle);
  CHECK(!stage_ok(linked_vertex[used - 1]) && gx_shader_vertex_fallbacks_none == 3u * (unsigned)fallback);
  CHECK(gx_shader_vertex_fallbacks == (unsigned)fallback && gx_shader_fallbacks == (unsigned)fallback && !gx_shader_fallbacks_none);
  return failures;
}

// WII_RECOMP_SHADER_WITHHOLD_VERTEX=1: every vertex text counts as missing, and no fragment text.
static int test_vertex_withhold(int fallback) {
  VertexKey lit, plain;
  TevKey fragment;
  lit_pair(&lit, &fragment);
  CHECK(gx_transform_fallback_key(&lit, &plain));
  have[have_count++] = vertex_text_of(&lit);
  have[have_count++] = vertex_text_of(&plain);
  have[have_count++] = text_of(&fragment);
  gx_shader_use(&fragment, &lit);
  CHECK(stage_ok(linked_fragment[used - 1]) && !strcmp(asked[linked_fragment[used - 1] - 1], have[2]) && !gx_shader_fallbacks);
  if (fallback) CHECK(!strcmp(asked[linked_vertex[used - 1] - 1], have[1]) && gx_shader_vertex_fallbacks == 1);
  else CHECK(linked_vertex[used - 1] == 0 && gx_shader_vertex_fallbacks == 0 && gx_shader_vertex_fallbacks_none == 1);
  return failures;
}

// Stand-in texts of random keys, for a GLSL compiler to check (the test's own, where there is one).
static void dump(const char *folder) {
  static char characters[64 * 1024];
  int written = 0;
  while (written < 60) {
    TevKey wanted, reduced;
    random_key(&wanted);
    if (!gx_tev_fallback_key(&wanted, &reduced)) continue;
    ShaderText text = {characters, 0, sizeof characters};
    gx_tev_write_shader(&reduced, written % 7 == 0, &text);
    char path[4096];
    snprintf(path, sizeof path, "%s/%d.frag", folder, written++);
    FILE *out = fopen(path, "wb");
    fputs(characters, out);
    fclose(out);
  }
  for (written = 0; written < 80;) {
    VertexKey wanted, reduced;
    random_vertex_key(&wanted);
    if (!gx_transform_fallback_key(&wanted, &reduced) || !memcmp(&wanted, &reduced, sizeof wanted)) continue;
    char path[4096], *text = vertex_text_of(&reduced);
    snprintf(path, sizeof path, "%s/%d.vert", folder, written++);
    FILE *out = fopen(path, "wb");
    fputs(text, out);
    fclose(out);
    free(text);
  }
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "keys")) test_keys();
  else if (argc > 2 && !strcmp(argv[1], "flow")) test_flow(atoi(argv[2]));
  else if (argc > 2 && !strcmp(argv[1], "dump")) dump(argv[2]);
  else if (argc > 2 && !strcmp(argv[1], "withhold")) test_withhold(atoi(argv[2]));
  else if (argc > 1 && !strcmp(argv[1], "vertex_keys")) test_vertex_keys();
  else if (argc > 2 && !strcmp(argv[1], "vertex_flow")) test_vertex_flow(atoi(argv[2]));
  else if (argc > 2 && !strcmp(argv[1], "vertex_withhold")) test_vertex_withhold(atoi(argv[2]));
  else return 2;
  printf(failures ? "FAILED\n" : "ok\n");
  return failures != 0;
}
