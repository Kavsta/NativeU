// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/steady) licence TBD by USER. Host unit test of runtime/src/platform/yexp_core3.h (YEXP_CORE3).
// Run: tools/swhdbase/test_core3.sh
#include <cstdio>

#include "yexp_core3.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

int main() {
    using namespace yexpcore3;
    CHECK(!word_on(nullptr));
    CHECK(!word_on(""));
    CHECK(!word_on("0"));
    CHECK(word_on("1"));
    CHECK(!word_on("10"));
    CHECK(!word_on("yes"));
    CHECK(!word_on(" 1"));
    CHECK(mask_has_core3(0xF));
    CHECK(mask_has_core3(0x8));
    CHECK(!mask_has_core3(0x7));
    CHECK(!mask_has_core3(0x0));
    CHECK(mask_has_core3(0x18));
    // yoshi-exp builds: core 3 only with the word AND the core in the mask (and a mask the kernel gave)
    CHECK(!allowed(true, true, 0x7, "1"));
    CHECK(!allowed(true, true, 0xF, nullptr));
    CHECK(!allowed(true, true, 0xF, "0"));
    CHECK(allowed(true, true, 0xF, "1"));
    CHECK(!allowed(true, false, 0xF, "1"));
    // other builds: as SWHD, the mask alone
    CHECK(allowed(false, true, 0xF, nullptr));
    CHECK(allowed(false, true, 0xF, "0"));
    CHECK(!allowed(false, true, 0x7, nullptr));
    CHECK(!allowed(false, false, 0xF, nullptr));
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
