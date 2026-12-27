// nxcnt (nxm13): host kernel and malloc calls, counted through linker wraps (nx_nro.cmake; linked as an object).
// Counts only, no timers, nothing changes behaviour. Off until count_wraps_enable(): libnx takes mutexes and
// allocates before thread-local storage is set up.
#include <switch.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "nx/alloc_census_hooks.h"
#include "runtime/nx_count.h"
#include "runtime/thr_census.h"
#include "runtime/wait_sites.h"  // yoshiwaits NWIIU_NX_WAIT_SITES

namespace cnt = nwii::runtime::cnt;
namespace ws = nwii::runtime::waitsite;
namespace ac = nwii::nx::acensus;  // nxcensus2: sizes, sites, cross-role frees

namespace {
std::atomic<bool> g_on{false};
inline void count(cnt::Id id, uint64_t n = 1) {
    if (g_on.load(std::memory_order_relaxed)) cnt::add(id, n);
}
// yoshiwaits: wall ns of a wrapped kernel wait and the caller one frame up (hint; 0 when the saved frame pointer
// is not inside this thread's stack). This file is built with -fno-omit-frame-pointer (nx_nro.cmake), so the
// wrapper's frame record holds the caller's x29; callers without frame records give an ancestor or 0.
inline uint64_t ws_ns(uint64_t t0) { return armTicksToNs(armGetSystemTick() - t0); }
__attribute__((always_inline)) inline uintptr_t ws_up(const void* own_fp) {
    const Thread* t = threadGetSelf();
    if (t == nullptr || t->stack_mirror == nullptr || own_fp == nullptr) return 0;
    const auto lo = reinterpret_cast<uintptr_t>(t->stack_mirror), hi = lo + t->stack_sz;
    const uintptr_t cfp = static_cast<const uintptr_t*>(own_fp)[0];
    if ((cfp & 15u) != 0 || cfp < lo || cfp + 16 > hi) return 0;
    return reinterpret_cast<const uintptr_t*>(cfp)[1];
}
inline uint8_t ws_role() { return nwii::runtime::thrcensus::t_role; }
}  // namespace

namespace nwii::nx {
void count_wraps_enable() { g_on.store(true, std::memory_order_relaxed); }
}  // namespace nwii::nx

extern "C" {
void __real_svcSleepThread(s64 nano);
void __real_svcSignalProcessWideKey(u32* key, s32 num);
Result __real_condvarWaitTimeout(CondVar* c, Mutex* m, u64 timeout);
void __real_mutexLock(Mutex* m);
void __real_mutexUnlock(Mutex* m);
Result __real_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem, size_t stack_sz, int prio, int cpuid);
__attribute__((noreturn)) void __real_svcExitThread(void);
Result __real_svcWaitSynchronization(s32* index, const Handle* handles, s32 handleCount, u64 timeout);
void* __real_malloc(size_t n);
void __real_free(void* p);
void* __real_calloc(size_t a, size_t b);
void* __real_realloc(void* p, size_t n);
void* __real_memalign(size_t align, size_t n);

void __wrap_svcSleepThread(s64 nano) {
    count(cnt::k_sleep_calls);
    if (nano > 0) count(cnt::k_sleep_ns, static_cast<uint64_t>(nano));
    if (nano <= 0 || !ws::on()) {  // yields (0 / -1 / -2) are not waits
        __real_svcSleepThread(nano);
        return;
    }
    const uint64_t t0 = armGetSystemTick();
    __real_svcSleepThread(nano);
    ws::note(ws::kSleep, ws_role(), ws_ns(t0), reinterpret_cast<uintptr_t>(__builtin_return_address(0)),
             ws_up(__builtin_frame_address(0)));
}
// Behind the inline condvarWake*. The kernel keeps the key non-zero while a thread waits on it.
void __wrap_svcSignalProcessWideKey(u32* key, s32 num) {
    const bool waiter = __atomic_load_n(key, __ATOMIC_RELAXED) != 0;
    count(waiter ? cnt::k_cv_signal_waiter : cnt::k_cv_signal_none);
    if (waiter) ws::note_signal(ws_role(), key);  // yoshiwaits: who woke whom (by condvar address)
    __real_svcSignalProcessWideKey(key, num);
}
Result __wrap_condvarWaitTimeout(CondVar* c, Mutex* m, u64 timeout) {
    count(cnt::k_cv_wait);
    if (!ws::on()) return __real_condvarWaitTimeout(c, m, timeout);
    const uint64_t t0 = armGetSystemTick();
    const Result rc = __real_condvarWaitTimeout(c, m, timeout);
    const uint8_t role = ws_role();
    // ns includes re-taking m after the wake (libnx does that inside the call), as the sampler sees it
    ws::note(ws::kCv, role, ws_ns(t0), reinterpret_cast<uintptr_t>(__builtin_return_address(0)),
             ws_up(__builtin_frame_address(0)));
    ws::note_woken(role, c, R_VALUE(rc) == KERNELRESULT(TimedOut));
    return rc;
}
void __wrap_mutexLock(Mutex* m) {
    const bool counting = g_on.load(std::memory_order_relaxed);
    const bool sites = ws::on();  // yoshiwaits: set long after TLS is up, like block_on
    if (!counting && !sites && !nwii::runtime::thrcensus::block_on()) {  // block_on: set long after TLS is up
        __real_mutexLock(m);
        return;
    }
    if (counting) cnt::add(cnt::k_mtx_lock);
    if (mutexTryLock(m)) return;
    if (counting) cnt::add(cnt::k_mtx_contended);
    const uint64_t t0 = sites ? armGetSystemTick() : 0;
    {
        const nwii::runtime::thrcensus::Scope blocked(nwii::runtime::thrcensus::kOther);  // nxsync28 (not under malloc/gate)
        __real_mutexLock(m);
    }
    if (sites) {
        const uint8_t role = ws_role();
        ws::note(ws::kMutex, role, ws_ns(t0), reinterpret_cast<uintptr_t>(__builtin_return_address(0)),
                 ws_up(__builtin_frame_address(0)));
        ws::note_woken(role, m, false);
    }
}
// yoshiwaits: an unlock that hands the mutex to a waiter (libnx HANDLE_WAIT_MASK set) = a wake for the matrix.
void __wrap_mutexUnlock(Mutex* m) {
    if (ws::on() && (__atomic_load_n(m, __ATOMIC_RELAXED) & 0x40000000u) != 0) ws::note_signal(ws_role(), m);
    __real_mutexUnlock(m);
}
Result __wrap_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem, size_t stack_sz, int prio,
                           int cpuid) {
    count(cnt::k_thread_create);
    return __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
}
__attribute__((noreturn)) void __wrap_svcExitThread(void) {
    count(cnt::k_thread_exit);
    __real_svcExitThread();
}
Result __wrap_svcWaitSynchronization(s32* index, const Handle* handles, s32 handleCount, u64 timeout) {
    count(cnt::k_waitsync);
    if (!ws::on() || timeout == 0) return __real_svcWaitSynchronization(index, handles, handleCount, timeout);
    const uint64_t t0 = armGetSystemTick();
    const Result rc = __real_svcWaitSynchronization(index, handles, handleCount, timeout);
    ws::note(ws::kSync, ws_role(), ws_ns(t0), reinterpret_cast<uintptr_t>(__builtin_return_address(0)),
             ws_up(__builtin_frame_address(0)));
    return rc;
}

void* __wrap_malloc(size_t n) {
    count(cnt::k_malloc_n);
    count(cnt::k_malloc_b, n);
    if (!ac::on()) return __real_malloc(n);
    ac::begin_request(n);
    void* p = __real_malloc(n);
    ac::end_request();
    ac::note_alloc(p, n, __builtin_frame_address(0));
    return p;
}
void __wrap_free(void* p) {
    if (p != nullptr) count(cnt::k_free_n);
    if (ac::on()) ac::note_free(p);
    __real_free(p);
}
void* __wrap_calloc(size_t a, size_t b) {
    count(cnt::k_malloc_n);
    count(cnt::k_malloc_b, a * b);
    if (!ac::on()) return __real_calloc(a, b);
    ac::begin_request(a * b);
    void* p = __real_calloc(a, b);
    ac::end_request();
    ac::note_alloc(p, a * b, __builtin_frame_address(0));
    return p;
}
void* __wrap_realloc(void* p, size_t n) {
    count(cnt::k_malloc_n);
    count(cnt::k_malloc_b, n);
    if (!ac::on()) return __real_realloc(p, n);
    ac::note_free(p);  // before the real call: afterwards another thread may own the old address
    ac::begin_request(n);
    void* q = __real_realloc(p, n);
    ac::end_request();
    ac::note_alloc(q, n, __builtin_frame_address(0));
    return q;
}
void* __wrap_memalign(size_t align, size_t n) {
    count(cnt::k_malloc_n);
    count(cnt::k_malloc_b, n);
    if (!ac::on()) return __real_memalign(align, n);
    ac::begin_request(n);
    void* p = __real_memalign(align, n);
    ac::end_request();
    ac::note_alloc(p, n, __builtin_frame_address(0));
    return p;
}
}
