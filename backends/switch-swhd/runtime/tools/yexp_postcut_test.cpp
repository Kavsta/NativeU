// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of gfx/deko/postcut.h (yoshi-post-1231): the words, the GamePad mirror rule (YEXP_PAD_MIRROR), which
// GamePad picture is presented (pad_pick, word off = the old 30-frame rule), and when the plain present shader gives the
// same pixels (YEXP_PRESENT_PLAIN). Synthetic values only.
//   c++ -std=c++20 -Wall -Wextra runtime/tools/yexp_postcut_test.cpp -o t && ./t
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "../src/gfx/deko/postcut.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

// gamepad_source's rule before yoshi-post-1231 (the reference for the word off): a copy of the last 30 frames
static bool old_rule(uint64_t frame, uint64_t copyFrame, bool valid) {
    return valid && copyFrame && frame - copyFrame <= 30;
}

int main() {
    using postcut::PadPick;
    // words
    CHECK(postcut::word_on("1"));
    CHECK(!postcut::word_on(nullptr) && !postcut::word_on("") && !postcut::word_on("0") && !postcut::word_on("2"));
    CHECK(!postcut::word_on("10") && !postcut::word_on("1 ") && !postcut::word_on("yes"));

    // pad_mirrors_tv
    int a = 0, b = 0;
    CHECK(postcut::pad_mirrors_tv(true, &a, &a));
    CHECK(!postcut::pad_mirrors_tv(false, &a, &a));      // word off: always the copy
    CHECK(!postcut::pad_mirrors_tv(true, &a, &b));       // another buffer than the TV's
    CHECK(!postcut::pad_mirrors_tv(true, &a, nullptr));  // the TV's note flushed (written since) or never made
    CHECK(!postcut::pad_mirrors_tv(true, nullptr, nullptr));

    // pad_pick, word off (mirrorFrame 0): exactly the old rule over a grid
    int same = 0, total = 0;
    for (uint64_t frame : {1ull, 2ull, 29ull, 30ull, 31ull, 32ull, 100ull, 1000ull})
        for (uint64_t copy : {0ull, 1ull, 2ull, 69ull, 70ull, 71ull, 99ull, 100ull, 1000ull})
            for (bool valid : {false, true}) {
                if (copy > frame) continue;
                total++;
                const PadPick p = postcut::pad_pick(frame, copy, 0, valid);
                same += (p == PadPick::kKeep) == old_rule(frame, copy, valid) && p != PadPick::kTv;
            }
    CHECK(same == total && total > 50);
    CHECK(postcut::pad_pick(100, 70, 0, true) == PadPick::kKeep);   // 30 frames: kept
    CHECK(postcut::pad_pick(100, 69, 0, true) == PadPick::kNone);   // 31: gone
    CHECK(postcut::pad_pick(100, 0, 0, true) == PadPick::kNone);    // never copied
    CHECK(postcut::pad_pick(100, 100, 0, false) == PadPick::kNone); // no image

    // pad_pick with mirrors: good for their own frame only
    CHECK(postcut::pad_pick(100, 0, 100, false) == PadPick::kTv);   // mirrored this frame, never copied
    CHECK(postcut::pad_pick(100, 0, 100, true) == PadPick::kTv);
    CHECK(postcut::pad_pick(101, 0, 100, false) == PadPick::kNone); // next frame without a GamePad copy: none (TV shown)
    CHECK(postcut::pad_pick(101, 0, 100, true) == PadPick::kNone);
    CHECK(postcut::pad_pick(110, 0, 100, true) == PadPick::kNone);
    CHECK(postcut::pad_pick(100, 90, 100, true) == PadPick::kTv);   // the mirror is newer than the copy
    CHECK(postcut::pad_pick(101, 90, 100, true) == PadPick::kNone); // ... and the old copy is not shown after it
    CHECK(postcut::pad_pick(100, 100, 100, true) == PadPick::kKeep);// a real copy after the mirror in the same frame
    CHECK(postcut::pad_pick(110, 100, 100, true) == PadPick::kKeep);// ... kept like any copy
    CHECK(postcut::pad_pick(100, 100, 90, true) == PadPick::kKeep); // copy newer than the mirror
    CHECK(postcut::pad_pick(120, 100, 90, true) == PadPick::kKeep);
    CHECK(postcut::pad_pick(131, 100, 90, true) == PadPick::kNone); // copy too old
    CHECK(postcut::pad_pick(50, 0, 100, false) == PadPick::kNone);  // a mirror "from the future": never kTv

    // mirror_gap
    CHECK(postcut::mirror_gap(101, 0, 100));     // next frame, no copy since the mirror
    CHECK(postcut::mirror_gap(101, 90, 100));
    CHECK(!postcut::mirror_gap(100, 0, 100));    // the mirror's own frame
    CHECK(!postcut::mirror_gap(101, 101, 100));  // copied since
    CHECK(!postcut::mirror_gap(101, 100, 100));  // copied after the mirror in its frame
    CHECK(!postcut::mirror_gap(101, 0, 0));      // never mirrored (word off)

    // keep_mirror_before_tv_note
    CHECK(postcut::keep_mirror_before_tv_note(100, 100));
    CHECK(!postcut::keep_mirror_before_tv_note(101, 100));          // last frame's mirror: nothing to keep
    CHECK(!postcut::keep_mirror_before_tv_note(100, 0));            // no mirror
    CHECK(!postcut::keep_mirror_before_tv_note(0, 0));

    // present_plain
    const float neutral[4] = {1, 1, 1, 1}, bright[4] = {1.5f, 1, 1, 1};
    const float contrast[4] = {1, 1.2f, 1, 1}, sat[4] = {1, 1, 0.8f, 1}, gamma[4] = {1, 1, 1, 1.1f};
    CHECK(postcut::present_plain(true, 0, false, false, neutral));
    CHECK(postcut::present_plain(true, 0, false, false, bright));   // the exposure is in both shaders
    CHECK(!postcut::present_plain(false, 0, false, false, neutral));
    CHECK(!postcut::present_plain(true, 1, false, false, neutral)); // EASU
    CHECK(!postcut::present_plain(true, 2, false, false, neutral)); // RCAS
    CHECK(!postcut::present_plain(true, 0, true, false, neutral));  // sRGB encoding
    CHECK(!postcut::present_plain(true, 0, false, true, neutral));  // sRGB view (decoding undone in the full shader)
    CHECK(!postcut::present_plain(true, 0, false, false, contrast));
    CHECK(!postcut::present_plain(true, 0, false, false, sat));
    CHECK(!postcut::present_plain(true, 0, false, false, gamma));
    CHECK(!postcut::present_plain(true, 0, false, false, nullptr));

    printf("postcut: %d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
