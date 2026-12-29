// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (pmcs-hwfix, licence TBD by USER) the runtime side of yexp_guest_guard.h
#include "yexp_guest_guard.h"

#include <cstdlib>
#include <mutex>

#include "../runtime.h"

namespace yexp::guest_guard {
namespace {
Ranges g_ranges;  // filled at start-up (init_memory), read-only after
OnceLog g_log;    // under g_logMutex (only on a refusal)
std::mutex g_logMutex;
}  // namespace

void add_backed(uint64_t start, uint64_t size) {
    if (!g_ranges.add(start, size)) LOG("[mem] guard: range %llX (+%llX) not recorded (table full)",
                                        (unsigned long long)start, (unsigned long long)size);
}

bool on() {
    static const bool v = [] {
        const char* e = getenv("YEXP_GUARD_UPLOAD");
        return !(e && e[0] == '0' && e[1] == '\0');
    }();
    return v;
}

bool check(uint32_t addr, uint32_t size, const char* what) {
    if (g_ranges.backed(addr, size)) return true;
    std::lock_guard<std::mutex> lk(g_logMutex);
    if (g_log.first(addr))
        LOG("[dk] guard: %s of guest %08X (+%X) is outside the backed guest memory: draw skipped (YEXP_GUARD_UPLOAD; "
            "logged once per address, %d so far)", what, addr, size, g_log.used);
    return false;
}

uint64_t refused() {
    std::lock_guard<std::mutex> lk(g_logMutex);
    return g_log.refused;
}

}  // namespace yexp::guest_guard
