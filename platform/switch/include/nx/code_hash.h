// nxm2: the FNV-1a 64 name of a shader artefact on the Switch route (pure, host + console):
//   - SPIR-V bytes passed to SDL_CreateGPUShader -> <hash>.<vert|frag>.dksh  (nx_sdl_gpu.cpp)
//   - GLSL text the runtime wants compiled       -> <hash>.spv               (nx_shaderc.cpp)
// nx_dksh_build writes the same names on the USER's machine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace nwii::nx {

constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull;

constexpr uint64_t fnv1a64(std::span<const uint8_t> bytes, uint64_t h = kFnvBasis) {
    for (uint8_t b : bytes) {
        h ^= b;
        h *= 0x100000001b3ull;
    }
    return h;
}

constexpr uint64_t fnv1a64(std::string_view text, uint64_t h = kFnvBasis) {
    for (char c : text) {
        h ^= static_cast<uint8_t>(c);
        h *= 0x100000001b3ull;
    }
    return h;
}

// GLSL key: the stage letter (v/f/c) then the source, so equal text of two stages never shares a name.
constexpr uint64_t glsl_key(char stage, std::string_view source) {
    const char s[1] = {stage};
    return fnv1a64(source, fnv1a64(std::string_view(s, 1)));
}

inline void hex16(uint64_t v, char out[17]) {
    static const char* d = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) {
        out[i] = d[v & 0xF];
        v >>= 4;
    }
    out[16] = '\0';
}

}  // namespace nwii::nx
