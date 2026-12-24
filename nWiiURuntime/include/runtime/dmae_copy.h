// pmnx2: DMAECopyMem in page-sized bulk steps. Same words as the per-word loop (endian 2 = byte swap each word,
// 1 = swap bytes inside each half-word, else copy), but the source is read with one validated read_bytes and the
// result goes out through write_bytes_bulk. Returns false with nothing written when the ranges overlap, wrap, or the
// memory refuses bulk writes (traced / external / flat), so the caller's word loop stays the reference behaviour.
#pragma once

#include "runtime/memory.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace nwii::runtime {

inline bool dmae_copy_bulk(GuestMemory& memory, uint32_t dst, uint32_t src, uint32_t count_words, uint32_t endian,
                           uint32_t pc) {
    const uint64_t bytes = uint64_t{count_words} * 4;
    if (bytes == 0 || src + bytes > 0x100000000ull || dst + bytes > 0x100000000ull) return false;
    if (dst < src + bytes && src < dst + bytes) return false;  // overlap: the word loop defines the result
    constexpr uint32_t kChunk = 64 * 1024;  // bytes per step, bounded memory
    std::vector<uint8_t> buf(std::min<uint64_t>(bytes, kChunk));
    memory.validate_range(src, static_cast<uint32_t>(bytes), pc, MemoryAccess::read);
    memory.validate_range(dst, static_cast<uint32_t>(bytes), pc, MemoryAccess::write);
    for (uint64_t done = 0; done < bytes; done += buf.size()) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(buf.size(), bytes - done));
        memory.read_bytes(src + static_cast<uint32_t>(done), std::span<uint8_t>(buf.data(), n), pc);
        for (size_t i = 0; i + 3 < n; i += 4) {
            uint32_t v = uint32_t{buf[i]} << 24 | uint32_t{buf[i + 1]} << 16 | uint32_t{buf[i + 2]} << 8 | buf[i + 3];
            if (endian == 2) {
                v = __builtin_bswap32(v);
            } else if (endian == 1) {
                v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
            }
            buf[i] = static_cast<uint8_t>(v >> 24);
            buf[i + 1] = static_cast<uint8_t>(v >> 16);
            buf[i + 2] = static_cast<uint8_t>(v >> 8);
            buf[i + 3] = static_cast<uint8_t>(v);
        }
        if (!memory.write_bytes_bulk(dst + static_cast<uint32_t>(done), std::span<const uint8_t>(buf.data(), n), pc)) {
            if (done == 0) return false;
            // later chunk refused (cannot happen once the first was accepted); finish with the checked store
            for (size_t i = 0; i < n; ++i) memory.write8(dst + static_cast<uint32_t>(done + i), buf[i], pc);
        }
    }
    return true;
}

}  // namespace nwii::runtime
