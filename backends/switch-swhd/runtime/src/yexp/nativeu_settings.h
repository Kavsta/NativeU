// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <string>

namespace nativeu {
// Translate at the configuration boundary. Runtime libraries and previously
// saved profiles still use the original keys. The last assignment wins.
inline std::string runtime_key(const std::string& key) {
    if (key.compare(0, 8, "NATIVEU_") != 0) return key;
    struct Entry { const char* setting; const char* runtime; };
    static constexpr Entry entries[] = {
        {"NATIVEU_ALLOW_CORE3", "YEXP_CORE3"},
        {"NATIVEU_ASYNC_COPY", "WWHD_DK_ASYNC_COPY"},
        {"NATIVEU_ASYNC_COPY_CORE", "WWHD_DK_ASYNC_COPY_CORE"},
        {"NATIVEU_ANISO_GAME", "YEXP_ANISO_GAME"},
        {"NATIVEU_AUDIO_POLL", "YEXP_AUDIO_POLL"},
        {"NATIVEU_AUDIO_PRIO", "YEXP_AUDIO_PRIO"},
        {"NATIVEU_AUDOUT_DRAIN", "YEXP_AUDOUT_DRAIN"},
        {"NATIVEU_AXFX_DRY", "YEXP_AXFX_DRY"},
        {"NATIVEU_AX_ELASTIC", "YEXP_AX_ELASTIC"},
        {"NATIVEU_CLOCK_EXCLUSIVE", "YEXP_CLOCK_EXCLUSIVE"},
        {"NATIVEU_CPU_MHZ", "YEXP_CPU_MHZ"},
        {"NATIVEU_DKSH_PACK", "YEXP_DKSH_PACK"},
        {"NATIVEU_DK_CANON_FETCH", "YEXP_DK_CANON_FETCH"},
        {"NATIVEU_DK_TRANS_AUTO", "YEXP_DK_TRANS_AUTO"},
        {"NATIVEU_DYNRES_60", "YEXP_DYNRES_60"},
        {"NATIVEU_DYNRES_FRAME_MS", "YEXP_DYNRES_FRAME_MS"},
        {"NATIVEU_DYNRES_SAMPLE", "YEXP_DYNRES_SAMPLE"},
        {"NATIVEU_DYNRES_STEADY", "YEXP_DYNRES_STEADY"},
        {"NATIVEU_EXIT_AFTER_S", "YEXP_EXIT_AFTER_S"},
        {"NATIVEU_EXIT_FAIL_WHEN", "YEXP_EXIT_FAIL_WHEN"},
        {"NATIVEU_EXIT_WHEN", "YEXP_EXIT_WHEN"},
        {"NATIVEU_EXPORT_SHADERS", "YEXP_EXPORT_SHADERS"},
        {"NATIVEU_EXP_INDEX", "YEXP_EXP_INDEX"},
        {"NATIVEU_FEEDBACK_REUSE", "YEXP_FEEDBACK_REUSE"},
        {"NATIVEU_FOLLOW_SCREEN", "PMCS_FOLLOW_SCREEN"},
        {"NATIVEU_FSR", "SCBL_FSR"},
        {"NATIVEU_FS_CPAK", "YEXP_FS_CPAK"},
        {"NATIVEU_FS_WUA", "YEXP_FS_WUA"},
        {"NATIVEU_GAMEPAD", "SCBL_GAMEPAD"},
        {"NATIVEU_GAMEPAD_PIP", "YEXP_GAMEPAD_PIP"},
        {"NATIVEU_GAME_DIR", "YEXP_GAME_DIR"},
        {"NATIVEU_GPU_CENSUS", "YEXP_GPU_CENSUS"},
        {"NATIVEU_GPU_DETAIL", "YEXP_GPU_DETAIL"},
        {"NATIVEU_GPU_MHZ", "YEXP_GPU_MHZ"},
        {"NATIVEU_GUARD_UPLOAD", "YEXP_GUARD_UPLOAD"},
        {"NATIVEU_HANDHELD_DETAIL", "YEXP_HANDHELD_DETAIL"},
        {"NATIVEU_HANDHELD_FILTER", "YEXP_HANDHELD_FILTER"},
        {"NATIVEU_HEAP16", "YEXP_PMCS_HEAP16"},
        {"NATIVEU_HUD_DEPTH", "YEXP_HUD_DEPTH"},
        {"NATIVEU_HUD_LOAD", "YEXP_HUD_LOAD"},
        {"NATIVEU_HUD_LOAD_PMU", "YEXP_HUD_LOAD_PMU"},
        {"NATIVEU_IO_BOUNCE", "YEXP_IO_BOUNCE"},
        {"NATIVEU_LATE_FLIP_NOWAIT", "YEXP_LATE_FLIP_NOWAIT"},
        {"NATIVEU_LOADSCREEN", "YEXP_LOADSCREEN"},
        {"NATIVEU_LOAD_BOOST", "YEXP_LOAD_BOOST"},
        {"NATIVEU_LOAD_BOOST_GAP_MS", "YEXP_LOAD_BOOST_GAP_MS"},
        {"NATIVEU_LOG", "YEXP_LOG"},
        {"NATIVEU_LZ", "YEXP_PMCS_LZ"},
        {"NATIVEU_MASK_DETAIL", "YEXP_MASK_DETAIL"},
        {"NATIVEU_MOVIE_ASSETS", "YEXP_MOVIE_ASSETS"},
        {"NATIVEU_MOVIE_QOS", "YEXP_MOVIE_QOS"},
        {"NATIVEU_NO_PCV", "YEXP_NO_PCV"},
        {"NATIVEU_PACE_STATS", "YEXP_PACE_STATS"},
        {"NATIVEU_PACK_REQUIRED", "YEXP_PACK_REQUIRED"},
        {"NATIVEU_PAD_HOTSPOTS", "YEXP_PAD_HOTSPOTS"},
        {"NATIVEU_PAD_MIRROR", "YEXP_PAD_MIRROR"},
        {"NATIVEU_PAD_POINTER", "YEXP_PAD_POINTER"},
        {"NATIVEU_PAD_POINTER_TEST_GYRO", "YEXP_PAD_POINTER_TEST_GYRO"},
        {"NATIVEU_PAD_POPUP", "YEXP_PAD_POPUP"},
        {"NATIVEU_PAD_TOUCH_MARK", "YEXP_PAD_TOUCH_MARK"},
        {"NATIVEU_PORT_SWAPS", "PMCS_PORT_SWAPS"},
        {"NATIVEU_PRESENT_FOLLOW", "YEXP_PRESENT_FOLLOW"},
        {"NATIVEU_PRESENT_PLAIN", "YEXP_PRESENT_PLAIN"},
        {"NATIVEU_PRESENT_TRIM", "YEXP_PRESENT_TRIM"},
        {"NATIVEU_READY_CLOCK", "YEXP_READY_CLOCK"},
        {"NATIVEU_RECT", "YEXP_RECT"},
        {"NATIVEU_REMOTE_FRESH", "YEXP_REMOTE_FRESH"},
        {"NATIVEU_ROUTE", "YEXP_ROUTE"},
        {"NATIVEU_ROUTE_FILES", "YEXP_ROUTE_FILES"},
        {"NATIVEU_ROUTE_PACE_US", "YEXP_ROUTE_PACE_US"},
        {"NATIVEU_RUN_SHOTS", "PMCS_RUN_SHOTS"},
        {"NATIVEU_SAVE_DIR", "YEXP_SAVE_DIR"},
        {"NATIVEU_SERVICE_FLIP", "YEXP_SERVICE_FLIP"},
        {"NATIVEU_SHADER_CAPTURE", "YEXP_SHADER_CAPTURE"},
        {"NATIVEU_SHADER_SPEC", "YEXP_SHADER_SPEC"},
        {"NATIVEU_SHADER_SPEC_DIR", "YEXP_SHADER_SPEC_DIR"},
        {"NATIVEU_SHOT_CHORD", "YEXP_SHOT_CHORD"},
        {"NATIVEU_SINGLE_CHANNEL_REPLICATE", "YEXP_SINGLE_CHANNEL_REPLICATE"},
        {"NATIVEU_SINGLE_SCREEN", "PMCS_SINGLE_SCREEN"},
        {"NATIVEU_SKIP_MOVIE", "YEXP_PMCS_SKIP_MOVIE"},
        {"NATIVEU_SO_CPU", "YEXP_SO_CPU"},
        {"NATIVEU_SO_FAST", "YEXP_SO_FAST"},
        {"NATIVEU_SO_HELPER", "YEXP_SO_HELPER"},
        {"NATIVEU_SO_HELPER_CORE", "YEXP_SO_HELPER_CORE"},
        {"NATIVEU_STATS", "YEXP_STATS"},
        {"NATIVEU_STRICT_MUL", "YEXP_STRICT_MUL"},
        {"NATIVEU_TOUCH_ON_TV", "YEXP_TOUCH_ON_TV"},
        {"NATIVEU_TV", "PMCS_TV"},
        {"NATIVEU_VPAD_TOUCH", "YEXP_VPAD_TOUCH"},
        {"NATIVEU_WATCHDOG_S", "YEXP_WATCHDOG_S"},
        {"NATIVEU_Z24", "YEXP_Z24"},
    };
    for (const auto& entry : entries)
        if (key == entry.setting) return entry.runtime;
    // Explicit namespaces cover all diagnostics, including suffix collisions
    // such as FPS, STATS and CORE3. Unqualified engine keys remain compatible.
    if (key.size() == 8 || key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", 8) != std::string::npos)
        return key;
    static constexpr Entry prefixes[] = {
        {"NATIVEU_ENGINE_", "WWHD_"}, {"NATIVEU_RUNTIME_", "YEXP_"},
        {"NATIVEU_PLATFORM_", "SCBL_"}, {"NATIVEU_TITLE_", "PMCS_"},
    };
    for (const auto& prefix : prefixes) {
        const auto len = std::char_traits<char>::length(prefix.setting);
        if (key.size() > len && key.compare(0, len, prefix.setting) == 0)
            return prefix.runtime + key.substr(len);
    }
    return "WWHD_" + key.substr(8);
}
}  // namespace nativeu
