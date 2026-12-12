#include "runtime/cafe_zlib125.h"

#include "runtime/cafe_runtime.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <vector>

#include <zlib.h>

namespace nwii::runtime {
namespace {

constexpr size_t kAdlerChunkSize = 0x4000;

HleAction adler32(CPUContext& cpu, GuestMemory& memory) {
    uLong checksum = cpu.gpr[3];
    const uint32_t address = cpu.gpr[4];
    const uint32_t length = cpu.gpr[5];
    if (address == 0) {
        cpu.gpr[3] = static_cast<uint32_t>(::adler32(1, nullptr, 0));
        return HleAction::return_to_lr;
    }

    memory.validate_range(address, length, cpu.pc, MemoryAccess::read);
    std::array<Bytef, kAdlerChunkSize> chunk{};
    for (uint64_t offset = 0; offset < length;) {
        const auto amount = static_cast<uint32_t>(
            std::min<uint64_t>(chunk.size(), uint64_t{length} - offset));
        memory.read_bytes(address + static_cast<uint32_t>(offset),
                          std::span<uint8_t>(chunk).first(amount), cpu.pc);
        checksum = ::adler32(checksum, chunk.data(), amount);
        offset += amount;
    }
    cpu.gpr[3] = static_cast<uint32_t>(checksum);
    return HleAction::return_to_lr;
}

HleAction uncompress(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t destination = cpu.gpr[3];
    const uint32_t destination_size_address = cpu.gpr[4];
    const uint32_t source = cpu.gpr[5];
    const uint32_t source_size = cpu.gpr[6];

    memory.validate_range(destination_size_address, 4, cpu.pc,
                          MemoryAccess::read);
    memory.validate_range(destination_size_address, 4, cpu.pc,
                          MemoryAccess::write);
    const uint32_t destination_capacity =
        memory.read32(destination_size_address, cpu.pc);
    memory.validate_range(source, source_size, cpu.pc, MemoryAccess::read);
    memory.validate_range(destination, destination_capacity, cpu.pc,
                          MemoryAccess::write);

    std::vector<Bytef> source_bytes;
    std::vector<Bytef> destination_bytes;
    try {
        source_bytes.resize(source_size);
        destination_bytes.resize(destination_capacity);
    } catch (const std::bad_alloc&) {
        cpu.gpr[3] = static_cast<uint32_t>(Z_MEM_ERROR);
        return HleAction::return_to_lr;
    } catch (const std::length_error&) {
        cpu.gpr[3] = static_cast<uint32_t>(Z_MEM_ERROR);
        return HleAction::return_to_lr;
    }

    if (!source_bytes.empty()) {
        memory.read_bytes(source, std::span<uint8_t>(source_bytes), cpu.pc);
    }
    uLongf output_size = destination_capacity;
    const int result = ::uncompress(
        destination_bytes.empty() ? nullptr : destination_bytes.data(),
        &output_size,
        source_bytes.empty() ? nullptr : source_bytes.data(),
        static_cast<uLong>(source_size));

    const auto bytes_written = static_cast<uint32_t>(
        std::min<uLongf>(output_size, destination_capacity));
    if (bytes_written != 0) {
        memory.write_bytes(destination,
                           std::span<const uint8_t>(destination_bytes)
                               .first(bytes_written),
                           cpu.pc);
    }
    memory.write32(destination_size_address,
                   static_cast<uint32_t>(output_size), cpu.pc);
    cpu.gpr[3] = static_cast<uint32_t>(result);
    return HleAction::return_to_lr;
}

} // namespace

void register_zlib125(CafeRuntime& runtime) {
    runtime.register_handler("zlib125", "adler32", adler32);
    runtime.register_handler("zlib125", "uncompress", uncompress);
}

} // namespace nwii::runtime
