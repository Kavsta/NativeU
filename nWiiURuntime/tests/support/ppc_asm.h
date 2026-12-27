#pragma once
// Minimal PowerPC encoder for runtime tests (synthetic guest code).
#include <cstdint>
#include <vector>

namespace ppcasm {
inline uint32_t d_form(uint32_t op, uint32_t d, uint32_t a, int32_t imm) {
    return (op << 26) | (d << 21) | (a << 16) | (static_cast<uint32_t>(imm) & 0xFFFFu);
}
inline uint32_t x_form(uint32_t d, uint32_t a, uint32_t b, uint32_t xo, bool rc = false) {
    return (31u << 26) | (d << 21) | (a << 16) | (b << 11) | (xo << 1) | (rc ? 1u : 0u);
}
inline uint32_t addi(uint32_t d, uint32_t a, int32_t imm) { return d_form(14, d, a, imm); }
inline uint32_t li(uint32_t d, int32_t imm) { return addi(d, 0, imm); }
inline uint32_t lwz(uint32_t d, uint32_t a, int32_t imm) { return d_form(32, d, a, imm); }
inline uint32_t lbzu(uint32_t d, uint32_t a, int32_t imm) { return d_form(35, d, a, imm); }
inline uint32_t lhz(uint32_t d, uint32_t a, int32_t imm) { return d_form(40, d, a, imm); }
inline uint32_t stw(uint32_t s, uint32_t a, int32_t imm) { return d_form(36, s, a, imm); }
inline uint32_t stwu(uint32_t s, uint32_t a, int32_t imm) { return d_form(37, s, a, imm); }
inline uint32_t cmpwi(uint32_t a, int32_t imm) { return d_form(11, 0, a, imm); }
inline uint32_t cmplwi(uint32_t a, uint32_t imm) { return d_form(10, 0, a, static_cast<int32_t>(imm)); }
inline uint32_t cmpw(uint32_t a, uint32_t b) { return x_form(0, a, b, 0); }
inline uint32_t cmplw(uint32_t a, uint32_t b) { return x_form(0, a, b, 32); }
inline uint32_t lwzx(uint32_t d, uint32_t a, uint32_t b) { return x_form(d, a, b, 23); }
inline uint32_t lbzx(uint32_t d, uint32_t a, uint32_t b) { return x_form(d, a, b, 87); }
inline uint32_t add(uint32_t d, uint32_t a, uint32_t b) { return x_form(d, a, b, 266); }
inline uint32_t subf_dot(uint32_t d, uint32_t a, uint32_t b) { return x_form(d, a, b, 40, true); }
inline uint32_t mr(uint32_t a, uint32_t s) { return x_form(s, a, s, 444); }
inline uint32_t sraw(uint32_t a, uint32_t s, uint32_t b) { return x_form(s, a, b, 792); }
inline uint32_t rlwinm(uint32_t a, uint32_t s, uint32_t sh, uint32_t mb, uint32_t me) {
    return (21u << 26) | (s << 21) | (a << 16) | (sh << 11) | (mb << 6) | (me << 1);
}
inline uint32_t slwi(uint32_t a, uint32_t s, uint32_t n) { return rlwinm(a, s, n, 0, 31 - n); }
inline uint32_t srwi(uint32_t a, uint32_t s, uint32_t n) { return rlwinm(a, s, 32 - n, n, 31); }
inline uint32_t clrlwi(uint32_t a, uint32_t s, uint32_t n) { return rlwinm(a, s, 0, n, 31); }
inline uint32_t mflr(uint32_t d) { return 0x7C0802A6u | (d << 21); }
inline uint32_t mtlr(uint32_t s) { return 0x7C0803A6u | (s << 21); }
inline constexpr uint32_t kBlr = 0x4E800020u;
inline uint32_t b(uint32_t from, uint32_t to, bool link = false) {
    return (18u << 26) | ((to - from) & 0x03FFFFFCu) | (link ? 1u : 0u);
}
// cr0 conditions: bo 12 = branch if bit set, 4 = if clear; bi 0 lt, 1 gt, 2 eq.
inline uint32_t bc(uint32_t bo, uint32_t bi, uint32_t from, uint32_t to) {
    return (16u << 26) | (bo << 21) | (bi << 16) | ((to - from) & 0xFFFCu);
}
inline uint32_t blt(uint32_t f, uint32_t t) { return bc(12, 0, f, t); }
inline uint32_t bge(uint32_t f, uint32_t t) { return bc(4, 0, f, t); }
inline uint32_t bgt(uint32_t f, uint32_t t) { return bc(12, 1, f, t); }
inline uint32_t ble(uint32_t f, uint32_t t) { return bc(4, 1, f, t); }
inline uint32_t beq(uint32_t f, uint32_t t) { return bc(12, 2, f, t); }
inline uint32_t bne(uint32_t f, uint32_t t) { return bc(4, 2, f, t); }
inline constexpr uint32_t kBgelr = 0x4C800020u;  // bclr 4,0

// Words placed at consecutive addresses from `base`; at() = next address.
struct Code {
    uint32_t base;
    std::vector<uint32_t> words;
    uint32_t at() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void put(uint32_t w) { words.push_back(w); }
    std::vector<uint8_t> bytes() const {
        std::vector<uint8_t> out;
        for (const uint32_t w : words) {
            for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(w >> s));
        }
        return out;
    }
};
} // namespace ppcasm
