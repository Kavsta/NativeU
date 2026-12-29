// SPDX-License-Identifier: MPL-2.0
// yexp_so_diag.h: stream-out target ranges, the register decode and the YEXP_SO_DIAG words (synthetic data).
//   c++ -std=c++17 -I runtime/src/yexp runtime/tools/yexp_so_diag_test.cpp -o /tmp/t && /tmp/t
#include "yexp_so_diag.h"

#include <cassert>
#include <cstdio>

using namespace yexp::sodiag;

int main() {
    // ---- ranges: add, hit, inside, merge, touch, edges
    {
        Ranges r;
        assert(r.hit(0x1000, 16) == -1);
        assert(r.add(0x10000000, 0x100));
        assert(!r.add(0x10000040, 0x40));  // inside: not new
        assert(r.n == 1);
        assert(r.hit(0x10000000, 1) == 0 && r.hit(0x100000FF, 1) == 0);
        assert(r.hit(0x10000100, 4) == -1);  // [lo, hi): the end is outside
        assert(r.hit(0x0FFFFFFF, 1) == -1 && r.hit(0x0FFFFFFF, 2) == 0);  // overlap by one byte
        assert(r.hit(0x10000080, 0) == -1);  // empty stream reads nothing
        assert(r.add(0x10000100, 0x100));    // touching: merged into one
        assert(r.n == 1 && r.lo[0] == 0x10000000 && r.hi[0] == 0x10000200);
        assert(r.add(0x20000000, 0x10) && r.n == 2);
        assert(r.add(0x0FFFFF00, 0x20000000 - 0x0FFFFF00 + 8));  // spans both: all merged
        assert(r.n == 1 && r.lo[0] == 0x0FFFFF00 && r.hi[0] == 0x20000010);
        assert(!r.add(0, 0x100) && !r.add(0x3000, 0));  // null / empty ignored
        assert(r.n == 1);
        Ranges w;
        assert(w.add(0xFFFFFF00, 0x200));  // clamped at 4 GiB, no wrap
        assert(w.hi[0] == 0xFFFFFFFF && w.hit(0xFFFFFFF0, 4) == 0 && w.hit(0, 4) == -1);
    }
    // ---- full table: the oldest (least recently added) range goes
    {
        Ranges r;
        for (int i = 0; i < Ranges::kMax; i++) assert(r.add(0x10000000u + uint32_t(i) * 0x1000, 0x100));
        assert(r.n == Ranges::kMax);
        assert(!r.add(0x10000000, 0x80));  // range 0 used again: now the newest
        assert(r.add(0x50000000, 0x100));  // evicts range 1 (oldest)
        assert(r.n == Ranges::kMax);
        assert(r.hit(0x10000000, 4) >= 0 && r.hit(0x10001000, 4) == -1 && r.hit(0x50000000, 4) >= 0);
        assert(r.hit(0x10002000, 4) >= 0);
    }
    // ---- register decode (GX2SetStreamOutBuffer: base >> 8, size >> 2; enable mask bit i)
    {
        uint32_t base = 0, bytes = 0;
        assert(buffer_range(0x5, 0x00123456, 0x40, 0, base, bytes) && base == 0x12345600 && bytes == 0x100);
        assert(!buffer_range(0x5, 0x00123456, 0x40, 1, base, bytes));  // buffer 1 not enabled
        assert(buffer_range(0x5, 0x00200000, 1, 2, base, bytes) && base == 0x20000000 && bytes == 4);
        assert(!buffer_range(0xF, 0, 0x40, 3, base, bytes));  // no base
        assert(!buffer_range(0xF, 0x00200000, 0, 3, base, bytes));  // no size
    }
    // ---- words
    {
        Mode m = parse_mode(nullptr, nullptr);
        assert(!m.on && !m.hide && !hide_now(m, 5));
        m = parse_mode("0", "1:2");
        assert(!m.on);
        m = parse_mode("", nullptr);
        assert(!m.on);
        m = parse_mode("1", "10:20");  // counting only: the window is ignored
        assert(m.on && !m.hide && !hide_now(m, 15));
        m = parse_mode("hide", nullptr);  // every frame
        assert(m.on && m.hide && hide_now(m, 0) && hide_now(m, ~0ull));
        m = parse_mode("hide", "3700:3760");
        assert(hide_now(m, 3700) && hide_now(m, 3760) && !hide_now(m, 3699) && !hide_now(m, 3761));
        m = parse_mode("hide", "50:10");  // backwards: every frame
        assert(hide_now(m, 5) && hide_now(m, 60));
        m = parse_mode("hide", "junk");
        assert(hide_now(m, 123));
    }
    puts("yexp_so_diag_test: OK");
    return 0;
}
