#pragma once
// nxpsq0: the synthetic program of psq_gqr0_test (no game data). Every psq form, W = 0 / 1, GQR index 0
// (inline GQR0 form under --psq-gqr0) and 1 (generic helper either way), rA = 0, the update forms, and a
// store-then-load alias through r1 == r2.

#include <array>
#include <cstdint>

namespace psq_test {
constexpr uint32_t text = 0x02000000;

constexpr uint32_t q(unsigned op, unsigned f, unsigned ra, bool w, unsigned i, int d) {
    return (op << 26) | (f << 21) | (ra << 16) | (w ? 1u << 15 : 0u) | (i << 12) |
           (static_cast<uint32_t>(d) & 0xFFFu);
}

constexpr std::array words{
    q(56, 1, 1, false, 0, 0),     // psq_l   f1, 0(r1)
    q(56, 2, 1, true, 0, 8),      // psq_l   f2, 8(r1), W
    q(60, 3, 2, false, 0, 0),     // psq_st  f3, 0(r2)
    q(60, 4, 2, true, 0, 8),      // psq_st  f4, 8(r2), W
    q(57, 5, 1, false, 0, 16),    // psq_lu  f5, 16(r1)
    q(61, 6, 2, false, 0, 16),    // psq_stu f6, 16(r2)
    q(56, 7, 1, false, 1, -8),    // psq_l   f7, -8(r1), GQR1
    q(57, 8, 1, true, 0, 8),      // psq_lu  f8, 8(r1), W
    q(61, 1, 2, true, 0, -4),     // psq_stu f1, -4(r2), W
    q(60, 2, 0, false, 0, 0x10),  // psq_st  f2, 0x10(0)
    q(56, 9, 0, false, 0, 0x10),  // psq_l   f9, 0x10(0)
    q(60, 10, 2, false, 1, 4),    // psq_st  f10, 4(r2), GQR1
};

// The GQR0 sites alone (a block holding a GQR1 site stays in pinned fallback form): pinned form with the
// option on.
constexpr uint32_t text0 = 0x02001000;
constexpr std::array words0{words[0], words[1], words[2], words[3], words[4],
                            words[5], words[7], words[8], words[9], words[10]};
}  // namespace psq_test
