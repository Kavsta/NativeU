// nxgate (2026-12-23) NWIIU_NX_LOCK_CENSUS=1: newlib malloc-lock census (nx/lock_census.h).
// Linked as an object into every NRO (nx_nro.cmake) together with -Wl,--wrap=__malloc_lock,--wrap=__malloc_unlock,
// so libc's malloc / free / realloc / memalign reach __wrap___malloc_lock. Census off: one load + branch per call.
#include <switch.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "nx/lock_census.h"
#include "runtime/gate_cost.h"

struct _reent;
extern "C" {
void __real___malloc_lock(struct _reent*);
void __real___malloc_unlock(struct _reent*);
void __wrap___malloc_lock(struct _reent* r);
void __wrap___malloc_unlock(struct _reent* r);
extern char __start__;
}

namespace lc = nwii::nx::lockcensus;

namespace {
std::atomic<bool> g_on{false};
std::array<lc::RoleCounters, lc::kRoles> g_roles;
lc::CallerTable<1024> g_callers;
thread_local uint8_t t_role = lc::kOther;
thread_local uint32_t t_depth = 0;  // recursive lock: count / time only the outermost acquisition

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

extern "C" void __wrap___malloc_lock(struct _reent* r) {
    if (!g_on.load(std::memory_order_relaxed) || t_depth++ != 0) {
        __real___malloc_lock(r);
        return;
    }
    const uint64_t t0 = armGetSystemTick();
    __real___malloc_lock(r);
    const uint64_t dt = armGetSystemTick() - t0;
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
    __real___malloc_unlock(r);
}

namespace nwii::nx {
// role_hook / guest_core_hook (nx_platform.cpp) announce the calling thread's role.
void lockcensus_set_role(uint8_t role) { t_role = role; }
// operator new (nx_platform.cpp): one call per allocation with its caller.
void lockcensus_note_new(uintptr_t caller) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const uint8_t r = t_role < lc::kRoles ? t_role : 0;
    g_roles[r].news.fetch_add(1, std::memory_order_relaxed);
    g_callers.add(caller, r);
}
bool lockcensus_enable_from_env() {
    const char* v = std::getenv("NWIIU_NX_LOCK_CENSUS");
    if (v == nullptr || v[0] != '1') return false;
    g_on.store(true, std::memory_order_relaxed);
    nwii::runtime::gatecost::set_extra_hook(&extra_line);
    return true;
}
}  // namespace nwii::nx
