// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base cpupkg) upload_surface's schedule (surfaces.cpp): when a guest texture is checked for CPU changes, and
// whether that check is the sparse sample (64 words per level) or the full hash of its data. Pure logic, so host tests
// include it; the rules are the ones upload_surface had inline (scbl-nx), plus one word:
//   YEXP_TEX_FIRST_N=<power of two>: a small texture (<= 4 MiB) the CPU has NEVER changed is hashed in full every N
//   frames (staggered by address). Default 32 = the old rule. 256 = only the every-256-frames full check of every
//   texture (the first change the sparse samples miss then shows up to 256 frames late, ~4 s at 60 fps; one with
//   GX2Invalidate is still checked at once: dirty). Unset / invalid / not a power of two / outside 4..256 -> 32.
// A texture changed before (reuploads > 0) keeps its every-4th-frame / every-frame rule whatever N is.
#pragma once
#include <cstdint>
#include <cstdlib>

namespace gfxdk {
enum class TexCheck : uint8_t { Skip, Sparse, Full };

inline uint32_t tex_first_n_parse(const char* v) {
    if (!v || !*v) return 32;
    char* end = nullptr;
    const unsigned long n = strtoul(v, &end, 10);
    if (*end || n < 4 || n > 256 || (n & (n - 1))) return 32;
    return uint32_t(n);
}

// the process's N (read once)
inline uint32_t tex_first_n() {
    static const uint32_t n = tex_first_n_parse(getenv("YEXP_TEX_FIRST_N"));
    return n;
}

struct TexCheckIn {
    uint64_t frame;         // R.frame
    uint64_t phase;         // frame + the texture's address stagger
    bool dirty;             // GX2Invalidate seen
    uint32_t dataSize;      // bytes of level 0 (0 = never uploaded)
    uint32_t reuploads;     // uploads after the first
    uint64_t changedFrame;  // frame of the last upload
};

inline TexCheck tex_check(const TexCheckIn& s, uint32_t firstN) {
    constexpr uint32_t kSmall = 4u << 20;
    bool full = s.dirty || !s.dataSize || (s.phase & 255) == 0;
    // (scbl-nx) a small texture the CPU has changed before (glyph cache, a video decoded into a texture): every
    // frame for 120 frames after a change, else every 4th frame
    if (!full && s.reuploads && s.dataSize <= kSmall) {
        if (s.frame - s.changedFrame < 120 || (s.phase & 3) == 0) full = true;
    }
    // (its first change) every firstN frames
    if (!full && s.dataSize <= kSmall && (s.phase & (firstN - 1)) == 0) full = true;
    if (full) return TexCheck::Full;
    if (s.frame - s.changedFrame >= 64 && (s.phase & 3) != 0) return TexCheck::Skip;
    return TexCheck::Sparse;
}
}  // namespace gfxdk
