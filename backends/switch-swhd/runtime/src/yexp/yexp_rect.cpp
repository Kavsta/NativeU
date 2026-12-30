// SPDX-License-Identifier: MPL-2.0
// (swhd-base) MPL-2.0.
//
// YEXP_RECT=1 (yexp_rect.h): the word, the special-state flags as the render thread has executed them, the counters.
#include "yexp_rect.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>

std::atomic<uint64_t> g_yexp_rect_draws{0}, g_yexp_rect_refused{0}, g_yexp_rect_s8_clears{0}, g_yexp_rect_unshown{0};
uint16_t g_yexp_special_flags = 0;  // render thread only (OP_SPECIAL_STATE, gx2_core.cpp)

namespace yexp {
void register_counter(const char* name, const void* counter) __attribute__((weak));
}

int yexp_rect_mode() {
    static const int m = yexp_rect::parse_mode(getenv("YEXP_RECT"));
    return m;
}
bool yexp_rect_on() { return yexp_rect_mode() != 0; }

// render thread: GX2SetSpecialState(id, enable) reached it, in order with the draws
void yexp_special_state(uint32_t id, uint32_t enable) {
    g_yexp_special_flags = yexp_rect::apply(g_yexp_special_flags, id, enable);
}

namespace {
struct Register {
    Register() {
        if (!yexp::register_counter || !yexp_rect_on()) return;
        yexp::register_counter("rect_draws", &g_yexp_rect_draws);
        yexp::register_counter("rect_refused", &g_yexp_rect_refused);
        yexp::register_counter("rect_s8_clears", &g_yexp_rect_s8_clears);
        yexp::register_counter("rect_unshown", &g_yexp_rect_unshown);
    }
} g_register;
}  // namespace
