#pragma once

// zshaders2: AGL shader archives for the static shader scanner (container
// "sharcfb"): SHARCFB payloads ("BAHS", little-endian) standalone or nested
// in Yaz0 streams and SARC archives (*.sharcfb, *.sarc, *.szs, *.pack).
//
// A SHARCFB shader descriptor is a GX2VertexShader / GX2PixelShader struct in
// little-endian words with the pointers relative to the descriptor: vertex =
// 52 register words, program size (+0xD0), program offset (+0xD4), mode
// (+0xD8), then the uniform block / var / ... / sampler / attribute tables
// (count, offset); pixel = 41 register words, size (+0xA4), offset (+0xA8),
// mode (+0xAC), tables. Loading converts it to the big-endian struct the game
// passes to GX2SetVertexShader / GX2SetPixelShader, so the struct word VALUES
// are the descriptor's little-endian words: a shader read here carries the
// same `gfd::Shader` words (registers, size word, pointer word zeroed) and so
// the same shader-cache keys as the runtime's struct path.
//
// The record chain of the archive is not decoded: every byte offset is tried
// as a descriptor and accepted only when the size / offset / mode words are
// sane, the program is 256-byte aligned inside the payload, every reflection
// table entry names a printable string, and the microcode agrees with the
// stage (a vertex program starts with CALL_FS). One shader per program offset
// (the richer reflection wins). Same acceptance rules as nWiiURecomp's corpus
// walker (shader_sharcfb.cpp), which the runtime cannot link (it depends on
// the runtime). Everything is bounds checked; damage skips, never throws.

#include "runtime/gfd.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nwii::runtime::sharc {

// Yaz0 (Nintendo LZ77, big-endian header "Yaz0" + u32 size). nullopt for a bad
// magic, a truncated stream, a back reference before the start, or a declared
// size above `max_output`.
std::optional<std::vector<uint8_t>> yaz0_decompress(std::span<const uint8_t> data,
                                                    size_t max_output = size_t{256} << 20);

struct Entry {
    std::string name;
    size_t offset = 0;  // into the archive bytes
    size_t size = 0;
};

// SARC entries (either byte order mark). False when `data` is not a SARC or its
// header / SFAT / SFNT is damaged; nodes with an impossible range are skipped.
bool sarc_entries(std::span<const uint8_t> data, std::vector<Entry>& out);

// Shaders of one SHARCFB payload ("BAHS" magic), in program-offset order.
std::vector<gfd::Shader> sharcfb_shaders(std::span<const uint8_t> data);

struct Stats {
    size_t yaz0 = 0, sarc = 0, sharcfb = 0;  // containers opened
    size_t errors = 0;                       // damaged Yaz0 / SARC, depth limit
    size_t gfd_payloads = 0, gfd_shaders = 0;  // `gfd`: leaf payloads holding GX2 GFD streams, their shaders
};

// What collect() takes from the leaf payloads.
struct Want {
    bool sharcfb = true;  // SHARCFB ("BAHS") payloads
    // zlists 12-08: GX2 GFD streams ("Gfx2", gfd::find_shaders) embedded in any other payload, e.g. the
    // .gsh files a BFRES carries (Wind Waker HD content/Common/Misc/Misc.szs = Yaz0(SARC(Misc.bfres)) holds
    // 9 VS / 17 PS programs the game submits; a raw-bytes search never sees them through Yaz0). Scanner
    // container "sarc_gfd". The same GX2 struct words as the gfd container, so the same keys.
    bool gfd = false;
};

// Recurses through Yaz0 and SARC (at most 8 levels) and appends the shaders of
// every SHARCFB payload found (archive order); with want.gfd also the GFD
// streams of every other payload (the top level included). Other payloads are
// ignored.
void collect(std::span<const uint8_t> data, std::vector<gfd::Shader>& out, Stats& stats, int depth = 0,
             Want want = {});

}  // namespace nwii::runtime::sharc
