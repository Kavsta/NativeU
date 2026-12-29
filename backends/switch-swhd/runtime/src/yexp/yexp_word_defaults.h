// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p6) licence TBD by USER.
//
// Package 6: the Yoshi build's best measured words are its built-in defaults, so a plain env gets (nearly) the best config.
// Source: HW queue q-p5 arm 09-best on package 5 (aa47f7c, 1-1, 2026-12-29): 58.35 fps, p50 16.67 ms, picture OK,
// 0 live compiles (so-off 45.0, SO_AOT=1 alone 50.6). 09-best ALSO had YEXP_SO_REUSE=1, which is not a default here, so
// this exact default set is first measured by q-p6 (02-04 plain, 05 = + SO_REUSE). yexp_main.cpp calls apply_boot()
// after the env file and --set=: the Yoshi table, then the core-3 table, then the common table, each only for unset
// words, so a key in two tables takes the earlier one's value (WWHD_DYNAMIC_RES: 0.6 here, 0 in the common table).
// Every word still turns off with =0 in the env (the readers below; tools/swhdbase/test_word_defaults.cpp checks each).
// Left out on purpose:
//   YEXP_SO_REUSE  never measured alone on HW; neutral on package 4 (q-cpu "so" arms) -> stays off unless set
//   YEXP_DYNRES_STEADY only together with its floor WWHD_DYNAMIC_RES=0.6 (the 09-best pair)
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
    {"WWHD_DYNAMIC_RES", "0.6"},       // dynamic resolution on, floor 0.6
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
#if YEXP_DEV_TOOLS  // the remote-test agent's word: a development build only (player builds have no agent path)
    {"YEXP_REMOTE_FRESH", "1"},              // a remote run returns through a fresh process (yexp_fresh.h); off only with
                                             // YEXP_REMOTE_FRESH=0 (NWIIU_NX_REMOTE_FRESH=0 cannot: the two are ORed)
#endif
};
inline constexpr const char kPmcsMarker[] = "word defaults pmcs-s1";

// the boot log names it, and pack_remote.sh finds it in the ELF (word_defaults=p8 in PACKAGE.txt; p6 before base/p8)
inline constexpr const char kMarker[] = "word defaults p8";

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
template <size_t N, class Get, class Set, class OnSet, class Core3>
inline int apply_boot(Title title, const Default (&common)[N], Get get, Set set, OnSet on_set, Core3 core3_usable) {
    int k = 0;
    const bool yoshi = title == Title::yoshi;
    if (yoshi) {
        k += apply(kYoshiP6, sizeof kYoshiP6 / sizeof kYoshiP6[0], get, set, on_set);
        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);
        if (core3_usable()) k += apply(kYoshiP6Core3, sizeof kYoshiP6Core3 / sizeof kYoshiP6Core3[0], get, set, on_set);
    }
    if (title == Title::pmcs) k += apply(kPmcs, sizeof kPmcs / sizeof kPmcs[0], get, set, on_set);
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
