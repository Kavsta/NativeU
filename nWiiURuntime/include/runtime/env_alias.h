#pragma once
// macbench (2026-12-25): generic names for shared-runtime words that were born on the Switch line with an
// NWIIU_NX_ prefix. The code behind them is plain runtime C++ and runs on every platform; only the name said "NX".
// NWIIU_<X>=v sets NWIIU_NX_<X>=v when the NX name is unset (the NX name wins). Nothing set = no change.
// Switch-only words (clocks, FASTMALLOC, deko3d range binding, quantum, plan, window commit) get no alias.
#include <cstddef>
#include <cstring>

namespace nwii::runtime::envalias {

struct Row {
    const char* generic;
    const char* nx;
};

#define NWIIU_ENV_ALIAS(x) {"NWIIU_" #x, "NWIIU_NX_" #x}
inline constexpr Row kRows[] = {
    // draw / render thread
    NWIIU_ENV_ALIAS(DRAW_DELTA), NWIIU_ENV_ALIAS(DRAW_DELTA_STATE), NWIIU_ENV_ALIAS(DRAW_DELTA_TEX),
    NWIIU_ENV_ALIAS(DRAW_PACKET), NWIIU_ENV_ALIAS(PKT_STABLE), NWIIU_ENV_ALIAS(RESOLVE_AHEAD),
    NWIIU_ENV_ALIAS(RENDER_ARENA), NWIIU_ENV_ALIAS(SHADER_BULK), NWIIU_ENV_ALIAS(SNAP_TARGETS),
    NWIIU_ENV_ALIAS(ZFILL_SKIP), NWIIU_ENV_ALIAS(UNIFORM_INPLACE), NWIIU_ENV_ALIAS(RENDER_SCALE),
    // GX2 capture / display lists
    NWIIU_ENV_ALIAS(GX2_OFFGATE), NWIIU_ENV_ALIAS(GX2_REC_ARENA), NWIIU_ENV_ALIAS(DL_MEMO), NWIIU_ENV_ALIAS(DL_XFER),
    NWIIU_ENV_ALIAS(GEN), NWIIU_ENV_ALIAS(GEN_KINDS), NWIIU_ENV_ALIAS(GEN_INVAL), NWIIU_ENV_ALIAS(GEN_SHIFT),
    // gate / scheduler / guest cores
    NWIIU_ENV_ALIAS(MEM_UNGATED), NWIIU_ENV_ALIAS(MUTEX_THIN), NWIIU_ENV_ALIAS(SYNC_DIRECT),
    NWIIU_ENV_ALIAS(EXIT_FAST), NWIIU_ENV_ALIAS(SMALLCPY), NWIIU_ENV_ALIAS(RDV_DIRECT), NWIIU_ENV_ALIAS(ROUND_FAST),
    NWIIU_ENV_ALIAS(SYNC_CB_INLINE), NWIIU_ENV_ALIAS(RENDEZVOUS_SPIN), NWIIU_ENV_ALIAS(TLS_CACHE),
    NWIIU_ENV_ALIAS(IDLE_SPIN), NWIIU_ENV_ALIAS(IDLE_SPIN_W0), NWIIU_ENV_ALIAS(WAKE_LEAN),
    // audio / pacing
    NWIIU_ENV_ALIAS(AUDIO_OFFLOAD), NWIIU_ENV_ALIAS(CADENCE),
};
#undef NWIIU_ENV_ALIAS

struct Table {
    const Row* b;
    const Row* e;
    const Row* begin() const { return b; }
    const Row* end() const { return e; }
};
inline Table table() { return {kRows, kRows + sizeof(kRows) / sizeof(kRows[0])}; }

inline bool is_alias(const char* name) {
    for (const auto& r : table())
        if (std::strcmp(r.generic, name) == 0) return true;
    return false;
}

// Returns how many NX names were set. `get` = getenv-like, `set` = setenv-like.
template <class Get, class Set>
inline size_t apply(Get&& get, Set&& set) {
    size_t n = 0;
    for (const auto& r : table()) {
        const char* v = get(r.generic);
        if (v == nullptr || get(r.nx) != nullptr) continue;
        set(r.nx, v);
        ++n;
    }
    return n;
}

}  // namespace nwii::runtime::envalias
