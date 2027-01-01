// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-post-1231) Pure rules of the fixed post-chain words, free of deko3d so a host test checks them
// (runtime/tools/yexp_postcut_test.cpp). Both words are built-in Yoshi defaults since 12-31 (yexp_word_defaults.h kYoshiC1);
// unset or =0 (other titles), the renderer records what it did before.
//
// - YEXP_PAD_MIRROR=1: a GamePad scan copy (GX2CopyColorBufferToScanBuffer, target DRC) of the very buffer the TV scan
//   copy of this frame noted, with nothing written to it in between (S.scanSrc still points at it), is the TV picture
//   itself: no copy into the GamePad's scan image is made, and the GamePad picture is presented from the TV picture
//   (the noted buffer, or the TV scan copy when the buffer was written before present: scan_flush). Yoshi's Woolly
//   World copies one 1280x720 buffer to both screens every frame; the window shows the GamePad picture, so the copy
//   was 0.31 ms of GPU a frame at stock 307.2 MHz (HW census, jobs 683-685). Pixel-exact by construction: same bytes.
// - YEXP_PRESENT_PLAIN=1: the window pass of a picture without FSR, sRGB decoding/encoding or picture adjustments
//   other than the exposure runs a small fragment shader (shaders/presentplain_fsh.glsl: the same sample, multiply and
//   clamp as present_fsh.glsl's plain path) instead of present_fsh, whose EASU/RCAS code takes 62 registers. Exact by
//   construction (the same float operations); the census then splits the window's text off as "window text".
#pragma once

#include <cstdint>
#include <cstring>

namespace postcut {

// "1" = on; nullptr, "", "0" or anything else = off (as gpucut::word_on)
inline bool word_on(const char* v) { return v && !strcmp(v, "1"); }

// YEXP_PAD_MIRROR: the GamePad scan copy of `src` may be left out: the word is on, src is a buffer, and it is the
// buffer the TV scan copy of this frame noted (no write since: a write would have flushed and cleared the note)
inline bool pad_mirrors_tv(bool word, const void* src, const void* tvNoted) {
    return word && src && src == tvNoted;
}

// The GamePad picture to present (gamepad_source): kKeep = the GamePad's own scan copy, kTv = the TV picture (mirrored
// in THIS frame, after the last real copy), kNone = none recent enough (30 frames, as before: the game may skip a
// GamePad picture now and then). copyFrame / mirrorFrame: frame of the last copy / mirror, 0 = never. A mirror is
// good for its own frame only: its buffer changes in the next one, so a later frame without a GamePad scan copy has no
// GamePad picture (the window shows the TV's; the old copy, older than the mirror, is not the latest picture).
enum class PadPick : uint8_t { kNone, kKeep, kTv };
inline PadPick pad_pick(uint64_t frame, uint64_t copyFrame, uint64_t mirrorFrame, bool copyValid) {
    constexpr uint64_t kRecent = 30;
    if (mirrorFrame && mirrorFrame == frame && mirrorFrame > copyFrame) return PadPick::kTv;
    if (mirrorFrame > copyFrame) return PadPick::kNone;
    if (copyValid && copyFrame && frame - copyFrame <= kRecent) return PadPick::kKeep;
    return PadPick::kNone;
}

// YEXP_PAD_MIRROR: a frame after a mirror with no GamePad scan copy since (the mirrored picture cannot be shown any
// more): the renderer stops mirroring for the session (surfaces.cpp gamepad_picture)
inline bool mirror_gap(uint64_t frame, uint64_t copyFrame, uint64_t mirrorFrame) {
    return mirrorFrame && mirrorFrame > copyFrame && frame > mirrorFrame;
}

// YEXP_PAD_MIRROR: a TV scan copy noted while this frame's GamePad picture is a mirror of the TV note (the TV picture
// is about to change: another buffer, or the same one written and noted again): the mirrored picture is copied into
// the GamePad's scan image first (from the note, or from the TV scan copy when the note was flushed)
inline bool keep_mirror_before_tv_note(uint64_t frame, uint64_t mirrorFrame) { return mirrorFrame && mirrorFrame == frame; }

// YEXP_PRESENT_PLAIN: the small shader gives the same pixels: no FSR pass (fsr 0), no sRGB encoding, a picture that
// is not sampled through an sRGB view, and contrast, saturation and gamma neutral (grade[1..3] == 1; the exposure,
// grade[0], is in both shaders)
inline bool present_plain(bool word, int fsr, bool encode, bool srgb, const float grade[4]) {
    return word && fsr == 0 && !encode && !srgb && grade && grade[1] == 1.0f && grade[2] == 1.0f && grade[3] == 1.0f;
}

}  // namespace postcut
