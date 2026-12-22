#include "nx/paths.h"
// nxm1: Horizon platform layer: logging, env file, <sys/mman.h> emulation and the guest window.
// See include/sys/mman.h and include/nx/nx_platform.h. Memory recipe (probe: work/nx/probe_mem):
//  * the guest's 4 GiB + 1 MiB arena is a reserved range in the alias region (39-bit address space);
//  * granules of 2 MiB are backed with svcMapPhysicalMemory, on first touch from the libnx exception
//    handler (lazy) or on request (eager); the libnx heap is capped so physical memory stays free for this.
#include "nx/nx_platform.h"
#include "nx/env_defaults.h"
#include "nx/granule_map.h"
#include "nx/usb_log.h"
#include "runtime/thread_role.h"

#include <switch.h>
#include <sys/mman.h>

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#ifndef NWIIU_NX_HEAP_MB
#define NWIIU_NX_HEAP_MB 1024
#endif
// libnx sizes its heap from this before main(); the rest of the process pool backs the guest window.
extern "C" {
size_t __nx_heap_size = size_t{NWIIU_NX_HEAP_MB} << 20;
alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
u32 __nx_exception_ignoredebug = 1;
}

namespace nwii::nx {
namespace {
FILE* g_log = nullptr;
std::mutex g_log_mutex;

constexpr uint64_t kGranule = 0x200000;

struct Window {
    uintptr_t base{};
    uint64_t size{};
    WindowMode mode{WindowMode::none};
    std::unique_ptr<GranuleMap> map;
    VirtmemReservation* reservation{};
    std::atomic<uint64_t> lazy_faults{0};
    std::atomic<uint64_t> commit_failures{0};
    Mutex lock{};  // libnx mutex: safe inside the exception handler (no allocation)
};
Window g_window;

u64 info(u32 id) {
    u64 value = 0;
    return R_SUCCEEDED(svcGetInfo(&value, id, CUR_PROCESS_HANDLE, 0)) ? value : 0;
}

bool map_physical(uintptr_t address, uint64_t size) {
    const Result rc = svcMapPhysicalMemory(reinterpret_cast<void*>(address), size);
    if (R_FAILED(rc)) {
        g_window.commit_failures.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return true;
}

// Commit [offset, offset+size) of the window. Caller holds g_window.lock.
bool commit_locked(uint64_t offset, uint64_t size) {
    return commit_range(*g_window.map, offset, size, [](uint64_t at, uint64_t bytes) {
        return map_physical(g_window.base + at, bytes);
    });
}

void* reserve_window(uint64_t size, WindowMode mode) {
    if (mode == WindowMode::none || g_window.base != 0) return nullptr;
    const uint64_t alias = info(InfoType_AliasRegionAddress);
    const uint64_t alias_size = info(InfoType_AliasRegionSize);
    const uint64_t bytes = (size + kGranule - 1) & ~(kGranule - 1);
    if (alias_size < bytes) {
        log("nx: alias region %lu MiB < window %lu MiB: no window", alias_size >> 20, bytes >> 20);
        return nullptr;
    }
    uintptr_t base = (alias + 0xFFFFFFFFull) & ~0xFFFFFFFFull;  // 4 GiB aligned when it fits
    if (base + bytes > alias + alias_size) base = (alias + kGranule - 1) & ~(kGranule - 1);
    virtmemLock();
    g_window.reservation = virtmemAddReservation(reinterpret_cast<void*>(base), bytes);
    virtmemUnlock();
    if (g_window.reservation == nullptr) {
        log("nx: window reservation failed");
        return nullptr;
    }
    // One test commit: hosts without svcMapPhysicalMemory (no system resource) refuse here.
    if (!map_physical(base, kGranule)) {
        log("nx: svcMapPhysicalMemory refused (system resource %lu KiB): no window",
            info(InfoType_SystemResourceSizeTotal) >> 10);
        virtmemLock();
        virtmemRemoveReservation(g_window.reservation);
        virtmemUnlock();
        g_window.reservation = nullptr;
        return nullptr;
    }
    g_window.base = base;
    g_window.size = bytes;
    g_window.map = std::make_unique<GranuleMap>(bytes, kGranule);
    g_window.map->mark({0, 1});
    g_window.mode = mode;
    log("nx: guest window %p +%lu MiB mode=%s", reinterpret_cast<void*>(base), bytes >> 20,
        mode == WindowMode::lazy ? "lazy" : "eager");
    return reinterpret_cast<void*>(base);
}

void release_window() {
    if (g_window.base == 0) return;
    for (uint64_t g = 0; g < g_window.map->granule_count(); ++g) {
        if (g_window.map->committed(g)) {
            svcUnmapPhysicalMemory(reinterpret_cast<void*>(g_window.base + g * kGranule), kGranule);
        }
    }
    virtmemLock();
    virtmemRemoveReservation(g_window.reservation);
    virtmemUnlock();
    g_window.reservation = nullptr;
    g_window.map.reset();
    g_window.base = 0;
    g_window.size = 0;
    g_window.mode = WindowMode::none;
}
}  // namespace

void log_open(const char* path) {
    std::lock_guard lock(g_log_mutex);
    if (g_log == nullptr) g_log = std::fopen(path, "w");
}

static bool g_echo = false;
static UsbLogQueue* g_usb_queue = nullptr;  // never freed: the writer thread may be blocked in usbCommsWrite at exit

bool log_usb_start() {
    if (g_usb_queue != nullptr) return true;
    if (R_FAILED(usbCommsInitialize())) return false;
    auto* queue = new UsbLogQueue(256 * 1024);
    queue->push("NXUSB1 nxperf log channel; build " __DATE__ " " __TIME__);
    std::thread([queue] {
        nwii::runtime::threadrole::apply(nwii::runtime::threadrole::Role::worker);
        for (;;) {
            const std::string chunk = queue->wait_chunk(4096);
            if (chunk.empty()) break;
            for (size_t off = 0; off < chunk.size();) {
                const size_t n = usbCommsWrite(chunk.data() + off, chunk.size() - off);
                if (n == 0) break;
                off += n;
            }
        }
    }).detach();
    g_usb_queue = queue;
    return true;
}
void log_echo(bool on) { g_echo = on; }

void log_close() {
    std::lock_guard lock(g_log_mutex);
    if (g_log != nullptr) std::fclose(g_log);
    g_log = nullptr;
}

void log(const char* fmt, ...) {
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof buffer, fmt, args);
    va_end(args);
    svcOutputDebugString(buffer, std::strlen(buffer));
    if (g_echo) std::fprintf(stderr, "%s\n", buffer);
    if (g_usb_queue != nullptr) g_usb_queue->push(buffer);
    std::lock_guard lock(g_log_mutex);
    if (g_log != nullptr) {
        std::fprintf(g_log, "%s\n", buffer);
        std::fflush(g_log);
    }
}

int load_env_file(const char* path) {
    FILE* file = std::fopen(path, "r");
    if (file == nullptr) return -1;
    int count = 0;
    char line[1024];
    while (std::fgets(line, sizeof line, file) != nullptr) {
        std::string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
        if (text.empty() || text[0] == '#') continue;
        const auto eq = text.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        setenv(text.substr(0, eq).c_str(), text.substr(eq + 1).c_str(), 1);
        ++count;
    }
    std::fclose(file);
    return count;
}

// nxm2: env.txt must be in the environment before any static constructor reads it: gx2_runtime.cpp applies
// NWIIU_PROFILE (and the title config's [env_profile.*] rows) from a default-priority constructor. libnx mounts
// sdmc in __appInit, before __libc_init_array runs the constructors, so priority 101 (first) can read the card.
namespace {
int g_early_env_lines = -2;
__attribute__((constructor(101))) void nx_early_env() {
    g_early_env_lines = load_env_file(NX_GAME_ROOT "/env.txt");
    // nxm2b: bring-up defaults fill only names env.txt left unset (nx/env_defaults.h)
    apply_env_defaults([](const char* n) { return static_cast<const char*>(std::getenv(n)); },
                       [](const char* n, const char* v) { setenv(n, v, 0); });
}
}  // namespace

int early_env_lines() { return g_early_env_lines; }

WindowMode window_mode_from_env() {
    // eager (default): memory.cpp commits each guest mapping (nwiiu_platform_commit). lazy additionally
    // commits on first touch from the exception handler (hardware; Ryujinx's AppleHv backend aborts the host
    // on guest data aborts instead of delivering them, probe 2026-12-21).
    const char* value = std::getenv("NWIIU_NX_WINDOW");
    if (value == nullptr || std::strcmp(value, "eager") == 0) return WindowMode::eager;
    if (std::strcmp(value, "lazy") == 0) return WindowMode::lazy;
    return WindowMode::none;
}

WindowStats window_stats() {
    WindowStats stats;
    stats.base = g_window.base;
    stats.size = g_window.size;
    stats.mode = g_window.mode;
    stats.committed_bytes = g_window.map ? g_window.map->committed_bytes() : 0;
    stats.lazy_faults = g_window.lazy_faults.load(std::memory_order_relaxed);
    stats.commit_failures = g_window.commit_failures.load(std::memory_order_relaxed);
    return stats;
}

bool window_commit(const void* address, uint64_t size) {
    const auto at = reinterpret_cast<uintptr_t>(address);
    if (g_window.base == 0 || at < g_window.base || at >= g_window.base + g_window.size) return false;
    mutexLock(&g_window.lock);
    const bool ok = commit_locked(at - g_window.base, size);
    mutexUnlock(&g_window.lock);
    return ok;
}

MemoryTotals memory_totals() {
    MemoryTotals totals;
    totals.total = info(InfoType_TotalMemorySize);
    totals.used = info(InfoType_UsedMemorySize);
    totals.heap_region = info(InfoType_HeapRegionSize);
    totals.alias_region = info(InfoType_AliasRegionSize);
    totals.system_resource = info(InfoType_SystemResourceSizeTotal);
    return totals;
}


// ---- nxspeed: thread roles -> cores (svcSetThreadCoreMask). The application owns cores 0-2 (NPDM
// lowest/highest_cpu_id); a libnx thread starts on the default core 0 with an affinity of that core only, so
// without this every pool thread competes with the guest on core 0.
namespace {
nwii::runtime::threadrole::Cores g_cores;
std::atomic<int> g_role_logs[nwii::runtime::threadrole::kRoles];

void role_hook(nwii::runtime::threadrole::Role role) {
    using nwii::runtime::threadrole::Role;
    const int core = g_cores.core[static_cast<size_t>(role)];
    uint32_t mask = 1u << core;
    if (role == Role::worker) {
        // workers may use every application core but the guest's (ideal core = the worker core)
        mask = 0x7u & ~(1u << g_cores.core[static_cast<size_t>(Role::guest)]);
        mask |= 1u << core;
    }
    const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, mask);
    if (g_role_logs[static_cast<size_t>(role)].fetch_add(1) < 2) {
        log("nxspeed: thread role %s -> core %d mask 0x%x rc=0x%x", nwii::runtime::threadrole::name(role), core,
            mask, rc);
    }
}
}  // namespace

bool install_thread_roles() {
    const char* v = std::getenv("NWIIU_NX_CORES");
    if (!nwii::runtime::threadrole::parse_cores(v, 2, g_cores)) {
        log("nxspeed: NWIIU_NX_CORES=%s: no thread pinning (every thread on the default core)", v ? v : "");
        return false;
    }
    nwii::runtime::threadrole::set_hook(&role_hook);
    log("nxspeed: thread roles guest=%d render=%d worker=%d", g_cores.core[0], g_cores.core[1], g_cores.core[2]);
    return true;
}
}  // namespace nwii::nx

using namespace nwii::nx;

// ---- lazy commit: data aborts inside the window commit their granule and retry ----
extern "C" void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    const uintptr_t far = ctx->far.x;
    if (g_window.mode == WindowMode::lazy && far >= g_window.base && far < g_window.base + g_window.size) {
        mutexLock(&g_window.lock);
        const uint64_t offset = far - g_window.base;
        const bool ok = g_window.map->committed(g_window.map->granule_of(offset)) ||
                        commit_locked(offset & ~(kGranule - 1), kGranule);
        mutexUnlock(&g_window.lock);
        if (ok) {
            g_window.lazy_faults.fetch_add(1, std::memory_order_relaxed);
            return;  // libnx restores the context: the access is retried
        }
    }
    char text[200];
    std::snprintf(text, sizeof text, "nx: FATAL exception desc=0x%x far=0x%lx pc=0x%lx lr=0x%lx", ctx->error_desc,
                  static_cast<unsigned long>(far), static_cast<unsigned long>(ctx->pc.x),
                  static_cast<unsigned long>(ctx->lr.x));
    svcOutputDebugString(text, std::strlen(text));
    if (g_log != nullptr) {
        std::fprintf(g_log, "%s\n", text);
        std::fflush(g_log);
    }
    svcExitProcess();
}

extern "C" bool nwiiu_platform_commit(void* address, uint64_t size) {
    return nwii::nx::window_commit(address, size);
}

// ---- <sys/mman.h> ----
extern "C" void* mmap(void* addr, size_t length, int prot, int flags, int fd, off_t offset) {
    (void)prot;
    (void)offset;
    if (addr != nullptr || fd != -1 || (flags & MAP_ANON) == 0 || length == 0) {
        errno = ENOTSUP;
        return MAP_FAILED;
    }
    if ((flags & MAP_NORESERVE) != 0 && length >= (size_t{1} << 30)) {
        void* window = reserve_window(length, window_mode_from_env());
        if (window == nullptr) {
            errno = ENOMEM;
            return MAP_FAILED;
        }
        return window;
    }
    const size_t bytes = (length + 0xFFF) & ~size_t{0xFFF};
    void* memory = std::aligned_alloc(0x1000, bytes);
    if (memory == nullptr) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    std::memset(memory, 0, bytes);
    return memory;
}

extern "C" int munmap(void* addr, size_t length) {
    (void)length;
    if (addr == nullptr) return 0;
    if (g_window.base != 0 && reinterpret_cast<uintptr_t>(addr) == g_window.base) {
        release_window();
        return 0;
    }
    std::free(addr);
    return 0;
}

extern "C" int madvise(void*, size_t, int) { return 0; }
extern "C" int mprotect(void*, size_t, int) { return 0; }

// nxm3: a failing allocation is reported with its size (one line, before std::bad_alloc propagates), so a
// bad_alloc in a level load says whether one huge request or the heap running dry caused it.
#include <new>
#include <unwind.h>
#include "nx/alloc_track.h"
namespace nwii::nx { void alloc_track_dump(int); }
extern "C" int main(int, char**);
namespace {
constexpr std::size_t kTrackMin = std::size_t{64} << 10;
Mutex g_track_mu;
bool g_track_on = false;  // NWIIU_NX_ALLOCTRACK=1 (set by nx::alloc_track_enable before the title starts)
nwii::nx::AllocTracker<16384> g_track(kTrackMin);
int g_track_frame = 0;  // NWIIU_NX_ALLOCFRAME=n: attribute to the n-th caller up the stack (0 = operator new's caller)
struct UnwindState { int skip; uintptr_t pc; };
_Unwind_Reason_Code unwind_step(struct _Unwind_Context* c, void* user) {
    auto* st = static_cast<UnwindState*>(user);
    if (st->skip-- > 0) return _URC_NO_REASON;
    st->pc = _Unwind_GetIP(c);
    return _URC_END_OF_STACK;
}
uintptr_t unwind_caller(int frame) {
    UnwindState st{frame, 0};
    _Unwind_Backtrace(unwind_step, &st);
    return st.pc;
}
}  // namespace
void* operator new(std::size_t n) {
    void* p = std::malloc(n ? n : 1);
    if (p == nullptr) {
        nwii::nx::log("nxm3: operator new(%llu bytes) failed", static_cast<unsigned long long>(n));
        static bool dumped = false;
        if (!dumped) {
            dumped = true;
            nwii::nx::alloc_track_dump(12);
        }
        throw std::bad_alloc();
    }
    if (g_track_on && n >= kTrackMin) {
        mutexLock(&g_track_mu);
        g_track.record(p, n, g_track_frame == 0 ? reinterpret_cast<uintptr_t>(__builtin_return_address(0)) : unwind_caller(g_track_frame));
        mutexUnlock(&g_track_mu);
    }
    return p;
}
static void tracked_free(void* p) noexcept {
    if (g_track_on && p != nullptr) {
        mutexLock(&g_track_mu);
        g_track.erase(p);
        mutexUnlock(&g_track_mu);
    }
    std::free(p);
}
namespace nwii::nx {
void alloc_track_enable() {
    if (const char* f = std::getenv("NWIIU_NX_ALLOCFRAME")) g_track_frame = std::atoi(f);
    g_track_on = true;
}
extern "C" char __start__;
void alloc_track_dump(int k) {
    if (!g_track_on) return;
    AllocSite top[16];
    mutexLock(&g_track_mu);
    const size_t n = g_track.top(top, size_t(k > 16 ? 16 : k));
    const unsigned long long live = g_track.live_bytes() >> 20;
    const size_t cnt = g_track.live();
    mutexUnlock(&g_track_mu);
    log("nxm4: big allocs (>=64 KiB) live=%zu %llu MiB; top call sites (raw addresses; main=0x%llx):", cnt, live,
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&::main)));
    for (size_t i = 0; i < n; ++i)
        log("nxm4:   +0x%llx %llu KiB in %u allocs", static_cast<unsigned long long>(top[i].caller),
            static_cast<unsigned long long>(top[i].bytes >> 10), top[i].count);
}
}  // namespace nwii::nx
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { tracked_free(p); }
void operator delete[](void* p) noexcept { tracked_free(p); }
void operator delete(void* p, std::size_t) noexcept { tracked_free(p); }
void operator delete[](void* p, std::size_t) noexcept { tracked_free(p); }
