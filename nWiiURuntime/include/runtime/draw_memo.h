#pragma once
// nxrender R4 (2026-12-23) NWIIU_SHADER_DRAW_MEMO=1 (default off): per-draw shader lookup memo.
// The draw path resolves its translation per draw: three program fingerprints (14 guest words each) + three memo
// map lookups (ShaderMemo), the PS cube/array mask, then the (vs, ps, fs, content) translation map. Inside one
// swap the answer for the same shader objects is the same unless the guest invalidates shader memory
// (GX2Invalidate shader mode bumps `generation`), so a small direct-mapped table answers repeats from
// (descriptor addresses, each descriptor's program pointer + size, cube mask, swap, generation).
// Program bytes rewritten in place inside one swap without a GX2Invalidate are not seen until the next swap
// (NWIIU_SHADER_MEMO already re-hashes only once per swap; its per-draw fingerprint is what this skips).
// Pure (no renderer state) so the hit / invalidation rules are unit tested.
#include <array>
#include <cstdint>

namespace nwii::runtime::drawmemo {

struct ShaderKey {
    uint32_t vs{}, ps{}, fs{};             // descriptor addresses
    uint32_t vs_data{}, vs_size{};         // what the descriptors point at now
    uint32_t ps_data{}, ps_size{};
    uint32_t fs_data{}, fs_size{};
    uint32_t cube{};                       // ps_cube_mask (part of the translation key)
    bool operator==(const ShaderKey&) const = default;
    uint64_t hash() const {
        uint64_t h = 0x9E3779B97F4A7C15ull;
        for (const uint32_t v : {vs, ps, fs, vs_data, vs_size, ps_data, ps_size, fs_data, fs_size, cube}) {
            h = (h ^ v) * 0xFF51AFD7ED558CCDull;
            h ^= h >> 32;
        }
        return h;
    }
};

template <class V, size_t N = 128>
class ShaderDrawMemo {
    static_assert((N & (N - 1)) == 0, "power of two");

public:
    struct Entry {
        ShaderKey key{};
        uint64_t swap{~0ull}, generation{~0ull};
        V value{};
        uint64_t content{};
    };
    // A hit needs the same key, swap and generation.
    const Entry* find(const ShaderKey& key, uint64_t swap, uint64_t generation) {
        const Entry& e = table_[key.hash() & (N - 1)];
        if (e.swap == swap && e.generation == generation && e.key == key) {
            ++hits;
            return &e;
        }
        ++misses;
        return nullptr;
    }
    void store(const ShaderKey& key, uint64_t swap, uint64_t generation, V value, uint64_t content) {
        table_[key.hash() & (N - 1)] = {key, swap, generation, value, content};
    }
    void clear() { table_.fill(Entry{}); }
    uint64_t hits{}, misses{};

private:
    std::array<Entry, N> table_{};
};

inline bool parse_on(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

}  // namespace nwii::runtime::drawmemo
