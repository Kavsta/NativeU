// SPDX-License-Identifier: MPL-2.0
// (swhd-base) MPL-2.0.
//
// YEXP_GS=1 (yexp_gs.h): the word and the counters (gs_draws: GS draws the renderer was given; gs_drawn: ... drawn;
// gs_not_ready: ... skipped for a GS stage pending or failed).
#include "yexp_gs.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>

std::atomic<uint64_t> g_yexp_gs_draws{0}, g_yexp_gs_drawn{0}, g_yexp_gs_not_ready{0};

namespace yexp {
void register_counter(const char* name, const void* counter) __attribute__((weak));
}

bool yexp_gs_on() {
    static const bool on = yexp_gs::parse_mode(getenv("YEXP_GS")) != 0;
    return on;
}

namespace {
struct Register {
    Register() {
        if (!yexp::register_counter || !yexp_gs_on()) return;
        yexp::register_counter("gs_draws", &g_yexp_gs_draws);
        yexp::register_counter("gs_drawn", &g_yexp_gs_drawn);
        yexp::register_counter("gs_not_ready", &g_yexp_gs_not_ready);
    }
} g_register;
}  // namespace
