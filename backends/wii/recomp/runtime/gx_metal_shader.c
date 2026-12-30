// GLSL to SPIR-V to MSL, for the Metal backend. See gx_metal_shader.h.
#include "gx_metal_shader.h"

#include <shaderc/shaderc.h>
#include <spirv_cross/spirv_cross_c.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx.h"
#include "gx_backend.h"

_Static_assert(GX_METAL_FIRST_BLOCK + GX_CONSTANT_BLOCKS <= GX_METAL_BOUNDING_BOX, "constant blocks run into the bounding box's buffer");

// As the Vulkan backend's: GLSL's clip space, with depth from 0, which Metal shares.
const char gx_metal_prefix[] =
  "#version 450\n"
  "#define GX_VARYING(n) layout(location = n)\n"
  "#define GX_BLOCK(n) layout(std140, set = 0, binding = n)\n"
  "#define GX_MAP(n) layout(set = 1, binding = n)\n"
  "#define GX_BOUNDING_BOX layout(std430, set = 2, binding = 0)\n"
  "#define GX_DEPTH(z, w) ((z) + (w))\n"
  "#define GX_EARLY_TESTS\n";

size_t gx_metal_full_text(char *source, size_t size, const char *text) {
  int bytes = snprintf(source, size, "%s%s", gx_metal_prefix, text);
  if (bytes < 0 || (size_t)bytes >= size) {
    fprintf(stderr, "shader: text too long\n");
    exit(9);
  }
  return (size_t)bytes;
}

uint64_t gx_metal_text_hash(int kind, const char *source, size_t bytes) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < bytes; i++) hash = (hash ^ (uint8_t)source[i]) * 0x100000001b3ull;
  hash ^= (uint64_t)(kind + 1) * 0x9e3779b97f4a7c15ull;
  return hash ? hash : 1;
}

// One compiler per thread: shaderc's may not be shared between threads at once.
static _Thread_local shaderc_compiler_t compiler;
static _Thread_local shaderc_compile_options_t options;

static void bind(spvc_compiler msl, SpvExecutionModel stage, unsigned set, unsigned binding, unsigned buffer, unsigned texture) {
  spvc_msl_resource_binding b;
  spvc_msl_resource_binding_init(&b);
  b.stage = stage;
  b.desc_set = set;
  b.binding = binding;
  b.msl_buffer = buffer;
  b.msl_texture = texture;
  b.msl_sampler = texture;
  spvc_compiler_msl_add_resource_binding(msl, &b);
}

static void fail(char *error, size_t size, const char *what, const char *detail) {
  if (error && size) snprintf(error, size, "%s: %s", what, detail ? detail : "");
}

char *gx_metal_translate(int kind, const char *source, size_t bytes, uint32_t *inputs, char *error, size_t error_size) {
  if (!compiler) {
    compiler = shaderc_compiler_initialize();
    options = shaderc_compile_options_initialize();
    shaderc_compile_options_set_target_env(options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
    shaderc_compile_options_set_optimization_level(options, shaderc_optimization_level_performance);
  }
  shaderc_shader_kind shader_kind = kind == GX_STAGE_VERTEX ? shaderc_vertex_shader : shaderc_fragment_shader;
  shaderc_compilation_result_t result = shaderc_compile_into_spv(compiler, source, bytes, shader_kind, "wii-recomp", "main", options);
  if (shaderc_result_get_compilation_status(result) != shaderc_compilation_status_success) {
    fail(error, error_size, "glsl", shaderc_result_get_error_message(result));
    shaderc_result_release(result);
    return 0;
  }
  const SpvId *code = (const SpvId *)shaderc_result_get_bytes(result);
  size_t words = shaderc_result_get_length(result) / sizeof(SpvId);

  char *out = 0;
  spvc_context context = 0;
  spvc_parsed_ir ir;
  spvc_compiler msl;
  spvc_compiler_options msl_options;
  const char *text;
  if (spvc_context_create(&context) != SPVC_SUCCESS) { fail(error, error_size, "spirv-cross", "no context"); goto done; }
  if (spvc_context_parse_spirv(context, code, words, &ir) != SPVC_SUCCESS
      || spvc_context_create_compiler(context, SPVC_BACKEND_MSL, ir, SPVC_CAPTURE_MODE_TAKE_OWNERSHIP, &msl) != SPVC_SUCCESS
      || spvc_compiler_create_compiler_options(msl, &msl_options) != SPVC_SUCCESS) {
    fail(error, error_size, "spirv-cross", spvc_context_get_last_error_string(context));
    goto done;
  }
  spvc_compiler_options_set_uint(msl_options, SPVC_COMPILER_OPTION_MSL_VERSION, SPVC_MAKE_MSL_VERSION(2, 3, 0));
  spvc_compiler_options_set_uint(msl_options, SPVC_COMPILER_OPTION_MSL_PLATFORM, SPVC_MSL_PLATFORM_MACOS);
  spvc_compiler_install_compiler_options(msl, msl_options);
  SpvExecutionModel stage = kind == GX_STAGE_VERTEX ? SpvExecutionModelVertex : SpvExecutionModelFragment;
  for (unsigned block = 0; block < GX_CONSTANT_BLOCKS; block++) bind(msl, stage, 0, block, GX_METAL_FIRST_BLOCK + block, 0);
  for (unsigned map = 0; map < MAX_TEXTURE_MAPS; map++) bind(msl, stage, 1, map, 0, map);
  bind(msl, stage, 2, 0, GX_METAL_BOUNDING_BOX, 0);
  if (inputs) {
    *inputs = 0;
    spvc_resources resources;
    const spvc_reflected_resource *list;
    size_t count = 0;
    if (kind == GX_STAGE_VERTEX && spvc_compiler_create_shader_resources(msl, &resources) == SPVC_SUCCESS
        && spvc_resources_get_resource_list_for_type(resources, SPVC_RESOURCE_TYPE_STAGE_INPUT, &list, &count) == SPVC_SUCCESS) {
      for (size_t i = 0; i < count; i++) {
        unsigned location = spvc_compiler_get_decoration(msl, list[i].id, SpvDecorationLocation);
        if (location < 32) *inputs |= 1u << location;
      }
    }
  }
  if (spvc_compiler_compile(msl, &text) != SPVC_SUCCESS) {
    fail(error, error_size, "spirv-cross", spvc_context_get_last_error_string(context));
    goto done;
  }
  out = strdup(text);
done:
  if (context) spvc_context_destroy(context);
  shaderc_result_release(result);
  return out;
}
