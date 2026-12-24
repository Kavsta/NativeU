#pragma once
// nxrender (2026-12-23): uniform push helpers for the Switch SDL_GPU shim, pure (host-testable).
//  R2b NWIIU_NX_UNIFORM_SPARSE: a stage image arrives as head + zero hole + tail (the renderer did not store the
//      hole). sparse_layout() says what the ring slot holds: the hole is written as zeros (zero_hole) or left as is;
//      an all-zero tail is dropped with the hole when trailing-zero trim is on (Maxwell reads past the bound size as 0).
//  R2c NWIIU_NX_UNIFORM_HASH: "same bytes as the last push of this binding" by one 64-bit content hash per
//      (stage, slot) instead of a byte compare against a shadow copy plus a second copy into the shadow.
#include <cstdint>
#include <cstring>

namespace nwii::nx::uhash {

// 64-bit content hash, 8 bytes per step (not cryptographic). Equal bytes in equal order = equal value.
inline uint64_t hash(const void* data, uint32_t len, uint64_t seed = 0x9E3779B97F4A7C15ull) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = seed ^ (uint64_t{len} * 0xFF51AFD7ED558CCDull);
    while (len >= 32) {  // 4 independent lanes: the A57 keeps several multiplies in flight
        uint64_t w[4];
        std::memcpy(w, p, 32);
        const uint64_t a = (h ^ w[0]) * 0xC4CEB9FE1A85EC53ull;
        const uint64_t b = (w[1] + 0x165667B19E3779F9ull) * 0x9E3779B185EBCA87ull;
        const uint64_t c = (w[2] ^ 0x27D4EB2F165667C5ull) * 0xC2B2AE3D27D4EB4Full;
        const uint64_t d = (w[3] + 0x85EBCA77C2B2AE63ull) * 0xFF51AFD7ED558CCDull;
        h = (a ^ (a >> 29)) + (b ^ (b >> 31)) * 3 + (c ^ (c >> 27)) * 5 + (d ^ (d >> 33)) * 7;
        p += 32;
        len -= 32;
    }
    while (len >= 8) {
        uint64_t w;
        std::memcpy(&w, p, 8);
        h = (h ^ w) * 0xC4CEB9FE1A85EC53ull;
        h ^= h >> 29;
        p += 8;
        len -= 8;
    }
    uint64_t tail = 0;
    if (len != 0) std::memcpy(&tail, p, len);
    h = (h ^ tail ^ (uint64_t{len} << 56)) * 0xC4CEB9FE1A85EC53ull;
    return h ^ (h >> 32);
}

// Hash of a sparse image: head, the hole length (contents zero or don't care), tail.
inline uint64_t sparse_hash(const void* head, uint32_t head_len, uint32_t hole_len, const void* tail,
                            uint32_t tail_len) {
    const uint64_t h = hash(head, head_len);
    return hash(tail, tail_len, h ^ (uint64_t{hole_len} * 0x9E3779B97F4A7C15ull) ^ 0xA5A5A5A5u);
}

// Per command buffer: the last push of each (stage, slot) by hash and bound length.
class HashShadow {
public:
    void reset() {
        for (auto& s : e_)
            for (auto& x : s) x.valid = false;
    }
    bool same(uint32_t stage, uint32_t slot, uint64_t h, uint32_t len) const {
        if (stage >= 3 || slot >= 4) return false;
        const auto& x = e_[stage][slot];
        return x.valid && x.hash == h && x.len == len;
    }
    void record(uint32_t stage, uint32_t slot, uint64_t h, uint32_t len) {
        if (stage < 3 && slot < 4) e_[stage][slot] = {true, h, len};
    }
    void forget(uint32_t stage, uint32_t slot) {
        if (stage < 3 && slot < 4) e_[stage][slot].valid = false;
    }

private:
    struct E { bool valid{false}; uint64_t hash{0}; uint32_t len{0}; };
    E e_[3][4];
};

inline bool all_zero(const void* data, uint32_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (uint32_t i = 0; i < len; ++i)
        if (p[i] != 0) return false;
    return true;
}

// What a sparse push writes into its ring slot (offsets from the slot start). The head goes to [0, head_len).
struct SparseLayout {
    uint32_t length{};     // bytes the binding covers (before alignment)
    uint32_t zero_from{};  // [zero_from, zero_to) written as zeros
    uint32_t zero_to{};
    uint32_t tail_at{};    // tail copied to [tail_at, tail_at + tail_len)
    uint32_t tail_len{};   // 0 = no tail
};
inline SparseLayout sparse_layout(uint32_t head_len, uint32_t hole_len, const void* tail, uint32_t tail_len,
                                  bool zero_hole, bool trim) {
    SparseLayout l;
    if (trim && (tail_len == 0 || all_zero(tail, tail_len))) {
        l.length = head_len;  // the zero hole and the zero tail read as 0 past the bound size
        return l;
    }
    l.length = head_len + hole_len + tail_len;
    if (zero_hole) {
        l.zero_from = head_len;
        l.zero_to = head_len + hole_len;
    }
    l.tail_at = head_len + hole_len;
    l.tail_len = tail_len;
    return l;
}

}  // namespace nwii::nx::uhash
