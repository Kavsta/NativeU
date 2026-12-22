// nxm1: Horizon (libnx) platform layer of the NativeU runtime.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nwii::nx {

// Log line to svcOutputDebugString (Ryujinx log), stdout and sdmc:/nxport/<name>_log.txt once log_open ran.
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void log_open(const char* path);
void log_close();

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

}  // namespace nwii::nx
