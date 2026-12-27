// nxfastmalloc (2026-12-24): built only with -DNWIIU_NX_FASTMALLOC=1 (cmake option, default OFF), switched on at
// run time with env NWIIU_NX_FASTMALLOC=1 (default off: every call forwards to newlib, one load + branch).
// The link wraps newlib's _malloc_r / _free_r / _realloc_r / _calloc_r / _memalign_r / _malloc_usable_size_r
// (nx_nro.cmake), so malloc, free, operator new/delete (nx_platform.cpp -> malloc), strdup, stdio buffers ... all
// reach nx/fast_malloc.h's Front. "Inside newlib" = this thread holds newlib's malloc lock (tracked by
// nx_malloc_wrap.cpp's __malloc_lock wrapper, nwii::nx::fastmalloc_in_newlib): newlib's _realloc_r and
// _memalign_r call the wrapped _malloc_r and read the chunk header of what it returns, so those inner calls go to
// newlib. _memalign_r makes that call BEFORE taking the lock, so every __real__memalign_r here is bracketed with
// __malloc_lock / __malloc_unlock (recursive; the reference resolves to the wrapper, which records the owner).
// Because that test needs no "on" state, switching on while another thread is inside newlib is safe.
#include "runtime/thr_census.h"
#include <switch.h>

#include <malloc.h>
#include <reent.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "nx/fast_malloc.h"
#include "nx/lock_census.h"
#include "nx/nx_platform.h"
#include "runtime/alloc_line_hook.h"
#include "runtime/fast_tls.h"

extern "C" {
void* __real__malloc_r(struct _reent*, size_t);
void __real__free_r(struct _reent*, void*);
void* __real__realloc_r(struct _reent*, void*, size_t);
void* __real__memalign_r(struct _reent*, size_t, size_t);
size_t __real__malloc_usable_size_r(struct _reent*, void*);
void* __wrap__malloc_r(struct _reent*, size_t);
void __wrap__free_r(struct _reent*, void*);
void* __wrap__realloc_r(struct _reent*, void*, size_t);
void* __wrap__calloc_r(struct _reent*, size_t, size_t);
void* __wrap__memalign_r(struct _reent*, size_t, size_t);
size_t __wrap__malloc_usable_size_r(struct _reent*, void*);
void __malloc_lock(struct _reent*);  // -> __wrap___malloc_lock (nx_malloc_wrap.cpp): owner tracking
void __malloc_unlock(struct _reent*);
}

namespace nwii::nx {
bool fastmalloc_in_newlib();  // nx_malloc_wrap.cpp
bool fast_tls_word();         // nx_malloc_wrap.cpp: NWIIU_NX_FAST_TLS=1
}

namespace fm = nwii::nx::fastmalloc;

namespace {
struct NxLock {
    Mutex m = 0;
    void lock() {
        const nwii::runtime::thrcensus::Scope blocked(nwii::runtime::thrcensus::kMalloc, 2000);  // nxsync28
        mutexLock(&m);
    }
    void unlock() { mutexUnlock(&m); }
    bool try_lock() { return mutexTryLock(&m); }
};
struct NxBackend {
    void* chunk_alloc(size_t bytes, size_t align) {
        __malloc_lock(_REENT);  // _memalign_r's inner _malloc_r runs before it locks: make it newlib's
        void* p = __real__memalign_r(_REENT, align, bytes);
        __malloc_unlock(_REENT);
        return p;
    }
    void chunk_free(void* p) { __real__free_r(_REENT, p); }
    void* meta_alloc(size_t bytes) {
        void* p = __real__malloc_r(_REENT, bytes);
        if (p != nullptr) std::memset(p, 0, bytes);
        return p;
    }
};
s32 g_tls_slot = -1;  // libnx TLS slot whose destructor flushes the thread's cache
// nxmainrt NWIIU_NX_FAST_TLS=1 (default off): the same libnx slot read inline (runtime/fast_tls.h: mrs + load) as
// the thread's Slot*, instead of Front's C++ thread_local (a __aarch64_read_tp call per malloc / free / memalign).
bool g_fast_slot = false;
struct NxReal {
    static void* malloc(size_t n) { return __real__malloc_r(_REENT, n); }
    static void free(void* p) { __real__free_r(_REENT, p); }
    static void* realloc(void* p, size_t n) { return __real__realloc_r(_REENT, p, n); }
    static void* memalign(size_t a, size_t n) { return __real__memalign_r(_REENT, a, n); }
    static size_t usable(void* p) { return __real__malloc_usable_size_r(_REENT, p); }
    static bool in_real() { return nwii::nx::fastmalloc_in_newlib(); }
    static void enter_real() { __malloc_lock(_REENT); }
    static void leave_real() { __malloc_unlock(_REENT); }
    static void slot_claimed(fm::Slot* s) {
        if (g_tls_slot >= 0) threadTlsSet(g_tls_slot, s);
    }
    static bool cached_on() { return g_fast_slot; }
    static fm::Slot* cached_slot() {
        return g_fast_slot ? static_cast<fm::Slot*>(nwii::runtime::fasttls::get(g_tls_slot)) : nullptr;
    }
    static void set_cached_slot(fm::Slot* s) {
        if (g_fast_slot) threadTlsSet(g_tls_slot, s);
    }
    static uintptr_t thread_key() { return nwii::runtime::fasttls::thread_key(); }
};
// The Switch app address space is 39-bit: 2^40 covers it (256 radix entries).
using NxHeap = fm::Heap<NxBackend, NxLock, 40>;
using NxFront = fm::Front<NxHeap, NxReal>;
constinit NxFront g_front;  // constant-initialised: usable by the wrappers before any constructor ran

void tls_dtor(void* s) {
    if (s != nullptr) g_front.thread_exit(static_cast<fm::Slot*>(s));
}

fm::LineState g_line;
size_t g_big_mb = 0;  // nxbigcache: 0 = big cache off
uint64_t g_fia_min_kb = ~uint64_t{0};
std::string line(uint64_t swap) {
    std::string s = g_front.format_line(swap, g_line, &nwii::nx::lockcensus::role_name, nwii::nx::lockcensus::kRoles);
    // nxbigcache: memory headroom. newlib free_in_arena (fordblks) and its minimum since boot; cached blocks
    // (cache_kb + central_kb + bigc kb) are "in use" for newlib, so real headroom = fia + those.
    // nxfmcover: from the last heap_info() walk (guest beat, NWIIU_RCPU_MALLINFO_S period), never a walk here: this
    // runs on the render thread and a walk holds newlib's lock for the whole heap (b28b.elf: line() was the only
    // per-frame-path mallinfo caller).
    const uint64_t fia = nwii::nx::heap_info_cached().fordblks >> 10;
    if (fia < g_fia_min_kb) g_fia_min_kb = fia;
    if (!s.empty() && s.back() == '\n') s.pop_back();
    s += " fia_kb=" + std::to_string(fia) + " fia_min_kb=" + std::to_string(g_fia_min_kb) + "\n";
    return s;
}
}  // namespace

extern "C" void* __wrap__malloc_r(struct _reent*, size_t n) { return g_front.malloc(n); }
extern "C" void __wrap__free_r(struct _reent*, void* p) { g_front.free(p); }
extern "C" void* __wrap__realloc_r(struct _reent*, void* p, size_t n) { return g_front.realloc(p, n); }
extern "C" void* __wrap__calloc_r(struct _reent*, size_t a, size_t b) { return g_front.calloc(a, b); }
extern "C" void* __wrap__memalign_r(struct _reent*, size_t a, size_t n) { return g_front.memalign(a, n); }
extern "C" size_t __wrap__malloc_usable_size_r(struct _reent*, void* p) { return g_front.usable(p); }

namespace nwii::nx {
// lockcensus_set_role (nx_malloc_wrap.cpp) forwards the thread's role for the fmalloc: line.
void fastmalloc_note_role(uint8_t role) { g_front.set_role(role); }
// install_thread_roles (nx_platform.cpp): env NWIIU_NX_FASTMALLOC=1 switches it on. Returns true when on.
bool fastmalloc_enable_from_env() {
    const char* v = std::getenv("NWIIU_NX_FASTMALLOC");
    if (v == nullptr || v[0] != '1') return false;
    g_tls_slot = threadTlsAlloc(&tls_dtor);  // < 0: no destructor -> an ended thread's cache (<= ~0.9 MiB) stays
    // nxmainrt: the slot doubles as the inline-read Slot* once its layout is proven on this thread (still empty here:
    // no thread claimed a slot before enable()).
    if (g_tls_slot >= 0 && nwii::nx::fast_tls_word() && nwii::runtime::fasttls::self_check(g_tls_slot)) g_fast_slot = true;
    if (nwii::nx::fast_tls_word())
        log("nxfasttls: fastmalloc slot %d %s", static_cast<int>(g_tls_slot),
            g_fast_slot ? "read inline (no read_tp per malloc/free)" : "REFUSED (no slot or layout check failed): thread_local path");
    nwii::runtime::alloclines::set_line(&line);
    g_front.enable(true);
    // nxbigcache: env NWIIU_NX_FASTMALLOC_BIG=1 caches 4 KiB-1 MiB blocks; NWIIU_NX_FASTMALLOC_BIG_MB bound (24).
    if (const char* b = std::getenv("NWIIU_NX_FASTMALLOC_BIG"); b != nullptr && b[0] == '1') {
        long mb = 24;
        if (const char* m = std::getenv("NWIIU_NX_FASTMALLOC_BIG_MB"); m != nullptr && m[0] != 0) mb = std::atol(m);
        if (mb < 1) mb = 1;
        if (mb > 256) mb = 256;
        g_big_mb = static_cast<size_t>(mb);
        g_front.enable_big(true, g_big_mb << 20);
    }
    return true;
}
// nxbigcache: the bound in MiB (0 = off), for the boot line.
int fastmalloc_big_mb() { return static_cast<int>(g_big_mb); }
// nxbigcache: memory pressure hook: the calling thread's big cache + every central big block back to newlib.
uint64_t fastmalloc_trim() { return g_front.relieve(); }
int fastmalloc_tls_slot() { return g_tls_slot; }
}  // namespace nwii::nx
