// nxm1: Horizon (libnx) platform layer of the NativeU runtime.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nwii::nx {

// Log line to svcOutputDebugString (Ryujinx log), stdout and sdmc:/nxport/<name>_log.txt once log_open ran.
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void log_open(const char* path);
void log_close();
// nxperf: also print every log line to stderr (set when stdout/stderr are an nxlink socket: `nxlink -s`).
void log_echo(bool on);
// nxperf: USB-C log channel (libnx usbComms bulk, VID 057E PID 3000, vendor-class interface 0). Every log line is also
// queued (bounded, oldest dropped) for a writer thread; the laptop side is tools/nxusb_log.py. Never blocks the game
// when no host is attached. NWIIU_NX_USBLOG=1 in env.txt enables it (nx_main). Returns false if usbComms failed.
bool log_usb_start();

// K=V lines from a text file into the process environment (the runtime reads NWIIU_* via getenv).
int load_env_file(const char* path);
// Lines read from sdmc:/switch/nxport-yoshi/env.txt by the priority-101 constructor (-1 = no file).
int early_env_lines();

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

// nxm4: track live operator-new blocks >= 64 KiB by call site (NWIIU_NX_ALLOCTRACK=1) and log the top sites.
void alloc_track_enable();

// nxspeed: pin host threads by role (runtime/thread_role.h) from NWIIU_NX_CORES ("G,R,W", default "0,1,2",
// "off" = leave every thread on the default core 0). Installs the hook; returns false when pinning is off.
bool install_thread_roles();
void alloc_track_dump(int top_sites);

}  // namespace nwii::nx
