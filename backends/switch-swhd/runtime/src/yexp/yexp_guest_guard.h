// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (pmcs-hwfix, licence TBD by USER) Is a guest range backed? The GPU uploads (gfx/deko/memory.cpp guest_upload) ask
// before they copy guest memory, so a stray guest address (a uniform block or vertex buffer the game left pointing at a
// gap of the guest window) skips that draw with one log line instead of ending the program with a data abort.
//
// Only the guest ranges init_memory backed on the Switch (platform/core_switch.cpp) are registered; with none
// registered (desktop builds: the whole window is mapped) every range counts as backed. The table is filled once at
// start-up, before any other thread runs, and only read after that.
//
// Word: YEXP_GUARD_UPLOAD = 1 or unset (on) | 0 (off). Cost: a compare per range of the table (6-7 ranges) on each
// upload that misses the frame's upload table (runtime/tools/yexp_guest_guard_test.cpp measures it).
#pragma once
#include <cstddef>
#include <cstdint>

namespace yexp::guest_guard {

struct Ranges {
    static constexpr int kMax = 16;
    uint64_t start[kMax] = {}, end[kMax] = {};
    int count = 0;
    // false when the table is full or the range is empty
    bool add(uint64_t s, uint64_t size) {
        if (count >= kMax || size == 0) return false;
        start[count] = s;
        end[count] = s + size;
        count++;
        return true;
    }
    // [addr, addr + size) inside one backed range (size 0 counts as 1 byte); every range when nothing is registered
    bool backed(uint32_t addr, uint32_t size) const {
        if (count == 0) return true;
        const uint64_t a = addr, e = uint64_t(addr) + (size ? size : 1);
        for (int i = 0; i < count; i++)
            if (a >= start[i] && e <= end[i]) return true;
        return false;
    }
};

// A small table of the addresses already logged: each one once (the first kSlots; after that only the count).
struct OnceLog {
    static constexpr int kSlots = 64;
    uint32_t seen[kSlots] = {};
    int used = 0;
    uint64_t refused = 0;
    // true: log this one (a new address with a free slot)
    bool first(uint32_t addr) {
        refused++;
        for (int i = 0; i < used; i++)
            if (seen[i] == addr) return false;
        if (used >= kSlots) return false;
        seen[used++] = addr;
        return true;
    }
};

// ---- runtime side (yexp_guest_guard.cpp)
void add_backed(uint64_t start, uint64_t size);  // core_switch.cpp's init_memory, once per guest range it backed
bool on();                                        // YEXP_GUARD_UPLOAD (read once)
// false: [addr, addr + size) is not backed; logged once per address (`what`: the caller's name) and counted
bool check(uint32_t addr, uint32_t size, const char* what);
uint64_t refused();  // uploads refused so far

}  // namespace yexp::guest_guard
