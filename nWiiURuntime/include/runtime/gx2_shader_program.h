#pragma once
#include <cstdint>

namespace nwii::runtime {

// GX2VertexShader and GX2PixelShader may leave the program pointer null
// and carry storage in the trailing GX2RBuffer (flags, stride, count, data).
// Fetch and geometry shaders have different layouts. Never redirect them.
constexpr uint32_t gx2_shader_buffer_offset(uint32_t pointer_offset) {
    return pointer_offset == 0xD4 ? 0x124 : pointer_offset == 0xA8 ? 0xD8 : 0;
}

template<class Mem>
uint32_t gx2_shader_program(const Mem& mem, uint32_t descriptor, uint32_t pointer_offset,
                            uint32_t direct, uint32_t size, uint32_t pc = 0) {
    const uint32_t offset = gx2_shader_buffer_offset(pointer_offset);
    if (direct || !size || !descriptor || !offset ||
        uint64_t(descriptor) + offset + 16 > (uint64_t{1} << 32)) return direct;
    const uint32_t buffer = descriptor + offset;
    const uint32_t stride = mem.read32(buffer + 4, pc);
    const uint32_t count = mem.read32(buffer + 8, pc);
    if (uint64_t(stride) * count < size) return 0;
    const uint32_t address = mem.read32(buffer + 12, pc);
    return uint64_t(address) + size <= (uint64_t{1} << 32) ? address : 0;
}

template<class Mem>
uint32_t gx2_shader_address(const Mem& mem, uint32_t descriptor, uint32_t pointer_offset,
                            uint32_t pc = 0) {
    const uint32_t direct = mem.read32(descriptor + pointer_offset, pc);
    if (direct || !gx2_shader_buffer_offset(pointer_offset)) return direct;
    return gx2_shader_program(mem, descriptor, pointer_offset, direct,
                              mem.read32(descriptor + pointer_offset - 4, pc), pc);
}
} // namespace nwii::runtime
