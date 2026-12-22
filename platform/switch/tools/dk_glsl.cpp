// nxm1: SPIR-V -> deko3d GLSL through the SPIRV-Cross C API (Apache-2.0). See dk_glsl.h.
#include "dk_glsl.h"

#include <spirv_cross_c.h>

namespace nwii::nx {
namespace {
struct Context {
    spvc_context ctx{};
    ~Context() { if (ctx) spvc_context_destroy(ctx); }
};

void drop_sets(spvc_compiler compiler, spvc_resources resources, spvc_resource_type type) {
    const spvc_reflected_resource* list = nullptr;
    size_t count = 0;
    if (spvc_resources_get_resource_list_for_type(resources, type, &list, &count) != SPVC_SUCCESS) return;
    for (size_t i = 0; i < count; ++i) {
        spvc_compiler_unset_decoration(compiler, list[i].id, SpvDecorationDescriptorSet);
    }
}
// SDL_GPU compute: set 0 = read-only storage buffers, set 1 = read-write ones; deko3d has one SSBO namespace per
// stage, so (set, binding) -> set * kDkSsboSetStride + binding (the shim's kComputeRwBase must equal the stride).
void remap_storage_bindings(spvc_compiler compiler, spvc_resources resources) {
    const spvc_reflected_resource* list = nullptr;
    size_t count = 0;
    if (spvc_resources_get_resource_list_for_type(resources, SPVC_RESOURCE_TYPE_STORAGE_BUFFER, &list, &count) !=
        SPVC_SUCCESS)
        return;
    for (size_t i = 0; i < count; ++i) {
        const unsigned set = spvc_compiler_get_decoration(compiler, list[i].id, SpvDecorationDescriptorSet);
        const unsigned binding = spvc_compiler_get_decoration(compiler, list[i].id, SpvDecorationBinding);
        spvc_compiler_set_decoration(compiler, list[i].id, SpvDecorationBinding, set * kDkSsboSetStride + binding);
    }
}
}  // namespace

const char* uam_stage_name(DkGlslStage stage) {
    switch (stage) {
    case DkGlslStage::vertex: return "vert";
    case DkGlslStage::fragment: return "frag";
    case DkGlslStage::compute: return "comp";
    default: return nullptr;
    }
}

DkGlslResult spirv_to_deko_glsl(std::span<const uint32_t> spirv) {
    DkGlslResult result;
    Context c;
    if (spvc_context_create(&c.ctx) != SPVC_SUCCESS) {
        result.error = "spvc_context_create";
        return result;
    }
    spvc_parsed_ir ir = nullptr;
    if (spvc_context_parse_spirv(c.ctx, spirv.data(), spirv.size(), &ir) != SPVC_SUCCESS) {
        result.error = spvc_context_get_last_error_string(c.ctx);
        return result;
    }
    spvc_compiler compiler = nullptr;
    if (spvc_context_create_compiler(c.ctx, SPVC_BACKEND_GLSL, ir, SPVC_CAPTURE_MODE_TAKE_OWNERSHIP, &compiler) !=
        SPVC_SUCCESS) {
        result.error = spvc_context_get_last_error_string(c.ctx);
        return result;
    }
    switch (spvc_compiler_get_execution_model(compiler)) {
    case SpvExecutionModelVertex: result.stage = DkGlslStage::vertex; break;
    case SpvExecutionModelFragment: result.stage = DkGlslStage::fragment; break;
    case SpvExecutionModelGLCompute: result.stage = DkGlslStage::compute; break;
    default: break;
    }
    spvc_resources resources = nullptr;
    if (spvc_compiler_create_shader_resources(compiler, &resources) == SPVC_SUCCESS) {
        if (result.stage == DkGlslStage::compute) remap_storage_bindings(compiler, resources);
        for (auto type : {SPVC_RESOURCE_TYPE_UNIFORM_BUFFER, SPVC_RESOURCE_TYPE_STORAGE_BUFFER,
                          SPVC_RESOURCE_TYPE_SAMPLED_IMAGE, SPVC_RESOURCE_TYPE_SEPARATE_IMAGE,
                          SPVC_RESOURCE_TYPE_SEPARATE_SAMPLERS, SPVC_RESOURCE_TYPE_STORAGE_IMAGE}) {
            drop_sets(compiler, resources, type);
        }
    }
    spvc_compiler_options options = nullptr;
    spvc_compiler_create_compiler_options(compiler, &options);
    spvc_compiler_options_set_uint(options, SPVC_COMPILER_OPTION_GLSL_VERSION, 460);
    spvc_compiler_options_set_bool(options, SPVC_COMPILER_OPTION_GLSL_ES, SPVC_FALSE);
    spvc_compiler_options_set_bool(options, SPVC_COMPILER_OPTION_GLSL_VULKAN_SEMANTICS, SPVC_FALSE);
    spvc_compiler_options_set_bool(options, SPVC_COMPILER_OPTION_GLSL_SEPARATE_SHADER_OBJECTS, SPVC_TRUE);
    spvc_compiler_options_set_bool(options, SPVC_COMPILER_OPTION_GLSL_ENABLE_420PACK_EXTENSION, SPVC_TRUE);
    spvc_compiler_install_compiler_options(compiler, options);
    const char* text = nullptr;
    if (spvc_compiler_compile(compiler, &text) != SPVC_SUCCESS || text == nullptr) {
        result.error = spvc_context_get_last_error_string(c.ctx);
        return result;
    }
    result.glsl = text;
    result.ok = result.stage != DkGlslStage::unknown;
    if (!result.ok) result.error = "unsupported execution model";
    return result;
}

}  // namespace nwii::nx
