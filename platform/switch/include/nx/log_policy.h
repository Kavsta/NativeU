// nxproxy (2026-12-23): when does log() touch the SD card? Pure helper (host-tested).
// On the console every flushed write is an SD write (~13 ms for a small append, nxproxy SD model calibration) and an
// fsync ~5 ms, paid by the thread that logs: the render thread did 487 writes + 237 fsyncs by swap 2478 in the SD-model
// proxy run pxS1. Once the 1 s sync thread runs (nx_watchdog.cpp: fflush + fsync of the log every second, and on HOME),
// log() only buffers; before that (boot) it keeps the old rule: flush every line, fsync at most once a second.
// NWIIU_NX_LOG_FLUSH=line keeps the old rule all the time.
#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace nwii::nx::logpolicy {

struct Action { bool flush; bool fsync; };

inline bool force_line(const char* env) { return env != nullptr && std::strcmp(env, "line") == 0; }

// last_sync: tick of the previous fsync done by log() itself (updated when fsync is returned).
inline Action on_line(bool sync_thread_on, bool force_line_flush, uint64_t now, uint64_t& last_sync, uint64_t ticks_per_s) {
    if (sync_thread_on && !force_line_flush) return {false, false};
    const bool fsync = now - last_sync >= ticks_per_s;
    if (fsync) last_sync = now;
    return {true, fsync};
}

// nxboot3: boot breadcrumbs (nx::boot_mark, sdmc:/nxport/yoshi_boot.txt). Before the sync thread runs each mark is
// mkdir + open + write + fflush + fsync + close (survives a reset during boot). Once it runs, the file stays open and
// marks are buffered; the sync thread commits them every second (the 5 s "beat" and swap/pad marks no longer cost the
// render thread ~28 ms of SD time each, run pxC2). Marks that may be the last words of a run still commit inline.
struct BootAction { bool keep_open; bool commit; };

inline bool urgent_mark(const char* stage) {
    if (stage == nullptr) return true;
    for (const char* key : {"NXDONE", "ERROR", "FATAL", "WATCHDOG stall", "abort", "nxabwifi:"})
        if (std::strstr(stage, key) != nullptr) return true;
    return false;
}

inline BootAction on_boot_mark(bool sync_thread_on, bool force_line_flush, const char* stage) {
    if (!sync_thread_on || force_line_flush) return {false, true};
    return {true, urgent_mark(stage)};
}

}  // namespace nwii::nx::logpolicy
