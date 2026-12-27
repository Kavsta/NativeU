#pragma once
// nximports (2026-12-25) NWIIU_NX_AX_UNGATED=1 (default off): reviewed AX voice setters / getters run without the
// big HLE gate, under CafeRuntime's AX lock only (fablewaits design D).
//
// Every AX import is already wrapped in the AX lock (register_handler, nxcbgate); the word forces that lock on
// (register_imports) even with NWIIU_CB_UNGATED off, so the gated AX host work (callback stage mix, capture) and an
// ungated voice call never overlap. Lock order stays gate -> AX lock: these handlers never take the gate.
//
// Reviewed list: each handler touches only the voice host state (ax_voices_, ax_decode_reset_, both AX-lock
// state), the voice's guest block and its own guest argument structs; never blocks, reschedules, queues a callback,
// touches the scheduler, the audio frame ring or Gx2Runtime. NOT on it: acquire / free (voice pool), callback
// registration, AXInit / AXQuit, aux / device / upsample state, AXUser* (protect depth).
//
// Needs the lean import path or the full path without HLE trace / startup trace; the lean path also needs the import
// cache (NWIIU_GX2_LEAN import bit) or NWIIU_NX_IMPORT_SLOTS.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime::axungated {

inline bool free_import(std::string_view module, std::string_view symbol) {
    if (module != "snd_core" && module != "sndcore2") return false;
    static constexpr std::string_view kList[] = {
        "AXSetVoiceOffsets", "AXGetVoiceOffsets", "AXCheckVoiceOffsets", "AXGetVoiceCurrentOffsetEx",
        "AXGetVoiceLoopCount", "AXSetVoiceEndOffsetEx", "AXSetVoiceEndOffset", "AXSetVoiceLoopOffsetEx",
        "AXSetVoiceLoopOffset", "AXSetVoiceSamplesAddr", "AXSetVoiceVeDelta", "AXSetVoiceLoop",
        "AXSetVoiceState", "AXSetVoiceType", "AXSetVoicePriority", "AXSetVoiceMixerSelect",
        "AXSetVoiceDeviceMix", "AXSetVoiceVe", "AXSetVoiceSrc", "AXSetVoiceSrcRatio", "AXSetVoiceAdpcm",
        "AXSetVoiceAdpcmLoop", "AXVoiceBegin", "AXVoiceEnd", "AXVoiceIsProtected",
    };
    for (const auto s : kList)
        if (s == symbol) return true;
    return false;
}

// -1 = follow NWIIU_NX_AX_UNGATED, 0 = off, 1 = on (tests; set before the Machine is built).
inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
inline bool enabled() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_AX_UNGATED");
        return v != nullptr && v[0] == '1' && v[1] == '\0';
    }();
    return on;
}
// Imports run without the gate (census, tests).
inline std::atomic<uint64_t>& calls() {
    static std::atomic<uint64_t> v{0};
    return v;
}
// tests only (negative control): the word does not force the AX lock on.
inline std::atomic<bool>& no_lock_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

}  // namespace nwii::runtime::axungated
