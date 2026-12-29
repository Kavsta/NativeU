// Shaders written for what the game has set up, compiled on first use and kept by key.
// Writing them (gx_tev.c, gx_transform.c, gx_light.c) knows no graphics API.
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"
#include "gx_hash.h"

enum { SHADER_TEXT_BYTES = 64 * 1024, FIRST_SLOTS = 256 };

// A hash table from a key's bytes to what the backend made of it.
typedef struct {
  uint8_t *keys;
  unsigned *objects;
  uint32_t key_bytes, slots, count;
} Cache;

typedef struct {
  TevKey tev;
  uint8_t bounding_box;  // Written to widen the bounding box: not part of a recipe, as it's rarely on.
} FragmentKey;

typedef struct {
  FragmentKey fragment;
  VertexKey vertex;
} ProgramKey;

// Each program built, with what it was built from, so a pipeline the backend builds can be
// named by its keys (gx_recipes.c). Only searched when something new is built.
static struct { unsigned program; ProgramKey key; } *built;
static unsigned built_count, built_capacity;

static Cache fragment_shaders = {.key_bytes = sizeof(FragmentKey)}, vertex_shaders = {.key_bytes = sizeof(VertexKey)};
static Cache programs = {.key_bytes = sizeof(ProgramKey)};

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

// WII_RECOMP_FAST_KEYS=1: eight bytes a step in four chains (gx_hash.c). Only where a key sits
// in the table depends on it: finding one still compares every byte.
static uint32_t hash_bytes(const uint8_t *bytes, uint32_t count) {
  return gx_fast_key_hash() ? gx_hash_key_words(bytes, count) : gx_hash_key_bytes(bytes, count);
}

static uint32_t find_slot(const Cache *cache, const void *key) {
  uint32_t slot = hash_bytes(key, cache->key_bytes) & (cache->slots - 1);
  while (cache->objects[slot] && memcmp(&cache->keys[slot * cache->key_bytes], key, cache->key_bytes)) {
    slot = (slot + 1) & (cache->slots - 1);
  }
  return slot;
}

static void grow(Cache *cache) {
  Cache old = *cache;
  cache->slots = old.slots ? old.slots * 2 : FIRST_SLOTS;
  cache->keys = calloc(cache->slots, cache->key_bytes);
  cache->objects = calloc(cache->slots, sizeof *cache->objects);
  for (uint32_t i = 0; i < old.slots; i++) {
    if (!old.objects[i]) continue;
    uint32_t slot = find_slot(cache, &old.keys[i * old.key_bytes]);
    memcpy(&cache->keys[slot * cache->key_bytes], &old.keys[i * old.key_bytes], cache->key_bytes);
    cache->objects[slot] = old.objects[i];
  }
  free(old.keys);
  free(old.objects);
}

static void store(Cache *cache, const void *key, unsigned object) {
  if ((cache->count + 1) * 2 > cache->slots) grow(cache);
  uint32_t slot = find_slot(cache, key);
  memcpy(&cache->keys[slot * cache->key_bytes], key, cache->key_bytes);
  cache->objects[slot] = object;
  cache->count++;
}

static unsigned find(const Cache *cache, const void *key) { return cache->slots ? cache->objects[find_slot(cache, key)] : 0; }

// WII_RECOMP_SHADER_FALLBACK=1 (NX_WII_SHADER_FALLBACK on the Switch): a shader the backend doesn't have
// is stood in for by gx_tev_fallback_key's or gx_transform_fallback_key's, instead of its draws being left
// out. Not the right picture: something close in the right place. WII_RECOMP_SHADER_WITHHOLD=<n> (tests):
// every fragment text whose hash divides by n counts as one the backend doesn't have, on any backend;
// WII_RECOMP_SHADER_WITHHOLD_VERTEX=<n> the same for vertex texts. (One withheld with no stand-in is asked for
// again by each program that has it, so the counts of those left out run high in such tests.)
unsigned gx_shader_fallbacks, gx_shader_fallbacks_none, gx_shader_vertex_fallbacks, gx_shader_vertex_fallbacks_none;
static int fallback_on = -1;
static uint32_t withhold[2];  // By GX_STAGE_VERTEX or GX_STAGE_FRAGMENT.

static uint32_t number_word(const char *name) {
  const char *word = getenv(name);
  return word ? (uint32_t)strtoul(word, 0, 10) : 0;
}

static void fallback_decide(void) {
  const char *word = getenv("WII_RECOMP_SHADER_FALLBACK");
  if (!word) word = getenv("NX_WII_SHADER_FALLBACK");
  fallback_on = word && word[0] == '1';
  withhold[GX_STAGE_FRAGMENT] = number_word("WII_RECOMP_SHADER_WITHHOLD");
  withhold[GX_STAGE_VERTEX] = number_word("WII_RECOMP_SHADER_WITHHOLD_VERTEX");
  if (fallback_on || withhold[0] || withhold[1]) {
    fprintf(stderr, "shader: fallback %s, withhold %u, vertex %u\n", fallback_on ? "on" : "off", withhold[GX_STAGE_FRAGMENT], withhold[GX_STAGE_VERTEX]);
  }
}

static uint32_t text_hash(const char *text) {
  uint32_t value = 2166136261u;
  for (; *text; text++) value = (value ^ (uint8_t)*text) * 16777619u;
  return value;
}

static int stage_unusable(unsigned shader) { return !shader || (gx_backend->stage_ok && !gx_backend->stage_ok(shader)); }

// Whether a stage's draws need a stand-in. Nothing is asked of the backend with every word off.
static int stage_missing(int kind, unsigned shader, const char *text) {
  if (withhold[kind] && text_hash(text) % withhold[kind] == 0) return 1;
  return fallback_on && stage_unusable(shader);
}

// The stage to use for a missing one: the stand-in with this text, or with none (0) or the backend
// lacking that too, one whose draws are left out. Says so once, as callers keep the result by its key.
static unsigned stand_in_stage(int kind, unsigned missing, const char *text, const char *stand_in, const char *what) {
  const char *name = kind == GX_STAGE_VERTEX ? "vertex" : "fragment";
  unsigned other = stand_in ? gx_backend->stage_compile(kind, stand_in) : 0;
  if (!stage_unusable(other)) {
    (*(kind == GX_STAGE_VERTEX ? &gx_shader_vertex_fallbacks : &gx_shader_fallbacks))++;
    fprintf(stderr, "shader: fallback for %s %08x: %s\n", name, text_hash(text), what);
    return other;
  }
  (*(kind == GX_STAGE_VERTEX ? &gx_shader_vertex_fallbacks_none : &gx_shader_fallbacks_none))++;
  if (fallback_on) {
    fprintf(stderr, "shader: no fallback for %s %08x (%s): its draws are left out\n", name, text_hash(text),
            stand_in ? "the stand-in is missing too" : "no safe stand-in");
  }
  // A withheld stage on a backend that did build it: 0 is "no stage", which a backend with stage_ok leaves out.
  return gx_backend->stage_ok && gx_backend->stage_ok(missing) ? 0 : missing;
}

static unsigned fragment_shader(const FragmentKey *key) {
  static char characters[SHADER_TEXT_BYTES], stand_in[SHADER_TEXT_BYTES];
  unsigned shader = find(&fragment_shaders, key);
  if (shader) return shader;
  if (fallback_on < 0) fallback_decide();
  ShaderText text = {characters, 0, sizeof characters};
  gx_tev_write_shader(&key->tev, key->bounding_box, &text);
  shader = gx_backend->stage_compile(GX_STAGE_FRAGMENT, characters);
  if (stage_missing(GX_STAGE_FRAGMENT, shader, characters)) {
    TevKey reduced;
    char what[64] = "";
    int have = fallback_on && gx_tev_fallback_key(&key->tev, &reduced);
    if (have) {
      ShaderText second = {stand_in, 0, sizeof stand_in};
      gx_tev_write_shader(&reduced, key->bounding_box, &second);
      snprintf(what, sizeof what, "%d stages as %d%s%s%s", key->tev.stages, reduced.stages, reduced.stage[0].texture_on ? ", texture" : "",
               reduced.stage[0].reads_raster ? ", color" : "", reduced.stage[1].texture_on ? ", mask" : "");
    }
    shader = stand_in_stage(GX_STAGE_FRAGMENT, shader, characters, have ? stand_in : 0, what);
  }
  store(&fragment_shaders, key, shader);
  return shader;
}

static unsigned vertex_shader(const VertexKey *key) {
  static char characters[SHADER_TEXT_BYTES], stand_in[SHADER_TEXT_BYTES];
  unsigned shader = find(&vertex_shaders, key);
  if (shader) return shader;
  if (fallback_on < 0) fallback_decide();
  ShaderText text = {characters, 0, sizeof characters};
  gx_transform_write_shader(key, &text);
  shader = gx_backend->stage_compile(GX_STAGE_VERTEX, characters);
  if (stage_missing(GX_STAGE_VERTEX, shader, characters)) {
    VertexKey reduced;
    int have = fallback_on && gx_transform_fallback_key(key, &reduced);
    if (have) {
      ShaderText second = {stand_in, 0, sizeof stand_in};
      gx_transform_write_shader(&reduced, &second);
    }
    shader = stand_in_stage(GX_STAGE_VERTEX, shader, characters, have ? stand_in : 0,
                            have && !strcmp(characters, stand_in) ? "itself, it had no lights to leave out" : "no lights");
  }
  store(&vertex_shaders, key, shader);
  return shader;
}

static unsigned build_program(const ProgramKey *key) {
  double start = glfwGetTime();
  unsigned program = gx_backend->shader_link(vertex_shader(&key->vertex), fragment_shader(&key->fragment));
  float milliseconds = (float)((glfwGetTime() - start) * 1000);
  gx_stats.new_shaders++;
  if (milliseconds > gx_stats.slowest_shader_ms) gx_stats.slowest_shader_ms = milliseconds;
  if (built_count == built_capacity) {
    built_capacity = built_capacity ? built_capacity * 2 : FIRST_SLOTS;
    built = realloc(built, built_capacity * sizeof *built);
  }
  built[built_count].program = program;
  built[built_count++].key = *key;
  return program;
}

static unsigned program_for(const ProgramKey *key) {
  unsigned program = find(&programs, key);
  if (!program) {
    program = build_program(key);
    store(&programs, key, program);
  }
  return program;
}

int gx_shader_recipe(GxShader program, const GxRenderState *state, GxRecipe *recipe) {
  for (unsigned i = built_count; i-- > 0;) {
    if (built[i].program != program) continue;
    if (built[i].key.fragment.bounding_box) return 0;
    memset(recipe, 0, sizeof *recipe);
    recipe->tev = built[i].key.fragment.tev;
    recipe->vertex = built[i].key.vertex;
    recipe->state = *state;
    return 1;
  }
  return 0;  // One of the backend's own, such as for clearing.
}

// Every stage's text first, so a backend can compile them side by side, then each
// program and what's built around it, all found again in the caches when drawing.
void gx_shader_prepare(const GxRecipe *recipes, unsigned count) {
  if (gx_backend->stages_prepare) {
    int *kinds = malloc(2 * count * sizeof *kinds);
    char **texts = malloc(2 * count * sizeof *texts);
    unsigned texts_count = 0;
    for (unsigned i = 0; i < count; i++) {
      ProgramKey whole = {{recipes[i].tev, 0}, recipes[i].vertex}, *key = &whole;
      if (find(&programs, key)) continue;
      for (int kind = 0; kind < 2; kind++) {
        if (kind == GX_STAGE_VERTEX ? find(&vertex_shaders, &key->vertex) != 0 : find(&fragment_shaders, &key->fragment) != 0) continue;
        ShaderText text = {malloc(SHADER_TEXT_BYTES), 0, SHADER_TEXT_BYTES};
        if (kind == GX_STAGE_VERTEX) gx_transform_write_shader(&key->vertex, &text);
        else gx_tev_write_shader(&key->fragment.tev, 0, &text);
        kinds[texts_count] = kind;
        texts[texts_count++] = text.characters;
      }
    }
    gx_backend->stages_prepare((int)texts_count, kinds, (const char *const *)texts);
    for (unsigned i = 0; i < texts_count; i++) free(texts[i]);
    free(kinds);
    free(texts);
  }
  GxShader *programs_made = malloc((count + 1) * sizeof *programs_made);
  GxRenderState *states = malloc((count + 1) * sizeof *states);
  for (unsigned i = 0; i < count; i++) {
    ProgramKey key;
    memset(&key, 0, sizeof key);
    key.fragment.tev = recipes[i].tev;
    key.vertex = recipes[i].vertex;
    programs_made[i] = program_for(&key);
    states[i] = recipes[i].state;
    if (gx_backend->pipeline_prepare && !gx_backend->pipelines_prepare) gx_backend->pipeline_prepare(programs_made[i], &states[i]);
  }
  if (gx_backend->pipelines_prepare) gx_backend->pipelines_prepare((int)count, programs_made, states);
  free(programs_made);
  free(states);
}

void gx_shader_use(const TevKey *tev, const VertexKey *vertex) {
  static ProgramKey in_use;
  static int anything_used;
  ProgramKey key;
  uint8_t bounding_box = (uint8_t)gx_bounding_box_on;
  if (anything_used && in_use.fragment.bounding_box == bounding_box && !memcmp(&in_use.fragment.tev, tev, sizeof *tev)
      && !memcmp(&in_use.vertex, vertex, sizeof *vertex)) return;
  memset(&key, 0, sizeof key);
  key.fragment.tev = *tev;
  key.fragment.bounding_box = bounding_box;
  key.vertex = *vertex;
  unsigned built_before = built_count;
  unsigned program = program_for(&key);
  // A backend with pipelines notes its recipes as it builds them. One without, such as
  // OpenGL, needs only the program, so it's noted here, the first time it's built, for
  // the next run to build before the first picture.
  if (built_count != built_before && !gx_backend->pipeline_prepare) {
    GxRenderState no_state;
    memset(&no_state, 0, sizeof no_state);
    gx_recipe_note(program, &no_state);
  }
  gx_backend->shader_use(program);
  in_use = key;
  anything_used = 1;
}

void gx_constants_send(int binding, const void *data, size_t bytes) { gx_backend->constants_send(binding, data, bytes); }
