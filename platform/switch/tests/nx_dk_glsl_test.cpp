// nxm1: SPIR-V -> deko3d GLSL conversion on synthetic shaders (SDL_GPU binding sets in, flat bindings out).
#include "dk_glsl.h"

#include <shaderc/shaderc.hpp>

#include <cstdio>
#include <string>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

static std::vector<uint32_t> spv(const char* src, shaderc_shader_kind kind) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
    auto r = compiler.CompileGlslToSpv(src, kind, "t", options);
    if (r.GetCompilationStatus() != shaderc_compilation_status_success) {
        std::fprintf(stderr, "%s\n", r.GetErrorMessage().c_str());
        return {};
    }
    return {r.cbegin(), r.cend()};
}

int main() {
    // SDL_GPU fragment conventions: set 2 = samplers, set 3 = uniform buffers
    const char* fs = "#version 450\n"
                     "layout(set = 2, binding = 1) uniform sampler2D tex1;\n"
                     "layout(set = 3, binding = 0) uniform Regs { vec4 c[4]; } regs;\n"
                     "layout(location = 0) in vec2 uv;\n"
                     "layout(location = 0) out vec4 col;\n"
                     "void main() { col = texture(tex1, uv) * regs.c[2]; }\n";
    auto r = nwii::nx::spirv_to_deko_glsl(spv(fs, shaderc_glsl_fragment_shader));
    CHECK(r.ok && r.stage == nwii::nx::DkGlslStage::fragment);
    CHECK(r.glsl.find("#version 460") != std::string::npos);
    CHECK(r.glsl.find("set =") == std::string::npos);
    CHECK(r.glsl.find("binding = 1") != std::string::npos);  // sampler keeps its binding
    CHECK(r.glsl.find("binding = 0") != std::string::npos);  // UBO keeps its binding
    CHECK(std::string(nwii::nx::uam_stage_name(r.stage)) == "frag");

    // SDL_GPU vertex conventions: set 1 = uniform buffers; vertex index builtin without Vulkan semantics
    const char* vs = "#version 450\n"
                     "layout(set = 1, binding = 0) uniform V { vec4 m[4]; } v;\n"
                     "layout(location = 0) in vec4 pos;\n"
                     "layout(location = 0) out vec2 uv;\n"
                     "void main() { uv = vec2(float(gl_VertexIndex), 0.0); gl_Position = v.m[0] * pos; }\n";
    r = nwii::nx::spirv_to_deko_glsl(spv(vs, shaderc_glsl_vertex_shader));
    CHECK(r.ok && r.stage == nwii::nx::DkGlslStage::vertex);
    CHECK(r.glsl.find("set =") == std::string::npos);
    CHECK(r.glsl.find("gl_VertexID") != std::string::npos);

    // SDL_GPU compute: set 0 readonly SSBO b0, set 1 rw SSBO b0, set 2 UBO b1 -> SSBO slots 0 and 8, UBO slot 1
    const char* cs = "#version 450\n"
                     "layout(local_size_x = 64) in;\n"
                     "layout(std430, set = 0, binding = 0) readonly buffer In { vec4 v[]; } src;\n"
                     "layout(std430, set = 1, binding = 0) buffer Out { uint w[]; } dst;\n"
                     "layout(std140, set = 2, binding = 1) uniform P { uvec4 so; } p;\n"
                     "void main() { uint i = gl_GlobalInvocationID.x; dst.w[i] = uint(src.v[i].x) + p.so.x; }\n";
    r = nwii::nx::spirv_to_deko_glsl(spv(cs, shaderc_glsl_compute_shader));
    CHECK(r.ok && r.stage == nwii::nx::DkGlslStage::compute);
    CHECK(std::string(nwii::nx::uam_stage_name(r.stage)) == "comp");
    CHECK(r.glsl.find("set =") == std::string::npos);
    CHECK(r.glsl.find("binding = 8") != std::string::npos);  // read-write storage
    CHECK(r.glsl.find("binding = 0") != std::string::npos);  // read-only storage
    CHECK(r.glsl.find("binding = 1") != std::string::npos);  // uniform buffer keeps its binding
    CHECK(r.glsl.find("local_size_x = 64") != std::string::npos);

    // garbage in -> error, no crash
    std::vector<uint32_t> junk{1, 2, 3, 4, 5};
    r = nwii::nx::spirv_to_deko_glsl(junk);
    CHECK(!r.ok && !r.error.empty());

    if (g_failures == 0) std::printf("nx_dk_glsl_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
