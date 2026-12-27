// nxbest4: one boot-log line naming every active speed/feature word, so a HW log proves what ran.
// Pure logic: the getter is injected (std::getenv on the device, a map in the test).
#pragma once
#include <cstring>
#include <string>

#include "nx/splash.h"

namespace nwii::nx::features {

struct Word { const char* label; const char* env; };

// Order = the line order. Labels are short; the value is printed when it is not plain "1".
inline constexpr Word kWords[] = {
    {"bpe", "NWIIU_HLE_BPE"},
    {"leaf_import", "NWIIU_LEAF_IMPORT"},
    {"hle_leaf", "NWIIU_HLE_LEAF"},
    {"refill", "NWIIU_RENDER_THREAD_REFILL"},
    {"ring", "NWIIU_RENDER_THREAD_RING"},
    {"uni_sparse", "NWIIU_NX_UNIFORM_SPARSE"},
    {"uni_hash", "NWIIU_NX_UNIFORM_HASH"},
    {"uni_cached", "NWIIU_NX_UNIFORM_CACHED"},
    {"xfer_cached", "NWIIU_NX_XFER_CACHED"},
    {"cmd_cached", "NWIIU_NX_CMD_CACHED"},  // nxdrawfast
    {"state_reuse", "NWIIU_NX_STATE_REUSE"},  // nxdrawfast
    {"uni_reuse", "NWIIU_NX_UNIFORM_REUSE"},  // nxdrawfast
    {"draw_stages", "NWIIU_NX_DRAW_STAGES"},  // nxdrawfast
    {"membench", "NWIIU_NX_MEMBENCH"},  // nxdrawfast
    {"resident_index", "NWIIU_RESIDENT_INDEX"},
    {"draw_memo", "NWIIU_SHADER_DRAW_MEMO"},
    {"uni_bulk", "NWIIU_UNIFORM_BULK"},
    {"load_boost", "NWIIU_NX_LOAD_BOOST"},
    {"load_block", "NWIIU_LOAD_BLOCK"},
    {"rewrites", "NWIIU_REWRITES"},
    {"pad_latch", "NWIIU_PAD_LATCH_FRAMES"},
    {"window", "NWIIU_NX_GUEST_WINDOW"},
    {"granule_kb", "NWIIU_NX_WINDOW_GRANULE_KB"},
    {"dl_orphan", "NWIIU_DL_RERECORD_ORPHAN"},  // nxrerec
    {"zfill_skip", "NWIIU_NX_ZFILL_SKIP"},  // nxzfill
    {"dl_memo", "NWIIU_NX_DL_MEMO"},  // nxL3
    {"zero_ring", "NWIIU_NX_UNIFORM_ZERO_RING"},  // nxrcpu2
    {"regspan", "NWIIU_NX_UNIFORM_REGSPAN"},  // nxregspan
    {"uni_inplace", "NWIIU_NX_UNIFORM_INPLACE"},  // nxL1A
    {"sparse_nohash", "NWIIU_NX_UNIFORM_SPARSE_NOHASH"},  // nxL1A
    {"shader_bulk", "NWIIU_NX_SHADER_BULK"},  // nxF3a
    {"dl_xfer", "NWIIU_NX_DL_XFER"},  // nxrbr0
    {"draw_packet", "NWIIU_NX_DRAW_PACKET"},  // nxrbr0
    {"snap_targets", "NWIIU_NX_SNAP_TARGETS"},  // nxrbr0
    {"splash", "NWIIU_SPLASH"},
    {"target_fps", "NWIIU_NX_TARGET_FPS"},
    {"audio", "NWIIU_NX_AUDIO"},
    {"plan", "NWIIU_NX_PLAN"},
    {"bench", "NWIIU_BENCH"},
    {"pinned_entry", "NWIIU_PINNED_ENTRY"},
    {"cpu_test_mhz", "NWIIU_NX_CPU_TEST_MHZ"},  // nxcpuclk
    {"gpu_boost", "NWIIU_NX_GPU_BOOST"},  // nxclocks
    {"mem_boost", "NWIIU_NX_MEM_BOOST"},
    {"gpu_mhz", "NWIIU_NX_GPU_MHZ"},
    {"gpu_when", "NWIIU_NX_GPU_WHEN"},
};

// "features: bpe leaf_import ring=1024 ... | off: uni_hash ..." ; a word is on when set and not "0"/"".
// Splash is forced off by the shim in scripted runs (splash::scripted_run): shown as splash(off:scripted).
// nxpin5: `codegen` = the build's codegen tag (-DNWIIU_NX_CODEGEN_TAG=..., e.g. "tiers" / "tiers+pinned"), printed first
// as "codegen=<tag>" so a HW log names the NRO's code flavour; empty = not printed (line unchanged).
template <class Get>
std::string line(Get get, const char* codegen = "") {
    std::string on = "features:", off;
    if (codegen && *codegen) { on += " codegen="; on += codegen; }
    const bool rig = splash::scripted_run(get);
    for (const Word& w : kWords) {
        const char* v = get(w.env);
        const bool set = v && *v && std::strcmp(v, "0") != 0;
        if (!set) { off += ' '; off += w.label; continue; }
        on += ' '; on += w.label;
        if (std::strcmp(w.label, "splash") == 0 && rig) { on += "(off:scripted)"; continue; }
        if (std::strcmp(v, "1") != 0) { on += '='; on += v; }
    }
    return on + " | off:" + off;
}

// nxpsq0: recompiler options baked into the generated blocks (registry.cpp's nwiiu_codegen_words, a weak
// reference: null for an export without such options). " | codegen: psq_gqr0", or "" when there are none.
inline std::string codegen_suffix(const char* words) {
    return words && *words ? std::string(" | codegen: ") + words : std::string();
}

}  // namespace nwii::nx::features
