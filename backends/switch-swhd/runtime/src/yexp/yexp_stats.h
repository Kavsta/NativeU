// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// yexp stats (swhd-yoshi-exp): the counters that make the fork's numbers comparable with the
// NativeU Yoshi table (per thread role CPU and blocked time, main-thread import / guest split, waits by
// reason, display lists, render thread ops, frame time percentiles, work done / skipped).
//
// Off by default. YEXP_STATS=<frames> (env.txt word) prints a group of `[yexp] ...` lines (key=value, one
// group every <frames> game swaps) into the runtime's log. YEXP_STATS_IMPORTS=1 additionally times every
// import on the main thread (an extra pair of counter reads per call: a separate mode, report its overhead).
// Compile out completely with -DYEXP_NO_STATS: every YEXP_MARK_* macro then expands to nothing.
//
// The marks in other files are single lines using the macros at the end of this header. A mark costs
// one test of a global flag while the stats are off. Clock: the ARM generic counter (cntvct, 19.2 MHz) on the
// Switch, steady_clock elsewhere. Thread CPU time: svcGetInfo(ThreadTickCount) of the thread's own handle
// on the Switch (also what the runtime's [sched] and render_prof use), CLOCK_THREAD_CPUTIME_ID of the thread
// elsewhere.
#pragma once
#include <cstdint>
#include <string>

#if defined(__SWITCH__) && defined(__aarch64__)
#define YEXP_TICK_ARM 1
#else
#include <chrono>
#endif

namespace yexp {

enum Role : uint8_t { kRoleNone = 0, kRoleMain, kRoleGuest, kRoleRender, kRoleAudio, kRoles };
// why a thread was blocked (main thread only is split by reason)
enum Wait : uint8_t {
    kWDrawDone, kWFlip, kWCopy, kWGpuOther,           // waits for the render thread / GPU (gx2 render_sync)
    kWMutex, kWEvent, kWMsgSend, kWMsgRecv,           // coreinit mutex / event+semaphore+cond / message queues
    kWSleepQ, kWJoin, kWRendezvous, kWSleep,          // sleep queue, thread join, rendezvous, timed sleep (vsync pacing)
    kWQueueFull,                                      // render queue full (the queue is unbounded: always 0)
    kWCore,                                           // taking the emulated core (core_acquire; includes the uncontended path)
    kWOther, kWaits
};
enum ImpCat : uint8_t { kIGx2, kICoreinit, kIFs, kISnd, kIOther, kImpCats };

extern bool g_on;       // YEXP_STATS set
extern uint8_t g_imports;  // YEXP_STATS_IMPORTS: 1 = time every main-thread import by library; 2 = also per import NAME, main and other guest threads
extern thread_local Role t_role;

inline uint64_t tick() {
#ifdef YEXP_TICK_ARM
    uint64_t v;
    asm volatile("mrs %0, cntpct_el0" : "=r"(v));  // (A) cntpct as libnx armGetSystemTick: Ryujinx (AppleHv) traps cntvct_el0
    return v;
#else
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

// ---- registration (each thread registers itself)
void thread_begin(Role role, const char* name);  // first call also reads the env words
void thread_end();
// (swhd-base) the load overlay (yexp_hudload.h): CPU time of each role's threads since the start (only grows), and the
// ticks the registered threads ran on one core. With YEXP_HUD_LOAD the threads register without YEXP_STATS too.
void role_cpu_ns(uint64_t out[kRoles]);
uint64_t own_ticks_on_core(int core);
// called by the game thread at every GX2SwapScanBuffers; prints a group every YEXP_STATS swaps
void on_swap();
// at the exit: print the gap counts of the swaps after the last window (yexp_exit_switch.cpp)
void flush_final();
// render thread, one call per executed non-register op; kind = rprof::Op (draw 1, clear 2, copy 3, scan 4, invalidate 5, flush 6, drawdone 7, swap 8)
void render_op(int kind);
void dlist_call(uint32_t words);
// extern counters: a named monotonically increasing uint64 (plain or std::atomic<uint64_t>), printed per frame as a delta
void register_counter(const char* name, const void* counter);
bool counter_value(const std::string& name, uint64_t& value);  // (goal stops) a registered counter as it stands

// the 5 s render-thread window of gfx/deko/backend.cpp frame_stats (its own counters), summed until the next group
struct RenderWin {
    uint64_t frames, draws, draw_ns, lookup_ns, vertex_bytes, index_bytes, ubo_bytes, stream_bytes, submits,
        skip_shader, skip_target, skip_other, skip_pad, shader_translations, shader_compiled, lookups;
};
void render_window(const RenderWin& w);

// ---- RAII marks (inline hot paths)
// one slot per import (static in the HLE function, constant-initialised: no guard, no lookup on the call path)
struct ImpSlot { uint32_t idx; };  // 0 = not registered yet
enum CntId : uint8_t { kCntCoreAcquire, kCntCoreQueued, kCntRListCalls, kCntRListWords, kCnts };
void count(CntId c, uint64_t v = 1);
void imp_register(ImpSlot* s, const char* lib, const char* name);
void import_done(uint8_t mode, uint8_t cat, ImpSlot* slot, uint64_t t0);
void rlist_end(uint64_t t0, uint32_t words);
void wait_end(uint8_t why, uint64_t t0);
// threads.cpp WaitKind -> Wait (W_NONE, MUTEX, EVENT, MSG_SEND, MSG_RECV, SLEEPQ, JOIN, RDV, SLEEP, SERVICE, ENTRY)
constexpr uint8_t wait_of_kind(uint8_t k) {
    return k == 1 ? kWMutex : k == 2 ? kWEvent : k == 3 ? kWMsgSend : k == 4 ? kWMsgRecv : k == 5 ? kWSleepQ : k == 6 ? kWJoin
         : k == 7 ? kWRendezvous : k == 8 ? kWSleep : kWOther;
}
struct ImportMark {
    uint64_t t0 = 0;
    ImpSlot* slot = nullptr;
    uint8_t cat = 0, mode = 0;  // 0 off, 1 main by library, 2 main + name, 3 other guest thread + name
    ImportMark(uint8_t c, ImpSlot* sl, const char* lib, const char* name) {
        if (g_imports) {
            const Role r = t_role;
            mode = r == kRoleMain ? (g_imports >= 2 ? 2 : 1) : (g_imports >= 2 && r == kRoleGuest) ? 3 : 0;
            if (mode) {
                cat = c;
                slot = sl;
                if (mode >= 2 && !sl->idx) imp_register(sl, lib, name);
                t0 = tick();
            }
        }
    }
    ~ImportMark() { if (mode) import_done(mode, cat, slot, t0); }
    ImportMark(const ImportMark&) = delete;
    ImportMark& operator=(const ImportMark&) = delete;
};
struct RListMark {  // render thread: execution of one display-list call
    uint64_t t0 = 0;
    uint32_t words;
    bool on;
    explicit RListMark(uint32_t w) : words(w), on(g_on) { if (on) t0 = tick(); }
    ~RListMark() { if (on) rlist_end(t0, words); }
};
// import category from its library and name, evaluated at compile time (the lib / name are string literals)
constexpr bool starts_with(const char* s, const char* p) {
    while (*p) { if (*s++ != *p++) return false; }
    return true;
}
constexpr uint8_t cat_of(const char* lib, const char* name) {
    return starts_with(lib, "gx2") ? kIGx2
         : starts_with(lib, "coreinit") ? (starts_with(name, "FS") ? kIFs : kICoreinit)
         : (starts_with(lib, "snd") || starts_with(name, "AX")) ? kISnd : kIOther;
}
struct WaitMark {
    uint64_t t0 = 0;
    uint8_t why;
    bool on;
    explicit WaitMark(uint8_t w) : why(w), on(g_on && t_role == kRoleMain) { if (on) t0 = tick(); }
    ~WaitMark() { if (on) wait_end(why, t0); }
    WaitMark(const WaitMark&) = delete;
    WaitMark& operator=(const WaitMark&) = delete;
};

}  // namespace yexp

#ifdef YEXP_NO_STATS
#define YEXP_MARK_THREAD(role, name)
#define YEXP_MARK_THREAD_END()
#define YEXP_MARK_SWAP()
#define YEXP_MARK_RENDER_OP(kind)
#define YEXP_MARK_DLIST(words)
#define YEXP_MARK_IMPORT(lib, name)
#define YEXP_MARK_COUNT(c)
#define YEXP_MARK_RLIST(words)
#define YEXP_MARK_WAIT(why)
#define YEXP_MARK_EXTERN(name, ptr)
#define YEXP_MARK_RENDER_WINDOW(...)
#else
#define YEXP_CAT2_(a, b) a##b
#define YEXP_CAT_(a, b) YEXP_CAT2_(a, b)
#define YEXP_MARK_THREAD(role, name) yexp::thread_begin(role, name)
#define YEXP_MARK_THREAD_END() yexp::thread_end()
#define YEXP_MARK_SWAP() do { if (yexp::g_on) yexp::on_swap(); } while (0)
#define YEXP_MARK_RENDER_OP(kind) do { if (yexp::g_on) yexp::render_op(kind); } while (0)
#define YEXP_MARK_DLIST(words) do { if (yexp::g_on) yexp::dlist_call(words); } while (0)
// scope marks: RAII, so they hold for the rest of the enclosing block
#define YEXP_MARK_IMPORT(lib, name) static constexpr uint8_t YEXP_CAT_(yexp_cat_, __LINE__) = yexp::cat_of(#lib, #name); \
    static yexp::ImpSlot YEXP_CAT_(yexp_slot_, __LINE__); \
    yexp::ImportMark YEXP_CAT_(yexp_imp_, __LINE__)(YEXP_CAT_(yexp_cat_, __LINE__), &YEXP_CAT_(yexp_slot_, __LINE__), #lib, #name);
#define YEXP_MARK_COUNT(c) do { if (yexp::g_on) yexp::count(c); } while (0)
#define YEXP_MARK_RLIST(words) yexp::RListMark YEXP_CAT_(yexp_rl_, __LINE__)(words);
#define YEXP_MARK_WAIT(why) yexp::WaitMark YEXP_CAT_(yexp_wait_, __LINE__)(why)
#define YEXP_MARK_EXTERN(name, ptr) yexp::register_counter(name, (const void*)&(ptr))
#define YEXP_MARK_RENDER_WINDOW(...) do { if (yexp::g_on) yexp::render_window(yexp::RenderWin{__VA_ARGS__}); } while (0)
#endif
