#pragma once

// Good-Feel "GFAC" resource archives (*.gfa) and their "GFCP" compressed data
// block, read for the static shader scan (`[shader_scan]` container "gfac").
// Reimplemented from the observed layout (no third-party code):
//
//   GFAC header (little-endian)
//     0x00 "GFAC"   0x04 u32 version (0x0301)   0x08 u32 compressed (1 = data block is GFCP, 0 = stored)
//     0x0C u32 file table offset (0x2C)          0x10 u32 file table + name size
//     0x14 u32 data offset (0x2000 / 0x8000)     0x18 u32 stored data size
//   file table at its offset: u32 count, then count x
//     { u32 name hash, u32 name offset (bit 31 = last entry), u32 size, u32 offset }
//   Member offsets address the archive's decompressed image: data starts at the
//   data offset, so a member's bytes are data[offset - data offset, + size].
//
//   GFCP block (at the data offset, little-endian)
//     0x00 "GFCP"  0x04 u32 version (1)  0x08 u32 method  0x0C u32 decompressed size  0x10 u32 compressed size
//     method 1 = byte pair encoding (Gage 1994): repeated blocks of
//       pair table: count byte c; c > 127 skips c - 127 literal codes, else c + 1
//                   entries follow (left byte, then right byte when left != code);
//                   another count byte follows until all 256 codes are defined
//       u16 big-endian code count, then that many codes; a code expands
//       recursively to (left, right) unless left == code (a literal).
//
// Hostile-input safe: every read is bounds checked, output and expansion depth are capped.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nwii::runtime::gfac {

inline constexpr size_t kMaxOutput = size_t{512} << 20;

struct Member {
    std::string name;      // from the name table, empty when absent
    uint32_t name_hash = 0;
    uint32_t offset = 0;   // in the decompressed image (includes the data offset)
    uint32_t size = 0;
};

struct Archive {
    uint32_t version = 0;
    bool compressed = false;
    uint32_t method = 0;            // GFCP method (0 when stored)
    uint32_t data_offset = 0;
    std::vector<Member> members;
    std::vector<uint8_t> data;      // decompressed (or stored) data region
};

struct ParseResult {
    std::optional<Archive> archive;
    std::string error;
};

bool is_gfac(std::span<const uint8_t> file);

// GFCP method 1 stream (after the 0x14-byte GFCP header). Stops at `out_size`;
// nullopt when the stream ends early or is damaged.
std::optional<std::vector<uint8_t>> bpe_decompress(std::span<const uint8_t> src, size_t out_size);

ParseResult parse(std::span<const uint8_t> file, size_t max_output = kMaxOutput);

// The member's bytes inside archive.data; empty span when out of range.
std::span<const uint8_t> member_bytes(const Archive& archive, const Member& member);

}  // namespace nwii::runtime::gfac
