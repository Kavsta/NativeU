// nxm2 (Switch only, on the platform/switch include path): a stand-in for the shaderc C++ API surface the
// runtime uses (latte_shader.cpp compile(), shader_cache.cpp), so those files stay byte-identical to the Mac
// build (their hash is the shader cache's translator stamp). There is no GLSL compiler on the console:
// CompileGlslToSpv returns the SPIR-V the USER's machine compiled offline for exactly that GLSL
// (sdmc:/switch/nxport-yoshi/spv/<glsl_key>.spv, nx/code_hash.h), and on a miss dumps the GLSL to
// sdmc:/nxport/glsl/ for nx_dksh_build --glsl and fails like a compile error.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum shaderc_shader_kind {
    shaderc_glsl_vertex_shader,
    shaderc_glsl_fragment_shader,
    shaderc_glsl_compute_shader,
};
enum shaderc_target_env { shaderc_target_env_vulkan };
enum shaderc_env_version { shaderc_env_version_vulkan_1_0 };
enum shaderc_spirv_version { shaderc_spirv_version_1_0 };
enum shaderc_compilation_status {
    shaderc_compilation_status_success = 0,
    shaderc_compilation_status_compilation_error = 2,
};

namespace shaderc {

class CompileOptions {
public:
    void SetTargetEnvironment(shaderc_target_env, uint32_t) {}
    void SetTargetSpirv(shaderc_spirv_version) {}
    void SetWarningsAsErrors() {}
};

class SpvCompilationResult {
public:
    using const_iterator = const uint32_t*;
    shaderc_compilation_status GetCompilationStatus() const { return status_; }
    const std::string& GetErrorMessage() const { return error_; }
    const_iterator cbegin() const { return words_.data(); }
    const_iterator cend() const { return words_.data() + words_.size(); }
    const_iterator begin() const { return cbegin(); }
    const_iterator end() const { return cend(); }

    shaderc_compilation_status status_{shaderc_compilation_status_compilation_error};
    std::string error_;
    std::vector<uint32_t> words_;
};

class Compiler {
public:
    SpvCompilationResult CompileGlslToSpv(const std::string& source, shaderc_shader_kind kind, const char* name,
                                          const CompileOptions& options) const;
};

}  // namespace shaderc
