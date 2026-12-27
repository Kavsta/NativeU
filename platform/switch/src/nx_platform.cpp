#include "nx/title_paths.h"
#include "nx/paths.h"
// nxm1: Horizon platform layer: logging, env file, <sys/mman.h> emulation and the guest window.
// See include/sys/mman.h and include/nx/nx_platform.h. Memory recipe (probe: work/nx/probe_mem):
//  * the guest's 4 GiB + 1 MiB arena is a reserved range in the alias region (39-bit address space);
//  * granules of 2 MiB are backed with svcMapPhysicalMemory, on first touch from the libnx exception
//    handler (lazy) or on request (eager); the libnx heap is capped so physical memory stays free for this.
#include "nx/alloc_census_hooks.h"
#include "nx/env_overlay.h"
#include "nx/profile_menu.h"
#include "nx/selfbench.h"
#include "nx/nx_platform.h"
#include "nx/log_policy.h"
#include "nx/boot_log.h"
#include "nx/env_defaults.h"
#include "nx/granule_map.h"
#include "nx/guest_window.h"
#include "runtime/memory_commit.h"
#include "nx/usb_log.h"
#include "nx/thread_plan.h"
#include "nx/core3_words.h"
#include "nx/lock_census.h"
#include "nx/prof_hist.h"
#include "runtime/thread_role.h"
#include "runtime/guest_cores.h"
#include "runtime/guest_cores_policy.h"
#include "runtime/feat_registry.h"

#ifndef NWIIU_NX_TITLE_SLUG
#define NWIIU_NX_TITLE_SLUG "yoshi"
#endif
const char* nwii::nx::title::slug() { return NWIIU_NX_TITLE_SLUG; }  // pmnx: nx/title_paths.h

#include <switch.h>
extern "C" char __start__;  // nxgate census offsets
#include <malloc.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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
// nxfaultheap: 0 (cmake NWIIU_NX_HEAP_MB=all) = libnx takes all free process memory but 2 MiB (hbloader's override
// does the same on hardware); the code-memory window is carved out of the heap, so it gets everything too.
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

void* heap_aligned_alloc(size_t align, size_t bytes) { return std::aligned_alloc(align, bytes); }
using Slab = BackingSlab<void* (*)(size_t, size_t)>;
// nxmem: heap slab size for code-memory backing (NWIIU_NX_WINDOW_SLAB_MB, default 16).
constexpr uint64_t kDefaultSlab = uint64_t{16} << 20;

struct Window {
    uintptr_t base{};
    uint64_t size{};
    WindowMode mode{WindowMode::none};
    std::unique_ptr<GranuleMap> map;
    VirtmemReservation* reservation{};
    std::atomic<uint64_t> lazy_faults{0};
    std::atomic<uint64_t> commit_failures{0};
    Mutex lock{};  // libnx mutex: safe inside the exception handler (no allocation)
    // nxmem: code-memory backend (an NRO without a system resource)
    bool codemem{};
    bool on_touch{};
    bool hybrid{};  // nxfaultheap: NWIIU_NX_WINDOW_COMMIT=hybrid
    Handle proc{INVALID_HANDLE};
    std::unique_ptr<Slab> slab;
    std::vector<CodeMemPiece> pieces;
    Result last_rc{};
    uint64_t granule{kGranule};  // nxwindow: commit granule (codemem: NWIIU_NX_WINDOW_GRANULE_KB; physical: 2 MiB)
};
Window g_window;

u64 info(u32 id) {
    u64 value = 0;
    return R_SUCCEEDED(svcGetInfo(&value, id, CUR_PROCESS_HANDLE, 0)) ? value : 0;
}

bool map_physical(uintptr_t address, uint64_t size) {
    const Result rc = svcMapPhysicalMemory(reinterpret_cast<void*>(address), size);
    if (R_FAILED(rc)) {
        g_window.last_rc = rc;
        g_window.commit_failures.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return true;
}

// nxmem: back [address, address + size) (granule multiples) with zeroed heap memory aliased as code memory, RW.
// nxfaultheap: in as many pieces as the slab hands out (take_some uses a slab's tail before opening a new slab). If a
// later piece fails, the pieces of this call are unmapped again (their heap bytes stay with the slab), so the caller
// sees all or nothing and may retry.
bool map_codemem_piece(uintptr_t address, uint64_t size, uint64_t* got);
bool map_codemem(uintptr_t address, uint64_t size) {
    const size_t first_piece = g_window.pieces.size();
    for (uint64_t done = 0; done < size;) {
        uint64_t got = 0;
        if (!map_codemem_piece(address + done, size - done, &got)) {
            while (g_window.pieces.size() > first_piece) {
                const CodeMemPiece p = g_window.pieces.back();
                svcUnmapProcessCodeMemory(g_window.proc, p.dst, p.src, p.bytes);
                g_window.pieces.pop_back();
            }
            return false;
        }
        done += got;
    }
    return true;
}
bool map_codemem_piece(uintptr_t address, uint64_t size, uint64_t* got) {
    uint8_t* src = g_window.slab->take_some(size, got);
    size = *got;
    if (src == nullptr) {
        g_window.last_rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        g_window.commit_failures.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    std::memset(src, 0, size);  // heap memory may hold old data; guest memory starts as zeros
    Result rc = svcMapProcessCodeMemory(g_window.proc, address, reinterpret_cast<u64>(src), size);
    if (R_SUCCEEDED(rc)) {
        rc = svcSetProcessMemoryPermission(g_window.proc, address, size, Perm_Rw);
        if (R_FAILED(rc)) svcUnmapProcessCodeMemory(g_window.proc, address, reinterpret_cast<u64>(src), size);
    }
    if (R_FAILED(rc)) {
        g_window.slab->give_back(src, size);
        g_window.last_rc = rc;
        // nxwin-s1: a refused commit after the test map (region overlap, kernel limits): one clear line with the
        // region map, so a later fault in this range is explained (the access then takes the FATAL path).
        if (g_window.commit_failures.fetch_add(1, std::memory_order_relaxed) == 0 && !g_window.pieces.empty())
            boot_markf("window: COMMIT REFUSED %p +%lu KiB rc=0x%x (window %p +%lu MiB; stack %p +%lu MiB, alias %p)",
                       reinterpret_cast<void*>(address), static_cast<unsigned long>(size >> 10), rc,
                       reinterpret_cast<void*>(g_window.base), static_cast<unsigned long>(g_window.size >> 20),
                       reinterpret_cast<void*>(info(InfoType_StackRegionAddress)),
                       static_cast<unsigned long>(info(InfoType_StackRegionSize) >> 20),
                       reinterpret_cast<void*>(info(InfoType_AliasRegionAddress)));
        return false;
    }
    g_window.pieces.push_back({address, reinterpret_cast<u64>(src), size});
    return true;
}

// Commit [offset, offset+size) of the window. Caller holds g_window.lock.
bool commit_locked(uint64_t offset, uint64_t size) {
    return commit_range(*g_window.map, offset, size, [](uint64_t at, uint64_t bytes) {
        return g_window.codemem ? map_codemem(g_window.base + at, bytes) : map_physical(g_window.base + at, bytes);
    });
}

// nxmem: our own process handle (svcMapProcessCodeMemory refuses the pseudo handle). hbloader passes one in the
// homebrew ABI; otherwise (Ryujinx NRO loader) copy CUR_PROCESS_HANDLE to ourselves over a private session, the way
// hbloader itself gets it.
Handle g_self_handle = INVALID_HANDLE;
void self_handle_receiver(void* arg) {
    Handle session = static_cast<Handle>(reinterpret_cast<uintptr_t>(arg));
    void* tls = armGetTls();
    HipcMetadata none{};
    hipcMakeRequest(tls, none);
    s32 index = 0;
    if (R_SUCCEEDED(svcReplyAndReceive(&index, &session, 1, INVALID_HANDLE, UINT64_MAX))) {
        const HipcParsedRequest r = hipcParseRequest(tls);
        if (r.meta.num_copy_handles == 1) g_self_handle = r.data.copy_handles[0];
    }
    svcCloseHandle(session);
}
Handle own_process_handle(const char** how) {
    const Handle env = envGetOwnProcessHandle();
    if (env != INVALID_HANDLE && env != 0) {
        *how = "homebrew ABI";
        return env;
    }
    *how = "self session";
    Handle server = INVALID_HANDLE, client = INVALID_HANDLE;
    if (R_FAILED(svcCreateSession(&server, &client, 0, 0))) return INVALID_HANDLE;
    Thread t;
    if (R_FAILED(threadCreate(&t, self_handle_receiver, reinterpret_cast<void*>(static_cast<uintptr_t>(server)), nullptr,
                              0x4000, 0x2C, -2))) {
        svcCloseHandle(server);
        svcCloseHandle(client);
        return INVALID_HANDLE;
    }
    threadStart(&t);
    HipcMetadata meta{};
    meta.num_copy_handles = 1;
    hipcMakeRequest(armGetTls(), meta).copy_handles[0] = CUR_PROCESS_HANDLE;
    svcSendSyncRequest(client);  // returns once the receiver closed its end
    svcCloseHandle(client);
    threadWaitForExit(&t);
    threadClose(&t);
    return g_self_handle;
}

bool arena_commit_hook(void* address, uint64_t bytes);
void install_commit_hooks() {
    nwii::runtime::ArenaCommitHooks hooks;
    hooks.commit = arena_commit_hook;
    hooks.policy = g_window.on_touch ? nwii::runtime::ArenaCommitPolicy::touch
                   : g_window.hybrid ? nwii::runtime::ArenaCommitPolicy::hybrid
                                     : nwii::runtime::ArenaCommitPolicy::map;
    // nxfault: commit_range backs whole granules of the window (= arena base), read by fault mode only.
    hooks.granule = g_window.map ? g_window.map->granule_bytes() : kGranule;
    // pmwin: heap creation / cache hints back nothing at validate time; big validates are logged with their pc.
    const WindowCheckConfig check = parse_window_check(std::getenv("NWIIU_NX_WINDOW_CHECK_ONLY"),
                                                       std::getenv("NWIIU_NX_WINDOW_LOG_BIG_MB"));
    hooks.check_only_scopes = check.check_only;
    hooks.log_big_bytes = check.log_big_bytes;
    boot_markf("window: pmwin check_only=%d log_big=%lu MiB", check.check_only ? 1 : 0,
               static_cast<unsigned long>(check.log_big_bytes >> 20));
    nwii::runtime::set_arena_commit_hooks(hooks);
}

// nxmem: code-memory window in the code region (no system resource needed). Granule 0 (the attribute table) is
// committed as the test.
void* reserve_codemem(uint64_t bytes) {
    const char* how = "";
    g_window.proc = own_process_handle(&how);
    if (g_window.proc == INVALID_HANDLE || g_window.proc == 0) {
        boot_markf("window: codemem: no own process handle (%s) -> no window", how);
        log("nxmem: no own process handle (%s): no code-memory window", how);
        return nullptr;
    }
    // nxwin-s1: the kernel refuses code-memory maps that overlap the stack region (and the window must not touch
    // alias/heap either); virtmemFindCodeMemory does not skip the stack region. Re-find on overlap, bounded.
    const VaRegion keep_out[3] = {{info(InfoType_StackRegionAddress), info(InfoType_StackRegionSize)},
                                  {info(InfoType_AliasRegionAddress), info(InfoType_AliasRegionSize)},
                                  {info(InfoType_HeapRegionAddress), info(InfoType_HeapRegionSize)}};
    static const char* const kKeepOutName[3] = {"stack", "alias", "heap"};
    VirtmemReservation* skipped[kWindowFindTries] = {};
    int n_skipped = 0, tries = 0;
    void* found = nullptr;
    virtmemLock();
    for (; tries < kWindowFindTries; ++tries) {
        // One granule of slack so the window starts 2 MiB aligned (large-page friendly); 64 KiB guard either side.
        void* cand = virtmemFindCodeMemory(bytes + kGranule, 0x10000);
        if (cand == nullptr) break;
        void* aligned = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(cand) + kGranule - 1) & ~(kGranule - 1));
        const int c = window_conflict(reinterpret_cast<uint64_t>(aligned), bytes, keep_out, 3);
        if (c < 0) { found = aligned; break; }
        log("nxmem: window candidate %p +%lu MiB overlaps the %s region %p +%lu MiB: re-find", aligned, bytes >> 20,
            kKeepOutName[c], reinterpret_cast<void*>(keep_out[c].base), static_cast<unsigned long>(keep_out[c].size >> 20));
        skipped[n_skipped++] = virtmemAddReservation(cand, bytes + kGranule);  // hide it from the next find
        if (skipped[n_skipped - 1] == nullptr) { --n_skipped; break; }
    }
    if (found != nullptr) g_window.reservation = virtmemAddReservation(found, bytes);
    for (int i = 0; i < n_skipped; ++i) virtmemRemoveReservation(skipped[i]);
    virtmemUnlock();
    if (tries > 0) boot_markf("window: codemem: %d candidate(s) skipped (stack/alias/heap overlap)", tries);
    if (found == nullptr || g_window.reservation == nullptr) {
        boot_mark("window: codemem: no free code-region range for the window", true);
        log("nxmem: virtmemFindCodeMemory(%lu MiB) failed", bytes >> 20);
        return nullptr;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(found);
    const char* slab_mb = std::getenv("NWIIU_NX_WINDOW_SLAB_MB");
    const uint64_t slab = slab_mb != nullptr && std::atoi(slab_mb) > 0 ? uint64_t(std::atoi(slab_mb)) << 20 : kDefaultSlab;
    g_window.codemem = true;
    g_window.granule = parse_window_granule(std::getenv("NWIIU_NX_WINDOW_GRANULE_KB"));
    g_window.slab = std::make_unique<Slab>(heap_aligned_alloc, g_window.granule, slab);
    boot_markf("window: codemem: handle via %s, reserved %p +%lu MiB, test svcMapProcessCodeMemory 2 MiB", how,
               found, bytes >> 20);
    if (!map_codemem(base, g_window.granule)) {
        boot_markf("window: codemem: svcMapProcessCodeMemory/SetProcessMemoryPermission refused rc=0x%x -> no window",
                   g_window.last_rc);
        log("nxmem: code-memory test commit refused rc=0x%x: no window", g_window.last_rc);
        virtmemLock();
        virtmemRemoveReservation(g_window.reservation);
        virtmemUnlock();
        g_window.reservation = nullptr;
        g_window.codemem = false;
        g_window.granule = kGranule;
        g_window.slab.reset();
        return nullptr;
    }
    return found;
}

void* reserve_physical(uint64_t size, WindowMode mode);
void* reserve_window(uint64_t size, WindowMode mode) {
    if (g_window.base != 0) return nullptr;
    const GuestWindowConfig cfg = parse_guest_window(std::getenv("NWIIU_NX_GUEST_WINDOW"),
                                                     std::getenv("NWIIU_NX_WINDOW_COMMIT"));
    if (!cfg.on()) {
        // Old behaviour (nxm1): physical window only, every guest mapping committed whole.
        if (mode == WindowMode::none) return nullptr;
        void* window = reserve_physical(size, mode);
        if (window != nullptr) install_commit_hooks();
        return window;
    }
    // nxmem: NWIIU_NX_GUEST_WINDOW on: no exception-handler commits (code memory needs the heap), NX_WINDOW=none ignored.
    if (mode != WindowMode::eager) mode = WindowMode::eager;
    const uint64_t bytes = (size + kGranule - 1) & ~(kGranule - 1);
    void* window = cfg.try_physical() ? reserve_physical(size, mode) : nullptr;
    if (window == nullptr && cfg.try_codemem()) window = reserve_codemem(bytes);
    if (window == nullptr) {
        boot_mark("window: NWIIU_NX_GUEST_WINDOW: no window -> paged store", true);
        return nullptr;
    }
    if (g_window.codemem) {
        g_window.base = reinterpret_cast<uintptr_t>(window);
        g_window.size = bytes;
        g_window.map = std::make_unique<GranuleMap>(bytes, g_window.granule);
        g_window.map->mark({0, 1});
        g_window.mode = mode;
    }
    g_window.on_touch = cfg.commit_on_touch;
    g_window.hybrid = cfg.commit_hybrid;
    install_commit_hooks();
    const char* commit_name = g_window.on_touch ? "touch" : g_window.hybrid ? "hybrid" : "map";
    boot_markf("window: guest window ON (%s, commit %s, granule %lu KiB) %p +%lu MiB",
               g_window.codemem ? "code memory" : "physical", commit_name, g_window.granule >> 10, window, bytes >> 20);
    log("nxmem: guest window %p +%lu MiB backend=%s commit=%s granule=%luK", window, bytes >> 20,
        g_window.codemem ? "codemem" : "physical", commit_name, g_window.granule >> 10);
    return window;
}

void* reserve_physical(uint64_t size, WindowMode mode) {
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
    boot_markf("window: reserved %p +%lu MiB, test svcMapPhysicalMemory 2 MiB", reinterpret_cast<void*>(base), bytes >> 20);
    if (!map_physical(base, kGranule)) {
        boot_mark("window: svcMapPhysicalMemory refused -> no window (heap page-table path)", true);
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
    boot_mark("window: svcMapPhysicalMemory OK -> guest window ON (hardware-only path when a system resource exists)", true);
    log("nx: guest window %p +%lu MiB mode=%s", reinterpret_cast<void*>(base), bytes >> 20,
        mode == WindowMode::lazy ? "lazy" : "eager");
    return reinterpret_cast<void*>(base);
}

void release_window() {
    if (g_window.base == 0) return;
    nwii::runtime::set_arena_commit_hooks({});
    if (g_window.codemem) {
        for (const CodeMemPiece& p : g_window.pieces) svcUnmapProcessCodeMemory(g_window.proc, p.dst, p.src, p.bytes);
        g_window.pieces.clear();
        for (const auto& s : g_window.slab->slabs()) std::free(s.base);
        g_window.slab.reset();
        g_window.codemem = false;
        g_window.granule = kGranule;
    } else {
        for (uint64_t g = 0; g < g_window.map->granule_count(); ++g) {
            if (g_window.map->committed(g)) {
                svcUnmapPhysicalMemory(reinterpret_cast<void*>(g_window.base + g * kGranule), kGranule);
            }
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

bool g_early_env_lines_known();

void log_open(const char* path) {
    std::lock_guard lock(g_log_mutex);
    if (g_log == nullptr) {
        g_log = std::fopen(path, "w");
        // nxproxy: 64 KiB buffer, so a buffered log (sync thread running, nx/log_policy.h) writes the card rarely
        if (g_log != nullptr) std::setvbuf(g_log, nullptr, _IOFBF, 64 * 1024);
    }
}

namespace {
std::atomic<bool> g_log_sync_thread_on{false};
}  // namespace
void log_sync_thread_started() { g_log_sync_thread_on.store(true, std::memory_order_relaxed); }
void log_sync_thread_stopped() { g_log_sync_thread_on.store(false, std::memory_order_relaxed); }

static bool g_echo = false;
static UsbLogQueue* g_usb_queue = nullptr;  // never freed: the writer thread may be blocked in usbCommsWrite at exit

bool log_usb_start() {
    if (g_usb_queue != nullptr) return true;
    boot_mark("usb: usbCommsInitialize ...");
    if (R_FAILED(usbCommsInitialize())) {
        boot_mark("usb: usbCommsInitialize failed");
        return false;
    }
    boot_mark("usb: usbCommsInitialize OK, starting writer thread");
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
    char buffer[2048];  // nxcnt: one "nxcnt:" line is ~1.3 KiB
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof buffer, fmt, args);
    va_end(args);
    svcOutputDebugString(buffer, std::strlen(buffer));
    netdbg_push(buffer);  // nxnetdbg: lock-free mirror (off = one relaxed load)
    if (g_echo) std::fprintf(stderr, "%s\n", buffer);
    if (g_usb_queue != nullptr) g_usb_queue->push(buffer);
    std::lock_guard lock(g_log_mutex);
    if (g_log != nullptr) {
        std::fprintf(g_log, "%s\n", buffer);
        // nxproxy: buffered once the 1 s sync thread runs (nx/log_policy.h); before that every line is flushed and
        // fsync'ed at most once a second (nxhwdbg: fflush alone leaves the FAT size at 0 until close).
        static uint64_t last_sync = 0;
        static const bool force_line = logpolicy::force_line(std::getenv("NWIIU_NX_LOG_FLUSH"));
        const auto act = logpolicy::on_line(g_log_sync_thread_on.load(std::memory_order_relaxed), force_line,
                                            armGetSystemTick(), last_sync, armGetSystemTickFreq());
        if (act.flush) std::fflush(g_log);
        if (act.fsync) fsync(fileno(g_log));
    }
}

namespace {
std::mutex g_sync_mu;
std::FILE* g_sync_files[4]{};
}  // namespace

void register_sync_file(std::FILE* f) {
    if (f == nullptr) return;
    std::lock_guard lock(g_sync_mu);
    for (auto& slot : g_sync_files)
        if (slot == nullptr || slot == f) { slot = f; return; }
}

void log_sync() {
    {
        std::lock_guard lock(g_log_mutex);
        if (g_log != nullptr) { std::fflush(g_log); fsync(fileno(g_log)); }
    }
    std::fflush(stderr);
    fsync(fileno(stderr));
    std::fflush(stdout);
    fsync(fileno(stdout));
    std::lock_guard lock(g_sync_mu);
    for (auto* f : g_sync_files)
        if (f != nullptr) { std::fflush(f); fsync(fileno(f)); }
}

namespace {
Mutex g_boot_mu;  // libnx mutex: usable from static constructors (no std::mutex init order concerns)
unsigned g_boot_seq = 0;
uint64_t g_boot_t0 = 0;
int g_boot_on = -1;  // -1 = not decided (before env.txt was read: on)
}  // namespace

namespace {
std::atomic<uint64_t> g_hi_arena{0}, g_hi_uord{0}, g_hi_ford{0};
HeapInfo remember(const HeapInfo& h) {
    g_hi_arena.store(h.arena, std::memory_order_relaxed);
    g_hi_uord.store(h.uordblks, std::memory_order_relaxed);
    g_hi_ford.store(h.fordblks, std::memory_order_relaxed);
    return h;
}
}  // namespace
HeapInfo heap_info_cached() {
    return {g_hi_arena.load(std::memory_order_relaxed), g_hi_uord.load(std::memory_order_relaxed),
            g_hi_ford.load(std::memory_order_relaxed)};
}

HeapInfo heap_info() {
    static std::atomic<int> latched{-1};  // nxfmcover: decided once env.txt is known (bootlog::PeriodLatch)
    bootlog::PeriodLatch latch{latched.load(std::memory_order_relaxed)};
    const uint32_t period_s = latch.get(g_early_env_lines_known(), std::getenv("NWIIU_RCPU_MALLINFO_S"));
    if (latch.v >= 0) latched.store(latch.v, std::memory_order_relaxed);
    if (period_s == 0) {
        const struct mallinfo mi = mallinfo();
        return remember(
            {static_cast<unsigned>(mi.arena), static_cast<unsigned>(mi.uordblks), static_cast<unsigned>(mi.fordblks)});
    }
    static std::mutex mu;
    static bootlog::HeapInfoCache cache;
    static HeapInfo value;
    std::lock_guard<std::mutex> lock(mu);
    if (cache.refresh(armGetSystemTick(), armGetSystemTickFreq() * period_s)) {
        const struct mallinfo mi = mallinfo();
        value = remember(
            {static_cast<unsigned>(mi.arena), static_cast<unsigned>(mi.uordblks), static_cast<unsigned>(mi.fordblks)});
    }
    return value;
}

void boot_mark(const char* stage, bool full) {
    if (g_boot_on == -1 && g_early_env_lines_known()) g_boot_on = bootlog::enabled_from(std::getenv("NWIIU_NX_BOOTLOG")) ? 1 : 0;
    if (g_boot_on == 0) return;
    mutexLock(&g_boot_mu);
    const uint64_t now = armGetSystemTick();
    if (g_boot_t0 == 0) g_boot_t0 = now;
    bootlog::MemSnap m;
    m.total = info(InfoType_TotalMemorySize);
    m.used = info(InfoType_UsedMemorySize);
    m.system_resource = info(InfoType_SystemResourceSizeTotal);
    m.alias_region = info(InfoType_AliasRegionSize);
    m.heap_in_use = heap_info().uordblks;  // nxrcpu: cached walk when NWIIU_RCPU_MALLINFO_S is set
    const uint64_t ms = (now - g_boot_t0) * 1000 / armGetSystemTickFreq();
    char line[320];
    const unsigned seq = ++g_boot_seq;
    bootlog::format_line(line, sizeof line, seq, ms, stage, m, full || seq == 1);
    static const bool force_line = logpolicy::force_line(std::getenv("NWIIU_NX_LOG_FLUSH"));
    const auto act = logpolicy::on_boot_mark(g_log_sync_thread_on.load(std::memory_order_relaxed), force_line, stage);
    static FILE* kept = nullptr;  // nxboot3: open for good once the sync thread commits it (register_sync_file)
    if (act.keep_open && kept == nullptr) {
        mkdir("sdmc:/nxport", 0777);
        kept = std::fopen(nwii::nx::title::log_file("boot.txt").c_str(), "a");
        if (kept != nullptr) {
            std::setvbuf(kept, nullptr, _IOFBF, 8192);
            register_sync_file(kept);
        }
    }
    if (act.keep_open && kept != nullptr) {
        if (seq == 1) std::fprintf(kept, "=== boot run (build " __DATE__ " " __TIME__ ")\n");
        std::fprintf(kept, "%s\n", line);
        if (act.commit) {
            std::fflush(kept);
            fsync(fileno(kept));
        }
    } else {
        if (kept != nullptr) std::fflush(kept);  // keep order if the rule changes mid-run
        mkdir("sdmc:/nxport", 0777);
        if (FILE* f = std::fopen(nwii::nx::title::log_file("boot.txt").c_str(), "a")) {
            if (seq == 1) std::fprintf(f, "=== boot run (build " __DATE__ " " __TIME__ ")\n");
            std::fprintf(f, "%s\n", line);
            std::fflush(f);
            fsync(fileno(f));
            std::fclose(f);
        }
    }
    svcOutputDebugString(line, std::strlen(line));
    mutexUnlock(&g_boot_mu);
}

void boot_markf(const char* fmt, ...) {
    char buffer[200];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof buffer, fmt, args);
    va_end(args);
    boot_mark(buffer);
}

extern "C" {
extern int __system_argc;
extern char** __system_argv;
}

int load_env_file(const char* path) {
    FILE* file = std::fopen(path, "r");
    if (file == nullptr) return -1;
    int count = 0;
    char line[1024];
    while (std::fgets(line, sizeof line, file) != nullptr) {
        std::string key, value;
        if (!envov::parse_line(line, key, value)) continue;
        setenv(key.c_str(), value.c_str(), 1);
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
char g_profile_line[160];  // nxpicker: "" = plain env.txt
__attribute__((constructor(101))) void nx_early_env() {
    boot_mark("ctor101: sdmc mounted, libnx init done (first user code)", true);
    // nxbest4: a variant NRO in its own folder (own hbmenu entry) adds <its folder>/env.txt on top (overlay keys win).
    // hbloader passes argv[0] = the NRO path; libnx builds __system_argv in __libnx_init before the constructors run.
    // nxpicker: <NRO folder>/profiles/*.txt add a menu and a third layer (nx/profile_pick.h). The window is up here
    // (__appInit) and no graphics code has run yet.
    {
        const char* argv0 = (__system_argc > 0 && __system_argv != nullptr) ? __system_argv[0] : nullptr;
        // nxbench chain (nx/selfbench.h): this process is arm N of a chain: its env file replaces <folder>/env.txt and
        // no profile menu is shown (unattended).
        std::string chain_env;
        const auto arg = nwii::nx::selfbench::parse_args(__system_argc, __system_argv);
        if (arg.present) {
            nwii::nx::selfbench::Chain chain;
            std::string text, error;
            if (nwii::nx::selfbench::read_text(arg.chain, text) && nwii::nx::selfbench::parse_chain(text, chain, error) &&
                arg.arm < chain.arms.size()) {
                chain_env = chain.arms[arg.arm].env;
                setenv("NWIIU_NX_BENCH", "1", 1);
            }
            boot_markf("ctor101: bench chain arm %u env %s", static_cast<unsigned>(arg.arm), chain_env.c_str());
        }
        // featlog: each layer's setenv calls are attributed to it (runtime/feat_registry.h)
        const std::string base_env = std::string(nwii::nx::title::picker_root()) + "/env.txt";
        const auto load_layer = [&](const char* path) {
            namespace feat = nwii::runtime::feat;
            const std::string p = path ? path : "";
            const feat::Source src = p == base_env                         ? feat::Source::base
                                     : !chain_env.empty() && p == chain_env ? feat::Source::bench
                                     : p.find("/profiles/") != std::string::npos ? feat::Source::profile
                                                                               : feat::Source::folder;
            feat::SourceScope scope(src);
            return load_env_file(path);
        };
        const auto r = nwii::nx::profiles::apply_layers(argv0, nwii::nx::title::picker_root(), load_layer,
                                                        arg.present ? +[](const std::vector<nwii::nx::profiles::Profile>&, int) { return -1; }
                                                                    : nwii::nx::profiles::console_menu,
                                                        chain_env);
        g_early_env_lines = r.base_keys;
        if (!r.overlay.empty())
            boot_markf("ctor101: env overlay %s keys=%d (argv0=%s)", r.overlay.c_str(), r.overlay_keys, argv0);
        if (!r.name.empty()) {
            std::snprintf(g_profile_line, sizeof g_profile_line, "profile %s sha=%s keys=%d", r.name.c_str(),
                          r.sha.c_str(), r.profile_keys);
            boot_markf("ctor101: %s", g_profile_line);
        } else if (!r.missing.empty()) {
            std::snprintf(g_profile_line, sizeof g_profile_line, "profile NWIIU_NX_PROFILE=%s not found: plain env.txt",
                          r.missing.c_str());
            boot_markf("ctor101: %s", g_profile_line);
        }
    }
    // nxm2b: bring-up defaults fill only names env.txt left unset (nx/env_defaults.h)
    {
        nwii::runtime::feat::SourceScope scope(nwii::runtime::feat::Source::defaults);  // featlog
        nwii::runtime::feat::QuietScope quiet;  // the loader's own look-ups are not uses
        apply_env_defaults([](const char* n) { return static_cast<const char*>(std::getenv(n)); },
                           [](const char* n, const char* v) { setenv(n, v, 0); });
    }
    // nxmem: the guest window needs the fast arena (memory.cpp mode) unless env.txt chose a mode itself.
    if (parse_guest_window(std::getenv("NWIIU_NX_GUEST_WINDOW"), nullptr).on()) setenv("NWIIU_GMEM_FAST", "1", 0);
    sd_model_install();  // nxproxy: no-op unless NWIIU_NX_SD_MODEL is set
    boot_markf("ctor101: env.txt lines=%d NWIIU_NX_USBLOG=%s NWIIU_NX_ASYNC_SUBMIT=%s NWIIU_NX_WINDOW=%s", g_early_env_lines,
               std::getenv("NWIIU_NX_USBLOG") ? std::getenv("NWIIU_NX_USBLOG") : "-",
               std::getenv("NWIIU_NX_ASYNC_SUBMIT") ? std::getenv("NWIIU_NX_ASYNC_SUBMIT") : "-",
               std::getenv("NWIIU_NX_WINDOW") ? std::getenv("NWIIU_NX_WINDOW") : "-");
}
}  // namespace
bool g_early_env_lines_known() { return g_early_env_lines != -2; }

int early_env_lines() { return g_early_env_lines; }
const char* profile_line() { return g_profile_line; }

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
    stats.codemem = g_window.codemem;
    stats.on_touch = g_window.on_touch;
    stats.hybrid = g_window.hybrid;
    stats.granule = g_window.map ? g_window.map->granule_bytes() : 0;
    // nxfaultheap: how much of the host-only ranges (memory_commit.h) is backed.
    if (g_window.map) {
        nwii::runtime::GuestRange r[nwii::runtime::kMaxHostOnlyRanges];
        const size_t n = std::min(nwii::runtime::host_only_ranges(r, nwii::runtime::kMaxHostOnlyRanges),
                                  nwii::runtime::kMaxHostOnlyRanges);
        for (size_t i = 0; i < n; ++i) {
            stats.host_only_bytes += r[i].size;
            stats.host_only_committed += g_window.map->committed_in(window_offset_of_guest(r[i].address), r[i].size);
        }
    }
    mutexLock(&g_window.lock);
    stats.pieces = g_window.pieces.size();
    stats.backing_reserved = g_window.slab ? g_window.slab->reserved_bytes() : 0;
    mutexUnlock(&g_window.lock);
    return stats;
}

bool window_resident(const void* p, uint64_t n) {
    const auto at = reinterpret_cast<uintptr_t>(p);
    if (g_window.base == 0 || !g_window.map || at + n <= g_window.base || at >= g_window.base + g_window.size) return true;
    if (at < g_window.base || at + n > g_window.base + g_window.size) return false;  // straddles the window edge
    const uint64_t g_bytes = g_window.map->granule_bytes();
    const uint64_t first = (at - g_window.base) / g_bytes, last = (at - g_window.base + (n ? n - 1 : 0)) / g_bytes;
    for (uint64_t g = first; g <= last; ++g)
        if (!g_window.map->committed(g)) return false;
    return true;
}

bool window_commit(const void* address, uint64_t size) {
    const auto at = reinterpret_cast<uintptr_t>(address);
    if (g_window.base == 0 || at < g_window.base || at >= g_window.base + g_window.size) return false;
    // nxmem: lock-free answer when every granule is backed already (policy touch asks on every slow validate).
    if (size != 0 && at + size <= g_window.base + g_window.size) {
        const uint64_t g_bytes = g_window.map->granule_bytes();
        const uint64_t first = (at - g_window.base) / g_bytes, last = (at - g_window.base + size - 1) / g_bytes;
        bool all = true;
        for (uint64_t g = first; g <= last && all; ++g) all = g_window.map->committed(g);
        if (all) return true;
    }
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
std::atomic<int> g_role_logs[8];
bool g_prio_on = true;
Mutex g_table_mu;
threadplan::Table<48> g_table;
threadplan::Plan g_plan = threadplan::Plan::standard;  // nxcore3: applied placement plan (NWIIU_NX_PLAN)
std::atomic<Handle> g_guest_handle{INVALID_HANDLE};
std::atomic<Handle> g_render_handle{INVALID_HANDLE};
std::atomic<Handle> g_c0_handle{INVALID_HANDLE};  // nxc0prof: the Cafe core 0 worker (profiler)
std::atomic<Handle> g_audio_handle{INVALID_HANDLE};  // nxbench
// nxcore3nsp: NWIIU_NX_CORE3 (nx/core3_words.h). Probe answer + applied uses; handles + normal placement of the
// threads a live change may move (audio, resolve helper, non-main Cafe workers).
std::atomic<uint8_t> g_core3_uses{0};
bool g_core3_usable = false;
struct LiveThread {
    std::atomic<Handle> h{INVALID_HANDLE};
    int core{-1};
    uint32_t mask{};
};
LiveThread g_live_audio, g_live_helper, g_live_cafe[3];
void live_remember(LiveThread& t, int core, uint32_t mask) {
    t.core = core;
    t.mask = mask;
    t.h.store(threadGetCurHandle());
}

threadplan::Kind kind_of(nwii::runtime::threadrole::Role role) {
    using nwii::runtime::threadrole::Role;
    switch (role) {
    case Role::guest: return threadplan::Kind::guest;
    case Role::render: return threadplan::Kind::render;
    case Role::worker: return threadplan::Kind::worker;
    case Role::loader: return threadplan::Kind::loader;
    case Role::audio: return threadplan::Kind::audio;
    case Role::resolve: return threadplan::Kind::resolve;
    case Role::shader: return threadplan::Kind::worker;  // plantfix: a worker with its own core mask
    }
    return threadplan::Kind::worker;
}

}  // namespace
void lockcensus_set_role(uint8_t role);  // nx_malloc_wrap.cpp
bool lockcensus_enable_from_env();
bool render_alloc_count_enable();  // nx_malloc_wrap.cpp (nxdrawalloc)
// nxfastmalloc: nx_fastmalloc.cpp, linked only with -DNWIIU_NX_FASTMALLOC=ON (weak: null otherwise).
__attribute__((weak)) bool fastmalloc_enable_from_env();
__attribute__((weak)) int fastmalloc_tls_slot();
__attribute__((weak)) int fastmalloc_big_mb();  // nxbigcache
namespace {
void role_hook(nwii::runtime::threadrole::Role role) {
    using nwii::runtime::threadrole::Role;
    {  // nxgate census: malloc-lock counters per role (nx/lock_census.h)
        namespace lc = nwii::nx::lockcensus;
        nwii::nx::lockcensus_set_role(role == Role::guest    ? lc::kGuest
                                      : role == Role::render ? lc::kRender
                                      : role == Role::audio  ? lc::kAudio
                                      : role == Role::loader ? lc::kLoader
                                                             : lc::kPool);
    }
    const bool loader = role == Role::loader;
    const bool pool_core = loader || role == Role::audio || role == Role::resolve;  // resolve: worker core only
    const bool shader = role == Role::shader;  // plantfix: the async shader pool (NWIIU_NX_SHADER_CORE)
    static const uint32_t shader_mask = nwii::runtime::threadrole::shader_core_mask(
        std::getenv("NWIIU_NX_SHADER_CORE"), g_cores.core[static_cast<size_t>(Role::guest)]);
    int core = g_cores.core[static_cast<size_t>(pool_core || shader ? Role::worker : role)];
    uint32_t mask = 1u << core;
    if (role == Role::worker || shader) {
        // workers may use every application core but the guest's (ideal core = the worker core)
        mask = 0x7u & ~(1u << g_cores.core[static_cast<size_t>(Role::guest)]);
        mask |= 1u << core;
    } else if (loader) {
        mask = 0x7u;  // nxslow: before the guest runs (startup prewarm hold) the guest's core is free too
    }
    const threadplan::Kind kind = kind_of(role);
    int plan_prio = -1;
    int core_final = core;
    if (g_plan != threadplan::Plan::standard) {  // nxcore3: placement plan (core 3 / cooperative priorities)
        const threadplan::Place pl = threadplan::place(g_plan, kind, false, {core, mask, -1});
        core_final = pl.core;
        mask = pl.mask;
        plan_prio = pl.prio;
    }
    {  // nxcore3nsp: NWIIU_NX_CORE3 after the plan; the normal placement is kept for a live switch back
        const uint8_t uses = g_core3_uses.load(std::memory_order_relaxed);
        const core3::Who who = role == Role::worker  ? core3::Who::pool_worker
                               : role == Role::audio ? core3::Who::audio
                               : role == Role::resolve ? core3::Who::helper
                                                       : core3::Who::other;
        if (role == Role::audio) live_remember(g_live_audio, core_final, mask);
        if (role == Role::resolve) live_remember(g_live_helper, core_final, mask);
        const core3::Where w = core3::place(uses, who, {core_final, mask});
        core_final = w.core;
        mask = w.mask;
    }
    if (shader && shader_mask != 0) {  // plantfix: NWIIU_NX_SHADER_CORE, after any plan (ideal = lowest listed)
        mask = shader_mask;
        core_final = __builtin_ctz(shader_mask);
    }
    const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core_final, mask);
    // nxbest3: priority per role (nx/thread_plan.h). Without NWIIU_NX_PRIO=0 every role gets its fixed priority;
    // with it only the nxslow loader step applies (one below the thread's own, restored when it leaves the role).
    int prio = threadplan::role_priority(kind, g_prio_on);
    if (plan_prio >= 0 && g_prio_on) prio = plan_prio;
    thread_local s32 saved_prio = -1;
    if (!g_prio_on) {
        if (loader) {
            s32 own = 0;
            if (saved_prio < 0 && R_SUCCEEDED(svcGetThreadPriority(&own, CUR_THREAD_HANDLE))) saved_prio = own;
            prio = saved_prio >= 0 && saved_prio < 0x3F ? saved_prio + 1 : -1;
        } else if (saved_prio >= 0) {
            prio = saved_prio;
            saved_prio = -1;
        }
    }
    if (prio >= 0) svcSetThreadPriority(CUR_THREAD_HANDLE, static_cast<u32>(prio));
    s32 now_prio = -1;
    svcGetThreadPriority(&now_prio, CUR_THREAD_HANDLE);
    if (role == Role::guest) g_guest_handle.store(threadGetCurHandle());
    if (role == Role::render) g_render_handle.store(threadGetCurHandle());
    if (role == Role::audio) g_audio_handle.store(threadGetCurHandle());
    u64 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    mutexLock(&g_table_mu);
    g_table.put({tid, kind, core_final, mask, now_prio, rc});
    mutexUnlock(&g_table_mu);
    if (g_role_logs[static_cast<size_t>(role) & 7].fetch_add(1) < 2) {
        log("nxspeed: thread role %s -> core %d mask 0x%x prio 0x%X rc=0x%x", nwii::runtime::threadrole::name(role),
            core_final, mask, now_prio, rc);
    }
}
}  // namespace

bool plan_c3bg_active() { return g_plan == threadplan::Plan::c3bg; }

void log_thread_table(const char* when) {
    // the libnx main thread and this caller are listed too (no role)
    mutexLock(&g_table_mu);
    const auto table = g_table;
    mutexUnlock(&g_table_mu);
    log("nxbest3: thread table (%s), priorities %s; Horizon time-slices only 0x3B", when,
        g_prio_on ? "per role (nx/thread_plan.h)" : "as created (NWIIU_NX_PRIO=0)");
    table.format([](const char* line) { log("%s", line); });
    s32 p = -1;
    u64 tid = 0;
    svcGetThreadPriority(&p, CUR_THREAD_HANDLE);
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    log("nxbest3: thread tid=%llu (caller of the table) prio=0x%X", static_cast<unsigned long long>(tid), p);
}

void promote_guest_after_first_swap() {
    const int prio = threadplan::guest_play_priority(std::getenv("NWIIU_NX_GUEST_PRIO"), g_prio_on);
    const Handle h = g_guest_handle.load();
    if (prio < 0 || h == INVALID_HANDLE) {
        log("nxbest3: guest priority unchanged (NWIIU_NX_GUEST_PRIO / NWIIU_NX_PRIO, handle=%s)", h == INVALID_HANDLE ? "none" : "ok");
        return;
    }
    const Result rc = svcSetThreadPriority(h, static_cast<u32>(prio));
    u64 tid = 0;
    svcGetThreadId(&tid, h);
    mutexLock(&g_table_mu);
    for (size_t i = 0; i < g_table.count; ++i)
        if (g_table.rows[i].tid == tid) g_table.rows[i].prio = prio;
    mutexUnlock(&g_table_mu);
    log("nxbest3: guest thread priority -> 0x%X after the first swap rc=0x%x", prio, rc);
}

Handle guest_thread_handle() { return g_guest_handle.load(); }
Handle render_thread_handle() { return g_render_handle.load(); }
Handle c0_thread_handle() { return g_c0_handle.load(); }
Handle audio_thread_handle() { return g_audio_handle.load(); }
// multicore: NWIIU_GUEST_CORES=2|3 runs one host worker per Cafe core; pin it (guest_cores.h host_core_for). The
// worker keeps the default libnx priority (0x3B, the only time-sliced level).
namespace {
void guest_core_hook(uint32_t cafe_core) {
    using nwii::runtime::threadrole::Role;
    const int core = nwii::runtime::guestcores::host_core_for(
        cafe_core, std::getenv("NWIIU_NX_CAFE_CORES"), g_cores.core[static_cast<size_t>(Role::guest)],
        g_cores.core[static_cast<size_t>(Role::worker)], 2);
    if (core < 0) {
        log("multicore: NWIIU_NX_CAFE_CORES malformed: Cafe core %u worker not pinned", cafe_core);
        return;
    }
    nwii::nx::lockcensus_set_role(cafe_core == 1 ? nwii::nx::lockcensus::kGuest : nwii::nx::lockcensus::kCafe);
    int core_final = core;  // nxcore3nsp: NWIIU_NX_CORE3=cafe2 moves every non-main Cafe worker to core 3
    if (cafe_core != 1) {
        live_remember(g_live_cafe[cafe_core], core, 1u << core);
        core_final = core3::place(g_core3_uses.load(std::memory_order_relaxed), core3::Who::cafe_worker,
                                  {core, 1u << core}).core;
    }
    const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core_final, 1u << core_final);
    if (R_SUCCEEDED(rc)) nwii::runtime::guestcores::t_host_core() = core_final;  // nxcore2free: IDLE_SPIN_W0=<us>@<cores>
    // nxbootmc: the worker of Cafe core 1 runs the guest main thread: guest role priority (thread_plan.h) and the
    // guest handle (promote_guest_after_first_swap); the other workers get the worker role priority.
    const threadplan::Kind kind = cafe_core == 1 ? threadplan::Kind::guest : threadplan::Kind::worker;
    int want = threadplan::role_priority(kind, g_prio_on);
    if (cafe_core != 1 && g_prio_on && g_plan != threadplan::Plan::standard) {  // nxcore3 c2prio: cooperative Cafe worker
        const int pp = threadplan::place(g_plan, kind, true, {core, 1u << core, -1}).prio;
        if (pp >= 0) want = pp;
    }
    if (want >= 0) svcSetThreadPriority(CUR_THREAD_HANDLE, static_cast<u32>(want));
    if (cafe_core == 1) g_guest_handle.store(threadGetCurHandle());
    if (prof::is_c0_worker(cafe_core)) g_c0_handle.store(threadGetCurHandle());
    s32 prio = -1;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    u64 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    mutexLock(&g_table_mu);
    g_table.put({tid, kind, core_final, 1u << core_final, prio, rc});
    mutexUnlock(&g_table_mu);
    log("multicore: Cafe core %u worker -> core %d prio 0x%x rc=0x%x", cafe_core, core_final, prio, rc);
}
}  // namespace

// nxcore3: always-on startup probe. Reads the process core/priority masks and tries core 3 on the calling thread
// (restored right after), then resolves NWIIU_NX_PLAN. The lines are the hardware proof (Ryujinx has no real cores).
static void probe_cores_and_plan() {
    uint64_t allowed = 0, prio_mask = 0;
    const Result r1 = svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    const Result r2 = svcGetInfo(&prio_mask, InfoType_PriorityMask, CUR_PROCESS_HANDLE, 0);
    s32 own_core = -1;
    u64 own_mask = 0;
    const Result r3 = svcGetThreadCoreMask(&own_core, &own_mask, CUR_THREAD_HANDLE);
    const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, threadplan::kCore3, 1u << threadplan::kCore3);
    s32 now_core = -1;
    u64 now_mask = 0;
    if (R_SUCCEEDED(rc)) svcGetThreadCoreMask(&now_core, &now_mask, CUR_THREAD_HANDLE);
    const Result rr = R_SUCCEEDED(r3) ? svcSetThreadCoreMask(CUR_THREAD_HANDLE, own_core, own_mask) : 0;
    threadplan::CoreProbe probe{R_SUCCEEDED(r1) ? allowed : 0, R_SUCCEEDED(rc)};
    char line[200];
    threadplan::format_probe(probe, R_SUCCEEDED(r2) ? prio_mask : 0, static_cast<int>(rc), line, sizeof line);
    log("%s (info rc=0x%x/0x%x, own core=%d mask=0x%llx, after try core=%d mask=0x%llx, restore rc=0x%x)", line, r1, r2,
        own_core, static_cast<unsigned long long>(own_mask), now_core, static_cast<unsigned long long>(now_mask), rr);
    const char* pv = std::getenv("NWIIU_NX_PLAN");
    const threadplan::PlanParse parsed = threadplan::parse_plan(pv);
    const bool park = threadplan::park_words_on(std::getenv("NWIIU_YIELD_PARK_EVENT"), std::getenv("NWIIU_SUSPEND_WAIT"));
    const threadplan::PlanChoice choice = threadplan::resolve_plan(parsed, probe, park);
    g_plan = choice.applied;
    threadplan::format_choice(choice, park, line, sizeof line);
    log("%s", line);
    // nxcore3nsp: NWIIU_NX_CORE3 (default off); falls back to the normal placement without core 3
    g_core3_usable = probe.core3_usable();
    const core3::Choice c3 = core3::resolve(core3::parse(std::getenv("NWIIU_NX_CORE3")), g_core3_usable);
    g_core3_uses.store(c3.applied, std::memory_order_relaxed);
    core3::format_line(g_core3_usable, static_cast<int>(rc), probe.allowed, c3, line, sizeof line);
    log("%s", line);
}

// nxabwifi: live words (nx/ab_proto.h kLiveWords). Only re-masks / re-prioritises threads that already exist.
bool live_set_word(const char* key, const char* value, char* why, size_t n) {
    if (std::strcmp(key, "NWIIU_NX_CORE3") == 0) {
        const core3::Parse want = core3::parse(value);
        const char* w = "";
        const int next = core3::live_change(g_core3_uses.load(), want, g_core3_usable, &w);
        if (next < 0) {
            std::snprintf(why, n, "%s", w);
            return false;
        }
        const uint8_t uses = static_cast<uint8_t>(next);
        uint32_t moved = 0, failed = 0;
        auto move = [&](LiveThread& t, core3::Who who) {
            const Handle h = t.h.load();
            if (h == INVALID_HANDLE || t.core < 0) return;
            const core3::Where to = core3::place(uses, who, {t.core, t.mask});
            if (R_SUCCEEDED(svcSetThreadCoreMask(h, to.core, to.mask))) ++moved; else ++failed;
        };
        move(g_live_audio, core3::Who::audio);
        move(g_live_helper, core3::Who::helper);
        for (auto& c : g_live_cafe) move(c, core3::Who::cafe_worker);
        g_core3_uses.store(uses);
        setenv("NWIIU_NX_CORE3", value, 1);
        char nm[48];
        core3::names(uses, nm, sizeof nm);
        std::snprintf(why, n, "use=%s moved=%u failed=%u", nm, moved, failed);
        log("nxcore3: live use=%s moved=%u failed=%u", nm, moved, failed);
        return failed == 0;
    }
    if (std::strcmp(key, "NWIIU_NX_GUEST_PRIO") == 0) {
        int prio = threadplan::guest_play_priority(value, true);
        if (prio < 0) prio = threadplan::kGuestBoot;
        const Handle h = g_guest_handle.load();
        if (h == INVALID_HANDLE) {
            std::snprintf(why, n, "no guest thread yet");
            return false;
        }
        const Result rc = svcSetThreadPriority(h, static_cast<u32>(prio));
        setenv("NWIIU_NX_GUEST_PRIO", value, 1);
        std::snprintf(why, n, "prio=0x%X rc=0x%x", prio, rc);
        log("nxbest3: live guest priority -> 0x%X rc=0x%x", prio, rc);
        return R_SUCCEEDED(rc);
    }
    std::snprintf(why, n, "not a live word (boot only)");
    return false;
}

bool core3_usable() { return g_core3_usable; }

bool install_thread_roles() {
    if (&fastmalloc_enable_from_env != nullptr) {  // nxfastmalloc (before the title's threads; safe at any time)
        if (fastmalloc_enable_from_env()) {
            log("nxfastmalloc: NWIIU_NX_FASTMALLOC=1 (thread caches, %u classes <= %u B, %u KiB chunks, tls slot %d; "
                "fmalloc: line every 300 swaps)",
                28u, 4096u, 256u, fastmalloc_tls_slot());
            if (&fastmalloc_big_mb != nullptr && fastmalloc_big_mb() > 0)
                log("nxbigcache: NWIIU_NX_FASTMALLOC_BIG=1 (32 classes 5 KiB..1 MiB, thread caches <= 64 KiB, bound %d "
                    "MiB, bigc= on the fmalloc: line)",
                    fastmalloc_big_mb());
        } else
            log("nxfastmalloc: linked, off (NWIIU_NX_FASTMALLOC unset)");
    }
    probe_cores_and_plan();
    if (lockcensus_enable_from_env())
        log("nxgate: lock census on (malloc lock per role + operator new callers as .elf offsets; __start__=0x%llx)",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&__start__)));
    if (nwii::nx::acensus::enable_from_env())
        log("nxcensus2: NWIIU_NX_ALLOC_CENSUS=2 (acensus: lines every 300 swaps; sites as .elf offsets)");
    if (render_alloc_count_enable())
        log("nxdrawalloc: NWIIU_NX_RENDER_ARENA=1 (render pools + packet recycling; ralloc: line every 300 swaps)");
    const char* v = std::getenv("NWIIU_NX_CORES");
    if (!nwii::runtime::threadrole::parse_cores(v, 2, g_cores)) {
        log("nxspeed: NWIIU_NX_CORES=%s: no thread pinning (every thread on the default core)", v ? v : "");
        return false;
    }
    g_prio_on = threadplan::priorities_on(std::getenv("NWIIU_NX_PRIO"));
    nwii::runtime::threadrole::set_hook(&role_hook);
    nwii::runtime::guestcores::set_core_hook(&guest_core_hook);
    // nxbootmc NWIIU_NX_WORKER_CORE=<thread>:<host core>: that guest thread on its own host core (guest_cores_policy.h).
    if (const char* wc = std::getenv("NWIIU_NX_WORKER_CORE"); wc != nullptr && wc[0] != '\0') {
        const auto w = nwii::runtime::guestcores::worker_core_words(wc, g_cores.core[0], 2);
        if (!w.ok) {
            log("nxbootmc: NWIIU_NX_WORKER_CORE=%s malformed (or = guest core %d): ignored", wc, g_cores.core[0]);
        } else {
            setenv("NWIIU_GUEST_CORES", "2", 0);
            // nximport: merged into an existing THREAD_CORE (profile / card rows for other threads).
            const std::string tc = nwii::runtime::guestcores::merge_thread_core(std::getenv("NWIIU_THREAD_CORE"),
                                                                                w.thread_core);
            setenv("NWIIU_THREAD_CORE", tc.c_str(), 1);
            setenv("NWIIU_NX_CAFE_CORES", w.cafe_cores.c_str(), 0);
            log("nxbootmc: worker core %s -> GUEST_CORES=%s THREAD_CORE=%s NX_CAFE_CORES=%s", wc,
                std::getenv("NWIIU_GUEST_CORES"), std::getenv("NWIIU_THREAD_CORE"), std::getenv("NWIIU_NX_CAFE_CORES"));
        }
    }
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
        fsync(fileno(g_log));
    }
    if (FILE* f = std::fopen(nwii::nx::title::log_file("boot.txt").c_str(), "a")) {
        std::fprintf(f, "%s\n", text);
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
    svcExitProcess();
}

extern "C" bool nwiiu_platform_commit(void* address, uint64_t size) {
    return nwii::nx::window_commit(address, size);
}
namespace nwii::nx {
namespace {
bool arena_commit_hook(void* address, uint64_t bytes) { return window_commit(address, bytes); }
}  // namespace
}  // namespace nwii::nx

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
namespace nwii::nx {
void alloc_track_dump(int);
void lockcensus_note_new(uintptr_t caller);  // nx_malloc_wrap.cpp
}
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
    nwii::nx::lockcensus_note_new(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));  // nxgate census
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
