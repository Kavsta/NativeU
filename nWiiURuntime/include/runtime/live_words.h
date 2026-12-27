// nxlive49 (2026-12-26): LIVE words. A registry of NWIIU_* words that may change while the title runs, set by the
// Switch Wi-Fi debug server (NWIIU_NX_NETDBG=1, platform/switch/src/nx_absrv.cpp: SET / GET / LIST live).
//
// Rule: a live word never changes under a running frame. The server stores the new value and bumps one generation
// counter; each owner ("domain") polls that counter at its own frame boundary with ONE relaxed load
// (Watch::poll), and only when it moved re-reads its words (under the registry lock, off the hot path), re-parses
// them with the same parse function as at boot, resets the caches the word guards, and acks the generation. Hot
// paths keep reading plain members / per-command-buffer snapshots: no TLS, no atomics per use, no cost when unchanged.
//   gpu      = the deko3d SDL_GPU shim, at SDL_AcquireGPUCommandBuffer (every per-buffer shadow / table starts over
//              there; a buffer keeps the values it was acquired with, so one buffer never mixes two settings)
//   render   = the renderer, at swap (render thread)
//   audio    = guest owner, at the next adaptive AX service point
//   platform = applied at once by the server thread (thread core masks / priorities: svcSetThreadCoreMask etc.)
// Words not listed are boot only: read once at start, SET refuses them. Without the server nothing ever calls set(),
// the generation stays 0 and every Watch::poll is one load + compare per frame (Mac included).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

namespace nwii::runtime::livew {

enum class Dom : uint8_t { gpu = 0, render = 1, platform = 2, audio = 3 };
inline constexpr int kDoms = 4;
inline const char* dom_name(Dom d) {
    return d == Dom::audio ? "audio" : d == Dom::gpu ? "gpu" : d == Dom::render ? "render" : "platform";
}

struct Spec {
    const char* name;
    Dom dom;
    const char* values;  // '|' separated accepted values; "*" = the owner validates (platform words)
    const char* what;
};

// Survey (nxlive49): words on the draw / uniform / state paths whose state is per command buffer, per pass or per
// swap, so a frame boundary is a clean switch point. Boot only (and why) is in docs: memory placement
// (CMD/XFER/UNIFORM_CACHED pick pools at allocation), zero-ring invariants (UNIFORM_ZERO_RING / TRIM), table sizes
// (DD_REUSE, DRAW_PACKET_N), guest-side capture formats (LIVE_READ, GX2_STAGE, DRAW_PACKET site part), pinned guest
// values (TARGET_FPS / CADENCE), pack / texture creation words (TILE_CLAMP, BC_FORMATS, HW_ALPHA), threads.
inline constexpr Spec kSpecs[] = {
    {"NWIIU_NX_AUDIO_TRIAL", Dom::audio, "boot|adaptive|cap12|swap|budget", "guest AX demand at the next swap, requires adaptive device clock and no direct service"},
    {"NWIIU_NX_BIND_SHADOW", Dom::gpu, "0|1", "drop vb/ib/texture/viewport/scissor binds equal to the bound ones"},
    {"NWIIU_NX_UNIFORM_SKIP", Dom::gpu, "0|1", "drop a uniform push equal to the last push of that slot"},
    {"NWIIU_NX_UNIFORM_HASH", Dom::gpu, "0|1", "UNIFORM_SKIP test by a 64-bit hash (needs UNIFORM_SKIP)"},
    {"NWIIU_NX_UNIFORM_SPARSE_NOHASH", Dom::gpu, "0|1", "never hash a sparse uniform push"},
    {"NWIIU_NX_STATE_REUSE", Dom::gpu, "0|1", "pipeline bind emits only state blocks that differ"},
    {"NWIIU_NX_UNIFORM_REUSE", Dom::gpu, "0|1|verify", "uniform push equal to an earlier one binds that ring slot"},
    {"NWIIU_NX_DD_SREF", Dom::gpu, "0|1", "stencil reference equal to the bound block emits nothing (needs STATE_REUSE)"},
    {"NWIIU_NX_STENCIL_RESET", Dom::gpu, "0|1", "stencil reference 0 at every render pass start"},
    {"NWIIU_NX_DRAW_CULL", Dom::render, "off|profile|verify|1", "CPU cull of draws outside their target"},
    {"NWIIU_NX_DRAW_DELTA_TEX", Dom::render, "0|1|verify", "keep texture + sampler units of the previous draw"},
    {"NWIIU_NX_DD_USED", Dom::render, "0|1", "assemble register banks only up to the highest c[] read"},
    {"NWIIU_NX_CORE3", Dom::platform, "*", "core 3 placement (audio|helper|cafe2|off)"},
    {"NWIIU_NX_GUEST_PRIO", Dom::platform, "*", "guest thread priority"},
};
inline constexpr int kCount = static_cast<int>(sizeof kSpecs / sizeof *kSpecs);

inline int find(const char* name) {
    if (name == nullptr) return -1;
    for (int i = 0; i < kCount; ++i)
        if (std::strcmp(kSpecs[i].name, name) == 0) return i;
    return -1;
}

inline bool value_allowed(const Spec& s, const char* v) {
    if (v == nullptr || v[0] == '\0' || std::strlen(v) > 40) return false;
    for (const char* p = v; *p; ++p)
        if (*p <= ' ' || *p > '~' || *p == '|') return false;
    if (std::strcmp(s.values, "*") == 0) return true;
    const size_t n = std::strlen(v);
    for (const char* p = s.values;;) {
        const char* e = std::strchr(p, '|');
        const size_t len = e ? static_cast<size_t>(e - p) : std::strlen(p);
        if (len == n && std::strncmp(p, v, n) == 0) return true;
        if (!e) return false;
        p = e + 1;
    }
}

class Registry {
public:
    static constexpr size_t kVal = 48;
    // One relaxed load: the frame-boundary check.
    uint32_t gen() const { return gen_.load(std::memory_order_relaxed); }
    // Store a value for live word i (validated). Returns the new generation, 0 on refusal (why set).
    uint32_t set(int i, const char* v, std::string* why) {
        if (i < 0 || i >= kCount) {
            if (why) *why = "not a live word (boot only)";
            return 0;
        }
        if (!value_allowed(kSpecs[i], v)) {
            if (why) *why = std::string("value not accepted (") + kSpecs[i].values + ")";
            return 0;
        }
        std::lock_guard<std::mutex> l(mu_);
        std::snprintf(val_[i], kVal, "%s", v);
        set_[i] = true;
        return gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
    }
    bool overridden(int i) const {
        std::lock_guard<std::mutex> l(mu_);
        return i >= 0 && i < kCount && set_[i];
    }
    // The live value if one was SET, else the boot value (process environment), "" when unset.
    std::string value(int i) const {
        if (i < 0 || i >= kCount) return {};
        {
            std::lock_guard<std::mutex> l(mu_);
            if (set_[i]) return val_[i];
        }
        const char* e = std::getenv(kSpecs[i].name);
        return e ? e : "";
    }
    std::string value(const char* name) const { return value(find(name)); }
    void ack(Dom d, uint32_t g) { applied_[static_cast<int>(d)].store(g, std::memory_order_release); }
    uint32_t applied(Dom d) const { return applied_[static_cast<int>(d)].load(std::memory_order_acquire); }
    // Tests: forget every live value.
    void reset_for_test() {
        std::lock_guard<std::mutex> l(mu_);
        for (int i = 0; i < kCount; ++i) set_[i] = false;
        gen_.store(0);
        for (auto& a : applied_) a.store(0);
    }

private:
    mutable std::mutex mu_;
    char val_[kCount][kVal]{};
    bool set_[kCount]{};
    std::atomic<uint32_t> gen_{0};
    std::atomic<uint32_t> applied_[kDoms]{};
};

inline Registry& registry() {
    static Registry r;
    return r;
}

// One per domain owner (a member of the renderer, a static in the shim). poll() at the frame boundary only.
struct Watch {
    uint32_t seen = 0;
    template <class F>
    bool poll(Dom d, F&& apply) {
        Registry& r = registry();
        const uint32_t g = r.gen();
        if (g == seen) [[likely]] return false;
        std::atomic_thread_fence(std::memory_order_acquire);
        apply();
        seen = g;
        r.ack(d, g);
        return true;
    }
};

}  // namespace nwii::runtime::livew
