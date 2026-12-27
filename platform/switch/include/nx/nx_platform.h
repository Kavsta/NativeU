// nxm1: Horizon (libnx) platform layer of the NativeU runtime.
#pragma once

#include "nx/title_paths.h"
#include <cstdio>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace nwii::nx {

// Log line to svcOutputDebugString (Ryujinx log), stdout and sdmc:/nxport/<name>_log.txt once log_open ran.
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// nxdrawfast NWIIU_NX_MEMBENCH (nx_membench.cpp): deko3d small-copy bench before the guest; true = end the launch.
bool membench_run_from_env();
void log_open(const char* path);
void log_close();
// nxperf: also print every log line to stderr (set when stdout/stderr are an nxlink socket: `nxlink -s`).
void log_echo(bool on);
// nxperf: USB-C log channel (libnx usbComms bulk, VID 057E PID 3000, vendor-class interface 0). Every log line is also
// queued (bounded, oldest dropped) for a writer thread; the laptop side is tools/nxusb_log.py. Never blocks the game
// when no host is attached. NWIIU_NX_USBLOG=1 in env.txt enables it (nx_main). Returns false if usbComms failed.
bool log_usb_start();
// nxhwdbg: boot breadcrumb (nx/boot_log.h): one line appended to sdmc:/nxport/<slug>_boot.txt, then fflush + fsync +
// close, so it is on the card even if the console resets right after. NWIIU_NX_BOOTLOG=0 turns it off. `full` adds
// the system resource + alias region sizes. Safe before main (static constructors) and from any thread.
void boot_mark(const char* stage, bool full = false);
void boot_markf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// K=V lines from a text file into the process environment (the runtime reads NWIIU_* via getenv).
int load_env_file(const char* path);
// Lines read from sdmc:/switch/nxport-<slug>/env.txt by the priority-101 constructor (-1 = no file).
int early_env_lines();
const char* profile_line();  // nxpicker: the chosen profile and its sha, "" without one

enum class WindowMode : int {
    none = 0,     // no window: memory.cpp uses its page-table store from the libnx heap
    lazy = 1,     // alias-region window, 2 MiB granules committed on first touch (exception handler)
    eager = 2,    // alias-region window, granules committed by commit() only (touching others faults)
};

struct WindowStats {
    uintptr_t base{};
    uint64_t size{};
    WindowMode mode{WindowMode::none};
    uint64_t committed_bytes{};
    uint64_t lazy_faults{};
    uint64_t commit_failures{};
    // nxmem: backend (false = svcMapPhysicalMemory in the alias region, true = heap aliased as code memory),
    // svcMapProcessCodeMemory pieces, heap slab bytes held for backing, commit policy touch.
    bool codemem{};
    uint64_t pieces{};
    uint64_t backing_reserved{};
    bool on_touch{};
    uint64_t granule{};  // nxwindow: commit granule bytes
    // nxfaultheap: commit policy hybrid; host-only ranges (memory_commit.h): their size and the committed granule
    // bytes that overlap them (granules straddling a range edge count whole).
    bool hybrid{};
    uint64_t host_only_bytes{};
    uint64_t host_only_committed{};
};

// Policy for the next window reservation (NWIIU_NX_WINDOW=none|lazy|eager, read by mmap()).
WindowMode window_mode_from_env();
WindowStats window_stats();
// Explicit commit of a window range (eager mode, or to pre-fault a range in lazy mode).
bool window_commit(const void* address, uint64_t size);

struct MemoryTotals {
    uint64_t total{}, used{}, heap_region{}, alias_region{}, system_resource{};
};
MemoryTotals memory_totals();
// nxrcpu NWIIU_RCPU_MALLINFO_S: newlib mallinfo(), walked at most once per period (0/unset = every call).
struct HeapInfo {
    uint64_t arena{}, uordblks{}, fordblks{};
};
HeapInfo heap_info();
// nxfmcover: the last value any heap_info() walk produced (never walks; zeros before the first walk). For the render
// thread's fmalloc: line: hw55 profile, the line's own mallinfo() was the render thread's __malloc_update_mallinfo
// (1-3 ms/f average = one long heap walk under the malloc lock every 300 swaps).
HeapInfo heap_info_cached();

// nxm4: track live operator-new blocks >= 64 KiB by call site (NWIIU_NX_ALLOCTRACK=1) and log the top sites.
void alloc_track_enable();

// nxspeed: pin host threads by role (runtime/thread_role.h) from NWIIU_NX_CORES ("G,R,W", default "0,1,2",
// "off" = leave every thread on the default core 0). Installs the hook; returns false when pinning is off.
bool install_thread_roles();
// nxcore3 (NWIIU_NX_PLAN=c3bg applied): background threads (profiler) go to core 3.
bool plan_c3bg_active();
// nxcore3nsp: the probe said core 3 may be used (bit in the process mask AND svcSetThreadCoreMask accepted it).
bool core3_usable();
// nxabwifi: change a LIVE word (nx/ab_proto.h kLiveWords) at run time; false + why when refused / failed.
bool live_set_word(const char* key, const char* value, char* why, size_t n);
// nxabwifi: NWIIU_NX_ABSRV=1 debug server (src/nx_absrv.cpp); absrv_note_present from the present path.
void absrv_start();
void absrv_stop();
void absrv_note_present(uint64_t tick);
// nxnetdbg NWIIU_NX_NETDBG=1 (nx/netdbg.h, src/nx_absrv.cpp; implies the server): netdbg_push mirrors one log line into
// the lock-free ring (one relaxed load when off); netdbg_set_memory hands the server the runtime::GuestMemory for
// read-only PEEK / WATCH (nullptr before the Machine goes); netdbg_word = the word is on.
void netdbg_push(const char* line);
// nxlive49 SHOT: the server wants a picture (one relaxed load); the present loop hands the RGBA read-back over.
bool netdbg_shot_wanted();
void netdbg_shot_put(std::vector<uint8_t>&& rgba, uint32_t w, uint32_t h);
void netdbg_set_memory(const void* guest_memory);
bool netdbg_word();
// nxnetdbg: true when [p, p+n) is outside the guest window or every window granule it touches is committed already
// (lock-free; never commits, so a debug read cannot fault memory in).
bool window_resident(const void* p, uint64_t n);
// nxbest3: the role/core/mask/priority table (logged at the first swap and at swap 300), the guest's priority step
// after the first swap (NWIIU_NX_GUEST_PRIO, nx/thread_plan.h), and the handles the profiler samples.
void log_thread_table(const char* when);
void promote_guest_after_first_swap();
uint32_t guest_thread_handle();
uint32_t render_thread_handle();
uint32_t c0_thread_handle();  // nxc0prof: Cafe core 0 worker (0 = cooperative / not started)
uint32_t audio_thread_handle();  // nxbench: the audio pump (0 = audio off)
// nxproxy: Switch SD-card cost model (NWIIU_NX_SD_MODEL=census|1, nx/sd_model.h, nx_sd_model.cpp). install() wraps the
// sdmc devoptab (from ctor101, right after env.txt); report() logs the per-thread-role census (every 300 swaps, at exit).
void sd_model_install();
bool sd_model_on();
void sd_model_report(const char* when);
// nxbest3: on-console sampling profiler (NWIIU_NX_PROF=1, nx_prof.cpp): start once the threads exist; prof_swap(n)
// per present asks for a prof.tsv window every NWIIU_NX_PROF_EVERY swaps.
void prof_start();
void prof_swap(uint64_t swap);
void prof_stop();  // nxfix2: stop + join the profiler thread
void alloc_track_dump(int top_sites);
// nxpadref: fflush + fsync of yoshi_log, stderr, stdout and every registered file (bench.csv); the sync thread calls
// it once a second and the applet focus hook on HOME (nx_watchdog.cpp). register_sync_file(nullptr) is a no-op.
void log_sync();
// nxproxy: called once the sync thread runs; from then on log() only buffers (nx/log_policy.h).
void log_sync_thread_started();
void log_sync_thread_stopped();  // nxboot3: ordered shutdown joined the sync thread
void register_sync_file(std::FILE* f);
// nxpadref: watchdog + overlay updater + sync thread (nx/watchdog.h). machine = const runtime::Machine*.
void watchdog_start(const void* machine);
void watchdog_stop();  // nxfix2: stop + join the watchdog/sync threads (call before the Machine is destroyed)
void watchdog_beat(const char* stage, uint64_t executed);

}  // namespace nwii::nx
