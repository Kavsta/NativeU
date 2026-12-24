// nxm2b: environment defaults for the Switch bring-up build, applied after sdmc:/switch/nxport-<slug>/env.txt.
// A value from env.txt always wins (a default only fills a name that is unset), so a run can turn any of them off.
//  - NWIIU_PIPELINE_RETRY=1: a pipeline the shim cannot build (no offline SPIR-V/DKSH yet) drops that draw and is
//    retried later, instead of the exception ending the title (wiiu_gpu.h build_pipeline_or_skip).
//  - NWIIU_NX_BUILTINS=1: nx_main asks for the renderer's built-in GLSL (depth/RGBA8/depth-bits views) once at
//    start-up, so a missing one is dumped to sdmc:/nxport/glsl on the first run rather than when a level needs it.
#pragma once

#include <cstddef>

namespace nwii::nx {

struct EnvDefault {
    const char* name;
    const char* value;
};

inline constexpr EnvDefault kBringupEnvDefaults[] = {
    // The VideoToolbox prewarm worker cannot warm Horizon's decoder.
    // Sample HID on the update path. The 1 kHz poller can exhaust libnx's
    // retry limit when a host is publishing a new controller state.
    {"NWIIU_H264_PREWARM", "0"},
    {"NWIIU_PAD_THREAD", "0"},
    {"NWIIU_PIPELINE_RETRY", "1"},
    {"NWIIU_NX_BUILTINS", "1"},
    {"NWIIU_SPIRV_LEASE", "1"},  // nxm4: translation SPIR-V only while a pipeline builds (330 MiB of host heap)
    {"NWIIU_TEX_BC_NATIVE", "1"},   // nxkit2: BC1-5 stay compressed on the GPU (about -330 MiB with the budget below)
    {"NWIIU_TEX_BUDGET_MB", "256"},  // nxkit2: LRU byte budget for decoded static textures (0 in env.txt = off)
};

// Get: const char*(const char* name); Set: void(const char* name, const char* value). Returns how many were set.
template <class Get, class Set>
int apply_env_defaults(Get&& get, Set&& set) {
    int applied = 0;
    for (const auto& d : kBringupEnvDefaults) {
        if (get(d.name) == nullptr) {
            set(d.name, d.value);
            ++applied;
        }
    }
    return applied;
}

}  // namespace nwii::nx
