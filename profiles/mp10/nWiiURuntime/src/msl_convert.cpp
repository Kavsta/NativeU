#include "runtime/msl_convert.h"
#include "runtime/msl_registers.h"
#include <cstdlib>
#include <utility>
#include <spirv_cross_c.h>
#include <stdexcept>

namespace nwii::runtime::msl {
namespace {
struct Ctx {
    spvc_context ctx{};
    Ctx() {
        if (spvc_context_create(&ctx) != SPVC_SUCCESS)
            throw std::runtime_error("spirv-cross create context");
    }
    ~Ctx() { spvc_context_destroy(ctx); }
};
}

std::string spirv_to_msl(const std::vector<uint32_t>& spirv, Stage stage,
                         uint32_t sampler_count, bool frag_depth) {
    Ctx c;
    spvc_parsed_ir ir{};
    if (spvc_context_parse_spirv(c.ctx, spirv.data(), spirv.size(), &ir) !=
        SPVC_SUCCESS) {
        throw std::runtime_error(std::string("spirv-cross parse: ") +
                                 spvc_context_get_last_error_string(c.ctx));
    }
    spvc_compiler comp{};
    if (spvc_context_create_compiler(c.ctx, SPVC_BACKEND_MSL, ir,
                                     SPVC_CAPTURE_MODE_TAKE_OWNERSHIP,
                                     &comp) != SPVC_SUCCESS) {
        throw std::runtime_error(std::string("spirv-cross compiler: ") +
                                 spvc_context_get_last_error_string(c.ctx));
    }
    spvc_compiler_options opts{};
    spvc_compiler_create_compiler_options(comp, &opts);
    spvc_compiler_options_set_uint(opts, SPVC_COMPILER_OPTION_MSL_VERSION,
                                   SPVC_MAKE_MSL_VERSION(2, 1, 0));
    spvc_compiler_options_set_uint(opts, SPVC_COMPILER_OPTION_MSL_PLATFORM,
                                   SPVC_MSL_PLATFORM_MACOS);
    if (!frag_depth) {
        spvc_compiler_options_set_bool(
            opts, SPVC_COMPILER_OPTION_MSL_ENABLE_FRAG_DEPTH_BUILTIN, SPVC_FALSE);
    }
    spvc_compiler_install_compiler_options(comp, opts);
    const auto model = stage == Stage::vertex ? SpvExecutionModelVertex
                                              : SpvExecutionModelFragment;
    // SDL_GPU numbers uniforms separately from sampled texture/sampler
    // pairs. Latte's GLSL uses Vulkan sets 0/1 (VS) and 2/3 (PS).
    const uint32_t base = stage == Stage::vertex ? 0 : 2;
    for (uint32_t i = 0; i <= sampler_count; ++i) {
        const bool uniform = i == sampler_count;
        spvc_msl_resource_binding rb;
        spvc_msl_resource_binding_init(&rb);
        rb.stage = model;
        rb.desc_set = base + (uniform ? 1 : 0);
        rb.binding = uniform ? 0 : i;
        rb.msl_buffer = 0;
        rb.msl_texture = rb.msl_sampler = uniform ? 0 : i;
        if (spvc_compiler_msl_add_resource_binding(comp, &rb) != SPVC_SUCCESS) {
            throw std::runtime_error("spirv-cross add binding");
        }
    }
    const char* source = nullptr;
    if (spvc_compiler_compile(comp, &source) != SPVC_SUCCESS) {
        throw std::runtime_error(std::string("spirv-cross compile: ") +
                                 spvc_context_get_last_error_string(c.ctx));
    }
    // Both prewarm and live translations come through here. Keep the
    // original SPIR-V, bindings and GLSL journal independent of this pass.
    if (stage == Stage::fragment) {
        const char* setting = std::getenv("NWIIU_MSL_SCALAR_REGS");
        if (setting && std::string_view(setting) == "1") {
            if (auto rewritten = scalarize_register_array(source)) return std::move(*rewritten);
        }
    }
    return source;
}
}
