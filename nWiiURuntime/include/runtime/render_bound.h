#pragma once

// nxrendergrow (2026-12-25): NWIIU_NX_RENDER_BOUND=1|verify (default off).
// Bounds the render-side containers that the b32acen live census showed
// retaining memory through play (work/research/nxslow-2026-12-22.md,
// section "nxrendergrow"):
//  - ResidentGeometryCache (resident vertex / index buffers): entries whose
//    owner vector nobody else holds any more (the PREP-DRAW record or the
//    stream-cache entry was evicted) can never hit again, but stay until the
//    8192-entry / byte cap pushes them out. =1 sweeps them every 30 frames.
//  - drawprep::StreamCache::dynamic_ (keys that went stale once): never
//    cleared. =1 keeps it as two generations of at most cap/2 keys each.
//  - WiiURenderer::prep_stale_counts_: never cleared. =1 resets it at a cap
//    (like prep_blacklist_ already does).
// verify: behaviour stays the legacy one; the bounded structures run beside
// it and count where they would differ (nxrbound: lines).
// Header-only, no SDL.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::rbound {

enum class Mode : uint8_t { Off, On, Verify };

// "1" -> On, "verify" -> Verify, anything else (unset, "0", junk) -> Off.
inline Mode parse(const char* v) {
    if (v == nullptr) return Mode::Off;
    if (std::strcmp(v, "1") == 0) return Mode::On;
    if (std::strcmp(v, "verify") == 0) return Mode::Verify;
    return Mode::Off;
}
inline Mode mode() {
    static const Mode m = parse(std::getenv("NWIIU_NX_RENDER_BOUND"));
    return m;
}
inline const char* name(Mode m) {
    return m == Mode::On ? "1" : m == Mode::Verify ? "verify" : "off";
}

// StreamCache dynamic_ keys kept (two generations of cap / 2).
inline constexpr size_t kDynamicCap = 4096;
// prep_stale_counts_ entries before a reset.
inline constexpr size_t kStaleCountCap = 8192;
// Resident-cache orphan sweep period (frames; the GPU-RESIDENT report period).
inline constexpr uint32_t kSweepFrames = 30;

// Insert-side cap for a counter map: true when the map was (or, dry, would be) reset.
template <class Map>
bool cap_reset(Map& m, size_t cap, bool dry) {
    if (m.size() < cap) return false;
    if (!dry) m.clear();
    return true;
}

}  // namespace nwii::runtime::rbound
