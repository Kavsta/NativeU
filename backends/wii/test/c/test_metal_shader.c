// The Metal backend's shader text: GLSL in the backend-neutral form, through SPIR-V to MSL,
// landing in the argument table slots gx_metal_shader.h promises. Synthetic shaders only.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_backend.h"
#include "gx_metal_shader.h"

static int failures;
#define CHECK(test) do { if (!(test)) { printf("FAILED line %d: %s\n", __LINE__, #test); failures++; } } while (0)

static char *translate(int kind, const char *text, uint32_t *inputs) {
  static char source[16384];
  char error[2048];
  size_t bytes = gx_metal_full_text(source, sizeof source, text);
  char *msl = gx_metal_translate(kind, source, bytes, inputs, error, sizeof error);
  if (!msl) printf("translate: %s\n", error);
  return msl;
}

int main(void) {
  const char *fragment =
    "GX_EARLY_TESTS\n"
    "#ifdef GX_EARLY_TESTS\nlayout(early_fragment_tests) in;\n#endif\n"
    "GX_BLOCK(0) uniform PixelValues { vec4 k[4]; };\n"
    "GX_MAP(3) uniform sampler2D map3;\n"
    "GX_VARYING(0) in vec2 v_uv0;\n"
    "GX_VARYING(8) in vec4 v_color0;\n"
    "layout(location = 0, index = 0) out vec4 out_color;\n"
    "#ifdef GX_NO_DUAL_SOURCE\nvec4 blend_alpha;\n#else\nlayout(location = 0, index = 1) out vec4 blend_alpha;\n#endif\n"
    "GX_BOUNDING_BOX coherent buffer BoundingBox { int bounding_box[4]; };\n"
    "void main() {\n"
    "  out_color = texture(map3, v_uv0) * v_color0 * k[2];\n"
    "  blend_alpha = vec4(out_color.a);\n"
    "  atomicMin(bounding_box[0], int(gl_FragCoord.x));\n"
    "}\n";
  char *msl = translate(GX_STAGE_FRAGMENT, fragment, 0);
  CHECK(msl);
  if (msl) {
    CHECK(strstr(msl, "[[buffer(1)]]"));     // Block 0 at GX_METAL_FIRST_BLOCK.
    CHECK(strstr(msl, "[[texture(3)]]"));    // Map 3 at texture 3 and sampler 3.
    CHECK(strstr(msl, "[[sampler(3)]]"));
    CHECK(strstr(msl, "[[buffer(8)]]"));     // The bounding box.
    CHECK(strstr(msl, "index(1)"));          // Blending's second output.
    CHECK(strstr(msl, "early_fragment_tests"));
    CHECK(strstr(msl, "main0"));
    free(msl);
  }

  const char *vertex =
    "layout(location=0) in vec3 a_position;\n"
    "layout(location=4) in vec2 a_uv0;\n"
    "layout(location=12) in uvec4 a_matrices0;\n"
    "GX_BLOCK(2) uniform Matrices { vec4 matrix_rows[3]; };\n"
    "GX_VARYING(0) out vec2 v_uv0;\n"
    "void main() {\n"
    "  vec4 p = vec4(a_position, 1.0);\n"
    "  vec4 clip = vec4(dot(p, matrix_rows[a_matrices0.x]), p.y, p.z, 1.0);\n"
    "  gl_Position = vec4(clip.xy, GX_DEPTH(clip.z, clip.w), clip.w);\n"
    "  v_uv0 = a_uv0;\n"
    "}\n";
  uint32_t inputs = 0;
  msl = translate(GX_STAGE_VERTEX, vertex, &inputs);
  CHECK(msl);
  CHECK(inputs == ((1u << 0) | (1u << 4) | (1u << 12)));
  if (msl) {
    CHECK(strstr(msl, "[[buffer(3)]]"));     // Block 2.
    CHECK(strstr(msl, "[[attribute(12)]]"));
    CHECK(strstr(msl, "uint4"));             // Whole bytes read as unsigned.
    CHECK(strstr(msl, "+ 1.0") || strstr(msl, "1.0 +"));  // GX_DEPTH: z + w, depth from 0.
    free(msl);
  }

  // Broken text says why, and gives nothing.
  char source[1024], error[512] = "";
  size_t bytes = gx_metal_full_text(source, sizeof source, "void main() { nonsense; }\n");
  CHECK(!gx_metal_translate(GX_STAGE_FRAGMENT, source, bytes, 0, error, sizeof error));
  CHECK(strstr(error, "glsl"));

  // A stage is known by its text and kind.
  CHECK(gx_metal_text_hash(GX_STAGE_VERTEX, "a", 1) != gx_metal_text_hash(GX_STAGE_FRAGMENT, "a", 1));
  CHECK(gx_metal_text_hash(GX_STAGE_VERTEX, "a", 1) == gx_metal_text_hash(GX_STAGE_VERTEX, "a", 1));
  if (!failures) printf("ok\n");
  return failures != 0;
}
