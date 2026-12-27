// nxgate (2026-12-23) NWIIU_NX_LOCK_CENSUS=1: newlib malloc-lock census (nx/lock_census.h).
// Linked as an object into every NRO (nx_nro.cmake) together with -Wl,--wrap=__malloc_lock,--wrap=__malloc_unlock,
// so libc's malloc / free / realloc / memalign reach __wrap___malloc_lock. Census off: one load + branch per call.
#include <switch.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "nx/alloc_census_hooks.h"
#include "nx/lock_census.h"
#include "runtime/fast_tls.h"
#include "runtime/gate_cost.h"
#include "runtime/render_arena.h"
#include "runtime/thr_census.h"

struct _reent;
extern "C" {
void __real___malloc_lock(struct _reent*);
void __real___malloc_unlock(struct _reent*);
void __wrap___malloc_lock(struct _reent* r);
void __wrap___malloc_unlock(struct _reent* r);
extern char __start__;
}

namespace lc = nwii::nx::lockcensus;
namespace acensus = nwii::nx::acensus;

namespace {
std::atomic<bool> g_on{false};
std::array<lc::RoleCounters, lc::kRoles> g_roles;
lc::CallerTable<1024> g_callers;
thread_local uint8_t t_role = lc::kOther;
thread_local uint32_t t_depth = 0;  // recursive lock: count / time only the outermost acquisition
// nxmainrt NWIIU_NX_FAST_TLS=1: "is this the render thread" as a compare with the render thread's key
// (runtime/fast_tls.h thread_key: its kernel TLS region, one mrs) instead of reading t_role (a __aarch64_read_tp call
// in every operator new and newlib malloc lock while the RENDER_ARENA counters are on). 0 = no render thread yet.
std::atomic<bool> g_fast_role{false};
std::atomic<uintptr_t> g_render_key{0};
inline bool is_render() {
    if (g_fast_role.load(std::memory_order_relaxed))
        return g_render_key.load(std::memory_order_relaxed) == nwii::runtime::fasttls::thread_key();
    return t_role == lc::kRender;
}
// nxdrawalloc NWIIU_NX_RENDER_ARENA=1: render-thread malloc-lock calls and operator new, cumulative, for the
// renderer's "ralloc:" line (rarena::set_malloc_probe). Census or not; single writer (the render thread), so a
// relaxed load + store, no RMW.
std::atomic<bool> g_count_on{false};
std::atomic<uint64_t> g_render_locks{0}, g_render_news{0};
inline void bump(std::atomic<uint64_t>& c) {
    c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}
bool render_probe(uint64_t& locks, uint64_t& news) {
    locks = g_render_locks.load(std::memory_order_relaxed);
    news = g_render_news.load(std::memory_order_relaxed);
    return true;
}

// The module's load address (same as nx_watchdog module_base): __start__ is an absolute 0 symbol in the
// devkitA64 link, so caller - &__start__ was the raw runtime address (hw/Ryujinx bases differ). caller - base =
// the .elf address for addr2line / nxsym.
uintptr_t module_base() {
    MemoryInfo mi{};
    u32 pi = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, reinterpret_cast<u64>(&module_base)))) return mi.addr;
    return reinterpret_cast<uintptr_t>(&__start__);
}

std::string extra_line(uint64_t frames) {
    static const uintptr_t base = module_base();
    return lc::format_line(g_roles, g_callers, frames, base);
}
}  // namespace

#if NWIIU_NX_FASTMALLOC
// nxfastmalloc: which thread holds newlib's (recursive) malloc lock. Written only by the holder, under the lock;
// a thread reads "is it me" (only it ever stores its own id, so a stale value never equals it). armGetTls() is the
// kernel TLS page of the thread: valid on every thread from its first instruction, no C++ TLS needed.
namespace {
std::atomic<void*> g_nl_owner{nullptr};
uint32_t g_nl_depth = 0;
inline void owner_enter() {
    void* me = armGetTls();
    if (g_nl_owner.load(std::memory_order_relaxed) == me) {
        ++g_nl_depth;
    } else {
        g_nl_owner.store(me, std::memory_order_relaxed);
        g_nl_depth = 1;
    }
}
inline void owner_leave() {
    if (--g_nl_depth == 0) g_nl_owner.store(nullptr, std::memory_order_relaxed);
}
}  // namespace
namespace nwii::nx {
bool fastmalloc_in_newlib() { return g_nl_owner.load(std::memory_order_relaxed) == armGetTls(); }
void fastmalloc_note_role(uint8_t role);  // nx_fastmalloc.cpp
}  // namespace nwii::nx
#define NX_OWNER_ENTER() owner_enter()
#define NX_OWNER_LEAVE() owner_leave()
#else
#define NX_OWNER_ENTER() ((void)0)
#define NX_OWNER_LEAVE() ((void)0)
#endif

extern "C" void __wrap___malloc_lock(struct _reent* r) {
    // nxsync28 blk: malloc: only a call that waited (> 2 us); the libnx mutexLock inside is not counted again
    const nwii::runtime::thrcensus::Scope blocked(nwii::runtime::thrcensus::kMalloc, 2000);
    // TLS (t_role) only once a counter is on (both are enabled long after libnx set up TLS).
    if (g_count_on.load(std::memory_order_relaxed) && is_render()) bump(g_render_locks);
    if (!g_on.load(std::memory_order_relaxed) || t_depth++ != 0) {
        __real___malloc_lock(r);
        NX_OWNER_ENTER();
        if (acensus::on()) acensus::lock_acquired();  // nxcensus2: time inside newlib
        return;
    }
    const uint64_t t0 = armGetSystemTick();
    __real___malloc_lock(r);
    NX_OWNER_ENTER();
    const uint64_t dt = armGetSystemTick() - t0;
    if (acensus::on()) acensus::lock_acquired();
    auto& c = g_roles[t_role < lc::kRoles ? t_role : 0];
    c.calls.fetch_add(1, std::memory_order_relaxed);
    if (dt > lc::kContendedTicks) {
        c.contended.fetch_add(1, std::memory_order_relaxed);
        c.contended_ticks.fetch_add(dt, std::memory_order_relaxed);
    }
}

extern "C" void __wrap___malloc_unlock(struct _reent* r) {
    // TLS only once the census is on (it is enabled long after libnx set up TLS; never at boot).
    if (g_on.load(std::memory_order_relaxed) && t_depth != 0) --t_depth;
    if (acensus::on()) acensus::lock_releasing();
    NX_OWNER_LEAVE();
    __real___malloc_unlock(r);
}

namespace nwii::nx {
// role_hook / guest_core_hook (nx_platform.cpp) announce the calling thread's role.
void lockcensus_set_role(uint8_t role) {
    t_role = role;
    if (role == lc::kRender) g_render_key.store(nwii::runtime::fasttls::thread_key(), std::memory_order_relaxed);
    acensus::set_role(role);  // nxcensus2
#if NWIIU_NX_FASTMALLOC
    fastmalloc_note_role(role);  // nxfastmalloc: the fmalloc: line per role (no-op while it is off)
#endif
}
// operator new (nx_platform.cpp): one call per allocation with its caller.
void lockcensus_note_new(uintptr_t caller) {
    if (g_count_on.load(std::memory_order_relaxed) && is_render()) bump(g_render_news);
    if (!g_on.load(std::memory_order_relaxed)) return;
    const uint8_t r = t_role < lc::kRoles ? t_role : 0;
    g_roles[r].news.fetch_add(1, std::memory_order_relaxed);
    g_callers.add(caller, r);
}
// nxdrawalloc: the render counters behind the renderer's "ralloc:" line (word NWIIU_NX_RENDER_ARENA=1).
bool render_alloc_count_enable() {
    if (!nwii::runtime::rarena::on()) return false;
    g_count_on.store(true, std::memory_order_relaxed);
    nwii::runtime::rarena::set_malloc_probe(&render_probe);
    return true;
}
// nxmainrt: NWIIU_NX_FAST_TLS=1 (default off; read once). Switches the inline TLS paths: nxcnt blocks
// (nx_main count_wraps_enable), the fastmalloc Slot* (nx_fastmalloc.cpp) and the render-role test above.
bool fast_tls_word() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_FAST_TLS");
        return v != nullptr && v[0] == '1' && v[1] == '\0';
    }();
    return on;
}
void fast_tls_role_enable() { g_fast_role.store(true, std::memory_order_relaxed); }
bool lockcensus_enable_from_env() {
    const char* v = std::getenv("NWIIU_NX_LOCK_CENSUS");
    if (v == nullptr || v[0] != '1') return false;
    g_on.store(true, std::memory_order_relaxed);
    nwii::runtime::gatecost::set_extra_hook(&extra_line);
    return true;
}
}  // namespace nwii::nx
