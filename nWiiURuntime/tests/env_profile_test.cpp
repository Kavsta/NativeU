#include <algorithm>
#include "runtime/block_chain_env.h"
#include "runtime/env_profile.h"
#include "runtime/env_parse.h"
#include "runtime/gpu_stream.h"
#include "runtime/latte_shader.h"
#include "runtime/msl_convert.h"
#include "runtime/pipeline_list.h"
#include "runtime/shader_scan.h"
#include "runtime/title_config.h"
#include "test_support.h"

#include "runtime/frame_target.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <unistd.h>

namespace {
using namespace nwii::runtime::envprofile;

struct Env {
    std::map<std::string, std::string> m;
    const char* get(const char* k) const {
        auto it = m.find(k);
        return it == m.end() ? nullptr : it->second.c_str();
    }
    void set(const char* k, const char* v) { m[k] = v; }
};

bool has(const Vars& v, const char* k, const char* val) {
    for (const auto& [a, b] : v) {
        if (a == k && b == val) {
            return true;
        }
    }
    return false;
}

// Title configs are per-game data: the generic line holds configs/generic.toml,
// a game branch adds its configs/<title>.toml. A check of a title whose config
// is not in this checkout prints SKIP instead of failing.
bool title_config_present(const char* file) {
    if (std::filesystem::exists(std::filesystem::path(NWIIU_CONFIGS_DIR) / file)) return true;
    std::printf("SKIP %s: per-game data, not in this checkout\n", file);
    return false;
}

void test_unknown_and_empty() {
    Env e;
    auto g = [&](const char* k) { return e.get(k); };
    auto s = [&](const char* k, const char* v) { e.set(k, v); };
    test::require(apply(nullptr, g, s) == 0 && e.m.empty(), "null profile does nothing");
    test::require(apply("", g, s) == 0 && e.m.empty(), "empty profile does nothing");
    test::require(apply("zelda", g, s) == 0 && e.m.empty(), "unknown profile does nothing");
    test::require(profile_vars("Color-Splash").empty(), "names are case sensitive");
}

void test_color_splash() {
    const auto v = profile_vars("color-splash");
    test::require(has(v, "NWIIU_DL_PATCH_SHADERS", "1"), "DL_PATCH_SHADERS is in the set (the UI fix)");
    test::require(has(v, "NWIIU_POS_INVARIANT", "2"), "POS_INVARIANT=2");
    test::require(!has(v, "NWIIU_GMEM_FAST", "1"), "no speed gates in the plain profile");
    test::require(!has(v, "NWIIU_HLE_LZ11", "1"), "no LZ11 hook in the plain profile");
    const auto f = profile_vars("color-splash-fast");
    test::require(f.size() > v.size() && has(f, "NWIIU_GMEM_FAST", "1") &&
                      has(f, "NWIIU_GPU_BATCH", "2") && has(f, "NWIIU_DL_PATCH_SHADERS", "1"),
                  "fast = plain + speed set");
    test::require(has(f, "NWIIU_HLE_LZ11", "1"),
                  "fast installs the profile's native LZ11 loop hook");
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_HLE_LZ11", "1"),
                      "WWHD profiles do not set the LZ11 gate");
    }
    test::require(has(f, "NWIIU_MSL_STATIC_VS_REGS", "1") &&
                      !has(v, "NWIIU_MSL_STATIC_VS_REGS", "1"),
                  "only fast Color Splash enables the validated vertex specialization (it runs before the scalar rewrite)");
    // no duplicates
    for (size_t i = 0; i < f.size(); ++i) {
        for (size_t j = i + 1; j < f.size(); ++j) {
            test::require(f[i].first != f[j].first, "no duplicate variable");
        }
    }
}

// 30 fps pacing is part of every game profile; an explicit NWIIU_SWAP_PACE=0
// (uncapped benchmarking) still wins because apply() never overrides.
void test_swap_pace() {
    const bool wwhd = title_config_present("wwhd-eu-v0.toml");
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        if (!wwhd && std::string(name).rfind("wwhd", 0) == 0) continue;
        test::require(has(profile_vars(name), "NWIIU_SWAP_PACE", "1"),
                      "profile enables NWIIU_SWAP_PACE");
    }
    Env e;
    e.set("NWIIU_SWAP_PACE", "0");
    auto g = [&](const char* k) { return e.get(k); };
    auto s = [&](const char* k, const char* v) { e.set(k, v); };
    apply("color-splash-fast", g, s);
    test::require(std::string(e.get("NWIIU_SWAP_PACE")) == "0",
                  "explicit NWIIU_SWAP_PACE=0 is not overridden");
}

// Paced Color Splash blocks the guest thread in GX2WaitForVsync (a host-only
// wait plus yield starved lower-priority loader threads: boot hang on b2).
// WWHD keeps the old behaviour until it is measured there.
void test_pace_vsync_sleep() {
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_PACE_VSYNC_SLEEP", "1"),
                      "game profiles enable NWIIU_PACE_VSYNC_SLEEP");
    }
}

// Color Splash depth pre-pass + LEQUAL alpha-tested colour pass: explicit depth
// for discarding pixel shaders (black characters otherwise). WWHD unmeasured.
void test_discard_fragdepth() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_DISCARD_FRAGDEPTH", "1"),
                      "color-splash profiles enable NWIIU_DISCARD_FRAGDEPTH");
        test::require(has(profile_vars(name), "NWIIU_INSTANCE_FETCH", "1"),
                      "color-splash profiles read instance-rate inputs per instance");
        test::require(has(profile_vars(name), "NWIIU_GPU_BACKEND", "metal"),
                      "color-splash profiles select the direct Metal backend");
        test::require(has(profile_vars(name), "NWIIU_DISCARD_FRAGDEPTH_PS", "d0ca8833446d8862"),
                      "color-splash profiles restrict the depth write to the character PS");
    }
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_DISCARD_FRAGDEPTH", "1"),
                      "wwhd profiles leave NWIIU_DISCARD_FRAGDEPTH off");
        test::require(!has(profile_vars(name), "NWIIU_INSTANCE_FETCH", "1"),
                      "wwhd profiles leave NWIIU_INSTANCE_FETCH off (unmeasured)");
        test::require(!has(profile_vars(name), "NWIIU_GPU_BACKEND", "metal"),
                      "wwhd profiles keep the default backend");
        test::require(!has(profile_vars(name), "NWIIU_DISCARD_FRAGDEPTH_PS", "d0ca8833446d8862"),
                      "wwhd profiles have no PS list");
    }
}

// NWIIU_ALPHA_FOLD=1 in the color-splash profiles (USER 2026-11-28); the value
// the profile exports must switch the latte gate on, and wwhd stays off.
void test_alpha_fold() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_ALPHA_FOLD", "1"),
                      "color-splash profiles enable NWIIU_ALPHA_FOLD");
    }
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        for (const auto& [k, val] : profile_vars(name)) {
            test::require(k != "NWIIU_ALPHA_FOLD", "wwhd profiles leave NWIIU_ALPHA_FOLD unset");
        }
    }
    // Real process env: apply the profile, then the gate reads it (first read
    // of the cached getenv happens here, after the setenv).
    ::unsetenv("NWIIU_ALPHA_FOLD");
    apply("color-splash-fast", [](const char* k) { return std::getenv(k); },
          [](const char* k, const char* v) { ::setenv(k, v, 1); });
    test::require(nwii::runtime::latte_alpha_fold_enabled(),
                  "profile value of NWIIU_ALPHA_FOLD turns the latte gate on");
}

// pmcs-look: the GamePad pop-up on the right stick click, both Color Splash profiles; never for other titles; the
// user's value (or "0") wins.
void test_pad_popup_word() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_PAD_POPUP", "StickR:2000"), "color-splash pop-up on StickR 2 s");
        Env z;
        z.set("NWIIU_PAD_POPUP", "0");
        apply(name, [&](const char* k) { return z.get(k); }, [&](const char* k, const char* v) { z.set(k, v); });
        test::require(std::string(z.get("NWIIU_PAD_POPUP")) == "0", "user can turn the pop-up off");
    }
    for (const char* name : {"wwhd", "wwhd-fast", "nativeu-fast", "bringup-fast"}) {
        for (const auto& [k, val] : profile_vars(name)) {
            test::require(k != "NWIIU_PAD_POPUP", "pop-up word is Color Splash's only");
        }
    }
}

// pm-mfx: MetalFX 2x is the color-splash default present; wwhd unchanged.
void test_metalfx_default() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_UPSCALE", "metalfx") &&
                          has(profile_vars(name), "NWIIU_UPSCALE_SCALE", "2"),
                      "color-splash profiles default to MetalFX 2x");
        test::require(has(profile_vars(name), "NWIIU_UPSCALE_ZEROCOPY", "1") &&
                          has(profile_vars(name), "NWIIU_UPSCALE_SHARPEN", "0.3"),
                      "color-splash profiles: zero-copy present + sharpen 0.3");
        Env z;
        z.set("NWIIU_UPSCALE_ZEROCOPY", "0");
        z.set("NWIIU_UPSCALE_SHARPEN", "0");
        apply(name, [&](const char* k) { return z.get(k); },
              [&](const char* k, const char* v) { z.set(k, v); });
        test::require(std::string(z.get("NWIIU_UPSCALE_ZEROCOPY")) == "0" &&
                          std::string(z.get("NWIIU_UPSCALE_SHARPEN")) == "0",
                      "user can turn zero-copy / sharpen off");
        for (const auto& [k, val] : profile_vars(name)) {
            test::require(k != "NWIIU_RES_SCALE", "native RES_SCALE stays opt-in");
        }
        Env e;
        e.set("NWIIU_UPSCALE", "off");
        apply(name, [&](const char* k) { return e.get(k); },
              [&](const char* k, const char* v) { e.set(k, v); });
        test::require(std::string(e.get("NWIIU_UPSCALE")) == "off", "user can switch MetalFX off");
    }
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        for (const auto& [k, val] : profile_vars(name)) {
            test::require(k.rfind("NWIIU_UPSCALE", 0) != 0, "wwhd profiles: no upscale default yet");
        }
    }
}

void test_wwhd() {
    const auto cf = profile_vars("color-splash-fast");
    test::require(has(cf, "NWIIU_GMEM_FAST", "1"), "color-splash-fast keeps GMEM_FAST");
    if (!title_config_present("wwhd-eu-v0.toml")) return;
    const auto v = profile_vars("wwhd");
    test::require(has(v, "NWIIU_POS_INVARIANT", "1"), "wwhd: POS_INVARIANT=1 (required)");
    test::require(has(v, "NWIIU_IDLE_SKIP", "1") && has(v, "NWIIU_SWKBD", "1") &&
                      has(v, "NWIIU_GPU_BATCH", "2"),
                  "wwhd: idle skip, swkbd, batch");
    test::require(!has(v, "NWIIU_DL_PATCH_SHADERS", "1"), "wwhd: no Color Splash DL shader gate");
    test::require(!has(v, "NWIIU_GMEM_FAST", "1"), "wwhd: no speed gates in the plain profile");
    // wwhd2 2026-12-07: the validated 11-25 gate set (wwhd8c-gates.sh) is complete in
    // the profile (wiiu-generic 11-28 fault B: 18 of these were missing).
    for (const char* k :
         {"NWIIU_RT_DIRECT_SAMPLE", "NWIIU_SURFACE_CACHE", "NWIIU_GPU_COPY", "NWIIU_SHADER_ASYNC",
          "NWIIU_STATE_REGS", "NWIIU_RASTER_STATE", "NWIIU_ALPHA_TEST", "NWIIU_SAMPLER_STATE",
          "NWIIU_RT_FORMATS", "NWIIU_TEX_SNORM", "NWIIU_TEX_MIPS", "NWIIU_MRT_ACTIVE",
          "NWIIU_DEPTH_SAMPLE_FIX", "NWIIU_DEPTH_COPY", "NWIIU_EXPORT_BURST", "NWIIU_SPI_MAP",
          "NWIIU_VTX_INT", "NWIIU_TEX_R16", "NWIIU_TEX_SAMPLE_C", "NWIIU_TEX_SRGB",
          "NWIIU_SCAN_SRGB", "NWIIU_RT_MIP", "NWIIU_SHADER_MASK", "NWIIU_CUBE", "NWIIU_FETCH4",
          "NWIIU_COMP_REPLICATE"}) {
        test::require(has(v, k, "1"), "wwhd: validated 11-25 gate in the profile");
    }
    test::require(has(v, "NWIIU_EABI_STACK_ARGS", "1"),
                  "wwhd: import arguments 9+ read at r1+8 (stencil ops, polygon offset enables)");
    test::require(has(v, "NWIIU_TEX_ARRAY", "1"),
                  "wwhd: 2D array textures (multi-sheet fonts) sampled with every slice");
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_TEX_ARRAY", "1"),
                      "Color Splash keeps its shipped keys (TEX_ARRAY unmeasured there)");
        test::require(!has(profile_vars(name), "NWIIU_EXEC_STACK_FIT", "1"),
                      "Color Splash keeps its shipped keys (EXEC_STACK_FIT unmeasured there)");
    }
    test::require(has(v, "NWIIU_EXEC_STACK_FIT", "1") &&
                      has(profile_vars("wwhd-fast"), "NWIIU_EXEC_STACK_FIT", "1"),
                  "wwhd: predicate stack sized to the shader's nesting (layout panes)");
    // wwhd4 2026-12-08 (97da9c3 / e91d563): cast shadows (depth arrays per slice, recorded depth views,
    // depth-size passes, component selects on GPU targets, polygon offset), legacy MUL, disk-hit adoption.
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        for (const char* k : {"NWIIU_DEPTH_ARRAY", "NWIIU_DEPTH_ONLY_PASS", "NWIIU_DL_DEPTH_VIEW",
                              "NWIIU_RT_COMP_MAP", "NWIIU_MUL_NONIEEE", "NWIIU_POLY_OFFSET"}) {
            test::require(has(profile_vars(name), k, "1"), std::string("wwhd: wwhd4 gate ") + k);
        }
        // wiimetal: every cached stage of a swap, no dropped draws on a warm run
        test::require(has(profile_vars(name), "NWIIU_SHADER_ASYNC_DISK_HIT", "4096"),
                      "wwhd: disk-hit adoption covers a whole scene start");
    }
    for (size_t i = 0; i < v.size(); ++i) {
        for (size_t j = i + 1; j < v.size(); ++j) {
            test::require(v[i].first != v[j].first, "wwhd: no duplicate variable");
        }
    }
    test::require(!has(v, "NWIIU_NATIVE_CHAIN", "2") && !has(v, "NWIIU_BLOCK_CHAIN", "1"),
                  "wwhd (correctness set): no chain switches");
    test::require(has(profile_vars("wwhd-fast"), "NWIIU_NATIVE_CHAIN", "2") &&
                      has(profile_vars("wwhd-fast"), "NWIIU_BLOCK_CHAIN", "1"),
                  "wwhd-fast: chained runner switches");
    const auto f = profile_vars("wwhd-fast");
    test::require(f.size() > v.size() && has(f, "NWIIU_GMEM_FAST", "1") &&
                      has(f, "NWIIU_TRANSLATION_CAP", "65536") &&
                      has(f, "NWIIU_BATCH_FLUSH", "128") && has(f, "NWIIU_POS_INVARIANT", "1"),
                  "wwhd-fast = plain + speed set");
    for (size_t i = 0; i < f.size(); ++i) {
        for (size_t j = i + 1; j < f.size(); ++j) {
            test::require(f[i].first != f[j].first, "wwhd-fast: no duplicate variable");
        }
    }
    // zshaders2 / zlists 2026-12-08: shipped list + first-launch scan in the play profile only
    test::require(has(f, "NWIIU_SHADER_LIST", "1") && has(f, "NWIIU_SHADER_OPT_CACHE", "1") &&
                      has(f, "NWIIU_SHADER_PREWARM_THREADS", "auto") && has(f, "NWIIU_PREWARM_JOURNAL_FIRST", "1"),
                  "wwhd-fast: shipped pipeline list, optimiser cache, prewarm threads, journal first");
    test::require(!has(v, "NWIIU_SHADER_LIST", "1") && !has(v, "NWIIU_SHADER_OPT_CACHE", "1") &&
                      !has(v, "NWIIU_PREWARM_JOURNAL_FIRST", "1"),
                  "wwhd: the plain correctness profile carries no list switches");
    test::require(!has(f, "NWIIU_SHADER_PREWARM_PRIORITY", "auto"),
                  "wwhd-fast: no tiered prewarm (no .nwpr sidecar for WWHD yet)");
    // wwhd5 2026-12-08: render thread stack + YIELD in wwhd-fast only; the three bloom gates in both WWHD profiles
    for (const auto& [k, val] : std::vector<std::pair<const char*, const char*>>{
             {"NWIIU_RENDER_THREAD", "1"}, {"NWIIU_RENDER_THREAD_RING", "2048"},
             {"NWIIU_RENDER_THREAD_SURF_ASYNC", "2"}, {"NWIIU_RENDER_THREAD_SNAP", "2"},
             {"NWIIU_RENDER_THREAD_YIELD", "1"}}) {
        test::require(has(f, k, val), std::string("wwhd-fast: render thread row ") + k);
        test::require(!has(v, k, val), std::string("wwhd: no render thread row ") + k);
    }
    for (const char* k : {"NWIIU_DL_SAMPLER_VALUE", "NWIIU_BLEND_CONSTANT", "NWIIU_DOT_MODIFIERS"}) {
        test::require(has(v, k, "1") && has(f, k, "1"), std::string("wwhd: bloom gate ") + k);
        for (const char* other : {"color-splash", "color-splash-fast", "tphd"}) {
            test::require(!has(profile_vars(other), k, "1"),
                          std::string("bloom gates stay out of the PM / TPHD profiles: ") + k);
        }
    }
    test::require(!has(profile_vars("color-splash-fast"), "NWIIU_RENDER_THREAD_YIELD", "1") &&
                      !has(profile_vars("tphd"), "NWIIU_RENDER_THREAD_YIELD", "1"),
                  "YIELD stays out of the PM / TPHD profiles");
    // wwhdperf 2026-12-08: translations shared by content in the play profile (per-instance shader copies)
    test::require(has(f, "NWIIU_SHADER_CONTENT_MEMO", "1") && has(f, "NWIIU_SHADER_CONTENT_FIRST", "1"),
                  "wwhd-fast: content memo + content-first rows");
    test::require(!has(v, "NWIIU_SHADER_CONTENT_MEMO", "1") && !has(v, "NWIIU_SHADER_CONTENT_FIRST", "1"),
                  "wwhd (correctness set): no content-first rows");
    for (const char* other : {"color-splash", "color-splash-fast", "tphd"}) {
        test::require(!has(profile_vars(other), "NWIIU_SHADER_CONTENT_FIRST", "1"),
                      std::string("CONTENT_FIRST stays out of the PM / TPHD profiles: ") + other);
    }
    test::require(profile_vars("wwhd-slow").empty(), "unknown wwhd variant does nothing");
}

void test_user_values_win() {
    Env e;
    e.m["NWIIU_DL_PATCH_SHADERS"] = "0";
    e.m["NWIIU_POS_INVARIANT"] = "1";
    auto g = [&](const char* k) { return e.get(k); };
    auto s = [&](const char* k, const char* v) { e.set(k, v); };
    const size_t n = apply("color-splash", g, s);
    test::require(n == profile_vars("color-splash").size() - 2, "two preset vars skipped");
    test::require(e.m["NWIIU_DL_PATCH_SHADERS"] == "0" && e.m["NWIIU_POS_INVARIANT"] == "1",
                  "explicit values are kept");
    test::require(e.m["NWIIU_TEX_SRGB"] == "1", "others set");
    test::require(apply("color-splash", g, s) == 0, "second apply is a no-op");
}
}  // namespace

// pmspike: scene-load spike gates in color-splash-fast only.
void test_spike_gates() {
    // pmspike2: NWIIU_MEMCPY_FAST was neutral in the A/B and stays opt-in.
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_MEMCPY_FAST", "no profile sets NWIIU_MEMCPY_FAST");
        }
    }
    for (const char* k : {"NWIIU_TEX_FAST_DECODE", "NWIIU_SHADER_CONTENT_MEMO", "NWIIU_PREP_DRAW",
                          "NWIIU_H264_PREWARM", "NWIIU_TEX_COMP_FAST",
                          "NWIIU_RESIDENT_GEOMETRY"}) {
        test::require(has(profile_vars("color-splash-fast"), k, "1"),
                      "color-splash-fast enables the pmspike gates");
        for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
            // wwhdperf: wwhd-fast carries the content memo (its own measured row, test_wwhd)
            if (std::string_view(k) == "NWIIU_SHADER_CONTENT_MEMO" && std::string_view(name) == "wwhd-fast")
                continue;
            for (const auto& [key, val] : profile_vars(name)) {
                test::require(key != k, "other profiles leave the pmspike gates unset");
            }
        }
    }
}

// csperf 12-03: USER-approved present-path rows, color-splash-fast only, env-overridable.
void test_csperf_present_rows() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_UPSCALE_DEFER", "1"),
                  "color-splash-fast sets NWIIU_UPSCALE_DEFER=1");
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_VSYNC_GRACE_US", "4000"),
                  "color-splash-fast sets NWIIU_VSYNC_GRACE_US=4000");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_UPSCALE_DEFER" && key != "NWIIU_VSYNC_GRACE_US",
                          "other profiles leave the present rows unset");
        }
    }
    Env e;
    e.set("NWIIU_UPSCALE_DEFER", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_UPSCALE_DEFER")) == "0",
                  "explicit env value overrides the DEFER row");
    test::require(std::string(e.get("NWIIU_VSYNC_GRACE_US")) == "4000",
                  "grace row applied when unset");
}

// cspresent 12-04, USER-approved 12-05: staged texture upload batch, fast only.
void test_tex_upload_batch_row() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_TEX_UPLOAD_BATCH", "1"),
                  "color-splash-fast sets NWIIU_TEX_UPLOAD_BATCH=1");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_TEX_UPLOAD_BATCH",
                          "other profiles leave TEX_UPLOAD_BATCH unset");
        }
    }
    Env e;
    e.set("NWIIU_TEX_UPLOAD_BATCH", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_TEX_UPLOAD_BATCH")) == "0",
                  "explicit env value overrides the batch row");
}

// cscombo / cscombo3 12-05 (USER go 12-05): combined main-thread stack, fast only.
void test_combo_rows() {
    const std::pair<const char*, const char*> rows[] = {
        {"NWIIU_RENDER_THREAD", "1"},        {"NWIIU_RENDER_THREAD_RING", "2048"},
        {"NWIIU_RENDER_THREAD_SURF_ASYNC", "2"}, {"NWIIU_RENDER_THREAD_SNAP", "2"},
        {"NWIIU_NATIVE_CHAIN", "2"},         {"NWIIU_BLOCK_CHAIN", "1"},
        {"NWIIU_GX2_LEAN", "1"}};
    for (const auto& [k, val] : rows) {
        test::require(has(profile_vars("color-splash-fast"), k, val),
                      "color-splash-fast sets the combo row");
    }
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            for (const auto& [k, v] : rows) {
                // wwhd3: wwhd-fast runs the chained runner (its own measured rows).
                const bool chain_row = std::string_view(k) == "NWIIU_NATIVE_CHAIN" ||
                                       std::string_view(k) == "NWIIU_BLOCK_CHAIN";
                const bool render_thread_row =
                    std::string_view(k).rfind("NWIIU_RENDER_THREAD", 0) == 0;
                if ((chain_row || render_thread_row) && std::string_view(name) == "wwhd-fast") {
                    continue;
                }
                test::require(key != k, "other profiles leave the combo rows unset");
            }
        }
    }
    // csc3pair: GPU_INPUT / SCAN_COPY_FAST are fast-profile rows, and only there.
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_UPSCALE_GPU_INPUT", "1") &&
                      has(profile_vars("color-splash-fast"), "NWIIU_SCAN_COPY_FAST", "1"),
                  "color-splash-fast sets GPU_INPUT / SCAN_COPY_FAST");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_UPSCALE_GPU_INPUT" && key != "NWIIU_SCAN_COPY_FAST",
                          "other profiles leave GPU_INPUT / SCAN_COPY_FAST unset");
        }
    }
    // csshaderlist: the shipped shader list rows are fast-profile rows, and only there.
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_SHADER_LIST", "1") &&
                      has(profile_vars("color-splash-fast"), "NWIIU_SHADER_OPT_CACHE", "1"),
                  "color-splash-fast sets SHADER_LIST / SHADER_OPT_CACHE");
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_SHADER_PREWARM_THREADS", "auto"),
                  "color-splash-fast prewarms with every core (auto)");
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_SHADER_PREWARM_PRIORITY", "auto"),
                  "color-splash-fast builds the resume room first (tiered prewarm auto)");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_SHADER_PREWARM_PRIORITY",
                          "other profiles keep the ordinary full card");
        }
    }
    // wwhd-fast carries the list rows too (zshaders2 / zlists, asserted in test_wwhd): plain profiles only
    for (const char* name : {"color-splash", "wwhd"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_SHADER_PREWARM_THREADS",
                          "other profiles keep the default prewarm thread count");
        }
    }
    for (const char* name : {"color-splash", "wwhd"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_SHADER_LIST" && key != "NWIIU_SHADER_OPT_CACHE",
                          "other profiles leave SHADER_LIST / SHADER_OPT_CACHE unset");
        }
    }
    // regall: the scalar-register rewrite is a fast-profile row only.
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_MSL_SCALAR_REGS", "1"),
                  "color-splash-fast sets MSL_SCALAR_REGS");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_MSL_SCALAR_REGS",
                          "other profiles keep the MSL_SCALAR_REGS code default");
        }
    }
    {
        Env off;
        off.set("NWIIU_MSL_SCALAR_REGS", "0");
        apply("color-splash-fast", [&](const char* k) { return off.get(k); },
              [&](const char* k, const char* v) { off.set(k, v); });
        test::require(std::string(off.get("NWIIU_MSL_SCALAR_REGS")) == "0",
                      "explicit NWIIU_MSL_SCALAR_REGS=0 wins over the profile");
    }
    Env e;
    e.set("NWIIU_RENDER_THREAD", "0");
    e.set("NWIIU_BLOCK_CHAIN", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_RENDER_THREAD")) == "0" &&
                      std::string(e.get("NWIIU_BLOCK_CHAIN")) == "0",
                  "explicit env values override the combo rows");
    test::require(std::string(e.get("NWIIU_NATIVE_CHAIN")) == "2",
                  "the other combo rows still apply");
}

// gbuf, USER decision 12-06: pass-aligned batches + copy dedupe in the fast
// profile only; the store policy (NWIIU_RT_LOADSTORE) is in no profile.
void test_gbuf_rows() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_BATCH_PASS_ALIGN", "1") &&
                      has(profile_vars("color-splash-fast"), "NWIIU_COPY_DEDUP", "1"),
                  "color-splash-fast sets BATCH_PASS_ALIGN / COPY_DEDUP");
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_RT_LOADSTORE", "no profile sets NWIIU_RT_LOADSTORE");
            if (std::string_view(name) != "color-splash-fast") {
                test::require(key != "NWIIU_BATCH_PASS_ALIGN" && key != "NWIIU_COPY_DEDUP",
                              "other profiles leave the gbuf rows unset");
            }
        }
    }
    Env e;
    e.set("NWIIU_BATCH_PASS_ALIGN", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_BATCH_PASS_ALIGN")) == "0",
                  "explicit env value overrides the pass-align row");
    test::require(std::string(e.get("NWIIU_COPY_DEDUP")) == "1", "dedupe row applied when unset");
    test::require(e.get("NWIIU_RT_LOADSTORE") == nullptr, "store policy stays unset");
}

// hitches 2026-12-06: bulk file-read copies in the fast profile only.
void test_fs_read_bulk_row() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_FS_READ_BULK", "1"),
                  "color-splash-fast sets NWIIU_FS_READ_BULK=1");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_FS_READ_BULK", "other profiles leave FS_READ_BULK unset");
        }
    }
    Env e;
    e.set("NWIIU_FS_READ_BULK", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_FS_READ_BULK")) == "0", "explicit =0 wins over the row");
}

// texpre 2026-12-06: texture preload on in the fast profile only; page-in stays off.
void test_tex_preload_rows() {
    const auto cf = profile_vars("color-splash-fast");
    test::require(has(cf, "NWIIU_TEX_PRELOAD", "1"), "color-splash-fast sets NWIIU_TEX_PRELOAD=1");
    test::require(has(cf, "NWIIU_TEX_PRELOAD_MB", "8"), "color-splash-fast sets NWIIU_TEX_PRELOAD_MB=8");
    for (const auto& [key, val] : cf) {
        test::require(key != "NWIIU_SHADER_CACHE_PAGEIN", "page-in stays off in the fast profile");
    }
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_TEX_PRELOAD" && key != "NWIIU_TEX_PRELOAD_MB",
                          "other profiles leave the texture preload unset");
        }
    }
    Env e;
    e.set("NWIIU_TEX_PRELOAD", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_TEX_PRELOAD")) == "0", "explicit =0 turns the preload off");
    test::require(std::string(e.get("NWIIU_TEX_PRELOAD_MB")) == "8", "MB row still applied");
}

// hitches 2026-12-06: chunked expanded-heap HLE in the fast profile only.
void test_heap_fast_row() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_HEAP_FAST", "1"),
                  "color-splash-fast sets NWIIU_HEAP_FAST=1");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_HEAP_FAST", "other profiles leave HEAP_FAST unset");
        }
    }
    Env e;
    e.set("NWIIU_HEAP_FAST", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_HEAP_FAST")) == "0", "explicit =0 wins over the row");
}

// pm19: lean import dispatch on in the fast profile only, env-overridable.
void test_lean_import_row() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_LEAN_IMPORT", "1"),
                  "color-splash-fast sets NWIIU_LEAN_IMPORT=1");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_LEAN_IMPORT", "other profiles leave LEAN_IMPORT unset");
        }
    }
    Env e;
    e.set("NWIIU_LEAN_IMPORT", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_LEAN_IMPORT")) == "0", "explicit =0 wins over the row");
}

// pm28: deferred free-block headers on in the fast profile only, env-overridable.
void test_heap_defer_row() {
    test::require(has(profile_vars("color-splash-fast"), "NWIIU_HEAP_MIRROR_DEFER", "1"),
                  "color-splash-fast sets NWIIU_HEAP_MIRROR_DEFER=1");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_HEAP_MIRROR_DEFER", "other profiles leave HEAP_MIRROR_DEFER unset");
        }
    }
    Env e;
    e.set("NWIIU_HEAP_MIRROR_DEFER", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_HEAP_MIRROR_DEFER")) == "0", "explicit =0 wins over the row");
}

// pm31 (pm30 6156ad9): resident vertex slabs on in the fast profile only, env-overridable.
void test_resident_slab_row() {
    const auto f = profile_vars("color-splash-fast");
    test::require(has(f, "NWIIU_RESIDENT_SLAB", "1"), "color-splash-fast sets NWIIU_RESIDENT_SLAB=1");
    test::require(has(f, "NWIIU_RESIDENT_GEOMETRY", "1") && has(f, "NWIIU_GPU_BATCH", "2"),
                  "the slab row's prerequisites are in the same profile");
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_RESIDENT_SLAB", "other profiles leave RESIDENT_SLAB unset");
        }
    }
    Env e;
    e.set("NWIIU_RESIDENT_SLAB", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_RESIDENT_SLAB")) == "0", "explicit =0 wins over the row");
}

// pm31: Cafe EABI stack arguments (NWIIU_EABI_STACK_ARGS=1) in both Color Splash
// profiles (correctness set), not in the WWHD profiles, env-overridable.
void test_eabi_stack_args_row() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_EABI_STACK_ARGS", "1"),
                      "Color Splash profiles set NWIIU_EABI_STACK_ARGS=1");
    }
    // game branch wiiu/game-wwhd: the WWHD rows carry it too (wwhd2 b14802f / 34df0fa).
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_EABI_STACK_ARGS", "1"),
                      "WWHD profiles set NWIIU_EABI_STACK_ARGS=1");
    }
    for (const char* name : {"zelda", ""}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_EABI_STACK_ARGS", "other profiles leave EABI_STACK_ARGS unset");
        }
    }
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        Env e;
        e.set("NWIIU_EABI_STACK_ARGS", "0");
        apply(name, [&](const char* k) { return e.get(k); },
              [&](const char* k, const char* v) { e.set(k, v); });
        test::require(std::string(e.get("NWIIU_EABI_STACK_ARGS")) == "0", "explicit =0 wins over the row");
    }
}

// hitch2 2026-12-06: display-list arena fast path on in the fast profile only;
// the heap-free diagnostic path stays off.
void test_dl_arena_fast_row() {
    const auto cf = profile_vars("color-splash-fast");
    test::require(has(cf, "NWIIU_DL_ARENA_FAST", "1"), "color-splash-fast sets NWIIU_DL_ARENA_FAST=1");
    for (const auto& [key, val] : cf) {
        test::require(key != "NWIIU_HEAP_FREE_FAST", "HEAP_FREE_FAST stays off in the fast profile");
    }
    for (const char* name : {"color-splash", "wwhd", "wwhd-fast"}) {
        for (const auto& [key, val] : profile_vars(name)) {
            test::require(key != "NWIIU_DL_ARENA_FAST", "other profiles leave DL_ARENA_FAST unset");
        }
    }
    Env e;
    e.set("NWIIU_DL_ARENA_FAST", "0");
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    test::require(std::string(e.get("NWIIU_DL_ARENA_FAST")) == "0", "explicit =0 turns it off");
}

// gbuf review round 2: the startup warning on the environment after the
// profile is applied, wired as WiiUGpu's constructor does (stream mode ?
// parse_pass_align(BATCH_PASS_ALIGN, BATCH_FLUSH) : 0; scalar regs on only
// for exactly "1", as msl::scalar_regs_enabled reads it).
const char* fast_profile_warning(Env e) {
    apply("color-splash-fast", [&](const char* k) { return e.get(k); },
          [&](const char* k, const char* v) { e.set(k, v); });
    const size_t soft = nwii::runtime::envparse::count_at_least(e.get("NWIIU_BATCH_FLUSH"), 8, 2048);
    const size_t cap = nwii::runtime::stream::parse_batch_mode(e.get("NWIIU_GPU_BATCH")) == 2
                           ? nwii::runtime::stream::parse_pass_align(e.get("NWIIU_BATCH_PASS_ALIGN"), soft)
                           : 0;
    const char* regs = e.get("NWIIU_MSL_SCALAR_REGS");
    const bool scalar = regs != nullptr && regs[0] == '1' && regs[1] == '\0';
    const bool metal = nwii::runtime::msl::parse_backend(e.get("NWIIU_GPU_BACKEND")) ==
                       nwii::runtime::msl::Backend::metal;
    return nwii::runtime::stream::pass_align_regs_warning(cap, metal, scalar);
}

void test_gbuf_warning_wiring() {
    // The fast profile sets both NWIIU_BATCH_PASS_ALIGN=1 and NWIIU_MSL_SCALAR_REGS=1.
    test::require(fast_profile_warning(Env{}) == nullptr, "default fast profile: quiet");
    Env zero;
    zero.set("NWIIU_MSL_SCALAR_REGS", "0");
    test::require(fast_profile_warning(zero) != nullptr, "user scalar regs 0: warns");
    Env one;
    one.set("NWIIU_MSL_SCALAR_REGS", "1");
    test::require(fast_profile_warning(one) == nullptr, "user scalar regs 1: quiet");
    Env both_off;
    both_off.set("NWIIU_MSL_SCALAR_REGS", "0");
    both_off.set("NWIIU_BATCH_PASS_ALIGN", "0");
    test::require(fast_profile_warning(both_off) == nullptr,
                  "user BATCH_PASS_ALIGN=0 (with scalar regs 0): quiet");
    Env vk;
    vk.set("NWIIU_MSL_SCALAR_REGS", "0");
    vk.set("NWIIU_GPU_BACKEND", "vulkan");
    test::require(fast_profile_warning(vk) == nullptr, "Vulkan backend: quiet");
    Env legacy;
    legacy.set("NWIIU_MSL_SCALAR_REGS", "0");
    legacy.set("NWIIU_GPU_BATCH", "1");
    test::require(fast_profile_warning(legacy) == nullptr, "not stream mode: quiet");
}

// pmsblock: Latte SIN/COS in turns, in both color-splash profiles only.
void test_trig_turns() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(has(profile_vars(name), "NWIIU_LATTE_TRIG_TURNS", "1"),
                      "color-splash profiles enable NWIIU_LATTE_TRIG_TURNS");
    }
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        for (const auto& [k, val] : profile_vars(name)) {
            test::require(k != "NWIIU_LATTE_TRIG_TURNS", "wwhd profiles leave it unset");
        }
    }
}

// review-runtime 2026-12-06: g_block_chain is set during static
// initialisation, which can run before the NWIIU_PROFILE constructor in
// gx2_runtime.cpp (link order decides). The gate therefore resolves the
// profile row itself: a profile-only environment must turn chaining on.
void test_block_chain_resolves_profile_row() {
    using nwii::runtime::block_chain_wanted;
    test::require(block_chain_wanted(nullptr, "color-splash-fast"),
                  "profile-only env: block chaining on (profile row)");
    test::require(!block_chain_wanted("0", "color-splash-fast"),
                  "explicit NWIIU_BLOCK_CHAIN=0 wins over the profile row");
    test::require(block_chain_wanted("1", nullptr) && block_chain_wanted("1", "color-splash"),
                  "explicit NWIIU_BLOCK_CHAIN=1 without the fast profile");
    test::require(!block_chain_wanted(nullptr, nullptr) &&
                      !block_chain_wanted(nullptr, "color-splash") &&
                      !block_chain_wanted(nullptr, "wwhd") &&
                      !block_chain_wanted("", "color-splash-fast"),
                  "no row, no variable (or an empty one): off");
    test::require(block_chain_wanted(nullptr, "wwhd-fast"),
                  "wwhd-fast row: block chaining on (chained runner)");
}

// wiiusplit 2026-12-08: title profiles are data in the title config.
std::string write_temp(const std::string& name, const std::string& text) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("env_profile_test_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const auto path = dir / name;
    std::ofstream(path, std::ios::binary) << text;
    return path.string();
}

void test_title_profile_parser() {
    const std::string toml =
        "project_name = \"x\"   # not ours\n"
        "[target]\ntitle_id = \"0\"\n"
        "[env_profile.a]\n"
        "NWIIU_ONE = \"1\"  # comment\n"
        "NWIIU_HASH = \"a#b\"\n"
        "\n"
        "[env_profile.a-fast]\n"
        "base = \"a\"\n"
        "NWIIU_ONE = \"2\"\n"
        "NWIIU_TWO = \"8192\"\n"
        "[shader_list]\nlist = \"x\"\n"
        "[env_profile.on-pm]\nbase = \"color-splash\"\nNWIIU_EXTRA = \"1\"\n";
    auto a = parse_title_profile(toml, "a");
    test::require(a.found && a.error.empty() && a.vars.size() == 2 && has(a.vars, "NWIIU_ONE", "1") &&
                      has(a.vars, "NWIIU_HASH", "a#b"),
                  "rows, comments, '#' inside a quoted value");
    auto f = parse_title_profile(toml, "a-fast");
    test::require(f.found && f.error.empty() && f.vars.size() == 3 && f.vars[0].first == "NWIIU_ONE" &&
                      f.vars[0].second == "2" && f.vars[1].first == "NWIIU_HASH" &&
                      f.vars[2].first == "NWIIU_TWO",
                  "base rows first, a section row replaces the base row in place");
    auto p = parse_title_profile(toml, "on-pm");
    test::require(p.found && p.error.empty() &&
                      p.vars.size() == builtin_profile_vars("color-splash").size() + 1 &&
                      has(p.vars, "NWIIU_DL_PATCH_SHADERS", "1") && has(p.vars, "NWIIU_EXTRA", "1"),
                  "base may name a built-in profile");
    auto none = parse_title_profile(toml, "b");
    test::require(!none.found && none.error.empty() && none.vars.empty(), "absent section: not found, no error");
    auto bi = parse_title_profile(toml, "color-splash");
    test::require(bi.found && bi.vars == builtin_profile_vars("color-splash"), "built-in names resolve built in");
    struct Bad {
        const char* text;
        const char* why;
    };
    for (const Bad& b : std::initializer_list<Bad>{
             {"[env_profile.x]\nNWIIU_A = 1\n", "unquoted value"},
             {"[env_profile.x]\nNWIIU_A = \"1\" \"2\"\n", "two strings"},
             {"[env_profile.x]\nNWIIU_A = \"a\\\\b\"\n", "escape"},
             {"[env_profile.x]\nNWIIU_A\n", "no ="},
             {"[env_profile.x]\nnwiiu_a = \"1\"\n", "not an env name"},
             {"[env_profile.x]\nNWIIU_A = \"1\"\nNWIIU_A = \"2\"\n", "duplicate variable"},
             {"[env_profile.x]\n[env_profile.x]\n", "duplicate section"},
             {"[env_profile.x]\nbase = \"y\"\n", "unknown base"},
             {"[env_profile.x]\nbase = \"x\"\n", "base cycle"},
             {"[env_profile.x]\nbase = \"y\"\n[env_profile.y]\nbase = \"x\"\n", "two-step cycle"},
             {"[env_profile.x]\nbase = \"a\"\nbase = \"a\"\n[env_profile.a]\n", "base twice"},
             {"[env_profile.color-splash]\nNWIIU_A = \"1\"\n", "shadows a built-in"},
             {"[env_profile.x y]\n", "bad name"},
             {"[env_profile.x\n", "malformed header"},
         }) {
        const auto r = parse_title_profile(b.text, "x");
        test::require(!r.error.empty() && r.vars.empty(), std::string("fails closed: ") + b.why);
    }
}

void test_title_profile_env() {
    const auto path = write_temp("t.toml", "[env_profile.t]\nNWIIU_T_ONE = \"1\"\nNWIIU_T_SET = \"x\"\n");
    const char* saved = std::getenv("NWIIU_TITLE_CONFIG");
    const std::string keep = saved ? saved : "";
    unsetenv("NWIIU_TITLE_CONFIG");
    test::require(profile_vars("t").empty(), "no title config: a title profile exports nothing");
    test::require(describe("t").rfind("none (not built in", 0) == 0, "describe says the config is unset");
    test::require(describe("color-splash") == "builtin", "describe: built in");
    setenv("NWIIU_TITLE_CONFIG", path.c_str(), 1);
    Env e;
    e.set("NWIIU_T_SET", "0");
    auto g = [&](const char* k) { return e.get(k); };
    auto s = [&](const char* k, const char* v) { e.set(k, v); };
    test::require(apply("t", g, s) == 1 && e.m["NWIIU_T_ONE"] == "1" && e.m["NWIIU_T_SET"] == "0",
                  "title profile applied, an explicit variable wins");
    test::require(describe("t") == "config:" + path, "describe names the file");
    test::require(describe("u").rfind("none (no [env_profile.u]", 0) == 0, "describe: no section");
    test::require(profile_vars("color-splash-fast") == builtin_profile_vars("color-splash-fast"),
                  "a title config never changes a built-in profile");
    const auto bad = write_temp("bad.toml", "[env_profile.t]\nNWIIU_T_ONE = 1\n");
    setenv("NWIIU_TITLE_CONFIG", bad.c_str(), 1);
    test::require(profile_vars("t").empty() && describe("t").rfind("error (", 0) == 0,
                  "malformed section: nothing exported, describe says error");
    setenv("NWIIU_TITLE_CONFIG", (path + ".missing").c_str(), 1);
    test::require(profile_vars("t").empty() && describe("t").rfind("error (cannot read", 0) == 0,
                  "missing file: nothing exported");
    if (keep.empty()) unsetenv("NWIIU_TITLE_CONFIG");
    else setenv("NWIIU_TITLE_CONFIG", keep.c_str(), 1);
}

// wp6 2026-12-20: shared NativeU speed sets + comma-list bases.
void test_shared_fast_profiles() {
    for (const char* name : {"nativeu-fast", "nativeu-threaded"}) {
        test::require(is_builtin(name) && !builtin_profile_vars(name).empty(), "shared set is built in");
        const auto v = builtin_profile_vars(name);
        // Speed rows only: no shader-key salt, correctness gate, pacing or FPS row.
        for (const char* k :
             {"NWIIU_RASTER_STATE", "NWIIU_RT_FORMATS", "NWIIU_CUBE", "NWIIU_TEX_ARRAY", "NWIIU_SHADER_MASK",
              "NWIIU_SPI_MAP", "NWIIU_TEX_SAMPLE_C", "NWIIU_POS_INVARIANT", "NWIIU_DOT_MODIFIERS",
              "NWIIU_MUL_NONIEEE", "NWIIU_FETCH4", "NWIIU_EXEC_STACK_FIT", "NWIIU_RT_COMP_MAP",
              "NWIIU_LATTE_TRIG_TURNS", "NWIIU_DL_PATCH_SHADERS", "NWIIU_SWAP_PACE", "NWIIU_FPS_CAP",
              "NWIIU_GPU_BACKEND", "NWIIU_POLY_OFFSET", "NWIIU_DEPTH_ONLY_PASS", "NWIIU_UPSCALE"}) {
            for (const auto& [rk, rv] : v) {
                test::require(rk != k, std::string(name) + " carries no gate row " + k);
            }
        }
        for (size_t i = 0; i < v.size(); ++i) {
            for (size_t j = i + 1; j < v.size(); ++j) {
                test::require(v[i].first != v[j].first, std::string(name) + ": each variable once");
            }
        }
    }
    const auto fast = builtin_profile_vars("nativeu-fast");
    test::require(has(fast, "NWIIU_SHADER_OPTIMIZE", "1") && has(fast, "NWIIU_GPU_BATCH", "2") &&
                      has(fast, "NWIIU_NATIVE_CHAIN", "2") && has(fast, "NWIIU_BLOCK_CHAIN", "1") &&
                      has(fast, "NWIIU_GMEM_FAST", "1") && has(fast, "NWIIU_SHADER_LIST", "1"),
                  "nativeu-fast: shader optimiser, batching, chained dispatch, arena memory, list");
    test::require(has(builtin_profile_vars("nativeu-threaded"), "NWIIU_RENDER_THREAD", "1") &&
                      has(builtin_profile_vars("nativeu-threaded"), "NWIIU_HOST_THREADS", "0"),
                  "nativeu-threaded: render thread preset");
    // Comma-list base: bases in order, then own rows; a later row replaces in place.
    const char* toml =
        "[env_profile.g]\nNWIIU_GPU_BATCH = \"1\"\nNWIIU_G = \"1\"\n"
        "[env_profile.g-fast]\nbase = \"g, nativeu-fast , nativeu-threaded\"\nNWIIU_SCAN_ASYNC = \"0\"\n"
        "[env_profile.one]\nbase = \"g\"\n";
    const auto r = parse_title_profile(toml, "g-fast");
    test::require(r.found && r.error.empty(), "comma-list base resolves");
    test::require(r.vars.size() >= 2 && r.vars[0].first == "NWIIU_GPU_BATCH" && r.vars[0].second == "2" &&
                      r.vars[1].first == "NWIIU_G",
                  "a later base replaces an earlier row in place");
    test::require(has(r.vars, "NWIIU_SCAN_ASYNC", "0") && has(r.vars, "NWIIU_RENDER_THREAD", "1") &&
                      has(r.vars, "NWIIU_SHADER_OPTIMIZE", "1"),
                  "own rows win over every base");
    test::require(parse_title_profile(toml, "one").vars == parse_title_profile(toml, "g").vars,
                  "single base unchanged");
    for (const char* bad : {"[env_profile.x]\nbase = \"g,\"\n[env_profile.g]\n",
                            "[env_profile.x]\nbase = \",g\"\n[env_profile.g]\n",
                            "[env_profile.x]\nbase = \"g, nope\"\n[env_profile.g]\n",
                            "[env_profile.nativeu-fast]\nNWIIU_A = \"1\"\n"}) {
        const auto b = parse_title_profile(bad, "x");
        test::require(!b.error.empty() && b.vars.empty(), "bad comma-list base / shadowing fails closed");
    }
    // Opt-in only: no shipped title config except the validated titles names a shared set (Yoshi; Color Splash EU
    // since pmnx 2b4a505f: its color-splash-nx Switch profile runs on hardware, pmhw1).
    for (const char* file : {"wwhd-eu-v0.toml", "tphd-eu-v81.toml", "tphd-us-v81.toml",
                             "color-splash-us-v16.toml", "generic.toml", "mario-party-10-us.toml"}) {
        const auto path = std::filesystem::path(NWIIU_CONFIGS_DIR) / file;
        if (!std::filesystem::exists(path)) continue;
        std::ifstream in(path);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        test::require(text.find("nativeu-fast") == std::string::npos &&
                          text.find("nativeu-threaded") == std::string::npos,
                      std::string(file) + " does not opt into a shared speed set (unvalidated)");
    }
}

// Yoshi: the correctness profile stays as validated by the bring-up; yoshi-fast = shared sets + yoshi
// (the title rows last, so they win).
// The ASA app launches with no extra env, so the rows it needs to boot and to look right must be in its config
// (the installed app stopped at boot on padscore::WPADEnableWBC while STUB_MISSING_HLE was only in run scripts).
void test_asa_profile() {
    if (!title_config_present("asa-eu-v18.toml")) return;
    const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/asa-eu-v18.toml";
    const auto asa = title_profile_vars("asa", path.c_str());
    test::require(asa.found && asa.error.empty(), "asa profile parses");
    test::require(has(asa.vars, "NWIIU_STUB_MISSING_HLE", "1"), "asa stubs missing imports");
    test::require(has(asa.vars, "NWIIU_TEX_R16", "2"), "asa reads R16 little-endian");
    test::require(has(asa.vars, "NWIIU_COMPANION_NATIVE", "1") && has(asa.vars, "NWIIU_INTERP_CHAIN", "2"),
                  "asa module code: companion blocks + interpreter chain");
    // asa-popup-1231: the pop-up panel's pointer, gyro on in a window too (USER 12-31: no pointer for the gyro)
    test::require(has(asa.vars, "NWIIU_PAD_POPUP", "X:2000") && has(asa.vars, "NWIIU_PAD_POINTER", "on"),
                  "asa pop-up on X 2 s with the pointer (gyro always)");
    test::require(has(asa.vars, "NWIIU_AUDIO_DEVICE_CLOCK", "1") && has(asa.vars, "NWIIU_AUDIO_DIRECT", "1"),
                  "asa audio is device-paced with service points off the main thread (asa-audio-1231)");
    // asa-mac-swhdcpu-0101: asa-swhd = asa + the SWHD tier on one core + RT; asa itself does not turn the tier on
    const auto swhd = title_profile_vars("asa-swhd", path.c_str());
    test::require(swhd.found && swhd.error.empty(), "asa-swhd profile parses");
    test::require(has(swhd.vars, "NWIIU_SWHD_CPU", "1") && has(swhd.vars, "NWIIU_GUEST_CORES", "1") &&
                      has(swhd.vars, "NWIIU_MAC_THREAD_RT", "rt"),
                  "asa-swhd: tier on, one core, RT");
    test::require(!has(asa.vars, "NWIIU_SWHD_CPU", "1") && has(asa.vars, "NWIIU_GUEST_CORES", "3"),
                  "asa keeps the block path on three cores");
    test::require(has(swhd.vars, "NWIIU_TEX_R16", "2") && has(swhd.vars, "NWIIU_COMPANION_NATIVE", "1"),
                  "asa-swhd keeps the asa rows");
}

void test_yoshi_fast_profile() {
    if (!title_config_present("yoshi-eu-v16.toml")) return;
    const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/yoshi-eu-v16.toml";
    const auto plain = title_profile_vars("yoshi", path.c_str());
    const auto fast = title_profile_vars("yoshi-fast", path.c_str());
    test::require(plain.found && plain.error.empty() && fast.found && fast.error.empty(), "yoshi profiles parse");
    test::require(!has(plain.vars, "NWIIU_SHADER_OPTIMIZE", "1") && !has(plain.vars, "NWIIU_RENDER_THREAD", "1"),
                  "yoshi (correctness set) carries no speed rows");
    for (const auto& [k, v] : plain.vars) {
        test::require(has(fast.vars, k.c_str(), v.c_str()), "yoshi-fast keeps every yoshi row: " + k);
    }
    test::require(has(fast.vars, "NWIIU_SHADER_OPTIMIZE", "1") && has(fast.vars, "NWIIU_DL_COPY_REPLAY", "1") &&
                      has(fast.vars, "NWIIU_CONTEXT_REGS", "2") && has(fast.vars, "NWIIU_FPS_CAP", "60"),
                  "yoshi-fast = yoshi + shared speed set");
    // wp11: instanced particle quads (per-instance fetches) need instance fetch + CPU de-instancing,
    // which needs the vertex-range path; in both profiles.
    for (const auto* vars : {&plain.vars, &fast.vars}) {
        test::require(has(*vars, "NWIIU_INSTANCE_FETCH", "1") && has(*vars, "NWIIU_INSTANCING", "1") &&
                          has(*vars, "NWIIU_VTX_RANGE", "1"),
                      "yoshi profiles de-instance particle draws (INSTANCE_FETCH + INSTANCING + VTX_RANGE)");
        // wp12: wall-clock audio + host cushion (swap-clock audio starved the device below 60 fps).
        test::require(has(*vars, "NWIIU_AUDIO_WALL_CLOCK", "1") && has(*vars, "NWIIU_AUDIO_CUSHION_MS", "60"),
                      "yoshi profiles: wall-clock audio with a 60 ms host cushion");
        // wp12: vsync grace for 60 fps phases only (interval 2 stays on the grid).
        test::require(has(*vars, "NWIIU_VSYNC_GRACE_US", "4000") && has(*vars, "NWIIU_VSYNC_GRACE_INTERVAL", "1"),
                      "yoshi profiles: 4 ms vsync grace at swap interval 1 only");
    }
    // macdirect: yoshi-direct = yoshi-fast + the two direct words; yoshi-fast itself does not carry them.
    const auto direct = title_profile_vars("yoshi-direct", path.c_str());
    test::require(direct.found && direct.error.empty() && direct.vars.size() == fast.vars.size() + 6, "yoshi-direct parses (+ UNIFORM_DIRECT, MTL_DRAW_DIRECT, PCORE, 3 cache rows)");
    // macyoshi-speedimpl: long-session cache sizes, Mac play profiles only (yoshi-nx does not carry them)
    test::require(has(direct.vars, "NWIIU_NX_DL_XFER_KB", "32768") && has(direct.vars, "NWIIU_TRANSLATION_CAP", "65536") &&
                      has(direct.vars, "NWIIU_SHADER_CONTENT_FIRST", "1") && !has(fast.vars, "NWIIU_TRANSLATION_CAP", "65536"),
                  "yoshi-direct: xfer memo 32 MB, translation cap 65536, content-first");
    for (const auto& [k, v] : fast.vars)
        test::require(has(direct.vars, k.c_str(), v.c_str()), "yoshi-direct keeps every yoshi-fast row: " + k);
    test::require(has(direct.vars, "NWIIU_UNIFORM_DIRECT", "1") && has(direct.vars, "NWIIU_MTL_DRAW_DIRECT", "1") &&
                      !has(fast.vars, "NWIIU_UNIFORM_DIRECT", "1") && !has(fast.vars, "NWIIU_MTL_DRAW_DIRECT", "1"),
                  "yoshi-direct adds UNIFORM_DIRECT + MTL_DRAW_DIRECT");
    // macyoshi-1230: yoshi-4k = yoshi-direct + MetalFX spatial 3x present (opt-in) with the deferred present
    // (USER 12-30, +1 frame latency); no internal res scale, and no other profile picks up the upscaler.
    const auto k4 = title_profile_vars("yoshi-4k", path.c_str());
    test::require(k4.found && k4.error.empty() && k4.vars.size() == direct.vars.size() + 7, "yoshi-4k parses");
    for (const auto& [k, v] : direct.vars)
        test::require(has(k4.vars, k.c_str(), v.c_str()), "yoshi-4k keeps every yoshi-direct row: " + k);
    test::require(has(k4.vars, "NWIIU_UPSCALE", "metalfx") && has(k4.vars, "NWIIU_UPSCALE_SCALE", "3") &&
                      has(k4.vars, "NWIIU_UPSCALE_ZEROCOPY", "1") && has(k4.vars, "NWIIU_UPSCALE_SHARPEN", "0.3") &&
                      has(k4.vars, "NWIIU_UPSCALE_DEFER", "1"),
                  "yoshi-4k: MetalFX 3x zero-copy, sharpen 0.3, deferred present");
    // macyoshi2p: 2-4 players on the TV profile only (automatic; one controller = as before)
    test::require(has(k4.vars, "NWIIU_PLAYERS", "4"), "yoshi-4k: NWIIU_PLAYERS=4");
    // macyoshi-tvaudio: route-aware audio latency on the TV profile only (built-in speakers unchanged)
    test::require(has(k4.vars, "NWIIU_AUDIO_LATENCY_MS", "auto"), "yoshi-4k: NWIIU_AUDIO_LATENCY_MS=auto");
    for (const auto* vars : {&plain.vars, &fast.vars, &direct.vars})
        for (const auto& [kk, vv] : *vars) test::require(kk != "NWIIU_AUDIO_LATENCY_MS", "only yoshi-4k sets NWIIU_AUDIO_LATENCY_MS");
    test::require(!has(fast.vars, "NWIIU_PCORE", "1") && has(direct.vars, "NWIIU_PCORE", "1") && has(k4.vars, "NWIIU_PCORE", "1"),
                  "yoshi-direct / -4k: NWIIU_PCORE=1 (P-core QoS, Mac only: not in yoshi-fast, which yoshi-nx carries)");
    for (const auto* vars : {&plain.vars, &fast.vars, &direct.vars})
        for (const auto& [kk, vv] : *vars) test::require(kk != "NWIIU_PLAYERS", "only yoshi-4k sets NWIIU_PLAYERS");
    for (const char* k : {"NWIIU_RES_SCALE"})
        for (const auto& [kk, vv] : k4.vars) test::require(kk != k, std::string("yoshi-4k does not set ") + k);
    for (const auto* vars : {&plain.vars, &fast.vars, &direct.vars})
        for (const auto& [kk, vv] : *vars) test::require(kk != "NWIIU_UPSCALE" && kk != "NWIIU_UPSCALE_DEFER", "only yoshi-4k sets NWIIU_UPSCALE / _DEFER");
    // macyoshi-prewarm-start: full start prewarm on a changed build, Mac profiles only (the card), not the correctness set.
    for (const auto* vars : {&fast.vars, &direct.vars, &k4.vars})
        test::require(has(*vars, "NWIIU_PREWARM_FULL", "1"), "yoshi Mac profiles: NWIIU_PREWARM_FULL=1 (USER 12-31 option B: full compile at every start)");
    for (const auto& [kk, vv] : plain.vars) test::require(kk != "NWIIU_PREWARM_FULL", "plain yoshi does not set NWIIU_PREWARM_FULL");
    {
        const auto nx = title_profile_vars("yoshi-nx", path.c_str());
        test::require(nx.found && nx.error.empty(), "yoshi-nx parses");
        for (const auto& [kk, vv] : nx.vars) test::require(kk != "NWIIU_PREWARM_FULL", "yoshi-nx (Switch) does not set NWIIU_PREWARM_FULL");
    }
    // macbest: the Mac play card (shared runtime words of the Switch card) + grid recovery, in yoshi-fast only.
    const auto card = title_profile_vars("yoshi-mac-card", path.c_str());
    test::require(card.found && card.error.empty() && card.vars.size() >= 40, "yoshi-mac-card parses");
    for (const auto& [k, v] : card.vars) {
        test::require(has(fast.vars, k.c_str(), v.c_str()), "yoshi-fast carries the Mac card row: " + k);
        // the correctness set is not touched by the card (the card is speed only)
        for (const auto& [pk, pv] : plain.vars)
            test::require(pk != k || k == "NWIIU_GX2_LEAN", "Mac card row overrides a yoshi correctness row: " + k);
    }
    // macyoshi-speedimpl: CPU stream-out gather + lean landing on the Mac card (SO_REUSE stays off)
    test::require(has(card.vars, "NWIIU_SO_GATHER", "1") && has(card.vars, "NWIIU_SO_LAND", "1") &&
                      !has(card.vars, "NWIIU_SO_REUSE", "1") && !has(card.vars, "NWIIU_SCAN_SKIP_DRC", "1"),
                  "yoshi-mac-card: SO_GATHER + SO_LAND on, SO_REUSE and SCAN_SKIP_DRC off");
    test::require(has(fast.vars, "NWIIU_VSYNC_GRACE_RECOVER_US", "1000") && has(fast.vars, "NWIIU_GATE_HANDOFF", "1") &&
                      has(fast.vars, "NWIIU_SYNC_DIRECT", "1") && has(fast.vars, "NWIIU_GX2_LEAN", "import") &&
                      has(fast.vars, "NWIIU_MAC_THREAD_RT", "rt"),
                  "yoshi-fast: Mac card (gate hand-off, sync direct, lean import) + vsync grid recovery + Mac frame-thread RT");
    // macshgen: the verified fragment-shader inline list (msl_shgen), list mode only (never "all": unseen shaders unverified)
    {
        std::string list;
        for (const auto& [k, v] : fast.vars) if (k == "NWIIU_MSL_FRAG_INLINE_LIST") list = v;
        test::require(has(fast.vars, "NWIIU_MSL_FRAG_INLINE", "1") && std::count(list.begin(), list.end(), ',') >= 84 &&
                          list.find('/') == std::string::npos &&
                          list.find("f9fdb16ef3ebc5a4") != std::string::npos,  // macs7400: s7400 main-pass shader
                      "yoshi-fast: NWIIU_MSL_FRAG_INLINE=1 with the inline verified hash list");
    }
    // macvtx: vertex-stage inline, list mode only, never "all"
    {
        std::string vlist;
        for (const auto& [k2, v] : fast.vars) if (k2 == "NWIIU_MSL_VERT_INLINE_LIST") vlist = v;
        test::require(has(fast.vars, "NWIIU_MSL_VERT_INLINE", "1") && std::count(vlist.begin(), vlist.end(), ',') >= 20 &&
                          vlist.find('/') == std::string::npos,
                      "yoshi-fast: NWIIU_MSL_VERT_INLINE=1 with the verified vertex hash list");
    }
    // Measured losses on the Mac stay out (macbench / macbest): extra guest cores, the resolve helper.
    test::require(!has(fast.vars, "NWIIU_GUEST_CORES", "2") && !has(fast.vars, "NWIIU_GUEST_CORES", "3") &&
                      !has(fast.vars, "NWIIU_RESOLVE_AHEAD", "1") && !has(fast.vars, "NWIIU_NX_RESOLVE_AHEAD", "1"),
                  "yoshi-fast: no guest cores 2/3, no resolve helper (Mac losses)");
    test::require(!has(plain.vars, "NWIIU_VSYNC_GRACE_RECOVER_US", "1000"), "yoshi (correctness set) has no Mac card rows");
}

// nxspeed: yoshi-nx (Switch) = yoshi-fast minus the Metal-only / key-changing rows, with the Switch memory and
// thread choices; every yoshi correctness row is kept.
void test_yoshi_nx_profile() {
    if (!title_config_present("yoshi-eu-v16.toml")) return;
    const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/yoshi-eu-v16.toml";
    const auto plain = title_profile_vars("yoshi", path.c_str());
    const auto fast = title_profile_vars("yoshi-fast", path.c_str());
    const auto nx = title_profile_vars("yoshi-nx", path.c_str());
    test::require(nx.found && nx.error.empty(), "yoshi-nx parses");
    for (const auto& [k, v] : plain.vars) {
        if (k == "NWIIU_AUDIO_WALL_CLOCK") continue;  // nxbest3: the one Switch exception, checked below
        if (k == "NWIIU_AUDIO_CUSHION_MS") continue;  // nxaudiofix: Switch exception, checked below
        test::require(has(nx.vars, k.c_str(), v.c_str()), "yoshi-nx keeps every yoshi row: " + k);
    }
    // nxbest3: swap-clock audio (wall clock = 91 AX callbacks per slow Switch frame) and no guest scan-buffer copy
    test::require(has(nx.vars, "NWIIU_AUDIO_WALL_CLOCK", "0") && has(nx.vars, "NWIIU_SCAN_GUEST_SKIP", "1"),
                  "yoshi-nx: swap-clock audio, guest scan copy skipped");
    test::require(!has(plain.vars, "NWIIU_SCAN_GUEST_SKIP", "1") && !has(fast.vars, "NWIIU_SCAN_GUEST_SKIP", "1"),
                  "the Mac yoshi profiles keep the guest scan copy");
    // the speed rows of yoshi-fast carry over unless the Switch profile names them
    static const char* const kSwitchRows[] = {"NWIIU_SHADER_OPTIMIZE", "NWIIU_MSL_SCALAR_REGS",
        "NWIIU_METAL_PARALLEL_STAGES", "NWIIU_RENDER_THREAD_RING", "NWIIU_TEX_PRELOAD_THREADS", "NWIIU_SCAN_SKIP_DRC",
        "NWIIU_AUDIO_WALL_CLOCK", "NWIIU_AUDIO_CUSHION_MS"};
    // macbest: the Mac card rows (yoshi-mac-card) reach the Switch through its own env.txt card, not this profile.
    const auto mac_card = title_profile_vars("yoshi-mac-card", path.c_str());
    for (const auto& [k, v] : fast.vars) {
        bool switch_row = false;
        for (const char* r : kSwitchRows) switch_row = switch_row || k == r;
        for (const auto& [ck, cv] : mac_card.vars) switch_row = switch_row || k == ck;
        if (!switch_row) test::require(has(nx.vars, k.c_str(), v.c_str()), "yoshi-nx keeps yoshi-fast row: " + k);
    }
    test::require(has(nx.vars, "NWIIU_SHADER_OPTIMIZE", "0") && has(nx.vars, "NWIIU_MSL_SCALAR_REGS", "0"),
                  "yoshi-nx: no shader-module changes (offline DKSH keyed by the plain SPIR-V)");
    test::require(has(nx.vars, "NWIIU_RENDER_THREAD", "1") && has(nx.vars, "NWIIU_HOST_THREADS", "0") &&
                      has(nx.vars, "NWIIU_RENDER_THREAD_RING", "256"),
                  "yoshi-nx: live render thread with a small ring");
    test::require(has(nx.vars, "NWIIU_NATIVE_CHAIN", "2") && has(nx.vars, "NWIIU_BLOCK_CHAIN", "1") &&
                      has(nx.vars, "NWIIU_GPU_BATCH", "2") && has(nx.vars, "NWIIU_SCAN_SKIP_DRC", "1"),
                  "yoshi-nx: chained runner rows, batched GPU submits, no GamePad readback");
    test::require(has(nx.vars, "NWIIU_SWAP_PACE", "1"), "yoshi-nx is paced");
    // nxaudiofix (12-26): the Mac's 60 ms cushion (wp12 Meter) dropped every put above 240 ms queued; device-paced
    // DIRECT targets 160-800 ms, so on HW ~half the produced AX frames were thrown away in 3 ms slices ("too fast").
    bool cushion = false;
    for (const auto& [k, v] : nx.vars)
        if (k == "NWIIU_AUDIO_CUSHION_MS" && v != "0") cushion = true;
    test::require(!cushion, "yoshi-nx: no audio cushion (the device clock owns the queue)");
}

// pmnx: color-splash-nx (Switch) = color-splash-fast + the shared speed sets, minus the Metal-only / optimiser
// rows; every Color Splash correctness row (shader-key salts) is kept, so the offline Switch shader set matches.
void test_color_splash_nx_profile() {
    if (!title_config_present("color-splash.toml")) return;
    const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/color-splash.toml";
    const auto nx = title_profile_vars("color-splash-nx", path.c_str());
    test::require(nx.found && nx.error.empty(), "color-splash-nx parses");
    static const char* const kSwitchRows[] = {"NWIIU_GPU_BACKEND", "NWIIU_UPSCALE", "NWIIU_UPSCALE_ZEROCOPY",
        "NWIIU_SHADER_OPTIMIZE", "NWIIU_MSL_SCALAR_REGS", "NWIIU_MSL_STATIC_VS_REGS", "NWIIU_METAL_PARALLEL_STAGES",
        "NWIIU_RENDER_THREAD_RING", "NWIIU_TEX_PRELOAD_THREADS", "NWIIU_AUDIO_WALL_CLOCK", "NWIIU_H264_PREWARM"};
    for (const auto& [k, v] : builtin_profile_vars("color-splash-fast")) {
        bool switch_row = false;
        for (const char* r : kSwitchRows) switch_row = switch_row || k == r;
        if (!switch_row) test::require(has(nx.vars, k.c_str(), v.c_str()), "color-splash-nx keeps row: " + k);
    }
    test::require(has(nx.vars, "NWIIU_GPU_BACKEND", "vulkan") && has(nx.vars, "NWIIU_UPSCALE", "off") &&
                      has(nx.vars, "NWIIU_SHADER_OPTIMIZE", "0") && has(nx.vars, "NWIIU_MSL_SCALAR_REGS", "0"),
                  "color-splash-nx: SPIR-V device, no MetalFX, plain SPIR-V modules");
    test::require(has(nx.vars, "NWIIU_RENDER_THREAD", "1") && has(nx.vars, "NWIIU_HOST_THREADS", "0") &&
                      has(nx.vars, "NWIIU_RENDER_THREAD_RING", "256"),
                  "color-splash-nx: live render thread with a small ring");
    test::require(has(nx.vars, "NWIIU_AUDIO_WALL_CLOCK", "0") && has(nx.vars, "NWIIU_SCAN_GUEST_SKIP", "1") &&
                      has(nx.vars, "NWIIU_INDIRECT_CHAIN", "1"),
                  "color-splash-nx: Switch amplifier rows (swap-clock audio, no guest scan copy, indirect chain)");
    test::require(has(nx.vars, "NWIIU_SWAP_PACE", "1"), "color-splash-nx is paced");
}

// wp12: unpaced play is harvest-only. No built-in profile and no shipped title config (every
// [env_profile.*] of every configs/**/*.toml) sets NWIIU_HARVEST_UNPACED or NWIIU_SWAP_PACE=0, so
// a shipped app can never run the game faster than real time.
void test_no_shipped_unpaced_profile() {
    const auto check = [](const Vars& vars, const std::string& where) {
        for (const auto& [k, v] : vars) {
            test::require(k != "NWIIU_HARVEST_UNPACED", where + ": HARVEST_UNPACED is harvest-only");
            test::require(!(k == "NWIIU_SWAP_PACE" && v != "1"), where + ": shipped profile is paced");
        }
    };
    for (const char* name : {"color-splash", "color-splash-fast", "nativeu-fast", "nativeu-threaded", "bringup-fast"}) {
        check(builtin_profile_vars(name), std::string("built-in ") + name);
    }
    size_t files = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(NWIIU_CONFIGS_DIR)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".toml") continue;
        std::ifstream in(entry.path());
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ++files;
        // Text check first: catches rows in any section, even ones no profile name resolves.
        test::require(text.find("NWIIU_HARVEST_UNPACED") == std::string::npos,
                      entry.path().string() + ": no HARVEST_UNPACED row");
        size_t at = 0;
        while ((at = text.find("[env_profile.", at)) != std::string::npos) {
            at += 13;
            const size_t end = text.find(']', at);
            if (end == std::string::npos) break;
            const std::string name = text.substr(at, end - at);
            const auto profile = parse_title_profile(text, name);
            check(profile.vars, entry.path().filename().string() + " [env_profile." + name + "]");
        }
    }
    test::require(files > 0, "shipped title configs were scanned");
    // Synthetic: the check itself trips on both forms.
    const auto bad = parse_title_profile("[env_profile.x]\nNWIIU_SWAP_PACE = \"0\"\n", "x");
    test::require(bad.error.empty() && has(bad.vars, "NWIIU_SWAP_PACE", "0"), "synthetic unpaced row parses");
}

// 2026-12-21 bringup-fast: the template a new Wii U title starts from.
void test_bringup_fast_template() {
    test::require(is_builtin("bringup-fast") && !builtin_profile_vars("bringup-fast").empty(),
                  "bringup-fast is built in");
    const auto v = builtin_profile_vars("bringup-fast");
    for (size_t i = 0; i < v.size(); ++i) {
        for (size_t j = i + 1; j < v.size(); ++j) {
            test::require(v[i].first != v[j].first, "bringup-fast: each variable once: " + v[i].first);
        }
    }
    // Superset of both shared speed sets (the threaded set replaces a shared row of the same name).
    for (const char* set : {"nativeu-fast", "nativeu-threaded"}) {
        const auto s = builtin_profile_vars(set);
        const auto thr = builtin_profile_vars("nativeu-threaded");
        for (const auto& [k, val] : s) {
            const bool by_threaded = std::string(set) == "nativeu-fast" && [&] {
                for (const auto& [tk, tv] : thr) if (tk == k) return true;
                return false;
            }();
            test::require(by_threaded || has(v, k.c_str(), val.c_str()),
                          std::string("bringup-fast carries ") + set + " row " + k);
        }
    }
    test::require(has(v, "NWIIU_SWAP_PACE", "1") && has(v, "NWIIU_FPS_CAP", "60") &&
                      has(v, "NWIIU_SHADER_OPTIMIZE", "1") && has(v, "NWIIU_RENDER_THREAD", "1") &&
                      has(v, "NWIIU_DL_COPY_REPLAY", "1") && has(v, "NWIIU_CONTEXT_REGS", "2") &&
                      has(v, "NWIIU_INSTANCE_FETCH", "1") && has(v, "NWIIU_INSTANCING", "1") &&
                      has(v, "NWIIU_VTX_RANGE", "1") && has(v, "NWIIU_SHADER_ASYNC", "1"),
                  "bringup-fast: pacing, speed sets, copied lists, context regs, instancing, async builds");
    // No harvest/diag rows in a template: unpaced, dumps, flight recorder and stats are per run.
    for (const auto& [k, val] : v) {
        test::require(k.find("HARVEST") == std::string::npos && k.find("DUMP") == std::string::npos &&
                          k.find("STATS") == std::string::npos && k.find("TRACE") == std::string::npos &&
                          k.find("FRAME_TIMES") == std::string::npos,
                      "bringup-fast carries no diagnostic row: " + k);
    }
    // Evidence: every correctness row is generic by design or on in >= 2 validated titles, and the claim
    // matches the checked-in title profiles (w = wwhd, t = tphd, p = color-splash, y = yoshi).
    struct Title { char id; const char* file; const char* profile; };
    std::map<char, Vars> title_vars;
    title_vars['p'] = builtin_profile_vars("color-splash");
    for (const Title& t : {Title{'w', "wwhd-eu-v0.toml", "wwhd"}, Title{'t', "tphd-eu-v81.toml", "tphd"},
                           Title{'y', "yoshi-eu-v16.toml", "yoshi"}}) {
        if (!title_config_present(t.file)) continue;
        const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/" + t.file;
        const auto r = title_profile_vars(t.profile, path.c_str());
        test::require(r.found && r.error.empty(), std::string("title profile parses: ") + t.profile);
        title_vars[t.id] = r.vars;
    }
    // Documented value deviations: the title's own value differs but is subsumed by the template value
    // (TPHD CONTEXT_REGS=1 is the register shadow without render-target bindings =2 adds; TPHD POLY_OFFSET=2).
    const auto deviates_ok = [](char id, const std::string& k) {
        return id == 't' && (k == "NWIIU_CONTEXT_REGS" || k == "NWIIU_POLY_OFFSET");
    };
    std::map<char, int> missing;
    for (const auto& row : bringup_fast_rows()) {
        const std::string claim = row.titles;
        const bool generic = claim.find('g') != std::string::npos;
        size_t validated = 0;
        for (const char id : claim) {
            if (id == 'g') continue;
            ++validated;
            const auto it = title_vars.find(id);
            if (it == title_vars.end()) continue;  // title config not in this checkout
            test::require(has(it->second, row.name, row.value) || deviates_ok(id, row.name),
                          std::string("bringup-fast row ") + row.name + " claims title " + id +
                              " but its profile lacks it");
        }
        test::require(generic || validated >= 2,
                      std::string("bringup-fast row ") + row.name + ": on in >= 2 titles or generic by design");
        // Deviation report: titles NOT in the claim that lack the row (documented in docs/bringup.md).
        for (const auto& [id, vars] : title_vars) {
            if (claim.find(id) == std::string::npos && !has(vars, row.name, row.value)) ++missing[id];
        }
    }
    for (const auto& [id, n] : missing) {
        std::printf("bringup-fast: title %c does not set %d template row(s) (documented deviations)\n", id, n);
    }
    // The template title config resolves to exactly the built-in plus nothing, and names the chained flavour.
    if (title_config_present("_template-bringup.toml")) {
        const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/_template-bringup.toml";
        const auto tpl = title_profile_vars("template", path.c_str());
        test::require(tpl.found && tpl.error.empty() && tpl.vars == v,
                      "template title resolves to bringup-fast");
        std::ifstream in(path);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        test::require(text.find("chain_blocks     = true") != std::string::npos &&
                          text.find("batch_accounting = true") != std::string::npos &&
                          text.find("lean_guard       = true") != std::string::npos,
                      "template title config uses the chained generator flavour");
    }
    // Title rows win over the template; comma form.
    const auto o = parse_title_profile(
        "[env_profile.x]\nbase = \"bringup-fast\"\nNWIIU_FPS_CAP = \"30\"\nNWIIU_CUBE = \"0\"\n", "x");
    test::require(o.error.empty() && has(o.vars, "NWIIU_FPS_CAP", "30") && has(o.vars, "NWIIU_CUBE", "0") &&
                      has(o.vars, "NWIIU_SHADER_OPTIMIZE", "1"),
                  "a title's own rows win over bringup-fast");
    const auto d = parse_title_profile("[env_profile.bringup-fast]\nNWIIU_A = \"1\"\n", "bringup-fast");
    test::require(!d.error.empty(), "a config may not shadow the built-in bringup-fast");
}

// The Wind Waker HD rows moved from the built-in table to configs/wwhd-eu-v0.toml
// unchanged (names, values, order).
void test_wwhd_rows_moved_unchanged() {
    if (!title_config_present("wwhd-eu-v0.toml")) return;
    // wiiusplit, game branch wiiu/game-wwhd: the rows are the wwhd4 line's final rows (e91d563), same order.
    const std::string toml = std::string(NWIIU_CONFIGS_DIR) + "/wwhd-eu-v0.toml";
    Vars plain;
    for (const char* k :
         {"NWIIU_IDLE_SKIP", "NWIIU_SWAP_PACE", "NWIIU_SWKBD", "NWIIU_POS_INVARIANT", "NWIIU_TEX_SRGB",
          "NWIIU_SCAN_SRGB", "NWIIU_RT_MIP", "NWIIU_SHADER_MASK", "NWIIU_CUBE", "NWIIU_FETCH4",
          "NWIIU_COMP_REPLICATE", "NWIIU_RT_DIRECT_SAMPLE", "NWIIU_SURFACE_CACHE", "NWIIU_GPU_COPY",
          "NWIIU_SHADER_ASYNC", "NWIIU_STATE_REGS", "NWIIU_RASTER_STATE", "NWIIU_ALPHA_TEST",
          "NWIIU_SAMPLER_STATE", "NWIIU_RT_FORMATS", "NWIIU_TEX_SNORM", "NWIIU_TEX_MIPS",
          "NWIIU_MRT_ACTIVE", "NWIIU_DEPTH_SAMPLE_FIX", "NWIIU_DEPTH_COPY", "NWIIU_EXPORT_BURST",
          "NWIIU_SPI_MAP", "NWIIU_VTX_INT", "NWIIU_TEX_R16", "NWIIU_TEX_SAMPLE_C",
          "NWIIU_PACE_VSYNC_SLEEP", "NWIIU_EABI_STACK_ARGS", "NWIIU_TEX_ARRAY", "NWIIU_EXEC_STACK_FIT",
          "NWIIU_DEPTH_ARRAY", "NWIIU_DEPTH_ONLY_PASS", "NWIIU_DL_DEPTH_VIEW", "NWIIU_RT_COMP_MAP",
          "NWIIU_MUL_NONIEEE", "NWIIU_SHADER_ASYNC_DISK_HIT",
          "NWIIU_SKIP_KEEPS_CLEAR", "NWIIU_PIPELINE_RETRY", "NWIIU_POLY_OFFSET",
          "NWIIU_DL_SAMPLER_VALUE", "NWIIU_BLEND_CONSTANT", "NWIIU_DOT_MODIFIERS"}) {
        plain.emplace_back(k, std::string_view(k) == "NWIIU_SHADER_ASYNC_DISK_HIT" ? "4096" : "1");
    }
    plain.emplace_back("NWIIU_GPU_BATCH", "2");
    Vars fast = plain;
    for (const char* k : {"NWIIU_SHADER_MEMO", "NWIIU_SCAN_SKIP_DRC", "NWIIU_SCAN_ASYNC",
                          "NWIIU_VTX_RANGE", "NWIIU_VTX_CACHE", "NWIIU_SYNTH_FAST",
                          "NWIIU_SCAN_COPY_TABLE", "NWIIU_SCAN_RGB10_TABLE",
                          "NWIIU_SCAN_SKIP_DRC_GUEST", "NWIIU_GMEM_FAST", "NWIIU_SCAN_GUEST_LAZY",
                          "NWIIU_VTX_VIEW"}) {
        fast.emplace_back(k, "1");
    }
    fast.emplace_back("NWIIU_TRANSLATION_CAP", "65536");  // wwhdperf: was 8192
    fast.emplace_back("NWIIU_BATCH_FLUSH", "128");
    fast.emplace_back("NWIIU_NATIVE_CHAIN", "2");
    fast.emplace_back("NWIIU_BLOCK_CHAIN", "1");
    // 95df52e (wwhd5): the render thread stack + YIELD, play profile only
    fast.emplace_back("NWIIU_RENDER_THREAD", "1");
    fast.emplace_back("NWIIU_RENDER_THREAD_RING", "2048");
    fast.emplace_back("NWIIU_RENDER_THREAD_SURF_ASYNC", "2");
    fast.emplace_back("NWIIU_RENDER_THREAD_SNAP", "2");
    fast.emplace_back("NWIIU_RENDER_THREAD_YIELD", "1");
    // 3e9c2ce: the shipped list switches (play profile only), same order as the toml
    fast.emplace_back("NWIIU_SHADER_LIST", "1");
    fast.emplace_back("NWIIU_SHADER_OPT_CACHE", "1");
    // wp3: the Metal fragment optimiser (NativeU renders on Metal by default)
    fast.emplace_back("NWIIU_SHADER_OPTIMIZE", "1");
    fast.emplace_back("NWIIU_SHADER_PREWARM_THREADS", "auto");
    fast.emplace_back("NWIIU_PREWARM_JOURNAL_FIRST", "1");
    // wwhdperf: translations shared by content (play profile only)
    fast.emplace_back("NWIIU_SHADER_CONTENT_MEMO", "1");
    fast.emplace_back("NWIIU_SHADER_CONTENT_FIRST", "1");
    const auto w = title_profile_vars("wwhd", toml.c_str());
    const auto wf = title_profile_vars("wwhd-fast", toml.c_str());
    test::require(w.error.empty() && w.vars == plain, "wwhd rows = the wwhd4 line's final rows");
    test::require(wf.error.empty() && wf.vars == fast, "wwhd-fast rows = the wwhd4 line's rows");
}

// Every checked-in title config parses (a game branch's config is covered by the
// same test), and no section shadows a built-in profile.
void test_checked_in_title_profiles_parse() {
    size_t files = 0, sections = 0;
    for (const auto& entry : std::filesystem::directory_iterator(NWIIU_CONFIGS_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        ++files;
        std::ifstream in(entry.path(), std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string error;
        const auto secs = detail::parse_sections(text, error);
        test::require(error.empty(), "title config parses: " + entry.path().filename().string() + " " + error);
        for (const auto& sec : secs) {
            ++sections;
            const auto r = parse_title_profile(text, sec.name);
            test::require(r.found && r.error.empty() && !r.vars.empty(),
                          "profile resolves: " + sec.name + " " + r.error);
        }
    }
    // configs/generic.toml is always there; titles come with their game branch.
    test::require(files >= 1, "the configs directory holds the generic template and the checked-in titles");
    std::printf("checked-in title configs: %zu file(s), %zu profile section(s)\n", files, sections);
}

// Pushmo World: the shipped list behind the compile card, and the scan that rebuilds its shaders.
void test_pushmo_shader_list() {
    if (!title_config_present("pushmo-us-v0.toml")) return;
    const std::string path = std::string(NWIIU_CONFIGS_DIR) + "/pushmo-us-v0.toml";
    const auto p = title_profile_vars("pushmo", path.c_str());
    test::require(p.found && p.error.empty(), "pushmo profile parses");
    test::require(has(p.vars, "NWIIU_SHADER_LIST", "1") && has(p.vars, "NWIIU_SHADER_OPT_CACHE", "1") &&
                      has(p.vars, "NWIIU_SHADER_PREWARM", "1") && has(p.vars, "NWIIU_SHADER_PREWARM_THREADS", "auto") &&
                      has(p.vars, "NWIIU_SHADER_ASYNC_DISK_HIT", "4096") &&
                      has(p.vars, "NWIIU_RASTER_STATE", "1") && has(p.vars, "NWIIU_RT_FORMATS", "1"),
                  "pushmo: list + prewarm rows, with the list's gates on");
    test::require(has(p.vars, "NWIIU_AUDIO_WALL_CLOCK", "1") && has(p.vars, "NWIIU_AUDIO_CUSHION_MS", "60"),
                  "pushmo: wall-clock audio with a host cushion");
    test::require(has(p.vars, "NWIIU_DRC_TV_TOUCH", "1"), "pushmo: TV click is GamePad touch (mirror title)");
    test::require(has(p.vars, "NWIIU_HEAP_FAST", "1") && has(p.vars, "NWIIU_HEAP_MIRROR_DELTA", "1") &&
                      has(p.vars, "NWIIU_HEAP_MIRROR_DEFER", "1"),
                  "pushmo: cheap expanded-heap mirroring (load screens)");
    const auto scan = nwii::runtime::scan::load_profile(path);
    test::require(scan.profile && nwii::runtime::scan::validate_profile(*scan.profile).empty() &&
                      std::find(scan.profile->containers.begin(), scan.profile->containers.end(), "fsha_gx2") !=
                          scan.profile->containers.end(),
                  "pushmo: [shader_scan] reads the GX2-struct FSHA archives");
    const auto cfg = nwii::runtime::titlecfg::load_shader_list(path);
    test::require(cfg.error.empty() && cfg.shader_list && cfg.shader_list->gates == "raster,formats",
                  "pushmo: [shader_list] parses");
    std::vector<nwii::runtime::shcache::PipelineRecord> list;
    std::vector<nwii::runtime::plist::SigRecord> sigs;
    test::require(nwii::runtime::plist::read_list(cfg.shader_list->list, list).empty() && !list.empty(),
                  "pushmo: shipped list reads with this build's versions");
    test::require(nwii::runtime::plist::read_signatures(cfg.shader_list->signatures, sigs).empty() && !sigs.empty(),
                  "pushmo: shipped signatures read");
    for (const auto& r : list) {
        test::require((r.vs_id.lo | r.vs_id.hi) != 0 && (r.ps_full.lo | r.ps_full.hi) != 0 && r.raster_key != 0,
                      "pushmo: every record is resolvable (vs id, ps_full, raster word)");
    }
}

// The shared base guards Paper Mario: gates that came with the other bring-ups
// (all default off) stay out of both built-in profiles.
void test_pm_keeps_title_gates_off() {
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        const auto v = profile_vars(name);
        for (const char* k :
             {"NWIIU_SI_MODEL", "NWIIU_FS_EARLY_INIT", "NWIIU_ALARM_FIRE", "NWIIU_STUB_MISSING_HLE",
              "NWIIU_RT_SNAPSHOT_GPU", "NWIIU_APERTURE_FAST", "NWIIU_PRIM_LINES", "NWIIU_ROP_BLEND",
              "NWIIU_DEPTH_ARRAY", "NWIIU_DEPTH_ONLY_PASS", "NWIIU_DL_DEPTH_VIEW", "NWIIU_TEX_ARRAY",
              "NWIIU_EXEC_STACK_FIT", "NWIIU_STARVE_GUARD_MS", "NWIIU_TV_SCAN_MODE",
              "NWIIU_SHADER_ASYNC_DISK_HIT", "NWIIU_PS_DEBUG_IN", "NWIIU_SURFACE_COPY_TABLE",
              "NWIIU_EXEC_PROFILE", "NWIIU_RT_COMP_MAP", "NWIIU_POLY_OFFSET",
              "NWIIU_SHADER_CONTENT_FIRST"}) {
            for (const auto& [a, b] : v) {
                test::require(a != k, std::string(name) + " leaves " + k + " unset");
            }
        }
    }
}

// wiiusplit 2026-12-08: the tphd rows are [env_profile.tphd] of configs/tphd-eu-v81.toml (game
// branch wiiu/game-tphd); the asserts are the zelda line's (73b0f06), read through the config.
Vars tphd_vars(const char* name) {
    const std::string toml = std::string(NWIIU_CONFIGS_DIR) + "/tphd-eu-v81.toml";
    auto r = title_profile_vars(name, toml.c_str());
    test::require(r.error.empty(), "tphd-eu-v81.toml parses: " + r.error);
    return r.vars;
}

void test_tphd() {
    const auto v = tphd_vars("tphd");
    test::require(v.size() == 59, "tphd: the 48 rows of the zelda line (73b0f06 + 6dbbccd) + 2 (099ea57) + 3 (tphdgfx) + 4 (zgfx2) + 1 (wiimetal) + 1 (wp3)");
    test::require(has(v, "NWIIU_PIPELINE_RETRY", "1"), "tphd: a refused pipeline is tried again");
    test::require(has(v, "NWIIU_SHADER_OPTIMIZE", "1"), "tphd: the Metal fragment optimiser row (wp3, as the USA profile)");
    {
        // The USA v81 executable is the same binary: its profile carries the same retry row.
        const std::string us = std::string(NWIIU_CONFIGS_DIR) + "/tphd-us-v81.toml";
        auto r = title_profile_vars("tphd", us.c_str());
        test::require(r.error.empty(), "tphd-us-v81.toml parses: " + r.error);
        test::require(has(r.vars, "NWIIU_PIPELINE_RETRY", "1"), "tphd us: a refused pipeline is tried again");
        test::require(has(r.vars, "NWIIU_SHADER_OPTIMIZE", "1"), "tphd us: the Metal fragment optimiser row");
    }
    test::require(has(v, "NWIIU_PACE_VSYNC_SLEEP", "1") && has(v, "NWIIU_ALARM_FIRE", "1") &&
                      has(v, "NWIIU_EABI_STACK_ARGS", "1"),
                  "tphd: the three boot gates");
    test::require(has(v, "NWIIU_POS_INVARIANT", "1") && has(v, "NWIIU_SWAP_PACE", "1") &&
                      has(v, "NWIIU_GPU_BATCH", "2"),
                  "tphd: wwhd rendering gates as the start");
    test::require(!has(v, "NWIIU_DL_PATCH_SHADERS", "1"), "tphd: no Color Splash DL gate");
    // tphd-render 2026-12-08: the attract scene / title only render right with the
    // validated correctness set (white/magenta terrain and a pale logo without it).
    for (const char* k :
         {"NWIIU_RT_DIRECT_SAMPLE", "NWIIU_SURFACE_CACHE", "NWIIU_GPU_COPY", "NWIIU_STATE_REGS",
          "NWIIU_RASTER_STATE", "NWIIU_ALPHA_TEST", "NWIIU_SAMPLER_STATE", "NWIIU_RT_FORMATS",
          "NWIIU_TEX_SNORM", "NWIIU_TEX_MIPS", "NWIIU_MRT_ACTIVE", "NWIIU_DEPTH_SAMPLE_FIX",
          "NWIIU_DEPTH_COPY", "NWIIU_EXPORT_BURST", "NWIIU_SPI_MAP", "NWIIU_VTX_INT",
          "NWIIU_TEX_R16", "NWIIU_TEX_SAMPLE_C"}) {
        test::require(has(v, k, "1"), std::string("tphd: correctness gate ") + k);
    }
    // tphd-ingame: legacy 0 * inf = 0 MUL (black Ordon environment without it)
    test::require(has(v, "NWIIU_MUL_NONIEEE", "1"), "tphd: legacy-MUL emulation on");
    for (const auto& [k, value] : v) {
        test::require(k != "NWIIU_MUL_NONIEEE_OPS", "tphd: default MUL_NONIEEE op classes");
    }
    test::require(!has(v, "NWIIU_SHADER_ASYNC", "1"), "tphd: no async shader skips");
    test::require(has(v, "NWIIU_PRIM_LINES", "1"), "tphd: line lists drawn (map outlines)");
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_PRIM_LINES", "1") &&
                          !has(profile_vars(name), "NWIIU_ROP_BLEND", "1"),
                      "the line / ROP gates stay out of the PM / WWHD profiles");
    }
    // tphdgfx: shadow casters ORed into one texture + polygon offset on the receivers; Pro Controller.
    test::require(has(v, "NWIIU_ROP_BLEND", "1") && has(v, "NWIIU_POLY_OFFSET", "2"),
                  "tphd: ROP3 OR as MAX blend + format-aware GX2 polygon offset (character shadows)");
    test::require(has(v, "NWIIU_KPAD_PRO", "1"), "tphd: Pro Controller on KPAD channel 0");
    // zgfx2: the grass clumps are instanced draws (68-byte instance stream): every instance drawn.
    test::require(has(v, "NWIIU_INSTANCE_FETCH", "1") && has(v, "NWIIU_INSTANCING", "1") &&
                      has(v, "NWIIU_VTX_RANGE", "1"),
                  "tphd: instance-rate fetch + CPU de-instancing (+ the range decode it needs)");
    // zgfx2: GX2SetContextState reloads the shadowed render state (post library context).
    test::require(has(v, "NWIIU_CONTEXT_REGS", "1"), "tphd: GX2 context-state register shadowing");
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_CONTEXT_REGS", "1"),
                      "context-state shadowing stays out of the PM / WWHD profiles (unmeasured there)");
    }
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_POLY_OFFSET", "1") &&
                          !has(profile_vars(name), "NWIIU_KPAD_PRO", "1"),
                      "polygon offset / Pro Controller stay out of the PM profiles");
    }
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_KPAD_PRO", "1"),
                      "the Pro Controller stays out of the WWHD profiles");
    }
    test::require(has(v, "NWIIU_SI_MODEL", "1"), "tphd: legacy SI model (no GameCube pads)");
    test::require(has(v, "NWIIU_FS_EARLY_INIT", "1"), "tphd: filesystem usable before FSInit");
    // zshaders2: save loads poll the amiibo activate event (nn_nfp initialises it).
    test::require(has(v, "NWIIU_NFP_EVENT_INIT", "1") && has(v, "NWIIU_EVENT_LENIENT", "1"),
                  "tphd: nfp events initialised, untagged events Cemu-lenient");
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_NFP_EVENT_INIT", "1") &&
                          !has(profile_vars(name), "NWIIU_EVENT_LENIENT", "1"),
                      "the nfp event / lenient event gates stay out of the PM / WWHD profiles");
    }
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_SI_MODEL", "1") &&
                          !has(profile_vars(name), "NWIIU_FS_EARLY_INIT", "1"),
                      "the SI model / FS early init stay out of the PM / WWHD profiles");
    }
    // tphd-perf: only exact speed gates (same frames), none that changes
    // presentation timing or what the guest can read back.
    for (const char* k : {"NWIIU_GMEM_FAST", "NWIIU_SURFACE_COPY_TABLE", "NWIIU_SCAN_COPY_TABLE",
                          "NWIIU_SCAN_COPY_FAST", "NWIIU_RT_SNAPSHOT_GPU", "NWIIU_APERTURE_FAST"}) {
        test::require(has(v, k, "1"), std::string("tphd: exact speed gate ") + k);
    }
    // tphd-play2 6dbbccd: the shipped pipeline list switches (as Color Splash).
    test::require(has(v, "NWIIU_SHADER_LIST", "1") && has(v, "NWIIU_SHADER_OPT_CACHE", "1") &&
                      has(v, "NWIIU_SHADER_PREWARM_THREADS", "auto"),
                  "tphd: shipped pipeline list + optimiser cache + prewarm threads");
    // (the plain WWHD correctness profile only: on the integrated line wwhd-fast carries its own list rows)
    test::require(!has(profile_vars("wwhd"), "NWIIU_SHADER_LIST", "1"),
                  "the shader list stays out of the plain WWHD profile");
    test::require(has(v, "NWIIU_NATIVE_CHAIN", "2") && has(v, "NWIIU_BLOCK_CHAIN", "1"),
                  "tphd: chained runner switches");
    for (const char* k : {"NWIIU_SCAN_GUEST_LAZY", "NWIIU_SCAN_ASYNC", "NWIIU_SCAN_SKIP_DRC",
                          "NWIIU_SCAN_SKIP_DRC_GUEST", "NWIIU_RENDER_THREAD", "NWIIU_UPSCALE_DEFER"}) {
        test::require(!has(v, k, "1"), std::string("tphd: no timing / readback-changing gate ") + k);
    }
    for (size_t i = 0; i < v.size(); ++i) {
        for (size_t j = i + 1; j < v.size(); ++j) {
            test::require(v[i].first != v[j].first, "tphd: no duplicate variable");
        }
    }
    // (NWIIU_EABI_STACK_ARGS is in the Color Splash profiles since pm31, 2026-12-07.)
    for (const char* name : {"color-splash", "color-splash-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_ALARM_FIRE", "1") &&
                          has(profile_vars(name), "NWIIU_EABI_STACK_ARGS", "1"),
                      "ALARM_FIRE stays out of the PM profiles; EABI_STACK_ARGS is shared");
    }
    for (const char* name : {"wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_ALARM_FIRE", "1"),
                      "ALARM_FIRE stays out of the WWHD profiles (unmeasured there)");
    }
    for (const char* name : {"color-splash", "color-splash-fast", "wwhd", "wwhd-fast"}) {
        test::require(!has(profile_vars(name), "NWIIU_RT_SNAPSHOT_GPU", "1") &&
                          !has(profile_vars(name), "NWIIU_APERTURE_FAST", "1"),
                      "the tphd-perf gates stay out of the PM / WWHD profiles");
    }
    test::require(tphd_vars("tphd-fast").empty(), "no tphd-fast yet");
}

// nxcadence: the yoshi title's 20-fps frame-mode row pins the same words as its 30 row.
void test_yoshi_frame_pin_rows() {
    if (!title_config_present("yoshi-eu-v16.toml")) return;
    const auto path = (std::filesystem::path(NWIIU_CONFIGS_DIR) / "yoshi-eu-v16.toml").string();
    const auto r = nwii::runtime::envprofile::title_profile_vars("yoshi-nx", path.c_str());
    std::string row30, row20;
    for (const auto& [k, v] : r.vars) {
        if (k == "NWIIU_FRAME_PIN_30") row30 = v;
        if (k == "NWIIU_FRAME_PIN_20") row20 = v;
    }
    const auto a = nwii::runtime::frametarget::parse_pin(row30);
    const auto b = nwii::runtime::frametarget::parse_pin(row20);
    test::require(a.size() == b.size(), "yoshi 20 row: same word count");
    for (size_t i = 0; i < a.size(); ++i)
        test::require(a[i].address == b[i].address && a[i].old_value == b[i].old_value &&
                          a[i].new_value != b[i].new_value,
                      "yoshi 20 row: same 60-fps values, own 20 values");
}

// nxbounce: the launch gimmicks' literal 1/60 constants follow the frame mode with the game's own 1/fps word, in both
// rows (otherwise the 1-2 leaves launch Yoshi at half speed under the 30 pin).
void test_yoshi_frame_pin_gimmick_literals() {
    if (!title_config_present("yoshi-eu-v16.toml")) return;
    const auto path = (std::filesystem::path(NWIIU_CONFIGS_DIR) / "yoshi-eu-v16.toml").string();
    const auto r = nwii::runtime::envprofile::title_profile_vars("yoshi-nx", path.c_str());
    for (const char* key : {"NWIIU_FRAME_PIN_30", "NWIIU_FRAME_PIN_20"}) {
        std::string row;
        for (const auto& [k, v] : r.vars)
            if (k == key) row = v;
        const auto words = nwii::runtime::frametarget::parse_pin(row);
        uint32_t inv_fps_new = 0;
        for (const auto& w : words)
            if (w.address == 0x1026FC28u) inv_fps_new = w.new_value;
        test::require(inv_fps_new != 0, "yoshi pin row has the game's 1/fps word");
        for (uint32_t lit : {0x101EF910u, 0x101E6478u, 0x101EAADCu}) {
            bool found = false;
            for (const auto& w : words)
                if (w.address == lit) {
                    found = true;
                    test::require(w.old_value == 0x3C888889u && w.new_value == inv_fps_new,
                                  "gimmick 1/60 literal pins to the row's 1/fps");
                }
            test::require(found, "gimmick 1/60 literal present in the pin row");
        }
        // nxbounce2: BLOW_START_*_SPD_Y launch speeds in an extra group at the measured apex-matching factor
        // (30 row x1.6, 20 row x2.125)
        const float k = std::string(key) == "NWIIU_FRAME_PIN_30" ? 1.6f : 2.125f;
        for (uint32_t blow : {0x102B7138u, 0x102B7140u}) {
            bool found = false;
            for (const auto& w : words)
                if (w.address == blow) {
                    found = true;
                    float o, n;
                    std::memcpy(&o, &w.old_value, 4);
                    std::memcpy(&n, &w.new_value, 4);
                    test::require(w.group >= 1 && std::fabs(n - o * k) < 1e-3f, "BLOW_START word: extra group, measured factor");
                }
            test::require(found, "BLOW_START word present in the pin row");
        }
    }
}

int main() {
    // wiiusplit: the WWHD profiles are rows of configs/wwhd-eu-v0.toml now; every
    // profile_vars("wwhd*") below reads them through the title config.
    setenv("NWIIU_TITLE_CONFIG", NWIIU_CONFIGS_DIR "/wwhd-eu-v0.toml", 1);
    test_title_profile_parser();
    test_title_profile_env();
    test_wwhd_rows_moved_unchanged();
    test_checked_in_title_profiles_parse();
    test_pm_keeps_title_gates_off();
    test_pushmo_shader_list();
    test_tphd();
    test_block_chain_resolves_profile_row();
    test_trig_turns();
    test_spike_gates();
    test_csperf_present_rows();
    test_tex_upload_batch_row();
    test_combo_rows();
    test_gbuf_rows();
    test_gbuf_warning_wiring();
    test_fs_read_bulk_row();
    test_tex_preload_rows();
    test_heap_fast_row();
    test_lean_import_row();
    test_heap_defer_row();
    test_eabi_stack_args_row();
    test_resident_slab_row();
    test_dl_arena_fast_row();
    test_unknown_and_empty();
    test_shared_fast_profiles();
    test_yoshi_frame_pin_rows();
    test_yoshi_frame_pin_gimmick_literals();
    test_asa_profile();
    test_yoshi_fast_profile();
    test_yoshi_nx_profile();
    test_color_splash_nx_profile();
    test_bringup_fast_template();
    test_no_shipped_unpaced_profile();
    test_color_splash();
    test_wwhd();
    test_swap_pace();
    test_pace_vsync_sleep();
    test_discard_fragdepth();
    test_alpha_fold();
    test_metalfx_default();
    test_pad_popup_word();
    test_user_values_win();
    return 0;
}
