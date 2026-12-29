// SPDX-License-Identifier: MPL-2.0
// (native1) host test of the native rows' run-time words (runtime/src/yexp/yexp_nativelib.h).
//   c++ -std=c++17 -I runtime/src/yexp tools/swhdbase/test_nativelib.cpp -o /tmp/t && /tmp/t
#include "yexp_nativelib.h"

#include <cstdio>

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

int main() {
    using namespace nativelib;
    const int find = row_id("g3d_resdic_find", 15), data = row_id("g3d_resdic_find_data", 20);
    CHECK(find == 1 && data == 3);
    CHECK(row_id("g3d_resdic_fin", 14) == -1);
    {   // default: all rows on, rows past the table off
        Decision d = decide(nullptr, nullptr, nullptr);
        for (int i = 0; i < kNumRows; i++) CHECK(d.state[i] == 1);
        CHECK(d.state[kNumRows] == 2 && d.state[kMaxRows - 1] == 2);
        CHECK(!d.count && d.unknown == 0);
    }
    {   // YEXP_NATIVE=0: every row off; only an exact "0"
        Decision d = decide("0", nullptr, nullptr);
        for (int i = 0; i < kNumRows; i++) CHECK(d.state[i] == 2);
        d = decide("00", nullptr, nullptr);
        CHECK(d.state[find] == 1);
        d = decide("1", nullptr, nullptr);
        CHECK(d.state[find] == 1);
    }
    {   // YEXP_NATIVE_OFF: listed rows, spaces, empty items, unknown names counted
        Decision d = decide(nullptr, " g3d_resdic_find ,,g3d_resdic_find_data,nope", nullptr);
        CHECK(d.state[find] == 2 && d.state[data] == 2);
        CHECK(d.state[row_id("g3d_resdic_find_index", 21)] == 1);
        CHECK(d.unknown == 1);
        d = decide(nullptr, "g3d_resdic_find_dat", nullptr);  // a prefix is not a row
        CHECK(d.state[data] == 1 && d.unknown == 1);
        d = decide(nullptr, "", nullptr);
        CHECK(d.unknown == 0 && d.state[find] == 1);
    }
    {   // YEXP_NATIVE_COUNT=1 only
        CHECK(decide(nullptr, nullptr, "1").count);
        CHECK(!decide(nullptr, nullptr, "2").count);
        CHECK(!decide(nullptr, nullptr, "").count);
    }
    printf("%s (%d failures)\n", fails ? "FAIL" : "ok", fails);
    return fails != 0;
}
