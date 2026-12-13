#include "runtime/latte_shader.h"
#include "runtime/mp10_defaults.h"
#include "runtime/msl_convert.h"
#include "test_support.h"

#include <cstdlib>
#include <string>
#include <string_view>

using namespace nwii::runtime;

int main() {
    constexpr const char* option = "NWIIU_MSL_SCALAR_REGS";
    const auto fragment = [](const std::string& index) {
        return compile_latte_stage(R"(#version 450
layout(location=0) in vec4 v;
layout(location=0) out vec4 color;
void main() {
    vec4 R[128];
    for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);
    R[127].xy = v.xy;
    color = R[127] + R[)" + index + "];\n}", false);
    };
    const auto words = fragment("2");
    setenv(option, "0", 1);
    configure_mp10();
    const auto original = msl::spirv_to_msl(words, msl::Stage::fragment, 0, false);
    test::require(original.find("R[127]") != std::string::npos, "explicit opt-out");
    unsetenv(option);
    configure_mp10();
    const auto optimized = msl::spirv_to_msl(words, msl::Stage::fragment, 0, false);
    test::require(optimized.find("guest_r2 = float4(0.0)") != std::string::npos &&
                  optimized.find("guest_r127 = float4(0.0)") != std::string::npos &&
                  optimized.find("R[127]") == std::string::npos, "keep zeroed partial registers");
    const auto dynamic = fragment("int(v.z) & 127");
    const auto unchanged = msl::spirv_to_msl(dynamic, msl::Stage::fragment, 0, false);
    const auto vs = compile_latte_stage(R"(#version 450
layout(location=0) in vec4 v;
void main() {
    vec4 R[128];
    for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);
    R[1] = v;
    gl_Position = R[1];
})", true);
    const auto vertex = msl::spirv_to_msl(vs, msl::Stage::vertex, 0, false);
    setenv(option, "0", 1);
    test::require(unchanged == msl::spirv_to_msl(dynamic, msl::Stage::fragment, 0, false),
                  "indirect register access must keep its array");
    test::require(vertex == msl::spirv_to_msl(vs, msl::Stage::vertex, 0, false),
                  "vertex conversion stays unchanged");
}
