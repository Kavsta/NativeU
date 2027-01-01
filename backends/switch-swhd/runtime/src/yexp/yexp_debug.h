// SPDX-License-Identifier: MPL-2.0
// (swhd-base release defaults) The diagnostic words this runtime reads, and the boot line that says whether any is on:
// "[yexp] debug=off" for a player run, else "[yexp] debug=on: WORD=value,..." (a release smoke run asserts debug=off).
// Every diagnostic is OFF unless its word is set: tools/swhdbase/test_release_defaults.py checks that no built-in default
// table turns one on and that this list covers every diagnostic word compiled into the NRO.
#pragma once
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace yexpdebug {
// words that turn on a statistic, log, sampler, profiler, trace, dump, capture, probe, census, test hook, watchdog
// change, the remote-test agent or an automated route (any value but "" and "0" is on)
inline constexpr const char* kDiagWords[] = {
    "YEXP_LOG",  // the full file log in a player build (it keeps the boot lines and errors only)
    "PMCS_RUN_SHOTS", "SCBL_AB_TRACE", "SCBL_COUNT_INVALIDATE", "SCBL_EVTRACE_AT", "SCBL_FPS", "SCBL_PROFILE",
    "SCBL_SHOW_FPS", "SCBL_STATS", "SCBL_TRACE_SURFACES", "WWHD_AUDIO_DUMP", "WWHD_AUDIO_MODE_TRACE",
    "WWHD_AX_GAMEPAD_TRACE", "WWHD_AX_STATS", "WWHD_CRASH_GUEST_MEMORY", "WWHD_DEBUG_FRAME_MS",
    "WWHD_DK_CAPTURE_ALL_TEXTURES", "WWHD_DK_IMAGE_TRACE", "WWHD_DK_TRACE_FRAMES", "WWHD_DK_TRACE_TARGET",
    "WWHD_DK_TRACE_TARGET_CAPTURES", "WWHD_DUMP_FRAMES", "WWHD_DUMP_TARGETS", "WWHD_DUMP_TEXTURES", "WWHD_FONT_LOG",
    "WWHD_FPS", "WWHD_GX2_SUBMITTED_STATS", "WWHD_LOG_FLIP_PACING", "WWHD_LOG_LONGWAIT", "WWHD_LOG_SLOW_SWAP",
    "WWHD_LOG_VSYNC", "WWHD_MAIN_SAMPLER", "WWHD_NAN_PROBE", "WWHD_NO_WATCHDOG", "WWHD_PERF_METRICS_DEBUG",
    "WWHD_PROFILE", "WWHD_SCHED_STATS", "WWHD_SHADER_MANIFEST_DUMP", "WWHD_SOUND_TRACE", "WWHD_STUDY_NO_PCV",
    "WWHD_SYNC_STATS", "WWHD_TEST_CAPTURE_LOAD_COUNTER", "WWHD_TEST_CAPTURE_LOAD_STEP", "WWHD_TEST_FIXED_SEED",
    "WWHD_TEST_GAME_LOAD_MS", "WWHD_TEST_HANG_AT", "WWHD_TEST_RENDER_LOAD_MS", "WWHD_THREAD_DUMP", "WWHD_TICK_STATS",
    "WWHD_TRACE_FLIPS", "WWHD_TRACE_FUNCS", "WWHD_TRACE_MSG", "WWHD_TRACE_RDV", "WWHD_TRACE_SWAP", "WWHD_TRACE_VOICE",
    "WWHD_VK_STATS", "WWHD_WATCH", "WWHD_WATCH_MEM", "YEXP_DRAWPROF", "YEXP_EXIT_AFTER_FILE", "YEXP_EXIT_AFTER_S",
    "YEXP_EXIT_FAIL_WHEN", "YEXP_EXIT_WHEN",
    "YEXP_EXPORT_SHADERS", "YEXP_FRESH_DRYRUN", "YEXP_GPU_CENSUS", "YEXP_CENSUS_SPLIT", "YEXP_HITCH_AT_FILE", "YEXP_HITCH_MS",
    "YEXP_HEAPIDX_STATS", "YEXP_HEAPIDX_VERIFY", "YEXP_HUD_LOAD", "YEXP_JUMP_PROBE", "YEXP_NATIVE_COUNT", "YEXP_NEXT_LOAD", "YEXP_PACE_STATS", "YEXP_PACK_REQUIRED", "YEXP_PAD_POINTER_TEST_GYRO",
    "YEXP_PM4_DUMP",
    "YEXP_PROF_AT_FILE", "YEXP_PROF_AT_SWAP", "YEXP_PROF_EVENTS", "YEXP_REMOTE_FRESH", "YEXP_ROUTE",
    "YEXP_SHADER_CAPTURE", "YEXP_SHADER_CENSUS", "YEXP_SHOT_AT_S", "YEXP_SHOT_CHORD", "YEXP_SO_DIAG", "YEXP_STATS", "YEXP_STATS_IMPORTS",
    "YEXP_TEST_KEYS", "YEXP_TONGUE_PROBE", "YEXP_TRACE_POLL", "YEXP_UNIMPL_CONTINUE", "YEXP_VSYNC_DIAG",
    "YEXP_WATCHDOG_S",
};
// speed words whose value 2 is a verify mode (every use is checked against the reference path: slow)
inline constexpr const char* kVerifyWords[] = {"YEXP_SO_AOT", "YEXP_SO_WHOLE", "YEXP_IDX_PERSIST", "YEXP_VTX_PERSIST",
                                               "YEXP_IDX_KEEP"};

inline bool on(const char* v) { return v && *v && std::strcmp(v, "0") != 0; }

// "debug=off", or "debug=on: A=1,B=x" (diagnostic words set, verify modes asked) in list order
template <class Get>
std::string summary(Get get) {
    std::string on_list;
    const auto add = [&](const char* k, const char* v) {
        on_list += on_list.empty() ? "" : ",";
        on_list += std::string(k) + "=" + v;
    };
    for (const char* k : kDiagWords)
        if (const char* v = get(k); on(v)) add(k, v);
    for (const char* k : kVerifyWords)
        if (const char* v = get(k); v && std::strcmp(v, "2") == 0) add(k, v);
    return on_list.empty() ? "debug=off" : "debug=on: " + on_list;
}

// the boot marker: "[yexp] build=release debug=off" in a player build with nothing on
template <class Get>
std::string boot_marker(Get get, bool dev_tools) {
    return std::string("[yexp] build=") + (dev_tools ? "dev" : "release") + " " + summary(get);
}

// ---- the file log's level (platform/core_switch.cpp's sink asks keep() for every line)
// -1 = boot (every line, until the words are read), 0 = quiet (error lines only), 1 = full.
// A player build is quiet after boot unless YEXP_LOG=1; a developer build is full unless YEXP_LOG=0.
inline std::atomic<int> g_log_mode{-1};
inline int log_mode_from(const char* v, bool dev_tools) {
    if (v && *v) return std::strcmp(v, "0") != 0 ? 1 : 0;
    return dev_tools ? 1 : 0;
}
inline bool is_error_line(const char* l, size_t n) {
    static constexpr const char* kTokens[] = {"FATAL", "fatal", "ERROR", "error", "failed", "abort", "crash",
                                              "WARNING", "unimplemented", "out of memory", "debug=on"};
    const std::string_view line(l, n);
    for (const char* t : kTokens)
        if (line.find(t) != std::string_view::npos) return true;
    return false;
}
inline bool keep_log_line(const char* l, size_t n) {
    const int m = g_log_mode.load(std::memory_order_relaxed);
    return m != 0 || is_error_line(l, n);
}
}  // namespace yexpdebug
