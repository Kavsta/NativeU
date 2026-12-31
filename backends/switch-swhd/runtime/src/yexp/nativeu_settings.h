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
        {"NATIVEU_AUDIO_GAMEPAD_VOLUME", "WWHD_AUDIO_GAMEPAD_VOLUME"},
        {"NATIVEU_AUDIO_POLL", "YEXP_AUDIO_POLL"},
        {"NATIVEU_AUDIO_VOLUME", "WWHD_AUDIO_VOLUME"},
        {"NATIVEU_AX_ELASTIC", "YEXP_AX_ELASTIC"},
        {"NATIVEU_AX_STATS", "WWHD_AX_STATS"},
        {"NATIVEU_CAPTURE", "WWHD_CAPTURE"},
        {"NATIVEU_DKSH_PACK", "YEXP_DKSH_PACK"},
        {"NATIVEU_DK_DEPTH_COMPRESSION", "WWHD_DK_DEPTH_COMPRESSION"},
        {"NATIVEU_DK_GPU_PASSES", "WWHD_DK_GPU_PASSES"},
        {"NATIVEU_DK_RT_COMPRESSION", "WWHD_DK_RT_COMPRESSION"},
        {"NATIVEU_DK_SHADER_BUDGET", "WWHD_DK_SHADER_BUDGET"},
        {"NATIVEU_DK_SKIP_TV", "WWHD_DK_SKIP_TV"},
        {"NATIVEU_DK_SUBMIT_DRAWS", "WWHD_DK_SUBMIT_DRAWS"},
        {"NATIVEU_DK_UF_CACHE", "WWHD_DK_UF_CACHE"},
        {"NATIVEU_DYNAMIC_RES", "WWHD_DYNAMIC_RES"},
        {"NATIVEU_DYNRES_SAMPLE", "YEXP_DYNRES_SAMPLE"},
        {"NATIVEU_DYNRES_STEADY", "YEXP_DYNRES_STEADY"},
        {"NATIVEU_EXIT_AFTER_S", "YEXP_EXIT_AFTER_S"},
        {"NATIVEU_EXIT_FAIL_WHEN", "YEXP_EXIT_FAIL_WHEN"},
        {"NATIVEU_EXIT_WHEN", "YEXP_EXIT_WHEN"},
        {"NATIVEU_EXP_INDEX", "YEXP_EXP_INDEX"},
        {"NATIVEU_FEEDBACK_REUSE", "YEXP_FEEDBACK_REUSE"},
        {"NATIVEU_FOLLOW_SCREEN", "PMCS_FOLLOW_SCREEN"},
        {"NATIVEU_FPS", "WWHD_FPS"},
        {"NATIVEU_FSR", "SCBL_FSR"},
        {"NATIVEU_GAMEPAD", "SCBL_GAMEPAD"},
        {"NATIVEU_GAME_DIR", "YEXP_GAME_DIR"},
        {"NATIVEU_GPU_CENSUS", "YEXP_GPU_CENSUS"},
        {"NATIVEU_GPU_DETAIL", "YEXP_GPU_DETAIL"},
        {"NATIVEU_GUARD_UPLOAD", "YEXP_GUARD_UPLOAD"},
        {"NATIVEU_HANDHELD_DETAIL", "YEXP_HANDHELD_DETAIL"},
        {"NATIVEU_HANDHELD_FILTER", "YEXP_HANDHELD_FILTER"},
        {"NATIVEU_HEAP16", "YEXP_PMCS_HEAP16"},
        {"NATIVEU_HUD_LOAD", "YEXP_HUD_LOAD"},
        {"NATIVEU_IO_BOUNCE", "YEXP_IO_BOUNCE"},
        {"NATIVEU_LATE_FLIP_NOWAIT", "YEXP_LATE_FLIP_NOWAIT"},
        {"NATIVEU_LOG_FILE", "WWHD_LOG_FILE"},
        {"NATIVEU_LZ", "YEXP_PMCS_LZ"},
        {"NATIVEU_MAIN_SAMPLER", "WWHD_MAIN_SAMPLER"},
        {"NATIVEU_MASK_DETAIL", "YEXP_MASK_DETAIL"},
        {"NATIVEU_MOVIE_ASSETS", "YEXP_MOVIE_ASSETS"},
        {"NATIVEU_MOVIE_QOS", "YEXP_MOVIE_QOS"},
        {"NATIVEU_NO_PCV", "YEXP_NO_PCV"},
        {"NATIVEU_PORT_SWAPS", "PMCS_PORT_SWAPS"},
        {"NATIVEU_PROFILE", "WWHD_PROFILE"},
        {"NATIVEU_READY_CLOCK", "YEXP_READY_CLOCK"},
        {"NATIVEU_RECT", "YEXP_RECT"},
        {"NATIVEU_REMOTE_FRESH", "YEXP_REMOTE_FRESH"},
        {"NATIVEU_RES_SCALE", "WWHD_RES_SCALE"},
        {"NATIVEU_ROUTE", "YEXP_ROUTE"},
        {"NATIVEU_RUN_SHOTS", "PMCS_RUN_SHOTS"},
        {"NATIVEU_SAVE_DIR", "YEXP_SAVE_DIR"},
        {"NATIVEU_SERVICE_FLIP", "YEXP_SERVICE_FLIP"},
        {"NATIVEU_SHOT_CHORD", "YEXP_SHOT_CHORD"},
        {"NATIVEU_SINGLE_CHANNEL_REPLICATE", "YEXP_SINGLE_CHANNEL_REPLICATE"},
        {"NATIVEU_SINGLE_SCREEN", "PMCS_SINGLE_SCREEN"},
        {"NATIVEU_SKIP_MOVIE", "YEXP_PMCS_SKIP_MOVIE"},
        {"NATIVEU_STATS", "YEXP_STATS"},
        {"NATIVEU_STRICT_MUL", "YEXP_STRICT_MUL"},
        {"NATIVEU_TV", "PMCS_TV"},
        {"NATIVEU_WATCHDOG_S", "YEXP_WATCHDOG_S"},
        {"NATIVEU_Z24", "YEXP_Z24"},
    };
    for (const auto& entry : entries)
        if (key == entry.setting) return entry.runtime;
    return key;
}
}  // namespace nativeu
