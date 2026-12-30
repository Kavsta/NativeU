// The ubershader (gx_uber.h). Its texts follow gx_tev_write_shader, gx_transform_write_shader and
// gx_light_write_channel expression for expression, with each choice those make while writing taken
// from the key in the block at each pixel or vertex instead. Every choice is the same for all of a
// draw's pixels, so the branches cost little. Registers and made coordinates are separate variables
// picked by small chains rather than arrays, which a GPU may keep in slow memory when indexed.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "gx.h"
#include "gx_backend.h"
#include "gx_uber.h"

int gx_blend_needs_second_output(const TevKey *key);

enum { DEPTH_OFF = 0, DEPTH_FROZEN = 3, IDENTITY_TEXTURE_MATRIX = 60, NORMAL_MATRIX_MASK = 31, VALUES_PER_VECTOR = 4 };

// Where each field of a key sits in the block. The same table packs the block and writes the
// texts' macros that read it, so the two can't disagree.
enum { KIND_TEV, KIND_STAGE, KIND_VERTEX, KIND_COORDINATE };
typedef struct {
  const char *name;
  uint8_t kind, word, shift, bits;
  uint16_t offset;          // In the TevKey, TevStage, VertexKey or CoordinateKey.
  uint8_t count, step, stride;  // An array: `count` values, `step` bits and `stride` bytes apart.
} Field;

#define TEV(name, word, shift, bits, field) {name, KIND_TEV, word, shift, bits, offsetof(TevKey, field), 1, 0, 0}
#define STAGE(name, word, shift, bits, field) {name, KIND_STAGE, word, shift, bits, offsetof(TevStage, field), 1, 0, 0}
#define VERTEX(name, word, shift, bits, field) {name, KIND_VERTEX, word, shift, bits, offsetof(VertexKey, field), 1, 0, 0}
#define COORDINATE(name, shift, bits, field) {name, KIND_COORDINATE, 0, shift, bits, offsetof(CoordinateKey, field), 1, 0, 0}
#define CHANNEL(name, word, shift, bits, half, field) \
  {name, KIND_VERTEX, word, shift, bits, offsetof(VertexKey, half) + offsetof(ChannelKey, field), 2, 16, sizeof(ChannelKey)}

static const Field fields[] = {
  TEV("T_STAGES", 0, 0, 5, stages), TEV("T_ALPHA_TEST", 0, 5, 1, alpha_test), TEV("T_ALPHA_FIRST", 0, 6, 3, alpha_first),
  TEV("T_ALPHA_SECOND", 0, 9, 3, alpha_second), TEV("T_ALPHA_LOGIC", 0, 12, 2, alpha_logic), TEV("T_CONSTANT_ALPHA", 0, 14, 1, constant_alpha),
  TEV("T_WRAP_OUTPUT", 0, 15, 1, wrap_output), TEV("T_NO_COORDINATES", 0, 16, 1, no_coordinates), TEV("T_BUMP_ALPHA", 0, 17, 1, bump_alpha),
  TEV("T_FOG_TYPE", 0, 18, 3, fog_type), TEV("T_FOG_ORTHOGRAPHIC", 0, 21, 1, fog_orthographic), TEV("T_FOG_RANGE", 0, 22, 1, fog_range),
  TEV("T_FOG_NONE", 0, 23, 1, fog_none), TEV("T_LOGIC_HELP", 0, 24, 2, logic_help),
  TEV("T_PROJECTED", 1, 0, 8, projected), TEV("T_BIASED_MAPS", 1, 8, 8, biased_maps), TEV("T_DIAGONAL_MAPS", 1, 16, 8, diagonal_maps),
  {"T_INDIRECT_MAP", KIND_TEV, 2, 0, 3, offsetof(TevKey, indirect_source[0].map), TEV_INDIRECT_SOURCES, 6, sizeof(TevIndirectSource)},
  {"T_INDIRECT_COORDINATE", KIND_TEV, 2, 3, 3, offsetof(TevKey, indirect_source[0].coordinate), TEV_INDIRECT_SOURCES, 6, sizeof(TevIndirectSource)},
  {"T_INDIRECT_SHIFT_S", KIND_TEV, 3, 0, 4, offsetof(TevKey, indirect_source[0].shift_s), TEV_INDIRECT_SOURCES, 8, sizeof(TevIndirectSource)},
  {"T_INDIRECT_SHIFT_T", KIND_TEV, 3, 4, 4, offsetof(TevKey, indirect_source[0].shift_t), TEV_INDIRECT_SOURCES, 8, sizeof(TevIndirectSource)},

  {"S_COLOR_IN", KIND_STAGE, 0, 0, 4, offsetof(TevStage, color_in), 4, 4, 1},
  STAGE("S_COLOR_BIAS", 0, 16, 2, color_bias), STAGE("S_COLOR_SUBTRACT", 0, 18, 1, color_subtract), STAGE("S_COLOR_CLAMP", 0, 19, 1, color_clamp),
  STAGE("S_COLOR_SCALE", 0, 20, 2, color_scale), STAGE("S_COLOR_TARGET", 0, 22, 2, color_target), STAGE("S_KONST_COLOR", 0, 24, 5, konst_color),
  {"S_ALPHA_IN", KIND_STAGE, 1, 0, 3, offsetof(TevStage, alpha_in), 4, 3, 1},
  STAGE("S_ALPHA_BIAS", 1, 12, 2, alpha_bias), STAGE("S_ALPHA_SUBTRACT", 1, 14, 1, alpha_subtract), STAGE("S_ALPHA_CLAMP", 1, 15, 1, alpha_clamp),
  STAGE("S_ALPHA_SCALE", 1, 16, 2, alpha_scale), STAGE("S_ALPHA_TARGET", 1, 18, 2, alpha_target), STAGE("S_KONST_ALPHA", 1, 20, 5, konst_alpha),
  STAGE("S_READS_TEXTURE", 2, 0, 1, reads_texture), STAGE("S_TEXTURE_ON", 2, 1, 1, texture_on), STAGE("S_MAP", 2, 2, 3, map),
  STAGE("S_COORDINATE", 2, 5, 3, coordinate), STAGE("S_READS_RASTER", 2, 8, 1, reads_raster), STAGE("S_RASTER", 2, 9, 3, raster),
  STAGE("S_TEXTURE_SWAP", 2, 12, 8, texture_swap), STAGE("S_RASTER_SWAP", 2, 20, 8, raster_swap),
  STAGE("S_INDIRECT", 3, 0, 1, indirect), STAGE("S_INDIRECT_USED", 3, 1, 1, indirect_used), STAGE("S_INDIRECT_READ", 3, 2, 1, indirect_read),
  STAGE("S_INDIRECT_FETCH", 3, 3, 2, indirect_fetch), STAGE("S_INDIRECT_FORMAT", 3, 5, 2, indirect_format), STAGE("S_INDIRECT_BIAS", 3, 7, 3, indirect_bias),
  STAGE("S_INDIRECT_MATRIX", 3, 10, 2, indirect_matrix), STAGE("S_INDIRECT_KIND", 3, 12, 2, indirect_kind), STAGE("S_BUMP_ALPHA", 3, 14, 2, bump_alpha),
  STAGE("S_WRAP_S", 3, 16, 3, wrap_s), STAGE("S_WRAP_T", 3, 19, 3, wrap_t), STAGE("S_ADD_PREVIOUS", 3, 22, 1, add_previous),

  VERTEX("V_COORDINATES_READ", 0, 0, 8, coordinates_read), VERTEX("V_COORDINATES_MADE", 0, 8, 8, coordinates_made),
  VERTEX("V_COORDINATES_PROJECTED", 0, 16, 8, coordinates_projected), VERTEX("V_CHANNELS_READ", 0, 24, 2, channels_read),
  VERTEX("V_CHANNELS_USED", 0, 26, 2, channels_used), VERTEX("V_CHANNELS_ZERO", 0, 28, 2, channels_zero), VERTEX("V_HAS_NORMAL", 0, 30, 1, has_normal),
  VERTEX("V_EXPANDED", 0, 31, 1, expanded),
  VERTEX("V_NORMALS_PRESENT", 1, 0, 2, normals_present), VERTEX("V_EMBOSSED", 1, 2, 1, embossed), VERTEX("V_USES_LIGHTS", 1, 3, 1, uses_lights),
  VERTEX("V_POST_MATRICES", 1, 4, 1, post_matrices),
  CHANNEL("C_VERTEX_BASE", 2, 0, 1, color, vertex_base), CHANNEL("C_LIT", 2, 1, 1, color, lit), CHANNEL("C_VERTEX_START", 2, 2, 1, color, vertex_start),
  CHANNEL("C_DIFFUSE", 2, 3, 2, color, diffuse), CHANNEL("C_ATTENUATION", 2, 5, 2, color, attenuation), CHANNEL("C_LIGHTS", 2, 7, 8, color, lights),
  CHANNEL("A_VERTEX_BASE", 3, 0, 1, alpha, vertex_base), CHANNEL("A_LIT", 3, 1, 1, alpha, lit), CHANNEL("A_VERTEX_START", 3, 2, 1, alpha, vertex_start),
  CHANNEL("A_DIFFUSE", 3, 3, 2, alpha, diffuse), CHANNEL("A_ATTENUATION", 3, 5, 2, alpha, attenuation), CHANNEL("A_LIGHTS", 3, 7, 8, alpha, lights),

  COORDINATE("K_GENERATED", 0, 1, generated), COORDINATE("K_FROM_COLOR", 1, 2, from_color), COORDINATE("K_SOURCE", 3, 4, source),
  COORDINATE("K_PROJECTED", 7, 1, projected), COORDINATE("K_NORMALIZED", 8, 1, normalized), COORDINATE("K_KEEPS_Z", 9, 1, keeps_z),
  COORDINATE("K_THIRD_VARIES", 10, 1, third_varies), COORDINATE("K_EMBOSS", 11, 1, emboss), COORDINATE("K_EMBOSS_SOURCE", 12, 3, emboss_source),
  COORDINATE("K_EMBOSS_LIGHT", 15, 3, emboss_light),
};
enum { FIELD_COUNT = sizeof fields / sizeof fields[0] };

// Packs the fields of one kind from `from` into `words`. 0 if a value doesn't fit its bits.
static int pack_kind(int kind, const void *from, uint32_t *words) {
  for (int f = 0; f < FIELD_COUNT; f++) {
    const Field *field = &fields[f];
    if (field->kind != kind) continue;
    for (int i = 0; i < field->count; i++) {
      uint32_t value = ((const uint8_t *)from)[field->offset + i * field->stride];
      if (value >> field->bits) return 0;
      words[field->word] |= value << (field->shift + i * field->step);
    }
  }
  return 1;
}

static int pack_tev(const TevKey *key, GxUberBlock *out) {
  if (!key->stages || key->stages > MAX_STAGES) return 0;
  if (!pack_kind(KIND_TEV, key, out->tev)) return 0;
  for (int i = 0; i < key->stages; i++) {
    if (!pack_kind(KIND_STAGE, &key->stage[i], out->stage[i])) return 0;
  }
  return 1;
}

static int pack_vertex(const VertexKey *key, GxUberBlock *out) {
  if (!pack_kind(KIND_VERTEX, key, out->vertex)) return 0;
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) {
    if (!pack_kind(KIND_COORDINATE, &key->coordinate[i], &out->coordinate[i])) return 0;
  }
  return 1;
}

int gx_uber_pack(const TevKey *tev, const VertexKey *vertex, GxUberBlock *out) {
  memset(out, 0, sizeof *out);
  return pack_tev(tev, out) && pack_vertex(vertex, out);
}

int gx_uber_variant_valid(int variant) {
  return variant >= 0 && variant < GX_UBER_VARIANTS && !((variant & GX_UBER_EARLY) && (variant & GX_UBER_FROZEN));
}

int gx_uber_fragment_variant(const TevKey *key) {
  GxUberBlock block;
  if (key->depth_mode != DEPTH_OFF && key->depth_mode != DEPTH_FROZEN) return -1;  // Depth from a texture.
  memset(&block, 0, sizeof block);
  if (!pack_tev(key, &block)) return -1;
  int variant = (key->early_depth ? GX_UBER_EARLY : 0) | (gx_blend_needs_second_output(key) ? GX_UBER_DUAL : 0) |
                (key->depth_mode == DEPTH_FROZEN ? GX_UBER_FROZEN : 0);
  return gx_uber_variant_valid(variant) ? variant : -1;
}

int gx_uber_vertex_ok(const VertexKey *key) {
  GxUberBlock block;
  memset(&block, 0, sizeof block);
  return pack_vertex(key, &block);
}

// ---- the texts ----

static void add_macros(ShaderText *text, int vertex) {
  for (int f = 0; f < FIELD_COUNT; f++) {
    const Field *field = &fields[f];
    int is_vertex = field->kind == KIND_VERTEX || field->kind == KIND_COORDINATE;
    if (is_vertex != vertex) continue;
    char word[64];
    if (field->kind == KIND_TEV) snprintf(word, sizeof word, "uber_tev.%c", "xyzw"[field->word]);
    else if (field->kind == KIND_STAGE) snprintf(word, sizeof word, "(s).%c", "xyzw"[field->word]);
    else if (field->kind == KIND_VERTEX) snprintf(word, sizeof word, "uber_vertex.%c", "xyzw"[field->word]);
    else snprintf(word, sizeof word, "uber_coordinate[int(i) >> 2][int(i) & 3]");
    const char *arguments = field->kind == KIND_STAGE ? (field->count > 1 ? "(s, i)" : "(s)") : field->kind == KIND_COORDINATE || field->count > 1 ? "(i)" : "";
    if (field->count > 1) {
      gx_text_add(text, "#define %s%s ((%s >> (%d + int(i) * %d)) & %uu)\n", field->name, arguments, word, field->shift, field->step, (1u << field->bits) - 1);
    } else {
      gx_text_add(text, "#define %s%s ((%s >> %d) & %uu)\n", field->name, arguments, word, field->shift, (1u << field->bits) - 1);
    }
  }
}

static void add_block(ShaderText *text) {
  gx_text_add(text, "GX_BLOCK(%d) uniform UberKey { uvec4 uber_tev; uvec4 uber_stage[%d]; uvec4 uber_vertex; uvec4 uber_coordinate[%d]; };\n",
              CONSTANTS_UBER, MAX_STAGES, MAX_TEXTURE_MAPS / VALUES_PER_VECTOR);
}

// Each map its own sampler, picked by a switch: one way of sampling each, as gx_tev.c's add_stage has them.
static void add_sampling(ShaderText *text) {
  static const struct { const char *name, *parameters, *call; } ways[] = {
    {"sample_plain", "vec2 uv", "texture(map%d, uv)"},
    {"sample_biased", "vec2 uv, float bias", "texture(map%d, uv, bias)"},
    {"sample_slopes", "vec2 uv, vec2 dx, vec2 dy", "textureGrad(map%d, uv, dx, dy)"},
    {"sample_level0", "vec2 uv", "textureLod(map%d, uv, 0.0)"},
  };
  for (unsigned w = 0; w < sizeof ways / sizeof ways[0]; w++) {
    gx_text_add(text, "vec4 %s(uint m, %s) {\n  switch (m) {\n", ways[w].name, ways[w].parameters);
    for (int map = 0; map < MAX_TEXTURE_MAPS; map++) {
      gx_text_add(text, "  case %du: return ", map);
      gx_text_add(text, ways[w].call, map);
      gx_text_add(text, ";\n");
    }
    gx_text_add(text, "  }\n  return vec4(0.0);\n}\n");
  }
}

static const char fragment_functions[] =
  "vec4 R0, R1, R2, R3;\n"
  "vec4 reg_get(uint i) { return i == 0u ? R0 : i == 1u ? R1 : i == 2u ? R2 : R3; }\n"
  "void reg_set_rgb(uint i, vec3 v) { if (i == 0u) R0.rgb = v; else if (i == 1u) R1.rgb = v; else if (i == 2u) R2.rgb = v; else R3.rgb = v; }\n"
  "void reg_set_a(uint i, float v) { if (i == 0u) R0.a = v; else if (i == 1u) R1.a = v; else if (i == 2u) R2.a = v; else R3.a = v; }\n"
  // The third value divides at each pixel, only for the coordinates that need it (gx_tev.c).
  "vec2 uv_of(uint c) {\n"
  "  if (T_NO_COORDINATES != 0u) return vec2(0.0);\n"
  "  vec3 v = c == 0u ? v_uv0 : c == 1u ? v_uv1 : c == 2u ? v_uv2 : c == 3u ? v_uv3 : c == 4u ? v_uv4 : c == 5u ? v_uv5 : c == 6u ? v_uv6 : v_uv7;\n"
  "  if (((T_PROJECTED >> c) & 1u) != 0u) return v.z != 0.0 ? v.xy / v.z : v.xy;\n"
  "  return v.xy;\n"
  "}\n"
  "vec4 swizzled(vec4 v, uint swap) { return vec4(v[swap & 3u], v[(swap >> 2) & 3u], v[(swap >> 4) & 3u], v[(swap >> 6) & 3u]); }\n"
  "float konst_fraction(uint select) { return select == 0u ? 1.0 : float(8u - select) / 8.0; }\n"
  "float wrapped(float value, uint mode) { return mode == 0u ? value : mode >= 6u ? 0.0 : mod(value, float(512u >> mode)); }\n"
  "vec3 color_input(uint n, vec4 T, vec4 C, vec3 K) {\n"
  "  if (n < 8u) { vec4 r = reg_get(n >> 1); return (n & 1u) != 0u ? vec3(r.a) : r.rgb; }\n"
  "  if (n == 8u) return T.rgb;\n  if (n == 9u) return vec3(T.a);\n  if (n == 10u) return C.rgb;\n  if (n == 11u) return vec3(C.a);\n"
  "  if (n == 12u) return vec3(1.0);\n  if (n == 13u) return vec3(0.5);\n  if (n == 14u) return K;\n  return vec3(0.0);\n"
  "}\n"
  "float alpha_input(uint n, vec4 T, vec4 C, float KA) {\n"
  "  if (n < 4u) return reg_get(n).a;\n"
  "  return n == 4u ? T.a : n == 5u ? C.a : n == 6u ? KA : 0.0;\n"
  "}\n"
  // A compare stage's numbers: what was its scale says how many channels make them up.
  "int compared(ivec4 v, uint mode) { return mode == 0u ? v.r : mode == 1u ? v.r + v.g * 256 : v.r + v.g * 256 + v.b * 65536; }\n"
  "bool alpha_passes(uint mode, float reference, float a) {\n"
  "  if (mode == 0u) return false;\n  if (mode == 1u) return a < reference;\n  if (mode == 2u) return abs(a - reference) < 0.002;\n"
  "  if (mode == 3u) return a <= reference;\n  if (mode == 4u) return a > reference;\n  if (mode == 5u) return abs(a - reference) >= 0.002;\n"
  "  if (mode == 6u) return a >= reference;\n  return true;\n"
  "}\n";

// One stage, as gx_tev.c's add_stage (and add_indirect_coordinate, add_indirect_read) writes it.
static const char fragment_stages[] =
  "  for (uint i = 0u; i < T_STAGES; i++) {\n"
  "    uvec4 s = uber_stage[i];\n"
  "    if (S_INDIRECT(s) != 0u) {\n"
  "      uint c = S_COORDINATE(s);\n"
  "      vec2 scaled = uv_of(c) * map_size[c].zw, texels = scaled;\n"
  "      texels.x = wrapped(texels.x, S_WRAP_S(s));\n"
  "      texels.y = wrapped(texels.y, S_WRAP_T(s));\n"
  "      if (S_INDIRECT_READ(s) != 0u) {\n"
  "        uint f = S_INDIRECT_FETCH(s), source_map = T_INDIRECT_MAP(f), source_uv = T_INDIRECT_COORDINATE(f), format = S_INDIRECT_FORMAT(s);\n"
  "        vec2 fetch_at = uv_of(source_uv) * map_size[source_uv].zw / vec2(float(1u << T_INDIRECT_SHIFT_S(f)), float(1u << T_INDIRECT_SHIFT_T(f))) / map_size[source_map].xy;\n"
  "        ivec3 bytes = ivec3(floor(sample_plain(source_map, fetch_at).abg * 255.0 + 0.5));\n"
  "        uint bump = S_BUMP_ALPHA(s);\n"
  "        if (bump != 0u) bump_alpha = (bytes[bump - 1u] << (format == 0u ? 0 : 6 - int(format))) & 248;\n"
  "        if (S_INDIRECT_MATRIX(s) != 0u) {\n"
  "          float bias = format == 0u ? -128.0 : 1.0;\n"
  "          uint which = S_INDIRECT_BIAS(s), matrix = S_INDIRECT_MATRIX(s) - 1u, kind = S_INDIRECT_KIND(s);\n"
  "          vec3 values = vec3(bytes >> (format == 0u ? 0 : int(format) + 2)) + vec3((which & 1u) != 0u ? bias : 0.0, (which & 2u) != 0u ? bias : 0.0, (which & 4u) != 0u ? bias : 0.0);\n"
  "          if (kind == 0u) texels += vec2(dot(indirect_row_s[matrix].xyz, values), dot(indirect_row_t[matrix].xyz, values));\n"
  "          else texels += scaled * (kind == 1u ? values.x : values.y) / 256.0 * indirect_row_s[matrix].w;\n"
  "        }\n"
  "      }\n"
  "      stepped = S_ADD_PREVIOUS(s) != 0u ? stepped + texels : texels;\n"
  "    }\n"
  "    vec4 T = vec4(0.0);\n"
  "    uint m = S_MAP(s);\n"
  "    if (S_TEXTURE_ON(s) != 0u) {\n"
  "      vec2 uv = uv_of(S_COORDINATE(s));\n"
  "      bool biased = ((T_BIASED_MAPS >> m) & 1u) != 0u;\n"
  "      if (S_INDIRECT_USED(s) != 0u) {\n"
  "        T = sample_level0(m, stepped / map_size[m].xy);\n"
  "      } else if (((T_DIAGONAL_MAPS >> m) & 1u) != 0u) {\n"
  "        vec2 D = abs(dFdx(uv)) + abs(dFdy(uv));\n"
  "        if (biased) D *= exp2(map_bias[m >> 2][m & 3u]);\n"
  "        T = sample_slopes(m, uv, vec2(D.x, 0.0), vec2(0.0, D.y));\n"
  "      } else if (biased) {\n"
  "        T = sample_biased(m, uv, map_bias[m >> 2][m & 3u]);\n"
  "      } else {\n"
  "        T = sample_plain(m, uv);\n"
  "      }\n"
  "      T = swizzled(T, S_TEXTURE_SWAP(s));\n"
  "    } else if (S_READS_TEXTURE(s) != 0u) {\n"
  "      T = vec4(T_NO_COORDINATES != 0u ? 0.0 : 1.0);\n"
  "    }\n"
  "    vec4 C = vec4(0.0);\n"
  "    if (S_READS_RASTER(s) != 0u) {\n"
  "      uint r = S_RASTER(s);\n"
  "      if (r == 5u) C = vec4(float(bump_alpha) / 255.0);\n"
  "      else if (r == 6u) C = vec4(float(bump_alpha | (bump_alpha >> 5)) / 255.0);\n"
  "      else if (r < 2u) C = swizzled(r == 0u ? v_color0 : v_color1, S_RASTER_SWAP(s));\n"
  "    }\n"
  "    uint kc = S_KONST_COLOR(s), ka = S_KONST_ALPHA(s);\n"
  "    vec3 K = kc < 8u ? vec3(konst_fraction(kc)) : kc < 16u ? konst[kc & 3u].rgb : vec3(konst[kc & 3u][(kc - 16u) >> 2]);\n"
  "    float KA = ka < 8u ? konst_fraction(ka) : ka < 16u ? konst[ka & 3u].a : konst[ka & 3u][(ka - 16u) >> 2];\n"
  "    vec3 ca = color_input(S_COLOR_IN(s, 0), T, C, K), cb = color_input(S_COLOR_IN(s, 1), T, C, K);\n"
  "    vec3 cc = color_input(S_COLOR_IN(s, 2), T, C, K), cd = color_input(S_COLOR_IN(s, 3), T, C, K);\n"
  "    float aa = alpha_input(S_ALPHA_IN(s, 0), T, C, KA), ab = alpha_input(S_ALPHA_IN(s, 1), T, C, KA);\n"
  "    float ac = alpha_input(S_ALPHA_IN(s, 2), T, C, KA), ad = alpha_input(S_ALPHA_IN(s, 3), T, C, KA);\n"
  "    uint color_bias = S_COLOR_BIAS(s), alpha_bias = S_ALPHA_BIAS(s);\n"
  "    vec3 color;\n"
  "    float alpha;\n"
  "    ivec4 ia = ivec4(floor(vec4(ca, aa) * 255.0 + 0.5)) & 255, ib = ivec4(floor(vec4(cb, ab) * 255.0 + 0.5)) & 255;\n"
  "    ivec4 ic = ivec4(floor(vec4(cc, ac) * 255.0 + 0.5)) & 255;\n"
  "    if (color_bias == 3u) {\n"
  "      uint mode = S_COLOR_SCALE(s);\n"
  "      bool same = S_COLOR_SUBTRACT(s) != 0u;\n"
  "      if (mode == 3u) color = cd + vec3(same ? equal(ia.rgb, ib.rgb) : greaterThan(ia.rgb, ib.rgb)) * vec3(ic.rgb) / 255.0;\n"
  "      else color = cd + ((same ? compared(ia, mode) == compared(ib, mode) : compared(ia, mode) > compared(ib, mode)) ? vec3(ic.rgb) / 255.0 : vec3(0.0));\n"
  "    } else {\n"
  "      vec3 mixed = mix(ca, cb, cc);\n"
  "      color = (cd + (S_COLOR_SUBTRACT(s) != 0u ? -mixed : mixed) + (color_bias == 1u ? 0.5 : color_bias == 2u ? -0.5 : 0.0)) * scale_of(S_COLOR_SCALE(s));\n"
  "    }\n"
  "    if (alpha_bias == 3u) {\n"
  "      uint mode = S_ALPHA_SCALE(s);\n"
  "      bool same = S_ALPHA_SUBTRACT(s) != 0u;\n"
  "      bool passes = mode == 3u ? (same ? ia.a == ib.a : ia.a > ib.a) : (same ? compared(ia, mode) == compared(ib, mode) : compared(ia, mode) > compared(ib, mode));\n"
  "      alpha = ad + (passes ? float(ic.a) / 255.0 : 0.0);\n"
  "    } else {\n"
  "      float mixed = mix(aa, ab, ac);\n"
  "      alpha = (ad + (S_ALPHA_SUBTRACT(s) != 0u ? -mixed : mixed) + (alpha_bias == 1u ? 0.5 : alpha_bias == 2u ? -0.5 : 0.0)) * scale_of(S_ALPHA_SCALE(s));\n"
  "    }\n"
  "    reg_set_rgb(S_COLOR_TARGET(s), S_COLOR_CLAMP(s) != 0u ? clamp(color, 0.0, 1.0) : clamp(color, -1024.0 / 255.0, 1023.0 / 255.0));\n"
  "    reg_set_a(S_ALPHA_TARGET(s), S_ALPHA_CLAMP(s) != 0u ? clamp(alpha, 0.0, 1.0) : clamp(alpha, -1024.0 / 255.0, 1023.0 / 255.0));\n"
  "  }\n";

void gx_uber_write_fragment(int variant, ShaderText *text) {
  if (variant & GX_UBER_EARLY) gx_text_add(text, "#ifdef GX_EARLY_TESTS\nlayout(early_fragment_tests) in;\n#endif\n");
  gx_text_add(text,
    "GX_BLOCK(%d) uniform PixelValues {\n"
    "  vec4 reg[4]; vec4 konst[4]; vec4 alpha_settings;\n"
    "  vec4 indirect_row_s[%d]; vec4 indirect_row_t[%d]; vec4 map_size[%d]; vec4 map_bias[%d];\n"
    "  vec4 fog_color, fog_settings, fog_range_center; vec4 fog_range_k[3];\n};\n",
    CONSTANTS_PIXEL, TEV_INDIRECT_MATRICES, TEV_INDIRECT_MATRICES, MAX_TEXTURE_MAPS, MAX_TEXTURE_MAPS / 4);
  add_block(text);
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) {
    gx_text_add(text, "GX_MAP(%d) uniform sampler2D map%d;\n", i, i);
    gx_text_add(text, "GX_VARYING(%d) in vec3 v_uv%d;\n", GX_VARYING_UV + i, i);
  }
  for (int i = 0; i < 2; i++) gx_text_add(text, "GX_VARYING(%d) in vec4 v_color%d;\n", GX_VARYING_COLOR + i, i);
  gx_text_add(text, "layout(location = 0, index = 0) out vec4 out_color;\n");
  if (variant & GX_UBER_DUAL) {
    gx_text_add(text, "#ifdef GX_NO_DUAL_SOURCE\nvec4 blend_alpha;\n#else\nlayout(location = 0, index = 1) out vec4 blend_alpha;\n#endif\n");
  } else {
    gx_text_add(text, "vec4 blend_alpha;\n");
  }
  add_macros(text, 0);
  add_sampling(text);
  gx_text_add(text, "%s", fragment_functions);
  gx_text_add(text, "float scale_of(uint scale) { return scale == 1u ? 2.0 : scale == 2u ? 4.0 : scale == 3u ? 0.5 : 1.0; }\n");
  gx_text_add(text, "void main() {\n  R0 = reg[0], R1 = reg[1], R2 = reg[2], R3 = reg[3];\n  vec2 stepped = vec2(0.0);\n  int bump_alpha = 0;\n");
  gx_text_add(text, "%s", fragment_stages);
  gx_text_add(text,
    "  uvec4 last = uber_stage[T_STAGES - 1u];\n"
    "  vec4 result = vec4(reg_get(S_COLOR_TARGET(last)).rgb, reg_get(S_ALPHA_TARGET(last)).a);\n"
    "  if (T_WRAP_OUTPUT != 0u) result = vec4(ivec4(floor(result * 255.0 + 0.5)) & 255) / 255.0;\n"
    "  if (T_ALPHA_TEST != 0u) {\n"
    "    bool first = alpha_passes(T_ALPHA_FIRST, alpha_settings.x, result.a), second = alpha_passes(T_ALPHA_SECOND, alpha_settings.y, result.a);\n"
    "    uint logic = T_ALPHA_LOGIC;\n"
    "    if (!(logic == 0u ? first && second : logic == 1u ? first || second : logic == 2u ? first != second : first == second)) discard;\n"
    "  }\n"
    "  blend_alpha = result;\n"
    "  if (T_CONSTANT_ALPHA != 0u) result.a = alpha_settings.z;\n");
  if (variant & GX_UBER_FROZEN) {
    gx_text_add(text, "  gl_FragDepth = clamp(alpha_settings.w + fog_range_center.z * gl_FragCoord.x + fog_range_center.w * gl_FragCoord.y, 0.0, 1.0);\n");
  }
  // Fog as gx_tev.c's add_fog: with none proven, the colors are still made whole numbers.
  gx_text_add(text, "  if (T_FOG_TYPE != 0u && T_FOG_NONE != 0u) {\n    result.rgb = floor(result.rgb * 255.0 + 0.5) / 255.0;\n  } else if (T_FOG_TYPE != 0u) {\n");
  if (variant & GX_UBER_FROZEN) gx_text_add(text, "    int fog_depth = int(gl_FragDepth * 16777215.0 + 0.5);\n");
  else gx_text_add(text, "    int fog_depth = clamp(int(gl_FragCoord.z * 16777216.0), 0, 0xffffff);\n");
  gx_text_add(text,
    "    float fog_distance = T_FOG_ORTHOGRAPHIC != 0u ? fog_settings.x * float(fog_depth) / 16777216.0\n"
    "                                                   : fog_settings.x * 16777216.0 / float(int(fog_settings.z) - (fog_depth >> int(fog_settings.w)));\n"
    "    if (T_FOG_RANGE != 0u) {\n"
    "      float fog_offset = (gl_FragCoord.x / %.4f - fog_range_center.x) / fog_range_center.y;\n"
    "      float fog_index = clamp(9.0 - abs(fog_offset) * 9.0, 0.0, 9.0);\n"
    "      int fog_lower = int(fog_index), fog_upper = min(fog_lower + 1, 9);\n"
    "      float fog_k = mix(fog_range_k[fog_lower >> 2][fog_lower & 3], fog_range_k[fog_upper >> 2][fog_upper & 3], fract(fog_index));\n"
    "      fog_distance *= sqrt(fog_offset * fog_offset + fog_k * fog_k) / fog_k;\n"
    "    }\n"
    "    float fog = clamp(fog_distance - fog_settings.y, 0.0, 1.0);\n"
    "    uint fog_type = T_FOG_TYPE;\n"
    "    if (fog_type == 4u) fog = 1.0 - exp2(-8.0 * fog);\n"
    "    else if (fog_type == 5u) fog = 1.0 - exp2(-8.0 * fog * fog);\n"
    "    else if (fog_type == 6u) fog = exp2(-8.0 * (1.0 - fog));\n"
    "    else if (fog_type == 7u) fog = exp2(-8.0 * (1.0 - fog) * (1.0 - fog));\n"
    "    int fog_amount = int(round(fog * 256.0));\n"
    "    ivec3 fogged = (ivec3(floor(result.rgb * 255.0 + 0.5)) * (256 - fog_amount) + ivec3(fog_color.rgb) * fog_amount) >> 8;\n"
    "    result.rgb = vec3(fogged) / 255.0;\n"
    "  }\n", (double)gx_scale_numerator / gx_scale_denominator);
  // Logic operations' help, after fog, leaving a constant output alpha alone (gx_tev.c).
  gx_text_add(text,
    "  uint help = T_LOGIC_HELP;\n"
    "  if (help != 0u) {\n"
    "    vec4 helped = help == 3u ? 1.0 - clamp(result, 0.0, 1.0) : vec4(help == 1u ? 0.0 : 1.0);\n"
    "    result = T_CONSTANT_ALPHA != 0u ? vec4(helped.rgb, result.a) : helped;\n"
    "  }\n"
    "  out_color = result;\n}\n");
}

// The vertex ubershader: gx_transform_write_shader with every input there, and every output written.
static const char vertex_functions[] =
  "vec3 made0, made1, made2, made3, made4, made5, made6, made7;\n"
  "vec3 made_get(uint i) { return i == 0u ? made0 : i == 1u ? made1 : i == 2u ? made2 : i == 3u ? made3 : i == 4u ? made4 : i == 5u ? made5 : i == 6u ? made6 : made7; }\n"
  "void made_set(uint i, vec3 v) {\n"
  "  if (i == 0u) made0 = v; else if (i == 1u) made1 = v; else if (i == 2u) made2 = v; else if (i == 3u) made3 = v;\n"
  "  else if (i == 4u) made4 = v; else if (i == 5u) made5 = v; else if (i == 6u) made6 = v; else made7 = v;\n"
  "}\n"
  "vec2 uv_input(uint i) { return i == 0u ? a_uv0 : i == 1u ? a_uv1 : i == 2u ? a_uv2 : i == 3u ? a_uv3 : i == 4u ? a_uv4 : i == 5u ? a_uv5 : i == 6u ? a_uv6 : a_uv7; }\n"
  "uint matrix_slot(uint slot) { uvec4 group = slot < 4u ? a_matrices0 : slot < 8u ? a_matrices1 : a_matrices2; return group[slot & 3u]; }\n"
  // One channel's color (alpha: its alpha word) as gx_light.c's add_components, all four components.
  "vec4 channel(uint ch, bool alpha, vec4 vertex_color, vec3 view, vec3 normal) {\n"
  "  bool vertex_base = (alpha ? A_VERTEX_BASE(ch) : C_VERTEX_BASE(ch)) != 0u;\n"
  "  vec4 base = vertex_base ? vertex_color : material[ch];\n"
  "  if ((alpha ? A_LIT(ch) : C_LIT(ch)) == 0u) return base;\n"
  "  vec4 light = (alpha ? A_VERTEX_START(ch) : C_VERTEX_START(ch)) != 0u ? vertex_color : ambient[ch];\n"
  "  int diffuse = int(alpha ? A_DIFFUSE(ch) : C_DIFFUSE(ch)), attenuation = int(alpha ? A_ATTENUATION(ch) : C_ATTENUATION(ch));\n"
  "  uint lit_by = alpha ? A_LIGHTS(ch) : C_LIGHTS(ch);\n"
  "  for (int i = 0; i < 8; i++) {\n"
  "    if (((lit_by >> i) & 1u) != 0u) light += lights[i].color * light_strength(i, diffuse, attenuation, view, normal);\n"
  "  }\n"
  "  return base * clamp(light, 0.0, 1.0);\n"
  "}\n";

void gx_uber_write_vertex(ShaderText *text) {
  gx_text_add(text, "layout(location=%d) in vec3 a_position;\nlayout(location=%d) in vec3 a_normal;\n", ATTRIBUTE_POSITION, ATTRIBUTE_NORMAL);
  for (int channel = 0; channel < 2; channel++) gx_text_add(text, "layout(location=%d) in vec4 a_color%d;\n", ATTRIBUTE_COLOR + channel, channel);
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) gx_text_add(text, "layout(location=%d) in vec2 a_uv%d;\n", ATTRIBUTE_UV + i, i);
  for (int i = 0; i < ATTRIBUTE_MATRIX_GROUPS; i++) gx_text_add(text, "layout(location=%d) in uvec4 a_matrices%d;\n", ATTRIBUTE_MATRICES + i, i);
  gx_text_add(text, "GX_BLOCK(%d) uniform DrawValues { vec4 projection[4]; vec4 material[2]; vec4 ambient[2]; ivec4 post_index[2]; vec4 cached_normal, cached_tangent, cached_binormal; vec4 expand_size; };\n", CONSTANTS_DRAW);
  gx_text_add(text, "GX_BLOCK(%d) uniform Matrices { vec4 matrix_rows[66]; };\n", CONSTANTS_MATRICES);
  gx_text_add(text, "GX_BLOCK(%d) uniform PostMatrices { vec4 post_rows[66]; };\n", CONSTANTS_POST);
  gx_text_add(text, "GX_BLOCK(%d) uniform NormalMatrices { vec4 normal_rows[66]; };\n", CONSTANTS_NORMALS);
  add_block(text);
  for (int i = 0; i < MAX_TEXTURE_MAPS; i++) gx_text_add(text, "GX_VARYING(%d) out vec3 v_uv%d;\n", GX_VARYING_UV + i, i);
  for (int channel = 0; channel < 2; channel++) gx_text_add(text, "GX_VARYING(%d) out vec4 v_color%d;\n", GX_VARYING_COLOR + channel, channel);
  add_macros(text, 1);
  gx_text_add(text, "vec3 unit(vec3 v) { float length_of_v = length(v); return length_of_v > 0.0 ? v / length_of_v : v; }\n");
  gx_light_write_functions(text);
  gx_text_add(text, "#define TANGENT_READ vec3(a_uv%d, a_uv%d.x)\n#define BINORMAL_READ vec3(a_uv%d.y, a_uv%d)\n",
              VERTEX_NORMALS_UV, VERTEX_NORMALS_UV + 1, VERTEX_NORMALS_UV + 1, VERTEX_NORMALS_UV + 2);
  gx_text_add(text, "uint normal_matrix;\nvec3 turned_normal(vec3 v) {\n"
                    "  return vec3(dot(normal_rows[normal_matrix].xyz, v), dot(normal_rows[normal_matrix + 1u].xyz, v), dot(normal_rows[normal_matrix + 2u].xyz, v));\n}\n");
  gx_text_add(text, "%s", vertex_functions);
  gx_text_add(text,
    "void main() {\n"
    "  int matrix = int(matrix_slot(%du));\n"
    "  vec4 object = vec4(a_position, 1.0);\n"
    "  vec4 view = vec4(dot(matrix_rows[matrix], object), dot(matrix_rows[matrix + 1], object), dot(matrix_rows[matrix + 2], object), 1.0);\n"
    "  vec4 clip = vec4(dot(projection[0], view), dot(projection[1], view), dot(projection[2], view), dot(projection[3], view));\n"
    "  if (clip.z < -clip.w && clip.z > -clip.w * 1.000001) clip.z = -clip.w;\n"
    "  if (clip.z > 0.0 && clip.z < clip.w * 0.000001) clip.z = 0.0;\n"
    "  gl_Position = vec4(clip.xy, GX_DEPTH(clip.z, clip.w), clip.w);\n"
    "  if (V_EXPANDED != 0u) {\n"
    "    uint corner = a_matrices%d.%c;\n"
    "    gl_Position.xy += (vec2(float(corner & 3u), float((corner >> 2) & 3u)) - 1.0) * expand_size.xy * gl_Position.w;\n"
    "  }\n"
    "  vec3 normal = vec3(0.0);\n"
    "  normal_matrix = 0u;\n"
    "  if (V_HAS_NORMAL != 0u) {\n"
    "    normal_matrix = uint(matrix) & %du;\n"
    "    normal = unit(turned_normal(V_NORMALS_PRESENT != 0u ? a_normal : cached_normal.xyz));\n"
    "  }\n"
    "  vec4 color0 = vec4(0.0), color1 = vec4(0.0);\n"
    "  if ((V_CHANNELS_USED & 1u) != 0u) color0 = vec4(channel(0u, false, a_color0, view.xyz, normal).rgb, channel(0u, true, a_color0, view.xyz, normal).a);\n"
    "  if ((V_CHANNELS_USED & 2u) != 0u) color1 = vec4(channel(1u, false, a_color1, view.xyz, normal).rgb, channel(1u, true, a_color1, view.xyz, normal).a);\n"
    "  made0 = made1 = made2 = made3 = made4 = made5 = made6 = made7 = vec3(0.0);\n"
    "  for (uint i = 0u; i < %du; i++) {\n"
    "    if (((V_COORDINATES_MADE >> i) & 1u) == 0u) continue;\n"
    "    vec3 result;\n"
    "    if (K_GENERATED(i) == 0u) {\n"
    "      result = vec3(0.0, 0.0, 1.0);\n"
    "    } else if (K_FROM_COLOR(i) != 0u) {\n"
    "      result = vec3((K_FROM_COLOR(i) == 1u ? color0 : color1).rg, 1.0);\n"
    "    } else if (K_EMBOSS(i) != 0u) {\n"
    "      bool stored = V_NORMALS_PRESENT == 3u;\n"
    "      vec3 to_light = unit(lights[K_EMBOSS_LIGHT(i)].position.xyz - view.xyz);\n"
    "      vec3 along = turned_normal(stored ? TANGENT_READ : cached_tangent.xyz), across = turned_normal(stored ? BINORMAL_READ : cached_binormal.xyz);\n"
    "      result = made_get(K_EMBOSS_SOURCE(i)) + vec3(dot(to_light, along), dot(to_light, across), 0.0);\n"
    "    } else {\n"
    "      uint source = K_SOURCE(i);\n"
    "      vec4 from_value = source == 0u ? vec4(a_position, 1.0) : source == 1u ? vec4(a_normal, 1.0) : source == 3u ? vec4(TANGENT_READ, 1.0)\n"
    "                      : source == 4u ? vec4(BINORMAL_READ, 1.0) : source >= 5u && source < 13u ? vec4(uv_input(source - 5u), 1.0, 1.0) : vec4(0.0, 0.0, 1.0, 1.0);\n"
    "      if (K_KEEPS_Z(i) == 0u) from_value.z = 1.0;\n"
    "      bool projected = K_PROJECTED(i) != 0u;\n"
    "      result = vec3(from_value.xy, projected ? from_value.z : 1.0);\n"
    "      int index = int(matrix_slot(%du + i));\n"
    "      if (index != %d) {\n"
    "        result.x = dot(matrix_rows[index], from_value);\n"
    "        result.y = dot(matrix_rows[index + 1], from_value);\n"
    "        if (projected) result.z = dot(matrix_rows[index + 2], from_value);\n"
    "      }\n"
    "      if (V_POST_MATRICES != 0u) {\n"
    "        if (K_NORMALIZED(i) != 0u) result = unit(result);\n"
    "        int post = post_index[i >> 2][i & 3u];\n"
    "        vec4 first = vec4(result, 1.0);\n"
    "        result = vec3(dot(post_rows[post], first), dot(post_rows[post + 1], first), dot(post_rows[post + 2], first));\n"
    "      }\n"
    "      if (K_THIRD_VARIES(i) != 0u && result.z == 0.0) result.xy = clamp(result.xy / 2.0, vec2(-1.0), vec2(1.0));\n"
    "    }\n"
    "    made_set(i, result);\n"
    "  }\n"
    "  v_uv0 = made0; v_uv1 = made1; v_uv2 = made2; v_uv3 = made3; v_uv4 = made4; v_uv5 = made5; v_uv6 = made6; v_uv7 = made7;\n"
    "  v_color0 = (V_CHANNELS_ZERO & 1u) != 0u || (V_CHANNELS_READ & 1u) == 0u ? vec4(0.0) : color0;\n"
    "  v_color1 = (V_CHANNELS_ZERO & 2u) != 0u || (V_CHANNELS_READ & 2u) == 0u ? vec4(0.0) : color1;\n"
    "}\n",
    VERTEX_MATRIX_POSITION, VERTEX_CORNER / VALUES_PER_VECTOR, "xyzw"[VERTEX_CORNER % VALUES_PER_VECTOR], NORMAL_MATRIX_MASK, MAX_TEXTURE_MAPS,
    VERTEX_MATRIX_COORDINATE, IDENTITY_TEXTURE_MATRIX);
}
