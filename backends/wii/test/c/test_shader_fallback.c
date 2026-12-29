// gx_tev_fallback_key and gx_shader.c's use of it (WII_RECOMP_SHADER_FALLBACK, WII_RECOMP_SHADER_WITHHOLD):
// a fragment shader the backend doesn't have is stood in for by a one-stage one that reads no more than
// the wanted one and keeps what decides which pixels are written. Made-up keys and a made-up backend.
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
  for (int i = 0; i < 8; i++) emboss[i] = rnd() % 5 == 0, source[i] = rnd() & 7;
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
    c->lit = 1, c->vertex_start = rnd() & 1, c->lights = (uint8_t)rnd(), c->diffuse = rnd() % 3, c->attenuation = rnd() & 3;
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

static int test_vertex_keys(void) {
  static const CoordinateKey no_coordinate;
  static const ChannelKey no_channel;
  int stood_in = 0, refused = 0, lit = 0, embossed = 0, same = 0;
  for (int round = 0; round < 20000; round++) {
    VertexKey wanted, out, again;
    random_vertex_key(&wanted);
    memset(&out, 0xaa, sizeof out);
    if (!gx_transform_fallback_key(&wanted, &out)) {
      // Refused only for emboss coordinates that never reach one made another way.
      int circle = 0;
      for (int i = 0; i < 8; i++) {
        int from = i;
        for (int steps = 0; steps < 9 && wanted.coordinate[from].emboss; steps++) from = wanted.coordinate[from].emboss_source;
        circle |= (wanted.coordinates_read & (1u << i)) && wanted.coordinate[from].emboss;
      }
      CHECK(circle);
      refused++;
      continue;
    }
    stood_in++, lit += wanted.uses_lights, embossed += wanted.embossed, same += !memcmp(&wanted, &out, sizeof out);
    // The fragment shader's side: every output it was written for, each in its shape.
    CHECK(out.coordinates_read == wanted.coordinates_read && out.coordinates_projected == wanted.coordinates_projected);
    CHECK(out.channels_read == wanted.channels_read && out.channels_zero == wanted.channels_zero);
    CHECK(out.expanded == wanted.expanded);
    CHECK(out.coordinates_made == out.coordinates_read);
    CHECK(!out.uses_lights && !out.embossed && !out.has_normal && !out.normals_present);
    // Blocks filled for the wanted key alone (gx_transform_apply).
    CHECK(!out.post_matrices || wanted.post_matrices);
    CHECK(!(out.channels_used & ~wanted.channels_used) && !((out.channels_read & ~out.channels_zero) & ~out.channels_used));
    for (int i = 0; i < 8; i++) {
      const CoordinateKey *c = &out.coordinate[i];
      CHECK(!c->emboss);
      if (!(wanted.coordinates_read & (1u << i))) CHECK(!memcmp(c, &no_coordinate, sizeof *c));
      else if (!wanted.coordinate[i].emboss) CHECK(!memcmp(c, &wanted.coordinate[i], sizeof *c));
      if (c->from_color) CHECK(out.channels_used & c->from_color);
      if (c->generated && !c->from_color) CHECK(out.post_matrices == wanted.post_matrices);
    }
    for (int n = 0; n < 4; n++) {
      const ChannelKey *c = n < 2 ? &out.color[n] : &out.alpha[n - 2], *from = n < 2 ? &wanted.color[n] : &wanted.alpha[n - 2];
      ChannelKey base = no_channel;
      if (out.channels_used & (1u << (n & 1))) base.vertex_base = from->vertex_base;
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
    CHECK(!strstr(second, "Lights") && !strstr(second, "NormalMatrices") && !strstr(second, "cached_normal.") && !strstr(second, "light"));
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
      snprintf(use, sizeof use, "= a_color%d.", i), snprintf(declared, sizeof declared, " in vec4 a_color%d;", i);
      CHECK(!strstr(second, use) == !strstr(second, declared));
    }
    free(first), free(second);
  }
  printf("vertex keys: %d stood in (%d lit, %d embossed, %d their own), %d refused\n", stood_in, lit, embossed, same, refused);
  CHECK(stood_in > 15000 && lit > 5000 && embossed > 2000 && same > 1000 && refused > 100);
  // By hand: a lit channel gives its base, an emboss coordinate its start's, through two of them.
  VertexKey key, out;
  memset(&key, 0, sizeof key);
  key.coordinates_read = 2, key.coordinates_made = 13 | 2, key.coordinates_projected = 2, key.channels_read = key.channels_used = 1;
  key.has_normal = key.embossed = key.uses_lights = key.post_matrices = 1, key.normals_present = 3;
  key.color[0] = (ChannelKey){.vertex_base = 1, .lit = 1, .vertex_start = 1, .lights = 7, .diffuse = 2, .attenuation = 3};
  key.alpha[0] = (ChannelKey){.lit = 1};
  key.coordinate[0] = (CoordinateKey){.generated = 1, .source = 6, .projected = 1, .third_varies = 1};
  key.coordinate[1] = (CoordinateKey){.generated = 1, .emboss = 1, .emboss_source = 3, .third_varies = 1};
  key.coordinate[3] = (CoordinateKey){.generated = 1, .emboss = 1, .emboss_source = 0, .emboss_light = 2, .third_varies = 1};
  CHECK(gx_transform_fallback_key(&key, &out));
  CHECK(out.coordinate[1].source == 6 && out.coordinate[1].projected && !out.coordinate[0].generated && !out.coordinate[3].generated);
  CHECK(out.color[0].vertex_base && !out.color[0].lit && !out.alpha[0].vertex_base && out.post_matrices && out.coordinates_made == 2);
  key.coordinate[3].emboss_source = 1;  // From each other.
  CHECK(!gx_transform_fallback_key(&key, &out));
  // An emboss coordinate from one made of a color, whose channel nothing else reads.
  key.coordinate[3].emboss_source = 0, key.coordinate[0] = (CoordinateKey){.generated = 1, .from_color = 2}, key.channels_used = 3;
  key.color[1].vertex_base = 1;
  CHECK(gx_transform_fallback_key(&key, &out) && out.channels_used == 3 && out.color[1].vertex_base && !out.post_matrices);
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
  memset(&lonely, 0, sizeof lonely);  // Reads no texture and no colour: no stand-in.
  lonely.stages = 1, lonely.stage[0].color_in[3] = 14, lonely.stage[0].konst_color = 3;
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
