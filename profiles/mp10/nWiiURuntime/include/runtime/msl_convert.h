#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nwii::runtime::msl {
enum class Stage { vertex, fragment };
std::string spirv_to_msl(const std::vector<uint32_t>& spirv, Stage stage,
                         uint32_t sampler_count, bool frag_depth);
}
