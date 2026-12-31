#pragma once

// Unity serialized files (*.assets, sharedassets*.assets, resources.assets, level<N>, mainData,
// "unity default resources") read for the static shader scan (`[shader_scan]` container "unity_assets").
// Reimplemented from the observed layout (no third-party code). Supported: serialized format 9 written by
// Unity 4.x (the Wii U player of Unity 4.3). Other formats with the same 20-byte header (5..21) and format 9
// from another Unity major are refused by name; other layouts (pre-9 metadata-at-end, 22+) are not recognised
// as serialized files at all. Shader objects are sorted by offset; repeated or overlapping ranges are damage.
//
//   header (always big-endian)    u32 metadata size, u32 file size, u32 format, u32 data offset,
//                                 u8 endianness (1 = big), 3 reserved zero bytes
//   metadata (file endianness)    unity version (NUL-terminated, "4.3.7f1"), u32 target platform,
//                                 u32 type count + type trees (player builds: 0), i32 big-id flag,
//                                 u32 object count, objects { u32|u64 path id, u32 offset, u32 size,
//                                 i32 type id, u16 class id, u16 destroyed }
//   object data                   at data offset + object offset
//
// A Shader object (class 48) starts with two aligned strings (u32 length + bytes, padded to 4): m_Name and
// m_Script, the compiled ShaderLab text. Its Wii U programs are quoted strings "!!CAFE\n<nibbles>": the bytes
// as letters 'a'..'p' (high nibble first), wrapped with newlines. A non-empty string is one pipeline blob
// (big-endian):
//
//   u32 0xCAFEEFAC, u32 vertex part size V, u32 pixel part size P,
//   V bytes   GX2VertexShader struct (52 register words, program size, program pointer, ...) + its arrays
//   P bytes   GX2PixelShader struct (41 register words, program size, program pointer, ...) + its arrays
//   vertex program bytes (the VS size word), pixel program bytes (the PS size word); nothing after them.
//
// The fragment SubProgram of such a pass is an empty "!!CAFE" string (counted, not an error). The struct
// words are what the engine hands to GX2SetVertexShader / GX2SetPixelShader, so the stages key exactly like
// the `gfd` struct path (gfd::Shader, pointer word zeroed).
//
// Hostile-input safe: every read is bounds checked against the file and the object, sizes are capped,
// damage skips the program or the object and is counted; nothing throws.

#include "runtime/gfd.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::unity {

inline constexpr uint32_t kSupportedFormat = 9;
inline constexpr uint32_t kShaderClassId = 48;
inline constexpr uint32_t kBlobMagic = 0xCAFEEFAC;
inline constexpr uint64_t kMaxMetadata = uint64_t{256} << 20;  // object table + type trees
inline constexpr uint64_t kMaxShaderObject = uint64_t{64} << 20;
inline constexpr uint32_t kMaxProgram = 1u << 20;              // one stage's program bytes
inline constexpr size_t kMaxStages = size_t{1} << 20;         // stages one file may yield

// Random access to one file: read() fills all of `out` from `offset` or returns false.
struct Source {
    uint64_t size = 0;
    std::function<bool(uint64_t offset, std::span<uint8_t> out)> read;
};

struct Header {
    uint32_t metadata_size = 0, file_size = 0, format = 0, data_offset = 0;
    bool big_endian = true;
};

// The fixed 20-byte header of a serialized file of `file_size` bytes: plausible format, declared size equal
// to the real size, metadata and data inside the file, reserved bytes zero. nullopt = not a serialized file
// (any other content file: never an error).
std::optional<Header> sniff(std::span<const uint8_t> first20, uint64_t file_size);

struct Stats {
    size_t objects = 0;         // object table entries
    size_t shaders = 0;         // Shader objects read
    size_t programs = 0;        // "!!CAFE" strings
    size_t empty_programs = 0;  // empty strings (the fragment placeholder of a pass)
    size_t blobs = 0;           // pipeline blobs decoded (one VS + one PS each)
    size_t bad_programs = 0;    // damaged strings or blobs, skipped
    size_t bad_objects = 0;     // Shader objects whose fields do not fit the object, skipped
};

struct ScanResult {
    bool serialized = false;    // sniff() accepted the header
    std::string error;          // refusal (unsupported format / Unity version) or damaged metadata; empty = read
    std::string unity_version;
    uint32_t format = 0;
    std::vector<gfd::Shader> shaders;  // per blob: the vertex stage, then the pixel stage; object order
    Stats stats;
};

// Reads one serialized file. Not a serialized file: serialized = false, no error.
ScanResult scan(const Source& source);

// Pure pieces (tests).
// Nibble text ('a'..'p', newlines and carriage returns ignored) -> bytes; nullopt on any other character or an
// odd nibble count.
std::optional<std::vector<uint8_t>> decode_nibbles(std::string_view text);
// One pipeline blob -> its vertex + pixel stage appended to `out`; false (nothing appended) on damage.
bool parse_blob(std::span<const uint8_t> blob, std::vector<gfd::Shader>& out);
// Every "!!CAFE" string of a compiled ShaderLab text.
void scan_script(std::string_view script, std::vector<gfd::Shader>& out, Stats& stats);

}  // namespace nwii::runtime::unity
