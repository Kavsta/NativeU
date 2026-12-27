#include "runtime/latte_so_gather.h"

#include <shaderc/shaderc.hpp>
#include <sstream>
#include <stdexcept>

namespace nwii::runtime {

std::string latte_so_gather_glsl() {
    std::ostringstream cs;
    cs << "#version 450\n"
          "layout(local_size_x=" << kLatteSoGatherGroup << ") in;\n"
          "layout(std430, set=0, binding=0) readonly buffer GSrc { uint gsrc[]; };\n"
          "layout(std430, set=1, binding=0) buffer GDst { uint gdst[]; };\n"
          "layout(std140, set=2, binding=0) uniform GParams { uvec4 g0; uvec4 g1; };\n"
          "uint gswap(uint w) { return (w << 24) | ((w & 0xFF00u) << 8) | ((w >> 8) & 0xFF00u) | (w >> 24); }\n"
          "void main() {\n"
          "  uint v = gl_GlobalInvocationID.x;\n"
          "  if (v >= g0.x) return;\n"
          "  for (uint c = 0u; c < g1.x; ++c) {\n"
          "    uint w = 0u;\n"
          "    if (v < g0.y) {\n"
          "      w = gswap(gsrc[g0.z + v * g0.w + c]);\n"
          "      if (g1.z == 0u) w = gswap(w);\n"
          "      else if (g1.z == 1u) w = (w << 16) | (w >> 16);\n"
          "    }\n"
          "    gdst[g1.y + v * (g1.w == 0u ? g1.x : g1.w) + c] = w;\n"
          "  }\n"
          "}\n";
    return cs.str();
}

const std::vector<uint32_t>& latte_so_gather_spirv() {
    static const std::vector<uint32_t> spirv = [] {
        shaderc::Compiler compiler;
        shaderc::CompileOptions options;
        options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
        options.SetTargetSpirv(shaderc_spirv_version_1_0);
        options.SetWarningsAsErrors();
        const std::string source = latte_so_gather_glsl();
        const auto result =
            compiler.CompileGlslToSpv(source, shaderc_glsl_compute_shader, "stream-out gather", options);
        if (result.GetCompilationStatus() != shaderc_compilation_status_success)
            throw std::runtime_error(std::string{"stream-out gather: "} + result.GetErrorMessage() + "\n" + source);
        return std::vector<uint32_t>(result.cbegin(), result.cend());
    }();
    return spirv;
}

}  // namespace nwii::runtime
