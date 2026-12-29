// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (pmcs-exp) Paper Mario: Color Splash (CNFP01 main.rpx, sha256 6c6369ea...): its heap rules, through the weak
// yexp_title_* hooks of hle/coreinit_mem.cpp. Both rules and their addresses are Project Lumen Etherion's
// (runtime/src/hle/coreinit_mem.cpp, MPL-2.0), which runs the same executable:
// - one 5 MiB sub-heap (allocated at 0x024145FC, made at 0x02414608) runs out under recompiled code: 16 MiB instead.
//   YEXP_PMCS_HEAP16=0 keeps 5 MiB.
// - YEXP_PMCS_SKIP_MOVIE=1 (default; 0 plays it): the intro movie's allocator (made at 0x0243348C) gets no heap, so
//   the game skips the movie (this port has no H.264 decoder).
#include <atomic>
#include <cstdlib>

#include "../../runtime.h"

namespace {
bool word_on(const char* name, bool dflt) {
    const char* e = getenv(name);
    return e && *e ? *e != '0' : dflt;
}
std::atomic<bool> g_enlarged{false};
}  // namespace

uint32_t yexp_title_exp_alloc_size(uint32_t lr, uint32_t size, int32_t align) {
    static const bool on = word_on("YEXP_PMCS_HEAP16", true);
    if (on && lr == 0x024145FCu && size == 0x500000u && align == 4) {
        g_enlarged = true;
        return 0x1000000u;
    }
    return size;
}
uint32_t yexp_title_exp_heap_size(uint32_t lr, uint32_t start, uint32_t size) {
    if (lr == 0x02414608u && size == 0x500000u && g_enlarged.exchange(false)) {
        LOG("[pmcs] expanded heap %08X: 5 -> 16 MiB", start);
        return 0x1000000u;
    }
    return size;
}
uint32_t yexp_title_allocator_heap(uint32_t lr, uint32_t heap) {
    static const bool skip = word_on("YEXP_PMCS_SKIP_MOVIE", true);
    if (skip && lr == 0x0243348Cu) {
        LOG("[pmcs] intro movie skipped (its allocator gets no heap; YEXP_PMCS_SKIP_MOVIE=0 keeps it)");
        return 0;
    }
    return heap;
}
