// SPDX-License-Identifier: MPL-2.0
// (base/p6) MPL-2.0.
//
// Package 6: the Yoshi build's best measured words are its built-in defaults, so a plain env gets (nearly) the best config.
// Source: HW queue q-p5 arm 09-best on package 5 (aa47f7c, 1-1, 2026-12-29): 58.35 fps, p50 16.67 ms, picture OK,
// 0 live compiles (so-off 45.0, SO_AOT=1 alone 50.6). 09-best ALSO had YEXP_SO_REUSE=1, which is not a default here, so
// this exact default set is first measured by q-p6 (02-04 plain, 05 = + SO_REUSE). yexp_main.cpp calls apply_boot()
// after the env file and --set=: the Yoshi table, then the core-3 table, then the common table, each only for unset
// words, so a key in two tables takes the earlier one's value (WWHD_DYNAMIC_RES: 0.55 here, 0 in the common table).
// Every word still turns off with =0 in the env (the readers below; tools/swhdbase/test_word_defaults.cpp checks each).
// Left out on purpose:
//   YEXP_SO_REUSE  never measured alone on HW; neutral on package 4 (q-cpu "so" arms) -> stays off unless set
//   YEXP_DYNRES_STEADY only together with its floor WWHD_DYNAMIC_RES (0.6 in the 09-best pair; 0.55 since 12-31)
// The async copy pair (kYoshiP6Core3) is a default only when core 3 is usable after the words above (the launch gives
// core 3 AND YEXP_CORE3 is on): without it (a plain hbmenu launch, or YEXP_CORE3=0) a copy thread would land on core 2
// beside the render thread at the same priority, where it gained nothing before; then the copy stays off unless asked.
// The nxremote / forwarder launches (mask 0xf) are where 09-best was measured.
// (base/p8) Package 8 adds kYoshiP8 after the p6 table: YEXP_SO_WHOLE=1, YEXP_JOIN_FAST=1, YEXP_MUTEX_SPIN_US=50, the q-p7
// "all words" arm (HW 12-29: 58.8 fps bench, 17.69 ms late 1-1) minus YEXP_IDX_KEEP / _PERSIST, which stay words until an
// HW verify arm (=2) has run. Each turns off with =0 as before. The package's NRO is PGO-trained on exactly this default
// config (and on default + the IDX words, merged): PACKAGE.txt pgo_train_words, pkg_env_check.py warns for an arm that
// leaves the trained configs (q-p7: the default arm ran 2 fps slow on a profile trained with SO_WHOLE on).
// Pure logic (no libnx), so the host test can include it.
#pragma once
#ifndef YEXP_DEV_TOOLS
#define YEXP_DEV_TOOLS 0  // CMake defines it (option YEXP_DEV_TOOLS, OFF by default)
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace yexpwords {

struct Default {
    const char* key;
    const char* value;
};

// q-p5 09-best minus the base words (and minus SO_REUSE, see above). Order = the boot log's order.
inline constexpr Default kYoshiP6[] = {
    {"YEXP_RDV_FAST", "1"},            // rendezvous without the lock hand-off (main spins <= 100 us)
    {"YEXP_MP_QUIET", "1"},            // MP task queues notify only waiters, after the unlock
    {"YEXP_SO_AOT", "1"},              // compiled-ahead stream-out kernels (the package must link them: so_aot_kernels)
    {"WWHD_DYNAMIC_RES", "0.55"},      // dynamic resolution on, floor 0.55 (12-31: HW 1-1 56.3 -> 58.0-58.6 fps, bilinear)
    {"YEXP_DYNRES_STEADY", "1"},       // the steady controller (dynres_steady.h)
    {"YEXP_CORE3", "1"},               // this build may place threads on host core 3 when the launch gives it (game
                                       // threads stay on 0-2: WWHD_CORE3 / WWHD_GUEST_CORE3 are 0; the copy thread goes there)
    {"YEXP_TEX_FIRST_N", "256"},       // full texture hash every 256 frames for never-changed small textures
};
// (base/p8) after kYoshiP6, same rules
inline constexpr Default kYoshiP8[] = {
    {"YEXP_SO_WHOLE", "1"},            // whole-program stream-out kernels (needs YEXP_SO_AOT, above)
    {"YEXP_JOIN_FAST", "1"},           // OSIsThreadSuspended without the thread's lock
    {"YEXP_MUTEX_SPIN_US", "50"},      // the main thread spins <= 50 us on a held guest mutex before it parks
};
// (swhd-base shared2, 12-29) after kYoshiP8, same rules. Evidence: console A/B at stock GPU 307.2 A-B-A-B (jobs 62-65 + 06):
// on 56.16 / 56.32 / 56.28 fps vs off 55.18 / 55.08 (+1.1 fps, p50 -0.6 ms), pictures checked (shadows, depth of
// field, HUD). Yoshi only: generic_set.tsv keeps the row opt-in until a Color Splash A/B.
inline constexpr Default kYoshiS2[] = {
    {"WWHD_DK_DEPTH_COMPRESSION", "1"},  // depth render targets with HwCompression (surfaces.cpp depth_compression)
};
// (swhd-base feat-yoshifeat, 12-29: Yoshi's missing features closed) after kYoshiS2, same rules: the two
// picture fixes every Yoshi run env has carried since 12-28 become built-in, so a player build without an env file draws
// the level-transition loading card and the yarn (stream-out on the CPU) and a coloured yarn bow (the vertex shaders'
// Latte multiply). Evidence: 142 HW logs with YEXP_SO_CPU=1, 135 with YEXP_STRICT_MUL=vs (console runs 12-29, 0 live compiles:
// the title's pack is translated with strict_mul = "vs", titles/yoshi/title.toml); HW 12-28 19:11 bow coloured; HW
// 12-29 check_load_so.py PASS (0 skipped / refused stream-out draws across the load). Without them a no-env boot
// skipped every stream-out draw (black yarn, no loading card) and missed the pack's strict VS keys (live compiles).
inline constexpr Default kYoshiF1[] = {
    {"YEXP_SO_CPU", "1"},              // stream-out draws run on the CPU (yexp_so_glue.cpp; engine = YEXP_SO_FAST, fast when unset)
    {"YEXP_STRICT_MUL", "vs"},         // Latte multiply (0 * x = 0) in vertex shaders (gfx/deko/strict_mul.h)
    {"YEXP_RECT", "1"},                // the clear helper's rects, states 0 + 8 (yexp_rect.h)
};
// (swhd-base best1230) after kYoshiF1, same rules: the spike and geometry-shader words, each proven on the console
// (stock GPU clock, A-B-A-B on a busy level: the heap index + its alloc rows + the fast guest mutex cut the frame
// spikes; YEXP_GS draws the geometry-shader effects at no measurable cost). HEAPIDX words need native rows the
// package links (PACKAGE.txt heapidx=2; without rows the words do nothing). Each turns off with =0 as before.
inline constexpr Default kYoshiB1[] = {
    {"YEXP_HEAPIDX", "1"},             // heap free-list index (yexp_heapidx.cpp; native rows, package heapidx >= 1)
    {"YEXP_HEAPIDX_ALLOC", "1"},       // allocs from the index (needs YEXP_HEAPIDX=1 and package heapidx=2)
    {"YEXP_MUTEX_FAST", "1"},          // guest mutex lock / unlock on one atomic word when nobody waits (mutex_fast.h)
    {"YEXP_GS", "1"},                  // GX2 geometry shaders on deko3d (yexp_gs.h); =0: GS draws skipped as before
};
// (base/post1231, 12-31) after kYoshiB1, same rules: the fixed post-chain cuts. Evidence: HW stock GPU 307.2 A-B-A
// 700-702 (W1-4, floor 0.55) aligned in level 56.6 -> 59.4 fps, GPU busy -1.45 ms, and 703-705 (1-1) 58.3 / 58.1 -> 59.0
// fps; 0 "mirroring stops", HW pictures A vs B within the A-A noise. Both are pixel-exact by construction
// (gfx/deko/postcut.h). Each turns off with =0.
inline constexpr Default kYoshiC1[] = {
    {"YEXP_PAD_MIRROR", "1"},          // the GamePad picture of the TV buffer is presented without its own scan copy
    {"YEXP_PRESENT_PLAIN", "1"},       // the small present shader when nothing but the exposure applies
};
// (base/best1231) after kYoshiC1, same rules: thick tiled (volume) textures detiled per micro tile. Evidence: HW stock
// GPU 307.2 A-B-A 745-747 (W1-4 level window) max frame 81 / 84 ms -> 45 ms, level fps 59.75 / 58.26 -> 59.86; HW
// pictures B vs A within the A-A noise. Checked against the address function per slice (gfx/deko/detile_fast.h). =0: off.
inline constexpr Default kYoshiD1[] = {
    {"WWHD_DK_FAST_DETILE_THICK", "1"},  // no element-by-element decode of thick levels (surfaces.cpp decode_level)
};
// (base/best0101) after kYoshiD1, same rules. YEXP_MUTEX_LEAN: HW stock GPU 307.2 A-B-A 755-757 (1-1) level max
// 142 / 143 -> 133 ms (the music+1712 frame), fps 57.82 / 57.95 -> 58.12; rides on kYoshiB1's YEXP_MUTEX_FAST (threads.cpp:
// without it the word only logs). WWHD_DK_IMAGE_CHUNKS_START=4: A-B-A 778-780 (1-1) the world-map chunk frame 58 / 59 ms
// and the 1-1 intro chunk frame 55 / 53 ms -> both <= 34 ms, for ~109 ms at boot before the swapchain (4 = Yoshi's
// observed chunk peak; gfx/deko/image_chunks_start.h). =0: off.
inline constexpr Default kYoshiE1[] = {
    {"YEXP_MUTEX_LEAN", "1"},              // word mutex fast paths without the spin copy's barriers (threads.cpp)
    {"WWHD_DK_IMAGE_CHUNKS_START", "4"},   // the image heap's 4 chunks made in memory_init, none in a frame later
};
// only when core 3 is usable (above)
inline constexpr Default kYoshiP6Core3[] = {
    {"WWHD_DK_ASYNC_COPY", "1"},       // the copy thread
    {"WWHD_DK_ASYNC_COPY_CORE", "3"},  // on core 3
};
// (swhd-base shared1) Color Splash's title defaults: what its runs need whatever the arm file says (upstream lesson
// 12-29: an arm without PMCS_TV=1 showed the GamePad picture, without SINGLE_CHANNEL_REPLICATE red water), the two
// pmcsmovie rules that are words now (Yoshi keeps package 8's behaviour without them), and the fresh-process exit for
// unattended runs (harmless without an agent: yexp_fresh.h decides "no agent to go back to"). Speed words of the
// Yoshi tables are NOT here: each needs its own Color Splash A/B first.
inline constexpr const char kHudDepthWord[] = "YEXP_HUD_DEPTH";  // draw.cpp reads it through exact_one (below)
inline constexpr Default kPmcs[] = {
    {"PMCS_TV", "1"},                        // the single screen shows the TV picture (input_switch.cpp)
    {"WWHD_DK_SKIP_TV", "0"},                // the TV picture is drawn
    {"YEXP_SINGLE_CHANNEL_REPLICATE", "1"},  // R8 / L8 views replicate their channel (surfaces.cpp)
    {"YEXP_TEX_PER_USE", "1"},               // texture check schedule per use + intermittent probe (tex_check.h)
    {kHudDepthWord, "1"},                    // the promoted HUD target keeps its depth (draw.cpp)
    // (tier C, 12-31) per-state pixel-shader variants, ONLY ones a Switch HW bench read EXACT (yshbench FRS, job
    // 521) may be in the table. The variant files are compiled from the title, so they never ship: yexp-shspec.tsv /
    // .wdk1 beside the pack or in YEXP_SHADER_SPEC_DIR; without them the word only logs "[yexp-spec] OFF".
    {"YEXP_SHADER_SPEC", "1"},
    // (pmcs-look, 12-31) the GamePad (battle card hand, Cutout tracing: the one touch-only action) on the one
    // screen: holding the right stick click 2 s pops the GamePad panel up to 80 % and back (platform/pad_popup.h);
    // touches inside the popped panel reach the game. Not X (field Paint Hammer, read on press), not +/- (map); the
    // stick clicks are not in the game's controls. No corner picture: the TV picture stays whole until popped.
    {"YEXP_VPAD_TOUCH", "1"},           // VPADRead hands the touch to the game (hle/vpad_touch.h; before: never any touch)
    {"YEXP_PAD_POPUP", "StickR:2000"},  // hold the right stick click 2 s: the GamePad panel pops up and back
    // (pmcs-gamepad0101) docked the touch screen is out of reach, so a Cutout (touch only) could not be traced: over
    // the popped panel the right stick / D-pad move a cursor (+ the gyro when docked: "auto"), A touches (held + moved
    // = a drag: card flick, Cutout trace), B puts the panel back; fingers still work in handheld (last used wins).
    // Panel down: nothing changes, every button is the game's (platform/padkit/pointer.h).
    {"YEXP_PAD_POINTER", "auto"},
    // (shared2) YEXP_REMOTE_FRESH=1, the remote-test agent's word, comes from the generic dev table (kGenericDevPmcs,
    // overrides.tsv dev:1): development builds only, as c279258's #if YEXP_DEV_TOOLS row here did
};
inline constexpr const char kPmcsMarker[] = "word defaults pmcs-s3";  // (s2 = pmcs-look b780f97: touch + pop-up; s3 = + pointer)

// the boot log names it, and pack_remote.sh finds it in the ELF (word_defaults=s2 in PACKAGE.txt; p8 / p6 before
// base/shared2; f1 / b1 after; "word defaults p8" stays a prefix so older greps still see a p8-or-later build)
inline constexpr const char kMarker[] = "word defaults p8 s2 f1 b1 c1 d1 e1";  // (feat-yoshifeat: + kYoshiF1; best1230: + kYoshiB1; post1231: + kYoshiC1; best1231: + kYoshiD1; best0101: + kYoshiE1)

// (base/generic) kGenericYoshi / kGenericPmcs / kGenericOther: the words every title carries, generated from
// tools/swhdbase/generic/generic_set.tsv; applied after the title tables, before the common table, unset words only.
#include "yexp_generic_words.h"

// Sets every key of the table that get(key) reports unset (nullptr); get/set are the environment's (or a test map's).
// Returns how many it set; on_set(key, value) for the boot log.
template <class Get, class Set, class OnSet>
inline int apply(const Default* table, size_t n, Get get, Set set, OnSet on_set) {
    int k = 0;
    for (size_t i = 0; i < n; i++)
        if (!get(table[i].key)) {
            set(table[i].key, table[i].value);
            on_set(table[i].key, table[i].value);
            k++;
        }
    return k;
}

// Upstream NativeU's "no clock service" word (YEXP_NO_PCV, their Color Splash rig envs) implies ours
// (WWHD_STUDY_NO_PCV), which the clock holder and the HUD sampler read. Any value turns it on, as getenv() readers do.
template <class Get, class Set>
inline bool alias_words(Get get, Set set) {
    if (!get("YEXP_NO_PCV") || get("WWHD_STUDY_NO_PCV")) return false;
    set("WWHD_STUDY_NO_PCV", "1");
    return true;
}

// The boot order (yexp_main.cpp; the test runs the same function): Yoshi words (p6, then p8), then the core-3 pair if
// core3_usable() (called after the Yoshi words are in, so it sees YEXP_CORE3), then the title-independent table.
enum class Title { other, yoshi, pmcs };
template <class Get, class Set, class OnSet>
inline int apply_generic(Title title, Get get, Set set, OnSet on_set) {
    if (title == Title::yoshi)
        return apply(kGenericYoshi, kGenericYoshiCount, get, set, on_set) +
               apply(kGenericDevYoshi, kGenericDevYoshiCount, get, set, on_set);  // (dev-only diagnostics)
    if (title == Title::pmcs)
        return apply(kGenericPmcs, kGenericPmcsCount, get, set, on_set) +
               apply(kGenericDevPmcs, kGenericDevPmcsCount, get, set, on_set);
    return apply(kGenericOther, kGenericOtherCount, get, set, on_set) +
           apply(kGenericDevOther, kGenericDevOtherCount, get, set, on_set);
}
template <size_t N, class Get, class Set, class OnSet, class Core3>
inline int apply_boot(Title title, const Default (&common)[N], Get get, Set set, OnSet on_set, Core3 core3_usable) {
    int k = 0;
    const bool yoshi = title == Title::yoshi;
    if (yoshi) {
        k += apply(kYoshiP6, sizeof kYoshiP6 / sizeof kYoshiP6[0], get, set, on_set);
        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);
        k += apply(kYoshiS2, sizeof kYoshiS2 / sizeof kYoshiS2[0], get, set, on_set);
        k += apply(kYoshiF1, sizeof kYoshiF1 / sizeof kYoshiF1[0], get, set, on_set);
        k += apply(kYoshiB1, sizeof kYoshiB1 / sizeof kYoshiB1[0], get, set, on_set);
        k += apply(kYoshiC1, sizeof kYoshiC1 / sizeof kYoshiC1[0], get, set, on_set);
        k += apply(kYoshiD1, sizeof kYoshiD1 / sizeof kYoshiD1[0], get, set, on_set);
        k += apply(kYoshiE1, sizeof kYoshiE1 / sizeof kYoshiE1[0], get, set, on_set);
        if (core3_usable()) k += apply(kYoshiP6Core3, sizeof kYoshiP6Core3 / sizeof kYoshiP6Core3[0], get, set, on_set);
    }
    if (title == Title::pmcs) k += apply(kPmcs, sizeof kPmcs / sizeof kPmcs[0], get, set, on_set);
    k += apply_generic(title, get, set, on_set);
    return k + apply(common, N, get, set, on_set);
}
// (the package-8 form: Yoshi or no title table)
template <size_t N, class Get, class Set, class OnSet, class Core3>
inline int apply_boot(bool yoshi, const Default (&common)[N], Get get, Set set, OnSet on_set, Core3 core3_usable) {
    return apply_boot(yoshi ? Title::yoshi : Title::other, common, get, set, on_set, core3_usable);
}

// ---- the readers' rules (the consumers call these, so the test checks what the build does)
// exactly "1" is on; unset, "", "0", "yes", "10" are off (YEXP_RDV_FAST, YEXP_MP_QUIET)
inline bool exact_one(const char* e) { return e && e[0] == '1' && e[1] == 0; }
// WWHD_DYNAMIC_RES: on unless a value <= 0 (backend.cpp dynamic_res_requested)
inline bool dynres_on(const char* e) { return !(e && *e && atof(e) <= 0.0); }
// WWHD_DYNAMIC_RES: a value strictly between 0 and 1 is the lowest scale (clamped to 0.5..1), else 0.75
inline float dynres_lo(const char* e) {
    const double v = e && *e ? atof(e) : 0.0;
    return v > 0 && v < 1.0 ? std::clamp(float(v), 0.5f, 1.0f) : 0.75f;
}
// WWHD_DK_ASYNC_COPY: a value decides (non-zero = on); unset or "": the fallback (memory.cpp: the process has core 3)
inline bool async_copy_on(const char* e, bool fallback) { return e && *e ? atoi(e) != 0 : fallback; }
// WWHD_DK_ASYNC_COPY_CORE: a value, clamped to 0..3 (0..2 without core 3); unset: 3 with core 3 in use, else 0
inline int async_copy_core(const char* e, bool coreAllowed, bool core3InUse) {
    return e && *e ? std::clamp(atoi(e), 0, coreAllowed ? 3 : 2) : core3InUse ? 3 : 0;
}

// (base/p8) YEXP_MUTEX_SPIN_US (threads.cpp): microseconds, <= 0 / unset / "" off, at most 2000; returns nanoseconds
inline uint64_t mutex_spin_ns(const char* e) {
    const long us = e && *e ? strtol(e, nullptr, 10) : 0;
    return us <= 0 ? 0 : uint64_t(std::min<long>(us, 2000)) * 1000;
}

}  // namespace yexpwords
