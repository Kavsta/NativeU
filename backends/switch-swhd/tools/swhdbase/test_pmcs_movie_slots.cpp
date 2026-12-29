// SPDX-License-Identifier: MPL-2.0
// (swhd-base pmcsmovie) unit checks for runtime/src/yexp/title_pmcs/h264_callback_slots.h (upstream NativeU switch-pmcs,
// Kavsta): the H264DEC callback argument blocks are reused round-robin and stay inside the decoder work buffer.
//   clang++ -std=c++20 -Iruntime/src/yexp/title_pmcs tools/swhdbase/test_pmcs_movie_slots.cpp -o /tmp/t && /tmp/t
#include <cstdio>
#include <cstdint>
#include "h264_callback_slots.h"

using namespace nwii::runtime::h264;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int main() {
    // pool size from the work buffer
    CHECK(callback_slot_count(0) == 0);
    CHECK(callback_slot_count(256) == 0);
    CHECK(callback_slot_count(256 + 191) == 0);
    CHECK(callback_slot_count(256 + 192) == 1);
    CHECK(callback_slot_count(256 + 192 * 8 + 191) == 8);
    CHECK(callback_slot_count((32u << 20) + 0x447) == ((32u << 20) + 0x447 - 256) / 192);
    // round robin: a movie longer than the pool keeps getting slots (2,500 pictures, the EU opening)
    const uint32_t slots = 8;
    for (uint32_t f = 0; f < 2500; ++f) {
        const uint32_t s = callback_slot(f, slots);
        CHECK(s < slots);
        CHECK(s == f % slots);
        if (f >= slots) CHECK(s == callback_slot(f - slots, slots));
    }
    CHECK(callback_slot(7, 8) == 7);
    CHECK(callback_slot(8, 8) == 0);
    CHECK(callback_slot(0, 1) == 0 && callback_slot(12345, 1) == 0);
    // argument addresses: after the 256-byte header, 192 bytes apart, the last one inside the buffer
    const uint32_t work = 0x40000000u, size = 256 + 192 * 8;
    CHECK(callback_argument(work, 0) == work + 256);
    CHECK(callback_argument(work, 1) - callback_argument(work, 0) == 192);
    const uint32_t n = callback_slot_count(size);
    CHECK(callback_argument(work, n - 1) + kCallbackArgumentBytes <= work + size);
    CHECK(callback_argument(work, n) + kCallbackArgumentBytes > work + size);
    std::printf("test_pmcs_movie_slots: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
