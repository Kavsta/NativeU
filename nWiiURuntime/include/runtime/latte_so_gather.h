#pragma once
// yoshidraw2 NWIIU_SO_GPU: generic gather kernel (no game content): copies
// stream-out records from the batch output (set 0 binding 0, readonly) into a
// decoded vertex stream (set 1 binding 0); one uniform block (set 2 binding 0)
// uvec4 g0 = (count, valid, src dword, stride dwords), uvec4 g1 = (comps,
// dst dword, endian, 0). Same arithmetic as sobatch::gather_cpu.
// nxbest: kept out of latte_shader.cpp/.h on purpose: those two files are the
// translator stamp (CMake hashes them), and this kernel is no translator input.
// A copy there would re-key every cached translation (and the Switch DKSH set).
#include <cstdint>
#include <string>
#include <vector>

namespace nwii::runtime {
inline constexpr uint32_t kLatteSoGatherGroup = 64;
std::string latte_so_gather_glsl();
const std::vector<uint32_t>& latte_so_gather_spirv();
}  // namespace nwii::runtime
