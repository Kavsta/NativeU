// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of gx2/cmd_block.h (yexpgpucut): which command blocks YEXP_DL_BLOCK stages in one copy, and the
// "same as the last staged command" check of YEXP_INVAL_COALESCE.
//   c++ -std=c++20 -Wall -Wextra runtime/tools/yexp_cmd_block_test.cpp -o t && ./t
#include <cstdio>
#include <vector>

#include "../src/gx2/cmd_block.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

constexpr uint32_t kOps = 36, kStopLo = 14, kStopHi = 18;  // (gx2_cmd.h's values do not matter here)
static uint32_t hdr(uint32_t op, uint32_t n) { return op | (n << 8); }

int main() {
    using namespace gx2block;
    uint32_t last = 77, cmds = 77;
    // ---- scan
    {
        const std::vector<uint32_t> b = {hdr(1, 2), 0xA000, 5, hdr(2, 4), 4, 3, 0, 1, hdr(0, 0), hdr(9, 1), 0x123};
        CHECK(scan(b.data(), uint32_t(b.size()), kOps, kStopLo, kStopHi, last, cmds));
        CHECK(last == 9 && cmds == 4);
        // one command
        const uint32_t one[] = {hdr(1, 1), 7};
        CHECK(scan(one, 2, kOps, kStopLo, kStopHi, last, cmds) && last == 0 && cmds == 1);
        // a zero-payload command at the end
        const uint32_t z[] = {hdr(1, 1), 7, hdr(3, 0)};
        CHECK(scan(z, 3, kOps, kStopLo, kStopHi, last, cmds) && last == 2 && cmds == 2);
    }
    last = cmds = 77;
    {
        const uint32_t op_high[] = {hdr(1, 1), 7, hdr(kOps, 0)};
        CHECK(!scan(op_high, 3, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t op_max[] = {hdr(kOps - 1, 0)};
        CHECK(scan(op_max, 1, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t past_end[] = {hdr(1, 3), 1, 2};  // payload runs past the block
        CHECK(!scan(past_end, 3, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t exact_end[] = {hdr(1, 2), 1, 2};
        CHECK(scan(exact_end, 3, kOps, kStopLo, kStopHi, last, cmds) && cmds == 1);
        const uint32_t huge[] = {hdr(1, 0xFFFFFF), 1};  // (no overflow of i + 1 + n)
        CHECK(!scan(huge, 2, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t stop_lo[] = {hdr(1, 1), 7, hdr(kStopLo, 0)};
        CHECK(!scan(stop_lo, 3, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t stop_hi[] = {hdr(kStopHi, 1), 0};
        CHECK(!scan(stop_hi, 2, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t stop_mid[] = {hdr(16, 0)};
        CHECK(!scan(stop_mid, 1, kOps, kStopLo, kStopHi, last, cmds));
        const uint32_t below[] = {hdr(kStopLo - 1, 0), hdr(kStopHi + 1, 0)};
        CHECK(scan(below, 2, kOps, kStopLo, kStopHi, last, cmds) && cmds == 2 && last == 1);
        CHECK(!scan(nullptr, 3, kOps, kStopLo, kStopHi, last, cmds));
        CHECK(!scan(below, 0, kOps, kStopLo, kStopHi, last, cmds));
    }
    // a refused block leaves last / cmds alone
    {
        uint32_t l = 5, c = 6;
        const uint32_t bad[] = {hdr(1, 1), 7, hdr(kOps, 0)};
        CHECK(!scan(bad, 3, kOps, kStopLo, kStopHi, l, c) && l == 5 && c == 6);
    }
    // ---- ends_with
    {
        const uint32_t p[3] = {0xF, 0, 0xFFFFFFFF};
        std::vector<uint32_t> w = {hdr(1, 1), 7, hdr(11, 3), 0xF, 0, 0xFFFFFFFF};
        CHECK(ends_with(w.data(), w.size(), 2, 11, p, 3));
        CHECK(!ends_with(w.data(), w.size(), 0, 11, p, 3));          // last points elsewhere
        CHECK(!ends_with(w.data(), w.size(), 2, 12, p, 3));          // another op
        const uint32_t q[3] = {0xF, 0, 0xFFFFFFFE};
        CHECK(!ends_with(w.data(), w.size(), 2, 11, q, 3));          // another payload (last word)
        const uint32_t r[3] = {0xE, 0, 0xFFFFFFFF};
        CHECK(!ends_with(w.data(), w.size(), 2, 11, r, 3));          // another payload (first word)
        w.push_back(hdr(1, 0));                                     // something staged after it
        CHECK(!ends_with(w.data(), w.size(), 2, 11, p, 3));
        w.pop_back();
        CHECK(!ends_with(w.data(), w.size(), 2, 11, p, 2));          // other length (header differs)
        CHECK(!ends_with(w.data(), w.size(), 99, 11, p, 3));         // last out of range
        CHECK(!ends_with(nullptr, 0, 0, 11, p, 3));
        const uint32_t e[] = {hdr(5, 0)};
        CHECK(ends_with(e, 1, 0, 5, nullptr, 0));
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
