// The ubershader's side of the processor (gx_uber.c, gx_shader.c's WII_RECOMP_UBERSHADER): the block a key
// is packed into, which keys it can draw, and the order a program's stages are chosen in. Made-up keys
// and a made-up backend that has only the texts it was given, as a console's pack.
//   test_ubershader pack | flow <fallback 0|1> | off | no_uber | prepare | withhold <vertex 0|1> | dump <folder>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"
#include "gx_uber.h"
#include "uber_keys.h"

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
float gx_expand_size[2];
int gx_expanding, gx_vertex_format;
unsigned gx_xf_written[XF_PARTS];
int gx_vertex_normals(int format) { (void)format; return 0; }
double glfwGetTime(void) { return 0; }

static int failures;
#define CHECK(what) do { if (!(what)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #what); } } while (0)

// ---- the block, read back as research/kirby-exp/uber-design.md lays it out ----

static uint8_t bits(uint32_t word, int shift, int count) { return (uint8_t)((word >> shift) & ((1u << count) - 1)); }

static void unpack(const GxUberBlock *b, TevKey *t, VertexKey *v) {
  memset(t, 0, sizeof *t);
  memset(v, 0, sizeof *v);
  uint32_t x = b->tev[0], y = b->tev[1];
  t->stages = bits(x, 0, 5), t->alpha_test = bits(x, 5, 1), t->alpha_first = bits(x, 6, 3), t->alpha_second = bits(x, 9, 3);
  t->alpha_logic = bits(x, 12, 2), t->constant_alpha = bits(x, 14, 1), t->wrap_output = bits(x, 15, 1), t->no_coordinates = bits(x, 16, 1);
  t->bump_alpha = bits(x, 17, 1), t->fog_type = bits(x, 18, 3), t->fog_orthographic = bits(x, 21, 1), t->fog_range = bits(x, 22, 1);
  t->fog_none = bits(x, 23, 1), t->logic_help = bits(x, 24, 2);
  t->projected = bits(y, 0, 8), t->biased_maps = bits(y, 8, 8), t->diagonal_maps = bits(y, 16, 8);
  for (int i = 0; i < TEV_INDIRECT_SOURCES; i++) {
    t->indirect_source[i] = (TevIndirectSource){bits(b->tev[2], 6 * i, 3), bits(b->tev[2], 6 * i + 3, 3), bits(b->tev[3], 8 * i, 4), bits(b->tev[3], 8 * i + 4, 4)};
  }
  for (int i = 0; i < t->stages && i < MAX_STAGES; i++) {
    TevStage *s = &t->stage[i];
    const uint32_t *w = b->stage[i];
    for (int n = 0; n < 4; n++) s->color_in[n] = bits(w[0], 4 * n, 4), s->alpha_in[n] = bits(w[1], 3 * n, 3);
    s->color_bias = bits(w[0], 16, 2), s->color_subtract = bits(w[0], 18, 1), s->color_clamp = bits(w[0], 19, 1), s->color_scale = bits(w[0], 20, 2);
    s->color_target = bits(w[0], 22, 2), s->konst_color = bits(w[0], 24, 5);
    s->alpha_bias = bits(w[1], 12, 2), s->alpha_subtract = bits(w[1], 14, 1), s->alpha_clamp = bits(w[1], 15, 1), s->alpha_scale = bits(w[1], 16, 2);
    s->alpha_target = bits(w[1], 18, 2), s->konst_alpha = bits(w[1], 20, 5);
    s->reads_texture = bits(w[2], 0, 1), s->texture_on = bits(w[2], 1, 1), s->map = bits(w[2], 2, 3), s->coordinate = bits(w[2], 5, 3);
    s->reads_raster = bits(w[2], 8, 1), s->raster = bits(w[2], 9, 3), s->texture_swap = bits(w[2], 12, 8), s->raster_swap = bits(w[2], 20, 8);
    s->indirect = bits(w[3], 0, 1), s->indirect_used = bits(w[3], 1, 1), s->indirect_read = bits(w[3], 2, 1), s->indirect_fetch = bits(w[3], 3, 2);
    s->indirect_format = bits(w[3], 5, 2), s->indirect_bias = bits(w[3], 7, 3), s->indirect_matrix = bits(w[3], 10, 2), s->indirect_kind = bits(w[3], 12, 2);
    s->bump_alpha = bits(w[3], 14, 2), s->wrap_s = bits(w[3], 16, 3), s->wrap_t = bits(w[3], 19, 3), s->add_previous = bits(w[3], 22, 1);
  }
  x = b->vertex[0], y = b->vertex[1];
  v->coordinates_read = bits(x, 0, 8), v->coordinates_made = bits(x, 8, 8), v->coordinates_projected = bits(x, 16, 8);
  v->channels_read = bits(x, 24, 2), v->channels_used = bits(x, 26, 2), v->channels_zero = bits(x, 28, 2), v->has_normal = bits(x, 30, 1);
  v->expanded = bits(x, 31, 1);
  v->normals_present = bits(y, 0, 2), v->embossed = bits(y, 2, 1), v->uses_lights = bits(y, 3, 1), v->post_matrices = bits(y, 4, 1);
  for (int ch = 0; ch < 2; ch++) {
    ChannelKey *parts[2] = {&v->color[ch], &v->alpha[ch]};
    for (int p = 0; p < 2; p++) {
      uint32_t w = b->vertex[2 + p] >> (16 * ch);
      *parts[p] = (ChannelKey){bits(w, 0, 1), bits(w, 1, 1), bits(w, 2, 1), bits(w, 7, 8), bits(w, 3, 2), bits(w, 5, 2)};
    }
  }
  for (int c = 0; c < MAX_TEXTURE_MAPS; c++) {
    uint32_t w = b->coordinate[c];
    v->coordinate[c] = (CoordinateKey){bits(w, 0, 1), bits(w, 1, 2), bits(w, 3, 4), bits(w, 7, 1), bits(w, 8, 1), bits(w, 9, 1), bits(w, 10, 1),
                                       bits(w, 11, 1), bits(w, 12, 3), bits(w, 15, 3)};
  }
}

// What the block doesn't carry: what picks the text (early depth, frozen depth), and depth from a texture,
// which the ubershader never draws.
static void without_unpacked(TevKey *t) { t->depth_mode = t->depth_format = t->depth_from_copy = t->early_depth = 0; }

static int pack_and_compare(const TevKey *tev, const VertexKey *vertex) {
  GxUberBlock block;
  TevKey t, wanted = *tev;
  VertexKey v;
  if (!gx_uber_pack(tev, vertex, &block)) return 0;
  unpack(&block, &t, &v);
  without_unpacked(&wanted);
  return !memcmp(&t, &wanted, sizeof t) && !memcmp(&v, vertex, sizeof v);
}

// Whether changing one byte of a key (to one that still fits) changes what's drawn: its block or its text.
static int same_draw(const TevKey *a, const TevKey *b, const VertexKey *va, const VertexKey *vb) {
  GxUberBlock x, y;
  if (gx_uber_fragment_variant(a) != gx_uber_fragment_variant(b)) return 0;
  gx_uber_pack(a, va, &x), gx_uber_pack(b, vb, &y);
  return !memcmp(&x, &y, sizeof x);
}

static void test_pack(void) {
  for (int n = 0; n < 20000; n++) {
    TevKey tev;
    VertexKey vertex;
    uber_random_tev(&tev, 1);
    uber_random_vertex(&vertex);
    if (n % 3 == 0) {  // Every field at random, so each bit of each is seen set and clear.
      uint8_t *bytes = (uint8_t *)&tev;
      for (size_t i = 0; i < sizeof tev; i++) bytes[i] = (uint8_t)uber_rnd();
      tev.stages = (uint8_t)(1 + uber_pick(MAX_STAGES)), tev.depth_mode = uber_pick(2) ? 3 : 0;
      for (int i = tev.stages; i < MAX_STAGES; i++) memset(&tev.stage[i], 0, sizeof tev.stage[i]);
    }
    int variant = gx_uber_fragment_variant(&tev);
    if (variant < 0) {
      GxUberBlock block;
      CHECK(!gx_uber_pack(&tev, &vertex, &block) || (tev.early_depth && tev.depth_mode == 3));
      continue;
    }
    CHECK(gx_uber_variant_valid(variant));
    CHECK(((variant & GX_UBER_EARLY) != 0) == (tev.early_depth != 0) && ((variant & GX_UBER_FROZEN) != 0) == (tev.depth_mode == 3));
    CHECK(((variant & GX_UBER_DUAL) != 0) == gx_blend_needs_second_output(&tev));
    CHECK(gx_uber_vertex_ok(&vertex));
    CHECK(pack_and_compare(&tev, &vertex));
    // Each byte that is part of the key: every bit that keeps it fitting changes the draw.
    for (size_t i = 0; i < sizeof tev && n < 2000; i++) {
      if (i >= offsetof(TevKey, stage) + (size_t)tev.stages * sizeof(TevStage)) continue;  // Stages past the count.
      if (i == offsetof(TevKey, depth_format) || i == offsetof(TevKey, depth_from_copy)) continue;  // Only with depth from a texture.
      for (int bit = 0; bit < (i == offsetof(TevKey, early_depth) ? 1 : 8); bit++) {  // Early depth is a yes or no, read as such.
        TevKey changed = tev;
        ((uint8_t *)&changed)[i] ^= (uint8_t)(1u << bit);
        if (gx_uber_fragment_variant(&changed) < 0) continue;
        if (same_draw(&tev, &changed, &vertex, &vertex)) {
          failures++;
          printf("FAILED: tev byte %zu bit %d changes nothing\n", i, bit);
        }
      }
    }
    for (size_t i = 0; i < sizeof vertex && n < 2000; i++) {
      for (int bit = 0; bit < 8; bit++) {
        VertexKey changed = vertex;
        ((uint8_t *)&changed)[i] ^= (uint8_t)(1u << bit);
        if (!gx_uber_vertex_ok(&changed)) continue;
        if (same_draw(&tev, &tev, &vertex, &changed)) {
          failures++;
          printf("FAILED: vertex byte %zu bit %d changes nothing\n", i, bit);
        }
      }
    }
  }
  // Keys it can't draw.
  TevKey key;
  VertexKey vertex;
  GxUberBlock block;
  memset(&key, 0, sizeof key);
  memset(&vertex, 0, sizeof vertex);
  key.stages = 1;
  CHECK(gx_uber_fragment_variant(&key) == 0 && gx_uber_vertex_ok(&vertex) && gx_uber_pack(&key, &vertex, &block));
  key.depth_mode = 1;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.depth_mode = 2;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.depth_mode = 3;
  CHECK(gx_uber_fragment_variant(&key) == GX_UBER_FROZEN);
  key.early_depth = 1;
  CHECK(gx_uber_fragment_variant(&key) < 0);  // Never so: depth tested early with a plane only the shader knows.
  key.depth_mode = 0, key.constant_alpha = 1;
  CHECK(gx_uber_fragment_variant(&key) == (GX_UBER_EARLY | GX_UBER_DUAL));
  key.constant_alpha = key.early_depth = 0;
  key.stages = 0;
  CHECK(gx_uber_fragment_variant(&key) < 0 && !gx_uber_pack(&key, &vertex, &block));
  key.stages = MAX_STAGES + 1;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.stages = MAX_STAGES;
  CHECK(gx_uber_fragment_variant(&key) == 0);
  key.stage[MAX_STAGES - 1].konst_color = 32;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.stage[MAX_STAGES - 1].konst_color = 31, key.stage[MAX_STAGES - 1].raster = 8;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.stage[MAX_STAGES - 1].raster = 7, key.fog_type = 8;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.fog_type = 7, key.indirect_source[3].shift_t = 16;
  CHECK(gx_uber_fragment_variant(&key) < 0);
  key.indirect_source[3].shift_t = 15;
  CHECK(gx_uber_fragment_variant(&key) == 0);
  vertex.coordinate[7].source = 16;
  CHECK(!gx_uber_vertex_ok(&vertex) && !gx_uber_pack(&key, &vertex, &block));
  vertex.coordinate[7].source = 15, vertex.alpha[1].attenuation = 4;
  CHECK(!gx_uber_vertex_ok(&vertex));
  vertex.alpha[1].attenuation = 3, vertex.normals_present = 4;
  CHECK(!gx_uber_vertex_ok(&vertex));
  vertex.normals_present = 3;
  CHECK(gx_uber_vertex_ok(&vertex));
  for (int v = 0; v < GX_UBER_VARIANTS; v++) CHECK(gx_uber_variant_valid(v) == !((v & GX_UBER_EARLY) && (v & GX_UBER_FROZEN)));
  CHECK(!gx_uber_variant_valid(-1) && !gx_uber_variant_valid(GX_UBER_VARIANTS));
  CHECK(sizeof(GxUberBlock) == 320);
}

// ---- a backend that has only the texts it was given ----
enum { MOST = 256 };
static char *have[MOST], *asked[MOST];
static int have_count, asked_count, asked_ok[MOST], uber_asked;
static unsigned linked_fragment[MOST], linked_vertex[MOST], used;
static int link_count, sends;
static GxUberBlock sent;
static GxRecipe noted;
static int notes, noted_ok;
static int pipelines;  // A backend with pipelines (as Metal or Vulkan), or not (as the Switch's).

static GxStage stage_compile(int kind, const char *text) {
  (void)kind;
  for (int i = 0; i < asked_count; i++) if (!strcmp(asked[i], text)) return (GxStage)(i + 1);
  if (strstr(text, "UberKey")) uber_asked++;
  asked[asked_count] = strdup(text);
  asked_ok[asked_count] = 0;
  for (int i = 0; i < have_count; i++) asked_ok[asked_count] |= !strcmp(have[i], text);
  return (GxStage)++asked_count;
}
static GxShader shader_link(GxStage vertex, GxStage fragment) {
  for (int i = 0; i < link_count; i++) if (linked_vertex[i] == vertex && linked_fragment[i] == fragment) return (GxShader)(i + 1);  // As deko3d.
  linked_vertex[link_count] = vertex, linked_fragment[link_count] = fragment;
  return (GxShader)++link_count;
}
static int stage_ok(GxStage stage) { return stage && (int)stage <= asked_count && asked_ok[stage - 1]; }
static void shader_use(GxShader shader) { used = shader; }
static int block_sends[GX_CONSTANT_BLOCKS];
static size_t block_bytes[GX_CONSTANT_BLOCKS];
static void constants_send(int block, const void *data, size_t bytes) {
  block_sends[block]++, block_bytes[block] = bytes;
  if (block != CONSTANTS_UBER) return;
  CHECK(bytes == sizeof sent);
  memcpy(&sent, data, sizeof sent);
  sends++;
}
static int prepared, prepared_named;
static void pipeline_prepare(GxShader shader, const GxRenderState *state) {
  GxRecipe recipe;
  prepared++;
  prepared_named += gx_shader_recipe(shader, state, &recipe);
}
static GxBackend pack_backend = {.stage_compile = stage_compile, .shader_link = shader_link, .stage_ok = stage_ok, .shader_use = shader_use,
                                 .constants_send = constants_send};
const GxBackend *gx_backend = &pack_backend;
extern unsigned gx_shader_fallbacks, gx_shader_fallbacks_none, gx_shader_vertex_fallbacks, gx_shader_vertex_fallbacks_none, gx_shader_uber_keys;

void gx_recipe_note(GxShader shader, const GxRenderState *state) {
  notes++;
  noted_ok = gx_shader_recipe(shader, state, &noted);
}

static char *text_of(const TevKey *key) {
  static char characters[64 * 1024];
  ShaderText text = {characters, 0, sizeof characters};
  gx_tev_write_shader(key, 0, &text);
  return strdup(characters);
}
static char *vertex_text_of(const VertexKey *key) {
  static char characters[64 * 1024];
  ShaderText text = {characters, 0, sizeof characters};
  gx_transform_write_shader(key, &text);
  return strdup(characters);
}
static void give_ubers(void) {
  static char characters[64 * 1024];
  ShaderText text = {characters, 0, sizeof characters};
  gx_uber_write_vertex(&text);
  have[have_count++] = strdup(characters);
  for (int v = 0; v < GX_UBER_VARIANTS; v++) {
    if (!gx_uber_variant_valid(v)) continue;
    text.used = 0;
    gx_uber_write_fragment(v, &text);
    have[have_count++] = strdup(characters);
  }
}
static int is_uber_stage(unsigned stage) { return stage && strstr(asked[stage - 1], "UberKey") != 0; }
static int sent_is(const TevKey *tev, const VertexKey *vertex) {
  GxUberBlock wanted;
  return gx_uber_pack(tev, vertex, &wanted) && !memcmp(&wanted, &sent, sizeof sent);
}

static void pair(TevKey *tev, VertexKey *vertex, int stages) {
  memset(tev, 0, sizeof *tev);
  memset(vertex, 0, sizeof *vertex);
  tev->stages = (uint8_t)stages;
  tev->stage[0].texture_on = tev->stage[0].reads_texture = 1, tev->stage[0].color_in[3] = 8, tev->stage[0].alpha_in[3] = 4;
  if (stages > 1) tev->stage[1].reads_raster = 1, tev->stage[1].color_in[1] = 0, tev->stage[1].color_in[2] = 10;
  vertex->coordinates_read = vertex->coordinates_made = 1, vertex->channels_read = vertex->channels_used = stages > 1;
  vertex->coordinate[0] = (CoordinateKey){.generated = 1, .source = 5};
  if (stages > 1) vertex->color[0].vertex_base = vertex->alpha[0].vertex_base = 1;
}

// WII_RECOMP_UBERSHADER=1 (with the stand-ins on too, `fallback`): the order of choices.
static void test_flow(int fallback) {
  TevKey here, missing, other, depth;
  VertexKey vertex, vertex_missing;
  pair(&here, &vertex, 1);
  pair(&missing, &vertex_missing, 2);
  give_ubers();
  have[have_count++] = text_of(&here);
  have[have_count++] = vertex_text_of(&vertex);
  // Both exact: the exact program, and the ubershader isn't even asked for.
  gx_shader_use(&here, &vertex);
  CHECK(stage_ok(linked_fragment[used - 1]) && !is_uber_stage(linked_fragment[used - 1]) && !is_uber_stage(linked_vertex[used - 1]));
  CHECK(!uber_asked && !sends && !gx_shader_uber_keys);
  CHECK(notes == 1 && noted_ok && !memcmp(&noted.tev, &here, sizeof here));
  // Fragment missing: the ubershader pair, with the key sent.
  gx_shader_use(&missing, &vertex);
  CHECK(is_uber_stage(linked_fragment[used - 1]) && is_uber_stage(linked_vertex[used - 1]) && stage_ok(linked_fragment[used - 1]));
  CHECK(sends == 1 && sent_is(&missing, &vertex) && gx_shader_uber_keys == 1 && uber_asked == 2);
  // The blocks only the vertex ubershader declares, never sent by the keys so far: zeros, once.
  CHECK(block_sends[CONSTANTS_POST] == 1 && block_sends[CONSTANTS_NORMALS] == 1 && block_sends[CONSTANTS_LIGHTS] == 1);
  CHECK(block_bytes[CONSTANTS_POST] == 66 * 16 && block_bytes[CONSTANTS_NORMALS] == 66 * 16 && block_bytes[CONSTANTS_LIGHTS] == 640);
  CHECK(notes == 2 && noted_ok && !memcmp(&noted.tev, &missing, sizeof missing) && !memcmp(&noted.vertex, &vertex, sizeof vertex));
  unsigned uber_program = used;
  // The same key again sends nothing; another uber key sends its own; going back sends the first again.
  gx_shader_use(&missing, &vertex);
  CHECK(sends == 1);
  static float lights[160];
  gx_constants_send(CONSTANTS_LIGHTS, lights, sizeof lights);  // As gx_light_send: sent from now on by its own.
  gx_shader_use(&missing, &vertex_missing);  // Both missing.
  CHECK(block_sends[CONSTANTS_POST] == 1 && block_sends[CONSTANTS_LIGHTS] == 2);
  CHECK(used == uber_program && sends == 2 && sent_is(&missing, &vertex_missing) && gx_shader_uber_keys == 2 && notes == 3);
  CHECK(noted_ok && !memcmp(&noted.vertex, &vertex_missing, sizeof vertex_missing));
  gx_shader_use(&here, &vertex);
  CHECK(used != uber_program && sends == 2);
  gx_shader_use(&missing, &vertex);
  CHECK(used == uber_program && sends == 3 && sent_is(&missing, &vertex) && gx_shader_uber_keys == 2 && notes == 3);  // Kept: not built again.
  // Only the vertex stage missing.
  gx_shader_use(&here, &vertex_missing);
  CHECK(used == uber_program && sends == 4 && sent_is(&here, &vertex_missing) && gx_shader_uber_keys == 3);
  // A key with a second blending output, and one with frozen depth: their own variants.
  other = missing, other.constant_alpha = 1;
  gx_shader_use(&other, &vertex);
  CHECK(used != uber_program && is_uber_stage(linked_fragment[used - 1]) && strstr(asked[linked_fragment[used - 1] - 1], "index = 1"));
  other = missing, other.depth_mode = 3;
  gx_shader_use(&other, &vertex);
  CHECK(is_uber_stage(linked_fragment[used - 1]) && strstr(asked[linked_fragment[used - 1] - 1], "gl_FragDepth ="));
  CHECK(gx_shader_uber_keys == 5 && uber_asked == 4);
  // Depth from a texture: never the ubershader; a stand-in if the word is on and the pack has it, else left out.
  depth = missing, depth.depth_mode = 2;
  gx_shader_use(&depth, &vertex);
  CHECK(!is_uber_stage(linked_fragment[used - 1]) && !stage_ok(linked_fragment[used - 1]) && gx_shader_uber_keys == 5);
  CHECK(gx_shader_fallbacks_none == (unsigned)fallback && !gx_shader_fallbacks);
  // The bounding box on: never the ubershader.
  gx_bounding_box_on = 1;
  gx_shader_use(&missing, &vertex);
  CHECK(!is_uber_stage(linked_fragment[used - 1]) && gx_shader_uber_keys == 5);
  gx_bounding_box_on = 0;
  // A key the block has no room for (made up: no reader makes one): the stand-ins as before.
  TevKey wide = missing, reduced;
  wide.indirect_source[3].shift_s = 16;  // Read by no stage, so its own text is as before.
  CHECK(gx_tev_fallback_key(&wide, &reduced));
  have[have_count++] = text_of(&reduced);
  gx_shader_use(&wide, &vertex);
  CHECK(!is_uber_stage(linked_fragment[used - 1]) && gx_shader_uber_keys == 5);
  CHECK(fallback ? stage_ok(linked_fragment[used - 1]) && gx_shader_fallbacks == 1 : !stage_ok(linked_fragment[used - 1]));
  // A vertex key the block has no room for (made up): not the ubershader, the stand-ins as before (last: it
  // asks for stand-in texts this made-up pack lacks, which it then keeps as missing).
  VertexKey too_wide = vertex_missing;
  too_wide.coordinate[7].source = 16;
  unsigned keys_before = gx_shader_uber_keys;
  gx_shader_use(&missing, &too_wide);
  CHECK(!is_uber_stage(linked_fragment[used - 1]) && !is_uber_stage(linked_vertex[used - 1]) && gx_shader_uber_keys == keys_before);
}

// The ubershader's own texts missing from the pack: the stand-ins, and each uber text asked for once.
static void test_no_uber(void) {
  TevKey missing, reduced;
  VertexKey vertex;
  pair(&missing, &vertex, 2);
  have[have_count++] = vertex_text_of(&vertex);
  CHECK(gx_tev_fallback_key(&missing, &reduced));
  have[have_count++] = text_of(&reduced);
  gx_shader_use(&missing, &vertex);
  CHECK(!is_uber_stage(linked_fragment[used - 1]) && stage_ok(linked_fragment[used - 1]) && gx_shader_fallbacks == 1 && !gx_shader_uber_keys);
  TevKey again = missing;
  again.alpha_test = 1, again.alpha_first = 4, again.alpha_second = 7;
  gx_shader_use(&again, &vertex);
  CHECK(uber_asked == 1 && !gx_shader_uber_keys && !sends);  // Its vertex text, once: the fragment one isn't asked once that's missing.
}

// Off (no word): nothing changes, and no uber text is asked for even with every stage missing.
static void test_off(void) {
  TevKey missing;
  VertexKey vertex;
  pair(&missing, &vertex, 2);
  give_ubers();
  gx_shader_use(&missing, &vertex);
  CHECK(!uber_asked && !sends && !gx_shader_uber_keys && !is_uber_stage(linked_fragment[used - 1]));
}

// A backend with pipelines: the uber key's recipe is noted by gx_shader_use (one pipeline serves many keys),
// named by the key in use; when recipes are prepared, an uber program names none.
static void test_prepare(void) {
  TevKey missing, here;
  VertexKey vertex;
  pair(&missing, &vertex, 2);
  pair(&here, &vertex, 1);
  give_ubers();
  have[have_count++] = vertex_text_of(&vertex);
  have[have_count++] = text_of(&here);
  pack_backend.pipeline_prepare = pipeline_prepare;
  gx_shader_use(&here, &vertex);
  CHECK(notes == 0);  // The backend notes exact ones itself.
  gx_shader_use(&missing, &vertex);
  CHECK(notes == 1 && noted_ok && !memcmp(&noted.tev, &missing, sizeof missing));
  GxRecipe recipe, recipes[2];
  GxRenderState state;
  memset(&state, 0, sizeof state);
  state.blend_on = 1;
  CHECK(gx_shader_recipe(used, &state, &recipe) && !memcmp(&recipe.tev, &missing, sizeof missing) && recipe.state.blend_on);
  memset(recipes, 0, sizeof recipes);
  recipes[0].tev = missing, recipes[0].vertex = vertex;
  missing.alpha_test = 1, missing.alpha_first = 4, missing.alpha_second = 7;
  recipes[1].tev = missing, recipes[1].vertex = vertex;
  gx_shader_prepare(recipes, 2);
  CHECK(gx_shader_uber_keys == 2 && prepared == 2 && prepared_named == 0);  // Both ubershader programs: named by no key while preparing.
  CHECK(gx_shader_recipe(used, &state, &recipe));  // Outside preparing: the key in use again.
}

// A backend that shows progress gets the recipes 32 at a time, told before each batch and at the end.
static unsigned told[8][2], told_count;
static void prepare_progress(unsigned done, unsigned total) {
  if (told_count < 8) told[told_count][0] = done, told[told_count][1] = total;
  told_count++;
}

static void test_prepare_progress(void) {
  static GxRecipe recipes[70];
  TevKey here;
  VertexKey vertex;
  pair(&here, &vertex, 1);
  have[have_count++] = text_of(&here);
  have[have_count++] = vertex_text_of(&vertex);
  for (int i = 0; i < 70; i++) recipes[i].tev = here, recipes[i].vertex = vertex;
  pack_backend.prepare_progress = prepare_progress;
  gx_shader_prepare(recipes, 70);
  pack_backend.prepare_progress = 0;
  static const unsigned expected[4] = {0, 32, 64, 70};
  CHECK(told_count == 4);
  for (int i = 0; i < 4; i++) CHECK(told[i][0] == expected[i] && told[i][1] == 70);
  // A program that widens the bounding box says so in its recipe, and is built as one from it.
  GxRenderState state;
  memset(&state, 0, sizeof state);
  state.depth_write = 1;
  gx_bounding_box_on = 1;
  gx_shader_use(&here, &vertex);
  GxRecipe boxed;
  CHECK(gx_shader_recipe(used, &state, &boxed) && boxed.state.depth_write == (1 | GX_RECIPE_BOUNDING_BOX));
  gx_bounding_box_on = 0;
  unsigned program = used;
  gx_shader_use(&here, &vertex);
  CHECK(used != program);
  CHECK(gx_shader_recipe(used, &state, &boxed) && boxed.state.depth_write == 1);
  boxed.state.depth_write |= GX_RECIPE_BOUNDING_BOX;
  gx_shader_prepare(&boxed, 1);
  gx_bounding_box_on = 1;
  int built = link_count;
  gx_shader_use(&here, &vertex);
  CHECK(used == program && link_count == built);
}

// WII_RECOMP_SHADER_WITHHOLD=1 (and _VERTEX=1, `vertex`): every key's own text counts as missing, the
// ubershader's never; so every key goes through the ubershader, as the rig and Mac picture tests use it.
static void test_withhold(int vertex_too) {
  TevKey here;
  VertexKey vertex;
  pair(&here, &vertex, 1);
  give_ubers();
  have[have_count++] = text_of(&here);
  have[have_count++] = vertex_text_of(&vertex);
  gx_shader_use(&here, &vertex);
  CHECK(is_uber_stage(linked_fragment[used - 1]) && stage_ok(linked_fragment[used - 1]) && stage_ok(linked_vertex[used - 1]));
  CHECK(sends == 1 && sent_is(&here, &vertex) && gx_shader_uber_keys == 1);
  (void)vertex_too;
}

// The texts into a folder: uber.v.glsl and uber<variant>.f.glsl.
static void dump(const char *folder) {
  static char characters[64 * 1024];
  char path[1024];
  for (int v = -1; v < GX_UBER_VARIANTS; v++) {
    if (v >= 0 && !gx_uber_variant_valid(v)) continue;
    ShaderText text = {characters, 0, sizeof characters};
    if (v < 0) gx_uber_write_vertex(&text), snprintf(path, sizeof path, "%s/uber.vert", folder);
    else gx_uber_write_fragment(v, &text), snprintf(path, sizeof path, "%s/uber%d.frag", folder, v);
    FILE *file = fopen(path, "w");
    CHECK(file != 0);
    if (file) fputs(characters, file), fclose(file);
  }
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "pack")) test_pack();
  else if (argc > 2 && !strcmp(argv[1], "flow")) test_flow(atoi(argv[2]));
  else if (argc > 1 && !strcmp(argv[1], "off")) test_off();
  else if (argc > 1 && !strcmp(argv[1], "no_uber")) test_no_uber();
  else if (argc > 1 && !strcmp(argv[1], "prepare")) test_prepare();
  else if (argc > 1 && !strcmp(argv[1], "progress")) test_prepare_progress();
  else if (argc > 2 && !strcmp(argv[1], "withhold")) test_withhold(atoi(argv[2]));
  else if (argc > 2 && !strcmp(argv[1], "dump")) dump(argv[2]);
  else return 2;
  printf(failures ? "FAILED\n" : "ok\n");
  return failures != 0;
}
