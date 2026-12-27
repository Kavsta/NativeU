// nxm1 host tool piece: SPIR-V (NativeU's translator output, SDL_GPU binding sets) -> GLSL for uam (deko3d).
// deko3d has one binding namespace per resource type and stage, no descriptor sets: SDL_GPU's
// set 0/2 = textures+samplers, set 1/3 = uniform buffers, so the set is dropped and the binding kept.
// Runs on the build host only (Mac); the DKSH it feeds is built on the USER's side, never shipped.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace nwii::nx {

constexpr unsigned kDkSsboSetStride = 8;  // compute SSBO slot = set * 8 + binding

enum class DkGlslStage { unknown, vertex, fragment, compute };

struct DkGlslResult {
    bool ok{};
    DkGlslStage stage{DkGlslStage::unknown};
    std::string glsl;
    std::string error;
};

DkGlslResult spirv_to_deko_glsl(std::span<const uint32_t> spirv);
const char* uam_stage_name(DkGlslStage stage);  // "vert" / "frag" / "comp", nullptr if unknown

}  // namespace nwii::nx
