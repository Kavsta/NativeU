#pragma once

#include <cstdlib>
#include <initializer_list>

namespace nwii::runtime {
// Apply before constructing the machine. Respect explicit user/debug overrides.
inline void configure_mp10() {
    for (auto key : {"NWIIU_VIRTUAL_WIIMOTE", "NWIIU_ALARM_FIRE",
                     "NWIIU_RASTER_STATE", "NWIIU_SCHED_INDEX",
                     "NWIIU_GPU_RESIDENT_BUFFERS", "NWIIU_VTX_CACHE",
                     "NWIIU_SCAN_ASYNC", "NWIIU_GMEM_FAST", "NWIIU_BLOCK_CHAIN",
                     "NWIIU_SCAN_LAYOUT", "NWIIU_GEOMETRY_HASH4",
                     "NWIIU_GPU_MERGE_PASSES", "NWIIU_TEX_SRGB", "NWIIU_SCAN_SRGB"}) {
        setenv(key, "1", 0);
    }
    setenv("NWIIU_CORE_BUDGET", "1", 0);
    setenv("NWIIU_GPU_REUSE_BINDINGS", "1", 0);
    setenv("NWIIU_EVENT_COALESCE", "1", 0);
    setenv("NWIIU_VTX_INTERN", "1", 0);
    setenv("NWIIU_SCAN_DEFER_LATEST", "1", 0);
    setenv("NWIIU_SCAN_SKIP_DRC", "1", 0);
    setenv("NWIIU_BATCH_FLUSH", "96", 0);
    setenv("NWIIU_WINDOW_TITLE", "NativeU - Mario Party 10", 0);
#ifdef NWIIU_ENABLE_METAL
    setenv("NWIIU_MSL_SCALAR_REGS", "1", 0);
    setenv("NWIIU_RESIDENT_SLAB", "1", 0);
    setenv("NWIIU_SCAN_STREAMING", "1", 0);
    setenv("NWIIU_GPU_BACKEND", "metal", 0);
    setenv("NWIIU_MP10_PREWARM", "1", 0);
    setenv("NWIIU_GPU_DEBUG", "0", 0);
#endif
}
} // namespace nwii::runtime
