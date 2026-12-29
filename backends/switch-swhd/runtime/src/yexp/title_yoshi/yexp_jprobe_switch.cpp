// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) YEXP_JUMP_PROBE=1 (rig measurement only, default off): Yoshi's velocity per swap around
// each jump, to compare the jump of the 60 and the 30 fps mode. The game's jump code (static reading of pj023.rpx EUR
// v16) works on one object: velocity x/y/z at +4/+8/+0xC (per game step), gravity rates at +0x660 (rise) / +0x664 (top,
// fall). 0x028867B4 starts a jump (rates = JUMP_UP_GRAVRATE_START / JUMP_TOP_GRAVRATE_START), 0x028867D0 is the jump's
// per-step update. Both are reached only through the dispatch table (pointer-to-member calls), so they are put there
// in front of the recompiled code. Lines: "[jprobe] start ..." at a jump's start, "[jprobe] s=<swap> ..." for 150 swaps.
#ifdef YEXP_HOME
#include <atomic>
#include <cstdlib>
#include <cstring>
#include "../../runtime.h"

extern "C" void f_028867B4(Cpu* c);
extern "C" void f_028867D0(Cpu* c);

namespace yexp {
namespace {
std::atomic<uint32_t> g_obj{0};
std::atomic<uint64_t> g_starts{0}, g_steps{0};
uint64_t g_swap = 0, g_since = ~0ull;
float f32at(uint32_t a) {
    const uint32_t v = ld32(a);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
void jump_start(Cpu* c) {
    g_obj = c->r[3];
    g_starts++;
    f_028867B4(c);
}
void jump_step(Cpu* c) {
    g_obj = c->r[3];
    g_steps++;
    f_028867D0(c);
}
}  // namespace

bool jprobe_on() {
    static const bool on = [] {
        const char* e = getenv("YEXP_JUMP_PROBE");
        return e && *e == '1';
    }();
    return on;
}

// GX2SwapScanBuffers, the game's thread (yexp_level30_switch.cpp)
void jprobe_on_swap() {
    if (!jprobe_on()) return;
    static bool installed = [] {
        dispatch::set(0x028867B4, jump_start);
        dispatch::set(0x028867D0, jump_step);
        const bool ok = dispatch::lookup(0x028867B4) == jump_start && dispatch::lookup(0x028867D0) == jump_step;
        LOG("[jprobe] %s: jump start 028867B4, jump step 028867D0", ok ? "installed" : "NOT installed (table sealed)");
        return ok;
    }();
    (void)installed;
    g_swap++;
    static uint64_t starts = 0;
    const uint32_t o = g_obj.load();
    if (!o) return;
    if (const uint64_t s = g_starts.load(); s != starts) {
        starts = s;
        g_since = g_swap;
        // the jump's parameters (param file, .data): GRAVITY, FALL_SPEED, JUMP_TOP_GRAVFALL_START/END,
        // JUMP_TOP_GRAVRATE_START/ADD/MAX, JUMP_DOWN_GRAVRATE_ADD/MAX, JUMP_UP_GRAVRATE_START/ADD/MAX
        LOG("[jprobe] start n=%llu s=%llu obj=%08X mode=%u step=%.3f GRAV=%.4f FALL=%.4f TGF_S=%.4f TGF_E=%.4f TGR=%.4f/%.4f/%.4f "
            "DGR=%.4f/%.4f UGR=%.4f/%.4f/%.4f SMALL=%.4f SMALL_CNT=%u",
            (unsigned long long)s, (unsigned long long)g_swap, o, ld32(0x102C2074), f32at(0x102C2080), f32at(0x102B7050),
            f32at(0x102B7054), f32at(0x102B72F4), f32at(0x102B72F8), f32at(0x102B72FC), f32at(0x102B7300), f32at(0x102B7304),
            f32at(0x102B7308), f32at(0x102B730C), f32at(0x102B7330), f32at(0x102B7334), f32at(0x102B7338), f32at(0x102B7310),
            ld32(0x102B7340));
    }
    if (g_swap - g_since < 150)
        LOG("[jprobe] s=%llu +%llu m=%u v=%.5f %.5f %.5f r=%.5f %.5f st=%llu", (unsigned long long)g_swap,
            (unsigned long long)(g_swap - g_since), ld32(0x102C2074), f32at(o + 4), f32at(o + 8), f32at(o + 0xC), f32at(o + 0x660),
            f32at(o + 0x664), (unsigned long long)g_steps.load());
}
}  // namespace yexp
#endif
