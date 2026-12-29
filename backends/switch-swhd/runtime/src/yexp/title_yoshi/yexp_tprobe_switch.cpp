// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp, agent yexptongue) YEXP_TONGUE_PROBE=1 (rig measurement only, default off): Yoshi's tongue, step by step, to
// compare the tongue (and the yarn it pulls) at 60 and at 30 fps. Static reading of pj023.rpx EUR v16: 0x028E003C is the
// tongue object's per-step calc (reached only through the dispatch table, so it can be put in front of the recompiled
// code; 0x028DFB2C, which moves the tip with TNG_SEEK_X/Y_SPD, is a direct bl from it and is not hookable). The object:
// state +0x260 (previous +0x264), per-state step counters +0x268/+0x26C/+0x270 (the state ends when a counter reaches
// one of the TNG_* step counts 0x102B721C..), tip +0x310/+0x314/+0x318, direction +0x31C/+0x320, speeds +0x328..+0x338,
// the 1/60 literal at +0x1F8. Lines:
//   "[tprobe] params ..."  the TNG_* block 0x102B7218..0x102B72C4 as words, at the first calc and whenever it changed
//                          (checked at the first calc after a file open: a level loads its parameter file)
//   "[tprobe] st a->b ..." every state change, with the calc count, the swap, the mode and the step length
//   "[tprobe] k=..."       every calc for 90 calcs after a state change (at most 6000 lines in a run)
#ifdef YEXP_HOME
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../../runtime.h"

extern "C" void f_028E003C(Cpu* c);

namespace yexp {
namespace {
constexpr uint32_t kCalc = 0x028E003C, kModeWord = 0x102C2074, kStepWord = 0x102C2080;
std::atomic<uint64_t> g_swap{0};
uint64_t g_calcs = 0, g_since = ~0ull, g_lines = 0;
uint32_t g_obj = 0, g_last_state = ~0u;
bool g_params_due = true;
float f32at(uint32_t a) {
    const uint32_t v = ld32(a);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
void params() {
    static uint64_t last = 0;
    uint64_t h = 1469598103934665603ull;
    for (uint32_t a = 0x102B7218; a <= 0x102B72C4; a += 4) h = (h ^ ld32(a)) * 1099511628211ull;
    if (h == last) return;  // (unchanged since the last line)
    last = h;
    char buf[1100];
    int n = 0;
    for (uint32_t a = 0x102B7218; a <= 0x102B72C4 && n < int(sizeof buf) - 16; a += 4)
        n += snprintf(buf + n, sizeof buf - n, " %04X=%08X", a & 0xFFFF, ld32(a));
    LOG("[tprobe] params%s", buf);
}
// the game's thread (the tongue's calc runs inside the game step)
void tongue_calc(Cpu* c) {
    const uint32_t o = c->r[3];
    f_028E003C(c);
    ++g_calcs;
    if (g_params_due) {
        g_params_due = false;
        params();
    }
    const uint32_t st = ld32(o + 0x260);
    if (o != g_obj || st != g_last_state) {
        LOG("[tprobe] st %d->%d obj=%08X k=%llu s=%llu mode=%u step=%.3f prev=%d n=%d/%d/%d dt=%.6f", int(g_last_state),
            int(st), o, (unsigned long long)g_calcs, (unsigned long long)g_swap.load(), ld32(kModeWord), f32at(kStepWord),
            int(ld32(o + 0x264)), int(ld32(o + 0x268)), int(ld32(o + 0x26C)), int(ld32(o + 0x270)), f32at(o + 0x1F8));
        g_obj = o;
        g_last_state = st;
        g_since = g_calcs;
    }
    if (g_calcs - g_since < 90 && g_lines < 6000) {
        ++g_lines;
        LOG("[tprobe] k=%llu s=%llu st=%d n=%d/%d/%d tip=%.3f %.3f %.3f dir=%.4f %.4f v=%.4f %.4f %.4f %.4f %.4f max=%.3f",
            (unsigned long long)g_calcs, (unsigned long long)g_swap.load(), int(st), int(ld32(o + 0x268)), int(ld32(o + 0x26C)),
            int(ld32(o + 0x270)), f32at(o + 0x310), f32at(o + 0x314), f32at(o + 0x318), f32at(o + 0x31C), f32at(o + 0x320),
            f32at(o + 0x328), f32at(o + 0x32C), f32at(o + 0x330), f32at(o + 0x334), f32at(o + 0x338), f32at(o + 0x42C));
    }
}
// YEXP_TONGUE_PROBE=2 adds a census: every function of YEXP_TCENSUS_LO..HI (hex, default the whole text 0x02000000..
// 0x03000000) that the dispatch table knows is put behind one counting hook (the hook finds the address in c->pc, which
// an indirect call sets). Once per 30 swaps after the level file opened, "[tcensus] s=<swap> n=<functions that ran>
// +<addr>:<calls>/<last r3> ... -<addr> ..." lists the functions that ran in this window and not in the last (+) and
// the other way (-): what an input starts and stops. Reached by a direct bl: not counted.
struct Counted { uint32_t at; PpcFunc orig; uint32_t calls; uint32_t r3; bool was; };
std::vector<Counted> g_counted;
bool g_level = false;
void counted(Cpu* c) {
    const uint32_t at = c->pc;
    size_t lo = 0, hi = g_counted.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (g_counted[mid].at < at) lo = mid + 1; else hi = mid;
    }
    if (lo < g_counted.size() && g_counted[lo].at == at) {
        Counted& k = g_counted[lo];
        __atomic_fetch_add(&k.calls, 1u, __ATOMIC_RELAXED);
        k.r3 = c->r[3];
        return k.orig(c);
    }
    fatal("[tcensus] hook reached for %08X, not in the list", at);
}
uint32_t env_hex(const char* name, uint32_t dflt) {
    const char* e = getenv(name);
    return e && *e ? uint32_t(strtoul(e, nullptr, 16)) : dflt;
}
void census_install() {
    const uint32_t lo = env_hex("YEXP_TCENSUS_LO", 0x02000000), hi = env_hex("YEXP_TCENSUS_HI", 0x03000000);
    for (uint32_t a = lo & ~3u; a < hi; a += 4) {
        if (a == kCalc) continue;
        if (const PpcFunc f = dispatch::lookup(a)) g_counted.push_back({a, f, 0, 0, false});
    }
    size_t ok = 0;
    for (const Counted& k : g_counted) {
        dispatch::set(k.at, counted);
        ok += dispatch::lookup(k.at) == counted;
    }
    LOG("[tcensus] %zu functions in %08X..%08X counted (%zu hooks in place)", g_counted.size(), lo, hi, ok);
}
void census_window() {
    std::string add, gone;
    int ran = 0;
    for (Counted& k : g_counted) {
        const uint32_t n = __atomic_exchange_n(&k.calls, 0u, __ATOMIC_RELAXED);
        const bool now = n != 0;
        ran += now;
        char b[48];
        if (now && !k.was && add.size() < 1500) snprintf(b, sizeof b, " +%06X:%u/%08X", k.at & 0xFFFFFF, n, k.r3), add += b;
        if (!now && k.was && gone.size() < 600) snprintf(b, sizeof b, " -%06X", k.at & 0xFFFFFF), gone += b;
        k.was = now;
    }
    if (!add.empty() || !gone.empty())
        LOG("[tcensus] s=%llu mode=%u n=%d%s%s", (unsigned long long)g_swap.load(), ld32(kModeWord), ran, add.c_str(), gone.c_str());
}
}  // namespace

bool tprobe_on() {
    static const bool on = [] {
        const char* e = getenv("YEXP_TONGUE_PROBE");
        return e && (!strcmp(e, "1") || !strcmp(e, "2"));
    }();
    return on;
}

// every file the game opens: the next calc logs the parameter block again (a level loads its parameter file)
void tprobe_file_open(const std::string& path) {
    if (!tprobe_on()) return;
    g_params_due = true;
    if (!g_level && path.find("stage/map008") != std::string::npos) g_level = true;
}

// GX2SwapScanBuffers, the game's thread (yexp_level30_switch.cpp)
void tprobe_on_swap() {
    if (!tprobe_on()) return;
    static bool installed = [] {
        dispatch::set(kCalc, tongue_calc);
        const bool ok = dispatch::lookup(kCalc) == tongue_calc;
        LOG("[tprobe] %s: tongue calc 028E003C", ok ? "installed" : "NOT installed (table sealed)");
        return ok;
    }();
    (void)installed;
    static const bool census = [] {
        const char* e = getenv("YEXP_TONGUE_PROBE");
        if (strcmp(e, "2")) return false;
        census_install();
        return true;
    }();
    g_swap++;
    if (census && g_level && g_swap % 30 == 0) census_window();
}
}  // namespace yexp
#endif
