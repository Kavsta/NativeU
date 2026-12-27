// nxcensus2 NWIIU_NX_ALLOC_CENSUS=2 (nxallocgrow: =3 adds live objects per site): NX glue of nx/alloc_census.h. Sizes, sites and frees come from the top-level
// malloc / free wraps (nx_count_wrap.cpp: every C and C++ allocation, whatever allocator is behind them); the time
// inside newlib from the __malloc_lock wrapper (nx_malloc_wrap.cpp). The line is printed by the renderer.
#include <switch.h>

#include <cstdlib>
#include <new>
#include <string>

#include "nx/alloc_census.h"
#include "nx/alloc_census_hooks.h"
#include "runtime/alloc_line_hook.h"

extern "C" char __start__;

namespace ac = nwii::nx::acensus;

namespace {
ac::Census* g_census = nullptr;  // set before g_on (release)
uintptr_t g_base = 0, g_new_lo = 0;
constexpr uintptr_t kNewBytes = 0x200;  // operator new's code: a site inside it means "look one frame up"
thread_local uint8_t t_role = 0;
thread_local uint8_t t_req = ac::kReqNone;
thread_local uint32_t t_depth = 0;
thread_local uint64_t t_since = 0;

std::string line(uint64_t swap) { return g_census->format_lines(swap); }
}  // namespace

namespace nwii::nx::acensus {
void set_role(uint8_t role) { t_role = role; }
void begin_request(size_t n) { t_req = req_of(n); }
void end_request() { t_req = kReqNone; }

void note_alloc(const void* p, size_t n, const void* frame) {
    uintptr_t ra[3]{};
    walk_frames(reinterpret_cast<uintptr_t>(frame), reinterpret_cast<uintptr_t>(__builtin_frame_address(0)), ra, 3);
    const unsigned first = ra[0] - g_new_lo < kNewBytes ? 1 : 0;  // skip operator new
    const uintptr_t a = ra[first], b = ra[first + 1];
    g_census->on_alloc(t_role, n, p, a >= g_base ? a - g_base : 0, b >= g_base ? b - g_base : 0);
}
void note_free(const void* p) { g_census->on_free(t_role, p); }

void lock_acquired() {
    if (t_depth++ == 0) t_since = armGetSystemTick();
}
void lock_releasing() {
    if (t_depth == 0 || --t_depth != 0) return;  // 0: switched on while this thread held the lock
    g_census->on_newlib(t_role, t_req, armGetSystemTick() - t_since);
}

bool enable_from_env() {
    const char* w = std::getenv("NWIIU_NX_ALLOC_CENSUS");
    if (!word_on(w)) return false;
    g_live_yield = [] { svcSleepThread(0); };  // nxallocgrow: shard spin yields to a preempted holder
    g_census = new (std::nothrow) Census(live_word(w));  // "3": + live objects per site
    if (g_census == nullptr) return false;
    MemoryInfo mi{};
    u32 pi = 0;
    g_base = R_SUCCEEDED(svcQueryMemory(&mi, &pi, reinterpret_cast<u64>(&enable_from_env)))
                 ? mi.addr
                 : reinterpret_cast<uintptr_t>(&__start__);
    g_new_lo = reinterpret_cast<uintptr_t>(static_cast<void* (*)(std::size_t)>(&::operator new));
    nwii::runtime::alloclines::set_census_line(&line);
    g_on.store(true, std::memory_order_release);
    return true;
}
}  // namespace nwii::nx::acensus
