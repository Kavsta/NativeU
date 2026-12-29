// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base cpupkg) upload_surface's schedule (surfaces.cpp): when a guest texture is checked for CPU changes, and
// whether that check is the sparse sample (64 words per level) or the full hash of its data. Pure logic, so host tests
// include it; the rules are the ones upload_surface had inline (scbl-nx), plus one word:
//   YEXP_TEX_FIRST_N=<power of two>: a small texture (<= 4 MiB) the CPU has NEVER changed is hashed in full every N
//   uses (staggered by address). Default 32 = the old rule. 256 = only the every-256-uses full check of every
//   texture (the first change the sparse samples miss then shows up to 256 uses late; one with
//   GX2Invalidate is still checked at once: dirty). Unset / invalid / not a power of two / outside 4..256 -> 32.
// A texture changed before (reuploads > 0) keeps its every-4th-use / every-frame rule whatever N is.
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

// Advance per texture, once per observed frame. A frame-number stagger can
// otherwise exclude one member of a rotating set forever (e.g. video planes
// read on even frames, checked only on odd frames after a long white fade).
inline uint32_t texture_phase(uint32_t address, uint32_t visits) {
    return visits + ((address * 0x9E3779B1u) >> 20);
}

// (swhd-base shared1) YEXP_TEX_PER_USE=1 (Color Splash's title default, yexp_word_defaults.h kPmcs): the schedule
// counts the texture's uses (texture_phase) and a texture seen again after a gap is probed at once (intermittent, below).
// Unset / anything but "1": package 8's per-frame schedule (phase = frame + address stagger, never intermittent), the
// Yoshi build's behaviour. Both shapes go through tex_phase(), so the host test checks what the build does.
inline bool tex_per_use_parse(const char* v) { return v && v[0] == '1' && v[1] == '\0'; }
inline bool tex_per_use() {
    static const bool on = tex_per_use_parse(getenv("YEXP_TEX_PER_USE"));
    return on;
}
// the intermittent probe's input: only with the word, a texture not checked in the frame before this one
inline bool tex_intermittent(bool perUse, uint64_t lastCheckedFrame, uint64_t frame) {
    return perUse && lastCheckedFrame + 1 != frame;
}
inline uint64_t tex_phase(bool perUse, uint64_t frame, uint32_t address, uint32_t visits) {
    return perUse ? uint64_t(texture_phase(address, visits)) : frame + ((address * 0x9E3779B1u) >> 20);
}

// the process's N (read once)
inline uint32_t tex_first_n() {
    static const uint32_t n = tex_first_n_parse(getenv("YEXP_TEX_FIRST_N"));
    return n;
}

struct TexCheckIn {
    uint64_t frame;         // R.frame
    uint64_t phase;         // visit index + the texture's address stagger
    bool dirty;             // GX2Invalidate seen
    uint32_t dataSize;      // bytes of level 0 (0 = never uploaded)
    uint32_t reuploads;     // uploads after the first
    uint64_t changedFrame;  // frame of the last upload
    bool intermittent = false; // a different frame intervened since last use
};

inline TexCheck tex_check(const TexCheckIn& s, uint32_t firstN) {
    constexpr uint32_t kSmall = 4u << 20;
    bool full = s.dirty || !s.dataSize || (s.phase & 255) == 0;
    // (scbl-nx) a small texture the CPU has changed before (glyph cache, a video decoded into a texture): every
    // frame for 120 frames after a change, else every 4th use
    if (!full && s.reuploads && s.dataSize <= kSmall) {
        if (s.frame - s.changedFrame < 120 || (s.phase & 3) == 0) full = true;
    }
    // (its first change) every firstN uses
    if (!full && s.dataSize <= kSmall && (s.phase & (firstN - 1)) == 0) full = true;
    if (full) return TexCheck::Full;
    // React immediately when a previously streaming plane starts changing
    // again. Only probe a few words on an unscheduled visit. A difference
    // still goes through the full content check before an upload.
    if (s.intermittent && s.reuploads > 1 && s.dataSize <= kSmall) return TexCheck::Sparse;
    if (s.frame - s.changedFrame >= 64 && (s.phase & 3) != 0) return TexCheck::Skip;
    return TexCheck::Sparse;
}
}  // namespace gfxdk
