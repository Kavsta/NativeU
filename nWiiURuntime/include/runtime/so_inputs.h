#pragma once

// sopack: stream-out kernel inputs outside a shader cache. A stream-out kernel (latte_shader.h
// translate_streamout_compute) is a function of the vertex program, its 52 GX2VertexShader register words
// and the fetch program; none of them sits in a src/ blob when the draw never built a graphics pipeline
// (Woolly World's stream-out-only shape-animation draws). Offline tools (nx_glsl_harvest --so-inputs) take
// such triples from any source (converted Cemu entries + the static scan corpus) in this container:
//   "NWSI" u32 version (1) u32 count, then per entry
//   u32 n_regs, n_regs x u32 register words, u32 vs bytes, vs program, u32 fetch bytes, fetch program
// All fields little-endian; register words host values. Bounds checked: damage -> nullopt.
// Contents are game-derived: local only.

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace nwii::runtime::soinputs {

struct Entry {
    std::vector<uint32_t> vs_regs;
    std::vector<uint8_t> vs;
    std::vector<uint8_t> fs;
    bool operator==(const Entry&) const = default;
};

inline constexpr uint32_t kMagic = 0x4953574Eu;  // "NWSI" read little-endian (not the so/ cache file "NWSO")
inline constexpr uint32_t kMaxRegs = 64;
inline constexpr uint32_t kMaxProgram = 0x10000;

inline std::vector<uint8_t> write(std::span<const Entry> entries) {
    std::vector<uint8_t> out;
    const auto u32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    u32(kMagic);
    u32(1);
    u32(static_cast<uint32_t>(entries.size()));
    for (const auto& e : entries) {
        u32(static_cast<uint32_t>(e.vs_regs.size()));
        for (const uint32_t w : e.vs_regs) u32(w);
        u32(static_cast<uint32_t>(e.vs.size()));
        out.insert(out.end(), e.vs.begin(), e.vs.end());
        u32(static_cast<uint32_t>(e.fs.size()));
        out.insert(out.end(), e.fs.begin(), e.fs.end());
    }
    return out;
}

inline std::optional<std::vector<Entry>> read(std::span<const uint8_t> d) {
    size_t pos = 0;
    const auto u32 = [&](uint32_t& v) {
        if (d.size() - pos < 4 || pos > d.size()) return false;
        v = uint32_t{d[pos]} | uint32_t{d[pos + 1]} << 8 | uint32_t{d[pos + 2]} << 16 | uint32_t{d[pos + 3]} << 24;
        pos += 4;
        return true;
    };
    const auto bytes = [&](std::vector<uint8_t>& out) {
        uint32_t n = 0;
        if (!u32(n) || n > kMaxProgram || d.size() - pos < n) return false;
        out.assign(d.begin() + static_cast<std::ptrdiff_t>(pos), d.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return true;
    };
    uint32_t magic = 0, version = 0, count = 0;
    if (!u32(magic) || magic != kMagic || !u32(version) || version != 1 || !u32(count)) return std::nullopt;
    std::vector<Entry> out;
    for (uint32_t i = 0; i < count; ++i) {
        Entry e;
        uint32_t n = 0;
        if (!u32(n) || n > kMaxRegs) return std::nullopt;
        e.vs_regs.resize(n);
        for (auto& w : e.vs_regs)
            if (!u32(w)) return std::nullopt;
        if (!bytes(e.vs) || !bytes(e.fs)) return std::nullopt;
        out.push_back(std::move(e));
    }
    if (pos != d.size()) return std::nullopt;  // trailing bytes = not this container
    return out;
}

}  // namespace nwii::runtime::soinputs
