// gx_tev_fallback_key and gx_shader.c's use of it (WII_RECOMP_SHADER_FALLBACK, WII_RECOMP_SHADER_WITHHOLD):
// a fragment shader the backend doesn't have is stood in for by a one-stage one that reads no more than
// the wanted one and keeps what decides which pixels are written. Made-up keys and a made-up backend.
//   test_shader_fallback keys | flow <fallback 0|1> | withhold <fallback 0|1>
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
void gx_transform_write_shader(const VertexKey *key, ShaderText *text) { (void)key; gx_text_add(text, "vertex\n"); }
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

static int test_keys(void) {
  static char wanted_text[64 * 1024], reduced_text[64 * 1024];
  int stood_in = 0, refused = 0;
  for (int round = 0; round < 20000; round++) {
    TevKey wanted, reduced, again;
    random_key(&wanted);
    memset(&reduced, 0xaa, sizeof reduced);
    if (!gx_tev_fallback_key(&wanted, &reduced)) {
      refused++;
      unsigned maps, coordinates, channels;
      gx_tev_reads(&wanted, &maps, &coordinates, &channels);
      int plain_texture = 0;
      for (int i = 0; i < wanted.stages; i++) plain_texture |= wanted.stage[i].texture_on && !wanted.no_coordinates;
      // Refused only for the two reasons given.
      CHECK((!plain_texture && !channels) || wanted.depth_mode == 1 || wanted.depth_mode == 2);
      continue;
    }
    stood_in++;
    unsigned maps, coordinates, channels, less_maps, less_coordinates, less_channels;
    gx_tev_reads(&wanted, &maps, &coordinates, &channels);
    gx_tev_reads(&reduced, &less_maps, &less_coordinates, &less_channels);
    // Reads no more than the wanted key, so the wanted key's vertex shader and bindings feed it.
    CHECK(!(less_maps & ~maps) && !(less_coordinates & ~coordinates) && !(less_channels & ~channels));
    CHECK(less_maps || less_channels);
    CHECK(reduced.stages == 1 && reduced.wrap_output == 0 && reduced.bump_alpha == 0);
    CHECK(!(reduced.no_coordinates && reduced.stage[0].texture_on));
    CHECK(!reduced.stage[0].indirect && !reduced.stage[0].indirect_used && !reduced.stage[0].indirect_read);
    // What decides which pixels are written, and how blending is set up, is the wanted key's.
    CHECK(reduced.alpha_test == wanted.alpha_test && reduced.alpha_first == wanted.alpha_first && reduced.alpha_second == wanted.alpha_second
          && reduced.alpha_logic == wanted.alpha_logic && reduced.early_depth == wanted.early_depth && reduced.depth_mode == wanted.depth_mode
          && reduced.constant_alpha == wanted.constant_alpha && reduced.logic_help == wanted.logic_help && reduced.fog_type == wanted.fog_type
          && reduced.no_coordinates == wanted.no_coordinates);
    CHECK(gx_blend_needs_second_output(&reduced) == gx_blend_needs_second_output(&wanted));
    CHECK(!(reduced.projected & ~wanted.projected));
    // Nothing left of the stages that weren't kept (a key is compared and hashed by its bytes).
    static const TevStage none;
    for (int i = 1; i < MAX_STAGES; i++) CHECK(!memcmp(&reduced.stage[i], &none, sizeof none));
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
    CHECK(!strstr(reduced_text, "Stage 1."));
    // Every name the stand-in's text uses is declared in it.
    for (int i = 0; i < 8; i++) {
      char name[16];
      snprintf(name, sizeof name, "(map%d,", i);
      if (strstr(reduced_text, name)) CHECK(less_maps & (1u << i));
      snprintf(name, sizeof name, " uv%d", i);
      if (strstr(reduced_text, name) && !reduced.no_coordinates) CHECK(less_coordinates & (1u << i));
    }
  }
  printf("keys: %d stood in, %d refused\n", stood_in, refused);
  CHECK(stood_in > 10000 && refused > 500);
  // By hand: texture x colour, texture only, colour only.
  TevKey key, out;
  memset(&key, 0, sizeof key);
  key.stages = 2;
  key.stage[1].texture_on = key.stage[1].reads_texture = 1, key.stage[1].map = 3, key.stage[1].coordinate = 2;
  key.stage[0].reads_raster = 1, key.stage[0].raster = 1;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stage[0].map == 3 && out.stage[0].coordinate == 2 && out.stage[0].raster == 1);
  CHECK(out.stage[0].color_in[0] == 15 && out.stage[0].color_in[1] == 8 && out.stage[0].color_in[2] == 10 && out.stage[0].color_in[3] == 15);
  CHECK(out.stage[0].alpha_in[0] == 7 && out.stage[0].alpha_in[1] == 4 && out.stage[0].alpha_in[2] == 5 && out.stage[0].alpha_in[3] == 7);
  CHECK(out.stage[0].texture_swap == 0xe4 && out.stage[0].raster_swap == 0xe4 && out.stage[0].color_clamp && out.stage[0].alpha_clamp);
  key.stage[0].reads_raster = 0;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stage[0].color_in[3] == 8 && out.stage[0].alpha_in[3] == 4 && !out.stage[0].reads_raster && out.stage[0].color_in[1] == 15);
  key.stage[1].texture_on = 0, key.stage[0].reads_raster = 1;
  CHECK(gx_tev_fallback_key(&key, &out) && out.stage[0].color_in[3] == 10 && out.stage[0].alpha_in[3] == 5 && !out.stage[0].texture_on);
  key.stage[0].reads_raster = 0;
  CHECK(!gx_tev_fallback_key(&key, &out));
  key.stage[0].reads_raster = 1, key.depth_mode = 2;
  CHECK(!gx_tev_fallback_key(&key, &out));
  key.depth_mode = 3;
  CHECK(gx_tev_fallback_key(&key, &out));
  return failures;
}

// ---- a backend that has only the texts it was given, as a console's pack ----
enum { MOST = 64 };
static char *have[MOST], *asked[MOST];
static int have_count, asked_count, asked_ok[MOST];
static unsigned linked_fragment[MOST], used;
static int link_count;

static GxStage stage_compile(int kind, const char *text) {
  (void)kind;
  for (int i = 0; i < asked_count; i++) if (!strcmp(asked[i], text)) return (GxStage)(i + 1);
  asked[asked_count] = strdup(text);
  asked_ok[asked_count] = 0;
  for (int i = 0; i < have_count; i++) asked_ok[asked_count] |= !strcmp(have[i], text);
  return (GxStage)++asked_count;
}
static GxShader shader_link(GxStage vertex, GxStage fragment) { (void)vertex; linked_fragment[link_count] = fragment; return (GxShader)++link_count; }
static int stage_ok(GxStage stage) { return stage && (int)stage <= asked_count && asked_ok[stage - 1]; }
static void shader_use(GxShader shader) { used = shader; }
static const GxBackend pack_backend = {.stage_compile = stage_compile, .shader_link = shader_link, .stage_ok = stage_ok, .shader_use = shader_use};
const GxBackend *gx_backend = &pack_backend;
extern unsigned gx_shader_fallbacks, gx_shader_fallbacks_none;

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
  memset(&lonely, 0, sizeof lonely);  // Reads no texture and no colour: no stand-in.
  lonely.stages = 1, lonely.stage[0].color_in[3] = 14, lonely.stage[0].konst_color = 3;
  have[have_count++] = "vertex\n";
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
  CHECK(!stage_ok(linked_fragment[used - 1]));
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
  have[have_count++] = "vertex\n";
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
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "keys")) test_keys();
  else if (argc > 2 && !strcmp(argv[1], "flow")) test_flow(atoi(argv[2]));
  else if (argc > 2 && !strcmp(argv[1], "dump")) dump(argv[2]);
  else if (argc > 2 && !strcmp(argv[1], "withhold")) test_withhold(atoi(argv[2]));
  else return 2;
  printf(failures ? "FAILED\n" : "ok\n");
  return failures != 0;
}
